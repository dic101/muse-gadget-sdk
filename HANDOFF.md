# HANDOFF.md — SP1 #104 athlete select + UI conventions

- Date: 2026-12-15
- Driver / seat: Dave (driver, gate) / Buffy (Freebuff build seat)
- Goal: ChowGym #104 — P1/SP1 trampoline athlete select, PIN, guest, Mini PB + offline sync;
  then rework P1 touch navigation/picker to standard conventions and reflash.
- Base: `sp1-counting` @ `e2faef31076b`; branch `dic101/identity-slice-4-p1-athlete-select`.

## What changed
- `esp32/components/muse/boards/sp1_identity.{c,h}` (new): Mini athlete cache (NVS),
  4-digit PIN verify worker, guest profile, NVS offline session queue with UUID and
  idempotent POST `/api/sessions`, NVS `sp1/*` persistence, PSRAM caches.
- `esp32/components/muse/boards/sp1_gesture.{h}`: added horizontal swipes
  (`SWIPE_LEFT`/`SWIPE_RIGHT`); removed idle strip constant.
- `esp32/components/muse/boards/sp1_trampoline.{c,h}`:
  - Removed idle bottom-strip + hidden swipe-up hotkey and overlay tap/swipe gestures.
  - Picker: swipe left/right changes athlete card, tap chooses, `Cancel` button or swipe
    down closes; hint line updated (`swipe left/right: change / tap: choose - swipe down: cancel`).
  - After login (no-PIN / Guest / PIN OK): **Start screen** with athlete name, Start,
    Change athlete, swipe down closes.
  - Workout overlay: visible **Pause/Resume** and **Stop** buttons (48 px drift tolerance).
  - Public `sp1_trampoline_open_picker()` for the ChowGym card.
  - PIN keypad, enqueue/sync, `trampoline.status`, remembered selection unchanged.
- `esp32/components/muse/muse_ui.c`: added **ChowGym card** tile in the home pager
  (games col0, ChowGym col1, face col2, Settings col3; 4 page dots); `sp1_title_card()`,
  `sp1_tramp_build()`, tap opens picker; page name `chowgym`/`games`.
- Docs: this `CONTEXT.md` + `HANDOFF.md`; puck-lab docs and ChowGym docs updated;
  puck-lab #17 filed for title cards on Settings/Snowballs + pager dots throughout.

## Verified
- Build (both rounds): ESP-IDF v6, esp32s3, board waveshare-s3-18 -> exit 0; latest
  `muse-gadget.bin` size 0x261000, sha256
  `6c47d846191852c22b7b6ac5858033a1fb9dd137cb7daa3e352875749e9c8cdd`.
  Only pre-existing LVGL deprecation warnings in changed files; no new warnings.
- Host test `sp1_count.c + sp1_count_test.c` (`cc -std=c11 -Wall -Wextra`): ALL PASS
  including swipe left/right classifier cases.
- Flashed to P1 `/dev/cu.usbmodem1101` (esptool write-flash, hash verified, exit 0).
  Boot log: `sp1-id: ready`, `sp1-id: worker ready` (internal free 195759), 5 cached
  athletes, new `sp1: workout service ready` line with the new flow; UI up 368x448;
  heartbeat int=19K/12K psram=3430K; no panic/reset.
- Live Mini contract checks earlier: athletes list, wrong PIN -> HTTP 403; in-memory
  registry contract test (PB, duplicate UUID no-op, DNF no PB, Guest) passed.
- Device gate so far (before UI rework, flashed 90ab137d): wrong PIN for Dean rejected on
  screen, no session; right PIN started; Mini received P1 session
  `f9f1be6f-e898-4f70-8016-e960e5c003e5` (Dean, 11 jumps, 11.965 s, `atlanta-skyline`,
  `dnf`, no PB by design).

## Open / next (Dave gates)
- Device gate on the new UI flow: swipe right to ChowGym card, tap, picker swipe/tap/Cancel/
  swipe down, PIN wrong/right, Start screen, Start -> Pause/Resume/Stop; Guest; offline
  flush exactly once after reconnect; 399-jump climb PB under selected athlete on Mini.
- Blemish ChowGym #111 **fixed** (commit follows this handoff): `sp1_identity.c` captures
  the Mini HTTP `Date` header and sets the clock with `settimeofday` on the first response
  after boot; `build_session_json` derives a missing `startedAt` from `endedAt` minus the
  duration (and uses the clock at flush if a session ended before the clock was set).
  Build `muse-gadget.bin` sha256 `677e5c276089c6c69f9d68377cb5fa9117f898578e954fc4db4900c95ab39708`;
  flashed to P1 `/dev/cu.usbmodem1101` (hash verified). Boot log:
  `sp1-id: clock set from Mini Date header: 1797370560 (Tue, 15 Dec 2026 21:36:00 GMT)`.
  Note: no SNTP runs on the gadget; clock sync depends on reaching the Mini (same network
  needed for session sync anyway).
- Puck-lab #17: matching title cards for Settings/Snowballs + pager dots throughout.

## Session stats (this session only)
- Model: DeepSeek V4.1 Flash Fast (Freebuff); effort level not exposed.
- Wall clock: 2026-12-15, ended ~16:35 EST; exact start not recorded.
- Automatic compactions/tokens/cost: not exposed to this seat; not estimated.
