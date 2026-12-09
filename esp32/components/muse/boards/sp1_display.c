/* SP1 display surface: card overlay + persistent status.
 * See sp1_display.h. Card/status storage in PSRAM BSS: internal RAM
 * is the scarce resource on this board. */
#include "sp1_display.h"
#include <stdio.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "muse_state.h" /* wake screen for a card */
#include "muse_ui.h"    /* muse_ui_run_in_lvgl */
#include "muse_voice.h" /* chirp */
#include "nvs.h"
#include "nvs_flash.h"
#include "sp1_gesture.h"

static const char *TAG = "sp1-display";
#define NVS_NS "sp1"
#define NVS_KEY_STATUS "disp_status"

typedef struct {
    sp1_card_t card;
    uint32_t expires_uptime_s; /* 0 = no expiry */
} queued_card_t;

static SemaphoreHandle_t s_lock;
/* Queue: [0] is showing (newest), rest wait beneath. */
EXT_RAM_BSS_ATTR static queued_card_t s_queue[SP1_CARD_MAX];
static int s_depth;
EXT_RAM_BSS_ATTR static sp1_display_status_t s_status;

static uint32_t now_s(void) { return (uint32_t)(esp_timer_get_time() / 1000000); }

/* ---- Card overlay (LVGL task only) ---- */
static lv_obj_t *s_card_obj;
static lv_obj_t *s_card_title;
static lv_obj_t *s_card_body;
static lv_obj_t *s_card_hint;
static bool s_gesture_down;
static lv_point_t s_gesture_start;
static uint32_t s_gesture_t0_ms;

static uint32_t severity_color(sp1_severity_t sev)
{
    switch (sev) {
    case SP1_SEV_OK: return 0x6ff0bf;
    case SP1_SEV_WARN: return 0xffb45c;
    case SP1_SEV_ALERT: return 0xff5c5c;
    default: return 0x8ecae6;
    }
}

static const char *icon_symbol(const char *icon)
{
    if (!strcmp(icon, "bell")) return LV_SYMBOL_BELL;
    if (!strcmp(icon, "warn")) return LV_SYMBOL_WARNING;
    if (!strcmp(icon, "ok")) return LV_SYMBOL_OK;
    if (!strcmp(icon, "home")) return LV_SYMBOL_HOME;
    if (!strcmp(icon, "info")) return LV_SYMBOL_EYE_OPEN;
    return "";
}

static void card_gesture_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    if (indev) lv_indev_get_point(indev, &pt);
    if (code == LV_EVENT_PRESSED) {
        s_gesture_down = true;
        s_gesture_start = pt;
        s_gesture_t0_ms = (uint32_t)(esp_timer_get_time() / 1000);
        return;
    }
    if (!s_gesture_down || code != LV_EVENT_RELEASED) {
        if (code == LV_EVENT_PRESS_LOST) s_gesture_down = false;
        return;
    }
    s_gesture_down = false;
    uint32_t dt = (uint32_t)(esp_timer_get_time() / 1000) - s_gesture_t0_ms;
    sp1_gesture_t g = sp1_gesture_classify(pt.x - s_gesture_start.x,
                                           pt.y - s_gesture_start.y, dt);
    if (g == SP1_GESTURE_TAP || g == SP1_GESTURE_SWIPE_DOWN) {
        ESP_LOGI(TAG, "card dismissed by %s", sp1_gesture_name(g));
        sp1_display_card_dismiss();
    }
}

static void card_build(void)
{
    s_card_obj = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_card_obj, LV_PCT(92), LV_SIZE_CONTENT);
    lv_obj_align(s_card_obj, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(s_card_obj, lv_color_hex(0x1a1530), 0);
    lv_obj_set_style_bg_opa(s_card_obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_card_obj, 24, 0);
    lv_obj_set_style_border_width(s_card_obj, 3, 0);
    lv_obj_set_style_pad_all(s_card_obj, 24, 0);
    lv_obj_set_flex_flow(s_card_obj, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_card_obj, 14, 0);
    lv_obj_clear_flag(s_card_obj, LV_OBJ_FLAG_SCROLLABLE);
    static const lv_event_code_t codes[] = {
        LV_EVENT_PRESSED, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST,
    };
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++)
        lv_obj_add_event_cb(s_card_obj, card_gesture_event, codes[i], NULL);

    s_card_title = lv_label_create(s_card_obj);
    lv_obj_set_width(s_card_title, LV_PCT(100));
    lv_label_set_long_mode(s_card_title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_card_title, &lv_font_montserrat_28, 0);

    s_card_body = lv_label_create(s_card_obj);
    lv_obj_set_width(s_card_body, LV_PCT(100));
    lv_label_set_long_mode(s_card_body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_card_body, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_card_body, lv_color_white(), 0);

    s_card_hint = lv_label_create(s_card_obj);
    lv_obj_set_style_text_font(s_card_hint, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_card_hint, lv_color_hex(0x8b84a8), 0);
}

static void card_update_lvgl(const char *arg)
{
    (void)arg;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int depth = s_depth;
    queued_card_t top;
    if (depth > 0) top = s_queue[0];
    xSemaphoreGive(s_lock);
    if (depth == 0) {
        if (s_card_obj) lv_obj_add_flag(s_card_obj, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (!s_card_obj) card_build();
    uint32_t color = severity_color(top.card.severity);
    lv_obj_set_style_border_color(s_card_obj, lv_color_hex(color), 0);
    const char *sym = icon_symbol(top.card.icon);
    if (sym[0]) {
        lv_label_set_text_fmt(s_card_title, "%s %s", sym, top.card.title);
    } else {
        lv_label_set_text(s_card_title, top.card.title);
    }
    lv_obj_set_style_text_color(s_card_title, lv_color_hex(color), 0);
    lv_label_set_text(s_card_body, top.card.body);
    lv_obj_set_flag(s_card_body, LV_OBJ_FLAG_HIDDEN, !top.card.body[0]);
    if (depth > 1) {
        lv_label_set_text_fmt(s_card_hint, "tap to dismiss (%d more)",
                              depth - 1);
    } else {
        lv_label_set_text(s_card_hint, "tap to dismiss");
    }
    lv_obj_clear_flag(s_card_obj, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_card_obj);
}

static void card_post(void)
{
    muse_state_set_asleep(false);
    muse_ui_run_in_lvgl(card_update_lvgl, "card");
}

/* ---- Cards ---- */
int sp1_display_card_push(const sp1_card_t *card)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* Same id replaces in place (and jumps to top). */
    if (card->id[0]) {
        for (int i = 0; i < s_depth; i++) {
            if (!strcmp(s_queue[i].card.id, card->id)) {
                memmove(&s_queue[i], &s_queue[i + 1],
                        (s_depth - i - 1) * sizeof(s_queue[0]));
                s_depth--;
                break;
            }
        }
    }
    if (s_depth == SP1_CARD_MAX) s_depth--; /* drop oldest (bottom) */
    memmove(&s_queue[1], &s_queue[0], s_depth * sizeof(s_queue[0]));
    s_queue[0].card = *card;
    s_queue[0].expires_uptime_s =
        card->ttl_s ? now_s() + card->ttl_s : 0;
    s_depth++;
    int depth = s_depth;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "card push id=%s title=%s ttl=%u depth=%d",
             card->id, card->title, (unsigned)card->ttl_s, depth);
    if (card->chime) muse_voice_request_chirp();
    card_post();
    return depth;
}

int sp1_display_card_dismiss(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_depth > 0) {
        memmove(&s_queue[0], &s_queue[1],
                (s_depth - 1) * sizeof(s_queue[0]));
        s_depth--;
    }
    int depth = s_depth;
    xSemaphoreGive(s_lock);
    card_post();
    return depth;
}

int sp1_display_card_clear(const char *id)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (id && id[0]) {
        for (int i = 0; i < s_depth; i++) {
            if (!strcmp(s_queue[i].card.id, id)) {
                memmove(&s_queue[i], &s_queue[i + 1],
                        (s_depth - i - 1) * sizeof(s_queue[0]));
                s_depth--;
                break;
            }
        }
    } else {
        s_depth = 0;
    }
    int depth = s_depth;
    xSemaphoreGive(s_lock);
    card_post();
    return depth;
}

int sp1_display_card_depth(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int depth = s_depth;
    xSemaphoreGive(s_lock);
    return depth;
}

bool sp1_display_card_visible(void) { return sp1_display_card_depth() > 0; }

/* ---- Status (persisted) ---- */
static void status_persist_locked(void)
{
    /* title\nline1\nline2... in one blob, capped. */
    char buf[640];
    int off = snprintf(buf, sizeof(buf), "%s", s_status.title);
    for (int i = 0; i < s_status.n_lines && off < (int)sizeof(buf) - 2; i++) {
        off += snprintf(buf + off, sizeof(buf) - off, "\n%s",
                        s_status.lines[i]);
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (s_status.set) {
            nvs_set_blob(h, NVS_KEY_STATUS, buf, strlen(buf) + 1);
        } else {
            nvs_erase_key(h, NVS_KEY_STATUS);
        }
        nvs_commit(h);
        nvs_close(h);
    }
}

void sp1_display_status_set(const char *title, const char *const *lines,
                            int n_lines)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_status, 0, sizeof(s_status));
    strlcpy(s_status.title, title ? title : "Status",
            sizeof(s_status.title));
    if (n_lines > SP1_STATUS_LINES_MAX) n_lines = SP1_STATUS_LINES_MAX;
    for (int i = 0; i < n_lines; i++) {
        strlcpy(s_status.lines[i], lines[i] ? lines[i] : "",
                sizeof(s_status.lines[i]));
    }
    s_status.n_lines = n_lines;
    s_status.updated_uptime_s = now_s();
    s_status.set = true;
    status_persist_locked();
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "status set: %s (%d lines)", s_status.title, n_lines);
}

void sp1_display_status_clear(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_status, 0, sizeof(s_status));
    status_persist_locked();
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "status cleared");
}

void sp1_display_status_get(sp1_display_status_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}

static void status_restore(void)
{
    char buf[640];
    size_t len = sizeof(buf);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    esp_err_t err = nvs_get_blob(h, NVS_KEY_STATUS, buf, &len);
    nvs_close(h);
    if (err != ESP_OK || len == 0) return;
    buf[sizeof(buf) - 1] = '\0';
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_status, 0, sizeof(s_status));
    char *save = NULL;
    char *tok = strtok_r(buf, "\n", &save);
    if (tok) {
        strlcpy(s_status.title, tok, sizeof(s_status.title));
        while ((tok = strtok_r(NULL, "\n", &save)) &&
               s_status.n_lines < SP1_STATUS_LINES_MAX) {
            strlcpy(s_status.lines[s_status.n_lines++], tok,
                    sizeof(s_status.lines[0]));
        }
        s_status.set = true;
    }
    xSemaphoreGive(s_lock);
    if (s_status.set)
        ESP_LOGI(TAG, "status restored from NVS: %s", s_status.title);
}

/* TTL expiry tick. */
static void display_task(void *arg)
{
    (void)arg;
    /* PSRAM stack: no flash/NVS here (restore ran in start()). */
    ESP_LOGI(TAG, "display surface ready: card queue %d, status %s",
             SP1_CARD_MAX, s_status.set ? s_status.title : "(none)");
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(500));
        uint32_t now = now_s();
        bool changed = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = s_depth - 1; i >= 0; i--) {
            if (s_queue[i].expires_uptime_s &&
                now >= s_queue[i].expires_uptime_s) {
                ESP_LOGI(TAG, "card expired id=%s title=%s",
                         s_queue[i].card.id, s_queue[i].card.title);
                memmove(&s_queue[i], &s_queue[i + 1],
                        (s_depth - i - 1) * sizeof(s_queue[0]));
                s_depth--;
                changed = true;
            }
        }
        xSemaphoreGive(s_lock);
        if (changed) card_post();
    }
}

esp_err_t sp1_display_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_FAIL;
    if (nvs_flash_init() == ESP_OK) status_restore();
    return xTaskCreatePinnedToCoreWithCaps(
               display_task, "sp1_disp", 3072, NULL, 4, NULL, 1,
               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS
               ? ESP_OK : ESP_FAIL;
}
