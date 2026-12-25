# HANDOFF.md — P1 Marble Maze spike (puck-lab#18)

- Date: 2026-12-25 EST.
- Driver / seat: Dave (driver, post-Vermont hardware gate) / AGY (build seat, Gemini Neon High).
- Issue: **dic101/puck-lab#18** (with pre-launch Amendment comment).
- Base: `dic101/identity-slice-4-p1-athlete-select` @ `707b479f6a01cb320fedca3d6315f55f320a29d0`.
- Branch: `dic101/p1-marble-maze-spike`.
- Deploy state: **built, NOT flashed** (`/dev/cu.usbmodem101` left untouched).

## What changed
- Vendored `PartiallyFrozen/tilt-a-tron` @ `e859d481604b86eeb40def6be552b4338ed0f21e` (MIT) into
  `esp32/components/muse/boards/tat_maze/`:
  - `LICENSE`, `PROVENANCE.md`, `include/tat/tat_api.h`
  - `vendor/maze/maze.c` (only 1 local change: `begin_play()` captures neutral pose on tap),
    `game.json`, `icon.png`, `assets/ball.png`, `assets/flag.png`.
- Added pure-C shim + host test suite:
  - `tat_font5x7.c`, `tat_png.{h,c}` (ROM `miniz.h` on ESP32, `-lz` on host),
    `tat_shim.{h,c}` (Option A `233@1.58x` + Option B `184@2x`, circular 368x368 mask,
    466-space touch inverse-map + gestures, pause menu, NVS namespace `tat_maze`, single IMU
    cal constant `TAT_IMU_CAL_WAVESHARE_S3_18`, `api_tone()` stubbed).
  - `host_test/host_main.c`, `host_test/run_host_test.sh`.
- Added LVGL overlay `esp32/components/muse/boards/sp1_maze.{h,c}` (40px top/bottom HUD bars,
  368x368 PSRAM RGB565 playfield, ~60 Hz timer, press-locked PAUSE/EXIT).
- Guarded `#if CONFIG_MUSE_BOARD_WAVESHARE_S3_18` hooks in `muse_ui.{h,c}`, `muse_input.c`,
  `CMakeLists.txt`, and `linker.lf` (`+98 / -3` across 5 shared files; zero changes to
  counting, BLE/ChowGym, or voice files).

## Verified
- **Host test (`run_host_test.sh`, seed `42`):** all checks passed:
  - HUD bar touch ignored (`count=1`, stayed READY).
  - Tap-to-start captured neutral pose `(0.15, -0.10)g` -> `0 px` drift over 30 frames.
  - Tilt steering moved ball (`right=250, down=422, left=420` px diff).
  - Swipe-left opened pause menu, PWR click closed it, HOME set `exit_requested`.
  - Deterministic BFS goal clear (`197` waypoints -> `CLEARED`, `best=2`, `tones=143`).
  - Deterministic BFS hole drop (`47` waypoints -> `FALLING`, `tones=43`, `keep_awake=0`).
  - Frame-time bench (600 frames Option A): `mean=53.4 us`, `p99=104.0 us` (budget `16667 us`).
  - Exact `368x448` PNG screenshots visually inspected; Option A (`233@1.58x`) chosen over
    Option B (`184@2x`), which clipped outer walls/start ring and cut off `BEST 1`.
- **ESP-IDF v6.0.3 build (`build-muse-waveshare-s3-18`):** exit 0 (not flashed).
  - `muse-gadget.bin`: `2,560,000 B` (`0x271000`), sha256
    `aa5a7b89120feec7adf9f08bb1e6efea103c5346a22c80ff4f51fb93c42384c2`,
    `1,634,304 B` (`39%`) free in `ota_0` (`4,194,304 B`).
  - Static DIRAM: `181,969 -> 181,985 B` (`+16 B`); `.ext_ram.bss` (PSRAM): `45,292 -> 56,164 B`
    (`+10,872 B`). Dynamic PSRAM while game open: ~`380,400 B` (`0 B` at boot/idle).

## Open / Next
- **Dave post-Vermont hardware gate:** flash `dic101/p1-marble-maze-spike` and run the
  checklist in `dic101/puck-lab#18` (tilt axes, neutral pose, HUD PAUSE/EXIT, BOOT exit,
  PTT restore, trampoline counting, BLE/ChowGym sync).

## Session stats
- Model / effort: Gemini Neon (High).
- Wall clock: 2026-12-25 ~16:33–16:50 EST.
