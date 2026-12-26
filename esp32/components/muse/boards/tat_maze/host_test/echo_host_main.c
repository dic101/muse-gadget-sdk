/* Deterministic host test, pad hit-target measurement, ES8311 synth DSP check,
 * save-persistence proof & 368x448 screenshots for P1 Echo (dic101/puck-lab#20).
 * Compiles vendor/echo/echo.c verbatim (-Dtat_game=tat_game_echo) against tat_shim.c + tat_audio.c. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "tat_audio.h"
#include "tat_shim.h"

/* ---------------------------------------------------------------- PNG writer (exact 368x448 RGB8) */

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
    draw_str_center_rgb(img, TAT_PANEL_W / 2, 20, "ECHO", 0x3cdc78, 2, false);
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

/* ---------------------------------------------------------------- tone capture */

#define MAX_TONE_LOG 64
static tat_tone_t g_tone_log[MAX_TONE_LOG];
static int g_tone_n;

static void on_tone(const tat_tone_t *t)
{
    if (t && g_tone_n < MAX_TONE_LOG) g_tone_log[g_tone_n++] = *t;
}

static int pad_from_freq(float f0)
{
    static const float NOTE[4] = {523.25f, 392.00f, 329.63f, 261.63f};
    for (int p = 0; p < 4; p++) {
        if (fabsf(f0 - NOTE[p]) < 2.0f) return p;
    }
    return -1;
}

/* Pad tap centers in P1 screen coordinates (inside 368x368 circle at y=40..407). */
static const int PAD_SX[4] = {184, 308, 184, 60};
static const int PAD_SY[4] = {40 + 60, 40 + 184, 40 + 308, 40 + 184};
static const char *PAD_NAME[4] = {"UP(green)", "RIGHT(red)", "DOWN(blue)", "LEFT(yellow)"};

/* ---------------------------------------------------------------- pad target measurement */

static int measure_pads(void)
{
    /* Exact echo.c constants (SCALE=2, CW=233, R_IN=44, R_OUT=113, GAP=3.2). */
    const int cw = 233;
    const float c = (cw - 1) * 0.5f;
    const float r_in = 44.0f, r_out = 113.0f, gap = 3.2f;

    int8_t owner[TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX];
    int count[4] = {0}, minx[4] = {999, 999, 999, 999}, maxx[4] = {0};
    int miny[4] = {999, 999, 999, 999}, maxy[4] = {0};

    for (int sy = 0; sy < TAT_PLAYFIELD_PX; sy++) {
        for (int sx = 0; sx < TAT_PLAYFIELD_PX; sx++) {
            /* Exact tat_shim_touch_screen() inverse map. */
            int vx = (int)lroundf((float)sx * TAT_VIRTUAL_PX / TAT_PLAYFIELD_PX);
            int vy = (int)lroundf((float)sy * TAT_VIRTUAL_PX / TAT_PLAYFIELD_PX);
            int x = vx / 2, y = vy / 2;
            int pad = -1;
            if (x >= 0 && y >= 0 && x < cw && y < cw) {
                float dx = (float)x - c, dy = (float)y - c;
                float d = sqrtf(dx * dx + dy * dy);
                if (d >= r_in && d <= r_out) {
                    float ax = fabsf(dx), ay = fabsf(dy);
                    if (fabsf(ax - ay) * 0.7071f > gap) {
                        pad = ay > ax ? (dy < 0 ? 0 : 2) : (dx > 0 ? 1 : 3);
                    }
                }
            }
            owner[sy * TAT_PLAYFIELD_PX + sx] = (int8_t)pad;
            if (pad >= 0) {
                count[pad]++;
                if (sx < minx[pad]) minx[pad] = sx;
                if (sx > maxx[pad]) maxx[pad] = sx;
                if (sy < miny[pad]) miny[pad] = sy;
                if (sy > maxy[pad]) maxy[pad] = sy;
            }
        }
    }

    int min_diam = 999;
    printf("Pad hit-target measurements in actual P1 pixels (368x368 @ 0.79 scale):\n");
    for (int p = 0; p < 4; p++) {
        int best_r = 0;
        for (int sy = miny[p]; sy <= maxy[p]; sy += 2) {
            for (int sx = minx[p]; sx <= maxx[p]; sx += 2) {
                if (owner[sy * TAT_PLAYFIELD_PX + sx] != p) continue;
                int r = best_r + 1;
                while (r < 90) {
                    bool ok = true;
                    for (int dy = -r; dy <= r && ok; dy++) {
                        int yy = sy + dy;
                        if (yy < 0 || yy >= TAT_PLAYFIELD_PX) { ok = false; break; }
                        int hw = (int)sqrtf((float)(r * r - dy * dy));
                        if (sx - hw < 0 || sx + hw >= TAT_PLAYFIELD_PX) { ok = false; break; }
                        if (owner[yy * TAT_PLAYFIELD_PX + (sx - hw)] != p ||
                            owner[yy * TAT_PLAYFIELD_PX + (sx + hw)] != p) {
                            ok = false;
                        }
                    }
                    if (!ok) break;
                    best_r = r;
                    r++;
                }
            }
        }
        int diam = best_r * 2 + 1;
        if (diam < min_diam) min_diam = diam;
        printf("  %-12s pixels=%5d  bbox=%3dx%3d px  inscribed_circle_diam=%d px\n",
               PAD_NAME[p], count[p],
               maxx[p] - minx[p] + 1, maxy[p] - miny[p] + 1, diam);
    }
    float radial_px = (r_out - r_in) * ((float)TAT_PLAYFIELD_PX / (float)cw);
    float inner_chord_px = (2.0f * r_in * sinf(0.785398f) - 2.0f * gap) * ((float)TAT_PLAYFIELD_PX / (float)cw);
    printf("  analytic: radial_thickness=%.1f px, inner_chord=%.1f px, smallest_inscribed_diam=%d px\n",
           radial_px, inner_chord_px, min_diam);
    return min_diam;
}

/* ---------------------------------------------------------------- ES8311 synth DSP check */

static bool verify_synth_dsp(void)
{
    tat_audio_synth_t sy;
    tat_audio_synth_init(&sy);

    /* 1. Triangle 523.25 Hz (UP pad, C5). */
    const tat_tone_t pad_up = {.f0 = 523.25f, .f1 = 0, .ms = 220, .wave = TAT_TRIANGLE, .volume = 0.7f, .delay_ms = 0};
    tat_audio_synth_add(&sy, &pad_up, 2);
    int n_pad = (TAT_AUDIO_RATE * 220) / 1000;
    int16_t *pcm = (int16_t *)calloc((size_t)n_pad, sizeof(int16_t));
    tat_audio_synth_render(&sy, pcm, (size_t)n_pad);

    double sq = 0;
    int peak = 0, zc = 0;
    for (int i = 0; i < n_pad; i++) {
        int v = pcm[i];
        sq += (double)v * v;
        if (abs(v) > peak) peak = abs(v);
        if (i >= 160 && i < n_pad - 160 && pcm[i - 1] <= 0 && pcm[i] > 0) zc++;
    }
    double rms = sqrt(sq / n_pad);
    double dur_s = (double)(n_pad - 320) / TAT_AUDIO_RATE;
    double est_hz = (double)zc / dur_s;
    free(pcm);
    printf("  synth UP(C5 triangle): rms=%.0f peak=%d est_freq=%.1f Hz (target 523.3 Hz)\n", rms, peak, est_hz);
    if (rms < 1000.0 || peak > 28000 || fabs(est_hz - 523.25) > 15.0) return false;

    /* 2. Echo sfx_lost(): 110->82 Hz square + noise + 460 ms delayed 233 Hz square. */
    tat_audio_synth_clear(&sy);
    const tat_tone_t l1 = {.f0 = 110, .f1 = 82, .ms = 420, .wave = TAT_SQUARE, .volume = 0.6f, .delay_ms = 0};
    const tat_tone_t l2 = {.f0 = 60, .f1 = 0, .ms = 200, .wave = TAT_NOISE, .volume = 0.35f, .delay_ms = 0};
    const tat_tone_t l3 = {.f0 = 233, .f1 = 0, .ms = 360, .wave = TAT_SQUARE, .volume = 0.5f, .delay_ms = 460};
    tat_audio_synth_add(&sy, &l1, 2);
    tat_audio_synth_add(&sy, &l2, 2);
    tat_audio_synth_add(&sy, &l3, 2);
    int n_lost = (TAT_AUDIO_RATE * 900) / 1000;
    pcm = (int16_t *)calloc((size_t)n_lost, sizeof(int16_t));
    size_t rem = tat_audio_synth_render(&sy, pcm, (size_t)n_lost);

    double early_sq = 0, gap_sq = 0, late_sq = 0;
    int early_n = (TAT_AUDIO_RATE * 400) / 1000;
    int gap_s = (TAT_AUDIO_RATE * 430) / 1000, gap_e = (TAT_AUDIO_RATE * 455) / 1000;
    int late_s = (TAT_AUDIO_RATE * 500) / 1000, late_e = (TAT_AUDIO_RATE * 780) / 1000;
    int max_pk = 0;
    for (int i = 0; i < n_lost; i++) if (abs(pcm[i]) > max_pk) max_pk = abs(pcm[i]);
    for (int i = 0; i < early_n; i++) early_sq += (double)pcm[i] * pcm[i];
    for (int i = gap_s; i < gap_e; i++) gap_sq += (double)pcm[i] * pcm[i];
    for (int i = late_s; i < late_e; i++) late_sq += (double)pcm[i] * pcm[i];
    free(pcm);
    double early_rms = sqrt(early_sq / early_n);
    double gap_rms = sqrt(gap_sq / (gap_e - gap_s));
    double late_rms = sqrt(late_sq / (late_e - late_s));
    printf("  synth LOST(poly+delay): early_rms=%.0f gap_rms=%.0f delayed_rms=%.0f peak=%d rem_voices=%zu\n",
           early_rms, gap_rms, late_rms, max_pk, rem);
    return early_rms > 1000.0 && gap_rms < 10.0 && late_rms > 1000.0 && max_pk <= 28000 && rem == 0;
}

/* ---------------------------------------------------------------- sim helpers */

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

static int wait_show_collect(int expect_len, int *seq_out, const char *shot_path, const uint16_t *fb)
{
    g_tone_n = 0;
    int got = 0;
    bool shot_taken = false;
    for (int f = 0; f < 400 && got < expect_len; f++) {
        step_n(1, 1.0f / 60.0f);
        while (g_tone_n > 0) {
            int p = pad_from_freq(g_tone_log[--g_tone_n].f0);
            if (p >= 0 && got < expect_len) {
                seq_out[got++] = p;
                if (shot_path && !shot_taken && got == 1) {
                    save_screenshot(shot_path, fb, false, tat_shim_best());
                    shot_taken = true;
                }
            }
        }
    }
    /* Wait for final pad step (0.80 s = 48 frames) so Echo enters INPUT phase. */
    step_n(52, 1.0f / 60.0f);
    return got;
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
    tat_shim_host_set_tone_cb(on_tone);

    /* ---- Mode 2: fresh OS process verifying persisted best round ---- */
    if (verify_saved) {
        printf("=== P1 Echo save-persistence restart verification ===\n");
        if (!tat_shim_init(&tat_game_echo, fb, TAT_SCALE_233_TO_368)) {
            fprintf(stderr, "FAIL: init failed\n");
            return 1;
        }
        step_n(2, 1.0f / 60.0f);
        if (tat_shim_best() != 3) {
            fprintf(stderr, "FAIL: expected reloaded best=3, got %d\n", tat_shim_best());
            return 1;
        }
        snprintf(pbuf, sizeof(pbuf), "%s/echo_reloaded_best3.png", out_dir);
        save_screenshot(pbuf, fb, false, tat_shim_best());
        printf("PASS Save reload: new process loaded tat_echo/best=%d from disk\n", tat_shim_best());
        tat_shim_shutdown();
        free(fb);
        return 0;
    }

    /* ---- Mode 1: full deterministic Echo suite ---- */
    printf("=== P1 Echo host test (seed=42) ===\n");
    if (save_file) remove(save_file);

    /* Check 1: Pad hit-target measurement. */
    int smallest_px = measure_pads();
    if (smallest_px < 32) {
        fprintf(stderr, "FAIL Check 1: smallest pad target %d px < 32 px\n", smallest_px);
        return 1;
    }
    printf("PASS Check 1: smallest pad target = %d px (>= 32 px floor)\n", smallest_px);

    /* Check 2: ES8311 polyphonic synth DSP check. */
    if (!verify_synth_dsp()) {
        fprintf(stderr, "FAIL Check 2: synth DSP check failed\n");
        return 1;
    }
    printf("PASS Check 2: tat_audio polyphonic synth DSP verified\n");

    tat_shim_set_seed(42);
    if (!tat_shim_init(&tat_game_echo, fb, TAT_SCALE_233_TO_368)) {
        fprintf(stderr, "FAIL: init failed\n");
        return 1;
    }
    step_n(2, 1.0f / 60.0f);

    /* Check 3: READY screenshot + HUD isolation. */
    snprintf(pbuf, sizeof(pbuf), "%s/echo_ready.png", out_dir);
    save_screenshot(pbuf, fb, false, tat_shim_best());
    tat_shim_touch_screen(true, 20, 20, g_sim_us);
    step_n(1, 1.0f / 60.0f);
    tat_shim_touch_screen(false, 20, 20, g_sim_us + 50000);
    step_n(2, 1.0f / 60.0f);
    if (tat_shim_hud_ignored_count() < 1) {
        fprintf(stderr, "FAIL Check 3: HUD bar touch not ignored\n");
        return 1;
    }
    printf("PASS Check 3: HUD bar touch ignored (count=%u)\n", tat_shim_hud_ignored_count());

    /* Check 4: Tap to start, play rounds 1 -> 3 (pattern grows each round). */
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2);
    int seq[8] = {0};
    for (int round = 1; round <= 3; round++) {
        snprintf(pbuf, sizeof(pbuf), "%s/echo_show_r1.png", out_dir);
        int got = wait_show_collect(round, seq, round == 1 ? pbuf : NULL, fb);
        if (got != round) {
            fprintf(stderr, "FAIL Check 4: round %d expected %d show tones, got %d\n", round, round, got);
            return 1;
        }
        printf("  round %d SHOW pattern:", round);
        for (int i = 0; i < got; i++) printf(" %s", PAD_NAME[seq[i]]);
        printf("\n");

        /* Tap each pad back in order via exact P1 screen coords. */
        for (int i = 0; i < round; i++) {
            int p = seq[i];
            if (round == 3 && i == 1) {
                g_sim_us += 20000;
                tat_shim_touch_screen(true, PAD_SX[p], PAD_SY[p], g_sim_us);
                step_n(2, 1.0f / 60.0f);
                snprintf(pbuf, sizeof(pbuf), "%s/echo_input_r3.png", out_dir);
                save_screenshot(pbuf, fb, false, tat_shim_best());
                g_sim_us += 60000;
                tat_shim_touch_screen(false, PAD_SX[p], PAD_SY[p], g_sim_us);
                step_n(2, 1.0f / 60.0f);
            } else {
                do_tap(PAD_SX[p], PAD_SY[p]);
            }
            step_n(6, 1.0f / 60.0f);
        }
        if (round == 1) {
            step_n(30, 1.0f / 60.0f); /* inside CHEER (1.33 s total) */
            snprintf(pbuf, sizeof(pbuf), "%s/echo_cheer.png", out_dir);
            save_screenshot(pbuf, fb, false, tat_shim_best());
            step_n(56, 1.0f / 60.0f); /* 86 total -> inside 0.35 s breath before round 2 SHOW */
        } else {
            step_n(86, 1.0f / 60.0f); /* inside 0.35 s breath before next SHOW */
        }
        if (tat_shim_best() != round) {
            fprintf(stderr, "FAIL Check 4: after round %d expected best=%d, got %d\n",
                    round, round, tat_shim_best());
            return 1;
        }
    }
    printf("PASS Check 4: rounds 1->3 completed with pattern growth (best=%d)\n", tat_shim_best());

    /* Check 5: Round 4 wrong-pad loss. */
    int got4 = wait_show_collect(4, seq, NULL, fb);
    if (got4 != 4) {
        fprintf(stderr, "FAIL Check 5: round 4 expected 4 show tones, got %d\n", got4);
        return 1;
    }
    g_tone_n = 0;
    int wrong = (seq[0] + 1) % 4;
    do_tap(PAD_SX[wrong], PAD_SY[wrong]);
    if (g_tone_n < 3) {
        fprintf(stderr, "FAIL Check 5: wrong pad did not trigger 3 lose tones (got %d)\n", g_tone_n);
        return 1;
    }
    step_n(65, 1.0f / 60.0f); /* > 1.0 s for YOU LOSE banner */
    snprintf(pbuf, sizeof(pbuf), "%s/echo_wrong_pad_loss.png", out_dir);
    save_screenshot(pbuf, fb, false, tat_shim_best());
    printf("PASS Check 5: wrong-pad loss triggered (tapped %s instead of %s, %d lose tones)\n",
           PAD_NAME[wrong], PAD_NAME[seq[0]], g_tone_n);

    /* Check 6: Restart -> Round 1 -> >5-beat timeout loss (> 4.0 s). */
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2); /* new game -> READY */
    step_n(2, 1.0f / 60.0f);
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2); /* READY -> SHOW */
    wait_show_collect(1, seq, NULL, fb);      /* wait until INPUT */
    g_tone_n = 0;
    step_n(260, 1.0f / 60.0f);                /* ~4.33 s idle (> 4.0 s 5-beat limit) */
    if (g_tone_n < 3) {
        fprintf(stderr, "FAIL Check 6: >5-beat timeout did not trigger lose tones (got %d)\n", g_tone_n);
        return 1;
    }
    step_n(65, 1.0f / 60.0f); /* > 1.0 s for YOU LOSE banner */
    snprintf(pbuf, sizeof(pbuf), "%s/echo_timeout_loss.png", out_dir);
    save_screenshot(pbuf, fb, false, tat_shim_best());
    printf("PASS Check 6: >5-beat timeout loss triggered (%d lose tones)\n", g_tone_n);

    /* Check 7: Swipe-left pause menu + PWR close repaint. */
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2);
    step_n(2, 1.0f / 60.0f);
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2);
    step_n(10, 1.0f / 60.0f);
    do_swipe(300, 224, 80, 224);
    step_n(1, 1.0f / 60.0f);
    if (!tat_shim_menu_is_open()) {
        fprintf(stderr, "FAIL Check 7: swipe-left did not open pause menu\n");
        return 1;
    }
    snprintf(pbuf, sizeof(pbuf), "%s/echo_paused.png", out_dir);
    save_screenshot(pbuf, fb, true, tat_shim_best());
    uint16_t *paused_fb = (uint16_t *)malloc(TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX * sizeof(uint16_t));
    memcpy(paused_fb, fb, TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX * sizeof(uint16_t));
    tat_shim_pwr_click();
    step_n(2, 1.0f / 60.0f);
    if (tat_shim_menu_is_open() || count_diff_u16(paused_fb, fb, TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX) < 5000) {
        fprintf(stderr, "FAIL Check 7: PWR close did not close/repaint pause menu\n");
        free(paused_fb);
        return 1;
    }
    free(paused_fb);
    printf("PASS Check 7: swipe-left pause menu + PWR close repaint verified\n");

    tat_shim_shutdown();
    free(fb);
    printf("=== ALL ECHO HOST CHECKS PASSED ===\n");
    return 0;
}
