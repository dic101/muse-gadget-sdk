/* SP1 trampoline workout service: QMI8658 polling task (~100 Hz,
 * +/-4 g / 125 Hz ODR) running the frozen v1 recipe inside the slice-3
 * workout state machine, plus the AMOLED workout overlay and the
 * session-summary typed turn to Matty.
 *
 * Counting only accumulates in SP1_COUNTING: handling while idle or
 * paused never counts. Priority 7: above the input task (6). */
#include "sp1_trampoline.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "muse_chat.h"    /* muse_hatch_text_turn: summary to Matty */
#include "muse_pmu.h"     /* battery for trampoline.status */
#include "muse_state.h"   /* wake the screen for the workout overlay */
#include "muse_ui.h"      /* muse_ui_run_in_lvgl */
#include "muse_wifi.h"    /* Mini online/offline label in the picker */
#include "qmi8658_motion.h"
#include "sp1_display.h" /* card overlay takes precedence */
#include "sp1_gesture.h"
#include "sp1_identity.h" /* ChowGym #104: athlete picker + Mini sync */

static const char *TAG = "sp1";
static i2c_master_bus_handle_t s_bus;
static SemaphoreHandle_t s_lock;
static sp1_workout_t s_workout;
static sp1_history_entry_t s_history[SP1_HISTORY_MAX];
static int s_history_n;  /* valid entries, newest at [0] */

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ---- Workout overlay + idle swipe catcher (LVGL task only) ----
 * Slice 3.1 gestures: idle swipe UP from the bottom-edge strip starts
 * (transparent catcher there only, so stock face tap/hold-PTT and the
 * vertical volume drag above the strip are untouched); on the overlay
 * tap = pause/resume, swipe DOWN = stop. A swipe never also taps:
 * one classifier decides on release. */
static lv_obj_t *s_overlay;
static lv_obj_t *s_count_lbl;
static lv_obj_t *s_timer_lbl;
static lv_obj_t *s_state_lbl;
static lv_obj_t *s_overlay_hint;
static lv_obj_t *s_catcher;

static bool s_gesture_down;
static lv_point_t s_gesture_start;
static lv_point_t s_gesture_last;
static uint32_t s_gesture_t0_ms;

/* ---- Athlete picker + PIN flow (ChowGym #104, LVGL task only) ----
 * Idle swipe-up opens the picker instead of starting immediately: tap cycles
 * through the Mini's cached athletes plus Guest, swipe up picks (asking for
 * the 4-digit PIN when the athlete has one), swipe down cancels. The chosen
 * athlete is kept on the session and posted to the Mini when it ends. */
enum { FLOW_NONE = 0, FLOW_PICKER, FLOW_PIN };
static volatile int s_flow;
static char s_athlete_id[40];
static char s_athlete_name[40];
static bool s_athlete_is_guest;
static int64_t s_started_epoch;

static lv_obj_t *s_picker;
static lv_obj_t *s_picker_name, *s_picker_meta, *s_picker_hint;
static int s_pick_index;

static lv_obj_t *s_pin;
static lv_obj_t *s_pin_title, *s_pin_dots, *s_pin_msg;
static lv_obj_t *s_athlete_lbl;
static char s_pin_athlete_id[40];
static char s_pin_athlete_name[40];
static char s_pin_digits[5];
static int s_pin_len;
static bool s_pin_checking;
static char s_pin_note[80];
static lv_point_t s_pin_press_pt;

static void picker_open_lvgl(void);
static void picker_cycle_lvgl(void);
static void picker_confirm_lvgl(void);
static void picker_cancel_lvgl(void);
static void picker_build(void);
static void picker_update_lvgl(void);
static void pin_build(void);
static void pin_update_lvgl(void);
static void pin_sync_lvgl(void);
static void start_workout_lvgl(const char *id, const char *name, bool guest);
static void overlay_post(void);

static void gesture_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *target = lv_event_get_current_target(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    if (indev) lv_indev_get_point(indev, &pt);

    if (code == LV_EVENT_PRESSED) {
        s_gesture_down = true;
        s_gesture_start = s_gesture_last = pt;
        s_gesture_t0_ms = now_ms();
        return;
    }
    if (!s_gesture_down) return;
    if (code == LV_EVENT_PRESSING) {
        s_gesture_last = pt;
        return;
    }
    if (code == LV_EVENT_PRESS_LOST) {
        s_gesture_down = false;
        ESP_LOGI(TAG, "gesture: press lost, ignored");
        return;
    }
    if (code != LV_EVENT_RELEASED) return;
    s_gesture_down = false;
    s_gesture_last = pt;
    int dx = s_gesture_last.x - s_gesture_start.x;
    int dy = s_gesture_last.y - s_gesture_start.y;
    uint32_t dt = now_ms() - s_gesture_t0_ms;
    sp1_gesture_t g = sp1_gesture_classify(dx, dy, dt);
    sp1_status_t st;
    sp1_trampoline_status(&st);
    const char *target_name = target == s_catcher ? "idle-strip"
                            : target == s_picker ? "picker" : "overlay";
    ESP_LOGI(TAG, "gesture: %s dx=%d dy=%d dt=%u ms state=%s target=%s",
             sp1_gesture_name(g), dx, dy, (unsigned)dt,
             sp1_state_name(st.state), target_name);

    if (target == s_catcher) {
        if (g == SP1_GESTURE_SWIPE_UP && st.state == SP1_IDLE)
            picker_open_lvgl();
        return;
    }
    if (target == s_picker) {
        if (g == SP1_GESTURE_TAP) picker_cycle_lvgl();
        else if (g == SP1_GESTURE_SWIPE_UP) picker_confirm_lvgl();
        else if (g == SP1_GESTURE_SWIPE_DOWN) picker_cancel_lvgl();
        return;
    }
    /* Overlay: tap toggles pause/resume, swipe down stops (same
     * summary path as trampoline.stop). BOOT stays push-to-talk. */
    if (g == SP1_GESTURE_SWIPE_DOWN) {
        if (st.state != SP1_IDLE) sp1_trampoline_workout_stop();
    } else if (g == SP1_GESTURE_TAP) {
        if (st.state == SP1_COUNTING) sp1_trampoline_workout_pause();
        else if (st.state == SP1_PAUSED) sp1_trampoline_workout_resume();
    }
}

static void gesture_attach(lv_obj_t *obj)
{
    static const lv_event_code_t codes[] = {
        LV_EVENT_PRESSED, LV_EVENT_PRESSING,
        LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST,
    };
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++)
        lv_obj_add_event_cb(obj, gesture_event, codes[i], NULL);
}

static void catcher_build(void)
{
    s_catcher = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_catcher, LV_PCT(100), SP1_GESTURE_EDGE_STRIP_PX);
    lv_obj_align(s_catcher, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(s_catcher, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_catcher, 0, 0);
    lv_obj_set_style_pad_all(s_catcher, 0, 0);
    lv_obj_clear_flag(s_catcher, LV_OBJ_FLAG_SCROLLABLE);
    gesture_attach(s_catcher);

    lv_obj_t *hint = lv_label_create(s_catcher);
    lv_label_set_text(hint, "^ swipe up: pick athlete");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x5a6b7a), 0);
    lv_obj_clear_flag(hint, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -6);
}

static void overlay_build(void)
{
    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_overlay, 0, 0);
    lv_obj_set_style_pad_all(s_overlay, 0, 0);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);
    gesture_attach(s_overlay);

    s_state_lbl = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_state_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_state_lbl, lv_color_hex(0x8ecae6), 0);
    lv_obj_align(s_state_lbl, LV_ALIGN_TOP_MID, 0, 30);

    s_athlete_lbl = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_athlete_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_athlete_lbl, lv_color_hex(0xffd166), 0);
    lv_obj_align(s_athlete_lbl, LV_ALIGN_TOP_MID, 0, 58);

    s_count_lbl = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_count_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_count_lbl, lv_color_white(), 0);
    /* 28 px font scaled 3.5x: readable at arm's length / on the mat. */
    lv_obj_set_style_transform_scale(s_count_lbl, 896, 0);
    lv_obj_align(s_count_lbl, LV_ALIGN_CENTER, 0, -30);

    s_timer_lbl = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_timer_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_timer_lbl, lv_color_hex(0xffd166), 0);
    lv_obj_align(s_timer_lbl, LV_ALIGN_CENTER, 0, 90);

    s_overlay_hint = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_overlay_hint, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_overlay_hint, lv_color_hex(0x5a6b7a), 0);
    lv_obj_align(s_overlay_hint, LV_ALIGN_BOTTOM_MID, 0, -10);
}

/* arg: "idle", "picker", "pin" or "<state> <count> <elapsed_s>" */
static void overlay_update_lvgl(const char *arg)
{
    if (strcmp(arg, "picker") == 0) {
        if (!s_picker) picker_build();
        if (s_catcher) lv_obj_add_flag(s_catcher, LV_OBJ_FLAG_HIDDEN);
        if (s_overlay) lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        if (s_pin) lv_obj_add_flag(s_pin, LV_OBJ_FLAG_HIDDEN);
        picker_update_lvgl();
        return;
    }
    if (strcmp(arg, "pin") == 0) {
        if (!s_pin) pin_build();
        if (s_catcher) lv_obj_add_flag(s_catcher, LV_OBJ_FLAG_HIDDEN);
        if (s_overlay) lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        if (s_picker) lv_obj_add_flag(s_picker, LV_OBJ_FLAG_HIDDEN);
        pin_sync_lvgl();
        return;
    }
    if (strcmp(arg, "idle") == 0) {
        if (!s_catcher) catcher_build();
        lv_obj_clear_flag(s_catcher, LV_OBJ_FLAG_HIDDEN);
        if (!sp1_display_card_visible()) lv_obj_move_foreground(s_catcher);
        if (s_overlay) lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        if (s_picker) lv_obj_add_flag(s_picker, LV_OBJ_FLAG_HIDDEN);
        if (s_pin) lv_obj_add_flag(s_pin, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    int state = 0;
    unsigned count = 0, elapsed_s = 0;
    if (sscanf(arg, "%d %u %u", &state, &count, &elapsed_s) != 3) return;
    if (!s_overlay) overlay_build();
    if (s_catcher) lv_obj_add_flag(s_catcher, LV_OBJ_FLAG_HIDDEN);
    if (s_picker) lv_obj_add_flag(s_picker, LV_OBJ_FLAG_HIDDEN);
    if (s_pin) lv_obj_add_flag(s_pin, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    if (!sp1_display_card_visible()) lv_obj_move_foreground(s_overlay);
    lv_label_set_text(s_state_lbl,
                      state == SP1_PAUSED ? "PAUSED" : "TRAMPOLINE");
    lv_label_set_text(s_athlete_lbl,
                      s_athlete_name[0] ? s_athlete_name : "Guest");
    lv_label_set_text(s_overlay_hint,
                      state == SP1_PAUSED
                          ? "tap resume - swipe down stop"
                          : "tap pause - swipe down stop");
    lv_label_set_text_fmt(s_count_lbl, "%u", count);
    lv_label_set_text_fmt(s_timer_lbl, "%u:%02u", elapsed_s / 60,
                          elapsed_s % 60);
    /* Transform scale grows from the object's center anchor; re-align
     * after text changes so the big count stays centered. */
    lv_obj_align(s_count_lbl, LV_ALIGN_CENTER, 0, -30);
}

static void overlay_post(void)
{
    sp1_status_t st;
    sp1_trampoline_status(&st);
    char arg[48];
    if (st.state == SP1_IDLE) {
        if (s_flow == FLOW_PICKER) snprintf(arg, sizeof(arg), "picker");
        else if (s_flow == FLOW_PIN) snprintf(arg, sizeof(arg), "pin");
        else snprintf(arg, sizeof(arg), "idle");
        if (s_flow != FLOW_NONE) muse_state_set_asleep(false);
    } else {
        snprintf(arg, sizeof(arg), "%d %u %u", (int)st.state,
                 (unsigned)st.count, (unsigned)(st.elapsed_ms / 1000));
        muse_state_set_asleep(false);
    }
    muse_ui_run_in_lvgl(overlay_update_lvgl, arg);  /* retry next tick if busy */
}

/* Called by the identity worker when the athlete cache or verify result
 * changes; safe from any task (queues a UI refresh for the LVGL task). */
void sp1_trampoline_refresh_ui(void)
{
    overlay_post();
}

/* ---- Athlete picker (LVGL task only) ---- */

static void picker_build(void)
{
    s_picker = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_picker, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_picker, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_picker, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_picker, 0, 0);
    lv_obj_set_style_pad_all(s_picker, 0, 0);
    lv_obj_clear_flag(s_picker, LV_OBJ_FLAG_SCROLLABLE);
    gesture_attach(s_picker);

    lv_obj_t *title = lv_label_create(s_picker);
    lv_label_set_text(title, "Who's jumping?");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x8ecae6), 0);
    lv_obj_clear_flag(title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 34);

    s_picker_name = lv_label_create(s_picker);
    lv_label_set_text(s_picker_name, "Guest");
    lv_obj_set_style_text_font(s_picker_name, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_picker_name, lv_color_white(), 0);
    lv_obj_set_style_transform_scale(s_picker_name, 512, 0);
    lv_obj_clear_flag(s_picker_name, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_picker_name, LV_ALIGN_CENTER, 0, -50);

    s_picker_meta = lv_label_create(s_picker);
    lv_label_set_text(s_picker_meta, "");
    lv_obj_set_style_text_font(s_picker_meta, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_picker_meta, lv_color_hex(0xffd166), 0);
    lv_obj_clear_flag(s_picker_meta, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_picker_meta, LV_ALIGN_CENTER, 0, 48);

    s_picker_hint = lv_label_create(s_picker);
    lv_label_set_text(s_picker_hint,
                      "tap: next  -  swipe up: start\nswipe down: cancel");
    lv_obj_set_style_text_font(s_picker_hint, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_picker_hint, lv_color_hex(0x5a6b7a), 0);
    lv_obj_set_style_text_align(s_picker_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_clear_flag(s_picker_hint, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_picker_hint, LV_ALIGN_BOTTOM_MID, 0, -26);
}

static void picker_update_lvgl(void)
{
    if (!s_picker) picker_build();
    sp1_athlete_t arr[SP1_IDENTITY_MAX_ATHLETES];
    int n = sp1_identity_athletes(arr, SP1_IDENTITY_MAX_ATHLETES);
    int total = n + 1;
    if (s_pick_index < 0 || s_pick_index >= total) s_pick_index = 0;

    bool guest = s_pick_index == n;
    const char *name = guest ? "Guest" : arr[s_pick_index].name;
    bool has_pin = !guest && arr[s_pick_index].has_pin;
    lv_label_set_text(s_picker_name, name);
    lv_obj_align(s_picker_name, LV_ALIGN_CENTER, 0, -50);

    char meta[96];
    if (guest) {
        snprintf(meta, sizeof(meta), "Guest - no profile needed");
    } else {
        snprintf(meta, sizeof(meta), "%d of %d - %s - Mini %s",
                 s_pick_index + 1, total,
                 has_pin ? "PIN" : "no PIN",
                 muse_wifi_connected() ? "online" : "offline");
    }
    lv_label_set_text(s_picker_meta, meta);
    lv_label_set_text(s_picker_hint,
                      "tap: next  -  swipe up: start\nswipe down: cancel");
    lv_obj_clear_flag(s_picker, LV_OBJ_FLAG_HIDDEN);
    if (!sp1_display_card_visible()) lv_obj_move_foreground(s_picker);
}

static void picker_open_lvgl(void)
{
    if (!s_catcher) catcher_build();
    s_flow = FLOW_PICKER;
    sp1_athlete_t arr[SP1_IDENTITY_MAX_ATHLETES];
    int n = sp1_identity_athletes(arr, SP1_IDENTITY_MAX_ATHLETES);
    int total = n + 1;
    char last_id[40] = "", last_name[40] = "";
    bool last_guest = false;
    if (sp1_identity_last_selection(last_id, sizeof(last_id), last_name,
                                   sizeof(last_name), &last_guest)) {
        s_pick_index = last_guest ? n : 0;
        for (int i = 0; i < n; i++) {
            if (!strcmp(arr[i].id, last_id)) {
                s_pick_index = i;
                break;
            }
        }
    } else {
        s_pick_index = 0;
    }
    if (s_pick_index >= total) s_pick_index = 0;
    ESP_LOGI(TAG, "picker opened: %d cached athlete(s) + Guest, index %d",
             n, s_pick_index);
    sp1_identity_request_refresh();
    muse_state_set_asleep(false);
    overlay_post();
}

static void picker_cycle_lvgl(void)
{
    sp1_athlete_t arr[SP1_IDENTITY_MAX_ATHLETES];
    int n = sp1_identity_athletes(arr, SP1_IDENTITY_MAX_ATHLETES);
    int total = n + 1;
    s_pick_index = (s_pick_index + 1) % total;
    ESP_LOGI(TAG, "picker cycle -> index %d of %d", s_pick_index, total);
    overlay_post();
}

static void picker_cancel_lvgl(void)
{
    ESP_LOGI(TAG, "picker cancelled");
    s_flow = FLOW_NONE;
    overlay_post();
}

static void picker_confirm_lvgl(void)
{
    sp1_athlete_t arr[SP1_IDENTITY_MAX_ATHLETES];
    int n = sp1_identity_athletes(arr, SP1_IDENTITY_MAX_ATHLETES);
    int total = n + 1;
    if (s_pick_index < 0 || s_pick_index >= total) s_pick_index = 0;
    if (s_pick_index == n) {
        start_workout_lvgl(sp1_identity_guest_id(), "Guest", true);
        return;
    }
    sp1_athlete_t *a = &arr[s_pick_index];
    if (a->has_pin) {
        strlcpy(s_pin_athlete_id, a->id, sizeof(s_pin_athlete_id));
        strlcpy(s_pin_athlete_name, a->name, sizeof(s_pin_athlete_name));
        s_pin_len = 0;
        s_pin_digits[0] = 0;
        s_pin_checking = false;
        strlcpy(s_pin_note, "Enter the 4-digit PIN", sizeof(s_pin_note));
        sp1_identity_reset_verify();
        s_flow = FLOW_PIN;
        ESP_LOGI(TAG, "picker picked %s — PIN required", a->name);
        overlay_post();
    } else {
        start_workout_lvgl(a->id, a->name, false);
    }
}

static void start_workout_lvgl(const char *id, const char *name, bool guest)
{
    const char *use_id = id && id[0] ? id : sp1_identity_guest_id();
    const char *use_name = name && name[0] ? name : "Guest";
    strlcpy(s_athlete_id, use_id, sizeof(s_athlete_id));
    strlcpy(s_athlete_name, use_name, sizeof(s_athlete_name));
    s_athlete_is_guest = guest;
    s_flow = FLOW_NONE;
    sp1_identity_remember_selection(s_athlete_id, s_athlete_name, guest);
    ESP_LOGI(TAG, "starting for %s (%s)%s", s_athlete_name, s_athlete_id,
             guest ? " guest" : "");
    if (!sp1_trampoline_workout_start()) {
        ESP_LOGW(TAG, "start rejected (state %s)",
                 sp1_state_name(sp1_trampoline_state()));
        overlay_post();
    }
}

/* ---- PIN keypad (LVGL task only) ---- */

static void pin_key_event(lv_event_t *e)
{
    const char *key = (const char *)lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    if (indev) lv_indev_get_point(indev, &pt);
    if (code == LV_EVENT_PRESSED) {
        s_pin_press_pt = pt;
        return;
    }
    if (code != LV_EVENT_RELEASED) return;
    int dx = pt.x - s_pin_press_pt.x, dy = pt.y - s_pin_press_pt.y;
    if (dx > 48 || dx < -48 || dy > 48 || dy < -48) {
        ESP_LOGI(TAG, "pin key %s ignored: drift %d,%d", key, dx, dy);
        return;
    }
    if (s_pin_checking || sp1_identity_verify_busy()) return;
    if (!strcmp(key, "cancel")) {
        ESP_LOGI(TAG, "pin cancelled");
        s_flow = FLOW_PICKER;
        s_pin_checking = false;
        sp1_identity_reset_verify();
        overlay_post();
        return;
    }
    if (!strcmp(key, "del")) {
        if (s_pin_len > 0) {
            s_pin_len--;
            s_pin_digits[s_pin_len] = 0;
        }
        pin_update_lvgl();
        return;
    }
    if (s_pin_len < 4) {
        s_pin_digits[s_pin_len++] = key[0];
        s_pin_digits[s_pin_len] = 0;
    }
    if (s_pin_len == 4) {
        s_pin_checking = true;
        strlcpy(s_pin_note, "Checking with Mini...", sizeof(s_pin_note));
        ESP_LOGI(TAG, "pin checking for %s", s_pin_athlete_name);
        if (!sp1_identity_request_verify(s_pin_athlete_id, s_pin_digits)) {
            s_pin_checking = false;
            s_pin_len = 0;
            s_pin_digits[0] = 0;
            strlcpy(s_pin_note, "Mini busy - try again", sizeof(s_pin_note));
        }
    }
    pin_update_lvgl();
}

static void pin_build(void)
{
    s_pin = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_pin, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_pin, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_pin, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_pin, 0, 0);
    lv_obj_set_style_pad_all(s_pin, 0, 0);
    lv_obj_clear_flag(s_pin, LV_OBJ_FLAG_SCROLLABLE);

    s_pin_title = lv_label_create(s_pin);
    lv_label_set_text(s_pin_title, "PIN");
    lv_obj_set_style_text_font(s_pin_title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_pin_title, lv_color_hex(0x8ecae6), 0);
    lv_obj_clear_flag(s_pin_title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_pin_title, LV_ALIGN_TOP_MID, 0, 18);

    s_pin_dots = lv_label_create(s_pin);
    lv_label_set_text(s_pin_dots, "_ _ _ _");
    lv_obj_set_style_text_font(s_pin_dots, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_pin_dots, lv_color_white(), 0);
    lv_obj_clear_flag(s_pin_dots, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_pin_dots, LV_ALIGN_TOP_MID, 0, 46);

    s_pin_msg = lv_label_create(s_pin);
    lv_label_set_text(s_pin_msg, "Enter the 4-digit PIN");
    lv_obj_set_style_text_font(s_pin_msg, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_pin_msg, lv_color_hex(0xffd166), 0);
    lv_obj_set_style_text_align(s_pin_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(s_pin_msg, LV_PCT(90));
    lv_label_set_long_mode(s_pin_msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_clear_flag(s_pin_msg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_pin_msg, LV_ALIGN_TOP_MID, 0, 92);

    static const char *keys[12] = {
        "1", "2", "3",
        "4", "5", "6",
        "7", "8", "9",
        "cancel", "0", "del",
    };
    for (int i = 0; i < 12; i++) {
        int col = i % 3, row = i / 3;
        lv_obj_t *btn = lv_button_create(s_pin);
        lv_obj_set_size(btn, 104, 60);
        lv_obj_set_pos(btn, 20 + col * 112, 132 + row * 68);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x1a2a3a), 0);
        lv_obj_set_style_radius(btn, 14, 0);
        lv_obj_set_ext_click_area(btn, 4);
        lv_obj_add_event_cb(btn, pin_key_event, LV_EVENT_PRESSED, (void *)keys[i]);
        lv_obj_add_event_cb(btn, pin_key_event, LV_EVENT_RELEASED, (void *)keys[i]);
        lv_obj_t *lbl = lv_label_create(btn);
        if (!strcmp(keys[i], "cancel")) lv_label_set_text(lbl, "Cancel");
        else if (!strcmp(keys[i], "del")) lv_label_set_text(lbl, "Del");
        else lv_label_set_text(lbl, keys[i]);
        lv_obj_set_style_text_font(lbl,
            (!strcmp(keys[i], "cancel") || !strcmp(keys[i], "del"))
                ? &lv_font_montserrat_20 : &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
        lv_obj_clear_flag(lbl, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(lbl);
    }
}

static void pin_update_lvgl(void)
{
    if (!s_pin) pin_build();
    char title[64];
    snprintf(title, sizeof(title), "PIN for %.32s", s_pin_athlete_name);
    lv_label_set_text(s_pin_title, title);
    char dots[16] = "";
    for (int i = 0; i < 4; i++) {
        strcat(dots, i < s_pin_len ? "* " : "_ ");
    }
    lv_label_set_text(s_pin_dots, dots);
    lv_obj_align(s_pin_dots, LV_ALIGN_TOP_MID, 0, 46);
    lv_label_set_text(s_pin_msg, s_pin_note);
    lv_obj_clear_flag(s_pin, LV_OBJ_FLAG_HIDDEN);
    if (!sp1_display_card_visible()) lv_obj_move_foreground(s_pin);
}

static void pin_sync_lvgl(void)
{
    if (!s_pin) pin_build();
    sp1_verify_state_t vr = sp1_identity_poll_verify();
    if (vr == SP1_VERIFY_OK) {
        s_pin_checking = false;
        s_flow = FLOW_NONE;
        ESP_LOGI(TAG, "pin ok for %s", s_pin_athlete_name);
        start_workout_lvgl(s_pin_athlete_id, s_pin_athlete_name, false);
        return;
    }
    if (vr == SP1_VERIFY_WRONG_PIN) {
        s_pin_checking = false;
        s_pin_len = 0;
        s_pin_digits[0] = 0;
        strlcpy(s_pin_note, "Wrong PIN - try again", sizeof(s_pin_note));
        ESP_LOGW(TAG, "pin wrong for %s — no workout started", s_pin_athlete_name);
    } else if (vr == SP1_VERIFY_OFFLINE) {
        s_pin_checking = false;
        s_pin_len = 0;
        s_pin_digits[0] = 0;
        strlcpy(s_pin_note, "Mini offline - PIN can't be checked", sizeof(s_pin_note));
        ESP_LOGW(TAG, "pin check offline for %s", s_pin_athlete_name);
    }
    pin_update_lvgl();
}

/* ---- Session end: history + summary to Matty ---- */
static void session_ended(const sp1_session_t *ended, const char *how)
{
    ESP_LOGI(TAG, "session end (%s): %u bounces, %u ms, peak %d mg%s", how,
             (unsigned)ended->count, (unsigned)ended->duration_ms,
             (int)ended->peak_mg, ended->discarded ? " (discarded <5)" : "");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memmove(&s_history[1], &s_history[0],
            sizeof(s_history) - sizeof(s_history[0]));
    s_history[0] = (sp1_history_entry_t){
        .count = ended->count,
        .duration_ms = ended->duration_ms,
        .peak_mg = ended->peak_mg,
        .ended_uptime_s = now_ms() / 1000,
        .discarded = ended->discarded,
    };
    if (s_history_n < SP1_HISTORY_MAX) s_history_n++;
    xSemaphoreGive(s_lock);

    overlay_post();
    if (ended->discarded) return;
    /* ChowGym #104: attribute the kept session to the picked athlete and
     * queue it for the Mini (offline-safe, idempotent UUID). */
    int64_t ended_epoch = (int64_t)time(NULL);
    if (ended_epoch < 1700000000) ended_epoch = 0;
    sp1_identity_enqueue_session(s_athlete_id, s_athlete_name, s_athlete_is_guest,
                                 ended->duration_ms, ended->count, ended->peak_mg,
                                 s_started_epoch, ended_epoch);
    /* Closest stock device->Matty path: a typed turn into the chat.
     * Matty sees this as a message and reports the count; the reply
     * goes to the console stream, not spoken (muse_chat.h). */
    char *msg = malloc(224);
    if (!msg) return;
    snprintf(msg, 224,
             "[SP1 trampoline] Session ended (%s): %u bounces in %u:%02u, "
             "peak %.1fg. Report this final count to Dave.",
             how, (unsigned)ended->count,
             (unsigned)(ended->duration_ms / 60000),
             (unsigned)((ended->duration_ms / 1000) % 60),
             ended->peak_mg / 1000.0);
    ESP_LOGI(TAG, "sending session summary to Matty");
    muse_hatch_text_turn(msg);  /* takes ownership */
}

/* ---- Public state transitions ---- */
static bool transition(bool (*fn)(sp1_workout_t *, uint32_t), const char *what)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = fn(&s_workout, now_ms());
    sp1_state_t state = s_workout.state;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "workout %s: %s (state %s)", what, ok ? "ok" : "rejected",
             sp1_state_name(state));
    if (ok) overlay_post();
    return ok;
}

bool sp1_trampoline_workout_start(void)
{
    bool ok = transition(sp1_workout_start, "start");
    if (ok) {
        s_started_epoch = (int64_t)time(NULL);
        if (s_started_epoch < 1700000000) s_started_epoch = 0;
        ESP_LOGI(TAG, "workout started for %s (%s)%s",
                 s_athlete_name[0] ? s_athlete_name : "Guest",
                 s_athlete_id[0] ? s_athlete_id : "(none)",
                 s_athlete_is_guest ? " guest" : "");
    }
    return ok;
}
bool sp1_trampoline_workout_pause(void)
{
    return transition(sp1_workout_pause, "pause");
}
bool sp1_trampoline_workout_resume(void)
{
    return transition(sp1_workout_resume, "resume");
}
bool sp1_trampoline_workout_stop(void)
{
    sp1_session_t ended;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = sp1_workout_stop(&s_workout, now_ms(), &ended);
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "workout stop: %s", ok ? "ok" : "rejected (idle)");
    if (ok) session_ended(&ended, "stop");
    return ok;
}

void sp1_trampoline_status(sp1_status_t *out)
{
    uint32_t now = now_ms();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    out->state = s_workout.state;
    out->count = s_workout.core.count;
    out->elapsed_ms = sp1_workout_elapsed_ms(&s_workout, now);
    out->peak_mg = s_workout.core.peak_mg;
    xSemaphoreGive(s_lock);
    out->rate_per_min = out->elapsed_ms > 0
        ? (uint32_t)((uint64_t)out->count * 60000 / out->elapsed_ms) : 0;
    /* Battery cached 5 s: status is polled for the overlay timer and
     * the PMU shares the I2C bus with IMU/touch. */
    static int s_battery_pct = -1;
    static uint32_t s_battery_at_ms;
    if (now - s_battery_at_ms >= 5000 || s_battery_at_ms == 0) {
        muse_power_t power;
        s_battery_pct =
            muse_pmu_read_power(&power) == ESP_OK ? power.battery_pct : -1;
        s_battery_at_ms = now;
    }
    out->battery_pct = s_battery_pct;
}

sp1_state_t sp1_trampoline_state(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    sp1_state_t state = s_workout.state;
    xSemaphoreGive(s_lock);
    return state;
}

static sp1_accel_t s_accel; static bool s_accel_valid;
bool sp1_trampoline_accel_snapshot(sp1_accel_t *out)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = s_accel_valid; if (ok) *out = s_accel;
    xSemaphoreGive(s_lock);
    return ok;
}

int sp1_trampoline_history(sp1_history_entry_t *out, int max)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_history_n < max ? s_history_n : max;
    memcpy(out, s_history, n * sizeof(*out));
    xSemaphoreGive(s_lock);
    return n;
}

/* ---- Counting task ---- */
static void trampoline_task(void *arg)
{
    (void)arg;
    esp_err_t err = muse_qmi8658_enable_counting(s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "QMI8658 counting enable failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "workout service ready: idle, +/-4g 125Hz ODR, "
                  "arm<0.80g count>1.40g lockout 300ms auto-end 20s discard<5; "
                  "trampoline.start/stop/pause/resume/status/history; "
                  "swipe up (bottom strip) start, tap pause/resume, "
                  "swipe down stop");
    uint32_t last_rest_log_ms = 0;
    uint32_t last_idle_ui_ms = 0;
    uint32_t last_overlay_ms = 0;
    uint32_t i2c_errors = 0;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(10));
        muse_motion_sample_t a;
        err = muse_qmi8658_read(&a);
        if (err == ESP_ERR_NOT_FINISHED) continue;
        uint32_t now = now_ms();
        if (err != ESP_OK) {
            if (++i2c_errors % 100 == 1)
                ESP_LOGW(TAG, "IMU read error %s (total %u)",
                         esp_err_to_name(err), (unsigned)i2c_errors);
            continue;
        }
        int32_t mag = sp1_magnitude_mg(a.x, a.y, a.z);
        sp1_session_t ended;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_accel = (sp1_accel_t){ a.x, a.y, a.z, mag, now }; s_accel_valid = true;
        sp1_state_t state = s_workout.state;
        unsigned ev = sp1_workout_update(&s_workout, mag, now, &ended);
        uint32_t count = s_workout.core.count;
        xSemaphoreGive(s_lock);

        if (state == SP1_COUNTING &&
            (a.x > 3900 || a.x < -3900 || a.y > 3900 || a.y < -3900 ||
             a.z > 3900 || a.z < -3900))
            ESP_LOGW(TAG, "axis near +/-4g saturation: %d %d %d mg", a.x, a.y, a.z);
        if (ev & SP1_EV_COUNTED) {
            ESP_LOGI(TAG, "count %u (mag %d mg, t=%u ms)",
                     (unsigned)count, (int)mag, (unsigned)now);
            overlay_post();
            last_overlay_ms = now;
        }
        if (ev & SP1_EV_SESSION_END) session_ended(&ended, "auto-end");
        if (state != SP1_IDLE && now - last_overlay_ms >= 250) {
            overlay_post();  /* timer tick */
            last_overlay_ms = now;
        }
        if (state == SP1_IDLE) {
            uint32_t ui_period = s_flow != FLOW_NONE ? 300 : 5000;
            if (now - last_idle_ui_ms >= ui_period) {
                last_idle_ui_ms = now;
                overlay_post();  /* idle catcher/hint or picker/PIN refresh */
            }
            if (now - last_rest_log_ms >= 5000) {
                last_rest_log_ms = now;
                ESP_LOGI(TAG, "rest mag %d mg (x %d y %d z %d)", (int)mag, a.x, a.y, a.z);
            }
        }
    }
}

esp_err_t sp1_trampoline_start(i2c_master_bus_handle_t bus)
{
    s_bus = bus;
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_FAIL;
    sp1_workout_init(&s_workout);
    sp1_identity_set_ui_notify(sp1_trampoline_refresh_ui);
    if (!sp1_identity_last_selection(s_athlete_id, sizeof(s_athlete_id),
                                     s_athlete_name, sizeof(s_athlete_name),
                                     &s_athlete_is_guest)) {
        strlcpy(s_athlete_id, sp1_identity_guest_id(), sizeof(s_athlete_id));
        strlcpy(s_athlete_name, "Guest", sizeof(s_athlete_name));
        s_athlete_is_guest = true;
    }
    return xTaskCreatePinnedToCore(trampoline_task, "sp1_count", 6144, NULL, 7,
                                   NULL, 1) == pdPASS ? ESP_OK : ESP_FAIL;
}
