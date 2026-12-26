# Tilt-a-tron Marble Maze Vendoring Provenance

- **Upstream repo:** https://github.com/PartiallyFrozen/tilt-a-tron (MIT License)
- **Pinned commit:** `e859d481604b86eeb40def6be552b4338ed0f21e`
- **Vendored date:** 2026-12-25 (`dic101/puck-lab#18`)
- **Copyright:** Copyright (c) 2026 PartiallyFrozen (see `../LICENSE`)

## Files vendored verbatim
- `LICENSE` <- `LICENSE`
- `include/tat/tat_api.h` <- `components/tat_api/include/tat/tat_api.h`
- `vendor/maze/game.json` <- `games/maze/game.json`
- `vendor/maze/icon.png` <- `games/maze/icon.png` (210x210 RGBA PNG, kept for provenance; not embedded)
- `vendor/maze/assets/ball.png` <- `games/maze/assets/ball.png` (16x16 RGBA PNG, embedded)
- `vendor/maze/assets/flag.png` <- `games/maze/assets/flag.png` (12x12 RGBA PNG, embedded)

## Local modifications
- `vendor/maze/maze.c` <- `games/maze/maze.c`:
  - **One change only** in `begin_play()`: captures `g.tilt_nx = in->tilt.ax; g.tilt_ny = in->tilt.ay;` from `T->input()` on tap-to-start, per `dic101/puck-lab#18` and Amendment #3 ("tap sets neutral pose"). The pause menu's `LEVEL` row still toggles between `CUSTOM` and `FLAT`. Every other line matches upstream `e859d481`.

## Pin Drop (`dic101/puck-lab#19`, added 2026-12-25)
- Vendored verbatim from `PartiallyFrozen/tilt-a-tron` @ `e859d481604b86eeb40def6be552b4338ed0f21e` (MIT, Copyright (c) 2026 PartiallyFrozen):
  - `vendor/pindrop/pindrop.c` <- `games/pindrop/pindrop.c` (25,845 B — **zero local modifications**; compiled with `-Dtat_game=tat_game_pindrop`)
  - `vendor/pindrop/game.json` <- `games/pindrop/game.json` (166 B)
  - `vendor/pindrop/icon.png` <- `games/pindrop/icon.png` (1,378 B, kept for provenance; not embedded)
  - No assets folder upstream.

## Echo (`dic101/puck-lab#20`, added 2026-12-25)
- Vendored verbatim from `PartiallyFrozen/tilt-a-tron` @ `e859d481604b86eeb40def6be552b4338ed0f21e` (MIT, Copyright (c) 2026 PartiallyFrozen):
  - `vendor/echo/echo.c` <- `games/echo/echo.c` (17,255 B — **zero local modifications**; compiled with `-Dtat_game=tat_game_echo`)
  - `vendor/echo/game.json` <- `games/echo/game.json` (160 B)
  - `vendor/echo/icon.png` <- `games/echo/icon.png` (1,491 B, kept for provenance; not embedded)
  - No assets folder upstream.

## Sky Jump (`dic101/puck-lab#21`, added 2026-12-25)
- Vendored from `PartiallyFrozen/tilt-a-tron` @ `e859d481604b86eeb40def6be552b4338ed0f21e` (MIT, Copyright (c) 2026 PartiallyFrozen):
  - `vendor/jump/game.json` <- `games/jump/game.json` (164 B, verbatim)
  - `vendor/jump/icon.png` <- `games/jump/icon.png` (1,870 B, kept for provenance; not embedded)
  - `vendor/jump/assets/clouds.png` (169 B, 40x8 RGBA, embedded)
  - `vendor/jump/assets/hopper.png` (455 B, 60x22 RGBA, embedded)
  - `vendor/jump/assets/ledges.png` (335 B, 90x7 RGBA, embedded)
  - `vendor/jump/assets/monster.png` (343 B, 36x16 RGBA, embedded)
  - `vendor/jump/assets/shot.png` (92 B, 4x4 RGBA, embedded)
  - `vendor/jump/assets/spring.png` (130 B, 12x7 RGBA, embedded)
- Local modifications in `vendor/jump/jump.c` (compiled with `-Dtat_game=tat_game_jump -Dtat_assets=tat_assets_jump`; base 27,678 B; **physics, ledge behavior, gap formula, and difficulty ramp untouched**; every edit cites `dic101/puck-lab#21 geometry ruling`):
  1. Extern declaration `tat_shim_canvas_height(const tat_canvas_t *c)` (keeps vendored `tat_api.h` untouched).
  2. `jump_begin()`: `g.H = ch > 0 ? ch : g.W;` (173 in portrait mode, 156 in circle mode).
  3. `new_game()`: `g.cam = -29.0f;` (keeps ground 29 canvas px above bottom edge: y=127 on 156, y=144 on 173).
  4. `step()`: `player_line = (g.H > g.W) ? (g.H * PLAYER_LINE) / 156 : PLAYER_LINE;` (preserves ~51% vertical camera anchor: 88 on 173, 79 on 156).
  5. `draw_hud()`: when `g.H > g.W`, stacks score (`y=8`) and `BEST` (`y=18`) at top with no bottom dead bar; keeps upstream `y=11`/`142` in circle mode.
  6. `banner()`: vertically centers banner at `g.H / 2 - 10` when `g.H > g.W`; keeps `68` in circle mode.
- Dual-presentation shim update (`tat_shim.{h,c}`, `sp1_maze.{h,c}`): adds `TAT_PRESENT_CIRCLE` (368x368 circular mask + top/bottom 40px HUD) and `TAT_PRESENT_PORTRAIT` (368x408 unmasked + top 40px HUD only, no bottom dead bar) plus multi-game `tat_assets_jump[6]`. Earlier games remain on `TAT_PRESENT_CIRCLE` unchanged.

## Breakout (`dic101/puck-lab#25`, added 2026-12-25)
- Vendored verbatim from `PartiallyFrozen/tilt-a-tron` @ `e859d481604b86eeb40def6be552b4338ed0f21e` (MIT, Copyright (c) 2026 PartiallyFrozen):
  - `vendor/breakout/breakout.c` <- `games/breakout/breakout.c` (43,016 B — **zero local modifications**; compiled with `-Dtat_game=tat_game_breakout`)
  - `vendor/breakout/game.json` <- `games/breakout/game.json` (168 B)
  - `vendor/breakout/icon.png` <- `games/breakout/icon.png` (2,392 B, kept for provenance; not embedded)
  - No assets folder upstream.
- Shim addition (`tat_shim.{h,c}`): lazily allocates `466x466` polar angle/radius tables (`868,624 B` total in PSRAM) matching upstream `components/engine/polar.cpp`, returned via `api_polar_angles()` / `api_polar_radii()`, freed on `tat_shim_shutdown()`. Static `breakout.c` state is placed in `.ext_ram.bss` via `linker.lf`.

## P1 Hardware Conventions (verified on device 2026-12-25)
- **IMU -> screen mapping** (single source of truth `TAT_IMU_CAL_WAVESHARE_S3_18` in
  `tat_shim.c`; **all future P1 games/features must follow this**):
  - `screen +x (right) = -imu.y` (tilt left -> west, tilt right -> east)
  - `screen +y (down)  = +imu.x` (tilt back -> north, tilt toward user -> south)
  - `screen +z         = +imu.z`
  - Snowball (`muse_ui.c` `sp1_tick()`) matches this mapping (`gx = -a.y`, `gy = +a.x`).
- **LVGL task stack is 8 KB** (`ESP_LV_ADAPTER_DEFAULT_STACK_SIZE`): `tat_png.c` allocates
  `tinfl_decompressor` (~11 KB) and `PLTE`/`tRNS` (1 KB) in PSRAM rather than on the stack,
  avoiding the stack overflow caught on first P1 boot when Marble Maze loaded PNG sheets.

## Porting layer (written for P1 / Muse Gadget SDK)
- `tat_font5x7.c` — classic 5x7 ASCII bitmap font matching upstream `font5x7.cpp`.
- `tat_png.h` / `tat_png.c` — minimal 8-bit PNG decoder (ESP32 ROM `miniz.h` on target; `-lz` on host).
- `tat_shim.h` / `tat_shim.c` — minimal `tat_api_t` shim (canvas/sprites, circular 368x368 letterbox presenter, virtual 466x466 touch inverse-map + gestures, pause menu, NVS `tat_<id>` saves, single named IMU calibration constant, ES8311 tone playback via `tat_audio`).
- `tat_audio.h` / `tat_audio.c` — polyphonic square/triangle/noise synth (`#20` Option A): runs on a PSRAM-stack task writing 20 ms chunks through mutex-guarded `muse_audio_write_chained()`, yielding immediately when Muse voice leaves IDLE or rests the codecs. Zero changes to `muse_voice.c`.
- `../sp1_maze.h` / `../sp1_maze.c` — LVGL overlay, top/bottom 40px HUD bars, ~60 Hz timer, and button/sleep coordination.
