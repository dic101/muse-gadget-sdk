# HANDOFF.md — P1 live flash fixes & IMU convention (#18/#19)

- Date: 2026-12-25 EST.
- Driver / seat: Dave (driver, live hardware test) / AGY (build seat, Gemini Neon High).
- Issues: **dic101/puck-lab#18** & **#19** (successor `#20` Echo).
- Branch: `dic101/p1-pindrop` (from `02d7b197`).
- Deploy state: **flashed to P1** (`/dev/cu.usbmodem101`, MAC `44:bd:8d:78:b2:9c`),
  `muse-gadget.bin` `0x271000`, sha256
  `67cd92d809b3bc46c9002be11ec6fedb64dd146e78a39fbdbc2cbfc033e52b6c`.

## What changed (from `02d7b197`)
- `esp32/components/muse/boards/tat_maze/tat_png.c`: fixed Marble Maze startup crash —
  ESP32-S3 ROM `tinfl_decompress_mem_to_mem()` allocates `tinfl_decompressor` (~11 KB) on
  the 8 KB LVGL task stack (`ESP_LV_ADAPTER_DEFAULT_STACK_SIZE`). Switched to
  `tinfl_decompress()` with `tinfl_decompressor` and the 1 KB `PLTE`/`tRNS` struct allocated
  in PSRAM and freed immediately after decode.
- `esp32/components/muse/boards/tat_maze/tat_shim.{h,c}`: flipped `.y_sign` from `-1` to `1`
  in `TAT_IMU_CAL_WAVESHARE_S3_18` per Dave's 2026-12-25 hardware test:
  - `screen +x (right) = -imu.y` (left -> west, right -> east)
  - `screen +y (down)  = +imu.x` (tilt back -> north, toward user -> south)
  - `screen +z         = +imu.z`
- `esp32/components/muse/muse_ui.c`: updated Snowball (`sp1_tick()`) from `gy = -a.x` to
  `gy = +a.x` so **all** P1 games share the exact same orientation.
- `boards/tat_maze/PROVENANCE.md`, `CONTEXT.md`, and `HANDOFF.md` updated to codify this
  convention for all future P1 games/features.

## Verified
- Host tests (`run_host_test.sh`, `run_pindrop_test.sh`) passed after `tat_png.c` fix.
- ESP-IDF v6.0.3 rebuild exit 0; static DIRAM unchanged (`181,985 B`), `.text` `-640 B` vs
  `02d7b197`, `39%` `ota_0` free.
- Flashed via `tools/muse/board.sh flash s3-18 /dev/cu.usbmodem101`: `Hash of data verified.`,
  `booted: link.main ... starting (power-on)`. (Initial flash boot log confirmed `OTA image
  validated`, `link.register acked`, `connected to VM`, `hb int=22K/8K dma=19K/8K psram=3333K`.)
- Rollback backup of prior `707b479f` `ota_0` saved locally (`sha256 b318d63d...`).

## Open / Next
- Dave finishes confirming Marble Maze, Pin Drop, and Snowball on `67cd92d8` (incl. BOOT/PTT
  restore, save persistence, ChowGym counting/sync).
- `#20` Echo bases on this commit's SHA on `dic101/p1-pindrop`.

## Session stats
- Model / effort: Gemini Neon (High).
- Wall clock: 2026-12-25 ~18:07–18:35 EST.
