# CONTEXT.md — SP1 ChowGym identity branch

## What
- Fork branch of `dic101/muse-gadget-sdk` (upstream `facebookincubator/muse-gadget-sdk`),
  `dic101/p1-pindrop`, branched off `dic101/p1-marble-maze-spike` @ `e5a00373cee9`
  (which branches off `dic101/identity-slice-4-p1-athlete-select` @ `707b479f6a01`).
- P1/SP1 Waveshare ESP32-S3-Touch-AMOLED-1.8 firmware: trampoline bounce counting,
  workout overlay, Matty voice, Mini athlete identity, Marble Maze (`puck-lab#18`),
  and Pin Drop (`puck-lab#19`).

## Now (2026-12-25)
- **Pin Drop (`dic101/puck-lab#19`) — built, NOT flashed** (Dave's hardware gate):
  - Vendored `games/pindrop/{pindrop.c,game.json,icon.png}` verbatim from
    `PartiallyFrozen/tilt-a-tron` @ `e859d481604b86eeb40def6be552b4338ed0f21e` (MIT, zero
    local changes to `pindrop.c`; compiled with `-Dtat_game=tat_game_pindrop`).
  - Generalized `#18` `tat_shim` minimally: `tat_shim_init(const tat_game_t *game, ...)`,
    per-game NVS namespaces `tat_maze` / `tat_pindrop` (with read/write logging + host
    disk-backed KV save file), and `redraw()` hook on HUD menu resume so dirty-drawn games
    repaint cleanly. Reuses `#18` Option A (`233x233 -> 368x368`) and
    `TAT_IMU_CAL_WAVESHARE_S3_18`.
  - Games page now shows side-by-side **Marble Maze** and **Pin Drop** buttons (`168x52`
    each) above Snowball; no new pager page or dot change. `muse_input.c`, counting,
    BLE/ChowGym, and voice untouched.
  - ESP-IDF v6.0.3 build: `muse-gadget.bin` `2,560,000 B` (`0x271000`, 39% `ota_0` free),
    sha256 `16735037264a1bd01b51d8288d222ed7d6ad3e87cbccc182160c220e3efcda96`;
    static DIRAM delta **`0 B`** vs `#18` (`181,985 B`), `.ext_ram.bss` `+640 B`.
- **Marble Maze spike (`dic101/puck-lab#18`, `e5a00373`) — built, NOT flashed** (ancestor):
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
- **Echo (`dic101/puck-lab#20`):** branch off `#19`'s landed SHA on `dic101/p1-pindrop`.
- **Dave post-Vermont hardware gate (`#18` + `#19`):** flash `dic101/p1-pindrop`, verify
  both Marble Maze and Pin Drop (tilt axes, rim loss, hole sink, HUD PAUSE/EXIT, save
  persistence across exit/re-enter, BOOT exit & PTT restore, trampoline counting, BLE/ChowGym).
- Dave device gate on ChowGym #104 (`707b479f` / `b318d63d`, currently flashed on P1): picker
  (back keeps chosen athlete) -> PIN (bigger Cancel/Del/0, swipe down back) -> Start (Start;
  swipe down back) -> workout (Pause/Resume/Stop; swipe down ends workout and shows Start for
  the same athlete); Guest; offline queue flush exactly once; 399-jump finished climb PB under
  the selected athlete.
- Puck-lab #17 (follow-up): title cards for Settings/Snowballs and pager dots throughout.
