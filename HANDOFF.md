# HANDOFF.md — SP1 ChowGym PIN keypad hitbox fix

- Date: 2026-12-16 (early morning UTC / late evening 2026-12-15 EST).
- Driver / seat: Dave (driver, device gate) / Buffy (Freebuff build seat), free tier.
- Card: **#104 (identity slice 4, P1 trampoline athlete select)** — follow-up blemish.

## What changed this session (from `4fda6978`)
- `esp32/components/muse/boards/sp1_trampoline.c`: PIN bottom row (Cancel / 0 / Del)
  enlarged for real-finger taps:
  - Cancel 132x72 at (9,246), 0 76x72 at (146,246), Del 132x72 at (227,246);
    ext click area 4. Digits unchanged (112x44, rows y 102/150/198).
  - All bottom-row labels use Montserrat 28.
- Dave reported Cancel/Del now work after the move to y 268; only the hitbox was small.
  So the earlier "dead bottom band" reading was wrong: the buttons were hard to hit.
- Firmware `CONTEXT.md`/`HANDOFF.md`, ChowGym docs and puck-lab docs updated in the same
  session.

## Verified
- Firmware build exit 0 (ESP-IDF v6, esp32s3, waveshare-s3-18); `muse-gadget.bin`
  2494464 bytes (0x261000), sha256
  `b318d63d95b213d4b98258c071fa518bc608d56ac46747712d52152b901c6a83`.
- Flashed P1 `/dev/cu.usbmodem1101` (esptool hash verified, exit 0).
- Bench console (`>press=`, synthetic input only) on flashed P1: Dean PIN screen —
  Del at (293,282) and low edge (293,312) both remove a digit; 0 at (184,282) types 0;
  Cancel at low right (130,310) and center (75,282) both return to the picker on Dean
  (`pin key cancel ...`, `pin back`, `picker opened ... index 1`); digits 1/2 at (72,124)/
  (188,124) still work.
- Not verified: real-finger touch from this seat; Dave does the device gate.

## Session stats
- Model / effort: DeepSeek V4.1 Flash Fast (Freebuff), free tier, $0; effort level not
  exposed.
- Wall clock: 2026-12-15 ~22:05–22:35 EST (2026-12-16 03:05–03:35 UTC).
- Compactions: 0. Token totals: not exposed to this seat.
