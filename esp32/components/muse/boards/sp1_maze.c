/* SP1 Marble Maze overlay (dic101/puck-lab#18).
 * All game buffers and the 368x368 RGB565 playfield live in PSRAM.
 * Zero-initialized statics go to .ext_ram.bss via linker.lf. */
#include "sp1_maze.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"

#include "muse_ui.h"
#include "sp1_trampoline.h"
#include "tat_maze/tat_shim.h"

static const char *TAG = "sp1_maze";

static atomic_bool s_open;
static atomic_bool s_keep_awake;
static atomic_bool s_exit_req;
static atomic_bool s_pwr_click;

static uint16_t *s_fb;
static lv_image_dsc_t s_fb_dsc;
static lv_obj_t *s_overlay;
static lv_obj_t *s_playfield;
static lv_obj_t *s_pause_lbl;
static lv_obj_t *s_best_lbl;
static lv_timer_t *s_timer;
static int64_t s_last_us;
static bool s_last_menu_open;
static int s_last_best;
static bool s_best_unit_m;
static lv_point_t s_pause_press_pt;
static lv_point_t s_exit_press_pt;

static bool drift_ok(lv_point_t a, lv_point_t b)
{
    int dx = a.x - b.x;
    int dy = a.y - b.y;
    return dx <= 48 && dx >= -48 && dy <= 48 && dy >= -48;
}

static void hud_pause_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    if (indev) lv_indev_get_point(indev, &pt);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        s_pause_press_pt = pt;
        return;
    }
    if (code == LV_EVENT_RELEASED && drift_ok(pt, s_pause_press_pt)) {
        tat_shim_menu_toggle();
    }
}

static void hud_exit_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    if (indev) lv_indev_get_point(indev, &pt);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        s_exit_press_pt = pt;
        return;
    }
    if (code == LV_EVENT_RELEASED && drift_ok(pt, s_exit_press_pt)) {
        sp1_maze_close();
    }
}

static void playfield_touch_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {TAT_PANEL_W / 2, TAT_PANEL_H / 2};
    if (indev) lv_indev_get_point(indev, &pt);
    bool down = (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING);
    tat_shim_touch_screen(down, pt.x, pt.y, esp_timer_get_time());
}

static void sync_hud_labels(void)
{
    bool menu_open = tat_shim_menu_is_open();
    if (menu_open != s_last_menu_open && s_pause_lbl) {
        s_last_menu_open = menu_open;
        lv_label_set_text(s_pause_lbl, menu_open ? "RESUME" : "PAUSE");
    }
    int best = tat_shim_best();
    if (best != s_last_best && s_best_lbl) {
        s_last_best = best;
        if (s_best_unit_m) {
            lv_label_set_text_fmt(s_best_lbl, "BEST %d M", best);
        } else {
            lv_label_set_text_fmt(s_best_lbl, "BEST %d", best);
        }
    }
}

static void maze_tick_cb(lv_timer_t *t)
{
    (void)t;
    if (!atomic_load(&s_open)) return;

    if (atomic_exchange(&s_exit_req, false)) {
        sp1_maze_close();
        return;
    }
    if (atomic_exchange(&s_pwr_click, false)) {
        tat_shim_pwr_click();
    }

    sp1_accel_t a;
    if (sp1_trampoline_accel_snapshot(&a)) {
        tat_shim_set_raw_imu_mg(a.x, a.y, a.z);
    }

    int64_t now_us = esp_timer_get_time();
    float dt = (float)(now_us - s_last_us) / 1000000.0f;
    s_last_us = now_us;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.05f) dt = 0.05f;

    tat_shim_step(dt);
    atomic_store(&s_keep_awake, tat_shim_keep_awake());

    if (tat_shim_exit_requested()) {
        sp1_maze_close();
        return;
    }
    sync_hud_labels();
    if (s_playfield) lv_obj_invalidate(s_playfield);
}

static void sp1_tat_open(const tat_game_t *game, tat_present_mode_t present)
{
    if (!game || atomic_load(&s_open)) return;

    const bool portrait = (present == TAT_PRESENT_PORTRAIT);
    const int fb_h = portrait ? TAT_PORTRAIT_PLAYFIELD_H : TAT_PLAYFIELD_PX;
    size_t fb_bytes = (size_t)TAT_PLAYFIELD_PX * (size_t)fb_h * sizeof(uint16_t);
    s_fb = (uint16_t *)heap_caps_malloc(fb_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_fb) {
        ESP_LOGE(TAG, "PSRAM alloc failed (%u B)", (unsigned)fb_bytes);
        return;
    }

    if (!tat_shim_init_ex(game, s_fb, TAT_SCALE_233_TO_368, present)) {
        ESP_LOGE(TAG, "tat_shim_init_ex(%s) failed", game->id ? game->id : "?");
        heap_caps_free(s_fb);
        s_fb = NULL;
        return;
    }

    s_best_unit_m = portrait;
    atomic_store(&s_exit_req, false);
    atomic_store(&s_pwr_click, false);
    atomic_store(&s_keep_awake, false);

    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, TAT_PANEL_W, TAT_PANEL_H);
    lv_obj_set_pos(s_overlay, 0, 0);
    lv_obj_set_style_bg_color(s_overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);

    /* Top 40px HUD bar:
     *   circle:   PAUSE (108) | TITLE          | EXIT (108)
     *   portrait: PAUSE (96)  | TITLE / BEST M | EXIT (96)  (no bottom dead bar) */
    lv_obj_t *top = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, TAT_PANEL_W, TAT_HUD_H);
    lv_obj_set_pos(top, 0, 0);
    lv_obj_set_style_bg_color(top, lv_color_hex(0x141c26), 0);
    lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(top, lv_color_hex(0x2a3a4a), 0);
    lv_obj_set_style_border_side(top, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(top, 1, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(top, LV_OBJ_FLAG_CLICKABLE);

    const int btn_w = portrait ? 96 : 108;
    lv_obj_t *pause_btn = lv_button_create(top);
    lv_obj_add_flag(pause_btn, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_set_size(pause_btn, btn_w, 34);
    lv_obj_set_pos(pause_btn, 4, 3);
    lv_obj_set_ext_click_area(pause_btn, 4);
    lv_obj_set_style_bg_color(pause_btn, lv_color_hex(0x1f2b3a), 0);
    lv_obj_set_style_border_color(pause_btn, lv_color_hex(0x3b526b), 0);
    lv_obj_set_style_border_width(pause_btn, 1, 0);
    lv_obj_set_style_radius(pause_btn, 8, 0);
    lv_obj_set_style_pad_all(pause_btn, 0, 0);
    lv_obj_add_event_cb(pause_btn, hud_pause_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(pause_btn, hud_pause_cb, LV_EVENT_RELEASED, NULL);
    s_pause_lbl = lv_label_create(pause_btn);
    lv_label_set_text(s_pause_lbl, "PAUSE");
    lv_obj_set_style_text_font(s_pause_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_pause_lbl, lv_color_white(), 0);
    lv_obj_remove_flag(s_pause_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(s_pause_lbl);

    lv_obj_t *title = lv_label_create(top);
    lv_label_set_text(title, game->name ? game->name : "GAME");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_make(game->accent_r, game->accent_g, game->accent_b), 0);
    lv_obj_remove_flag(title, LV_OBJ_FLAG_CLICKABLE);
    if (portrait) {
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 2);
        s_best_lbl = lv_label_create(top);
        lv_label_set_text_fmt(s_best_lbl, "BEST %d M", tat_shim_best());
        lv_obj_set_style_text_font(s_best_lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_best_lbl, lv_color_hex(0x8ecae6), 0);
        lv_obj_remove_flag(s_best_lbl, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(s_best_lbl, LV_ALIGN_BOTTOM_MID, 0, -2);
    } else {
        lv_obj_align(title, LV_ALIGN_CENTER, 0, 0);
    }

    lv_obj_t *exit_btn = lv_button_create(top);
    lv_obj_add_flag(exit_btn, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_set_size(exit_btn, btn_w, 34);
    lv_obj_set_pos(exit_btn, TAT_PANEL_W - (btn_w + 4), 3);
    lv_obj_set_ext_click_area(exit_btn, 4);
    lv_obj_set_style_bg_color(exit_btn, lv_color_hex(0x3a1e24), 0);
    lv_obj_set_style_border_color(exit_btn, lv_color_hex(0x7a3440), 0);
    lv_obj_set_style_border_width(exit_btn, 1, 0);
    lv_obj_set_style_radius(exit_btn, 8, 0);
    lv_obj_set_style_pad_all(exit_btn, 0, 0);
    lv_obj_add_event_cb(exit_btn, hud_exit_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(exit_btn, hud_exit_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_t *exit_lbl = lv_label_create(exit_btn);
    lv_label_set_text(exit_lbl, "EXIT");
    lv_obj_set_style_text_font(exit_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(exit_lbl, lv_color_white(), 0);
    lv_obj_remove_flag(exit_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(exit_lbl);

    /* Playfield: 368x368 circle at y=40..407, or 368x408 full portrait at y=40..447. */
    s_fb_dsc = (lv_image_dsc_t){
        .header.magic = LV_IMAGE_HEADER_MAGIC,
        .header.cf = LV_COLOR_FORMAT_RGB565,
        .header.w = TAT_PLAYFIELD_PX,
        .header.h = (uint32_t)fb_h,
        .header.stride = TAT_PLAYFIELD_PX * sizeof(uint16_t),
        .data_size = (uint32_t)fb_bytes,
        .data = (const uint8_t *)s_fb,
    };
    s_playfield = lv_image_create(s_overlay);
    lv_image_set_src(s_playfield, &s_fb_dsc);
    lv_obj_set_pos(s_playfield, 0, TAT_PLAYFIELD_Y);
    lv_obj_set_size(s_playfield, TAT_PLAYFIELD_PX, fb_h);
    lv_obj_remove_flag(s_playfield, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_playfield, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_playfield, playfield_touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_playfield, playfield_touch_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_playfield, playfield_touch_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_playfield, playfield_touch_cb, LV_EVENT_PRESS_LOST, NULL);

    if (!portrait) {
        /* Bottom 40px HUD bar (circle/letterbox games only): BEST N | SWIPE L: MENU  BOOT: EXIT */
        lv_obj_t *bot = lv_obj_create(s_overlay);
        lv_obj_remove_style_all(bot);
        lv_obj_set_size(bot, TAT_PANEL_W, TAT_HUD_H);
        lv_obj_set_pos(bot, 0, TAT_PLAYFIELD_Y + TAT_PLAYFIELD_PX);
        lv_obj_set_style_bg_color(bot, lv_color_hex(0x141c26), 0);
        lv_obj_set_style_bg_opa(bot, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(bot, lv_color_hex(0x2a3a4a), 0);
        lv_obj_set_style_border_side(bot, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(bot, 1, 0);
        lv_obj_remove_flag(bot, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(bot, LV_OBJ_FLAG_CLICKABLE);

        const bool no_best = (game->id && strcmp(game->id, "breakout") == 0);
        lv_obj_t *bot_left = lv_label_create(bot);
        if (no_best) {
            lv_label_set_text(bot_left, "PWR: MODE");
            s_best_lbl = NULL;
        } else {
            lv_label_set_text_fmt(bot_left, "BEST %d", tat_shim_best());
            s_best_lbl = bot_left;
        }
        lv_obj_set_style_text_font(bot_left, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(bot_left, lv_color_hex(0x8ecae6), 0);
        lv_obj_remove_flag(bot_left, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(bot_left, LV_ALIGN_LEFT_MID, 12, 0);

        lv_obj_t *hint = lv_label_create(bot);
        lv_label_set_text(hint, "SWIPE L: MENU  BOOT: EXIT");
        lv_obj_set_style_text_font(hint, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(hint, lv_color_hex(0x8aa0b4), 0);
        lv_obj_remove_flag(hint, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(hint, LV_ALIGN_RIGHT_MID, -12, 0);
    }

    s_last_menu_open = false;
    s_last_best = tat_shim_best();
    s_last_us = esp_timer_get_time();

    atomic_store(&s_open, true);
    muse_ui_refresh_swipe();

    /* Draw initial frame immediately. */
    tat_shim_step(1.0f / 60.0f);
    s_timer = lv_timer_create(maze_tick_cb, 16, NULL);
    ESP_LOGI(TAG, "opened %s (present=%s, fb=%u B PSRAM, canvas=%dx%d)",
             game->id ? game->id : "?", portrait ? "portrait" : "circle",
             (unsigned)fb_bytes, tat_shim_canvas_width(), tat_shim_canvas_height(NULL));
}

void sp1_maze_open(void)    { sp1_tat_open(&tat_game_maze, TAT_PRESENT_CIRCLE); }
void sp1_pindrop_open(void) { sp1_tat_open(&tat_game_pindrop, TAT_PRESENT_CIRCLE); }
void sp1_echo_open(void)    { sp1_tat_open(&tat_game_echo, TAT_PRESENT_CIRCLE); }
void sp1_jump_open(void)     { sp1_tat_open(&tat_game_jump, TAT_PRESENT_PORTRAIT); }
void sp1_breakout_open(void) { sp1_tat_open(&tat_game_breakout, TAT_PRESENT_CIRCLE); }

void sp1_maze_close(void)
{
    if (!atomic_exchange(&s_open, false)) return;

    atomic_store(&s_keep_awake, false);
    atomic_store(&s_exit_req, false);
    atomic_store(&s_pwr_click, false);

    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    tat_shim_shutdown();
    if (s_overlay) {
        lv_obj_delete(s_overlay);
        s_overlay = NULL;
    }
    s_playfield = NULL;
    s_pause_lbl = NULL;
    s_best_lbl = NULL;
    if (s_fb) {
        heap_caps_free(s_fb);
        s_fb = NULL;
    }
    muse_ui_refresh_swipe();
    ESP_LOGI(TAG, "closed");
}

void sp1_maze_poll_exit(void)
{
    if (atomic_load(&s_open) && atomic_exchange(&s_exit_req, false)) {
        sp1_maze_close();
    }
}

bool sp1_maze_is_open(void)     { return atomic_load(&s_open); }
bool sp1_maze_keep_awake(void)  { return atomic_load(&s_open) && atomic_load(&s_keep_awake); }
void sp1_maze_request_exit(void) { atomic_store(&s_exit_req, true); }
void sp1_maze_pwr_click(void)   { atomic_store(&s_pwr_click, true); }
