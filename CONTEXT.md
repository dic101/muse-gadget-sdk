# CONTEXT.md — SP1 ChowGym identity branch

## What
- Fork branch of `dic101/muse-gadget-sdk` (upstream `facebookincubator/muse-gadget-sdk`),
  `dic101/identity-slice-4-p1-athlete-select`, based on `sp1-counting` @ `e2faef31076b`.
- P1/SP1 Waveshare ESP32-S3-Touch-AMOLED-1.8 firmware: trampoline bounce counting,
  workout overlay, Matty voice, and Mini athlete identity.

## Now (2026-12-15, late evening)
- ChowGym #104 on this branch; **P1 flashed** with the #112 fixes plus the swipe-back /
  blemish follow-ups (`muse-gadget.bin` sha256
  `b318d63d95b213d4b98258c071fa518bc608d56ac46747712d52152b901c6a83`, size 0x261000):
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
- Dave device gate on the new flow and build (`b318d63d`): picker (back keeps chosen athlete)
  -> PIN (bigger Cancel/Del/0, swipe down back) -> Start (Start; swipe down back) ->
  workout (Pause/Resume/Stop; swipe down ends workout and shows Start for the same athlete);
  Guest; offline queue flush exactly once; 399-jump finished climb PB under the selected
  athlete. If a button still misses, capture the `sp1:` touch-down / pin key coordinates.
- Puck-lab #17 (follow-up): title cards for Settings/Snowballs and pager dots throughout.
