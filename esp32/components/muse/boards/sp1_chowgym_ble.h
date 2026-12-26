/* ChowGym-Trampoline NimBLE GATT companion service for P1 (Waveshare S3 1.8).
 * Exposes the frozen MVP2c service (4FAFC201-...) alongside Link and muse_ble,
 * driving the single sp1_trampoline state machine without passkey/bonding. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct ble_gatt_svc_def;
struct ble_gap_event;

/* Hooks for Link's BLE server (ble_server_set_companion), registered before start. */
const struct ble_gatt_svc_def *sp1_chowgym_ble_services(void);
const uint8_t *sp1_chowgym_ble_adv_uuid128(void);
const char *sp1_chowgym_ble_adv_name(void);
bool sp1_chowgym_ble_wants_advertising(void);
bool sp1_chowgym_ble_priority_advertising(void);
int sp1_chowgym_ble_gap_event(struct ble_gap_event *event);

/* Optional advertising hooks wired by muse_glue.c so Trampoline UI entry can
 * prioritize ChowGym advertising and trigger a 30 s fast discovery window. */
void sp1_chowgym_ble_set_adv_hooks(void (*refresh_adv)(void),
                                   void (*adv_fast)(const char *why));

/* Called from sp1_trampoline on every 10 ms tick of trampoline_task.
 * Drains queued Control writes, checks disconnect grace / raw auto-off,
 * sends Raw (~100 Hz when enabled) and Jump Data / Stats (1 Hz or on state change). */
void sp1_chowgym_ble_on_sample(uint32_t now_ms, bool have_sample,
                               int16_t ax_mg, int16_t ay_mg, int16_t az_mg);

/* Trigger an immediate Jump Data + Stats notification on state transitions. */
void sp1_chowgym_ble_notify_state_change(void);

/* Called by sp1_trampoline when its UI priority state changes (Trampoline card
 * flow opened/closed or workout started/ended). */
void sp1_chowgym_ble_on_ui_change(bool active);
