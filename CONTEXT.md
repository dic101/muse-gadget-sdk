# CONTEXT.md — SP1 ChowGym identity branch

## What
- Fork branch of `dic101/muse-gadget-sdk` (upstream `facebookincubator/muse-gadget-sdk`),
  `dic101/p1-pindrop`, branched off `dic101/p1-marble-maze-spike` @ `e5a00373cee9`
  (which branches off `dic101/identity-slice-4-p1-athlete-select` @ `707b479f6a01`).
- P1/SP1 Waveshare ESP32-S3-Touch-AMOLED-1.8 firmware: trampoline bounce counting,
  workout overlay, Matty voice, Mini athlete identity, Marble Maze (`puck-lab#18`),
  and Pin Drop (`puck-lab#19`).

## Now (2026-12-25)
- **P1 flashed live with `dic101/p1-pindrop`** (includes Marble Maze `#18` + Pin Drop `#19`
  + live hardware fixes; `muse-gadget.bin` `2,560,000 B` / `0x271000`, sha256
  `67cd92d809b3bc46c9002be11ec6fedb64dd146e78a39fbdbc2cbfc033e52b6c`):
  - **Standard P1 IMU -> screen mapping (verified on hardware 2026-12-25; match across ALL
    games):** `screen +x (right) = -imu.y`, `screen +y (down) = +imu.x`, `screen +z = +imu.z`
    (tilt back -> north, toward user -> south, left -> west, right -> east). Single source of
    truth: `TAT_IMU_CAL_WAVESHARE_S3_18` in `boards/tat_maze/tat_shim.c`; Snowball in
    `muse_ui.c` updated to match.
  - **PNG stack-overflow fix (`tat_png.c`):** `ESP_LV_ADAPTER_DEFAULT_STACK_SIZE` is 8 KB;
    switched from ROM `tinfl_decompress_mem_to_mem()` (~11 KB stack) to PSRAM-allocated
    `tinfl_decompressor` + `PLTE`/`tRNS` struct (freed immediately after decode).
  - **Pin Drop (`dic101/puck-lab#19`):** vendored `games/pindrop/{pindrop.c,game.json,icon.png}`
    verbatim from `PartiallyFrozen/tilt-a-tron` @ `e859d481604b86eeb40def6be552b4338ed0f21e`
    (MIT, zero local changes to `pindrop.c`). Generalized `#18` shim: multi-game descriptor
    init, per-game NVS `tat_maze` / `tat_pindrop`, `redraw()` on HUD menu resume.
  - Games page: side-by-side **Marble Maze** and **Pin Drop** (`168x52` each) above Snowball;
    4 page dots unchanged. Static DIRAM: `181,985 B` (`0 B` vs `#18`, `+16 B` vs `707b479f`).
  - Zero edits to `muse_input.c` (vs `#18`), counting, BLE/ChowGym, or voice.
- **Marble Maze spike (`dic101/puck-lab#18`, `e5a00373`)** (ancestor):
  - Vendored `games/maze/` + `tat_api.h` from `PartiallyFrozen/tilt-a-tron` @
    `e859d481604b86eeb40def6be552b4338ed0f21e` (MIT license preserved; `PROVENANCE.md` added).
    Single commented local change in `maze.c` `begin_play()` captures neutral tilt pose on
    tap-to-start (Amendment #3).
  - Minimal pure-C `tat_api` shim (`esp32/components/muse/boards/tat_maze/`): `233x233` canvas
    scaled `368/233` (~1.58x) into a `368x368` circular playfield (`y=40..407`) between 40px
    top/bottom HUD bars; ROM `miniz.h` PNG decoder; virtual 466-space touch inverse-mapping &
    gestures; upstream pause menu layout; isolated NVS namespace `tat_maze`; single named IMU
    calibration constant `TAT_IMU_CAL_WAVESHARE_S3_18`; `api_tone()` stubbed (protects
    ES8311/Muse voice arbitration).
  - Entry from existing Games page top-right button ("Marble Maze") next to Snowball; no new
    pager page or dot count change. Pager swipes disabled in game; BOOT exits (no PTT while
    playing, restored on exit); PWR click = secondary action (closes pause menu), PWR hold
    unchanged; rolling ball keeps screen awake.
  - Static buffers (`maze`, `tat_shim`, `sp1_maze`) placed in `.ext_ram.bss` (PSRAM) via
    `linker.lf` under `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY = y`. Internal static DRAM delta:
    **+16 B** (`181,969 -> 181,985 B`). Zero edits to counting, BLE/ChowGym, or voice paths.
  - Built with ESP-IDF v6.0.3: `muse-gadget.bin` `2,560,000 B` (`0x271000`, 39% / `1,634,304 B`
    free in 4 MiB `ota_0`), sha256 `aa5a7b89120feec7adf9f08bb1e6efea103c5346a22c80ff4f51fb93c42384c2`.
  - Prior P1 flashed firmware remains `707b479f` (sha256 `b318d63d...`, ChowGym #104):
  - **Home pager:** games <- ChowGym card - home -> Settings (4 page dots). ChowGym title
    card shows the **ChowGym app icon** (`chowgym_icon.c`, 60x60) and "Trampoline - Atlanta
    Skyline"; big "Tap to open" card opens the picker.
  - **Swipe down = back:** picker -> home (cancels the flow), PIN -> picker, Start -> picker;
    on the workout overlay swipe down **ends the workout and returns to the Start screen
    for the same athlete**. Hints "swipe down: back" on picker, PIN and Start.
  - **Picker:** no Cancel button; swipe left/right **wraps around** and slides/fades the new
    athlete name; tap chooses; swipe down goes back to home. Reopening via back from Start
    or PIN **keeps the athlete just chosen** (`pending`/`pin` id); only a fresh open uses
    the last started selection. Coachmark `< n of total > - PIN/no PIN - Mini online/offline`;
    workout line "Workout: Atlanta Skyline - 399 jumps". Athlete name centered.
  - **PIN keypad:** tap keys, auto-verify at 4 digits; wrong PIN shows error and starts no
    session. `Cancel` key or swipe down returns to the picker (Cancel keeps the chosen
    athlete). Keys press-locked; digits compact (112x44, rows y 102/150/198), bottom row
    **Cancel / 0 / Del bigger (132x72 / 76x72 / 132x72, y 246..318, ext click 4)** for
    real-finger taps.
  - **Start screen:** "Course: Atlanta Skyline", "399 jumps to finish - free jump",
    "Ready to jump?", centered athlete name, **Start** (240x76, y 220..296). **Change athlete
    button removed** (swipe down is back to the picker).
  - **Workout overlay:** visible **Pause/Resume** and **Stop** buttons (150x56, y 230..286,
    press-locked, 80 px drift); swipe down ends the workout and shows the Start screen for
    the same athlete, swipe up/tap pauses/resumes; course line; big centered count (3x).
  - **Bottom-band note:** controls below ~y 300 seemed dead with real fingers, but Cancel/Del
    did work at y 268 — the real problem was a small hitbox. All buttons stay above y≈318;
    Cancel/Del/0 are enlarged.
  - **UI updates:** touch-driven screen changes render at once on the LVGL task
    (`overlay_now()`); worker posts retry within 10 ms if the `muse_ui_run_in_lvgl` mailbox
    is busy, and the posted callback redraws from live flow/status.
  - **Touch diagnostics (temporary):** logs `sp1: button press at x,y`,
    `sp1: touch down at x,y flow=N` / `gesture: ...`, and `sp1: pin key K at x,y (len N)`
    so Dave's gate shows where a real finger press lands.
  - Finished kept sessions queue in NVS (`sp1`/`pending`) with an idempotent UUID and post
    to Mini `:3335` on reconnect / every ~5 s while pending; 4xx drops, 5xx keeps. Session
    maps to `atlanta-skyline` (399 jumps): `finished` at >=399 derives the athlete PB,
    shorter is `dnf`. Guest uses a stable local UUID profile.
  - **ChowGym #111 fixed** (`417e347c`): P1 clock set from the Mini HTTP `Date` header.
  - **ChowGym #112 fixed** (`a8ddd2ae`): press-lock, swipes, centering, wrap/animation,
    course labels, ChowGym icon.

## Next
- **Echo (`dic101/puck-lab#20`):** branch off this branch's latest landed SHA (`dic101/p1-pindrop`);
  inherits `TAT_IMU_CAL_WAVESHARE_S3_18` (`+x = -imu.y`, `+y = +imu.x`) and PSRAM-safe `tat_png.c`.
- **Dave gate finish (`#18` + `#19`):** confirm Marble Maze, Pin Drop, and Snowball tilt directions,
  BOOT exit + PTT restore, save persistence, and ChowGym counting/sync on flashed `67cd92d8`.
- Dave device gate on ChowGym #104 (`707b479f` / `b318d63d`, currently flashed on P1): picker
  (back keeps chosen athlete) -> PIN (bigger Cancel/Del/0, swipe down back) -> Start (Start;
  swipe down back) -> workout (Pause/Resume/Stop; swipe down ends workout and shows Start for
  the same athlete); Guest; offline queue flush exactly once; 399-jump finished climb PB under
  the selected athlete.
- Puck-lab #17 (follow-up): title cards for Settings/Snowballs and pager dots throughout.
