#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
OUT_DIR="${1:-$SCRIPT_DIR/out}"
SEED="${2:-42}"
mkdir -p "$OUT_DIR"
cc -O2 -Wall -Wextra -DTAT_HOST_BUILD -Dtat_game=tat_game_maze \
    -I"$SCRIPT_DIR/../include" -I"$SCRIPT_DIR/.." \
    "$SCRIPT_DIR/host_main.c" \
    "$SCRIPT_DIR/../tat_shim.c" \
    "$SCRIPT_DIR/../tat_audio.c" \
    "$SCRIPT_DIR/../tat_font5x7.c" \
    "$SCRIPT_DIR/../tat_png.c" \
    "$SCRIPT_DIR/../vendor/maze/maze.c" \
    -lm -lz -o "$OUT_DIR/tat_maze_host"
"$OUT_DIR/tat_maze_host" --seed "$SEED" --out "$OUT_DIR" --assets "$SCRIPT_DIR/../vendor/maze/assets"
