# CONTEXT.md — SP1 ChowGym identity branch

## What
- Fork branch of `dic101/muse-gadget-sdk` (upstream `facebookincubator/muse-gadget-sdk`),
  `dic101/identity-slice-4-p1-athlete-select`, based on `sp1-counting` @ `e2faef31076b`.
- P1/SP1 Waveshare ESP32-S3-Touch-AMOLED-1.8 firmware: trampoline bounce counting,
  workout overlay, Matty voice, and Mini athlete identity.

## Now (2026-12-15, evening)
- ChowGym #104 on this branch; **P1 flashed** with the #112 blemish fixes
  (`muse-gadget.bin` sha256 `d42948f46eb93908692c8682859f1600e996baa4d1615354e6ce325b128d7ccc`, size 0x261000):
  - **Home pager:** games <- ChowGym card - home -> Settings (4 page dots). ChowGym title
    card shows the **ChowGym app icon** (`chowgym_icon.c`, 60x60) and "Trampoline - Atlanta
    Skyline"; big "Tap to open" card opens the picker.
  - **Picker:** swipe left/right **wraps around** and slides/fades the new athlete name
    (`picker_name_animate`); tap chooses; `Cancel` or swipe down closes. Coachmark
    `< n of total > - PIN/no PIN - Mini online/offline`; workout line
    "Workout: Atlanta Skyline - 399 jumps". Athlete name centered (fixed-width label,
    centering transform pivot).
  - **PIN keypad:** tap keys, auto-verify at 4 digits; wrong PIN shows error and starts no
    session. `Cancel` key or **swipe down** returns to the picker (hint "swipe down: back").
    Keys are press-locked (slide-off no longer turns into PRESS_LOST).
  - **Start screen:** "Course: Atlanta Skyline", "399 jumps to finish - free jump",
    "Ready to jump?" and a centered athlete name, **Start**, **Change athlete**; swipe down
    closes.
  - **Workout overlay:** visible **Pause/Resume** and **Stop** buttons (press-locked,
    80 px drift tolerance); swipe down stops, swipe up/tap pauses/resumes; shows
    "Course: Atlanta Skyline - 399 jumps"; big count centered (pivot center). Fixed the
    buttons/saves lost when LVGL re-hit the object under a moving finger.
  - Finished kept sessions queue in NVS (`sp1`/`pending`) with an idempotent UUID and post
    to Mini `:3335` on reconnect / every ~5 s while pending; 4xx drops, 5xx keeps. Session
    maps to `atlanta-skyline` (399 jumps): `finished` at >=399 derives the athlete PB,
    shorter is `dnf`. Guest uses a stable local UUID profile.
  - **ChowGym #111 fixed** (earlier today, `417e347c`): P1 clock set from the Mini HTTP
    `Date` header on the first response after boot; offline fallback uses duration + clock.
- **ChowGym #112 fixed** in this commit (blemish list above).

## Next
- Dave device gate on the new flow: swipe to ChowGym card -> tap -> picker (swipe, wrap,
  animation, Cancel/swipe down) -> PIN (Cancel and swipe down escape) -> Start screen ->
  Start -> Pause/Resume/Stop and swipes; Guest; offline queue flush exactly once; 399-jump
  finished climb PB under the selected athlete.
- Puck-lab #17 (follow-up): title cards for Settings/Snowballs and pager dots throughout.
