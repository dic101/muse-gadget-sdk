/* Deterministic host test, dual-geometry comparison, sprite-scaling crop,
 * save-persistence proof & 368x448 screenshots for P1 Sky Jump (dic101/puck-lab#21). */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "tat_shim.h"

/* ---------------------------------------------------------------- RGB565 & PNG writer */

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((uint16_t)(r >> 3) << 11) |
                      ((uint16_t)(g >> 2) << 5) |
                      (uint16_t)(b >> 3));
}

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
    if (!raw || !zbuf) {
        free(raw); free(zbuf); fclose(f); return false;
    }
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
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) px_rgb(img, xx, yy, r, g, b);
    }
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
        for (int row = 0; row < 7; row++) {
            for (int col = 0; col < 5; col++) {
                if (gl[col] & (1 << row)) {
                    fill_rect_rgb(img, x + col * scale, y + row * scale,
                                  scale + extra, scale, hex);
                }
            }
        }
        x += 6 * scale + extra;
    }
}

static void draw_str_centered(uint8_t *img, int cx, int cy, const char *s, uint32_t hex, int scale, bool bold)
{
    int w = tat_font5x7_text_width(s, scale, bold);
    int h = tat_font5x7_text_height(scale);
    draw_str(img, cx - w / 2, cy - h / 2, s, hex, scale, bold);
}

static void fb_to_rgb565_panel(const uint16_t *fb, tat_present_mode_t present, uint8_t *img)
{
    const bool portrait = (present == TAT_PRESENT_PORTRAIT);
    const int fb_h = portrait ? TAT_PORTRAIT_PLAYFIELD_H : TAT_PLAYFIELD_PX;
    memset(img, 0, (size_t)TAT_PANEL_W * TAT_PANEL_H * 3);

    /* Top 40px HUD bar matching sp1_maze.c */
    fill_rect_rgb(img, 0, 0, TAT_PANEL_W, TAT_HUD_H, 0x141c26);
    fill_rect_rgb(img, 0, TAT_HUD_H - 1, TAT_PANEL_W, 1, 0x2a3a4a);

    const int btn_w = portrait ? 96 : 108;
    stroke_btn(img, 4, 3, btn_w, 34, 0x1f2b3a, 0x3b526b);
    draw_str_centered(img, 4 + btn_w / 2, 20, tat_shim_menu_is_open() ? "RESUME" : "PAUSE", 0xffffff, 2, true);
    stroke_btn(img, TAT_PANEL_W - (btn_w + 4), 3, btn_w, 34, 0x3a1e24, 0x7a3440);
    draw_str_centered(img, TAT_PANEL_W - (btn_w + 4) + btn_w / 2, 20, "EXIT", 0xffffff, 2, true);

    char bbuf[32];
    if (portrait) {
        draw_str_centered(img, TAT_PANEL_W / 2, 11, "SKY JUMP", 0xffbe32, 2, true);
        snprintf(bbuf, sizeof(bbuf), "BEST %d M", tat_shim_best());
        draw_str_centered(img, TAT_PANEL_W / 2, 29, bbuf, 0x8ecae6, 1, true);
    } else {
        draw_str_centered(img, TAT_PANEL_W / 2, 20, "SKY JUMP", 0xffbe32, 2, true);
    }

    /* Playfield framebuffer */
    for (int y = 0; y < fb_h; y++) {
        for (int x = 0; x < TAT_PLAYFIELD_PX; x++) {
            uint16_t p = fb[y * TAT_PLAYFIELD_PX + x];
            uint8_t r = (uint8_t)(((p >> 11) & 31) * 255 / 31);
            uint8_t g = (uint8_t)(((p >> 5) & 63) * 255 / 63);
            uint8_t b = (uint8_t)((p & 31) * 255 / 31);
            px_rgb(img, x, TAT_PLAYFIELD_Y + y, r, g, b);
        }
    }

    if (!portrait) {
        /* Bottom 40px HUD bar (letterbox comparison only) */
        int by = TAT_PLAYFIELD_Y + TAT_PLAYFIELD_PX;
        fill_rect_rgb(img, 0, by, TAT_PANEL_W, TAT_HUD_H, 0x141c26);
        fill_rect_rgb(img, 0, by, TAT_PANEL_W, 1, 0x2a3a4a);
        snprintf(bbuf, sizeof(bbuf), "BEST %d M", tat_shim_best());
        draw_str(img, 12, by + 16, bbuf, 0x8ecae6, 1, true);
        draw_str(img, TAT_PANEL_W - 12 - tat_font5x7_text_width("SWIPE L: MENU  BOOT: EXIT", 1, true),
                 by + 16, "SWIPE L: MENU  BOOT: EXIT", 0x8aa0b4, 1, true);
    }
}

static void save_frame(const char *dir, const char *name, const uint16_t *fb, tat_present_mode_t present)
{
    uint8_t img[TAT_PANEL_W * TAT_PANEL_H * 3];
    fb_to_rgb565_panel(fb, present, img);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (!write_png_rgb(path, img, TAT_PANEL_W, TAT_PANEL_H)) {
        fprintf(stderr, "FAIL: write %s\n", path);
        exit(1);
    }
}

/* Save a 4x nearest-neighbor crop of the real portrait framebuffer around (cx, cy). */
static void save_sprite_crop(const char *dir, const char *name, const uint16_t *fb, int fb_h,
                             int x0, int y0, int cw, int ch, int mag)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x0 + cw > TAT_PLAYFIELD_PX) x0 = TAT_PLAYFIELD_PX - cw;
    if (y0 + ch > fb_h) y0 = fb_h - ch;
    int ow = cw * mag, oh = ch * mag;
    uint8_t *img = (uint8_t *)malloc((size_t)ow * oh * 3);
    if (!img) exit(1);
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            uint16_t p = fb[(y0 + y) * TAT_PLAYFIELD_PX + (x0 + x)];
            uint8_t r = (uint8_t)(((p >> 11) & 31) * 255 / 31);
            uint8_t g = (uint8_t)(((p >> 5) & 63) * 255 / 63);
            uint8_t b = (uint8_t)((p & 31) * 255 / 31);
            for (int my = 0; my < mag; my++) {
                for (int mx = 0; mx < mag; mx++) {
                    uint8_t *d = img + ((y * mag + my) * ow + (x * mag + mx)) * 3;
                    d[0] = r; d[1] = g; d[2] = b;
                }
            }
        }
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    bool ok = write_png_rgb(path, img, ow, oh);
    free(img);
    if (!ok) {
        fprintf(stderr, "FAIL: write crop %s\n", path);
        exit(1);
    }
}

/* ---------------------------------------------------------------- Asset loader */

static uint8_t *read_file_all(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "FAIL: missing asset %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fprintf(stderr, "FAIL: read asset %s\n", path); exit(1);
    }
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

static tat_asset_t g_loaded_assets[6];
static uint8_t *g_asset_bufs[6];

static void load_jump_assets(const char *dir)
{
    static const char *names[6] = {
        "clouds.png", "hopper.png", "ledges.png", "monster.png", "shot.png", "spring.png"
    };
    for (int i = 0; i < 6; i++) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        size_t len = 0;
        g_asset_bufs[i] = read_file_all(path, &len);
        g_loaded_assets[i].name = names[i];
        g_loaded_assets[i].data = g_asset_bufs[i];
        g_loaded_assets[i].end  = g_asset_bufs[i] + len;
    }
    tat_shim_host_set_game_assets(g_loaded_assets, 6);
}

/* ---------------------------------------------------------------- Tone event monitor */

typedef struct {
    int boing, spring, crumble, shoot, stomp, pop, hurt, fall, start, new_best, game_over;
    int last_shoot_frame;
    int shoot_gaps_ok;
} sfx_stats_t;

static sfx_stats_t s_sfx;
static int s_frame;

static void on_tone(const tat_tone_t *t)
{
    if (!t) return;
    if (t->wave == TAT_SQUARE && fabsf(t->f0 - 1400.0f) < 1.0f && fabsf(t->f1 - 700.0f) < 1.0f) {
        if (s_sfx.shoot > 0) {
            int df = s_frame - s_sfx.last_shoot_frame;
            if (df >= 10 && df <= 18) s_sfx.shoot_gaps_ok++;
        }
        s_sfx.last_shoot_frame = s_frame;
        s_sfx.shoot++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 300.0f) < 1.0f && fabsf(t->f1 - 1500.0f) < 1.0f) {
        s_sfx.spring++;
    } else if (t->wave == TAT_NOISE && fabsf(t->f0 - 200.0f) < 1.0f && fabsf(t->f1 - 90.0f) < 1.0f) {
        s_sfx.crumble++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 160.0f) < 1.0f && fabsf(t->f1 - 60.0f) < 1.0f) {
        s_sfx.stomp++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 700.0f) < 1.0f && fabsf(t->f1 - 1400.0f) < 1.0f) {
        s_sfx.pop++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 400.0f) < 1.0f && fabsf(t->f1 - 150.0f) < 1.0f) {
        s_sfx.hurt++;
    } else if (t->wave == TAT_TRIANGLE && fabsf(t->f0 - 900.0f) < 1.0f && fabsf(t->f1 - 80.0f) < 1.0f) {
        s_sfx.fall++;
    } else if (t->wave == TAT_TRIANGLE && fabsf(t->f0 - 500.0f) < 1.0f && fabsf(t->f1 - 900.0f) < 1.0f) {
        s_sfx.start++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 660.0f) < 1.0f && t->delay_ms == 0) {
        s_sfx.new_best++;
    } else if (t->wave == TAT_SQUARE && fabsf(t->f0 - 392.0f) < 1.0f && t->delay_ms == 0) {
        s_sfx.game_over++;
    } else if (t->wave == TAT_TRIANGLE && t->f0 >= 255.0f && t->f0 <= 405.0f && t->ms == 70) {
        s_sfx.boing++;
    }
}

/* ---------------------------------------------------------------- Canvas pixel tracker (zero game hooks) */

typedef struct {
    int x, y, w;
} obj_t;

typedef struct {
    bool has_hopper;
    int hx, hy;
    int n_green, n_blue, n_crumble, n_spring, n_monster, n_shot;
    obj_t green[32], blue[16], crumble[16], spring[8], monster[8];
} scene_t;

static void scan_scene(scene_t *sc)
{
    memset(sc, 0, sizeof(*sc));
    const int W = tat_shim_canvas_width();
    const int H = tat_shim_canvas_height(NULL);
    const uint8_t *px = tat_shim_canvas_pixels();
    if (!px || W <= 0 || H <= 0) return;

    const uint16_t c_hopper  = rgb565(255, 185, 40);
    const uint16_t c_green   = rgb565(80, 200, 95);
    const uint16_t c_blue    = rgb565(90, 160, 240);
    const uint16_t c_crumble = rgb565(130, 130, 140);
    const uint16_t c_spring  = rgb565(220, 50, 50);
    const uint16_t c_monster = rgb565(175, 65, 210);
    const uint16_t c_shot    = rgb565(255, 220, 50);

    long hsx = 0, hsy = 0; int hn = 0;
    for (int y = 0; y < H; y++) {
        const uint8_t *row = px + y * W;
        int x = 0;
        while (x < W) {
            uint16_t c = tat_shim_canvas_palette_rgb565(row[x]);
            if (c == c_hopper) {
                hsx += x; hsy += y; hn++;
                x++;
                continue;
            }
            if (c == c_shot) {
                sc->n_shot++;
                x++;
                continue;
            }
            if (c == c_green || c == c_blue || c == c_crumble) {
                int x0 = x;
                while (x < W && tat_shim_canvas_palette_rgb565(row[x]) == c) x++;
                int run = x - x0;
                /* Filter out the ground grass band (full-width) and lone speckles. */
                if (run >= 12 && run <= 36) {
                    int cx = x0 + run / 2;
                    /* Deduplicate vertically adjacent rows belonging to the same ledge. */
                    if (c == c_green && sc->n_green < 32) {
                        bool dup = false;
                        for (int i = 0; i < sc->n_green; i++)
                            if (abs(sc->green[i].x - cx) < 18 && abs(sc->green[i].y - y) < 8) { dup = true; break; }
                        if (!dup) sc->green[sc->n_green++] = (obj_t){cx, y, run};
                    } else if (c == c_blue && sc->n_blue < 16) {
                        bool dup = false;
                        for (int i = 0; i < sc->n_blue; i++)
                            if (abs(sc->blue[i].x - cx) < 18 && abs(sc->blue[i].y - y) < 8) { dup = true; break; }
                        if (!dup) sc->blue[sc->n_blue++] = (obj_t){cx, y, run};
                    } else if (c == c_crumble && sc->n_crumble < 16) {
                        bool dup = false;
                        for (int i = 0; i < sc->n_crumble; i++)
                            if (abs(sc->crumble[i].x - cx) < 18 && abs(sc->crumble[i].y - y) < 8) { dup = true; break; }
                        if (!dup) sc->crumble[sc->n_crumble++] = (obj_t){cx, y, run};
                    }
                }
                continue;
            }
            if (c == c_spring) {
                int x0 = x;
                while (x < W && tat_shim_canvas_palette_rgb565(row[x]) == c) x++;
                int run = x - x0;
                if (run >= 4 && run <= 14 && sc->n_spring < 8) {
                    int cx = x0 + run / 2;
                    /* Distinguish spring from Hopper's red scarf/feet by distance to Hopper if known later. */
                    bool dup = false;
                    for (int i = 0; i < sc->n_spring; i++)
                        if (abs(sc->spring[i].x - cx) < 12 && abs(sc->spring[i].y - y) < 10) { dup = true; break; }
                    if (!dup) sc->spring[sc->n_spring++] = (obj_t){cx, y, run};
                }
                continue;
            }
            if (c == c_monster) {
                int x0 = x;
                while (x < W && tat_shim_canvas_palette_rgb565(row[x]) == c) x++;
                int run = x - x0;
                if (run >= 5 && sc->n_monster < 8) {
                    int cx = x0 + run / 2;
                    bool dup = false;
                    for (int i = 0; i < sc->n_monster; i++)
                        if (abs(sc->monster[i].x - cx) < 18 && abs(sc->monster[i].y - y) < 18) { dup = true; break; }
                    if (!dup) sc->monster[sc->n_monster++] = (obj_t){cx, y, run};
                }
                continue;
            }
            x++;
        }
    }
    if (hn >= 25) {
        sc->has_hopper = true;
        sc->hx = (int)(hsx / hn);
        sc->hy = (int)(hsy / hn);
        /* Remove Hopper's own red scarf/feet from spring candidates. */
        int k = 0;
        for (int i = 0; i < sc->n_spring; i++) {
            if (abs(sc->spring[i].x - sc->hx) <= 14 && abs(sc->spring[i].y - sc->hy) <= 16) continue;
            sc->spring[k++] = sc->spring[i];
        }
        sc->n_spring = k;
    }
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
        s_frame++;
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
    tat_shim_touch_screen(true, 300, 220, s_now_us);
    step_n(2);
    tat_shim_touch_screen(true, 100, 220, s_now_us);
    step_n(2);
    tat_shim_touch_screen(false, 100, 220, s_now_us);
    step_n(2);
}

/* Wrap-aware steering toward target canvas x. Uses P1 calibrated raw IMU (screen +x = -imu.y). */
static void steer_toward_x(int hx, int tx, int W)
{
    int dx = tx - hx;
    if (dx > W / 2) dx -= W;
    if (dx < -W / 2) dx += W;
    float g = (float)dx / 18.0f;
    if (g > 1.0f) g = 1.0f;
    if (g < -1.0f) g = -1.0f;
    int32_t imu_y_mg = (int32_t)(-g * 420.0f);
    tat_shim_set_raw_imu_mg(0, imu_y_mg, 1000);
}

static int pick_target_x(const scene_t *sc, int W, int H, bool want_blue, bool want_crumble, bool want_spring,
                         bool want_stomp, bool want_sidehit, bool *aiming_monster)
{
    *aiming_monster = false;
    if (!sc->has_hopper) return W / 2;

    if (want_sidehit && sc->n_monster > 0) {
        *aiming_monster = true;
        return sc->monster[0].x;
    }
    if (want_stomp && sc->n_monster > 0 && sc->hy < sc->monster[0].y + 4) {
        *aiming_monster = true;
        return sc->monster[0].x;
    }

    int feet_y = sc->hy + 10;
    /* Priority 1: spring below or near feet (within reach). */
    if (want_spring) {
        for (int i = 0; i < sc->n_spring; i++) {
            int dy = sc->spring[i].y - feet_y;
            if (dy >= -25 && dy <= 95) return sc->spring[i].x;
        }
    }
    /* Priority 2: crumble ledge below feet to verify crumble SFX. */
    if (want_crumble) {
        for (int i = 0; i < sc->n_crumble; i++) {
            int dy = sc->crumble[i].y - feet_y;
            if (dy >= -5 && dy <= 55) return sc->crumble[i].x;
        }
    }
    /* Priority 3: moving blue ledge near feet. */
    if (want_blue) {
        for (int i = 0; i < sc->n_blue; i++) {
            int dy = sc->blue[i].y - feet_y;
            if (dy >= -10 && dy <= 80) return sc->blue[i].x;
        }
    }
    /* General climbing: pick highest safe ledge near/under Hopper within reachable band, else nearest below. */
    int best_x = -1, best_score = -100000;
    for (int t = 0; t < 3; t++) {
        const obj_t *arr = (t == 0) ? sc->spring : (t == 1) ? sc->blue : sc->green;
        int n = (t == 0) ? sc->n_spring : (t == 1) ? sc->n_blue : sc->n_green;
        for (int i = 0; i < n; i++) {
            int dy = arr[i].y - feet_y;
            if (dy < -2 || dy > 110) continue;
            if (arr[i].y > H - 4) continue;
            int dx = abs(arr[i].x - sc->hx);
            if (dx > W / 2) dx = W - dx;
            int bonus = (t == 0) ? 25 : (t == 1) ? 8 : 0;
            int score = -dy * 2 - dx + bonus;
            if (score > best_score) { best_score = score; best_x = arr[i].x; }
        }
    }
    return best_x >= 0 ? best_x : W / 2;
}

/* ---------------------------------------------------------------- Main */

int main(int argc, char **argv)
{
    const char *out_dir = "out_jump";
    const char *assets_dir = "../vendor/jump/assets";
    const char *save_file = "out_jump/jump_save.kv";
    bool verify_saved = false;
    int expected_best = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_dir = argv[++i];
        else if (strcmp(argv[i], "--assets") == 0 && i + 1 < argc) assets_dir = argv[++i];
        else if (strcmp(argv[i], "--save-file") == 0 && i + 1 < argc) save_file = argv[++i];
        else if (strcmp(argv[i], "--verify-saved") == 0) verify_saved = true;
        else if (strcmp(argv[i], "--expect-best") == 0 && i + 1 < argc) expected_best = atoi(argv[++i]);
    }

    load_jump_assets(assets_dir);
    tat_shim_host_set_save_file(save_file);
    tat_shim_host_set_tone_cb(on_tone);

    static uint16_t fb_p[TAT_PANEL_W * TAT_PORTRAIT_PLAYFIELD_H];
    static uint16_t fb_c[TAT_PANEL_W * TAT_PLAYFIELD_PX];

    if (verify_saved) {
        tat_shim_set_seed(42);
        if (!tat_shim_init_ex(&tat_game_jump, fb_p, TAT_SCALE_233_TO_368, TAT_PRESENT_PORTRAIT)) {
            fprintf(stderr, "FAIL: init for verify-saved\n");
            return 1;
        }
        int loaded = tat_shim_best();
        tat_shim_shutdown();
        printf("SAVE_RELOAD: loaded best=%d M (expected=%d M)\n", loaded, expected_best);
        if (loaded <= 0 || (expected_best > 0 && loaded != expected_best)) {
            fprintf(stderr, "FAIL: save persistence mismatch\n");
            return 1;
        }
        printf("VERIFY_SAVED PASS\n");
        return 0;
    }

    remove(save_file);

    /* ---- 1. Dual-geometry comparison (same seed = 42, same frame state) ---- */
    memset(&s_sfx, 0, sizeof(s_sfx));
    s_frame = 0;
    tat_shim_set_seed(42);
    tat_shim_set_time_us(s_now_us);
    if (!tat_shim_init_ex(&tat_game_jump, fb_p, TAT_SCALE_233_TO_368, TAT_PRESENT_PORTRAIT)) {
        fprintf(stderr, "FAIL: portrait init\n"); return 1;
    }
    step_n(2);
    int pw = tat_shim_canvas_width(), ph = tat_shim_canvas_height(NULL), pfbh = tat_shim_fb_height();
    printf("GEOM portrait: canvas=%dx%d fb=%dx%d scale_x=%.3f scale_y=%.3f\n",
           pw, ph, TAT_PLAYFIELD_PX, pfbh,
           (float)TAT_PLAYFIELD_PX / pw, (float)pfbh / ph);
    if (pw != 156 || ph != 173 || pfbh != 408) {
        fprintf(stderr, "FAIL: unexpected portrait geometry\n"); return 1;
    }
    save_frame(out_dir, "01_ready_portrait.png", fb_p, TAT_PRESENT_PORTRAIT);

    /* ---- 2. HUD boundary check (top bar rejected; bottom 40px accepted — NO dead bar) ---- */
    uint32_t hud0 = tat_shim_hud_ignored_count();
    tap_at(184, 18); /* inside top 40px bar */
    if (tat_shim_hud_ignored_count() != hud0 + 1 || s_sfx.start != 0) {
        fprintf(stderr, "FAIL: top HUD bar touch was not rejected\n"); return 1;
    }
    /* Tap inside y=430 (where letterbox had a bottom dead bar) -> must START Sky Jump! */
    tap_at(184, 430);
    if (s_sfx.start != 1 || tat_shim_hud_ignored_count() != hud0 + 1) {
        fprintf(stderr, "FAIL: portrait bottom-40px touch rejected (dead bar?) start=%d ignored=%u\n",
                s_sfx.start, tat_shim_hud_ignored_count());
        return 1;
    }
    printf("HUD_BOUNDARY PASS: top y=18 ignored, bottom y=430 started game (no dead bar)\n");
    step_n(22);
    save_frame(out_dir, "03_playing_portrait.png", fb_p, TAT_PRESENT_PORTRAIT);

    /* Capture sprite scaling crop from actual portrait framebuffer around Hopper + nearest ledge. */
    {
        scene_t sc;
        scan_scene(&sc);
        int cx = sc.has_hopper ? sc.hx : 78;
        int cy = sc.has_hopper ? sc.hy : 110;
        int fx = cx * TAT_PLAYFIELD_PX / pw;
        int fy = cy * pfbh / ph;
        save_sprite_crop(out_dir, "11_sprite_scaling_crop.png", fb_p, pfbh,
                         fx - 46, fy - 36, 92, 88, 4);
        printf("SPRITE_CROP saved centered on Hopper fb=(%d,%d) 92x88 -> 368x352 (4x)\n", fx, fy);
    }

    /* ---- 3. Tap shoot & hold shoot ---- */
    int shoots0 = s_sfx.shoot;
    tap_at(184, 300);
    step_n(2);
    int after_tap = s_sfx.shoot - shoots0;
    /* Wait for fire cooldown to elapse, then hold 0.65s (39 frames). */
    step_n(16);
    int hold_start = s_sfx.shoot;
    int max_shots_px = 0;
    bool saved_shoot = false;
    tat_shim_touch_screen(true, 184, 300, s_now_us);
    for (int f = 0; f < 40; f++) {
        step_n(1);
        scene_t sc; scan_scene(&sc);
        if (sc.n_shot > max_shots_px) max_shots_px = sc.n_shot;
        if (!saved_shoot && sc.n_shot >= 2 && f >= 20) {
            save_frame(out_dir, "06_shoot_hold.png", fb_p, TAT_PRESENT_PORTRAIT);
            saved_shoot = true;
        }
    }
    tat_shim_touch_screen(false, 184, 300, s_now_us);
    int hold_shots = s_sfx.shoot - hold_start;
    if (!saved_shoot) save_frame(out_dir, "06_shoot_hold.png", fb_p, TAT_PRESENT_PORTRAIT);
    printf("SHOOT PASS: tap=%d shot, hold(0.67s)=%d shots, max_bullet_px=%d, cooldown_gaps_ok=%d\n",
           after_tap, hold_shots, max_shots_px, s_sfx.shoot_gaps_ok);
    if (after_tap < 1 || hold_shots < 3 || max_shots_px == 0) {
        fprintf(stderr, "FAIL: tap/hold shoot check failed\n"); return 1;
    }

    /* ---- 4. Tilt steer + edge wrap ---- */
    tat_shim_set_raw_imu_mg(0, -420, 1000); /* screen +x = +0.42g (right) */
    bool saw_right = false, wrapped_left = false;
    int max_hx = -1, min_hx_after = 999;
    for (int f = 0; f < 160; f++) {
        step_n(1);
        scene_t sc; scan_scene(&sc);
        if (!sc.has_hopper) continue;
        if (sc.hx > max_hx) max_hx = sc.hx;
        if (sc.hx > 138) saw_right = true;
        if (saw_right && sc.hx < 28) {
            min_hx_after = sc.hx;
            wrapped_left = true;
            save_frame(out_dir, "05_edge_wrap.png", fb_p, TAT_PRESENT_PORTRAIT);
            break;
        }
    }
    tat_shim_set_raw_imu_mg(0, 0, 1000);
    printf("EDGE_WRAP %s: max_x=%d -> wrapped_x=%d\n",
           wrapped_left ? "PASS" : "FAIL", max_hx, min_hx_after);
    if (!wrapped_left) return 1;

    /* ---- 5. Pause menu in portrait mode ---- */
    swipe_left();
    if (!tat_shim_menu_is_open()) {
        fprintf(stderr, "FAIL: swipe_left did not open pause menu\n"); return 1;
    }
    save_frame(out_dir, "10_pause_portrait.png", fb_p, TAT_PRESENT_PORTRAIT);
    /* RESUME button virtual rect: {96, 364, 130, 54} center (161, 391)
     * -> screen_x = 161*368/466 = 127, screen_y = 40 + 20 + 391*368/466 = 369 */
    tap_at(127, 369);
    if (tat_shim_menu_is_open()) {
        fprintf(stderr, "FAIL: tapping RESUME in portrait menu did not close menu\n"); return 1;
    }
    printf("PAUSE_PORTRAIT PASS: swipe_left opened, RESUME tap (127,369) closed\n");
    tat_shim_shutdown();

    /* ---- 1b. Letterboxed comparison (same seed = 42, same frame counts) ---- */
    memset(&s_sfx, 0, sizeof(s_sfx));
    s_frame = 0;
    tat_shim_set_seed(42);
    tat_shim_set_time_us(s_now_us);
    if (!tat_shim_init_ex(&tat_game_jump, fb_c, TAT_SCALE_233_TO_368, TAT_PRESENT_CIRCLE)) {
        fprintf(stderr, "FAIL: circle init\n"); return 1;
    }
    step_n(2);
    int cw = tat_shim_canvas_width(), ch = tat_shim_canvas_height(NULL), cfbh = tat_shim_fb_height();
    printf("GEOM letterbox: canvas=%dx%d fb=%dx%d scale=%.3f\n",
           cw, ch, TAT_PLAYFIELD_PX, cfbh, (float)TAT_PLAYFIELD_PX / cw);
    if (cw != 156 || ch != 156 || cfbh != 368) {
        fprintf(stderr, "FAIL: unexpected letterbox geometry\n"); return 1;
    }
    save_frame(out_dir, "02_ready_letterbox.png", fb_c, TAT_PRESENT_CIRCLE);
    tap_at(184, 224);
    step_n(22);
    save_frame(out_dir, "04_playing_letterbox.png", fb_c, TAT_PRESENT_CIRCLE);
    tat_shim_shutdown();

    /* ---- 6. Scripted portrait runs: all 4 ledge types + monster stomp + side-hit game over ---- */
    bool got_blue_slide = false, saved_spring = false, saved_gameover = false;
    bool got_boing = false, got_crumble = false, got_spring = false, got_stomp = false, got_hurt = false;
    int prev_blue_x = -1, prev_blue_y = -1;
    int best_ever = 0;
    int total_blue_dx = 0;

    for (uint32_t seed = 100; seed < 140; seed++) {
        bool all_done = got_boing && got_blue_slide && got_crumble && got_spring && got_stomp && got_hurt && saved_gameover;
        if (all_done) break;

        memset(&s_sfx, 0, sizeof(s_sfx));
        s_frame = 0;
        tat_shim_set_seed(seed);
        tat_shim_init_ex(&tat_game_jump, fb_p, TAT_SCALE_233_TO_368, TAT_PRESENT_PORTRAIT);
        step_n(2);
        tap_at(184, 224);
        prev_blue_x = -1; prev_blue_y = -1;

        for (int f = 0; f < 3600; f++) {
            scene_t sc; scan_scene(&sc);

            /* Detect horizontal slide of a moving blue ledge (same y band, x changes >= 4 px). */
            if (!got_blue_slide && sc.n_blue > 0) {
                if (prev_blue_y >= 0 && abs(sc.blue[0].y - prev_blue_y) <= 2) {
                    int dx = abs(sc.blue[0].x - prev_blue_x);
                    if (dx >= 1 && dx <= 10) total_blue_dx += dx;
                    if (total_blue_dx >= 6) {
                        got_blue_slide = true;
                        printf("BLUE_SLIDE observed seed=%u frame=%d slide_dx=%d px\n", seed, f, total_blue_dx);
                    }
                } else {
                    total_blue_dx = 0;
                }
                prev_blue_x = sc.blue[0].x;
                prev_blue_y = sc.blue[0].y;
            }

            if (!saved_spring && (sc.n_spring > 0 || s_sfx.spring > 0) && sc.n_blue + sc.n_crumble > 0) {
                save_frame(out_dir, "07_spring_and_ledges.png", fb_p, TAT_PRESENT_PORTRAIT);
                saved_spring = true;
            }

            bool want_sidehit = got_stomp && !got_hurt;
            bool want_stomp = !got_stomp;
            bool aiming_monster = false;
            int tx = pick_target_x(&sc, pw, ph, !got_blue_slide, !got_crumble, !got_spring,
                                   want_stomp, want_sidehit, &aiming_monster);
            steer_toward_x(sc.hx, tx, pw);

            int prev_stomp = s_sfx.stomp;
            int prev_hurt = s_sfx.hurt;
            int prev_spring = s_sfx.spring;
            step_n(1);

            if (s_sfx.boing > 0 && !got_boing) got_boing = true;
            if (s_sfx.crumble > 0 && !got_crumble) {
                got_crumble = true;
                printf("CRUMBLE_HIT seed=%u frame=%d\n", seed, f);
            }
            if (s_sfx.spring > prev_spring && !got_spring) {
                got_spring = true;
                printf("SPRING_LAUNCH seed=%u frame=%d\n", seed, f);
                if (!saved_spring) {
                    save_frame(out_dir, "07_spring_and_ledges.png", fb_p, TAT_PRESENT_PORTRAIT);
                    saved_spring = true;
                }
            }
            if (s_sfx.stomp > prev_stomp && !got_stomp) {
                got_stomp = true;
                printf("MONSTER_STOMP seed=%u frame=%d\n", seed, f);
                save_frame(out_dir, "08_monster_stomp.png", fb_p, TAT_PRESENT_PORTRAIT);
            }
            if (s_sfx.hurt > prev_hurt && !got_hurt) {
                got_hurt = true;
                printf("MONSTER_SIDEHIT seed=%u frame=%d\n", seed, f);
            }
            if (s_sfx.game_over > 0) {
                if (got_hurt && !saved_gameover) {
                    step_n(40); /* let GAME OVER banner appear (>0.5s) */
                    save_frame(out_dir, "09_sidehit_gameover.png", fb_p, TAT_PRESENT_PORTRAIT);
                    saved_gameover = true;
                }
                if (tat_shim_best() > best_ever) best_ever = tat_shim_best();
                break;
            }
            if (tat_shim_best() > best_ever) best_ever = tat_shim_best();
        }
        tat_shim_shutdown();
    }

    printf("BEHAVIORS: boing=%d blue_slide=%d crumble=%d spring=%d stomp=%d sidehit=%d gameover_png=%d best=%d M\n",
           got_boing, got_blue_slide, got_crumble, got_spring, got_stomp, got_hurt, saved_gameover, best_ever);

    if (!got_boing || !got_blue_slide || !got_crumble || !got_spring || !got_stomp || !got_hurt || !saved_gameover || best_ever <= 0) {
        fprintf(stderr, "FAIL: one or more Sky Jump behaviors not exercised\n");
        return 1;
    }

    printf("ALL SKY JUMP HOST TESTS PASS (best=%d M)\n", best_ever);
    return 0;
}
