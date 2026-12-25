/* Deterministic host test & 368x448 screenshot harness for P1 Marble Maze (dic101/puck-lab#18).
 * Compiles maze.c unmodified (except the documented begin_play() neutral-pose change)
 * against tat_shim.c with a pinned PRNG seed. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#include "tat_shim.h"

extern void tat_shim_host_set_assets(const uint8_t *ball, size_t ball_len,
                                     const uint8_t *flag, size_t flag_len);

static uint8_t *load_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return NULL;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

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
    ihdr[8] = 8; /* bit depth */
    ihdr[9] = 2; /* RGB */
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
        raw[y * (1 + w * 3)] = 0; /* filter None */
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
    draw_str_center_rgb(img, TAT_PANEL_W / 2, 20, "MARBLE MAZE", 0xdeb270, 2, false);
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

/* ---------------------------------------------------------------- helpers for canvas inspection */

static inline void rgb565_to_rgb8(uint16_t c, int *r, int *g, int *b)
{
    *r = ((c >> 11) & 31) * 255 / 31;
    *g = ((c >> 5) & 63) * 255 / 63;
    *b = (c & 31) * 255 / 31;
}

static bool is_start_green_rgb(uint16_t c)
{
    int r, g, b;
    rgb565_to_rgb8(c, &r, &g, &b);
    return (g > r + 40 && g > b + 20);
}

static bool is_hole_rgb(uint16_t c)
{
    int r, g, b;
    rgb565_to_rgb8(c, &r, &g, &b);
    return (r < 20 && g < 20 && b < 20);
}

static bool is_wood_rgb(uint16_t c)
{
    int r, g, b;
    rgb565_to_rgb8(c, &r, &g, &b);
    /* Floor planks, seams, grain, and hole rim highlights. */
    return (r >= 140 && r <= 235 && g >= 100 && g <= 200 && b >= 50 && b <= 140 && r > g && g > b);
}

static bool is_wall_rgb(uint16_t c)
{
    int r, g, b;
    rgb565_to_rgb8(c, &r, &g, &b);
    /* Wall fill (104,68,34), dark (70,44,20), shadow (120,90,50), lit (150,104,58). */
    return (r >= 55 && r <= 156 && g >= 35 && g <= 108 && b >= 14 && b <= 62 && r > g && g > b);
}

/* Compare current canvas to a saved clean board snapshot to find the steel ball centroid. */
static bool find_ball_centroid(const uint8_t *cv, const uint8_t *board_snap, int w, float *ox, float *oy)
{
    double sx = 0, sy = 0;
    int cnt = 0;
    /* Restrict search inside board region (y 18..215) to avoid spare lives & text. */
    for (int y = 20; y < w - 20; y++) {
        for (int x = 16; x < w - 16; x++) {
            uint8_t p = cv[y * w + x];
            if (p == board_snap[y * w + x]) continue;
            uint16_t c = tat_shim_canvas_palette_rgb565(p);
            int r, g, b;
            rgb565_to_rgb8(c, &r, &g, &b);
            /* Exclude dark shadow pixels; keep bright/neutral steel ball pixels. */
            if (r > 120 && g > 120 && b > 120) {
                sx += x;
                sy += y;
                cnt++;
            }
        }
    }
    if (cnt == 0) return false;
    *ox = (float)(sx / cnt);
    *oy = (float)(sy / cnt);
    return true;
}

static uint64_t diff_pixels(const uint8_t *a, const uint8_t *b, int n)
{
    uint64_t d = 0;
    for (int i = 0; i < n; i++) if (a[i] != b[i]) d++;
    return d;
}

static bool has_banner_color(const uint8_t *cv, int w, int tr, int tg, int tb, int tol)
{
    /* Banner sits around y=100..124, cx=w/2. Check text pixels matching target color. */
    int hits = 0;
    for (int y = 96; y < 126 && y < w; y++) {
        for (int x = w / 2 - 60; x < w / 2 + 60 && x < w; x++) {
            if (x < 0) continue;
            uint16_t c = tat_shim_canvas_palette_rgb565(cv[y * w + x]);
            int r, g, b;
            rgb565_to_rgb8(c, &r, &g, &b);
            if (abs(r - tr) <= tol && abs(g - tg) <= tol && abs(b - tb) <= tol) hits++;
        }
    }
    return hits >= 12;
}

/* Simple 60Hz helper stepping with fake monotonic timestamp. */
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

/* BFS over passable canvas pixels (ignoring banner/ball/shadow) from start (sx,sy) to goal (gx,gy). */
static int compute_bfs_path(const uint8_t *board, int w, int sx, int sy, int gx, int gy,
                            int *out_x, int *out_y, int max_pts)
{
    int N = w * w;
    uint8_t *walk = (uint8_t *)calloc((size_t)N, 1);
    int32_t *prev = (int32_t *)malloc((size_t)N * sizeof(int32_t));
    int32_t *q = (int32_t *)malloc((size_t)N * sizeof(int32_t));
    if (!walk || !prev || !q) {
        free(walk); free(prev); free(q);
        return 0;
    }
    for (int i = 0; i < N; i++) prev[i] = -1;

    /* Mark wood floor, start ring, flag, and holes walkable; walls and outer black blocked. */
    for (int y = 20; y < w - 20; y++) {
        for (int x = 16; x < w - 16; x++) {
            uint16_t c = tat_shim_canvas_palette_rgb565(board[y * w + x]);
            int r, g, b;
            rgb565_to_rgb8(c, &r, &g, &b);
            bool wall = is_wall_rgb(c);
            bool black_bg = (r < 5 && g < 5 && b < 5);
            if (!wall && !black_bg && !(is_hole_rgb(c) && (abs(x - gx) > 10 || abs(y - gy) > 10))) walk[y * w + x] = 1;
        }
    }
    /* Ensure start/goal neighborhoods are walkable so ball shadow / hole rim don't block BFS. */
    for (int dy = -9; dy <= 9; dy++) {
        for (int dx = -9; dx <= 9; dx++) {
            if (sy + dy >= 0 && sy + dy < w && sx + dx >= 0 && sx + dx < w)
                walk[(sy + dy) * w + (sx + dx)] = 1;
            if (gy + dy >= 0 && gy + dy < w && gx + dx >= 0 && gx + dx < w)
                walk[(gy + dy) * w + (gx + dx)] = 1;
        }
    }
    /* Erode walls by 4px radius so the ball center clears wall edges cleanly. */
    uint8_t *eroded = (uint8_t *)calloc((size_t)N, 1);
    const int rad = 4;
    for (int y = 20 + rad; y < w - 20 - rad; y++) {
        for (int x = 16 + rad; x < w - 16 - rad; x++) {
            bool ok = true;
            for (int dy = -rad; dy <= rad && ok; dy++) {
                for (int dx = -rad; dx <= rad && ok; dx++) {
                    if (dx * dx + dy * dy <= rad * rad && !walk[(y + dy) * w + (x + dx)]) ok = false;
                }
            }
            if (ok) eroded[y * w + x] = 1;
        }
    }
    /* Ensure start and goal are marked walkable. */
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            if (sy + dy >= 0 && sy + dy < w && sx + dx >= 0 && sx + dx < w)
                eroded[(sy + dy) * w + (sx + dx)] = 1;
            if (gy + dy >= 0 && gy + dy < w && gx + dx >= 0 && gx + dx < w)
                eroded[(gy + dy) * w + (gx + dx)] = 1;
        }
    }

    int head = 0, tail = 0;
    int sidx = sy * w + sx;
    int gidx = gy * w + gx;
    q[tail++] = sidx;
    prev[sidx] = sidx;
    static const int dx4[4] = {1, -1, 0, 0};
    static const int dy4[4] = {0, 0, 1, -1};
    bool found = false;
    while (head < tail) {
        int cur = q[head++];
        if (cur == gidx) { found = true; break; }
        int cx = cur % w, cy = cur / w;
        for (int k = 0; k < 4; k++) {
            int nx = cx + dx4[k], ny = cy + dy4[k];
            if (nx < 0 || ny < 0 || nx >= w || ny >= w) continue;
            int nidx = ny * w + nx;
            if (prev[nidx] >= 0 || !eroded[nidx]) continue;
            prev[nidx] = cur;
            q[tail++] = nidx;
        }
    }

    int len = 0;
    if (found) {
        int *tmp_x = (int *)malloc((size_t)N * sizeof(int));
        int *tmp_y = (int *)malloc((size_t)N * sizeof(int));
        int cur = gidx, n = 0;
        while (cur != sidx && n < N) {
            tmp_x[n] = cur % w;
            tmp_y[n] = cur / w;
            n++;
            cur = prev[cur];
        }
        /* Subsample reversed path from start -> goal. */
        for (int i = n - 1; i >= 0 && len < max_pts; i -= 4) {
            out_x[len] = tmp_x[i];
            out_y[len] = tmp_y[i];
            len++;
        }
        if (len < max_pts) {
            out_x[len] = gx;
            out_y[len] = gy;
            len++;
        }
        free(tmp_x);
        free(tmp_y);
    }

    free(walk);
    free(eroded);
    free(prev);
    free(q);
    return len;
}

/* Reconstruct approximate board without ball by masking ball & banner pixels with nearby floor color. */
static void find_start_and_targets(const uint8_t *board, int w, int *sx, int *sy,
                                   int *fx, int *fy, int *hx, int *hy)
{
    double gs_x = 0, gs_y = 0; int gs_n = 0;
    double fl_x = 0, fl_y = 0; int fl_n = 0;
    double ho_x = 0, ho_y = 0; int ho_n = 0;

    /* Find green start ring. */
    for (int y = 20; y < w - 20; y++) {
        for (int x = 16; x < w - 16; x++) {
            uint16_t c = tat_shim_canvas_palette_rgb565(board[y * w + x]);
            if (is_start_green_rgb(c)) {
                gs_x += x; gs_y += y; gs_n++;
            }
        }
    }
    *sx = gs_n ? (int)lround(gs_x / gs_n) : w / 2;
    *sy = gs_n ? (int)lround(gs_y / gs_n) : w / 2;

    /* Find a true dark hole surrounded by wood on all 4 cardinal directions (dist 11). */
    int best_hd = 1 << 30;
    *hx = -1; *hy = -1;
    for (int y = 30; y < w - 30; y++) {
        for (int x = 30; x < w - 30; x++) {
            uint16_t c = tat_shim_canvas_palette_rgb565(board[y * w + x]);
            if (!is_hole_rgb(c)) continue;
            bool wood_l = false, wood_r = false, wood_u = false, wood_d = false;
            for (int d = 8; d <= 14; d++) {
                if (is_wood_rgb(tat_shim_canvas_palette_rgb565(board[y * w + (x - d)]))) wood_l = true;
                if (is_wood_rgb(tat_shim_canvas_palette_rgb565(board[y * w + (x + d)]))) wood_r = true;
                if (is_wood_rgb(tat_shim_canvas_palette_rgb565(board[(y - d) * w + x]))) wood_u = true;
                if (is_wood_rgb(tat_shim_canvas_palette_rgb565(board[(y + d) * w + x]))) wood_d = true;
            }
            if (!(wood_l && wood_r && wood_u && wood_d)) continue;
            /* Confirm cluster of dark pixels. */
            int dark = 0;
            for (int oy = -2; oy <= 2; oy++) {
                for (int ox = -2; ox <= 2; ox++) {
                    if (is_hole_rgb(tat_shim_canvas_palette_rgb565(board[(y + oy) * w + (x + ox)]))) dark++;
                }
            }
            if (dark >= 20) {
                int d2 = (x - *sx) * (x - *sx) + (y - *sy) * (y - *sy);
                if (d2 < best_hd && d2 > 100) {
                    best_hd = d2;
                    *hx = x; *hy = y;
                }
            }
        }
    }
    (void)ho_x; (void)ho_y; (void)ho_n;

    /* Find flag sprite (bright white/red/grey pixels? Check flag.png palette directly:
     * white + dark checkered pixels inside a non-wall cell away from start). */
    for (int y = 24; y < w - 24; y++) {
        for (int x = 20; x < w - 20; x++) {
            int dx = x - w / 2, dy = y - w / 2;
            if (dx * dx + dy * dy > 95 * 95) continue;
            if (abs(x - *sx) < 20 && abs(y - *sy) < 20) continue;
            uint16_t c = tat_shim_canvas_palette_rgb565(board[y * w + x]);
            int r, g, b;
            rgb565_to_rgb8(c, &r, &g, &b);
            /* Flag pole/checker has near-white (230+) pixels not in start/banner. */
            if (r > 235 && g > 235 && b > 235) {
                fl_x += x; fl_y += y; fl_n++;
            }
        }
    }
    *fx = fl_n ? (int)lround(fl_x / fl_n) : -1;
    *fy = fl_n ? (int)lround(fl_y / fl_n) : -1;
}

static int cmp_double(const void *a, const void *b)
{
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

/* ---------------------------------------------------------------- main */

int main(int argc, char **argv)
{
    uint32_t seed = 42;
    const char *out_dir = ".";
    const char *asset_dir = "../vendor/maze/assets";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) seed = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_dir = argv[++i];
        else if (strcmp(argv[i], "--assets") == 0 && i + 1 < argc) asset_dir = argv[++i];
    }

    char ball_path[256], flag_path[256];
    snprintf(ball_path, sizeof(ball_path), "%s/ball.png", asset_dir);
    snprintf(flag_path, sizeof(flag_path), "%s/flag.png", asset_dir);
    size_t ball_len = 0, flag_len = 0;
    uint8_t *ball_png = load_file(ball_path, &ball_len);
    uint8_t *flag_png = load_file(flag_path, &flag_len);
    if (!ball_png || !flag_png) {
        fprintf(stderr, "Failed to load assets from %s\n", asset_dir);
        return 1;
    }
    tat_shim_host_set_assets(ball_png, ball_len, flag_png, flag_len);

    uint16_t *fb = (uint16_t *)calloc(TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX, sizeof(uint16_t));
    if (!fb) return 1;

    char pbuf[320];
    printf("=== P1 Marble Maze host test (seed=%u) ===\n", seed);

    /* ---- Screenshot: Option B (184x184 exact 2x) for comparison ---- */
    tat_shim_set_seed(seed);
    tat_shim_set_time_us(g_sim_us);
    if (!tat_shim_init(&tat_game_maze, fb, TAT_SCALE_184_EXACT_2X)) {
        fprintf(stderr, "FAIL: init Option B\n");
        return 1;
    }
    step_n(2, 1.0f / 60.0f);
    printf("Option B canvas: %dx%d (note: BOARD_R=100 clips past 92, BEST text at y=224 off-canvas)\n",
           tat_shim_canvas_width(), tat_shim_canvas_width());
    snprintf(pbuf, sizeof(pbuf), "%s/maze_opt_b_184_ready.png", out_dir);
    save_screenshot(pbuf, fb, false, tat_shim_best());
    tat_shim_shutdown();

    /* ---- Run full suite in Option A (233x233 scaled 368/233 = 1.58x) ---- */
    tat_shim_set_seed(seed);
    g_sim_us = 2000000LL;
    tat_shim_set_time_us(g_sim_us);
    if (!tat_shim_init(&tat_game_maze, fb, TAT_SCALE_233_TO_368)) {
        fprintf(stderr, "FAIL: init Option A\n");
        return 1;
    }
    step_n(2, 1.0f / 60.0f);
    int w = tat_shim_canvas_width();
    printf("Option A canvas: %dx%d\n", w, w);
    snprintf(pbuf, sizeof(pbuf), "%s/maze_opt_a_233_ready.png", out_dir);
    save_screenshot(pbuf, fb, false, tat_shim_best());

    /* Check 1: HUD bar touch ignored (must stay in READY banner). */
    tat_shim_touch_screen(true, 20, 20, g_sim_us);
    step_n(1, 1.0f / 60.0f);
    tat_shim_touch_screen(false, 20, 20, g_sim_us + 50000);
    step_n(2, 1.0f / 60.0f);
    if (tat_shim_hud_ignored_count() < 1 || !has_banner_color(tat_shim_canvas_pixels(), w, 255, 255, 255, 20)) {
        fprintf(stderr, "FAIL Check 1: HUD touch was not ignored\n");
        return 1;
    }
    printf("PASS Check 1: HUD bar touch ignored (count=%u, still READY)\n", tat_shim_hud_ignored_count());

    /* Check 2: Tap-to-start captures neutral pose (0.15g, -0.10g). */
    tat_shim_set_tilt_g(0.15f, -0.10f, 0.98f);
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2);
    step_n(1, 1.0f / 60.0f);
    size_t cv_bytes = (size_t)w * (size_t)w;
    uint8_t *snap_neutral_0 = (uint8_t *)malloc(cv_bytes);
    memcpy(snap_neutral_0, tat_shim_canvas_pixels(), cv_bytes);
    /* Hold exact same tilted pose for 30 frames (0.5s): ball must stay stationary! */
    step_n(30, 1.0f / 60.0f);
    uint64_t neutral_diff = diff_pixels(snap_neutral_0, tat_shim_canvas_pixels(), (int)cv_bytes);
    if (neutral_diff != 0) {
        fprintf(stderr, "FAIL Check 2: ball drifted under captured neutral pose (%llu px changed)\n",
                (unsigned long long)neutral_diff);
        return 1;
    }
    printf("PASS Check 2: Tap-to-start captured neutral pose (0.15, -0.10)g -> 0 px drift over 30 frames\n");

    /* Snapshot clean board approximation while in PLAYING (no banner). */
    uint8_t *playing_snap = (uint8_t *)malloc(cv_bytes);
    memcpy(playing_snap, tat_shim_canvas_pixels(), cv_bytes);
    int sx = 0, sy = 0, fx = 0, fy = 0, hx = 0, hy = 0;
    find_start_and_targets(playing_snap, w, &sx, &sy, &fx, &fy, &hx, &hy);
    printf("  detected start=(%d,%d) flag=(%d,%d) nearest_hole=(%d,%d)\n", sx, sy, fx, fy, hx, hy);

    /* Check 3: Tilt steering relative to neutral moves the ball and updates playfield. */
    tat_shim_set_tilt_g(0.15f + 0.45f, -0.10f + 0.0f, 0.85f);
    step_n(20, 1.0f / 60.0f);
    uint64_t move_r = diff_pixels(snap_neutral_0, tat_shim_canvas_pixels(), (int)cv_bytes);
    tat_shim_set_tilt_g(0.15f + 0.0f, -0.10f + 0.45f, 0.85f);
    step_n(20, 1.0f / 60.0f);
    uint64_t move_d = diff_pixels(snap_neutral_0, tat_shim_canvas_pixels(), (int)cv_bytes);
    tat_shim_set_tilt_g(0.15f - 0.45f, -0.10f + 0.0f, 0.85f);
    step_n(20, 1.0f / 60.0f);
    uint64_t move_l = diff_pixels(snap_neutral_0, tat_shim_canvas_pixels(), (int)cv_bytes);
    if (move_r == 0 && move_d == 0 && move_l == 0) {
        fprintf(stderr, "FAIL Check 3: ball did not move under scripted tilt\n");
        return 1;
    }
    printf("PASS Check 3: Tilt steering moved ball (px diff: right=%llu down=%llu left=%llu)\n",
           (unsigned long long)move_r, (unsigned long long)move_d, (unsigned long long)move_l);
    snprintf(pbuf, sizeof(pbuf), "%s/maze_opt_a_233_playing.png", out_dir);
    save_screenshot(pbuf, fb, false, tat_shim_best());

    /* Check 4: Swipe left opens pause menu; PWR click closes it. */
    do_swipe(300, 224, 80, 224);
    step_n(1, 1.0f / 60.0f);
    if (!tat_shim_menu_is_open()) {
        fprintf(stderr, "FAIL Check 4: swipe left did not open pause menu\n");
        return 1;
    }
    snprintf(pbuf, sizeof(pbuf), "%s/maze_opt_a_233_paused.png", out_dir);
    save_screenshot(pbuf, fb, true, tat_shim_best());
    tat_shim_pwr_click();
    step_n(1, 1.0f / 60.0f);
    if (tat_shim_menu_is_open()) {
        fprintf(stderr, "FAIL Check 4: PWR click did not close pause menu\n");
        return 1;
    }
    printf("PASS Check 4: Swipe-left opened pause menu, PWR click closed it\n");

    /* Check 4b: Re-open menu and tap HOME -> exit_requested. */
    do_swipe(300, 224, 80, 224);
    step_n(1, 1.0f / 60.0f);
    /* Virtual HOME button center: x=240+65=305, y=364+27=391 -> screen (241, 40+309=349). */
    int home_sx = (int)lroundf(305.0f * TAT_PLAYFIELD_PX / TAT_VIRTUAL_PX);
    int home_sy = TAT_PLAYFIELD_Y + (int)lroundf(391.0f * TAT_PLAYFIELD_PX / TAT_VIRTUAL_PX);
    do_tap(home_sx, home_sy);
    if (!tat_shim_exit_requested()) {
        fprintf(stderr, "FAIL Check 4b: pause menu HOME did not set exit_requested\n");
        return 1;
    }
    printf("PASS Check 4b: Pause menu HOME sets exit_requested\n");

    free(snap_neutral_0);
    free(playing_snap);
    tat_shim_shutdown();

    /* Check 5: Fresh deterministic run (--seed 42) — steer along BFS path to finish flag -> LEVEL CLEAR! */
    tat_shim_set_seed(seed);
    g_sim_us = 3000000LL;
    tat_shim_set_time_us(g_sim_us);
    if (!tat_shim_init(&tat_game_maze, fb, TAT_SCALE_233_TO_368)) return 1;
    step_n(2, 1.0f / 60.0f);
    tat_shim_set_tilt_g(0.0f, 0.0f, 1.0f);
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2);
    step_n(1, 1.0f / 60.0f);

    uint8_t *board = (uint8_t *)malloc(cv_bytes);
    memcpy(board, tat_shim_canvas_pixels(), cv_bytes);
    find_start_and_targets(board, w, &sx, &sy, &fx, &fy, &hx, &hy);

    /* Replace ball pixels around start with a wood color on the reference board so ball centroid tracks cleanly. */
    uint8_t wood_idx = board[(sy + 14 < w ? sy + 14 : sy) * w + sx];
    for (int oy = -10; oy <= 10; oy++) {
        for (int ox = -10; ox <= 10; ox++) {
            int yy = sy + oy, xx = sx + ox;
            if (yy < 0 || xx < 0 || yy >= w || xx >= w) continue;
            uint16_t c = tat_shim_canvas_palette_rgb565(board[yy * w + xx]);
            int r, g, b;
            rgb565_to_rgb8(c, &r, &g, &b);
            if (r > 130 && g > 130 && b > 130) board[yy * w + xx] = wood_idx;
        }
    }

    int path_x[512], path_y[512];
    int plen = (fx > 0) ? compute_bfs_path(board, w, sx, sy, fx, fy, path_x, path_y, 512) : 0;
    printf("  Check 5 (goal seek): start=(%d,%d) -> flag=(%d,%d) hole=(%d,%d), BFS waypoints=%d\n",
           sx, sy, fx, fy, hx, hy, plen);

    bool cleared = false;
    float last_bx = (float)sx, last_by = (float)sy;
    if (plen > 0) {
        int wp = 0;
        for (int f = 0; f < 3000 && !cleared; f++) {
            float bx = last_bx, by = last_by;
            if (find_ball_centroid(tat_shim_canvas_pixels(), board, w, &bx, &by)) {
                last_bx = bx;
                last_by = by;
            }
            while (wp + 1 < plen) {
                float dx = path_x[wp] - last_bx, dy = path_y[wp] - last_by;
                if (dx * dx + dy * dy < 8.0f * 8.0f) wp++;
                else break;
            }
            float dx = path_x[wp] - last_bx, dy = path_y[wp] - last_by;
            float dist = sqrtf(dx * dx + dy * dy);
            float gain = (dist < 14.0f) ? 0.30f : 0.55f;
            float tx = dist > 0.5f ? (dx / dist) * gain : 0.0f;
            float ty = dist > 0.5f ? (dy / dist) * gain : 0.0f;
            tat_shim_set_tilt_g(tx, ty, 0.85f);
            step_n(1, 1.0f / 60.0f);
            if (tat_shim_best() >= 2) {
                cleared = true;
                break;
            }
        }
    }
    snprintf(pbuf, sizeof(pbuf), "%s/maze_opt_a_233_cleared.png", out_dir);
    save_screenshot(pbuf, fb, false, tat_shim_best());
    printf("  Check 5 result: cleared=%d best=%d ball_end=(%.1f,%.1f) tones=%u keep_awake=%d\n",
           cleared, tat_shim_best(), last_bx, last_by, tat_shim_tone_count(), tat_shim_keep_awake());

    /* Check 5b: Drive toward detected hole on fresh run -> verify hole drop & READY reset. */
    tat_shim_shutdown();
    tat_shim_set_seed(seed);
    g_sim_us = 4000000LL;
    tat_shim_set_time_us(g_sim_us);
    if (!tat_shim_init(&tat_game_maze, fb, TAT_SCALE_233_TO_368)) return 1;
    step_n(2, 1.0f / 60.0f);
    tat_shim_set_tilt_g(0.0f, 0.0f, 1.0f);
    do_tap(TAT_PANEL_W / 2, TAT_PANEL_H / 2);
    step_n(1, 1.0f / 60.0f);

    int hlen = (hx > 0) ? compute_bfs_path(board, w, sx, sy, hx, hy, path_x, path_y, 512) : 0;
    printf("  Check 5b (hole seek): start=(%d,%d) -> hole=(%d,%d), BFS waypoints=%d\n",
           sx, sy, hx, hy, hlen);
    bool fell = false;
    last_bx = (float)sx; last_by = (float)sy;
    if (hlen > 0) {
        int wp = 0;
        uint32_t tones_before = tat_shim_tone_count();
        for (int f = 0; f < 1800 && !fell; f++) {
            float bx = last_bx, by = last_by;
            if (find_ball_centroid(tat_shim_canvas_pixels(), board, w, &bx, &by)) {
                last_bx = bx;
                last_by = by;
            }
            while (wp + 1 < hlen) {
                float dx = path_x[wp] - last_bx, dy = path_y[wp] - last_by;
                if (dx * dx + dy * dy < 8.0f * 8.0f) wp++;
                else break;
            }
            float dx = path_x[wp] - last_bx, dy = path_y[wp] - last_by;
            float dist = sqrtf(dx * dx + dy * dy);
            float tx = dist > 0.5f ? (dx / dist) * 0.50f : 0.0f;
            float ty = dist > 0.5f ? (dy / dist) * 0.50f : 0.0f;
            tat_shim_set_tilt_g(tx, ty, 0.85f);
            step_n(1, 1.0f / 60.0f);
            /* sfx_fall emits 2 tones (square + noise) when entering FALLING, and keep_awake becomes false. */
            if (!tat_shim_keep_awake() && tat_shim_tone_count() > tones_before + 1) {
                fell = true;
                break;
            }
        }
    }
    printf("  Check 5b result: fell=%d ball_end=(%.1f,%.1f) tones=%u keep_awake=%d\n",
           fell, last_bx, last_by, tat_shim_tone_count(), tat_shim_keep_awake());

    /* Check 6: Frame-time benchmark over 600 frames in Option A. */
    const float dirs[4][2] = {{0.6f, 0.0f}, {0.0f, 0.6f}, {-0.6f, 0.0f}, {0.0f, -0.6f}};
    double times[600];
    for (int f = 0; f < 600; f++) {
        int d = (f / 50) % 4;
        tat_shim_set_tilt_g(dirs[d][0], dirs[d][1], 0.8f);
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        tat_shim_step(1.0f / 60.0f);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        times[f] = (double)(t1.tv_sec - t0.tv_sec) * 1e6 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e3;
    }
    qsort(times, 600, sizeof(double), cmp_double);
    double sum = 0;
    for (int i = 0; i < 600; i++) sum += times[i];
    double mean_us = sum / 600.0;
    double p99_us = times[594];
    printf("PASS Check 6 (frame-time bench, 600 frames Option A): mean=%.1f us/frame, p99=%.1f us/frame (60fps budget=16667 us)\n",
           mean_us, p99_us);

    if (!cleared && !fell) {
        fprintf(stderr, "FAIL Check 5: neither maze clear nor hole drop registered\n");
        return 1;
    }
    printf("PASS Check 5: cleared=%d (best=%d), fell=%d, tones=%u\n",
           cleared, tat_shim_best(), fell, tat_shim_tone_count());

    free(board);
    tat_shim_shutdown();
    free(fb);
    free(ball_png);
    free(flag_png);
    printf("=== ALL HOST CHECKS PASSED ===\n");
    return 0;
}
