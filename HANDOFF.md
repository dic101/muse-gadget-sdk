# HANDOFF.md — SP1 ChowGym flow fixes (picker back keeps athlete, Change removed, workout back to Start, bottom band)

- Date: 2026-12-16 (early morning EST; session ended ~21:10 EST 2026-12-15).
- Driver / seat: Dave (driver, device gate) / Buffy (Freebuff build seat), free tier.
- Card: **#104 (identity slice 4, P1 trampoline athlete select)** — follow-up blemishes.

## What changed this session (from `7081c27e`)
- `esp32/components/muse/boards/sp1_trampoline.c`:
  - **Back keeps the chosen athlete:** `picker_open_lvgl()` now uses the athlete just chosen
    on the flow (start `s_pending_id` / PIN `s_pin_athlete_id`) before falling back to the
    last started selection; `pin_cancel_lvgl()` uses `picker_open_lvgl()` too. So Dean ->
    correct PIN -> swipe down shows the picker on Dean, not Dave.
  - **Change athlete button removed** from the Start screen (swipe down is back).
  - **Workout swipe down returns to Start:** ends the workout (`sp1_trampoline_workout_stop`)
    then shows the Start screen for the same athlete (`workout back (swipe down) — start
    screen`), instead of the ChowGym home card.
  - **Bottom dead band workaround:** on real P1 glass, controls below ~y 300 do not respond
    (Change athlete, Pause/Stop, PIN bottom row). PIN keypad compacted (112x44, rows at y
    102/150/198/246..290); workout Pause/Stop 150x56 at y 230..286; count 3x and timer/course
    repositioned; Start still y 220..296.
  - **Diagnostics:** added `sp1: pin key K at x,y (len N)` on PIN key release; existing
    `button press` / `touch down` / `gesture` logs kept.
- Firmware `CONTEXT.md`/`HANDOFF.md`, ChowGym docs and puck-lab docs updated in the same
  session.

## Verified
- Firmware build exit 0 (ESP-IDF v6, esp32s3, waveshare-s3-18); `muse-gadget.bin` 0x261000,
  sha256 `3c656a77ef56c437c99e27f53cb2260059887e26b43998af06aedae727758baa`.
- Host `sp1_count_test`: `SP1 COUNT TEST: ALL PASS`.
- Flashed P1 `/dev/cu.usbmodem1101` (esptool hash verified, exit 0).
- Bench console (`>press=`) on the flashed P1 (synthetic input only):
  - Start screen tap at old Change spot (184,330) -> no action.
  - Pick Dave -> Start (184,258) -> counting; swipe down -> "workout stop: ok",
    "workout back (swipe down) — start screen"; Start again works; swipe down -> Start;
    Start swipe down -> picker on Dave (index 0).
  - Picker wrap/back keeps chosen athlete: Mandy/Quinn/Guest -> Start -> swipe down -> picker
    on that athlete (indices 3/4/5).
  - Dean PIN screen: Cancel at new position (72,268) -> "pin back", picker on Dean (index 1);
    Del at (300,268) removes a digit; swipe down -> picker on Dean.
- Not verified: real-finger touch from this seat; the bottom-band workaround needs Dave's
  device gate. Pause/Stop and PIN Cancel/Del real-finger taps are unverified.

## Open / next
- **Dave device gate** on `3c656a77...`: pick Dean -> PIN -> swipe down shows Dean; Del and
  Cancel on PIN; Start (no Change athlete) + swipe down; Start -> workout -> swipe down
  shows Start for the same athlete; Pause/Resume/Stop; Guest; offline flush once; 399-jump
  PB under the selected athlete.
- If the bottom band still fails or buttons still miss, capture the `sp1:` touch-down /
  `pin key` / `button press` coordinates from the serial log.
- #104 stays open until this gate; #111 (`417e347c`), #112 (`a8ddd2ae`) and #113 closed;
  new blemish issue filed and closed against this commit.
- Puck-lab #17 open: Settings/Snowballs title cards + pager dots.

## Session stats (this session only)
- Model: DeepSeek V4.1 Flash Fast (Freebuff), free tier; effort level not exposed.
- Wall clock: 2026-12-15, ended ~21:10 EST; exact start not recorded.
- Automatic compactions: not reported to this seat.
- Tokens/cost: not exposed to this seat; not estimated. Cost: $0 (free tier).
