# CONTEXT.md — SP1 ChowGym identity branch

## What
- Fork branch of `dic101/muse-gadget-sdk` (upstream `facebookincubator/muse-gadget-sdk`),
  `dic101/identity-slice-4-p1-athlete-select`, based on `sp1-counting` @ `e2faef31076b`.
- P1/SP1 Waveshare ESP32-S3-Touch-AMOLED-1.8 firmware: trampoline bounce counting,
  workout overlay, Matty voice, and Mini athlete identity.

## Now (2026-12-15, evening)
- ChowGym #104 on this branch; **P1 flashed** with the #112 fixes plus the swipe-back /
  Change athlete fixes (`muse-gadget.bin` sha256
  `4edc2298c3aaab9e19e97a9b5b28e7b914df43d5e984c87769163503f1cfbd90`, size 0x261000):
  - **Home pager:** games <- ChowGym card - home -> Settings (4 page dots). ChowGym title
    card shows the **ChowGym app icon** (`chowgym_icon.c`, 60x60) and "Trampoline - Atlanta
    Skyline"; big "Tap to open" card opens the picker.
  - **Swipe down = back:** picker -> home (cancels the flow), PIN -> picker, Start -> picker
    (same as Change athlete); on the workout overlay swipe down stops the workout. Hints
    "swipe down: back" on picker, PIN and Start.
  - **Picker:** no Cancel button (removed); swipe left/right **wraps around** and
    slides/fades the new athlete name; tap chooses; swipe down goes back to home.
    Coachmark `< n of total > - PIN/no PIN - Mini online/offline`; workout line
    "Workout: Atlanta Skyline - 399 jumps". Athlete name centered.
  - **PIN keypad:** tap keys, auto-verify at 4 digits; wrong PIN shows error and starts no
    session. `Cancel` key or swipe down returns to the picker. Keys press-locked.
  - **Start screen:** "Course: Atlanta Skyline", "399 jumps to finish - free jump",
    "Ready to jump?", centered athlete name, **Start** (240x76, y 220..296), **Change
    athlete** (240x52, y 304..356) which goes back to the picker; swipe down also goes back
    to the picker.
  - **Workout overlay:** visible **Pause/Resume** and **Stop** buttons (press-locked,
    80 px drift); swipe down stops, swipe up/tap pauses/resumes; course line; big centered
    count.
  - **UI updates:** touch-driven screen changes render at once on the LVGL task
    (`overlay_now()`); worker posts retry within 10 ms if the `muse_ui_run_in_lvgl` mailbox
    is busy, and the posted callback redraws from live flow/status (no stale screen can
    come back).
  - **Touch diagnostics (temporary):** logs `sp1: button press at x,y` and
    `sp1: touch down at x,y flow=N` / `gesture: ...` so Dave's gate shows where a real
    finger press lands.
  - Finished kept sessions queue in NVS (`sp1`/`pending`) with an idempotent UUID and post
    to Mini `:3335` on reconnect / every ~5 s while pending; 4xx drops, 5xx keeps. Session
    maps to `atlanta-skyline` (399 jumps): `finished` at >=399 derives the athlete PB,
    shorter is `dnf`. Guest uses a stable local UUID profile.
  - **ChowGym #111 fixed** (`417e347c`): P1 clock set from the Mini HTTP `Date` header.
  - **ChowGym #112 fixed** (`a8ddd2ae`): press-lock, swipes, centering, wrap/animation,
    course labels, ChowGym icon.

## Next
- Dave device gate on the new flow: picker (swipe, wrap, animation, tap choose, swipe down
  back) -> PIN (Cancel and swipe down back) -> Start (Change athlete, swipe down back) ->
  Start -> Pause/Resume/Stop and swipes; Guest; offline queue flush exactly once; 399-jump
  finished climb PB under the selected athlete. If Change athlete still misses, capture the
  `sp1:` press / touch-down coordinates from the serial log.
- Puck-lab #17 (follow-up): title cards for Settings/Snowballs and pager dots throughout.
