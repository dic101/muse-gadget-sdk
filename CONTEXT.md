# CONTEXT.md — SP1 ChowGym identity branch

## What
- Fork branch of `dic101/muse-gadget-sdk` (upstream `facebookincubator/muse-gadget-sdk`),
  `dic101/identity-slice-4-p1-athlete-select`, based on `sp1-counting` @ `e2faef31076b`.
- P1/SP1 Waveshare ESP32-S3-Touch-AMOLED-1.8 firmware: trampoline bounce counting,
  workout overlay, Matty voice, and Mini athlete identity.

## Now (2026-12-15)
- ChowGym #104 built on this branch; **flashed to P1 on 2026-12-15** (Dave's go; device gate partly done):
  - idle swipe-up opens the athlete picker (cached Mini list + Guest); tap cycles,
    swipe up picks, swipe down cancels;
  - athletes with `hasPin` open a 4-digit keypad; PIN checked by
    `POST /api/athletes/:id/verify`; wrong PIN (403) shows an error and starts no session;
  - finished kept sessions queue in NVS (`sp1`/`pending`) with an idempotent UUID and
    post to Mini `:3335` on reconnect / every ~5 s while pending; 4xx drops, 5xx keeps;
  - P1 session maps to the phone's trampoline climb `atlanta-skyline` (399 jumps):
    `finished` at >=399 derives the athlete PB on the Mini, shorter is `dnf`;
  - Guest uses a stable local UUID profile, auto-created on the Mini before posting;
  - `trampoline.status` payload adds `athlete_id`/`athlete_name`/`guest`/
    `athletes_cached`/`pending_sessions`.

## Next
- Device gate so far (2026-12-15): Dean wrong PIN rejected on screen (no session); right PIN
  started and Mini received the 11-jump DNF session under Dean. Still to test: Guest, offline
  queue flush once, 399-jump finished climb PB. Blemish: P1 session dates are 1970 (no RTC) —
  ChowGym #111.
- First boot checked 2026-12-15: `sp1-id` worker ready, 5 athletes fetched, internal RAM ok
  (196 KB free pre-Wi-Fi, 19 KB free during heartbeat).
