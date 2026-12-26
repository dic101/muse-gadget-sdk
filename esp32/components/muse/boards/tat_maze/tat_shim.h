/* Minimal tat_api shim for running Marble Maze on P1 (368x448) and on host tests. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tat/tat_api.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TAT_PANEL_W      368
#define TAT_PANEL_H      448
#define TAT_HUD_H        40
#define TAT_PLAYFIELD_PX 368
#define TAT_PLAYFIELD_Y  40
#define TAT_PORTRAIT_PLAYFIELD_H (TAT_PANEL_H - TAT_HUD_H) /* 408 px (y=40..447, no bottom bar) */
#define TAT_VIRTUAL_PX   466

typedef enum {
    TAT_SCALE_233_TO_368 = 0, /* Option A: 233x233 canvas scaled 368/233 (~1.58x) */
    TAT_SCALE_184_EXACT_2X = 1, /* Option B: 184x184 canvas scaled exact 2x = 368 */
} tat_scale_mode_t;

typedef enum {
    TAT_PRESENT_CIRCLE   = 0, /* 368x368 circular playfield at y=40..407, 40px top & bottom HUD */
    TAT_PRESENT_PORTRAIT = 1, /* 368x408 full-portrait playfield at y=40..447, 40px top HUD only */
} tat_present_mode_t;

/* Single named IMU calibration constant for Waveshare ESP32-S3-Touch-AMOLED-1.8 (P1).
 * Verified on P1 hardware 2026-12-25 (tilt back -> north, toward -> south; L/R ok):
 *   screen_ax (+right) = -imu_y_mg / 1000.0f
 *   screen_ay (+down)  = +imu_x_mg / 1000.0f
 *   screen_az          = +imu_z_mg / 1000.0f
 * Edit this constant alone if hardware gate shows an axis sign or swap mismatch. */
typedef struct {
    int8_t x_from_axis; /* 0=imu.x, 1=imu.y, 2=imu.z */
    int8_t x_sign;
    int8_t y_from_axis;
    int8_t y_sign;
    int8_t z_from_axis;
    int8_t z_sign;
} tat_imu_cal_t;

extern const tat_imu_cal_t TAT_IMU_CAL_WAVESHARE_S3_18;

/* Compiled with -Dtat_game=tat_game_<id> so vendored sources stay unmodified. */
extern const tat_game_t tat_game_maze;
extern const tat_game_t tat_game_pindrop;
extern const tat_game_t tat_game_echo;
extern const tat_game_t tat_game_jump;
extern const tat_game_t tat_game_breakout;

/* Lifecycle. fb must hold 368*368 (circle) or 368*408 (portrait) uint16_t pixels in RGB565. */
bool tat_shim_init(const tat_game_t *game, uint16_t *fb368, tat_scale_mode_t mode);
bool tat_shim_init_ex(const tat_game_t *game, uint16_t *fb,
                      tat_scale_mode_t mode, tat_present_mode_t present);
void tat_shim_step(float dt);
void tat_shim_shutdown(void);
#ifdef TAT_HOST_BUILD
typedef void (*tat_host_tone_cb_t)(const tat_tone_t *t);
typedef void (*tat_host_save_cb_t)(const char *ns, const char *key, int val);
void tat_shim_host_set_save_file(const char *path);
void tat_shim_host_set_assets(const uint8_t *ball, size_t ball_len,
                              const uint8_t *flag, size_t flag_len);
void tat_shim_host_set_game_assets(const tat_asset_t *assets, int count);
void tat_shim_host_set_tone_cb(tat_host_tone_cb_t cb);
void tat_shim_host_set_save_cb(tat_host_save_cb_t cb);
void tat_shim_host_preload_kv(const char *ns, const char *key, int val);
#endif

/* Inputs. */
void tat_shim_set_raw_imu_mg(int32_t ax_mg, int32_t ay_mg, int32_t az_mg);
void tat_shim_set_tilt_g(float ax, float ay, float az);
void tat_shim_touch_screen(bool down, int32_t screen_x, int32_t screen_y, int64_t now_us);
void tat_shim_pwr_click(void);
void tat_shim_set_seed(uint32_t seed); /* 0 = use esp_random() / default PRNG */

/* Controls & state queries. */
bool tat_shim_exit_requested(void);
bool tat_shim_menu_is_open(void);
void tat_shim_menu_toggle(void);
bool tat_shim_keep_awake(void);
int  tat_shim_best(void);
uint32_t tat_shim_tone_count(void);
uint32_t tat_shim_hud_ignored_count(void);
int  tat_shim_canvas_width(void);
int  tat_shim_canvas_height(const tat_canvas_t *c); /* NULL -> last created canvas */
int  tat_shim_fb_height(void);                      /* 368 in circle, 408 in portrait */
tat_present_mode_t tat_shim_present_mode(void);
bool tat_shim_polar_ready(void);
const uint8_t *tat_shim_canvas_pixels(void);
uint16_t tat_shim_canvas_palette_rgb565(uint8_t idx);
void tat_shim_set_time_us(int64_t now_us); /* optional override for host tests; -1 = system clock */

/* Font helpers (tat_font5x7.c). */
const uint8_t *tat_font5x7_glyph(char ch);
int tat_font5x7_bold_px(int scale);
int tat_font5x7_text_width(const char *s, int scale, bool bold);
int tat_font5x7_text_height(int scale);

#ifdef __cplusplus
}
#endif
