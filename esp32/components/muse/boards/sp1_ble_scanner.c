/* SP1 BLE scanner service. See sp1_ble_scanner.h.
 *
 * One task, duty-cycled: SP1_BLE_SCAN_MS active scan (60 ms interval /
 * 50 ms window, scan responses give names), SP1_BLE_REST_MS rest.
 * Shares the one NimBLE host with phone-setup advertising: discovery
 * and advertising coexist, and bursts are short, so pairing is not
 * starved. No connections are made.
 *
 * Table: dedup by address, cap SP1_BLE_TABLE_MAX, evict
 * least-recently-seen. seen_count counts scan cycles a device was
 * present in. Status is on-demand only; serial logs are one summary
 * line per cycle plus first sightings (tag sp1-ble). */
#include "sp1_ble_scanner.h"
#include <string.h>
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR */
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sp1_trampoline.h" /* workout state: auto-pause */

static const char *TAG = "sp1-ble";
#define NVS_NS "sp1"
#define NVS_KEY "ble_scan"

static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_scan_done;
static bool s_enabled;
static bool s_scanning_now;
static bool s_paused_workout;
/* PSRAM: internal RAM is the scarce resource on this board
 * (observer buffers + I2S DMA); the table is ~3.3 KB. */
EXT_RAM_BSS_ATTR static sp1_ble_device_t s_table[SP1_BLE_TABLE_MAX];
static int s_table_n;
static uint32_t s_devices_total;
static uint32_t s_reports_total;
static uint32_t s_cycles;
static uint32_t s_last_scan_s;
/* Addrs seen in the burst in flight (for seen_count + new-device log).
 * Only the NimBLE host task (scan_event) and scanner task touch it,
 * never concurrently: the burst is over before the task reads it. */
EXT_RAM_BSS_ATTR static uint8_t s_cycle_addrs[SP1_BLE_TABLE_MAX][6];
static int s_cycle_n;
static uint32_t s_cycle_reports;

static uint32_t now_s(void) { return (uint32_t)(esp_timer_get_time() / 1000000); }

static void fmt_addr(const uint8_t a[6], char out[18])
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
             a[5], a[4], a[3], a[2], a[1], a[0]);
}

/* Caller holds s_lock. Returns index, or -1 if table full of newer. */
static int table_find_or_add(const uint8_t addr[6], bool *is_new)
{
    for (int i = 0; i < s_table_n; i++) {
        if (memcmp(s_table[i].addr, addr, 6) == 0) {
            *is_new = false;
            return i;
        }
    }
    *is_new = true;
    if (s_table_n < SP1_BLE_TABLE_MAX) {
        int i = s_table_n++;
        memset(&s_table[i], 0, sizeof(s_table[i]));
        memcpy(s_table[i].addr, addr, 6);
        return i;
    }
    /* Evict least-recently-seen. */
    int oldest = 0;
    for (int i = 1; i < s_table_n; i++) {
        if (s_table[i].last_seen_uptime_s < s_table[oldest].last_seen_uptime_s)
            oldest = i;
    }
    memset(&s_table[oldest], 0, sizeof(s_table[oldest]));
    memcpy(s_table[oldest].addr, addr, 6);
    return oldest;
}

static int scan_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        xSemaphoreGive(s_scan_done);
        return 0;
    }
    if (event->type != BLE_GAP_EVENT_DISC) return 0;
    s_cycle_reports++;

    struct ble_hs_adv_fields f;
    char name[32] = {0};
    if (ble_hs_adv_parse_fields(&f, event->disc.data,
                                event->disc.length_data) == 0 &&
        f.name && f.name_len) {
        size_t len = f.name_len < sizeof(name) - 1 ? f.name_len
                                                   : sizeof(name) - 1;
        memcpy(name, f.name, len);
    }

    bool in_cycle = false;
    for (int i = 0; i < s_cycle_n; i++) {
        if (memcmp(s_cycle_addrs[i], event->disc.addr.val, 6) == 0) {
            in_cycle = true;
            break;
        }
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool is_new;
    int idx = table_find_or_add(event->disc.addr.val, &is_new);
    sp1_ble_device_t *d = &s_table[idx];
    d->addr_type = event->disc.addr.type;
    d->rssi = event->disc.rssi;
    if (event->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND ||
        event->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND)
        d->connectable = true;
    if (name[0]) memcpy(d->name, name, sizeof(d->name));
    d->last_seen_uptime_s = now_s();
    if (!in_cycle) {
        d->seen_count++;
        if (s_cycle_n < SP1_BLE_TABLE_MAX) {
            memcpy(s_cycle_addrs[s_cycle_n++], event->disc.addr.val, 6);
        }
    }
    if (is_new) s_devices_total++;
    xSemaphoreGive(s_lock);

    if (is_new) {
        char a[18];
        fmt_addr(event->disc.addr.val, a);
        ESP_LOGI(TAG, "new device %s rssi %d%s%s", a, event->disc.rssi,
                 name[0] ? " name " : "", name);
    }
    return 0;
}

static bool workout_active(void)
{
    return sp1_trampoline_state() != SP1_IDLE;
}

/* One burst. Returns NimBLE rc (0 ok). */
static int scan_burst(void)
{
    uint8_t own;
    int rc = ble_hs_id_infer_auto(0, &own);
    if (rc != 0) return rc;
    struct ble_gap_disc_params p = {
        .itvl = BLE_GAP_SCAN_ITVL_MS(60),
        .window = BLE_GAP_SCAN_WIN_MS(50),
        .filter_duplicates = 0,
        .passive = 0, /* active: scan responses carry names */
    };
    s_cycle_n = 0;
    s_cycle_reports = 0;
    xSemaphoreTake(s_scan_done, 0);
    rc = ble_gap_disc(own, SP1_BLE_SCAN_MS, &p, scan_event, NULL);
    if (rc != 0) return rc;
    /* Wake early if toggled off or a workout starts mid-burst. */
    uint32_t waited = 0;
    while (waited < SP1_BLE_SCAN_MS + 2000) {
        if (xSemaphoreTake(s_scan_done, pdMS_TO_TICKS(250)) == pdTRUE)
            break;
        waited += 250;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool stop = !s_enabled;
        xSemaphoreGive(s_lock);
        if (stop || workout_active()) {
            if (ble_gap_disc_active()) ble_gap_disc_cancel();
            xSemaphoreTake(s_scan_done, pdMS_TO_TICKS(1000));
            break;
        }
    }
    if (ble_gap_disc_active()) ble_gap_disc_cancel();
    return 0;
}

static void scanner_task(void *arg)
{
    (void)arg;
    /* PSRAM stack: no flash/NVS access from this task (toggle was
     * read in sp1_ble_scanner_start on the caller's stack). */
    ESP_LOGI(TAG, "BLE scanner ready: %s (duty %u ms scan / %u ms rest, "
                  "active, auto-pause during workout)",
             s_enabled ? "ON (persisted)" : "off",
             (unsigned)SP1_BLE_SCAN_MS, (unsigned)SP1_BLE_REST_MS);

    for (;;) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool enabled = s_enabled;
        xSemaphoreGive(s_lock);
        bool paused = enabled && workout_active();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_paused_workout = paused;
        xSemaphoreGive(s_lock);

        if (!enabled || paused || !ble_hs_synced()) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_scanning_now = true;
        xSemaphoreGive(s_lock);
        int rc = scan_burst();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_scanning_now = false;
        if (rc == 0) {
            s_cycles++;
            s_reports_total += s_cycle_reports;
            s_last_scan_s = now_s();
        }
        int table_n = s_table_n;
        xSemaphoreGive(s_lock);
        if (rc == 0) {
            ESP_LOGI(TAG, "scan cycle %u: %d devices this burst, "
                          "%u reports, table %d, total unique %u",
                     (unsigned)s_cycles, s_cycle_n,
                     (unsigned)s_cycle_reports, table_n,
                     (unsigned)s_devices_total);
        } else {
            ESP_LOGW(TAG, "scan burst rc=%d (retry next cycle)", rc);
        }
        /* Rest, but wake promptly on toggle-off/on or workout end. */
        for (uint32_t rested = 0; rested < SP1_BLE_REST_MS; rested += 500) {
            vTaskDelay(pdMS_TO_TICKS(500));
            xSemaphoreTake(s_lock, portMAX_DELAY);
            bool en = s_enabled;
            xSemaphoreGive(s_lock);
            if (!en || workout_active()) break;
        }
    }
}

esp_err_t sp1_ble_scanner_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_scan_done = xSemaphoreCreateBinary();
    if (!s_lock || !s_scan_done) return ESP_FAIL;
    /* Persisted toggle, read here (internal stack): the scanner task
     * itself runs on a PSRAM stack and must not touch flash. NVS may
     * already be up; nvs_flash_init is safe to call again. No erase:
     * if the layout changed, muse_settings owns that decision. */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_OK) {
        nvs_handle_t h;
        if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
            uint8_t v = 0;
            if (nvs_get_u8(h, NVS_KEY, &v) == ESP_OK) s_enabled = v != 0;
            nvs_close(h);
        }
    } else {
        ESP_LOGW(TAG, "nvs_flash_init %s; toggle defaults off",
                 esp_err_to_name(err));
    }
    /* PSRAM stack: internal RAM is what link.register starves on. */
    return xTaskCreatePinnedToCoreWithCaps(
               scanner_task, "sp1_ble", 4096, NULL, 4, NULL, 1,
               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS
               ? ESP_OK : ESP_FAIL;
}

bool sp1_ble_scanner_set_enabled(bool on)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_enabled = on;
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, NVS_KEY, on ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    } else {
        ESP_LOGW(TAG, "toggle not persisted (NVS open failed)");
    }
    ESP_LOGI(TAG, "BLE repeater %s", on ? "ON" : "OFF");
    return on;
}

bool sp1_ble_scanner_enabled(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool on = s_enabled;
    xSemaphoreGive(s_lock);
    return on;
}

void sp1_ble_scanner_status(sp1_ble_status_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    out->enabled = s_enabled;
    out->scanning_now = s_scanning_now;
    out->paused_workout = s_paused_workout;
    out->scan_ms = SP1_BLE_SCAN_MS;
    out->rest_ms = SP1_BLE_REST_MS;
    out->devices_seen_total = s_devices_total;
    out->reports_total = s_reports_total;
    out->scan_cycles = s_cycles;
    out->last_scan_uptime_s = s_last_scan_s;
    out->table_n = s_table_n;
    xSemaphoreGive(s_lock);
}

int sp1_ble_scanner_recent(sp1_ble_device_t *out, int max)
{
    /* Copy under lock, sort copy by last_seen desc (insertion, n<=64).
     * PSRAM heap, not a static: another ~3.3 KB of internal BSS is
     * what starved I2S DMA at audio init. */
    sp1_ble_device_t *tmp = heap_caps_malloc(
        SP1_BLE_TABLE_MAX * sizeof(tmp[0]), MALLOC_CAP_SPIRAM);
    if (!tmp) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_table_n;
    memcpy(tmp, s_table, n * sizeof(tmp[0]));
    xSemaphoreGive(s_lock);
    for (int i = 1; i < n; i++) {
        sp1_ble_device_t v = tmp[i];
        int j = i - 1;
        while (j >= 0 && tmp[j].last_seen_uptime_s < v.last_seen_uptime_s) {
            tmp[j + 1] = tmp[j];
            j--;
        }
        tmp[j + 1] = v;
    }
    if (n > max) n = max;
    memcpy(out, tmp, n * sizeof(out[0]));
    heap_caps_free(tmp);
    return n;
}
