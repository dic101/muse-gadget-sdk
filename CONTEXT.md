# CONTEXT.md — SP1 ChowGym identity branch

## What
- Fork branch of `dic101/muse-gadget-sdk` (upstream `facebookincubator/muse-gadget-sdk`),
  `dic101/identity-slice-4-p1-athlete-select`, based on `sp1-counting` @ `e2faef31076b`.
- P1/SP1 Waveshare ESP32-S3-Touch-AMOLED-1.8 firmware: trampoline bounce counting,
  workout overlay, Matty voice, and Mini athlete identity.

## Now (2026-12-15)
- ChowGym #104 on this branch; **flashed to P1** (latest UI rework included):
  - **Home pager:** games <- swipe right - **ChowGym card** - home - swipe left -> Settings.
    The ChowGym card has a title card ("ChowGym" / "Trampoline") and a big "Tap to open"
    card; tap opens the athlete picker overlay.
  - **Picker (athlete choices):** swipe left/right changes the athlete card, tap chooses it,
    `Cancel` button or swipe down closes. Coachmark line shows `< n of total > - PIN/no PIN -
    Mini online/offline`. Athletes with `hasPin` open the 4-digit keypad (tap keys,
    auto-verify at 4 digits via `POST /api/athletes/:id/verify`); wrong PIN (403) shows the
    error and starts no session, `Cancel` returns to the picker.
  - **Start screen** after successful login: athlete name, **Start**, **Change athlete**;
    swipe down closes to the ChowGym card.
  - **Workout overlay:** visible **Pause/Resume** and **Stop** buttons (tap on release,
    48 px drift tolerance); no hidden stop gesture. `trampoline.start/stop/pause/resume`
    app/voice commands still work and use the last remembered athlete or Guest.
  - Finished kept sessions queue in NVS (`sp1`/`pending`) with an idempotent UUID and post
    to Mini `:3335` on reconnect / every ~5 s while pending; 4xx drops, 5xx keeps. Session
    maps to `atlanta-skyline` (399 jumps): `finished` at >=399 derives the athlete PB,
    shorter is `dnf`. Guest uses a stable local UUID profile.
  - `trampoline.status` payload adds `athlete_id`/`athlete_name`/`guest`/
    `athletes_cached`/`pending_sessions`.

## Next
- Device gate (new UI flow): swipe to ChowGym card -> tap -> picker (swipe/tap/Cancel/swipe
  down) -> PIN -> Start screen -> Start -> Pause/Resume/Stop; Guest; offline queue flush
  exactly once; 399-jump finished climb PB under the selected athlete.
- ChowGym #111 fixed 2026-12-15: P1 clock is set from the Mini HTTP `Date` header on
  the first response after boot (no RTC/SNTP needed); offline fallback derives missing
  start/end from the session duration and the clock at flush. Boot log confirms clock set.
- Puck-lab #17 (follow-up): title cards for Settings/Snowballs and pager dots throughout.
