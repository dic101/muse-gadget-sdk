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
#include "sp1_chowgym_ble.h"
#include "sp1_gesture.h"
#include "sp1_identity.h" /* ChowGym #104: athlete picker + Mini sync */

static const char *TAG = "sp1";
static i2c_master_bus_handle_t s_bus;
static SemaphoreHandle_t s_lock;
static sp1_workout_t s_workout;
static sp1_history_entry_t s_history[SP1_HISTORY_MAX];
static int s_history_n;  /* valid entries, newest at [0] */

/* Session ownership (puck-lab#23): a BLE-started session belongs to the
 * phone app (which syncs to Mini itself); a puck-started session syncs here. */
typedef enum {
    SP1_SRC_PUCK = 0,
    SP1_SRC_BLE_APP = 1,
} sp1_session_src_t;
static sp1_session_src_t s_session_src;

/* Last completed session snapshot for BLE wire state DONE (cleared on START/RESET). */
typedef struct {
    bool active;
    uint32_t count;
    uint32_t elapsed_ms;
    sp1_stats_t stats;
} ble_done_t;
static ble_done_t s_ble_done;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ---- Workout overlay (LVGL task only) ----
 * Full-screen count view with visible Pause/Resume and Stop buttons.
 * Buttons commit on release with a 48 px drift tolerance (real-finger
 * taps drift more than LVGL's 12 px CLICKED guard). */
static lv_obj_t *s_overlay;
static lv_obj_t *s_count_lbl;
static lv_obj_t *s_timer_lbl;
static lv_obj_t *s_course_lbl;
static lv_obj_t *s_state_lbl;
static lv_obj_t *s_pause_lbl;
static lv_point_t s_press_pt;

static bool s_gesture_down;
static lv_point_t s_gesture_start;
static lv_point_t s_gesture_last;
static uint32_t s_gesture_t0_ms;

/* ---- ChowGym flow: picker -> PIN -> start (ChowGym #104, LVGL task only) ----
 * Tap the ChowGym card in the home pager to open the athlete picker.
 * Swipe down is always "back": picker -> home (cancels the flow), PIN ->
 * picker, Start -> picker, workout -> Start (stops the workout).
 * Picker: swipe left/right changes the athlete card, tap chooses it.
 * A PIN athlete opens the 4-digit keypad; a successful login goes to the
 * Start screen. Start begins the workout (tap Pause/Resume or Stop). The
 * chosen athlete is kept on the session and posted to the Mini when it ends. */
enum { FLOW_NONE = 0, FLOW_PICKER, FLOW_PIN, FLOW_START };
static volatile int s_flow;
static char s_athlete_id[40];
static char s_athlete_name[40];
static bool s_athlete_is_guest;
static char s_pending_id[40];
static char s_pending_name[40];
static bool s_pending_guest;
static int64_t s_started_epoch;

static lv_obj_t *s_picker;
static lv_obj_t *s_picker_name, *s_picker_meta, *s_picker_hint, *s_picker_workout;
static int s_pick_index;
static int s_picker_anim_dir;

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

static lv_obj_t *s_start;
static lv_obj_t *s_start_athlete;

static void picker_open_lvgl(void);
static void picker_step_lvgl(int dir);
static void picker_confirm_lvgl(void);
static void picker_back_lvgl(void);
static void picker_build(void);
static void picker_update_lvgl(void);
static void pin_build(void);
static void pin_update_lvgl(void);
static void pin_cancel_lvgl(void);
static void pin_sync_lvgl(void);
static void start_build(void);
static void start_update_lvgl(void);
static void start_workout_lvgl(const char *id, const char *name, bool guest);
static void overlay_post(void);
static void overlay_now(void);

/* Real-finger taps on the puck: keep the press on the button even when the
 * finger slides (LV_OBJ_FLAG_PRESS_LOCK) and allow a generous drift. Without
 * the lock LVGL re-hits the object under the moving finger and sends the
 * button PRESS_LOST, so the release is lost (especially on a bouncing
 * trampoline, and on the PIN keypad's outer keys). */
#define BTN_DRIFT_PX 80

static void press_lock(lv_obj_t *btn)
{
    lv_obj_add_flag(btn, LV_OBJ_FLAG_PRESS_LOCK);
}

static bool button_press_track(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    if (indev) lv_indev_get_point(indev, &pt);
    if (code == LV_EVENT_PRESSED) {
        s_press_pt = pt;
        ESP_LOGI(TAG, "button press at %d,%d", pt.x, pt.y);
        lv_event_stop_bubbling(e);
        return false;
    }
    if (code != LV_EVENT_RELEASED) return false;
    lv_event_stop_bubbling(e);
    int dx = pt.x - s_press_pt.x, dy = pt.y - s_press_pt.y;
    if (dx > BTN_DRIFT_PX || dx < -BTN_DRIFT_PX ||
        dy > BTN_DRIFT_PX || dy < -BTN_DRIFT_PX) {
        ESP_LOGI(TAG, "button ignored: drift %d,%d", dx, dy);
        return false;
    }
    return true;
}

static void toggle_pause_lvgl(void)
{
    sp1_state_t st = sp1_trampoline_state();
    if (st == SP1_COUNTING) sp1_trampoline_workout_pause();
    else if (st == SP1_PAUSED) sp1_trampoline_workout_resume();
}

static void pause_btn_event(lv_event_t *e)
{
    if (!button_press_track(e)) return;
    toggle_pause_lvgl();
}

static void stop_btn_event(lv_event_t *e)
{
    if (!button_press_track(e)) return;
    if (sp1_trampoline_state() != SP1_IDLE) sp1_trampoline_workout_stop();
}

static void start_go_event(lv_event_t *e)
{
    if (!button_press_track(e)) return;
    start_workout_lvgl(s_pending_id, s_pending_name, s_pending_guest);
}

static void gesture_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    if (indev) lv_indev_get_point(indev, &pt);

    if (code == LV_EVENT_PRESSED) {
        s_gesture_down = true;
        s_gesture_start = s_gesture_last = pt;
        s_gesture_t0_ms = now_ms();
        ESP_LOGI(TAG, "touch down at %d,%d flow=%d", pt.x, pt.y, s_flow);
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
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    if (g == SP1_GESTURE_NONE && adx <= 48 && ady <= 48 && dt <= 600)
        g = SP1_GESTURE_TAP;  /* generous tap tolerance on touch cards */
    ESP_LOGI(TAG, "gesture: %s dx=%d dy=%d dt=%u ms flow=%d",
             sp1_gesture_name(g), dx, dy, (unsigned)dt, s_flow);

    if (s_flow == FLOW_PICKER) {
        if (g == SP1_GESTURE_TAP) picker_confirm_lvgl();
        else if (g == SP1_GESTURE_SWIPE_LEFT) picker_step_lvgl(+1);
        else if (g == SP1_GESTURE_SWIPE_RIGHT) picker_step_lvgl(-1);
        else if (g == SP1_GESTURE_SWIPE_DOWN) picker_back_lvgl();
    } else if (s_flow == FLOW_START) {
        /* Swipe down goes back to the athlete picker. */
        if (g == SP1_GESTURE_SWIPE_DOWN) {
            ESP_LOGI(TAG, "start back (swipe down)");
            picker_open_lvgl();
        }
    } else if (s_flow == FLOW_PIN) {
        /* Swipe down goes back to the athlete picker. */
        if (g == SP1_GESTURE_SWIPE_DOWN) pin_cancel_lvgl();
    } else if (s_flow == FLOW_NONE && sp1_trampoline_state() != SP1_IDLE) {
        /* Workout overlay: swipe down ends the workout and returns to the
         * Start screen for the same athlete; swipe up or tap pauses/resumes. */
        if (g == SP1_GESTURE_SWIPE_DOWN) {
            if (sp1_trampoline_workout_stop()) {
                strlcpy(s_pending_id, s_athlete_id, sizeof(s_pending_id));
                strlcpy(s_pending_name, s_athlete_name, sizeof(s_pending_name));
                s_pending_guest = s_athlete_is_guest;
                s_flow = FLOW_START;
                ESP_LOGI(TAG, "workout back (swipe down) — start screen");
                overlay_now();
            }
        } else if (g == SP1_GESTURE_SWIPE_UP || g == SP1_GESTURE_TAP)
            toggle_pause_lvgl();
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

static void overlay_build(void)
{
    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_overlay, 0, 0);
    lv_obj_set_style_pad_all(s_overlay, 0, 0);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_PRESS_LOCK);
    gesture_attach(s_overlay);

    s_state_lbl = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_state_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_state_lbl, lv_color_hex(0x8ecae6), 0);
    lv_obj_align(s_state_lbl, LV_ALIGN_TOP_MID, 0, 8);

    s_athlete_lbl = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_athlete_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_athlete_lbl, lv_color_hex(0xffd166), 0);
    lv_obj_align(s_athlete_lbl, LV_ALIGN_TOP_MID, 0, 34);

    s_course_lbl = lv_label_create(s_overlay);
    lv_label_set_text_fmt(s_course_lbl, "Course: %s - %u jumps", SP1_COURSE_NAME,
                          SP1_COURSE_JUMPS);
    lv_obj_set_style_text_font(s_course_lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_course_lbl, lv_color_hex(0x8aa0b4), 0);
    lv_obj_clear_flag(s_course_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_course_lbl, LV_ALIGN_TOP_MID, 0, 62);

    s_count_lbl = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_count_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_count_lbl, lv_color_white(), 0);
    /* 28 px font scaled 3x: readable at arm's length / on the mat.
     * LVGL's transform pivot defaults to the top-left; use the center so
     * the big digits stay centered on the screen. */
    lv_obj_set_style_transform_pivot_x(s_count_lbl, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_count_lbl, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_count_lbl, 768, 0);
    lv_obj_align(s_count_lbl, LV_ALIGN_CENTER, 0, -84);

    s_timer_lbl = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_timer_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_timer_lbl, lv_color_hex(0xffd166), 0);
    lv_obj_align(s_timer_lbl, LV_ALIGN_CENTER, 0, -18);

    /* Visible tap buttons kept above y~290: real fingers on this glass do
     * not land reliably in the low band (Change athlete / PIN bottom row). */
    lv_obj_t *pause_btn = lv_button_create(s_overlay);
    press_lock(pause_btn);
    lv_obj_set_size(pause_btn, 150, 56);
    lv_obj_set_ext_click_area(pause_btn, 6);
    lv_obj_set_style_bg_color(pause_btn, lv_color_hex(0x1a2a3a), 0);
    lv_obj_set_style_radius(pause_btn, 16, 0);
    lv_obj_align(pause_btn, LV_ALIGN_CENTER, -84, 34);
    lv_obj_add_event_cb(pause_btn, pause_btn_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(pause_btn, pause_btn_event, LV_EVENT_RELEASED, NULL);
    s_pause_lbl = lv_label_create(pause_btn);
    lv_label_set_text(s_pause_lbl, "Pause");
    lv_obj_set_style_text_font(s_pause_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_pause_lbl, lv_color_white(), 0);
    lv_obj_clear_flag(s_pause_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(s_pause_lbl);

    lv_obj_t *stop_btn = lv_button_create(s_overlay);
    press_lock(stop_btn);
    lv_obj_set_size(stop_btn, 150, 56);
    lv_obj_set_ext_click_area(stop_btn, 6);
    lv_obj_set_style_bg_color(stop_btn, lv_color_hex(0x7a2230), 0);
    lv_obj_set_style_radius(stop_btn, 16, 0);
    lv_obj_align(stop_btn, LV_ALIGN_CENTER, 84, 34);
    lv_obj_add_event_cb(stop_btn, stop_btn_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(stop_btn, stop_btn_event, LV_EVENT_RELEASED, NULL);
    lv_obj_t *stop_lbl = lv_label_create(stop_btn);
    lv_label_set_text(stop_lbl, "Stop");
    lv_obj_set_style_text_font(stop_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(stop_lbl, lv_color_white(), 0);
    lv_obj_clear_flag(stop_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(stop_lbl);
}

/* Draws the current flow/status on the LVGL objects. LVGL task only. Reads
 * the live state, so a queued or repeated post always draws the current
 * screen (a queued post can never bring an old screen back). */
static void overlay_render_lvgl(void)
{
    sp1_status_t st;
    sp1_trampoline_status(&st);
    if (st.state != SP1_IDLE) {
        if (!s_overlay) overlay_build();
        if (s_picker) lv_obj_add_flag(s_picker, LV_OBJ_FLAG_HIDDEN);
        if (s_pin) lv_obj_add_flag(s_pin, LV_OBJ_FLAG_HIDDEN);
        if (s_start) lv_obj_add_flag(s_start, LV_OBJ_FLAG_HIDDEN);
        bool was_hidden = lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        if (was_hidden && !sp1_display_card_visible())
            lv_obj_move_foreground(s_overlay);
        lv_label_set_text(s_state_lbl,
                          st.state == SP1_PAUSED ? "PAUSED" : "TRAMPOLINE");
        lv_label_set_text(s_athlete_lbl,
                          s_session_src == SP1_SRC_BLE_APP ? "Phone (BLE)" :
                          (s_athlete_name[0] ? s_athlete_name : "Guest"));
        lv_label_set_text(s_pause_lbl,
                          st.state == SP1_PAUSED ? "Resume" : "Pause");
        lv_label_set_text_fmt(s_count_lbl, "%u", (unsigned)st.count);
        lv_label_set_text_fmt(s_timer_lbl, "%u:%02u",
                              (unsigned)(st.elapsed_ms / 1000) / 60,
                              (unsigned)(st.elapsed_ms / 1000) % 60);
        /* Re-align after text changes (pivot is the center) so the big count
         * stays centered. */
        lv_obj_align(s_count_lbl, LV_ALIGN_CENTER, 0, -84);
        muse_state_set_asleep(false);
        sp1_chowgym_ble_on_ui_change(true);
        return;
    }
    int flow = s_flow;
    if (flow == FLOW_PICKER) {
        if (!s_picker) picker_build();
        if (s_overlay) lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        if (s_pin) lv_obj_add_flag(s_pin, LV_OBJ_FLAG_HIDDEN);
        if (s_start) lv_obj_add_flag(s_start, LV_OBJ_FLAG_HIDDEN);
        picker_update_lvgl();
        muse_state_set_asleep(false);
        sp1_chowgym_ble_on_ui_change(true);
        return;
    }
    if (flow == FLOW_PIN) {
        if (!s_pin) pin_build();
        if (s_overlay) lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        if (s_picker) lv_obj_add_flag(s_picker, LV_OBJ_FLAG_HIDDEN);
        if (s_start) lv_obj_add_flag(s_start, LV_OBJ_FLAG_HIDDEN);
        pin_sync_lvgl();
        muse_state_set_asleep(false);
        sp1_chowgym_ble_on_ui_change(true);
        return;
    }
    if (flow == FLOW_START) {
        if (!s_start) start_build();
        if (s_overlay) lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        if (s_picker) lv_obj_add_flag(s_picker, LV_OBJ_FLAG_HIDDEN);
        if (s_pin) lv_obj_add_flag(s_pin, LV_OBJ_FLAG_HIDDEN);
        start_update_lvgl();
        muse_state_set_asleep(false);
        sp1_chowgym_ble_on_ui_change(true);
        return;
    }
    if (s_overlay) lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    if (s_picker) lv_obj_add_flag(s_picker, LV_OBJ_FLAG_HIDDEN);
    if (s_pin) lv_obj_add_flag(s_pin, LV_OBJ_FLAG_HIDDEN);
    if (s_start) lv_obj_add_flag(s_start, LV_OBJ_FLAG_HIDDEN);
    sp1_chowgym_ble_on_ui_change(sp1_trampoline_ble_priority());
}

static void overlay_update_lvgl(const char *arg)
{
    (void)arg;
    overlay_render_lvgl();
}

/* LVGL task only: show a screen change at once (no mailbox wait). */
static void overlay_now(void)
{
    overlay_render_lvgl();
}

/* Any task: ask the LVGL task to apply the current state. If the mailbox
 * is busy (an LVGL callback posted at the same time), trampoline_task
 * retries within 10 ms. */
static volatile bool s_post_pending;

static void overlay_post(void)
{
    sp1_status_t st;
    sp1_trampoline_status(&st);
    if (st.state != SP1_IDLE || s_flow != FLOW_NONE) muse_state_set_asleep(false);
    if (muse_ui_run_in_lvgl(overlay_update_lvgl, "")) s_post_pending = false;
    else s_post_pending = true;
}

/* Called by the identity worker when the athlete cache or verify result
 * changes; safe from any task (queues a UI refresh for the LVGL task). */
void sp1_trampoline_refresh_ui(void)
{
    overlay_post();
}

/* Called from the ChowGym card's tap (LVGL task); opens the athlete picker. */
void sp1_trampoline_open_picker(void)
{
    if (sp1_trampoline_state() != SP1_IDLE) return;
    if (s_flow != FLOW_NONE) return;
    picker_open_lvgl();
}

/* ---- ChowGym screens: picker, PIN, start (LVGL task only) ---- */

static void picker_build(void)
{
    s_picker = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_picker, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_picker, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_picker, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_picker, 0, 0);
    lv_obj_set_style_pad_all(s_picker, 0, 0);
    lv_obj_clear_flag(s_picker, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_picker, LV_OBJ_FLAG_PRESS_LOCK);
    gesture_attach(s_picker);

    lv_obj_t *title = lv_label_create(s_picker);
    lv_label_set_text(title, "Who's jumping?");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x8ecae6), 0);
    lv_obj_clear_flag(title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 20, 30);

    s_picker_name = lv_label_create(s_picker);
    lv_label_set_text(s_picker_name, "Guest");
    lv_obj_set_style_text_font(s_picker_name, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_picker_name, lv_color_white(), 0);
    lv_obj_set_style_text_align(s_picker_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(s_picker_name, LV_PCT(92));
    lv_obj_set_style_transform_pivot_x(s_picker_name, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_picker_name, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_picker_name, 512, 0);
    lv_obj_clear_flag(s_picker_name, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_picker_name, LV_ALIGN_CENTER, 0, -60);

    s_picker_meta = lv_label_create(s_picker);
    lv_label_set_text(s_picker_meta, "");
    lv_obj_set_style_text_font(s_picker_meta, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_picker_meta, lv_color_hex(0xffd166), 0);
    lv_obj_clear_flag(s_picker_meta, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_picker_meta, LV_ALIGN_CENTER, 0, 36);

    s_picker_workout = lv_label_create(s_picker);
    lv_label_set_text_fmt(s_picker_workout, "Workout: %s - %u jumps",
                          SP1_COURSE_NAME, SP1_COURSE_JUMPS);
    lv_obj_set_style_text_font(s_picker_workout, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_picker_workout, lv_color_hex(0x8aa0b4), 0);
    lv_obj_clear_flag(s_picker_workout, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_picker_workout, LV_ALIGN_CENTER, 0, 112);

    s_picker_hint = lv_label_create(s_picker);
    lv_label_set_text(s_picker_hint,
                      "swipe left/right: change\ntap: choose  -  swipe down: back");
    lv_obj_set_style_text_font(s_picker_hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_picker_hint, lv_color_hex(0x5a6b7a), 0);
    lv_obj_set_style_text_align(s_picker_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_clear_flag(s_picker_hint, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_picker_hint, LV_ALIGN_BOTTOM_MID, 0, -26);
}

static void picker_name_slide_cb(void *var, int32_t v)
{
    lv_obj_set_style_translate_x((lv_obj_t *)var, v, 0);
}

static void picker_name_fade_cb(void *var, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

/* Light swipe cue: the new athlete name slides in from the swipe side
 * and fades up, so a change is visible at a glance. */
static void picker_name_animate(int dir)
{
    lv_anim_delete(s_picker_name, picker_name_slide_cb);
    lv_anim_delete(s_picker_name, picker_name_fade_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_picker_name);
    lv_anim_set_exec_cb(&a, picker_name_slide_cb);
    lv_anim_set_values(&a, dir * 54, 0);
    lv_anim_set_duration(&a, 150);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_picker_name);
    lv_anim_set_exec_cb(&a, picker_name_fade_cb);
    lv_anim_set_values(&a, 110, LV_OPA_COVER);
    lv_anim_set_duration(&a, 150);
    lv_anim_start(&a);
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
    lv_obj_align(s_picker_name, LV_ALIGN_CENTER, 0, -60);
    int anim_dir = s_picker_anim_dir;
    s_picker_anim_dir = 0;
    if (anim_dir) picker_name_animate(anim_dir);

    char meta[112];
    snprintf(meta, sizeof(meta), "< %d of %d >  -  %s  -  Mini %s",
             s_pick_index + 1, total,
             guest ? "Guest" : (has_pin ? "PIN" : "no PIN"),
             muse_wifi_connected() ? "online" : "offline");
    lv_label_set_text(s_picker_meta, meta);
    lv_label_set_text(s_picker_hint,
                      "swipe left/right: change\ntap: choose  -  swipe down: back");
    lv_obj_clear_flag(s_picker, LV_OBJ_FLAG_HIDDEN);
    if (!sp1_display_card_visible()) lv_obj_move_foreground(s_picker);
}

static void picker_open_lvgl(void)
{
    sp1_athlete_t arr[SP1_IDENTITY_MAX_ATHLETES];
    int n = sp1_identity_athletes(arr, SP1_IDENTITY_MAX_ATHLETES);
    int total = n + 1;
    char last_id[40] = "", last_name[40] = "";
    bool last_guest = false;
    bool have_last = false;
    /* Going back from Start or PIN keeps the athlete just chosen. Only a
     * fresh open falls back to the last started selection. */
    if (s_flow == FLOW_START && s_pending_id[0]) {
        strlcpy(last_id, s_pending_id, sizeof(last_id));
        last_guest = s_pending_guest;
        have_last = true;
    } else if (s_flow == FLOW_PIN && s_pin_athlete_id[0]) {
        strlcpy(last_id, s_pin_athlete_id, sizeof(last_id));
        last_guest = false;
        have_last = true;
    }
    s_flow = FLOW_PICKER;
    if (!have_last)
        have_last = sp1_identity_last_selection(last_id, sizeof(last_id),
                                               last_name, sizeof(last_name),
                                               &last_guest);
    if (have_last) {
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
    s_picker_anim_dir = 0;
    ESP_LOGI(TAG, "picker opened: %d cached athlete(s) + Guest, index %d",
             n, s_pick_index);
    sp1_identity_request_refresh();
    muse_state_set_asleep(false);
    overlay_now();
}

static void picker_step_lvgl(int dir)
{
    sp1_athlete_t arr[SP1_IDENTITY_MAX_ATHLETES];
    int n = sp1_identity_athletes(arr, SP1_IDENTITY_MAX_ATHLETES);
    int total = n + 1;
    if (s_pick_index < 0 || s_pick_index >= total) s_pick_index = 0;
    int next = s_pick_index + dir;
    if (next < 0) next = total - 1;   /* wrap: last -> first */
    if (next >= total) next = 0;      /* wrap: first -> last */
    if (next == s_pick_index) return;
    s_pick_index = next;
    s_picker_anim_dir = dir;
    ESP_LOGI(TAG, "picker move %+d -> index %d of %d", dir, s_pick_index, total);
    overlay_now();
}

static void picker_back_lvgl(void)
{
    ESP_LOGI(TAG, "picker back (swipe down)");
    s_flow = FLOW_NONE;
    overlay_now();
}

static void picker_confirm_lvgl(void)
{
    sp1_athlete_t arr[SP1_IDENTITY_MAX_ATHLETES];
    int n = sp1_identity_athletes(arr, SP1_IDENTITY_MAX_ATHLETES);
    int total = n + 1;
    if (s_pick_index < 0 || s_pick_index >= total) s_pick_index = 0;
    if (s_pick_index == n) {
        strlcpy(s_pending_id, sp1_identity_guest_id(), sizeof(s_pending_id));
        strlcpy(s_pending_name, "Guest", sizeof(s_pending_name));
        s_pending_guest = true;
        s_flow = FLOW_START;
        ESP_LOGI(TAG, "picker picked Guest");
        overlay_now();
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
        overlay_now();
    } else {
        strlcpy(s_pending_id, a->id, sizeof(s_pending_id));
        strlcpy(s_pending_name, a->name, sizeof(s_pending_name));
        s_pending_guest = false;
        s_flow = FLOW_START;
        ESP_LOGI(TAG, "picker picked %s", a->name);
        overlay_now();
    }
}

/* ---- Start screen (after athlete login, before counting) ---- */

static void start_build(void)
{
    s_start = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_start, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_start, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_start, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_start, 0, 0);
    lv_obj_set_style_pad_all(s_start, 0, 0);
    lv_obj_clear_flag(s_start, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_start, LV_OBJ_FLAG_PRESS_LOCK);
    gesture_attach(s_start);

    lv_obj_t *title = lv_label_create(s_start);
    lv_label_set_text(title, "Trampoline");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x8ecae6), 0);
    lv_obj_clear_flag(title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    lv_obj_t *course = lv_label_create(s_start);
    lv_label_set_text_fmt(course, "Course: %s", SP1_COURSE_NAME);
    lv_obj_set_style_text_font(course, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(course, lv_color_hex(0xffd166), 0);
    lv_obj_clear_flag(course, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(course, LV_ALIGN_TOP_MID, 0, 58);

    lv_obj_t *sub = lv_label_create(s_start);
    lv_label_set_text_fmt(sub, "%u jumps to finish - free jump",
                          SP1_COURSE_JUMPS);
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(0x8aa0b4), 0);
    lv_obj_clear_flag(sub, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 86);

    lv_obj_t *ready = lv_label_create(s_start);
    lv_label_set_text(ready, "Ready to jump?");
    lv_obj_set_style_text_font(ready, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(ready, lv_color_hex(0x8aa0b4), 0);
    lv_obj_clear_flag(ready, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(ready, LV_ALIGN_CENTER, 0, -94);

    s_start_athlete = lv_label_create(s_start);
    lv_label_set_text(s_start_athlete, "Guest");
    lv_obj_set_style_text_font(s_start_athlete, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_start_athlete, lv_color_white(), 0);
    lv_obj_set_style_text_align(s_start_athlete, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(s_start_athlete, LV_PCT(92));
    lv_obj_set_style_transform_pivot_x(s_start_athlete, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_start_athlete, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_start_athlete, 512, 0);
    lv_obj_clear_flag(s_start_athlete, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_start_athlete, LV_ALIGN_CENTER, 0, -34);

    lv_obj_t *go = lv_button_create(s_start);
    press_lock(go);
    lv_obj_set_size(go, 240, 76);
    lv_obj_set_ext_click_area(go, 8);
    lv_obj_set_style_bg_color(go, lv_color_hex(0x2e7d46), 0);
    lv_obj_set_style_radius(go, 20, 0);
    lv_obj_align(go, LV_ALIGN_CENTER, 0, 34);
    lv_obj_add_event_cb(go, start_go_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(go, start_go_event, LV_EVENT_RELEASED, NULL);
    lv_obj_t *gl = lv_label_create(go);
    lv_label_set_text(gl, "Start");
    lv_obj_set_style_text_font(gl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(gl, lv_color_white(), 0);
    lv_obj_clear_flag(gl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(gl);

    lv_obj_t *hint = lv_label_create(s_start);
    lv_label_set_text(hint, "swipe down: back");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x5a6b7a), 0);
    lv_obj_clear_flag(hint, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -16);
}

static void start_update_lvgl(void)
{
    if (!s_start) start_build();
    lv_label_set_text(s_start_athlete,
                      s_pending_name[0] ? s_pending_name : "Guest");
    lv_obj_align(s_start_athlete, LV_ALIGN_CENTER, 0, -34);
    lv_obj_clear_flag(s_start, LV_OBJ_FLAG_HIDDEN);
    if (!sp1_display_card_visible()) lv_obj_move_foreground(s_start);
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
    }
    overlay_now();  /* apply now: workout overlay, or idle if start was rejected */
}

/* ---- PIN keypad (LVGL task only) ---- */

static void pin_cancel_lvgl(void)
{
    ESP_LOGI(TAG, "pin back (swipe down)");
    s_pin_checking = false;
    sp1_identity_reset_verify();
    picker_open_lvgl();
}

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
    ESP_LOGI(TAG, "pin key %s at %d,%d (len %d)", key, pt.x, pt.y, s_pin_len);
    int dx = pt.x - s_pin_press_pt.x, dy = pt.y - s_pin_press_pt.y;
    /* PIN keys keep the 48 px guard: a swipe (>= 60 px) that starts on a
     * key must not type a digit while it escapes the page. */
    if (dx > 48 || dx < -48 || dy > 48 || dy < -48) {
        ESP_LOGI(TAG, "pin key %s ignored: drift %d,%d", key, dx, dy);
        return;
    }
    if (s_pin_checking || sp1_identity_verify_busy()) return;
    if (!strcmp(key, "cancel")) {
        pin_cancel_lvgl();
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
    lv_obj_add_flag(s_pin, LV_OBJ_FLAG_PRESS_LOCK);
    gesture_attach(s_pin);

    s_pin_title = lv_label_create(s_pin);
    lv_label_set_text(s_pin_title, "PIN");
    lv_obj_set_style_text_font(s_pin_title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_pin_title, lv_color_hex(0x8ecae6), 0);
    lv_obj_clear_flag(s_pin_title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_pin_title, LV_ALIGN_TOP_MID, 0, 6);

    s_pin_dots = lv_label_create(s_pin);
    lv_label_set_text(s_pin_dots, "_ _ _ _");
    lv_obj_set_style_text_font(s_pin_dots, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_pin_dots, lv_color_white(), 0);
    lv_obj_clear_flag(s_pin_dots, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_pin_dots, LV_ALIGN_TOP_MID, 0, 30);

    s_pin_msg = lv_label_create(s_pin);
    lv_label_set_text(s_pin_msg, "Enter the 4-digit PIN");
    lv_obj_set_style_text_font(s_pin_msg, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_pin_msg, lv_color_hex(0xffd166), 0);
    lv_obj_set_style_text_align(s_pin_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(s_pin_msg, LV_PCT(90));
    lv_label_set_long_mode(s_pin_msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_clear_flag(s_pin_msg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_pin_msg, LV_ALIGN_TOP_MID, 0, 64);

    static const char *keys[12] = {
        "1", "2", "3",
        "4", "5", "6",
        "7", "8", "9",
        "cancel", "0", "del",
    };
    for (int i = 0; i < 12; i++) {
        int col = i % 3, row = i / 3;
        bool action = row == 3;
        lv_obj_t *btn = lv_button_create(s_pin);
        press_lock(btn);
        /* Bottom row (Cancel / 0 / Del) is bigger for real-finger taps. */
        if (action) {
            lv_obj_set_size(btn, col == 1 ? 76 : 132, 72);
            lv_obj_set_pos(btn, col == 0 ? 9 : (col == 1 ? 146 : 227), 246);
            lv_obj_set_ext_click_area(btn, 4);
        } else {
            lv_obj_set_size(btn, 112, 44);
            lv_obj_set_pos(btn, 16 + col * 116, 102 + row * 48);
            lv_obj_set_ext_click_area(btn, 2);
        }
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x1a2a3a), 0);
        lv_obj_set_style_radius(btn, 12, 0);
        lv_obj_add_event_cb(btn, pin_key_event, LV_EVENT_PRESSED, (void *)keys[i]);
        lv_obj_add_event_cb(btn, pin_key_event, LV_EVENT_RELEASED, (void *)keys[i]);
        lv_obj_t *lbl = lv_label_create(btn);
        if (!strcmp(keys[i], "cancel")) lv_label_set_text(lbl, "Cancel");
        else if (!strcmp(keys[i], "del")) lv_label_set_text(lbl, "Del");
        else lv_label_set_text(lbl, keys[i]);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
        lv_obj_clear_flag(lbl, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(lbl);
    }

    lv_obj_t *hint = lv_label_create(s_pin);
    lv_label_set_text(hint, "swipe down: back");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x5a6b7a), 0);
    lv_obj_clear_flag(hint, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -10);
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
    lv_obj_align(s_pin_dots, LV_ALIGN_TOP_MID, 0, 30);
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
        strlcpy(s_pending_id, s_pin_athlete_id, sizeof(s_pending_id));
        strlcpy(s_pending_name, s_pin_athlete_name, sizeof(s_pending_name));
        s_pending_guest = false;
        s_flow = FLOW_START;
        ESP_LOGI(TAG, "pin ok for %s — start screen", s_pin_athlete_name);
        overlay_now();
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
static void session_ended(const sp1_session_t *ended, const char *how,
                          const sp1_stats_t *ble_stats, uint32_t ble_elapsed_ms)
{
    ESP_LOGI(TAG, "session end (%s): %u bounces, %u ms, peak %d mg%s", how,
             (unsigned)ended->count, (unsigned)ended->duration_ms,
             (int)ended->peak_mg, ended->discarded ? " (discarded <5)" : "");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    sp1_session_src_t src = s_session_src;
    s_ble_done = (ble_done_t){
        .active = true,
        .count = ended->count,
        .elapsed_ms = ble_elapsed_ms,
        .stats = ble_stats ? *ble_stats : (sp1_stats_t){ 0 },
    };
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
    sp1_chowgym_ble_notify_state_change();
    if (src == SP1_SRC_BLE_APP) {
        ESP_LOGI(TAG, "BLE-owned session ended — skipping puck Mini sync (phone owns sync)");
        return;
    }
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
    if (ok) {
        overlay_post();
        sp1_chowgym_ble_notify_state_change();
    }
    return ok;
}

static bool workout_start_with_src(sp1_session_src_t src)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = sp1_workout_start(&s_workout, now_ms());
    if (ok) {
        s_session_src = src;
        s_ble_done.active = false;
    }
    sp1_state_t state = s_workout.state;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "workout start (%s): %s (state %s)",
             src == SP1_SRC_BLE_APP ? "app" : "puck",
             ok ? "ok" : "rejected", sp1_state_name(state));
    if (ok) {
        s_started_epoch = (int64_t)time(NULL);
        if (s_started_epoch < 1700000000) s_started_epoch = 0;
        if (src == SP1_SRC_BLE_APP) {
            s_flow = FLOW_NONE;
            muse_state_set_asleep(false);
        } else {
            ESP_LOGI(TAG, "workout started for %s (%s)%s",
                     s_athlete_name[0] ? s_athlete_name : "Guest",
                     s_athlete_id[0] ? s_athlete_id : "(none)",
                     s_athlete_is_guest ? " guest" : "");
        }
        overlay_post();
        sp1_chowgym_ble_notify_state_change();
    }
    return ok;
}

bool sp1_trampoline_workout_start(void)
{
    return workout_start_with_src(SP1_SRC_PUCK);
}
bool sp1_trampoline_workout_pause(void)
{
    return transition(sp1_workout_pause, "pause");
}
bool sp1_trampoline_workout_resume(void)
{
    return transition(sp1_workout_resume, "resume");
}
static bool workout_stop_with_reason(const char *reason)
{
    sp1_session_t ended;
    sp1_stats_t stats_snap;
    uint32_t ble_elapsed_ms;
    uint32_t now = now_ms();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    stats_snap = s_workout.core.stats;
    ble_elapsed_ms = s_workout.core.count > 0
        ? s_workout.last_bounce_elapsed_ms
        : sp1_workout_elapsed_ms(&s_workout, now);
    bool ok = sp1_workout_stop(&s_workout, now, &ended);
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "workout stop (%s): %s", reason, ok ? "ok" : "rejected (idle)");
    if (ok) session_ended(&ended, reason, &stats_snap, ble_elapsed_ms);
    return ok;
}
bool sp1_trampoline_workout_stop(void)
{
    return workout_stop_with_reason("stop");
}

/* ---- ChowGym BLE entry points ---- */
bool sp1_trampoline_ble_start(void)
{
    return workout_start_with_src(SP1_SRC_BLE_APP);
}

bool sp1_trampoline_ble_stop(void)
{
    return workout_stop_with_reason("app STOP");
}

bool sp1_trampoline_ble_pause(const char *why)
{
    bool ok = transition(sp1_workout_pause, why ? why : "app PAUSE");
    return ok;
}

bool sp1_trampoline_ble_resume(void)
{
    return transition(sp1_workout_resume, "app RESUME");
}

void sp1_trampoline_ble_reset(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    sp1_workout_reset(&s_workout);
    s_ble_done.active = false;
    s_session_src = SP1_SRC_PUCK;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "workout reset to idle (BLE RESET — no sync)");
    overlay_post();
    sp1_chowgym_ble_notify_state_change();
}

void sp1_trampoline_ble_set_thresholds(uint16_t arm_mg, uint16_t trig_mg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    sp1_workout_set_thresholds(&s_workout, arm_mg, trig_mg);
    xSemaphoreGive(s_lock);
}

void sp1_trampoline_ble_set_lockout(uint16_t lockout_ms)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    sp1_workout_set_lockout(&s_workout, lockout_ms);
    xSemaphoreGive(s_lock);
}

void sp1_trampoline_ble_snapshot(sp1_ble_snapshot_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!s_lock) {
        out->wire_state = SP1_BLE_STATE_IDLE;
        out->arm_mg = SP1_ARM_MG;
        out->trig_mg = SP1_COUNT_MG;
        out->lockout_ms = SP1_LOCKOUT_MS;
        return;
    }
    uint32_t now = now_ms();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    sp1_workout_get_tuning(&s_workout, &out->arm_mg, &out->trig_mg, &out->lockout_ms);
    if (s_workout.state == SP1_COUNTING) {
        out->wire_state = SP1_BLE_STATE_COUNTING;
        out->count = s_workout.core.count;
        out->elapsed_s = sp1_workout_elapsed_ms(&s_workout, now) / 1000u;
        out->last_airtime_ms = s_workout.core.stats.last_airtime_ms;
        out->last_peak_g_mg = s_workout.core.stats.last_peak_g_mg;
        out->max_height_mm = s_workout.core.stats.max_height_mm;
        out->max_peak_g_mg = s_workout.core.stats.max_peak_g_mg;
    } else if (s_workout.state == SP1_PAUSED) {
        out->wire_state = SP1_BLE_STATE_PAUSED;
        out->count = s_workout.core.count;
        out->elapsed_s = s_workout.accum_ms / 1000u;
        out->last_airtime_ms = s_workout.core.stats.last_airtime_ms;
        out->last_peak_g_mg = s_workout.core.stats.last_peak_g_mg;
        out->max_height_mm = s_workout.core.stats.max_height_mm;
        out->max_peak_g_mg = s_workout.core.stats.max_peak_g_mg;
    } else if (s_ble_done.active) {
        out->wire_state = SP1_BLE_STATE_DONE;
        out->count = s_ble_done.count;
        out->elapsed_s = s_ble_done.elapsed_ms / 1000u;
        out->last_airtime_ms = s_ble_done.stats.last_airtime_ms;
        out->last_peak_g_mg = s_ble_done.stats.last_peak_g_mg;
        out->max_height_mm = s_ble_done.stats.max_height_mm;
        out->max_peak_g_mg = s_ble_done.stats.max_peak_g_mg;
    } else {
        out->wire_state = SP1_BLE_STATE_IDLE;
    }
    xSemaphoreGive(s_lock);
}

bool sp1_trampoline_ble_priority(void)
{
    if (s_flow != FLOW_NONE) return true;
    if (!s_lock) return false;
    return sp1_trampoline_state() != SP1_IDLE;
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
                  "ChowGym card tap opens picker (swipe left/right change, "
                  "tap choose, swipe down back), Start button, "
                  "Pause/Resume + Stop buttons");
    uint32_t last_rest_log_ms = 0;
    uint32_t last_idle_ui_ms = 0;
    uint32_t last_overlay_ms = 0;
    uint32_t i2c_errors = 0;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(10));
        if (s_post_pending) overlay_post();  /* retry a post the mailbox refused */
        muse_motion_sample_t a;
        err = muse_qmi8658_read(&a);
        uint32_t now = now_ms();
        if (err == ESP_ERR_NOT_FINISHED) {
            sp1_chowgym_ble_on_sample(now, false, 0, 0, 0);
            continue;
        }
        if (err != ESP_OK) {
            if (++i2c_errors % 100 == 1)
                ESP_LOGW(TAG, "IMU read error %s (total %u)",
                         esp_err_to_name(err), (unsigned)i2c_errors);
            sp1_chowgym_ble_on_sample(now, false, 0, 0, 0);
            continue;
        }
        int32_t mag = sp1_magnitude_mg(a.x, a.y, a.z);
        sp1_session_t ended;
        sp1_stats_t stats_snap;
        uint32_t ble_elapsed_ms;
        bool pause_expired = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_accel = (sp1_accel_t){ a.x, a.y, a.z, mag, now }; s_accel_valid = true;
        sp1_state_t state = s_workout.state;
        stats_snap = s_workout.core.stats;
        ble_elapsed_ms = s_workout.core.count > 0
            ? s_workout.last_bounce_elapsed_ms
            : sp1_workout_elapsed_ms(&s_workout, now);
        unsigned ev = sp1_workout_update(&s_workout, mag, now, &ended);
        uint32_t count = s_workout.core.count;
        if (state == SP1_PAUSED &&
            (now - s_workout.paused_at_ms) >= SP1_PAUSE_AUTO_END_MS) {
            pause_expired = true;
        }
        xSemaphoreGive(s_lock);

        if (pause_expired) {
            (void)workout_stop_with_reason("paused 10 min");
        }
        sp1_chowgym_ble_on_sample(now, true, (int16_t)a.x, (int16_t)a.y, (int16_t)a.z);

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
        if (ev & SP1_EV_SESSION_END) {
            session_ended(&ended, "auto-end", &stats_snap, ble_elapsed_ms);
        }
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
