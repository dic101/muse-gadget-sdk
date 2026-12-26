#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
OUT_DIR="${1:-$SCRIPT_DIR/out_breakout}"
mkdir -p "$OUT_DIR"

cc -O2 -Wall -Wextra -DTAT_HOST_BUILD -Dtat_game=tat_game_breakout \
    -I"$SCRIPT_DIR/../include" -I"$SCRIPT_DIR/.." \
    "$SCRIPT_DIR/breakout_host_main.c" \
    "$SCRIPT_DIR/../tat_shim.c" \
    "$SCRIPT_DIR/../tat_audio.c" \
    "$SCRIPT_DIR/../tat_font5x7.c" \
    "$SCRIPT_DIR/../tat_png.c" \
    "$SCRIPT_DIR/../vendor/breakout/breakout.c" \
    -lm -lz -o "$OUT_DIR/tat_breakout_host"

SAVE_FILE="$OUT_DIR/breakout_save.kv"
"$OUT_DIR/tat_breakout_host" --out "$OUT_DIR" --save-file "$SAVE_FILE"
"$OUT_DIR/tat_breakout_host" --out "$OUT_DIR" --save-file "$SAVE_FILE" --verify-saved
cat "$SAVE_FILE"
