# HANDOFF.md — SP1 #104 athlete select

- Date: 2026-12-15
- Driver / seat: Dave (driver, gate) / Buffy (Freebuff build seat)
- Goal: ChowGym #104 — P1/SP1 trampoline athlete select, PIN, guest, Mini PB + offline sync.
- Base: `sp1-counting` @ `e2faef31076b`; branch `dic101/identity-slice-4-p1-athlete-select`.

## What changed
- `esp32/components/muse/boards/sp1_identity.{c,h}` (new): Mini athlete cache (NVS),
  4-digit PIN verify worker, guest profile, NVS offline session queue with UUID and
  idempotent POST `/api/sessions`, NVS `sp1/*` persistence, PSRAM caches.
- `esp32/components/muse/boards/sp1_trampoline.{c,h}`: athlete picker overlay (tap cycles,
  swipe up selects, swipe down cancels), PIN keypad, chosen-athlete label on the workout
  overlay, athlete remembered as default for voice/`trampoline.start`, enqueue at
  `session_ended` (kept sessions only), session start/end epoch capture.
- `esp32/components/muse/boards/board_waveshare_s3_18.c`: start identity before trampoline.
- `esp32/components/muse/CMakeLists.txt`: add `sp1_identity.c`.
- `esp32/main/app.c`: `trampoline.status` payload shows athlete, cached count, pending count.

## Verified
- Build: from `esp32/`, `. ~/esp/esp-idf-v6/export.sh` then
  `idf.py -B build-muse-waveshare-s3-18 -DIDF_TARGET=esp32s3 -DSDKCONFIG=build-muse-waveshare-s3-18/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;devices/sdkconfig.muse;devices/sdkconfig.muse-waveshare-s3-18" build`
  -> exit 0; `muse-gadget.bin` size 0x261000, sha256
  `c749fb2011a3e661787c8a01896f1725fd2b17f5b801f131aecf3bd287056387`.
  Only pre-existing LVGL deprecation warnings in `sp1_trampoline.c`; no warnings for new files.
- Live Mini `http://10.0.0.61:3335`: `GET /api/athletes` lists Dave/Dean/Lin/Mandy/Quinn;
  `POST /api/athletes/90bcb55f-.../verify {"pin":"0000"}` -> HTTP 403.
- In-memory ChowGym `registry.mjs` contract test: payload shape creates session + PB under
  athlete (`atlanta-skyline`, 42.5 s), re-POST same UUID returns `created:false` no
  duplicate, DNF creates session with no PB, Guest profile + session accepted.
- Not verified: no flash, no P1 device pass, no UI/touch/PIN/offline run on hardware.

## Open / next (Dave gates)
- Flash and test: picker cycle + Guest; wrong PIN rejects and doesn't start; right PIN starts;
  offline session syncs exactly once after reconnect; 399-jump climb shows PB under the
  selected athlete on Mini (shorter climbs are DNF, no PB by design).
- Check boot logs for internal RAM/worker task start (`sp1-id`) on first flash.

## Session stats (this session only)
- Model: DeepSeek V4.1 Flash Fast (Freebuff); effort level not exposed to this seat.
- Wall clock: 2026-12-15, ended ~15:38 EST; exact start not recorded by this seat.
- Automatic compactions: 1.
- Tokens/cost: not exposed to this seat; not estimated.
