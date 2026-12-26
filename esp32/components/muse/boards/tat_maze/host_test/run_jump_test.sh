#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
OUT_DIR="${1:-$SCRIPT_DIR/out_jump}"
mkdir -p "$OUT_DIR"

# Compile vendored jump.c separately so -Dtat_assets=tat_assets_jump does not collide
# with tat_shim.c's tat_assets[] (for maze.c).
cc -O2 -Wall -Wextra -DTAT_HOST_BUILD -Dtat_game=tat_game_jump -Dtat_assets=tat_assets_jump \
    -I"$SCRIPT_DIR/../include" -I"$SCRIPT_DIR/.." \
    -c "$SCRIPT_DIR/../vendor/jump/jump.c" -o "$OUT_DIR/jump.o"

cc -O2 -Wall -Wextra -DTAT_HOST_BUILD \
    -I"$SCRIPT_DIR/../include" -I"$SCRIPT_DIR/.." \
    "$SCRIPT_DIR/jump_host_main.c" \
    "$SCRIPT_DIR/../tat_shim.c" \
    "$SCRIPT_DIR/../tat_audio.c" \
    "$SCRIPT_DIR/../tat_font5x7.c" \
    "$SCRIPT_DIR/../tat_png.c" \
    "$OUT_DIR/jump.o" \
    -lm -lz -o "$OUT_DIR/tat_jump_host"

SAVE_FILE="$OUT_DIR/jump_save.kv"
LOG_OUT="$OUT_DIR/run.log"
"$OUT_DIR/tat_jump_host" --out "$OUT_DIR" --assets "$SCRIPT_DIR/../vendor/jump/assets" --save-file "$SAVE_FILE" | tee "$LOG_OUT"
BEST="$(sed -n 's/.*ALL SKY JUMP HOST TESTS PASS (best=\([0-9]*\) M).*/\1/p' "$LOG_OUT")"
test -n "$BEST"
"$OUT_DIR/tat_jump_host" --out "$OUT_DIR" --assets "$SCRIPT_DIR/../vendor/jump/assets" --save-file "$SAVE_FILE" --verify-saved --expect-best "$BEST"
cat "$SAVE_FILE"
