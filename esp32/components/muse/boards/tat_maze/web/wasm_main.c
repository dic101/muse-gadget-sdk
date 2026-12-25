/* Emscripten WASM host for Virtual P1 (dic101/puck-lab#22).
 * Runs the real C games (Marble Maze, Pin Drop) through tat_shim.c with
 * zero changes to vendored game sources. Future games (#20 Echo, #21 Sky Jump)
 * join by adding a descriptor entry below and compiling their .c in build.sh. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <emscripten/emscripten.h>

#include "gen_assets.h"
#include "tat_shim.h"

typedef struct {
    const char *id;
    const char *name;
    const char *accent;
    const char *bg;
    const tat_game_t *game;
} tat_web_game_desc_t;

static const tat_web_game_desc_t s_games[] = {
    {"maze",    "MARBLE MAZE", "#deb270", "#282114", &tat_game_maze},
    {"pindrop", "PIN DROP",    "#e43e60", "#2b141a", &tat_game_pindrop},
};
static const int s_game_count = (int)(sizeof(s_games) / sizeof(s_games[0]));

static uint16_t s_fb565[TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX];
static uint8_t  s_fb_rgba[TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX * 4];
static int s_active_idx = -1;
static int s_last_x = 184;
static int s_last_y = 184;

EM_JS(void, js_on_tone, (float f0, float f1, int ms, int wave, float vol, int delay), {
    if (typeof window.__tatOnTone === "function") {
        window.__tatOnTone(f0, f1, ms, wave, vol, delay);
    }
});

EM_JS(void, js_on_save, (const char *ns, const char *key, int val), {
    if (typeof window.__tatOnSave === "function") {
        window.__tatOnSave(UTF8ToString(ns), UTF8ToString(key), val);
    }
});

EM_JS(void, js_load_saves, (void), {
    if (typeof window.__tatGetSavesJson === "function") {
        var json = window.__tatGetSavesJson();
        if (!json) return;
        try {
            var all = JSON.parse(json);
            var names = Object.keys(all);
            for (var i = 0; i < names.length; i++) {
                var ns = names[i];
                var kv = all[ns];
                if (!kv || typeof kv !== "object") continue;
                var keys = Object.keys(kv);
                for (var j = 0; j < keys.length; j++) {
                    var k = keys[j];
                    var v = kv[k] | 0;
                    Module.ccall("tat_web_preload_save", null, ["string", "string", "number"], [ns, k, v]);
                }
            }
        } catch (e) {
            console.warn("tat save preload failed:", e);
        }
    }
});

static void web_tone_cb(const tat_tone_t *t)
{
    if (!t) return;
    js_on_tone(t->f0, t->f1, (int)t->ms, (int)t->wave, t->volume, (int)t->delay_ms);
}

static void web_save_cb(const char *ns, const char *key, int val)
{
    js_on_save(ns, key, val);
}

static void fb565_to_rgba(void)
{
    const int n = TAT_PLAYFIELD_PX * TAT_PLAYFIELD_PX;
    for (int i = 0; i < n; i++) {
        uint16_t p = s_fb565[i];
        uint8_t r = (uint8_t)(((p >> 11) & 31) * 255 / 31);
        uint8_t g = (uint8_t)(((p >> 5) & 63) * 255 / 63);
        uint8_t b = (uint8_t)((p & 31) * 255 / 31);
        int o = i * 4;
        s_fb_rgba[o + 0] = r;
        s_fb_rgba[o + 1] = g;
        s_fb_rgba[o + 2] = b;
        s_fb_rgba[o + 3] = 255;
    }
}

EMSCRIPTEN_KEEPALIVE
void tat_web_preload_save(const char *ns, const char *key, int val)
{
    tat_shim_host_preload_kv(ns, key, val);
}

EMSCRIPTEN_KEEPALIVE
void tat_web_init(void)
{
    tat_shim_host_set_assets(g_asset_ball_png, g_asset_ball_png_len,
                             g_asset_flag_png, g_asset_flag_png_len);
    tat_shim_host_set_tone_cb(web_tone_cb);
    tat_shim_host_set_save_cb(web_save_cb);
    js_load_saves();
}

EMSCRIPTEN_KEEPALIVE
int tat_web_game_count(void) { return s_game_count; }

EMSCRIPTEN_KEEPALIVE
const char *tat_web_game_id(int idx)
{
    return (idx >= 0 && idx < s_game_count) ? s_games[idx].id : "";
}

EMSCRIPTEN_KEEPALIVE
const char *tat_web_game_name(int idx)
{
    return (idx >= 0 && idx < s_game_count) ? s_games[idx].name : "";
}

EMSCRIPTEN_KEEPALIVE
const char *tat_web_game_accent(int idx)
{
    return (idx >= 0 && idx < s_game_count) ? s_games[idx].accent : "#ffffff";
}

EMSCRIPTEN_KEEPALIVE
const char *tat_web_game_bg(int idx)
{
    return (idx >= 0 && idx < s_game_count) ? s_games[idx].bg : "#181820";
}

EMSCRIPTEN_KEEPALIVE
int tat_web_start(int idx)
{
    if (idx < 0 || idx >= s_game_count) return 0;
    if (s_active_idx >= 0) {
        tat_shim_shutdown();
        s_active_idx = -1;
    }
    if (!tat_shim_init(s_games[idx].game, s_fb565, TAT_SCALE_233_TO_368)) {
        return 0;
    }
    s_active_idx = idx;
    tat_shim_set_tilt_g(0.0f, 0.0f, 1.0f);
    tat_shim_step(1.0f / 60.0f);
    fb565_to_rgba();
    return 1;
}

EMSCRIPTEN_KEEPALIVE
void tat_web_stop(void)
{
    if (s_active_idx >= 0) {
        tat_shim_shutdown();
        s_active_idx = -1;
    }
    memset(s_fb565, 0, sizeof(s_fb565));
    memset(s_fb_rgba, 0, sizeof(s_fb_rgba));
}

EMSCRIPTEN_KEEPALIVE
void tat_web_step(float dt)
{
    if (s_active_idx < 0) return;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.05f) dt = 0.05f;
    tat_shim_step(dt);
    fb565_to_rgba();
}

EMSCRIPTEN_KEEPALIVE
void tat_web_set_tilt(float ax, float ay, float az)
{
    tat_shim_set_tilt_g(ax, ay, az);
}

EMSCRIPTEN_KEEPALIVE
void tat_web_touch(int down, int x, int y, double now_ms)
{
    s_last_x = x;
    s_last_y = y;
    tat_shim_touch_screen(down != 0, x, y, (int64_t)(now_ms * 1000.0));
}

EMSCRIPTEN_KEEPALIVE
void tat_web_pwr_click(void) { tat_shim_pwr_click(); }

EMSCRIPTEN_KEEPALIVE
void tat_web_menu_toggle(void) { tat_shim_menu_toggle(); }

EMSCRIPTEN_KEEPALIVE
int tat_web_menu_is_open(void) { return tat_shim_menu_is_open() ? 1 : 0; }

EMSCRIPTEN_KEEPALIVE
int tat_web_exit_requested(void) { return tat_shim_exit_requested() ? 1 : 0; }

EMSCRIPTEN_KEEPALIVE
int tat_web_best(void) { return tat_shim_best(); }

EMSCRIPTEN_KEEPALIVE
void tat_web_set_seed(uint32_t seed) { tat_shim_set_seed(seed); }

EMSCRIPTEN_KEEPALIVE
uint32_t tat_web_fb_ptr(void) { return (uint32_t)(uintptr_t)s_fb_rgba; }

EMSCRIPTEN_KEEPALIVE
int tat_web_fb_size(void) { return (int)sizeof(s_fb_rgba); }

EMSCRIPTEN_KEEPALIVE
int tat_web_canvas_w(void) { return tat_shim_canvas_width(); }

EMSCRIPTEN_KEEPALIVE
uint32_t tat_web_tone_count(void) { return tat_shim_tone_count(); }

EMSCRIPTEN_KEEPALIVE
void tat_web_debug_last_touch(void) { (void)s_last_x; (void)s_last_y; }
