/* Deterministic host test, save-persistence proof & 368x448 screenshots for P1 Pin Drop (dic101/puck-lab#19).
 * Compiles vendor/pindrop/pindrop.c verbatim (-Dtat_game=tat_game_pindrop) against tat_shim.c. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#include "tat_shim.h"

/* ---------------------------------------------------------------- PNG writer (368x448 RGB8) */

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
    ihdr[8] = 8;
    ihdr[9] = 2;
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    write_chunk(f, "IHDR", ihdr, 13);

    size_t raw_len = (size_t)h * (1 + (size_t)w * 3);
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    uLongf zlen = compressBound((uLong)raw_len);
    uint8_t *zbuf = (uint8_t *)malloc(zlen);
    if (!raw || !zbuf) {
        free(raw);
        free(zbuf);
        fclose(f);
        return false;
    }
    for (int y = 0; y < h; y++) {
        raw[y * (1 + w * 3)] = 0;
        memcpy(raw + y * (1 + w * 3) + 1, rgb + y * w * 3, (size_t)w * 3);
    }
    int ok = compress(zbuf, &zlen, raw, (uLong)raw_len) == Z_OK;
    if (ok) write_chunk(f, "IDAT", zbuf, (uint32_t)zlen);
    write_chunk(f, "IEND", NULL, 0);
    free(raw);
    free(zbuf);
    fclose(f);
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
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) px_rgb(img, xx, yy, r, g, b);
    }
}

static void stroke_round_btn(uint8_t *img, int x, int y, int w, int h, uint32_t fill, uint32_t border)
{
    fill_rect_rgb(img, x, y, w, h, border);
    fill_rect_rgb(img, x + 1, y + 1, w - 2, h - 2, fill);
}

static void draw_str_rgb(uint8_t *img, int x, int y, const char *s, uint32_t hex, int scale, bool bold)
{
    uint8_t r = (uint8_t)((hex >> 16) & 0xFF);
    uint8_t g = (uint8_t)((hex >> 8) & 0xFF);
    uint8_t b = (uint8_t)(hex & 0xFF);
    int extra = bold ? tat_font5x7_bold_px(scale) : 0;
    for (; *s; s++) {
        const uint8_t *gl = tat_font5x7_glyph(*s);
        for (int row = 0; row < 7; row++) {
            for (int col = 0; col < 5; col++) {
                if (gl[col] & (1 << row)) {
                    fill_rect_rgb(img, x + col * scale, y + row * scale,
                                  scale + extra, scale, ((uint32_t)r << 16) | ((uint32_t)g << 8) | b);
                }
            }
        }
        x += 6 * scale + extra;
    }
}

static void draw_str_center_rgb(uint8_t *img, int cx, int cy, const char *s, uint32_t hex, int scale, bool bold)
{
    int w = tat_font5x7_text_width(s, scale, bold);
    int h = tat_font5x7_text_height(scale);
    draw_str_rgb(img, cx - w / 2, cy - h / 2, s, hex, scale, bold);
}

static void save_screenshot(const char *path, const uint16_t *fb368, bool paused, int best)
{
    uint8_t *img = (uint8_t *)calloc((size_t)TAT_PANEL_W * TAT_PANEL_H * 3, 1);
    if (!img) return;

    /* Top 40px HUD bar */
    fill_rect_rgb(img, 0, 0, TAT_PANEL_W, TAT_HUD_H, 0x141c26);
    fill_rect_rgb(img, 0, TAT_HUD_H - 1, TAT_PANEL_W, 1, 0x2a3a4a);
    stroke_round_btn(img, 4, 3, 108, 34, 0x1f2b3a, 0x3b526b);
    draw_str_center_rgb(img, 58, 20, paused ? "RESUME" : "PAUSE", 0xffffff, 2, false);
    draw_str_center_rgb(img, TAT_PANEL_W / 2, 20, "PIN DROP", 0xe43e60, 2, false);
    stroke_round_btn(img, TAT_PANEL_W - 112, 3, 108, 34, 0x3a1e24, 0x7a3440);
    draw_str_center_rgb(img, TAT_PANEL_W - 58, 20, "EXIT", 0xffffff, 2, false);

    /* Center 368x368 playfield */
    for (int y = 0; y < TAT_PLAYFIELD_PX; y++) {
        for (int x = 0; x < TAT_PLAYFIELD_PX; x++) {
            uint16_t c = fb368[y * TAT_PLAYFIELD_PX + x];
            uint8_t r = (uint8_t)(((c >> 11) & 31) * 255 / 31);
            uint8_t g = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            uint8_t b = (uint8_t)((c & 31) * 255 / 31);
            px_rgb(img, x, y + TAT_PLAYFIELD_Y, r, g, b);
        }
    }

    /* Bottom 40px HUD bar */
    int by = TAT_PLAYFIELD_Y + TAT_PLAYFIELD_PX;
    fill_rect_rgb(img, 0, by, TAT_PANEL_W, TAT_HUD_H, 0x141c26);
    fill_rect_rgb(img, 0, by, TAT_PANEL_W, 1, 0x2a3a4a);
    char bbuf[24];
    snprintf(bbuf, sizeof(bbuf), "BEST %d", best);
    draw_str_rgb(img, 12, by + 13, bbuf, 0x8ecae6, 2, false);
    const char *hint = "SWIPE L: MENU  BOOT: EXIT";
    int hw = tat_font5x7_text_width(hint, 1, true);
    draw_str_rgb(img, TAT_PANEL_W - 12 - hw, by + 16, hint, 0x8aa0b4, 1, true);

    bool ok = write_png_rgb(path, img, TAT_PANEL_W, TAT_PANEL_H);
    free(img);
    printf("  screenshot: %s (%dx%d) -> %s\n", path, TAT_PANEL_W, TAT_PANEL_H, ok ? "OK" : "FAIL");
    if (!ok) exit(1);
}

/* ---------------------------------------------------------------- canvas inspection */

static inline void rgb565_to_rgb8(uint16_t c, int *r, int *g, int *b)
{
    *r = ((c >> 11) & 31) * 255 / 31;
    *g = ((c >> 5) & 63) * 255 / 63;
    *b = (c & 31) * 255 / 31;
}

static bool find_hole(const uint8_t *cv, int w, float *hx, float *hy)
{
    double sx = 0, sy = 0;
    int cnt = 0;
    for (int y = 30; y < w - 30; y++) {
        for (int x = 30; x < w - 30; x++) {
            float dx = x - 116.5f, dy = y - 116.5f;
            if (dx * dx + dy * dy > 86.0f * 86.0f) continue;
            int r, g, b;
            rgb565_to_rgb8(tat_shim_canvas_palette_rgb565(cv[y * w + x]), &r, &g, &b);
            if (r < 25 && g < 25 && b < 40) {
                sx += x;
                sy += y;
                cnt++;
            }
        }
    }
    if (cnt < 20) return false;
    *hx = (float)(sx / cnt);
    *hy = (float)(sy / cnt);
    return true;
}

static bool find_ball(const uint8_t *cv, int w, float *bx, float *by)
{
    double sx = 0, sy = 0;
    int cnt = 0;
    for (int y = 30; y < w - 30; y++) {
        for (int x = 30; x < w - 30; x++) {
            float dx = x - 116.5f, dy = y - 116.5f;
            if (dx * dx + dy * dy > 86.0f * 86.0f) continue;
            int r, g, b;
            rgb565_to_rgb8(tat_shim_canvas_palette_rgb565(cv[y * w + x]), &r, &g, &b);
            /* Red ball (232,46,74), avoid cream board, gold rim, grey pins. */
            if (r > 195 && g < 85 && b < 110) {
                sx += x;
                sy += y;
                cnt++;
            }
        }
    }
    if (cnt < 8) return false;
    *bx = (float)(sx / cnt);
    *by = (float)(sy / cnt);
    return true;
}

static bool has_banner_color(const uint8_t *cv, int w, int tr, int tg, int tb, int tol)
{
    int hits = 0;
    for (int y = 102; y < 126 && y < w; y++) {
        for (int x = w / 2 - 70; x < w / 2 + 70 && x < w; x++) {
            if (x < 0) continue;
            int r, g, b;
            rgb565_to_rgb8(tat_shim_canvas_palette_rgb565(cv[y * w + x]), &r, &g, &b);
            if (abs(r - tr) <= tol && abs(g - tg) <= tol && abs(b - tb) <= tol) hits++;
        }
    }
    return hits >= 12;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static int64_t g_sim_us = 1000000LL;
static void step_n(int frames, float dt)
{
    for (int i = 0; i < frames; i++) {
        g_sim_us += (int64_t)(dt * 1000000.0f);
        tat_shim_set_time_us(g_sim_us);
        tat_shim_step(dt);
    }
}

static void do_tap(int sx, int sy)
{
    g_sim_us += 20000;
    tat_shim_set_time_us(g_sim_us);
    tat_shim_touch_screen(true, sx, sy, g_sim_us);
    tat_shim_step(1.0f / 60.0f);
    g_sim_us += 80000;
    tat_shim_set_time_us(g_sim_us);
    tat_shim_touch_screen(false, sx, sy, g_sim_us);
    tat_shim_step(1.0f / 60.0f);
}

static void do_swipe(int x0, int y0, int x1, int y1)
{
    g_sim_us += 20000;
    tat_shim_set_time_us(g_sim_us);
    tat_shim_touch_screen(true, x0, y0, g_sim_us);
    tat_shim_step(1.0f / 60.0f);
    g_sim_us += 60000;
    tat_shim_set_time_us(g_sim_us);
    tat_shim_touch_screen(true, (x0 + x1) / 2, (y0 + y1) / 2, g_sim_us);
    tat_shim_step(1.0f / 60.0f);
    g_sim_us += 60000;
    tat_shim_set_time_us(g_sim_us);
    tat_shim_touch_screen(false, x1, y1, g_sim_us);
    tat_shim_step(1.0f / 60.0f);
}

static uint64_t count_diff_u16(const uint16_t *a, const uint16_t *b, int n)
{
    uint64_t d = 0;
    for (int i = 0; i < n; i++) if (a[i] != b[i]) d++;
    return d;
}

static int cmp_double(const void *a, const void *b)
{
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

int main(int argc, char **argv)
{
    const char *out_dir = ".";
    const char *save_file = NULL;
    bool verify_saved = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_dir = argv[++i];
        else if (strcmp(argv[i], "--save-file") == 0 && i + 1 < argc) save_file = argv[++i];
        else if (strcmp(argv[i], "--verify-saved") == 0) verify_saved = true;
    }

    uint16_t *fb = (uint16_t *)calloc(TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX, sizeof(uint16_t));
    if (!fb) return 1;
    char pbuf[320];

    if (save_file) tat_shim_host_set_save_file(save_file);

    /* ---- Mode 2: fresh OS process verifying persisted save file ---- */
    if (verify_saved) {
        printf("=== P1 Pin Drop save-persistence restart verification ===\n");
        if (!tat_shim_init(&tat_game_pindrop, fb, TAT_SCALE_233_TO_368)) {
            fprintf(stderr, "FAIL: init failed\n");
            return 1;
        }
        step_n(2, 1.0f / 60.0f);
        if (tat_shim_best() < 2) {
            fprintf(stderr, "FAIL: expected reloaded best>=2, got %d\n", tat_shim_best());
            return 1;
        }
        snprintf(pbuf, sizeof(pbuf), "%s/pindrop_reloaded_lvl2.png", out_dir);
        save_screenshot(pbuf, fb, false, tat_shim_best());
        printf("PASS Save reload: new process loaded tat_pindrop/best=%d from disk\n", tat_shim_best());
        tat_shim_shutdown();
        free(fb);
        return 0;
    }

    /* ---- Mode 1: full deterministic gameplay suite ---- */
    printf("=== P1 Pin Drop host test (level 1 deterministic seed) ===\n");
    if (save_file) remove(save_file);

    tat_shim_set_tilt_g(0.0f, 0.0f, 1.0f);
    if (!tat_shim_init(&tat_game_pindrop, fb, TAT_SCALE_233_TO_368)) {
        fprintf(stderr, "FAIL: init failed\n");
        return 1;
    }
    step_n(2, 1.0f / 60.0f);
    int w = tat_shim_canvas_width();
    printf("Canvas: %dx%d (reused #18 Option A)\n", w, w);

    /* Check 1: READY screenshot + HUD isolation. */
    snprintf(pbuf, sizeof(pbuf), "%s/pindrop_ready.png", out_dir);
    save_screenshot(pbuf, fb, false, tat_shim_best());
    tat_shim_touch_screen(true, 20, 20, g_sim_us);
    step_n(1, 1.0f / 60.0f);
    tat_shim_touch_screen(false, 20, 20, g_sim_us + 50000);
    step_n(2, 1.0f / 60.0f);
    if (tat_shim_hud_ignored_count() < 1 || !has_banner_color(tat_shim_canvas_pixels(), w, 255, 205, 60, 30)) {
        fprintf(stderr, "FAIL Check 1: HUD touch not ignored or READY banner missing\n");
        return 1;
    }
    printf("PASS Check 1: HUD bar touch ignored (count=%u, still READY)\n", tat_shim_hud_ignored_count());

    /* Check 2: Tap to start, drop ball through pins, steer into hole -> SUNK / best=2. */
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2);
    step_n(2, 1.0f / 60.0f);
    float hx = 0, hy = 0;
    if (!find_hole(tat_shim_canvas_pixels(), w, &hx, &hy)) {
        fprintf(stderr, "FAIL Check 2: could not locate hole on level 1 board\n");
        return 1;
    }
    printf("  detected hole=(%.1f,%.1f)\n", hx, hy);

    bool mid_shot_saved = false;
    bool sunk = false;
    float prev_bx = 116.5f, prev_by = 46.0f;
    for (int f = 0; f < 1200; f++) {
        float bx = prev_bx, by = prev_by;
        find_ball(tat_shim_canvas_pixels(), w, &bx, &by);
        float vx = (bx - prev_bx) * 60.0f;
        float vy = (by - prev_by) * 60.0f;
        prev_bx = bx;
        prev_by = by;

        float dx = hx - bx, dy = hy - by;
        float tx = clampf(dx * 0.032f - vx * 0.018f, -0.80f, 0.80f);
        float ty = clampf(dy * 0.032f - vy * 0.018f, -0.80f, 0.80f);
        tat_shim_set_tilt_g(tx, ty, 0.6f);
        step_n(1, 1.0f / 60.0f);

        if (!mid_shot_saved && f == 55) {
            snprintf(pbuf, sizeof(pbuf), "%s/pindrop_playing.png", out_dir);
            save_screenshot(pbuf, fb, false, tat_shim_best());
            mid_shot_saved = true;
        }
        if (tat_shim_best() >= 2) {
            sunk = true;
            step_n(2, 1.0f / 60.0f);
            snprintf(pbuf, sizeof(pbuf), "%s/pindrop_sunk.png", out_dir);
            save_screenshot(pbuf, fb, false, tat_shim_best());
            printf("PASS Check 2: ball sunk into hole at frame %d (best=%d, ball=(%.1f,%.1f), tones=%u)\n",
                   f, tat_shim_best(), bx, by, tat_shim_tone_count());
            break;
        }
    }
    if (!sunk) {
        fprintf(stderr, "FAIL Check 2: ball did not sink into hole (last=(%.1f,%.1f))\n", prev_bx, prev_by);
        return 1;
    }

    /* Check 3: Advance to Level 2, swipe-left pause menu, PWR close, HUD toggle redraw. */
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2);
    step_n(4, 1.0f / 60.0f);
    do_swipe(300, 224, 80, 224);
    step_n(1, 1.0f / 60.0f);
    if (!tat_shim_menu_is_open()) {
        fprintf(stderr, "FAIL Check 3: swipe-left did not open pause menu\n");
        return 1;
    }
    snprintf(pbuf, sizeof(pbuf), "%s/pindrop_paused.png", out_dir);
    save_screenshot(pbuf, fb, true, tat_shim_best());

    uint16_t *paused_fb = (uint16_t *)malloc(TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX * sizeof(uint16_t));
    memcpy(paused_fb, fb, TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX * sizeof(uint16_t));

    tat_shim_pwr_click();
    step_n(1, 1.0f / 60.0f);
    if (tat_shim_menu_is_open()) {
        fprintf(stderr, "FAIL Check 3: PWR click did not close pause menu\n");
        return 1;
    }
    if (count_diff_u16(paused_fb, fb, TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX) < 5000) {
        fprintf(stderr, "FAIL Check 3: board did not repaint after PWR close\n");
        return 1;
    }

    /* Test HUD toggle close calls redraw() and repaints Pin Drop cleanly. */
    tat_shim_menu_toggle();
    step_n(1, 1.0f / 60.0f);
    tat_shim_menu_toggle();
    step_n(1, 1.0f / 60.0f);
    if (count_diff_u16(paused_fb, fb, TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX) < 5000) {
        fprintf(stderr, "FAIL Check 3: HUD menu toggle resume did not repaint Pin Drop (redraw hook)\n");
        return 1;
    }
    free(paused_fb);
    printf("PASS Check 3: swipe-left menu, PWR close, and HUD toggle redraw verified\n");

    /* Check 4: Rim-loss state (tilt hard right -> HIT THE EDGE). */
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2);
    step_n(2, 1.0f / 60.0f);
    bool lost = false;
    uint32_t tones_before = tat_shim_tone_count();
    for (int f = 0; f < 300; f++) {
        tat_shim_set_tilt_g(0.95f, 0.0f, 0.30f);
        step_n(1, 1.0f / 60.0f);
        if (!tat_shim_keep_awake() && tat_shim_tone_count() >= tones_before + 2) {
            step_n(8, 1.0f / 60.0f); /* let the burst ring expand visibly */
            snprintf(pbuf, sizeof(pbuf), "%s/pindrop_rim_loss.png", out_dir);
            save_screenshot(pbuf, fb, false, tat_shim_best());
            printf("PASS Check 4: rim-loss reached at frame %d (tones=%u, keep_awake=%d)\n",
                   f, tat_shim_tone_count(), tat_shim_keep_awake());
            lost = true;
            break;
        }
    }
    if (!lost) {
        fprintf(stderr, "FAIL Check 4: rim-loss state not reached\n");
        return 1;
    }

    /* Check 5: Frame-time benchmark over 600 frames in Option A. */
    double times[600];
    for (int f = 0; f < 600; f++) {
        tat_shim_set_tilt_g((f & 64) ? 0.35f : -0.35f, 0.25f, 0.85f);
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        tat_shim_step(1.0f / 60.0f);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        times[f] = (double)(t1.tv_sec - t0.tv_sec) * 1e6 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e3;
    }
    qsort(times, 600, sizeof(double), cmp_double);
    double sum = 0;
    for (int i = 0; i < 600; i++) sum += times[i];
    printf("PASS Check 5 (frame-time bench, 600 frames Option A): mean=%.1f us/frame, p99=%.1f us/frame (60fps budget=16667 us)\n",
           sum / 600.0, times[594]);

    tat_shim_shutdown();
    free(fb);
    printf("=== ALL PIN DROP HOST CHECKS PASSED ===\n");
    return 0;
}
