#!/usr/bin/env bash
# Build Virtual P1 (dic101/puck-lab#22) — Emscripten WASM bundle + shell assets.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
TAT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$SCRIPT_DIR/build"
DIST_DIR="$SCRIPT_DIR/dist"

if ! command -v emcc >/dev/null 2>&1; then
    echo "ERROR: emcc not found. Install with: brew install emscripten" >&2
    exit 1
fi

rm -rf "$BUILD_DIR" "$DIST_DIR"
mkdir -p "$BUILD_DIR" "$DIST_DIR"

echo "=== Emscripten ==="
emcc --version | head -n 1

echo "=== Embedding sprite assets ==="
python3 - "$TAT_DIR/vendor/maze/assets" "$BUILD_DIR/gen_assets.h" <<'PY'
import pathlib, sys
assets_dir = pathlib.Path(sys.argv[1])
out_path = pathlib.Path(sys.argv[2])
lines = ["#pragma once", "#include <stddef.h>", "#include <stdint.h>", ""]
for fname, sym in [("ball.png", "g_asset_ball_png"), ("flag.png", "g_asset_flag_png")]:
    data = (assets_dir / fname).read_bytes()
    hex_bytes = ",".join(f"0x{b:02x}" for b in data)
    lines.append(f"static const uint8_t {sym}[] = {{{hex_bytes}}};")
    lines.append(f"static const size_t {sym}_len = {len(data)};")
    lines.append("")
out_path.write_text("\n".join(lines))
print(f"Wrote {out_path}")
PY

COMMON_FLAGS=(
    -O2 -Wall -Wextra
    -DTAT_HOST_BUILD
    -I"$TAT_DIR/include"
    -I"$TAT_DIR"
    -I"$BUILD_DIR"
)

echo "=== Compiling vendored games (unmodified) ==="
emcc "${COMMON_FLAGS[@]}" -Dtat_game=tat_game_maze \
    -c "$TAT_DIR/vendor/maze/maze.c" -o "$BUILD_DIR/maze.o"
emcc "${COMMON_FLAGS[@]}" -Dtat_game=tat_game_pindrop \
    -c "$TAT_DIR/vendor/pindrop/pindrop.c" -o "$BUILD_DIR/pindrop.o"

echo "=== Compiling shim + WASM host ==="
emcc "${COMMON_FLAGS[@]}" -sUSE_ZLIB=1 \
    -c "$TAT_DIR/tat_shim.c" -o "$BUILD_DIR/tat_shim.o"
emcc "${COMMON_FLAGS[@]}" \
    -c "$TAT_DIR/tat_font5x7.c" -o "$BUILD_DIR/tat_font5x7.o"
emcc "${COMMON_FLAGS[@]}" -sUSE_ZLIB=1 \
    -c "$TAT_DIR/tat_png.c" -o "$BUILD_DIR/tat_png.o"
emcc "${COMMON_FLAGS[@]}" \
    -c "$SCRIPT_DIR/wasm_main.c" -o "$BUILD_DIR/wasm_main.o"

echo "=== Linking WASM bundle ==="
emcc -O2 \
    "$BUILD_DIR/wasm_main.o" \
    "$BUILD_DIR/tat_shim.o" \
    "$BUILD_DIR/tat_font5x7.o" \
    "$BUILD_DIR/tat_png.o" \
    "$BUILD_DIR/maze.o" \
    "$BUILD_DIR/pindrop.o" \
    -sUSE_ZLIB=1 \
    -sALLOW_MEMORY_GROWTH=1 \
    -sMODULARIZE=1 \
    -sEXPORT_NAME=CreateTatModule \
    -sEXPORTED_FUNCTIONS="['_tat_web_init','_tat_web_preload_save','_tat_web_game_count','_tat_web_game_id','_tat_web_game_name','_tat_web_game_accent','_tat_web_game_bg','_tat_web_start','_tat_web_stop','_tat_web_step','_tat_web_set_tilt','_tat_web_touch','_tat_web_pwr_click','_tat_web_menu_toggle','_tat_web_menu_is_open','_tat_web_exit_requested','_tat_web_best','_tat_web_set_seed','_tat_web_fb_ptr','_tat_web_fb_size','_tat_web_canvas_w','_tat_web_tone_count']" \
    -sEXPORTED_RUNTIME_METHODS="['UTF8ToString','HEAPU8','ccall']" \
    -sENVIRONMENT=web \
    -o "$DIST_DIR/tat_wasm.js"

echo "=== Copying shell assets ==="
cp "$SCRIPT_DIR/index.html" "$SCRIPT_DIR/style.css" "$SCRIPT_DIR/app.js" "$DIST_DIR/"
printf 'ok p1-simulator\n' > "$DIST_DIR/health"

echo "=== Bundle sizes ==="
ls -lh "$DIST_DIR"
du -sh "$DIST_DIR"
