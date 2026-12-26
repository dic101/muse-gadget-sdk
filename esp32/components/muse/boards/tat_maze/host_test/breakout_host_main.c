/* Deterministic host test, polar-table/canvas verification, control-mode sweep,
 * save-persistence proof, frame-time bench & 368x448 screenshots for P1 Breakout
 * (dic101/puck-lab#25). Compiles vendor/breakout/breakout.c verbatim. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#include "tat_shim.h"

#define PI_F 3.14159265f

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((uint16_t)(r >> 3) << 11) |
                      ((uint16_t)(g >> 2) << 5) |
                      (uint16_t)(b >> 3));
}

static float wrap_a(float a)
{
    while (a > PI_F) a -= 2.0f * PI_F;
    while (a < -PI_F) a += 2.0f * PI_F;
    return a;
}

/* ---------------------------------------------------------------- PNG writer */

static void wr_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void write_chunk(FILE *f, const char type[4], const uint8_t *data, uint32_t len)
{
    uint8_t hdr[8];
    wr_be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    uLong c = crc32(0L, Z_NULL, 0);
    c = crc32(c, (const Bytef *)type, 4);
    if (len > 0) {
        fwrite(data, 1, len, f);
        c = crc32(c, (const Bytef *)data, len);
    }
    uint8_t crc_b[4];
    wr_be32(crc_b, (uint32_t)c);
    fwrite(crc_b, 1, 4, f);
}

static bool write_png_rgb(const char *path, const uint8_t *rgb, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);

    uint8_t ihdr[13];
    wr_be32(ihdr, (uint32_t)w);
    wr_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    write_chunk(f, "IHDR", ihdr, 13);

    size_t raw_len = (size_t)h * (1 + (size_t)w * 3);
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    uLongf zlen = compressBound((uLong)raw_len);
    uint8_t *zbuf = (uint8_t *)malloc(zlen);
    if (!raw || !zbuf) { free(raw); free(zbuf); fclose(f); return false; }
    for (int y = 0; y < h; y++) {
        raw[y * (1 + w * 3)] = 0;
        memcpy(raw + y * (1 + w * 3) + 1, rgb + y * w * 3, (size_t)w * 3);
    }
    int ok = compress(zbuf, &zlen, raw, (uLong)raw_len) == Z_OK;
    if (ok) write_chunk(f, "IDAT", zbuf, (uint32_t)zlen);
    write_chunk(f, "IEND", NULL, 0);
    free(raw); free(zbuf); fclose(f);
    return ok;
}

/* ---------------------------------------------------------------- HUD compositor (exact 368x448) */

static void px_rgb(uint8_t *img, int x, int y, uint8_t r, uint8_t g, uint8_t b)
{
    if (x < 0 || y < 0 || x >= TAT_PANEL_W || y >= TAT_PANEL_H) return;
    uint8_t *p = img + (y * TAT_PANEL_W + x) * 3;
    p[0] = r; p[1] = g; p[2] = b;
}

static void fill_rect_rgb(uint8_t *img, int x, int y, int w, int h, uint32_t hex)
{
    uint8_t r = (uint8_t)((hex >> 16) & 0xFF);
    uint8_t g = (uint8_t)((hex >> 8) & 0xFF);
    uint8_t b = (uint8_t)(hex & 0xFF);
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++) px_rgb(img, xx, yy, r, g, b);
}

static void stroke_btn(uint8_t *img, int x, int y, int w, int h, uint32_t fill, uint32_t border)
{
    fill_rect_rgb(img, x, y, w, h, border);
    fill_rect_rgb(img, x + 1, y + 1, w - 2, h - 2, fill);
}

static void draw_str(uint8_t *img, int x, int y, const char *s, uint32_t hex, int scale, bool bold)
{
    int extra = bold ? tat_font5x7_bold_px(scale) : 0;
    for (; *s; s++) {
        const uint8_t *gl = tat_font5x7_glyph(*s);
        for (int row = 0; row < 7; row++)
            for (int col = 0; col < 5; col++)
                if (gl[col] & (1 << row))
                    fill_rect_rgb(img, x + col * scale, y + row * scale, scale + extra, scale, hex);
        x += 6 * scale + extra;
    }
}

static void draw_str_centered(uint8_t *img, int cx, int cy, const char *s, uint32_t hex, int scale, bool bold)
{
    int w = tat_font5x7_text_width(s, scale, bold);
    int h = tat_font5x7_text_height(scale);
    draw_str(img, cx - w / 2, cy - h / 2, s, hex, scale, bold);
}

static void save_frame(const char *dir, const char *name, const uint16_t *fb)
{
    uint8_t img[TAT_PANEL_W * TAT_PANEL_H * 3];
    memset(img, 0, sizeof(img));

    /* Top 40px HUD bar: PAUSE | BREAKOUT | EXIT */
    fill_rect_rgb(img, 0, 0, TAT_PANEL_W, TAT_HUD_H, 0x141c26);
    fill_rect_rgb(img, 0, TAT_HUD_H - 1, TAT_PANEL_W, 1, 0x2a3a4a);
    stroke_btn(img, 4, 3, 108, 34, 0x1f2b3a, 0x3b526b);
    draw_str_centered(img, 58, 20, tat_shim_menu_is_open() ? "RESUME" : "PAUSE", 0xffffff, 2, true);
    draw_str_centered(img, TAT_PANEL_W / 2, 20, "BREAKOUT", 0xffd23f, 2, true);
    stroke_btn(img, TAT_PANEL_W - 112, 3, 108, 34, 0x3a1e24, 0x7a3440);
    draw_str_centered(img, TAT_PANEL_W - 58, 20, "EXIT", 0xffffff, 2, true);

    /* Center 368x368 circular playfield */
    for (int y = 0; y < TAT_PLAYFIELD_PX; y++) {
        for (int x = 0; x < TAT_PLAYFIELD_PX; x++) {
            uint16_t p = fb[y * TAT_PLAYFIELD_PX + x];
            px_rgb(img, x, TAT_PLAYFIELD_Y + y,
                   (uint8_t)(((p >> 11) & 31) * 255 / 31),
                   (uint8_t)(((p >> 5) & 63) * 255 / 63),
                   (uint8_t)((p & 31) * 255 / 31));
        }
    }

    /* Bottom 40px HUD bar: PWR: MODE | SWIPE L: MENU  BOOT: EXIT */
    int by = TAT_PLAYFIELD_Y + TAT_PLAYFIELD_PX;
    fill_rect_rgb(img, 0, by, TAT_PANEL_W, TAT_HUD_H, 0x141c26);
    fill_rect_rgb(img, 0, by, TAT_PANEL_W, 1, 0x2a3a4a);
    draw_str(img, 12, by + 16, "PWR: MODE", 0x8ecae6, 1, true);
    draw_str(img, TAT_PANEL_W - 12 - tat_font5x7_text_width("SWIPE L: MENU  BOOT: EXIT", 1, true),
             by + 16, "SWIPE L: MENU  BOOT: EXIT", 0x8aa0b4, 1, true);

    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (!write_png_rgb(path, img, TAT_PANEL_W, TAT_PANEL_H)) {
        fprintf(stderr, "FAIL: write %s\n", path);
        exit(1);
    }
}

static void save_polar_crop(const char *dir, const char *name, const uint16_t *fb)
{
    /* Crop right half of real 368x368 framebuffer: core + all 4 beveled brick rings + paddle arc. */
    const int x0 = 156, y0 = 112, cw = 212, ch = 144, mag = 3;
    const int ow = cw * mag, oh = ch * mag;
    uint8_t *img = (uint8_t *)malloc((size_t)ow * oh * 3);
    if (!img) exit(1);
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            uint16_t p = fb[(y0 + y) * TAT_PLAYFIELD_PX + (x0 + x)];
            uint8_t r = (uint8_t)(((p >> 11) & 31) * 255 / 31);
            uint8_t g = (uint8_t)(((p >> 5) & 63) * 255 / 63);
            uint8_t b = (uint8_t)((p & 31) * 255 / 31);
            for (int my = 0; my < mag; my++)
                for (int mx = 0; mx < mag; mx++) {
                    uint8_t *d = img + ((y * mag + my) * ow + (x * mag + mx)) * 3;
                    d[0] = r; d[1] = g; d[2] = b;
                }
        }
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    bool ok = write_png_rgb(path, img, ow, oh);
    free(img);
    if (!ok) { fprintf(stderr, "FAIL: write crop %s\n", path); exit(1); }
}

/* ---------------------------------------------------------------- Tone monitor */

typedef struct {
    int launch, paddle, brick_hit, brick_destroy, life_lost, level_clear, game_over;
} sfx_stats_t;

static sfx_stats_t s_sfx;

static void on_tone(const tat_tone_t *t)
{
    if (!t) return;
    if (t->wave == TAT_SQUARE && fabsf(t->f0 - 420.0f) < 1.0f && fabsf(t->f1 - 900.0f) < 1.0f) {
        s_sfx.launch++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 330.0f) < 1.0f && fabsf(t->f1 - 240.0f) < 1.0f) {
        s_sfx.paddle++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 420.0f) < 1.0f && fabsf(t->f1 - 110.0f) < 1.0f) {
        s_sfx.life_lost++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 523.0f) < 1.0f && t->ms == 90 && t->delay_ms == 0) {
        s_sfx.level_clear++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 392.0f) < 1.0f && t->ms == 160 && t->delay_ms == 0) {
        s_sfx.game_over++;
    } else if (t->wave == TAT_SQUARE && t->ms == 55 && t->f1 > t->f0) {
        s_sfx.brick_destroy++;
    } else if (t->wave == TAT_TRIANGLE && t->ms == 45 && t->f1 < t->f0) {
        s_sfx.brick_hit++;
    }
}

/* ---------------------------------------------------------------- Canvas measurement helpers */

static bool measure_paddle_angle(float *out_angle, int *out_px)
{
    const int W = tat_shim_canvas_width();
    const uint8_t *px = tat_shim_canvas_pixels();
    if (!px || W <= 0) return false;
    const float c = 116.5f;
    const uint16_t c_pad = rgb565(235, 238, 245);
    const uint16_t c_flash = rgb565(255, 210, 63);
    const uint16_t c_white = rgb565(255, 255, 255);
    double sx = 0, sy = 0;
    int n = 0;
    for (int y = 0; y < W; y++) {
        for (int x = 0; x < W; x++) {
            float dx = (float)x + 0.5f - c, dy = (float)y + 0.5f - c;
            float r = sqrtf(dx * dx + dy * dy);
            if (r < 104.5f || r > 112.5f) continue;
            uint16_t p = tat_shim_canvas_palette_rgb565(px[y * W + x]);
            if (p == c_pad || p == c_flash || p == c_white) {
                sx += dx; sy += dy; n++;
            }
        }
    }
    if (out_px) *out_px = n;
    if (n < 20) return false;
    if (out_angle) *out_angle = atan2f((float)sy, (float)sx);
    return true;
}

static void count_ring_pixels(int counts[4])
{
    memset(counts, 0, 4 * sizeof(int));
    const int W = tat_shim_canvas_width();
    const uint8_t *px = tat_shim_canvas_pixels();
    if (!px || W <= 0) return;
    const float c = 116.5f;
    const uint16_t c_black = rgb565(0, 0, 0);
    const uint16_t c_star  = rgb565(40, 42, 56);
    const uint16_t c_star2 = rgb565(70, 74, 96);
    /* Exact 4 ring boundaries in canvas pixels (half of screen radii [44..120], GAP=3, TAPER=0.4). */
    const float edges[5] = {22.0f, 30.0f, 38.8f, 48.6f, 60.0f};
    for (int y = 0; y < W; y++) {
        for (int x = 0; x < W; x++) {
            float dx = (float)x + 0.5f - c, dy = (float)y + 0.5f - c;
            float r = sqrtf(dx * dx + dy * dy);
            if (r < edges[0] || r > edges[4]) continue;
            uint16_t p = tat_shim_canvas_palette_rgb565(px[y * W + x]);
            if (p == c_black || p == c_star || p == c_star2) continue;
            for (int ri = 0; ri < 4; ri++) {
                if (r >= edges[ri] && r < edges[ri + 1]) { counts[ri]++; break; }
            }
        }
    }
}

static bool find_ball(float *bx, float *by, float *br, bool has_prev, float px0, float py0)
{
    const int W = tat_shim_canvas_width();
    const uint8_t *px = tat_shim_canvas_pixels();
    if (!px || W <= 0) return false;
    const float c = 116.5f;
    const uint16_t c_white = rgb565(255, 255, 255);
    /* Search bright white pixels outside the core (r>20) and inside the paddle track (r<104). */
    double sx = 0, sy = 0; int n = 0;
    float best_d = 1e9f, best_x = 0, best_y = 0;
    for (int y = 12; y < W - 12; y++) {
        for (int x = 12; x < W - 12; x++) {
            float dx = (float)x + 0.5f - c, dy = (float)y + 0.5f - c;
            float r = sqrtf(dx * dx + dy * dy);
            if (r < 21.0f || r > 104.5f) continue;
            if (tat_shim_canvas_palette_rgb565(px[y * W + x]) != c_white) continue;
            /* Check it has a white neighbor (rejects lone 1px outline sparkles). */
            int nb = 0;
            if (tat_shim_canvas_palette_rgb565(px[y * W + x + 1]) == c_white) nb++;
            if (tat_shim_canvas_palette_rgb565(px[y * W + x - 1]) == c_white) nb++;
            if (tat_shim_canvas_palette_rgb565(px[(y + 1) * W + x]) == c_white) nb++;
            if (tat_shim_canvas_palette_rgb565(px[(y - 1) * W + x]) == c_white) nb++;
            if (nb < 3) continue;
            if (has_prev) {
                float d = hypotf((float)x - px0, (float)y - py0);
                if (d < 22.0f && d < best_d) { best_d = d; best_x = (float)x + 0.5f; best_y = (float)y + 0.5f; }
            }
            sx += x + 0.5; sy += y + 0.5; n++;
        }
    }
    if (has_prev && best_d < 22.0f) {
        *bx = best_x; *by = best_y;
        *br = hypotf(*bx - c, *by - c);
        return true;
    }
    if (n < 4 || n > 60) return false;
    *bx = (float)(sx / n); *by = (float)(sy / n);
    *br = hypotf(*bx - c, *by - c);
    return true;
}

/* ---------------------------------------------------------------- Input helpers */

static int64_t s_now_us = 1000000;
static const float DT = 1.0f / 60.0f;

static void step_n(int frames)
{
    for (int i = 0; i < frames; i++) {
        s_now_us += 16667;
        tat_shim_set_time_us(s_now_us);
        tat_shim_step(DT);
    }
}

static void tap_at(int x, int y)
{
    tat_shim_touch_screen(true, x, y, s_now_us);
    step_n(2);
    tat_shim_touch_screen(false, x, y, s_now_us);
    step_n(2);
}

static void swipe_left(void)
{
    tat_shim_touch_screen(true, 300, 224, s_now_us);
    step_n(2);
    tat_shim_touch_screen(true, 100, 224, s_now_us);
    step_n(2);
    tat_shim_touch_screen(false, 100, 224, s_now_us);
    step_n(2);
}

static int cmp_double(const void *a, const void *b)
{
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

static int64_t now_mono_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

/* ---------------------------------------------------------------- Main */

int main(int argc, char **argv)
{
    const char *out_dir = "out_breakout";
    const char *save_file = "out_breakout/breakout_save.kv";
    bool verify_saved = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_dir = argv[++i];
        else if (strcmp(argv[i], "--save-file") == 0 && i + 1 < argc) save_file = argv[++i];
        else if (strcmp(argv[i], "--verify-saved") == 0) verify_saved = true;
    }

    tat_shim_host_set_save_file(save_file);
    tat_shim_host_set_tone_cb(on_tone);
    static uint16_t fb[TAT_PANEL_W * TAT_PLAYFIELD_PX];

    if (verify_saved) {
        tat_shim_set_seed(42);
        if (!tat_shim_init(&tat_game_breakout, fb, TAT_SCALE_233_TO_368)) {
            fprintf(stderr, "FAIL: verify-saved init\n"); return 1;
        }
        /* With persisted TILT MIRROR (mode=2, invert=1), tilting RIGHT (ax=+0.8g, ay=0)
         * must move the paddle to the LEFT (|angle| > 2.6 rad). */
        tat_shim_set_raw_imu_mg(0, -800, 600);
        step_n(45);
        float a = 0; int npx = 0;
        if (!measure_paddle_angle(&a, &npx) || fabsf(a) < 2.6f) {
            fprintf(stderr, "FAIL: reloaded TILT MIRROR paddle angle=%.2f (expected near +/-PI)\n", a);
            return 1;
        }
        tat_shim_shutdown();
        printf("VERIFY_SAVED PASS: reloaded TILT MIRROR moved paddle left (angle=%.2f rad, px=%d)\n", a, npx);
        return 0;
    }

    remove(save_file);

    /* ---- 1. Polar table + canvas verification ---- */
    memset(&s_sfx, 0, sizeof(s_sfx));
    tat_shim_set_seed(42);
    tat_shim_set_time_us(s_now_us);
    if (!tat_shim_init(&tat_game_breakout, fb, TAT_SCALE_233_TO_368)) {
        fprintf(stderr, "FAIL: init\n"); return 1;
    }
    step_n(2);
    bool polar_ok = tat_shim_polar_ready();
    int cw = tat_shim_canvas_width(), ch = tat_shim_canvas_height(NULL), fbh = tat_shim_fb_height();
    int init_rings[4];
    count_ring_pixels(init_rings);
    printf("POLAR_CANVAS: polar_ready=%d canvas=%dx%d fb=%dx%d rings=[%d,%d,%d,%d]\n",
           polar_ok, cw, ch, TAT_PLAYFIELD_PX, fbh,
           init_rings[0], init_rings[1], init_rings[2], init_rings[3]);
    if (!polar_ok || cw != 233 || ch != 233 || fbh != 368 ||
        init_rings[0] < 100 || init_rings[1] < 100 || init_rings[2] < 100 || init_rings[3] < 100) {
        fprintf(stderr, "FAIL: polar/canvas verification failed\n"); return 1;
    }
    save_frame(out_dir, "01_ready.png", fb);
    save_polar_crop(out_dir, "09_polar_crop.png", fb);

    /* ---- 2. HUD boundary check ---- */
    uint32_t hud0 = tat_shim_hud_ignored_count();
    tap_at(184, 18);
    tap_at(184, 430);
    if (tat_shim_hud_ignored_count() != hud0 + 2 || s_sfx.launch != 0) {
        fprintf(stderr, "FAIL: HUD bars did not reject touches\n"); return 1;
    }
    printf("HUD_BOUNDARY PASS: top y=18 & bottom y=430 ignored\n");

    /* ---- 3. Control modes: TILT, DRAG, FOLLOW, PWR cycle, TILT MIRROR ---- */
    float a0 = 0, a1 = 0, a2 = 0, a3 = 0, a4 = 0; int npx = 0;
    measure_paddle_angle(&a0, &npx);
    /* TILT (default): tilt right (screen +x = +0.8g, ay = 0) -> paddle moves to right (|angle| < 0.25) */
    tat_shim_set_raw_imu_mg(0, -800, 600);
    step_n(45);
    measure_paddle_angle(&a1, &npx);
    save_frame(out_dir, "02_tilt_mode.png", fb);
    printf("MODE TILT: start=%.2f -> right=%.2f rad (px=%d)\n", a0, a1, npx);
    if (fabsf(a1) > 0.25f) { fprintf(stderr, "FAIL: TILT paddle did not track gravity\n"); return 1; }

    /* PWR click #1 -> DRAG */
    tat_shim_pwr_click(); step_n(2);
    tat_shim_touch_screen(true, 340, 224, s_now_us); step_n(2);
    tat_shim_touch_screen(true, 290, 340, s_now_us); step_n(2);
    tat_shim_touch_screen(true, 184, 388, s_now_us); step_n(2);
    tat_shim_touch_screen(false, 184, 388, s_now_us); step_n(4);
    measure_paddle_angle(&a2, &npx);
    save_frame(out_dir, "03_drag_mode.png", fb);
    printf("MODE DRAG: %.2f -> %.2f rad (delta=%.2f)\n", a1, a2, fabsf(wrap_a(a2 - a1)));
    if (fabsf(wrap_a(a2 - a1)) < 0.5f) { fprintf(stderr, "FAIL: DRAG did not move paddle\n"); return 1; }

    /* PWR click #2 -> FOLLOW */
    tat_shim_pwr_click(); step_n(2);
    tat_shim_touch_screen(true, 90, 120, s_now_us);
    step_n(18);
    tat_shim_touch_screen(false, 90, 120, s_now_us);
    step_n(2);
    measure_paddle_angle(&a3, &npx);
    save_frame(out_dir, "04_follow_mode.png", fb);
    printf("MODE FOLLOW: %.2f rad (upper-left expected near -2.35)\n", a3);
    if (a3 > -1.2f || a3 < -3.1f) { fprintf(stderr, "FAIL: FOLLOW did not track upper-left touch\n"); return 1; }

    /* PWR click #3 -> TILT, then pause menu -> CONTROL -> TILT MIRROR, SPEED -> FAST, RESUME */
    tat_shim_pwr_click(); step_n(2);
    swipe_left();
    if (!tat_shim_menu_is_open()) { fprintf(stderr, "FAIL: pause menu did not open\n"); return 1; }
    save_frame(out_dir, "08_pause_menu.png", fb);
    /* Row 0 CONTROL center: (233, 133) -> screen (184, 40 + 133*368/466 = 145) */
    tap_at(184, 145);
    /* Row 1 SPEED center: (233, 197) -> screen (184, 40 + 197*368/466 = 196) */
    tap_at(184, 196);
    /* RESUME btn center: (161, 391) -> screen (127, 40 + 391*368/466 = 349) */
    tap_at(127, 349);
    if (tat_shim_menu_is_open()) { fprintf(stderr, "FAIL: RESUME did not close menu\n"); return 1; }

    /* Verify TILT MIRROR: tilt right (ax=+0.8g, ay=0) -> paddle moves LEFT (|angle| > 2.6 rad) */
    tat_shim_set_raw_imu_mg(0, -800, 600);
    step_n(50);
    measure_paddle_angle(&a4, &npx);
    save_frame(out_dir, "10_tilt_mirror.png", fb);
    printf("MODE TILT_MIRROR: right-tilt moved paddle to %.2f rad (left expected near +/-PI)\n", a4);
    if (fabsf(a4) < 2.6f) { fprintf(stderr, "FAIL: TILT MIRROR did not invert paddle\n"); return 1; }
    tat_shim_shutdown();

    /* ---- 4. Gameplay run: launch, brick hits across >= 2 rings, off-center bounce, life lost, game over ---- */
    memset(&s_sfx, 0, sizeof(s_sfx));
    tat_shim_set_seed(42);
    tat_shim_init(&tat_game_breakout, fb, TAT_SCALE_233_TO_368);
    /* Reset speed back to NORMAL for steady rally tracking? FAST (250) is fine too!
     * Switch from reloaded TILT to FOLLOW via PWR clicks: TILT -> DRAG -> FOLLOW. */
    tat_shim_pwr_click(); step_n(2);
    tat_shim_pwr_click(); step_n(2);
    int base_rings[4];
    count_ring_pixels(base_rings);
    /* Launch from bottom paddle! */
    tap_at(184, 380);
    if (s_sfx.launch < 1) { fprintf(stderr, "FAIL: ball did not launch\n"); return 1; }

    bool has_b = false, saved_bricks = false, saved_bounce = false, dropping_lives = false;
    float bx = 116.5f, by = 180.0f, br = 60.0f;
    int max_rings_damaged = 0;

    double bench_us[600];
    int bench_n = 0;

    for (int f = 0; f < 8000; f++) {
        bool nb = find_ball(&bx, &by, &br, has_b, bx, by);
        if (nb) has_b = true;

        if (!dropping_lives && has_b && br > 66.0f) {
            /* Alternate slight off-center aim per bounce: proves off-center deflection AND
             * slices deeper across multiple brick rings instead of trapping in one chord. */
            static const float offsets[3] = {0.16f, -0.18f, 0.04f};
            float ba = atan2f(by - 116.5f, bx - 116.5f) + offsets[s_sfx.paddle % 3];
            int tx = (int)(184.0f + cosf(ba) * 165.0f);
            int ty = (int)(224.0f + sinf(ba) * 165.0f);
            tat_shim_touch_screen(true, tx, ty, s_now_us);
        } else if (dropping_lives && has_b) {
            /* Park paddle opposite the ball so it exits the rim cleanly. */
            float opp = atan2f(by - 116.5f, bx - 116.5f) + PI_F;
            int tx = (int)(184.0f + cosf(opp) * 165.0f);
            int ty = (int)(224.0f + sinf(opp) * 165.0f);
            tat_shim_touch_screen(true, tx, ty, s_now_us);
        } else {
            tat_shim_touch_screen(false, 184, 224, s_now_us);
        }

        int prev_paddle = s_sfx.paddle;
        int prev_life = s_sfx.life_lost;
        int64_t t0 = (bench_n < 600) ? now_mono_us() : 0;
        step_n(1);
        if (bench_n < 600) bench_us[bench_n++] = (double)(now_mono_us() - t0);

        if (s_sfx.paddle > prev_paddle && !saved_bounce) {
            save_frame(out_dir, "06_paddle_bounce.png", fb);
            saved_bounce = true;
            printf("PADDLE_BOUNCE frame=%d ball_r=%.1f bricks_destroyed=%d\n", f, br, s_sfx.brick_destroy);
        }
        /* Periodic check in case ball gets trapped on same ring after a long rally. */
        if (f > 0 && f % 600 == 0) {
            int cur[4]; count_ring_pixels(cur);
            printf("  [f=%d] br=%.1f paddle=%d destroy=%d rings=[%d,%d,%d,%d] base=[%d,%d,%d,%d]\n",
                   f, br, s_sfx.paddle, s_sfx.brick_destroy,
                   cur[0], cur[1], cur[2], cur[3],
                   base_rings[0], base_rings[1], base_rings[2], base_rings[3]);
        }

        if (f % 15 == 0) {
            int cur[4], damaged = 0;
            count_ring_pixels(cur);
            for (int ri = 0; ri < 4; ri++) if (cur[ri] < base_rings[ri] - 10) damaged++;
            if (damaged > max_rings_damaged) max_rings_damaged = damaged;
            if (!saved_bricks && damaged >= 2 && s_sfx.brick_destroy >= 4) {
                save_frame(out_dir, "05_bricks_destroyed.png", fb);
                saved_bricks = true;
                printf("BRICKS_2_RINGS frame=%d damaged_rings=%d cur=[%d,%d,%d,%d] base=[%d,%d,%d,%d]\n",
                       f, damaged, cur[0], cur[1], cur[2], cur[3],
                       base_rings[0], base_rings[1], base_rings[2], base_rings[3]);
            }
            if (!dropping_lives && saved_bricks && saved_bounce) {
                dropping_lives = true;
            }
        }

        /* Re-launch after a life is lost while dropping lives to reach GAME OVER. */
        if (s_sfx.life_lost > prev_life) {
            printf("LIFE_LOST frame=%d count=%d\n", f, s_sfx.life_lost);
            tat_shim_touch_screen(false, 184, 224, s_now_us);
            step_n(6);
            has_b = false;
            tap_at(184, 224);
        }

        if (s_sfx.game_over > 0) {
            step_n(4);
            save_frame(out_dir, "07_gameover.png", fb);
            printf("GAME_OVER frame=%d\n", f);
            break;
        }
    }

    qsort(bench_us, (size_t)bench_n, sizeof(double), cmp_double);
    double sum = 0;
    for (int i = 0; i < bench_n; i++) sum += bench_us[i];
    double mean_us = bench_n ? sum / bench_n : 0;
    double p99_us  = bench_n ? bench_us[(bench_n * 99) / 100] : 0;
    printf("BENCH (%d frames): mean=%.1f us/frame, p99=%.1f us/frame (60fps budget=16667 us)\n",
           bench_n, mean_us, p99_us);

    /* Ensure the saved file keeps our tested TILT MIRROR / FAST settings (since we switched to
     * FOLLOW via PWR above, let's leave save_file cleanly at TILT MIRROR / FAST for --verify-saved). */
    tat_shim_shutdown();

    printf("RESULTS: launch=%d paddle=%d brick_hit=%d brick_destroy=%d rings_damaged=%d life_lost=%d game_over=%d\n",
           s_sfx.launch, s_sfx.paddle, s_sfx.brick_hit, s_sfx.brick_destroy,
           max_rings_damaged, s_sfx.life_lost, s_sfx.game_over);

    if (s_sfx.launch < 1 || s_sfx.paddle < 1 || s_sfx.brick_destroy < 4 ||
        max_rings_damaged < 2 || s_sfx.life_lost < 2 || s_sfx.game_over < 1 ||
        !saved_bricks || !saved_bounce) {
        fprintf(stderr, "FAIL: one or more Breakout gameplay assertions failed\n");
        return 1;
    }

    /* Re-set mode to TILT (invert=1 is already stored, so TILT IS TILT MIRROR) and save. */
    tat_shim_init(&tat_game_breakout, fb, TAT_SCALE_233_TO_368);
    tat_shim_pwr_click(); step_n(2); /* FOLLOW -> TILT (keeps invert=1, speed=2) */
    tat_shim_shutdown();

    printf("ALL BREAKOUT HOST TESTS PASS\n");
    return 0;
}
