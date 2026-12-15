# HANDOFF.md — SP1 #104 athlete select

- Date: 2026-12-15
- Driver / seat: Dave (driver, gate) / Buffy (Freebuff build seat)
- Goal: ChowGym #104 — P1/SP1 trampoline athlete select, PIN, guest, Mini PB + offline sync.
- Follow-up (same day, Dave's go): flashed `muse-gadget.bin` to P1 over `/dev/cu.usbmodem1101`.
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
- Flash (2026-12-15, Dave's "push to p1"): esptool v5.7.0 write-flash to `/dev/cu.usbmodem1101`
  (bootloader, partition table, ota_data, app at 0x20000); hash verified, exit 0.
  Boot log: `sp1-id: ready` (base http://10.0.0.61:3335, guest UUID), `sp1-id: worker ready`
  (internal free 195871), `athletes fetched: 5 — Dave, Dean(pin), Lin(pin), Mandy, Quinn`;
  heartbeat after Wi-Fi/WS int=19K/12K psram=3432K; no panic/reset.
- Device gate (2026-12-15, Dave): wrong PIN for Dean rejected on screen with the wrong-PIN message and started no session; right PIN started a session attributed to Dean. Mini received P1 session `f9f1be6f-e898-4f70-8016-e960e5c003e5`: Dean, 11 jumps, 11.965 s, `atlanta-skyline`, `dnf`, no PB (shorter than 399 by design).
- Blemish found: P1 has no RTC time, so session `startedAt`/`endedAt`/`createdAt` post as 1970-01-01. Filed ChowGym #111.
- Still not verified: Guest, offline queue flush exactly once after reconnect, 399-jump finished climb PB on Mini.

## Open / next (Dave gates)
- Remaining device gate: picker cycle + Guest; offline session syncs exactly once after reconnect; 399-jump climb shows PB under the selected athlete on Mini (shorter climbs DNF/no PB by design).
  offline session syncs exactly once after reconnect; 399-jump climb shows PB under the
  selected athlete on Mini (shorter climbs are DNF, no PB by design).
- Boot log check done 2026-12-15: `sp1-id` worker started, 5 athletes cached, RAM headroom ok.

## Session stats (this session only)
- Model: DeepSeek V4.1 Flash Fast (Freebuff); effort level not exposed to this seat.
- Wall clock: 2026-12-15, ended ~15:38 EST; exact start not recorded by this seat.
- Automatic compactions: 1.
- Tokens/cost: not exposed to this seat; not estimated.
