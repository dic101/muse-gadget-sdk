/* SP1 athlete identity + Mini sync (ChowGym #104). See sp1_identity.h. */
#include "sp1_identity.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>

#include "cJSON.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "muse_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "sp1-id";

#define NVS_NS "sp1"
#define KEY_BASE "mini_url"
#define KEY_ATHLETES "athletes"
#define KEY_PENDING "pending"
#define KEY_GUEST "guest_id"
#define KEY_LAST_ID "last_id"
#define KEY_LAST_NAME "last_name"
#define KEY_LAST_GUEST "last_guest"

#define BLOB_VERSION 1u
#define RESP_MAX 4096

#define CMD_REFRESH 1u
#define CMD_FLUSH 2u
#define CMD_VERIFY 3u

typedef struct {
    uint32_t version;
    int n;
    sp1_athlete_t list[SP1_IDENTITY_MAX_ATHLETES];
} athlete_blob_t;

typedef struct {
    uint32_t version;
    int n;
    sp1_pending_session_t list[SP1_IDENTITY_MAX_PENDING];
} pending_blob_t;

static SemaphoreHandle_t s_lock;
static QueueHandle_t s_cmds;
static void (*s_ui_notify)(void);

/* PSRAM BSS: internal RAM is the scarce resource on this board. */
EXT_RAM_BSS_ATTR static sp1_athlete_t s_athletes[SP1_IDENTITY_MAX_ATHLETES];
static int s_athlete_count;
EXT_RAM_BSS_ATTR static sp1_pending_session_t s_pending[SP1_IDENTITY_MAX_PENDING];
static int s_pending_count;
EXT_RAM_BSS_ATTR static sp1_athlete_t s_fetched[SP1_IDENTITY_MAX_ATHLETES];
EXT_RAM_BSS_ATTR static char s_resp[RESP_MAX];
EXT_RAM_BSS_ATTR static char s_post_buf[640];

static char s_base_url[96];
static char s_guest_id[40];
static char s_last_id[40];
static char s_last_name[40];
static bool s_last_guest;
static bool s_fetch_ok;
static sp1_verify_state_t s_verify_state;
static char s_verify_id[40];
static char s_verify_pin[5];
static uint32_t s_verify_seq;
static int64_t s_last_flush_ms;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void notify_ui(void)
{
    void (*fn)(void) = s_ui_notify;
    if (fn) fn();
}

/* ---- UUID / time ---- */

static void make_uuid(char out[37])
{
    uint8_t b[16];
    esp_fill_random(b, sizeof(b));
    b[6] = (uint8_t)((b[6] & 0x0Fu) | 0x40u);
    b[8] = (uint8_t)((b[8] & 0x3Fu) | 0x80u);
    snprintf(out, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

static void iso_from_epoch(int64_t epoch, char out[26])
{
    time_t t = (time_t)epoch;
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, 26, "%Y-%m-%dT%H:%M:%S.000Z", &tm);
}

/* ---- NVS persistence (internal-stack callers only) ---- */

/* The blobs are ~1.3 KB each: build them in PSRAM so the worker's 6 KB
 * internal stack does not carry them. Caller holds s_lock and it is released
 * around the flash write so the UI is never blocked by NVS. */
static void persist_athletes_locked(void)
{
    athlete_blob_t *blob = heap_caps_malloc(sizeof(*blob),
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!blob) {
        ESP_LOGW(TAG, "persist athletes: no PSRAM");
        return;
    }
    blob->version = BLOB_VERSION;
    blob->n = s_athlete_count;
    memcpy(blob->list, s_athletes, sizeof(blob->list));
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, KEY_ATHLETES, blob, sizeof(*blob));
        nvs_commit(h);
        nvs_close(h);
    }
    heap_caps_free(blob);
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void persist_pending_locked(void)
{
    pending_blob_t *blob = heap_caps_malloc(sizeof(*blob),
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!blob) {
        ESP_LOGW(TAG, "persist pending: no PSRAM");
        return;
    }
    blob->version = BLOB_VERSION;
    blob->n = s_pending_count;
    memcpy(blob->list, s_pending, sizeof(blob->list));
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, KEY_PENDING, blob, sizeof(*blob));
        nvs_commit(h);
        nvs_close(h);
    }
    heap_caps_free(blob);
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void save_string(const char *key, const char *value)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, key, value ? value : "");
        nvs_commit(h);
        nvs_close(h);
    }
}

static bool load_string(const char *key, char *out, size_t cap)
{
    if (cap == 0) return false;
    out[0] = 0;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = cap;
    esp_err_t err = nvs_get_str(h, key, out, &len);
    nvs_close(h);
    return err == ESP_OK && out[0];
}

/* ---- HTTP ---- */

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    char date[40];
} resp_t;

/* Civil date -> Unix days (Howard Hinnant's algorithm), no locale/timegm. */
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

/* The P1 has no RTC and nothing runs SNTP on the gadget: without a phone
 * the clock stays at 1970. The Mini always answers HTTP with a Date header;
 * set the clock from it on the first response after boot (ChowGym #111). */
static void sync_clock_from_http_date(const char *date)
{
    if (!date || !date[0]) return;
    time_t now = time(NULL);
    if (now >= 1704067200) return;  /* clock already set (2024-01-01) */
    char wkd[8] = "", mon[8] = "";
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    if (sscanf(date, "%7s %d %7s %d %d:%d:%d",
               wkd, &day, mon, &year, &hh, &mm, &ss) != 7) {
        ESP_LOGW(TAG, "unparsed HTTP Date: %s", date);
        return;
    }
    static const char *const months[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    int m = 0;
    for (int i = 0; i < 12; i++) {
        if (!strcasecmp(mon, months[i])) { m = i + 1; break; }
    }
    if (m == 0 || day < 1 || day > 31 || year < 2024 || year > 2100 ||
        hh > 23 || mm > 59 || ss > 60) {
        ESP_LOGW(TAG, "bad HTTP Date: %s", date);
        return;
    }
    int64_t epoch = days_from_civil(year, (unsigned)m, (unsigned)day) * 86400
                  + hh * 3600 + mm * 60 + ss;
    struct timeval tv = { .tv_sec = (time_t)epoch, .tv_usec = 0 };
    if (settimeofday(&tv, NULL) == 0) {
        ESP_LOGI(TAG, "clock set from Mini Date header: %lld (%s)",
                 (long long)epoch, date);
    } else {
        ESP_LOGW(TAG, "settimeofday failed for %s", date);
    }
}

static esp_err_t http_event(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->user_data &&
        evt->header_key && !strcasecmp(evt->header_key, "Date")) {
        resp_t *r = (resp_t *)evt->user_data;
        strlcpy(r->date, evt->header_value ? evt->header_value : "",
                sizeof(r->date));
        return ESP_OK;
    }
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->user_data && evt->data_len > 0) {
        resp_t *r = (resp_t *)evt->user_data;
        size_t room = r->len + 1 < r->cap ? r->cap - r->len - 1 : 0;
        size_t n = (size_t)evt->data_len < room ? (size_t)evt->data_len : room;
        if (n > 0) {
            memcpy(r->buf + r->len, evt->data, n);
            r->len += n;
            r->buf[r->len] = 0;
        }
    }
    return ESP_OK;
}

/* Returns the HTTP status, or -1 on a transport no-op/failure. */
static int http_json(const char *method, const char *path, const char *body,
                     char *resp, size_t resp_cap)
{
    if (!muse_wifi_connected()) {
        if (resp && resp_cap) resp[0] = 0;
        return -1;
    }
    char url[192];
    snprintf(url, sizeof(url), "%s%s", s_base_url, path);
    resp_t r = { .buf = resp, .cap = resp_cap, .len = 0, .date = "" };
    if (resp && resp_cap) resp[0] = 0;
    bool post = strcmp(method, "POST") == 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .timeout_ms = 4000,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
        .keep_alive_enable = false,
        .disable_auto_redirect = true,
        .event_handler = http_event,
        .user_data = &r,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return -1;
    esp_http_client_set_header(c, "Content-Type", "application/json");
    if (post && body) {
        esp_http_client_set_post_field(c, body, (int)strlen(body));
    }
    esp_err_t err = esp_http_client_perform(c);
    int status = err == ESP_OK ? esp_http_client_get_status_code(c) : -1;
    esp_http_client_cleanup(c);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s %s failed: %s", method, path, esp_err_to_name(err));
    }
    if (err == ESP_OK && r.date[0]) sync_clock_from_http_date(r.date);
    return status;
}

/* ---- Athlete list ---- */

static bool fetch_athletes(void)
{
    int status = http_json("GET", "/api/athletes", NULL, s_resp, sizeof(s_resp));
    if (status != 200) {
        ESP_LOGW(TAG, "fetch athletes: HTTP %d (%s)", status, s_resp);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_fetch_ok = false;
        xSemaphoreGive(s_lock);
        notify_ui();
        return false;
    }
    cJSON *root = cJSON_Parse(s_resp);
    if (!root) {
        ESP_LOGW(TAG, "fetch athletes: bad JSON: %.120s", s_resp);
        return false;
    }
    cJSON *arr = cJSON_GetObjectItem(root, "athletes");
    int n = 0;
    if (cJSON_IsArray(arr)) {
        cJSON *item;
        cJSON_ArrayForEach(item, arr) {
            if (n >= SP1_IDENTITY_MAX_ATHLETES) break;
            const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(item, "id"));
            const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(item, "displayName"));
            if (!id || !id[0]) continue;
            memset(&s_fetched[n], 0, sizeof(s_fetched[n]));
            strlcpy(s_fetched[n].id, id, sizeof(s_fetched[n].id));
            strlcpy(s_fetched[n].name, name && name[0] ? name : "Athlete",
                    sizeof(s_fetched[n].name));
            s_fetched[n].has_pin = cJSON_IsTrue(cJSON_GetObjectItem(item, "hasPin"));
            n++;
        }
    }
    cJSON_Delete(root);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_athletes, s_fetched, (size_t)n * sizeof(s_athletes[0]));
    s_athlete_count = n;
    s_fetch_ok = true;
    persist_athletes_locked();
    xSemaphoreGive(s_lock);

    char list[160] = "";
    size_t used = 0;
    for (int i = 0; i < n && i < 6; i++) {
        int w = snprintf(list + used, sizeof(list) - used, "%s%s%s",
                         i ? ", " : "", s_fetched[i].name,
                         s_fetched[i].has_pin ? "(pin)" : "");
        if (w > 0 && (size_t)w < sizeof(list) - used) used += (size_t)w;
    }
    ESP_LOGI(TAG, "athletes fetched: %d — %s", n, list);
    notify_ui();
    return true;
}

/* ---- PIN verify ---- */

static void verify_pending(void)
{
    char id[40], pin[5];
    uint32_t seq;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(id, s_verify_id, sizeof(id));
    strlcpy(pin, s_verify_pin, sizeof(pin));
    seq = s_verify_seq;
    xSemaphoreGive(s_lock);

    sp1_verify_state_t result = SP1_VERIFY_OFFLINE;
    if (strlen(id) == 0 || strlen(pin) != 4) {
        result = SP1_VERIFY_OFFLINE;
    } else {
        if (!muse_wifi_connected()) {
            ESP_LOGI(TAG, "verify %s: Wi-Fi down, waking and waiting up to 6 s", id);
            muse_wifi_nap(false);
            uint32_t t0 = now_ms();
            while (!muse_wifi_connected() && now_ms() - t0 < 6000) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                bool superseded = (seq != s_verify_seq);
                xSemaphoreGive(s_lock);
                if (superseded) {
                    ESP_LOGI(TAG, "verify wait cancelled (superseded)");
                    return;
                }
                vTaskDelay(pdMS_TO_TICKS(250));
            }
        }
        char path[96];
        snprintf(path, sizeof(path), "/api/athletes/%s/verify", id);
        char body[32];
        snprintf(body, sizeof(body), "{\"pin\":\"%s\"}", pin);
        int status = http_json("POST", path, body, s_resp, sizeof(s_resp));
        if (status == -1 && muse_wifi_connected()) {
            /* Brief retry after Wi-Fi re-association / DHCP. */
            vTaskDelay(pdMS_TO_TICKS(500));
            status = http_json("POST", path, body, s_resp, sizeof(s_resp));
        }
        if (status == 200) result = SP1_VERIFY_OK;
        else if (status == 403) result = SP1_VERIFY_WRONG_PIN;
        else result = SP1_VERIFY_OFFLINE;
        ESP_LOGI(TAG, "verify %s: HTTP %d -> %s", id, status,
                 result == SP1_VERIFY_OK ? "ok" :
                 result == SP1_VERIFY_WRONG_PIN ? "wrong PIN" : "offline/error");
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* A cancel/new request while the HTTP call was in flight supersedes
     * this result; never let an old PIN check apply to a new athlete. */
    if (seq == s_verify_seq) s_verify_state = result;
    else ESP_LOGI(TAG, "verify result %d ignored (superseded)", (int)result);
    xSemaphoreGive(s_lock);
    notify_ui();
}

/* ---- Session queue + flush ---- */

static char *build_session_json(const sp1_pending_session_t *p)
{
    int64_t start = p->started_s;
    int64_t end = p->ended_s;
    int64_t now = (int64_t)time(NULL);
    double dur = p->duration_ms / 1000.0;
    if (start < 1700000000 || end < 1700000000) {
        /* No RTC at session end/start: prefer the clock now (synced from
         * the Mini Date header at Wi-Fi up or on this response), work back
         * from the end time for a start captured before the clock was set. */
        if (end < 1700000000 && now >= 1700000000) end = now;
        if (start < 1700000000 && end >= 1700000000)
            start = end - (int64_t)(dur + 0.5);
        if (end < 1700000000) end = (int64_t)(dur + 0.5);
        if (start < 1700000000) start = 0;
    }
    char started[26], ended[26];
    iso_from_epoch(start, started);
    iso_from_epoch(end, ended);
    double progress = p->count >= SP1_COURSE_JUMPS
        ? 100.0
        : (double)p->count * 100.0 / (double)SP1_COURSE_JUMPS;
    bool finished = p->count >= SP1_COURSE_JUMPS;

    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddStringToObject(o, "sessionUUID", p->session_uuid);
    cJSON_AddStringToObject(o, "athleteID", p->athlete_id);
    cJSON_AddStringToObject(o, "startedAt", started);
    cJSON_AddStringToObject(o, "endedAt", ended);
    cJSON_AddNumberToObject(o, "durationSeconds", dur);
    cJSON_AddStringToObject(o, "machineID", "trampoline-1");
    cJSON_AddStringToObject(o, "machineName", "Trampoline");
    cJSON_AddBoolToObject(o, "claimed", false);
    cJSON_AddStringToObject(o, "courseID", SP1_COURSE_ID);
    cJSON_AddStringToObject(o, "courseName", SP1_COURSE_NAME);
    cJSON_AddStringToObject(o, "courseUnits", "jumps");
    cJSON_AddStringToObject(o, "courseResult", finished ? "finished" : "dnf");
    cJSON_AddNumberToObject(o, "courseTimeSeconds", dur);
    cJSON_AddNumberToObject(o, "courseProgressPercent", progress);
    cJSON_AddNumberToObject(o, "courseDistanceUnits", (double)p->count);
    cJSON_AddNumberToObject(o, "courseMultiplier", 1);
    cJSON_AddNumberToObject(o, "courseLengthUnits", (double)SP1_COURSE_JUMPS);
    cJSON_AddStringToObject(o, "courseLengthUnit", "jumps");
    cJSON_AddBoolToObject(o, "courseWasPB", false);
    cJSON_AddStringToObject(o, "createdAt", ended);
    char *text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return text;
}

static void pending_remove_uuid(const char *session_uuid)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_pending_count; i++) {
        if (!strcmp(s_pending[i].session_uuid, session_uuid)) {
            memmove(&s_pending[i], &s_pending[i + 1],
                    (size_t)(s_pending_count - i - 1) * sizeof(s_pending[0]));
            s_pending_count--;
            persist_pending_locked();
            break;
        }
    }
    xSemaphoreGive(s_lock);
}

static bool ensure_guest_athlete(const sp1_pending_session_t *p)
{
    snprintf(s_post_buf, sizeof(s_post_buf),
             "{\"id\":\"%s\",\"displayName\":\"%s\",\"guest\":true,\"claimed\":false}",
             p->athlete_id, p->athlete_name[0] ? p->athlete_name : "Guest");
    int status = http_json("POST", "/api/athletes", s_post_buf, s_resp, sizeof(s_resp));
    if (status >= 200 && status < 300) {
        ESP_LOGI(TAG, "guest athlete ensured: %s (%s)", p->athlete_name, p->athlete_id);
        return true;
    }
    if (status == 409) return true;  /* already registered on the Mini */
    ESP_LOGW(TAG, "guest athlete %s ensure: HTTP %d (%s)", p->athlete_id, status, s_resp);
    return status < 0;  /* transport error: keep for retry; 4xx: let session fail too */
}

static void flush_pending(void)
{
    s_last_flush_ms = now_ms();
    if (!muse_wifi_connected()) return;
    for (;;) {
        sp1_pending_session_t item;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_pending_count <= 0) {
            xSemaphoreGive(s_lock);
            break;
        }
        item = s_pending[0];
        xSemaphoreGive(s_lock);

        if (item.is_guest) {
            bool ok = ensure_guest_athlete(&item);
            if (!ok) {
                /* Keep the queue when the network failed; a 4xx athlete
                 * refusal is retried with the session below. */
                if (!muse_wifi_connected()) break;
            }
        }
        char *json = build_session_json(&item);
        if (!json) {
            ESP_LOGW(TAG, "session %s: out of memory building JSON", item.session_uuid);
            break;
        }
        int status = http_json("POST", "/api/sessions", json, s_resp, sizeof(s_resp));
        cJSON_free(json);
        if (status >= 200 && status < 300) {
            ESP_LOGI(TAG, "session %s posted for %s: %u bounces, %.1f s, HTTP %d, pending %d",
                     item.session_uuid, item.athlete_name, (unsigned)item.count,
                     item.duration_ms / 1000.0, status,
                     s_pending_count > 0 ? s_pending_count - 1 : 0);
            pending_remove_uuid(item.session_uuid);
            notify_ui();
            continue;
        }
        if (status >= 400 && status < 500) {
            ESP_LOGW(TAG, "session %s rejected by Mini: HTTP %d (%s) — dropped",
                     item.session_uuid, status, s_resp);
            pending_remove_uuid(item.session_uuid);
            continue;
        }
        ESP_LOGW(TAG, "session %s not sent: HTTP %d — kept for next reconnect",
                 item.session_uuid, status);
        break;
    }
}

/* ---- Worker task ---- */

static void identity_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "worker ready: base %s, %d cached athlete(s), %d pending, internal free %u",
             s_base_url, s_athlete_count, s_pending_count,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    bool was_wifi = false;
    uint32_t last_periodic_ms = 0;
    for (;;) {
        uint8_t cmd = 0;
        bool got = xQueueReceive(s_cmds, &cmd, pdMS_TO_TICKS(2000)) == pdTRUE;
        bool wifi = muse_wifi_connected();
        if (wifi && !was_wifi) {
            ESP_LOGI(TAG, "Wi-Fi up — refreshing athletes and flushing %d pending",
                     s_pending_count);
            fetch_athletes();
            flush_pending();
        } else if (!wifi && was_wifi) {
            ESP_LOGI(TAG, "Wi-Fi down — sessions stay queued");
        }
        was_wifi = wifi;

        if (got) {
            if (cmd == CMD_REFRESH) {
                if (!muse_wifi_connected()) muse_wifi_nap(false);
                fetch_athletes();
            } else if (cmd == CMD_FLUSH) {
                flush_pending();
            } else if (cmd == CMD_VERIFY) {
                verify_pending();
            }
        }
        uint32_t now = now_ms();
        if (!got && wifi && now - last_periodic_ms >= 5000) {
            last_periodic_ms = now;
            if (s_pending_count > 0 && now - s_last_flush_ms >= 5000) {
                flush_pending();
            } else {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                int n = s_athlete_count;
                xSemaphoreGive(s_lock);
                if (n == 0) fetch_athletes();
            }
        }
    }
}

/* ---- Public API ---- */

void sp1_identity_set_ui_notify(void (*fn)(void))
{
    s_ui_notify = fn;
}

int sp1_identity_athletes(sp1_athlete_t *out, int max)
{
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_athlete_count < max ? s_athlete_count : max;
    if (n > 0 && out) memcpy(out, s_athletes, (size_t)n * sizeof(out[0]));
    xSemaphoreGive(s_lock);
    return n;
}

int sp1_identity_athlete_count(void)
{
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_athlete_count;
    xSemaphoreGive(s_lock);
    return n;
}

bool sp1_identity_request_refresh(void)
{
    if (!s_cmds) return false;
    uint8_t cmd = CMD_REFRESH;
    return xQueueSend(s_cmds, &cmd, 0) == pdTRUE;
}

bool sp1_identity_fetch_ok(void)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = s_fetch_ok;
    xSemaphoreGive(s_lock);
    return ok;
}

const char *sp1_identity_guest_id(void)
{
    return s_guest_id;
}

bool sp1_identity_last_selection(char *id, int id_cap, char *name, int name_cap,
                                 bool *is_guest)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool have = s_last_id[0] != 0;
    if (have) {
        if (id && id_cap) strlcpy(id, s_last_id, (size_t)id_cap);
        if (name && name_cap) strlcpy(name, s_last_name, (size_t)name_cap);
        if (is_guest) *is_guest = s_last_guest;
    }
    xSemaphoreGive(s_lock);
    return have;
}

void sp1_identity_remember_selection(const char *id, const char *name, bool is_guest)
{
    if (!s_lock || !id || !id[0]) return;
    char save_id[40], save_name[40];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_last_id, id, sizeof(s_last_id));
    strlcpy(s_last_name, name && name[0] ? name : "Guest", sizeof(s_last_name));
    s_last_guest = is_guest;
    strlcpy(save_id, s_last_id, sizeof(save_id));
    strlcpy(save_name, s_last_name, sizeof(save_name));
    xSemaphoreGive(s_lock);
    save_string(KEY_LAST_ID, save_id);
    save_string(KEY_LAST_NAME, save_name);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, KEY_LAST_GUEST, is_guest ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "selection remembered: %s (%s)%s", save_name, save_id,
             is_guest ? " guest" : "");
}

bool sp1_identity_request_verify(const char *athlete_id, const char *pin)
{
    if (!s_lock || !s_cmds || !athlete_id || !pin) return false;
    if (strlen(pin) != 4) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_verify_id, athlete_id, sizeof(s_verify_id));
    strlcpy(s_verify_pin, pin, sizeof(s_verify_pin));
    s_verify_seq++;
    s_verify_state = SP1_VERIFY_WORKING;
    xSemaphoreGive(s_lock);
    uint8_t cmd = CMD_VERIFY;
    bool queued = xQueueSend(s_cmds, &cmd, 0) == pdTRUE;
    if (!queued) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_verify_state = SP1_VERIFY_OFFLINE;
        xSemaphoreGive(s_lock);
        notify_ui();
    }
    return queued;
}

sp1_verify_state_t sp1_identity_poll_verify(void)
{
    if (!s_lock) return SP1_VERIFY_IDLE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    sp1_verify_state_t st = s_verify_state;
    if (st == SP1_VERIFY_OK || st == SP1_VERIFY_WRONG_PIN || st == SP1_VERIFY_OFFLINE) {
        s_verify_state = SP1_VERIFY_IDLE;
    }
    xSemaphoreGive(s_lock);
    return st;
}

void sp1_identity_reset_verify(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_verify_seq++;
    s_verify_state = SP1_VERIFY_IDLE;
    s_verify_pin[0] = 0;
    xSemaphoreGive(s_lock);
}

bool sp1_identity_verify_busy(void)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool busy = s_verify_state == SP1_VERIFY_WORKING;
    xSemaphoreGive(s_lock);
    return busy;
}

void sp1_identity_enqueue_session(const char *athlete_id, const char *athlete_name,
                                  bool is_guest, uint32_t duration_ms,
                                  uint32_t count, int32_t peak_mg,
                                  int64_t started_s, int64_t ended_s)
{
    if (!s_lock) return;
    sp1_pending_session_t item;
    memset(&item, 0, sizeof(item));
    make_uuid(item.session_uuid);
    if (!athlete_id || !athlete_id[0]) {
        athlete_id = s_guest_id;
        athlete_name = "Guest";
        is_guest = true;
    }
    strlcpy(item.athlete_id, athlete_id, sizeof(item.athlete_id));
    strlcpy(item.athlete_name, athlete_name && athlete_name[0] ? athlete_name : "Athlete",
            sizeof(item.athlete_name));
    item.is_guest = is_guest;
    item.duration_ms = duration_ms;
    item.count = count;
    item.peak_mg = peak_mg;
    item.started_s = started_s;
    item.ended_s = ended_s;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_pending_count >= SP1_IDENTITY_MAX_PENDING) {
        memmove(&s_pending[0], &s_pending[1],
                (size_t)(s_pending_count - 1) * sizeof(s_pending[0]));
        s_pending_count--;
        ESP_LOGW(TAG, "pending queue full — dropped oldest queued session");
    }
    s_pending[s_pending_count++] = item;
    int queued = s_pending_count;
    persist_pending_locked();
    xSemaphoreGive(s_lock);

    ESP_LOGI(TAG, "session %s queued for %s: %u bounces, %.1f s, guest=%d, pending %d",
             item.session_uuid, item.athlete_name, (unsigned)count,
             duration_ms / 1000.0, is_guest ? 1 : 0, queued);
    uint8_t cmd = CMD_FLUSH;
    if (s_cmds) xQueueSend(s_cmds, &cmd, 0);
}

int sp1_identity_pending_count(void)
{
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_pending_count;
    xSemaphoreGive(s_lock);
    return n;
}

const char *sp1_identity_base_url(void)
{
    return s_base_url;
}

esp_err_t sp1_identity_start(void)
{
    if (s_lock && s_cmds) return ESP_OK;
    s_lock = xSemaphoreCreateMutex();
    s_cmds = xQueueCreate(8, sizeof(uint8_t));
    if (!s_lock || !s_cmds) return ESP_FAIL;

    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_flash_init: %s", esp_err_to_name(err));
    }
    memset(s_athletes, 0, sizeof(s_athletes));
    memset(s_pending, 0, sizeof(s_pending));
    memset(s_base_url, 0, sizeof(s_base_url));
    memset(s_guest_id, 0, sizeof(s_guest_id));
    memset(s_last_id, 0, sizeof(s_last_id));
    memset(s_last_name, 0, sizeof(s_last_name));

    if (!load_string(KEY_BASE, s_base_url, sizeof(s_base_url))) {
        strlcpy(s_base_url, SP1_IDENTITY_MINI_URL_DEFAULT, sizeof(s_base_url));
    }
    size_t blen = strlen(s_base_url);
    while (blen > 0 && s_base_url[blen - 1] == '/') s_base_url[--blen] = 0;

    if (!load_string(KEY_GUEST, s_guest_id, sizeof(s_guest_id)) ||
        strlen(s_guest_id) < 8) {
        make_uuid(s_guest_id);
        save_string(KEY_GUEST, s_guest_id);
    }

    athlete_blob_t *ab = heap_caps_malloc(sizeof(*ab),
                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    pending_blob_t *pb = heap_caps_malloc(sizeof(*pb),
                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        if (ab) {
            size_t sz = sizeof(*ab);
            if (nvs_get_blob(h, KEY_ATHLETES, ab, &sz) == ESP_OK &&
                sz == sizeof(*ab) && ab->version == BLOB_VERSION) {
                int n = ab->n < 0 ? 0 : (ab->n > SP1_IDENTITY_MAX_ATHLETES
                                            ? SP1_IDENTITY_MAX_ATHLETES : ab->n);
                memcpy(s_athletes, ab->list, (size_t)n * sizeof(s_athletes[0]));
                s_athlete_count = n;
            }
        }
        if (pb) {
            size_t sz = sizeof(*pb);
            if (nvs_get_blob(h, KEY_PENDING, pb, &sz) == ESP_OK &&
                sz == sizeof(*pb) && pb->version == BLOB_VERSION) {
                int n = pb->n < 0 ? 0 : (pb->n > SP1_IDENTITY_MAX_PENDING
                                            ? SP1_IDENTITY_MAX_PENDING : pb->n);
                memcpy(s_pending, pb->list, (size_t)n * sizeof(s_pending[0]));
                s_pending_count = n;
            }
        }
        uint8_t lg = 0;
        if (nvs_get_u8(h, KEY_LAST_GUEST, &lg) == ESP_OK) s_last_guest = lg != 0;
        nvs_close(h);
    }
    if (ab) heap_caps_free(ab);
    if (pb) heap_caps_free(pb);
    load_string(KEY_LAST_ID, s_last_id, sizeof(s_last_id));
    load_string(KEY_LAST_NAME, s_last_name, sizeof(s_last_name));

    ESP_LOGI(TAG, "ready: base %s, %d cached athletes, %d pending, guest %s",
             s_base_url, s_athlete_count, s_pending_count, s_guest_id);

    BaseType_t ok = xTaskCreatePinnedToCore(identity_task, "sp1_ident", 6144, NULL,
                                            3, NULL, 0);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "worker task create failed");
        return ESP_FAIL;
    }
    return ESP_OK;
}
