/* Minimal tat_api shim for Marble Maze (PartiallyFrozen/tilt-a-tron @ e859d481).
 * Pure C, portable across ESP-IDF v6.0.3 (PSRAM-backed) and macOS host tests. */
#include "tat_shim.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tat/tat_api.h"
#include "tat_audio.h"
#include "tat_png.h"

#ifdef TAT_HOST_BUILD
#include <time.h>
static void *shim_psram_alloc(size_t n) { return malloc(n); }
static void  shim_psram_free(void *p)   { free(p); }
static void  shim_log_line(const char *tag, const char *line) { fprintf(stderr, "[%s] %s\n", tag, line); }
static int64_t shim_clock_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}
static uint32_t shim_hw_random(void) { return (uint32_t)rand(); }
#else
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
static void *shim_psram_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static void  shim_psram_free(void *p)   { heap_caps_free(p); }
static void  shim_log_line(const char *tag, const char *line) { ESP_LOGI(tag, "%s", line); }
static int64_t shim_clock_us(void) { return esp_timer_get_time(); }
static uint32_t shim_hw_random(void) { return esp_random(); }
#endif

/* Named IMU calibration constant for P1 (Waveshare ESP32-S3-Touch-AMOLED-1.8).
 * Verified on P1 hardware 2026-12-25: tilting back moves ball north (-y),
 * tilting toward user moves ball south (+y); left/right verified as -imu.y. */
const tat_imu_cal_t TAT_IMU_CAL_WAVESHARE_S3_18 = {
    .x_from_axis = 1, .x_sign = -1, /* screen +x (right) = -imu.y */
    .y_from_axis = 0, .y_sign =  1, /* screen +y (down)  = +imu.x */
    .z_from_axis = 2, .z_sign =  1, /* screen +z         = +imu.z */
};

/* ---------------------------------------------------------------- types */

struct tat_canvas {
    int scale;
    int w, h;
    uint8_t *px;
    tat_color_t pal[256];
    int used;
};

struct tat_sheet {
    int w, h, fw, fh;
    uint8_t *px;
};

typedef struct {
    int x, y, w, h;
} vrect_t;

#define MAX_ALLOCS   16
#define MAX_CANVASES 4
#define MAX_SHEETS   8
#define MAX_HOST_KV  16
#define CIRCLE_R     184
#define CIRCLE_CX    184
#define CIRCLE_CY    184

#ifdef TAT_HOST_BUILD
typedef struct {
    char ns[16];
    char key[16];
    int val;
    bool used;
} host_kv_entry_t;

static tat_host_tone_cb_t s_host_tone_cb;
static tat_host_save_cb_t s_host_save_cb;
static host_kv_entry_t s_host_preload_kv[MAX_HOST_KV];
#endif

static struct {
    uint16_t *fb;
    const tat_game_t *game;
    tat_scale_mode_t mode;
    tat_present_mode_t present;
    int fb_h;
    uint16_t x_lut[TAT_PLAYFIELD_PX];
    uint16_t y_lut[TAT_PANEL_H];
    int lut_cv_w;
    int lut_cv_h;

    tat_input_t input;
    tat_gestures_t ges;
    bool touch_prev_down;
    bool touch_cur_down;
    int32_t touch_cur_x, touch_cur_y;
    int64_t touch_cur_t_us;
    int32_t gest_x0, gest_y0;
    int64_t gest_t0_us;
    bool pwr_click_pending;
    uint32_t hud_ignored;

    bool menu_open;
    bool menu_dirty;
    int volume; /* 0 off .. 3 high (2 default) */
    bool exit_requested;
    int best_cached;
    uint32_t tone_count;

    uint32_t rng_seed;
    int64_t time_override_us;

    void *allocs[MAX_ALLOCS];
    struct tat_canvas *canvases[MAX_CANVASES];
    struct tat_sheet *sheets[MAX_SHEETS];
    struct tat_canvas *last_cv;

    uint16_t *pol_a;
    uint16_t *pol_r;

    bool begun;
    bool active;
#ifdef TAT_HOST_BUILD
    host_kv_entry_t kv[MAX_HOST_KV];
    char save_file[256];
#endif
} s;

/* ---------------------------------------------------------------- helpers */

static inline tat_color_t pack_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (tat_color_t)(((uint16_t)(r >> 3) << 11) |
                         ((uint16_t)(g >> 2) << 5) |
                         (uint16_t)(b >> 3));
}

static inline bool vrect_hit(vrect_t r, int px, int py)
{
    return px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h;
}

static void build_lut(int cv_w, int cv_h)
{
    if (cv_w <= 0 || cv_h <= 0 || s.fb_h <= 0) return;
    for (int i = 0; i < TAT_PLAYFIELD_PX; i++) {
        int src = (i * cv_w) / TAT_PLAYFIELD_PX;
        if (src >= cv_w) src = cv_w - 1;
        s.x_lut[i] = (uint16_t)src;
    }
    for (int i = 0; i < s.fb_h; i++) {
        int src = (i * cv_h) / s.fb_h;
        if (src >= cv_h) src = cv_h - 1;
        s.y_lut[i] = (uint16_t)src;
    }
    s.lut_cv_w = cv_w;
    s.lut_cv_h = cv_h;
}

static inline int menu_y_offset(void)
{
    return (s.present == TAT_PRESENT_PORTRAIT) ? (s.fb_h - TAT_PLAYFIELD_PX) / 2 : 0;
}

static inline bool in_circle(int x, int y)
{
    int dx = x - CIRCLE_CX;
    int dy = y - CIRCLE_CY;
    return (dx * dx + dy * dy) <= (CIRCLE_R * CIRCLE_R);
}

/* ---------------------------------------------------------------- virtual 466 drawing (for pause menu) */

static void fb_fill_vrect(int vx, int vy, int vw, int vh, tat_color_t col)
{
    if (!s.fb) return;
    const int y_off = menu_y_offset();
    const bool portrait = (s.present == TAT_PRESENT_PORTRAIT);
    int x0 = (vx * TAT_PLAYFIELD_PX) / TAT_VIRTUAL_PX;
    int y0 = (vy * TAT_PLAYFIELD_PX) / TAT_VIRTUAL_PX + y_off;
    int x1 = ((vx + vw) * TAT_PLAYFIELD_PX + TAT_VIRTUAL_PX - 1) / TAT_VIRTUAL_PX;
    int y1 = ((vy + vh) * TAT_PLAYFIELD_PX + TAT_VIRTUAL_PX - 1) / TAT_VIRTUAL_PX + y_off;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > TAT_PLAYFIELD_PX) x1 = TAT_PLAYFIELD_PX;
    if (y1 > s.fb_h) y1 = s.fb_h;
    for (int y = y0; y < y1; y++) {
        uint16_t *row = s.fb + y * TAT_PLAYFIELD_PX;
        if (portrait) {
            for (int x = x0; x < x1; x++) row[x] = col;
        } else {
            int dy = y - CIRCLE_CY;
            int d2y = dy * dy;
            for (int x = x0; x < x1; x++) {
                int dx = x - CIRCLE_CX;
                if (dx * dx + d2y <= CIRCLE_R * CIRCLE_R) row[x] = col;
            }
        }
    }
}

static void fb_stroke_vrect(vrect_t r, int t, tat_color_t col)
{
    fb_fill_vrect(r.x, r.y, r.w, t, col);
    fb_fill_vrect(r.x, r.y + r.h - t, r.w, t, col);
    fb_fill_vrect(r.x, r.y, t, r.h, col);
    fb_fill_vrect(r.x + r.w - t, r.y, t, r.h, col);
}

static void fb_text_v(int vx, int vy, const char *str, tat_color_t col, int scale, bool bold)
{
    if (!str) return;
    int extra = bold ? tat_font5x7_bold_px(scale) : 0;
    for (; *str; str++) {
        const uint8_t *g = tat_font5x7_glyph(*str);
        for (int row = 0; row < 7; row++) {
            for (int c = 0; c < 5;) {
                if (!(g[c] & (1 << row))) { c++; continue; }
                int end = c;
                while (end < 5 && (g[end] & (1 << row))) end++;
                fb_fill_vrect(vx + c * scale, vy + row * scale,
                              (end - c) * scale + extra, scale, col);
                c = end;
            }
        }
        vx += 6 * scale + extra;
    }
}

static void fb_text_centered_v(int vcx, int vcy, const char *str, tat_color_t col, int scale, bool bold)
{
    int w = tat_font5x7_text_width(str, scale, bold);
    int h = tat_font5x7_text_height(scale);
    fb_text_v(vcx - w / 2, vcy - h / 2, str, col, scale, bold);
}

/* ---------------------------------------------------------------- assets */

#ifdef TAT_HOST_BUILD
static const uint8_t *s_host_ball = NULL;
static size_t s_host_ball_len = 0;
static const uint8_t *s_host_flag = NULL;
static size_t s_host_flag_len = 0;
static tat_asset_t s_host_assets[2];
static const tat_asset_t *s_host_game_assets = NULL;
static int s_host_game_asset_count = 0;
/* Satisfy extern const tat_asset_t tat_assets[] referenced by maze.c. */
const tat_asset_t tat_assets[2] = {
    {"ball.png", NULL, NULL},
    {"flag.png", NULL, NULL},
};
/* Satisfy extern const tat_asset_t tat_assets_jump[] referenced by jump.c. */
const tat_asset_t tat_assets_jump[6] = {
    {"clouds.png", NULL, NULL},
    {"hopper.png", NULL, NULL},
    {"ledges.png", NULL, NULL},
    {"monster.png", NULL, NULL},
    {"shot.png", NULL, NULL},
    {"spring.png", NULL, NULL},
};
void tat_shim_host_set_assets(const uint8_t *ball, size_t ball_len,
                              const uint8_t *flag, size_t flag_len)
{
    s_host_ball = ball;
    s_host_ball_len = ball_len;
    s_host_flag = flag;
    s_host_flag_len = flag_len;
    s_host_assets[0].name = "ball.png";
    s_host_assets[0].data = ball;
    s_host_assets[0].end = ball + ball_len;
    s_host_assets[1].name = "flag.png";
    s_host_assets[1].data = flag;
    s_host_assets[1].end = flag + flag_len;
}
void tat_shim_host_set_game_assets(const tat_asset_t *assets, int count)
{
    s_host_game_assets = assets;
    s_host_game_asset_count = (assets && count > 0) ? count : 0;
}
#else
extern const uint8_t _binary_ball_png_start[];
extern const uint8_t _binary_ball_png_end[];
extern const uint8_t _binary_flag_png_start[];
extern const uint8_t _binary_flag_png_end[];

const tat_asset_t tat_assets[2] = {
    {"ball.png", _binary_ball_png_start, _binary_ball_png_end},
    {"flag.png", _binary_flag_png_start, _binary_flag_png_end},
};

extern const uint8_t _binary_clouds_png_start[];
extern const uint8_t _binary_clouds_png_end[];
extern const uint8_t _binary_hopper_png_start[];
extern const uint8_t _binary_hopper_png_end[];
extern const uint8_t _binary_ledges_png_start[];
extern const uint8_t _binary_ledges_png_end[];
extern const uint8_t _binary_monster_png_start[];
extern const uint8_t _binary_monster_png_end[];
extern const uint8_t _binary_shot_png_start[];
extern const uint8_t _binary_shot_png_end[];
extern const uint8_t _binary_spring_png_start[];
extern const uint8_t _binary_spring_png_end[];

const tat_asset_t tat_assets_jump[6] = {
    {"clouds.png", _binary_clouds_png_start, _binary_clouds_png_end},
    {"hopper.png", _binary_hopper_png_start, _binary_hopper_png_end},
    {"ledges.png", _binary_ledges_png_start, _binary_ledges_png_end},
    {"monster.png", _binary_monster_png_start, _binary_monster_png_end},
    {"shot.png", _binary_shot_png_start, _binary_shot_png_end},
    {"spring.png", _binary_spring_png_start, _binary_spring_png_end},
};
#endif

/* ---------------------------------------------------------------- tat_api functions */

static tat_color_t api_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return pack_rgb565(r, g, b);
}

static void api_go_home(void)
{
    s.exit_requested = true;
}

static void api_log(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    shim_log_line(s.game && s.game->id ? s.game->id : "tat", line);
}

static int64_t api_now_us(void)
{
    return (s.time_override_us >= 0) ? s.time_override_us : shim_clock_us();
}

static uint32_t api_random(void)
{
    if (s.rng_seed != 0) {
        uint32_t x = s.rng_seed;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        s.rng_seed = x ? x : 1;
        return x;
    }
    return shim_hw_random();
}

static const tat_input_t *api_input(void) { return &s.input; }
static const tat_gestures_t *api_gestures(void) { return &s.ges; }

static void *api_alloc(size_t bytes)
{
    void *p = shim_psram_alloc(bytes);
    if (!p) return NULL;
    for (int i = 0; i < MAX_ALLOCS; i++) {
        if (!s.allocs[i]) {
            s.allocs[i] = p;
            break;
        }
    }
    return p;
}

static void api_free(void *p)
{
    if (!p) return;
    for (int i = 0; i < MAX_ALLOCS; i++) {
        if (s.allocs[i] == p) {
            s.allocs[i] = NULL;
            break;
        }
    }
    shim_psram_free(p);
}

static tat_canvas_t *api_canvas_create(int scale, int size)
{
    if (scale < 2) scale = 2;
    if (scale > 3) scale = 3;
    int ref_w = (s.mode == TAT_SCALE_184_EXACT_2X) ? TAT_PLAYFIELD_PX : TAT_VIRTUAL_PX;
    int dim_w = size > 0 ? size : (ref_w + scale - 1) / scale;
    int dim_h = (s.present == TAT_PRESENT_PORTRAIT && size == 0)
        ? (int)lroundf((float)dim_w * (float)s.fb_h / (float)TAT_PLAYFIELD_PX)
        : dim_w;
    tat_canvas_t *c = (tat_canvas_t *)shim_psram_alloc(sizeof(tat_canvas_t));
    if (!c) return NULL;
    memset(c, 0, sizeof(*c));
    c->scale = scale;
    c->w = dim_w;
    c->h = dim_h;
    c->px = (uint8_t *)shim_psram_alloc((size_t)dim_w * (size_t)dim_h);
    if (!c->px) {
        shim_psram_free(c);
        return NULL;
    }
    memset(c->px, 0, (size_t)dim_w * (size_t)dim_h);
    c->pal[0] = pack_rgb565(0, 0, 0);
    c->used = 1;
    build_lut(dim_w, dim_h);
    s.last_cv = c;
    for (int i = 0; i < MAX_CANVASES; i++) {
        if (!s.canvases[i]) {
            s.canvases[i] = c;
            break;
        }
    }
    api_log("canvas %dx%d (mode=%s, present=%s)", dim_w, dim_h,
            s.mode == TAT_SCALE_184_EXACT_2X ? "184@2x" : "233@1.58x",
            s.present == TAT_PRESENT_PORTRAIT ? "portrait" : "circle");
    return c;
}

static void api_canvas_destroy(tat_canvas_t *c)
{
    if (!c) return;
    for (int i = 0; i < MAX_CANVASES; i++) {
        if (s.canvases[i] == c) {
            s.canvases[i] = NULL;
            break;
        }
    }
    if (s.last_cv == c) s.last_cv = NULL;
    shim_psram_free(c->px);
    shim_psram_free(c);
}

static int api_canvas_width(tat_canvas_t *c) { return c ? c->w : 0; }
static uint8_t *api_canvas_pixels(tat_canvas_t *c) { return c ? c->px : NULL; }

static uint8_t api_canvas_color(tat_canvas_t *c, tat_color_t rgb)
{
    if (!c) return 0;
    for (int i = 1; i < c->used; i++) {
        if (c->pal[i] == rgb) return (uint8_t)i;
    }
    if (c->used < 256) {
        c->pal[c->used] = rgb;
        return (uint8_t)c->used++;
    }
    int r = (rgb >> 11) & 31, g = (rgb >> 5) & 63, b = rgb & 31;
    int best = 1, best_d = 1 << 30;
    for (int i = 1; i < 256; i++) {
        tat_color_t p = c->pal[i];
        int dr = ((p >> 11) & 31) - r;
        int dg = ((p >> 5) & 63) - g;
        int db = (p & 31) - b;
        int d = dr * dr * 2 + dg * dg + db * db * 2;
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return (uint8_t)best;
}

static uint8_t api_canvas_reserve(tat_canvas_t *c, int n)
{
    if (!c || c->used + n > 256) return 0;
    uint8_t first = (uint8_t)c->used;
    c->used += n;
    return first;
}

static void api_canvas_set_color(tat_canvas_t *c, uint8_t i, tat_color_t rgb)
{
    if (c && i > 0) c->pal[i] = rgb;
}

static void api_canvas_set_palette(tat_canvas_t *c, const tat_color_t *pal, int n)
{
    if (!c || !pal) return;
    if (n > 256) n = 256;
    for (int i = 1; i < n; i++) c->pal[i] = pal[i];
    c->used = n > 1 ? n : 1;
}

static void api_canvas_clear(tat_canvas_t *c, uint8_t i)
{
    if (c && c->px) memset(c->px, i, (size_t)c->w * (size_t)c->h);
}

static void api_canvas_pixel(tat_canvas_t *c, int x, int y, uint8_t i)
{
    if (!c || x < 0 || y < 0 || x >= c->w || y >= c->h) return;
    c->px[y * c->w + x] = i;
}

static void api_canvas_fill_rect(tat_canvas_t *c, int x, int y, int w, int h, uint8_t i)
{
    if (!c || !c->px) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    if (w <= 0 || h <= 0) return;
    uint8_t *p = c->px + y * c->w + x;
    for (int r = 0; r < h; r++, p += c->w) memset(p, i, (size_t)w);
}

static void api_canvas_rect(tat_canvas_t *c, int x, int y, int w, int h, uint8_t i)
{
    api_canvas_fill_rect(c, x, y, w, 1, i);
    api_canvas_fill_rect(c, x, y + h - 1, w, 1, i);
    api_canvas_fill_rect(c, x, y, 1, h, i);
    api_canvas_fill_rect(c, x + w - 1, y, 1, h, i);
}

static void api_canvas_line(tat_canvas_t *c, int x0, int y0, int x1, int y1, uint8_t i)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        api_canvas_pixel(c, x0, y0, i);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void api_canvas_fill_circle(tat_canvas_t *c, int cx, int cy, int r, uint8_t i)
{
    if (r < 0) return;
    for (int dy = -r; dy <= r; dy++) {
        int half = (int)(sqrtf((float)(r * r - dy * dy)) + 0.5f);
        api_canvas_fill_rect(c, cx - half, cy + dy, 2 * half + 1, 1, i);
    }
}

static int api_canvas_text(tat_canvas_t *c, int x, int y, const char *str, uint8_t i, int scale, bool bold)
{
    if (!c || !str) return x;
    int extra = bold ? tat_font5x7_bold_px(scale) : 0;
    for (; *str; str++) {
        const uint8_t *g = tat_font5x7_glyph(*str);
        for (int row = 0; row < 7; row++) {
            for (int col = 0; col < 5;) {
                if (!(g[col] & (1 << row))) { col++; continue; }
                int end = col;
                while (end < 5 && (g[end] & (1 << row))) end++;
                api_canvas_fill_rect(c, x + col * scale, y + row * scale,
                                     (end - col) * scale + extra, scale, i);
                col = end;
            }
        }
        x += 6 * scale + extra;
    }
    return x;
}

static void api_canvas_text_centered(tat_canvas_t *c, int cx, int cy, const char *str, uint8_t i, int scale, bool bold)
{
    int w = tat_font5x7_text_width(str, scale, bold);
    int h = tat_font5x7_text_height(scale);
    api_canvas_text(c, cx - w / 2, cy - h / 2, str, i, scale, bold);
}

static void api_canvas_banner(tat_canvas_t *c, int cx, int y, int w, const tat_banner_t *b)
{
    if (!c || !b || !b->top) return;
    int top_scale = b->top_scale ? b->top_scale : 1;
    int top_h = 8 * top_scale;
    int h = 8 + top_h + (b->mid ? 10 : 0) + (b->bottom ? 9 : 0);
    int x = cx - w / 2;

    api_canvas_fill_rect(c, x, y, w, h, b->panel);
    if (b->bars) {
        api_canvas_fill_rect(c, x, y, w, 2, b->border);
        api_canvas_fill_rect(c, x, y + h - 2, w, 2, b->border);
    } else {
        api_canvas_rect(c, x, y, w, h, b->border);
    }

    int ty = y + 4 + top_h / 2;
    api_canvas_text_centered(c, cx, ty, b->top, b->top_color, top_scale, true);
    ty += top_h / 2 + 6;
    if (b->mid) {
        api_canvas_text_centered(c, cx, ty, b->mid, b->mid_color, 1, false);
        ty += 9;
    }
    if (b->bottom) {
        api_canvas_text_centered(c, cx, ty, b->bottom, b->bottom_color, 1, b->bottom_bold);
    }
}

static tat_sheet_t *api_sheet_load(tat_canvas_t *c, const void *png, size_t len, int fw, int fh)
{
    if (!c || !png || len == 0) return NULL;
    uint8_t *rgba = NULL;
    uint32_t w = 0, h = 0;
    if (!tat_png_decode_rgba((const uint8_t *)png, len, &rgba, &w, &h)) {
        api_log("sheet PNG decode failed");
        return NULL;
    }
    tat_sheet_t *sh = (tat_sheet_t *)shim_psram_alloc(sizeof(tat_sheet_t));
    uint8_t *px = (uint8_t *)shim_psram_alloc((size_t)w * (size_t)h);
    if (!sh || !px) {
        tat_png_free(rgba);
        shim_psram_free(px);
        shim_psram_free(sh);
        return NULL;
    }
    sh->w = (int)w;
    sh->h = (int)h;
    sh->fw = fw > 0 ? fw : (int)w;
    sh->fh = fh > 0 ? fh : (int)h;
    sh->px = px;

    uint32_t last_rgba = 0xFFFFFFFFu;
    uint8_t last_idx = 0;
    for (uint32_t i = 0; i < w * h; i++) {
        const uint8_t *p = rgba + i * 4;
        uint32_t key;
        memcpy(&key, p, 4);
        if (key != last_rgba) {
            last_rgba = key;
            last_idx = (p[3] < 128) ? 0 : api_canvas_color(c, pack_rgb565(p[0], p[1], p[2]));
        }
        px[i] = last_idx;
    }
    tat_png_free(rgba);

    for (int i = 0; i < MAX_SHEETS; i++) {
        if (!s.sheets[i]) {
            s.sheets[i] = sh;
            break;
        }
    }
    api_log("sheet %ux%u (%dx%d frames), palette=%d", w, h, sh->fw, sh->fh, c->used);
    return sh;
}

static void api_canvas_sprite(tat_canvas_t *c, tat_sheet_t *sh, int frame, int x, int y, bool flip_x)
{
    if (!c || !sh || !sh->px || sh->fw <= 0 || sh->fh <= 0) return;
    int cols = sh->w / sh->fw;
    int rows = sh->h / sh->fh;
    int frames = cols * rows;
    if (frames <= 0) return;
    frame %= frames;
    int fx = (frame % cols) * sh->fw;
    int fy = (frame / cols) * sh->fh;
    for (int r = 0; r < sh->fh; r++) {
        int dy = y + r;
        if (dy < 0 || dy >= c->h) continue;
        const uint8_t *src = sh->px + (fy + r) * sh->w + fx;
        uint8_t *dst = c->px + dy * c->w;
        for (int col = 0; col < sh->fw; col++) {
            int dx = x + (flip_x ? sh->fw - 1 - col : col);
            if (dx < 0 || dx >= c->w) continue;
            uint8_t v = src[col];
            if (v) dst[dx] = v;
        }
    }
}

static void api_canvas_sprite_scaled(tat_canvas_t *c, tat_sheet_t *sh, int frame,
                                     float x, float y, float sx, float sy, bool flip_x)
{
    if (!c || !sh || !sh->px || sh->fw <= 0 || sh->fh <= 0) return;
    /* Upstream canvas.cpp uses bottom-center anchor. */
    if (fabsf(sx - 1.0f) < 0.02f && fabsf(sy - 1.0f) < 0.02f) {
        api_canvas_sprite(c, sh, frame,
                          (int)floorf(x - sh->fw / 2.0f + 0.5f),
                          (int)floorf(y - sh->fh + 0.5f),
                          flip_x);
        return;
    }
    int cols = sh->w / sh->fw;
    int rows = sh->h / sh->fh;
    int frames = cols * rows;
    if (frames <= 0) return;
    frame %= frames;
    int fx = (frame % cols) * sh->fw;
    int fy = (frame / cols) * sh->fh;
    int dw = (int)(sh->fw * sx + 0.5f);
    int dh = (int)(sh->fh * sy + 0.5f);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int x0 = (int)floorf(x - dw / 2.0f + 0.5f);
    int y0 = (int)floorf(y - dh + 0.5f);
    for (int r = 0; r < dh; r++) {
        int dy = y0 + r;
        if (dy < 0 || dy >= c->h) continue;
        int sr = r * sh->fh / dh;
        if (sr >= sh->fh) sr = sh->fh - 1;
        const uint8_t *src = sh->px + (fy + sr) * sh->w + fx;
        uint8_t *dst = c->px + dy * c->w;
        for (int col = 0; col < dw; col++) {
            int dx = x0 + col;
            if (dx < 0 || dx >= c->w) continue;
            int sc = col * sh->fw / dw;
            if (sc >= sh->fw) sc = sh->fw - 1;
            if (flip_x) sc = sh->fw - 1 - sc;
            uint8_t v = src[sc];
            if (v) dst[dx] = v;
        }
    }
}

static void api_canvas_present(tat_canvas_t *c)
{
    if (!c || !c->px || !s.fb) return;
    if (s.lut_cv_w != c->w || s.lut_cv_h != c->h) build_lut(c->w, c->h);

    if (s.present == TAT_PRESENT_PORTRAIT) {
        for (int y = 0; y < s.fb_h; y++) {
            int sy = s.y_lut[y];
            const uint8_t *src = c->px + sy * c->w;
            uint16_t *dst = s.fb + y * TAT_PLAYFIELD_PX;
            for (int x = 0; x < TAT_PLAYFIELD_PX; x++) {
                dst[x] = c->pal[src[s.x_lut[x]]];
            }
        }
        return;
    }

    for (int y = 0; y < TAT_PLAYFIELD_PX; y++) {
        int sy = s.y_lut[y];
        const uint8_t *src = c->px + sy * c->w;
        uint16_t *dst = s.fb + y * TAT_PLAYFIELD_PX;
        int dy = y - CIRCLE_CY;
        int d2y = dy * dy;
        for (int x = 0; x < TAT_PLAYFIELD_PX; x++) {
            int dx = x - CIRCLE_CX;
            dst[x] = (dx * dx + d2y <= CIRCLE_R * CIRCLE_R) ? c->pal[src[s.x_lut[x]]] : 0;
        }
    }
}

static void api_canvas_present_rotated(tat_canvas_t *c, float radians)
{
    (void)radians;
    api_canvas_present(c); /* unused by Marble Maze */
}

/* ---------------------------------------------------------------- pause menu (upstream geometry in 466-space) */

static vrect_t menu_row_rect(int i)
{
    static const int ry[4] = {104, 168, 232, 296};
    return (vrect_t){63, ry[i], 340, 58};
}

static vrect_t menu_btn_rect(int i)
{
    return (vrect_t){i == 0 ? 96 : 240, 364, 130, 54};
}

static tat_color_t api_ui_color(int which)
{
    switch (which) {
    case TAT_UI_LABEL:  return pack_rgb565(225, 225, 225);
    case TAT_UI_DIM:    return pack_rgb565(150, 150, 150);
    case TAT_UI_VALUE:  return pack_rgb565(0, 255, 255);
    case TAT_UI_ACCENT: return pack_rgb565(255, 220, 40);
    case TAT_UI_GO:     return pack_rgb565(40, 200, 110);
    case TAT_UI_DANGER: return pack_rgb565(255, 60, 60);
    default:            return pack_rgb565(255, 255, 255);
    }
}

static void api_menu_open(void) { s.menu_open = true; s.menu_dirty = true; }
static void api_menu_close(void)
{
    bool was_open = s.menu_open;
    s.menu_open = false;
    s.menu_dirty = true;
    if (was_open && s.game && s.game->redraw) s.game->redraw();
}
static bool api_menu_is_open(void)    { return s.menu_open; }
static void api_menu_invalidate(void) { s.menu_dirty = true; }

static int api_menu_update(void)
{
    if (s.ges.swipe_right || (s.input.clicked & TAT_BTN_B)) {
        api_menu_close();
        return TAT_MENU_CLOSED;
    }
    if (!s.ges.tap) return TAT_MENU_NONE;

    if (vrect_hit(menu_btn_rect(0), s.ges.x, s.ges.y)) { /* RESUME */
        api_menu_close();
        return TAT_MENU_CLOSED;
    }
    if (vrect_hit(menu_btn_rect(1), s.ges.x, s.ges.y)) { /* HOME -> exit game */
        api_menu_close();
        api_go_home();
        return TAT_MENU_CLOSED;
    }
    for (int i = 0; i < 4; i++) {
        if (vrect_hit(menu_row_rect(i), s.ges.x, s.ges.y)) {
            s.menu_dirty = true;
            return i;
        }
    }
    return TAT_MENU_NONE;
}

static void api_menu_draw(const tat_menu_row_t *rows, int count, const char *title)
{
    if (!s.fb || !s.menu_dirty) return;
    s.menu_dirty = false;

    const tat_color_t scrim = pack_rgb565(30, 32, 40);
    const tat_color_t panel = pack_rgb565(16, 18, 26);
    const tat_color_t box   = pack_rgb565(90, 90, 100);
    const tat_color_t black = pack_rgb565(0, 0, 0);
    const tat_color_t text  = api_ui_color(TAT_UI_TEXT);
    const tat_color_t label = api_ui_color(TAT_UI_LABEL);
    const tat_color_t val_d = api_ui_color(TAT_UI_VALUE);
    const tat_color_t go    = api_ui_color(TAT_UI_GO);

    if (s.present == TAT_PRESENT_PORTRAIT) {
        for (int y = 0; y < s.fb_h; y++) {
            uint16_t *row = s.fb + y * TAT_PLAYFIELD_PX;
            for (int x = 0; x < TAT_PLAYFIELD_PX; x++) row[x] = scrim;
        }
    } else {
        for (int y = 0; y < TAT_PLAYFIELD_PX; y++) {
            uint16_t *row = s.fb + y * TAT_PLAYFIELD_PX;
            for (int x = 0; x < TAT_PLAYFIELD_PX; x++) row[x] = in_circle(x, y) ? scrim : 0;
        }
    }

    const char *t = title ? title : "PAUSED";
    fb_text_centered_v(235, 64, t, black, 4, true);
    fb_text_centered_v(233, 62, t, text, 4, true);

    if (count > 4) count = 4;
    for (int i = 0; i < count; i++) {
        vrect_t r = menu_row_rect(i);
        fb_fill_vrect(r.x, r.y, r.w, r.h, panel);
        fb_stroke_vrect(r, 2, box);
        if (rows[i].label) {
            fb_text_v(r.x + 16, r.y + r.h / 2 - 7, rows[i].label, label, 2, true);
        }
        if (rows[i].value) {
            int room = r.w - 48 - (rows[i].label ? tat_font5x7_text_width(rows[i].label, 2, true) : 0);
            int sc = (tat_font5x7_text_width(rows[i].value, 3, true) <= room) ? 3 : 2;
            int vw = tat_font5x7_text_width(rows[i].value, sc, true);
            tat_color_t vc = rows[i].color ? rows[i].color : val_d;
            fb_text_v(r.x + r.w - 16 - vw, r.y + r.h / 2 - (sc == 3 ? 10 : 7), rows[i].value, vc, sc, true);
        }
    }

    vrect_t b0 = menu_btn_rect(0);
    fb_fill_vrect(b0.x, b0.y, b0.w, b0.h, go);
    fb_text_centered_v(b0.x + b0.w / 2, b0.y + b0.h / 2, "RESUME", black,
                       tat_font5x7_text_width("RESUME", 3, true) <= b0.w - 12 ? 3 : 2, true);

    vrect_t b1 = menu_btn_rect(1);
    fb_fill_vrect(b1.x, b1.y, b1.w, b1.h, panel);
    fb_stroke_vrect(b1, 2, box);
    fb_text_centered_v(b1.x + b1.w / 2, b1.y + b1.h / 2, "HOME", label,
                       tat_font5x7_text_width("HOME", 3, true) <= b1.w - 12 ? 3 : 2, true);
}

static tat_menu_row_t api_menu_sound_row(void)
{
    bool on = s.volume > 0;
    return (tat_menu_row_t){"SOUND", on ? "ON" : "OFF",
                            api_ui_color(on ? TAT_UI_GO : TAT_UI_DIM)};
}

static void api_menu_toggle_sound(void)
{
    s.volume = (s.volume > 0) ? 0 : 2;
    if (s.volume == 0) tat_audio_stop();
    api_log("sound toggled -> %d", s.volume);
}

/* ---------------------------------------------------------------- audio (ES8311 via tat_audio, Option A) */

/* On P1, tat_audio plays tones through a PSRAM-stack synth task using
 * mutex-guarded muse_audio_write_chained(), yielding immediately if Muse voice
 * leaves IDLE or rests codecs (dic101/puck-lab#20, Option A). */
static void api_tone(const tat_tone_t *t)
{
    if (s.volume > 0) {
        s.tone_count++;
#ifdef TAT_HOST_BUILD
        if (t && s_host_tone_cb) s_host_tone_cb(t);
#else
        if (t) tat_audio_play(t, s.volume);
#endif
    }
}

static int api_volume(void) { return s.volume; }

/* ---------------------------------------------------------------- saves (isolated NVS namespace "tat_<game_id>") */

static void save_namespace(char out[16])
{
    snprintf(out, 16, "tat_%s", (s.game && s.game->id) ? s.game->id : "game");
}

#ifdef TAT_HOST_BUILD
static void host_preload_kv_set(const char *ns, const char *key, int val)
{
    for (int i = 0; i < MAX_HOST_KV; i++) {
        if (s_host_preload_kv[i].used &&
            strcmp(s_host_preload_kv[i].ns, ns) == 0 &&
            strcmp(s_host_preload_kv[i].key, key) == 0) {
            s_host_preload_kv[i].val = val;
            return;
        }
    }
    for (int i = 0; i < MAX_HOST_KV; i++) {
        if (!s_host_preload_kv[i].used) {
            s_host_preload_kv[i].used = true;
            snprintf(s_host_preload_kv[i].ns, sizeof(s_host_preload_kv[i].ns), "%s", ns);
            snprintf(s_host_preload_kv[i].key, sizeof(s_host_preload_kv[i].key), "%s", key);
            s_host_preload_kv[i].val = val;
            return;
        }
    }
}

void tat_shim_host_set_tone_cb(tat_host_tone_cb_t cb) { s_host_tone_cb = cb; }
void tat_shim_host_set_save_cb(tat_host_save_cb_t cb) { s_host_save_cb = cb; }
void tat_shim_host_preload_kv(const char *ns, const char *key, int val)
{
    if (!ns || !key) return;
    host_preload_kv_set(ns, key, val);
}

static void host_kv_load(void)
{
    if (!s.save_file[0]) return;
    FILE *f = fopen(s.save_file, "r");
    if (!f) return;
    char line[96];
    while (fgets(line, sizeof(line), f)) {
        char ns[16], key[16];
        int val = 0;
        if (sscanf(line, "%15[^:]:%15[^=]=%d", ns, key, &val) == 3) {
            for (int i = 0; i < MAX_HOST_KV; i++) {
                if (!s.kv[i].used || (strcmp(s.kv[i].ns, ns) == 0 && strcmp(s.kv[i].key, key) == 0)) {
                    s.kv[i].used = true;
                    snprintf(s.kv[i].ns, sizeof(s.kv[i].ns), "%s", ns);
                    snprintf(s.kv[i].key, sizeof(s.kv[i].key), "%s", key);
                    s.kv[i].val = val;
                    break;
                }
            }
        }
    }
    fclose(f);
}

static void host_kv_store(void)
{
    if (!s.save_file[0]) return;
    FILE *f = fopen(s.save_file, "w");
    if (!f) return;
    for (int i = 0; i < MAX_HOST_KV; i++) {
        if (s.kv[i].used) fprintf(f, "%s:%s=%d\n", s.kv[i].ns, s.kv[i].key, s.kv[i].val);
    }
    fclose(f);
}
#endif

static void api_save_get(const char *key, int *value, int limit)
{
    if (!key || !value) return;
    char ns[16];
    save_namespace(ns);
#ifdef TAT_HOST_BUILD
    for (int i = 0; i < MAX_HOST_KV; i++) {
        if (s.kv[i].used && strcmp(s.kv[i].ns, ns) == 0 && strcmp(s.kv[i].key, key) == 0) {
            if (limit <= 0 || (s.kv[i].val >= 0 && s.kv[i].val < limit)) {
                *value = s.kv[i].val;
                api_log("save load %s/%s=%d", ns, key, *value);
            }
            break;
        }
    }
#else
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 0;
        if (nvs_get_i32(h, key, &v) == ESP_OK) {
            if (limit <= 0 || (v >= 0 && v < limit)) {
                *value = (int)v;
                api_log("save load %s/%s=%d", ns, key, *value);
            }
        }
        nvs_close(h);
    }
#endif
    if (strcmp(key, "best") == 0) s.best_cached = *value;
}

static void api_save_set(const char *key, int value)
{
    if (!key) return;
    char ns[16];
    save_namespace(ns);
    if (strcmp(key, "best") == 0) s.best_cached = value;
    api_log("save set %s/%s=%d", ns, key, value);
#ifdef TAT_HOST_BUILD
    host_preload_kv_set(ns, key, value);
    for (int i = 0; i < MAX_HOST_KV; i++) {
        if (s.kv[i].used && strcmp(s.kv[i].ns, ns) == 0 && strcmp(s.kv[i].key, key) == 0) {
            s.kv[i].val = value;
            host_kv_store();
            if (s_host_save_cb) s_host_save_cb(ns, key, value);
            return;
        }
    }
    for (int i = 0; i < MAX_HOST_KV; i++) {
        if (!s.kv[i].used) {
            s.kv[i].used = true;
            snprintf(s.kv[i].ns, sizeof(s.kv[i].ns), "%s", ns);
            snprintf(s.kv[i].key, sizeof(s.kv[i].key), "%s", key);
            s.kv[i].val = value;
            host_kv_store();
            if (s_host_save_cb) s_host_save_cb(ns, key, value);
            return;
        }
    }
    if (s_host_save_cb) s_host_save_cb(ns, key, value);
#else
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_i32(h, key, (int32_t)value) == ESP_OK) {
            nvs_commit(h);
        }
        nvs_close(h);
    }
#endif
}

/* ---------------------------------------------------------------- assets & misc */

static const void *api_asset(const char *name, size_t *len)
{
    if (!name || !s.game || !s.game->assets || s.game->asset_count <= 0) {
        if (len) *len = 0;
        return NULL;
    }
#ifdef TAT_HOST_BUILD
    if (s_host_game_assets && s_host_game_asset_count > 0) {
        for (int i = 0; i < s_host_game_asset_count; i++) {
            if (s_host_game_assets[i].name && strcmp(s_host_game_assets[i].name, name) == 0) {
                if (len) *len = (size_t)(s_host_game_assets[i].end - s_host_game_assets[i].data);
                return s_host_game_assets[i].data;
            }
        }
    }
    if (s.game->id && strcmp(s.game->id, "maze") == 0) {
        for (int i = 0; i < 2; i++) {
            if (s_host_assets[i].name && strcmp(s_host_assets[i].name, name) == 0) {
                if (len) *len = (size_t)(s_host_assets[i].end - s_host_assets[i].data);
                return s_host_assets[i].data;
            }
        }
    }
#else
    for (int i = 0; i < s.game->asset_count; i++) {
        if (strcmp(s.game->assets[i].name, name) == 0) {
            if (len) *len = (size_t)(s.game->assets[i].end - s.game->assets[i].data);
            return s.game->assets[i].data;
        }
    }
#endif
    if (len) *len = 0;
    return NULL;
}

static bool ensure_polar_tables(void)
{
    if (s.pol_a && s.pol_r) return true;
    const size_t n = (size_t)TAT_SCREEN * (size_t)TAT_SCREEN;
    uint16_t *ang = (uint16_t *)shim_psram_alloc(n * sizeof(uint16_t));
    uint16_t *rad = (uint16_t *)shim_psram_alloc(n * sizeof(uint16_t));
    if (!ang || !rad) {
        shim_psram_free(ang);
        shim_psram_free(rad);
        api_log("polar tables PSRAM alloc failed (%u B)", (unsigned)(2 * n * sizeof(uint16_t)));
        return false;
    }
    const float c = TAT_SCREEN / 2.0f;
    const float two_pi = 2.0f * 3.14159265358979323846f;
    const float k = 65536.0f / two_pi;
    for (int y = 0; y < TAT_SCREEN; y++) {
        const float dy = (float)y + 0.5f - c;
        for (int x = 0; x < TAT_SCREEN; x++) {
            const float dx = (float)x + 0.5f - c;
            float a = atan2f(dy, dx);
            if (a < 0.0f) a += two_pi;
            const size_t i = (size_t)y * TAT_SCREEN + (size_t)x;
            ang[i] = (uint16_t)((int)(a * k) & 0xFFFF);
            rad[i] = (uint16_t)(sqrtf(dx * dx + dy * dy) * 16.0f);
        }
    }
    s.pol_a = ang;
    s.pol_r = rad;
    api_log("polar tables %dx%d ready (%u B PSRAM)", TAT_SCREEN, TAT_SCREEN,
            (unsigned)(2 * n * sizeof(uint16_t)));
    return true;
}

static const uint16_t *api_polar_angles(void) { return ensure_polar_tables() ? s.pol_a : NULL; }
static const uint16_t *api_polar_radii(void)  { return ensure_polar_tables() ? s.pol_r : NULL; }
static int api_text_width(const char *str, int scale, bool bold)
{
    return tat_font5x7_text_width(str, scale, bold);
}
static const uint8_t *api_sheet_pixels(tat_sheet_t *sh) { return sh ? sh->px : NULL; }
static void api_sheet_info(tat_sheet_t *sh, int *w, int *h, int *fw, int *fh)
{
    if (!sh) return;
    if (w)  *w  = sh->w;
    if (h)  *h  = sh->h;
    if (fw) *fw = sh->fw;
    if (fh) *fh = sh->fh;
}

static const tat_api_t s_api = {
    .major = TAT_API_MAJOR,
    .minor = TAT_API_MINOR,
    .rgb = api_rgb,
    .go_home = api_go_home,
    .log = api_log,
    .now_us = api_now_us,
    .random = api_random,
    .input = api_input,
    .gestures = api_gestures,
    .alloc = api_alloc,
    .free = api_free,
    .canvas_create = api_canvas_create,
    .canvas_destroy = api_canvas_destroy,
    .canvas_width = api_canvas_width,
    .canvas_pixels = api_canvas_pixels,
    .canvas_color = api_canvas_color,
    .canvas_reserve = api_canvas_reserve,
    .canvas_set_color = api_canvas_set_color,
    .canvas_clear = api_canvas_clear,
    .canvas_pixel = api_canvas_pixel,
    .canvas_fill_rect = api_canvas_fill_rect,
    .canvas_rect = api_canvas_rect,
    .canvas_line = api_canvas_line,
    .canvas_fill_circle = api_canvas_fill_circle,
    .canvas_text = api_canvas_text,
    .canvas_text_centered = api_canvas_text_centered,
    .sheet_load = api_sheet_load,
    .canvas_sprite = api_canvas_sprite,
    .canvas_sprite_scaled = api_canvas_sprite_scaled,
    .canvas_present = api_canvas_present,
    .canvas_present_rotated = api_canvas_present_rotated,
    .menu_open = api_menu_open,
    .menu_close = api_menu_close,
    .menu_is_open = api_menu_is_open,
    .menu_invalidate = api_menu_invalidate,
    .menu_update = api_menu_update,
    .menu_draw = api_menu_draw,
    .menu_sound_row = api_menu_sound_row,
    .menu_toggle_sound = api_menu_toggle_sound,
    .ui_color = api_ui_color,
    .tone = api_tone,
    .volume = api_volume,
    .save_get = api_save_get,
    .save_set = api_save_set,
    .asset = api_asset,
    .canvas_banner = api_canvas_banner,
    .polar_angles = api_polar_angles,
    .polar_radii = api_polar_radii,
    .text_width = api_text_width,
    .sheet_pixels = api_sheet_pixels,
    .sheet_info = api_sheet_info,
    .canvas_set_palette = api_canvas_set_palette,
};

/* ---------------------------------------------------------------- public shim API */

#ifdef TAT_HOST_BUILD
static char s_host_save_file_cfg[256];
void tat_shim_host_set_save_file(const char *path)
{
    snprintf(s_host_save_file_cfg, sizeof(s_host_save_file_cfg), "%s", path ? path : "");
}
#endif

bool tat_shim_init(const tat_game_t *game, uint16_t *fb368, tat_scale_mode_t mode)
{
    return tat_shim_init_ex(game, fb368, mode, TAT_PRESENT_CIRCLE);
}

bool tat_shim_init_ex(const tat_game_t *game, uint16_t *fb,
                      tat_scale_mode_t mode, tat_present_mode_t present)
{
    if (!game || !fb) return false;
    uint32_t keep_seed = s.rng_seed;
    int64_t keep_time = s.time_override_us;
    memset(&s, 0, sizeof(s));
    s.game = game;
    s.fb = fb;
    s.mode = mode;
    s.present = present;
    s.fb_h = (present == TAT_PRESENT_PORTRAIT) ? TAT_PORTRAIT_PLAYFIELD_H : TAT_PLAYFIELD_PX;
    s.volume = 2;
    s.best_cached = 1;
    s.rng_seed = keep_seed;
    s.time_override_us = keep_time;
#ifdef TAT_HOST_BUILD
    for (int i = 0; i < MAX_HOST_KV; i++) {
        if (s_host_preload_kv[i].used) {
            s.kv[i] = s_host_preload_kv[i];
        }
    }
    if (s_host_save_file_cfg[0]) {
        snprintf(s.save_file, sizeof(s.save_file), "%s", s_host_save_file_cfg);
        host_kv_load();
    }
#endif
    memset(fb, 0, (size_t)TAT_PLAYFIELD_PX * (size_t)s.fb_h * sizeof(uint16_t));

    if (game->magic != TAT_GAME_MAGIC ||
        game->api_major != TAT_API_MAJOR ||
        game->api_minor > TAT_API_MINOR) {
        api_log("tat_game descriptor mismatch");
        return false;
    }
    if (game->begin) game->begin(&s_api);
    s.begun = true;
    if (game->enter) game->enter();
    s.active = true;
    return true;
}

void tat_shim_set_raw_imu_mg(int32_t ax_mg, int32_t ay_mg, int32_t az_mg)
{
    float raw[3] = {ax_mg / 1000.0f, ay_mg / 1000.0f, az_mg / 1000.0f};
    const tat_imu_cal_t *c = &TAT_IMU_CAL_WAVESHARE_S3_18;
    s.input.tilt.ax = raw[c->x_from_axis] * c->x_sign;
    s.input.tilt.ay = raw[c->y_from_axis] * c->y_sign;
    s.input.tilt.az = raw[c->z_from_axis] * c->z_sign;
}

void tat_shim_set_tilt_g(float ax, float ay, float az)
{
    s.input.tilt.ax = ax;
    s.input.tilt.ay = ay;
    s.input.tilt.az = az;
}

void tat_shim_touch_screen(bool down, int32_t screen_x, int32_t screen_y, int64_t now_us)
{
    const int32_t max_y = TAT_PLAYFIELD_Y + s.fb_h;
    if (down && !s.touch_cur_down) {
        /* Reject touches starting in the host HUD bar(s). Portrait mode has no bottom bar. */
        if (screen_y < TAT_PLAYFIELD_Y || screen_y >= max_y) {
            s.hud_ignored++;
            return;
        }
    }
    if (!down && !s.touch_cur_down) {
        if (screen_y < TAT_PLAYFIELD_Y || screen_y >= max_y) {
            return;
        }
    }
    int32_t py = screen_y - TAT_PLAYFIELD_Y;
    if (s.present == TAT_PRESENT_PORTRAIT && s.menu_open) {
        /* Align touch hit-boxes 1:1 with the vertically centered pause menu. */
        py -= menu_y_offset();
        if (py < 0) py = 0;
        if (py >= TAT_PLAYFIELD_PX) py = TAT_PLAYFIELD_PX - 1;
    } else {
        if (py < 0) py = 0;
        if (py >= s.fb_h) py = s.fb_h - 1;
    }
    int32_t px = screen_x;
    if (px < 0) px = 0;
    if (px >= TAT_PLAYFIELD_PX) px = TAT_PLAYFIELD_PX - 1;

    s.touch_cur_down = down;
    s.touch_cur_x = (int32_t)lroundf((float)px * TAT_VIRTUAL_PX / TAT_PLAYFIELD_PX);
    s.touch_cur_y = (int32_t)lroundf((float)py * TAT_VIRTUAL_PX / TAT_PLAYFIELD_PX);
    s.touch_cur_t_us = now_us;
}

void tat_shim_pwr_click(void)
{
    s.pwr_click_pending = true;
}

void tat_shim_set_seed(uint32_t seed)
{
    s.rng_seed = seed;
}

void tat_shim_set_time_us(int64_t now_us)
{
    s.time_override_us = now_us;
}

static void latch_frame_input(void)
{
    bool down = s.touch_cur_down;
    bool pressed = down && !s.touch_prev_down;
    bool released = !down && s.touch_prev_down;
    s.touch_prev_down = down;

    s.input.touch.down = down ? 1 : 0;
    s.input.touch.pressed = pressed ? 1 : 0;
    s.input.touch.released = released ? 1 : 0;
    s.input.touch.x = s.touch_cur_x;
    s.input.touch.y = s.touch_cur_y;

    s.ges.tap = 0;
    s.ges.swipe_left = 0;
    s.ges.swipe_right = 0;
    if (pressed) {
        s.gest_x0 = s.touch_cur_x;
        s.gest_y0 = s.touch_cur_y;
        s.gest_t0_us = s.touch_cur_t_us;
    }
    if (released) {
        int32_t dx = s.touch_cur_x - s.gest_x0;
        int32_t dy = s.touch_cur_y - s.gest_y0;
        s.ges.x = s.gest_x0;
        s.ges.y = s.gest_y0;
        if ((s.touch_cur_t_us - s.gest_t0_us) < 700000 &&
            abs(dx) > 90 && (float)abs(dy) < (float)abs(dx) * 0.6f) {
            s.ges.swipe_left = (dx < 0) ? 1 : 0;
            s.ges.swipe_right = (dx > 0) ? 1 : 0;
        }
        s.ges.tap = (abs(dx) < 25 && abs(dy) < 25) ? 1 : 0;
    }

    s.input.held = 0;
    s.input.pressed = 0;
    s.input.released = 0;
    s.input.clicked = 0;
    s.input.long_press = 0;
    s.input.double_clicked = 0;
    if (s.pwr_click_pending) {
        s.pwr_click_pending = false;
        s.input.pressed = TAT_BTN_B;
        s.input.released = TAT_BTN_B;
        s.input.clicked = TAT_BTN_B;
    }
}

void tat_shim_step(float dt)
{
    if (!s.active || !s.game) return;
    latch_frame_input();
    if (s.game->update) s.game->update(dt);
    if (s.game->draw) s.game->draw();
}

void tat_shim_shutdown(void)
{
    tat_audio_stop();
    if ((!s.begun && !s.active) || !s.game) return;
    if (s.game->leave) s.game->leave();
    if (s.game->unload) s.game->unload();
    for (int i = 0; i < MAX_SHEETS; i++) {
        if (s.sheets[i]) {
            shim_psram_free(s.sheets[i]->px);
            shim_psram_free(s.sheets[i]);
            s.sheets[i] = NULL;
        }
    }
    for (int i = 0; i < MAX_CANVASES; i++) {
        if (s.canvases[i]) {
            shim_psram_free(s.canvases[i]->px);
            shim_psram_free(s.canvases[i]);
            s.canvases[i] = NULL;
        }
    }
    for (int i = 0; i < MAX_ALLOCS; i++) {
        if (s.allocs[i]) {
            shim_psram_free(s.allocs[i]);
            s.allocs[i] = NULL;
        }
    }
    if (s.pol_a) {
        shim_psram_free(s.pol_a);
        s.pol_a = NULL;
    }
    if (s.pol_r) {
        shim_psram_free(s.pol_r);
        s.pol_r = NULL;
    }
    s.last_cv = NULL;
    s.active = false;
    s.begun = false;
    s.menu_open = false;
    s.exit_requested = false;
}

bool tat_shim_exit_requested(void) { return s.exit_requested; }
bool tat_shim_menu_is_open(void)   { return s.menu_open; }
void tat_shim_menu_toggle(void)
{
    bool was_open = s.menu_open;
    s.menu_open = !s.menu_open;
    s.menu_dirty = true;
    if (was_open && s.game && s.game->redraw) s.game->redraw();
}
bool tat_shim_keep_awake(void)     { return (s.active && s.game && s.game->keep_awake) ? s.game->keep_awake() : false; }
int  tat_shim_best(void)           { return s.best_cached; }
uint32_t tat_shim_tone_count(void) { return s.tone_count; }
uint32_t tat_shim_hud_ignored_count(void) { return s.hud_ignored; }
int  tat_shim_canvas_width(void)   { return s.last_cv ? s.last_cv->w : 0; }
int  tat_shim_canvas_height(const tat_canvas_t *c)
{
    const tat_canvas_t *cv = c ? c : s.last_cv;
    return cv ? cv->h : 0;
}
int  tat_shim_fb_height(void)      { return s.fb_h; }
tat_present_mode_t tat_shim_present_mode(void) { return s.present; }
bool tat_shim_polar_ready(void) { return s.pol_a != NULL && s.pol_r != NULL; }
const uint8_t *tat_shim_canvas_pixels(void) { return s.last_cv ? s.last_cv->px : NULL; }
uint16_t tat_shim_canvas_palette_rgb565(uint8_t idx) { return s.last_cv ? s.last_cv->pal[idx] : 0; }
