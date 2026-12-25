# HANDOFF.md — P1 Pin Drop (puck-lab#19)

- Date: 2026-12-25 EST.
- Driver / seat: Dave (driver, post-Vermont hardware gate) / AGY (build seat, Gemini Neon High).
- Issue: **dic101/puck-lab#19** (blocked-by `#18`, successor `#20` Echo).
- Base: `dic101/p1-marble-maze-spike` @ `e5a00373cee92b8094332a94b2b0c35a2a88fde0`.
- Branch: `dic101/p1-pindrop`.
- Deploy state: **built, NOT flashed** (`/dev/cu.usbmodem101` left untouched).

## What changed
- Vendored `games/pindrop/{pindrop.c,game.json,icon.png}` verbatim from
  `PartiallyFrozen/tilt-a-tron` @ `e859d481604b86eeb40def6be552b4338ed0f21e` (MIT) into
  `esp32/components/muse/boards/tat_maze/vendor/pindrop/`. `pindrop.c` matches upstream
  byte-for-byte (compiled with `-Dtat_game=tat_game_pindrop`); `PROVENANCE.md` updated.
- Generalized `#18` shim minimally (`tat_shim.{h,c}`, `sp1_maze.{h,c}`):
  - `tat_shim_init(const tat_game_t *game, ...)` supports multiple games via descriptor.
  - Per-game NVS namespaces `tat_<id>` (`tat_maze` / `tat_pindrop`) with save load/set logging
    and host disk-backed KV file persistence (`tat_shim_host_set_save_file`).
  - `redraw()` hook called when closing the pause menu via HUD toggle or `api_menu_close()`.
  - `sp1_pindrop_open()` added; top HUD bar uses `game->name` + accent RGB.
- Games page (`muse_ui.c`): side-by-side `Marble Maze` and `Pin Drop` buttons (`168x52` each)
  above Snowball (`y>=94+r`); no new pager page or dot count change.
- `CMakeLists.txt` + `linker.lf`: compiles `pindrop.c` and places its `.bss` in `.ext_ram.bss`.
- Zero edits to `muse_input.c`, counting, BLE/ChowGym, or voice files.
- Added `host_test/pindrop_host_main.c` + `run_pindrop_test.sh`; updated #18 host test to pass
  `&tat_game_maze`.

## Verified
- **Pin Drop host test (`run_pindrop_test.sh`):** exit 0:
  - HUD bar touch ignored (`count=1`, stayed READY).
  - Scripted tilt dropped ball through pins into hole at frame 84 (`IN!`, `best=2`, `bounces=0`).
  - Swipe-left menu, PWR close, and HUD toggle `redraw()` repaint verified.
  - Rim loss (`HIT THE EDGE`, `2 BALLS LEFT`, burst ring) reached at frame 123 (`keep_awake=0`).
  - Frame-time bench (600 frames Option A): `mean=50.5 us`, `p99=66.0 us` (budget `16667 us`).
  - Save persistence across separate OS process: reloaded `tat_pindrop/best=3` & `bounces=3`
    (benchmark also cleared Level 2!), booting directly into LVL 3 with a bomb.
- **Marble Maze regression (`run_host_test.sh`, seed `42`):** exit 0 (all checks passed,
  `mean=51.7 us`, `p99=65.0 us`).
- **ESP-IDF v6.0.3 build (`build-muse-waveshare-s3-18`):** exit 0 (not flashed).
  - `muse-gadget.bin`: `2,560,000 B` (`0x271000`, `0 B` delta vs `#18`), sha256
    `16735037264a1bd01b51d8288d222ed7d6ad3e87cbccc182160c220e3efcda96`, `39%` `ota_0` free.
  - Total image size: `2,503,045 B` (`+8,064 B` vs `#18`).
  - Static DIRAM: `181,985 B` (**`0 B` delta** vs `#18`). `.ext_ram.bss`: `56,804 B` (`+640 B`).
  - Dynamic PSRAM while Pin Drop open: ~`325,680 B` (`0 B` boot/idle, freed on close).

## Open / Next
- **#20 Echo** bases on this branch's landed SHA.
- **Dave post-Vermont hardware gate:** flash `dic101/p1-pindrop` and run `#18`/`#19` checklists.

## Session stats
- Model / effort: Gemini Neon (High).
- Wall clock: 2026-12-25 ~17:52–18:00 EST.
