/* SP1 trampoline workout service for the Waveshare S3 1.8 board.
 * Slice 3: workout state machine + trampoline.* commands + workout UI
 * + session summary to Matty. Started from board init after
 * bsp_i2c_init(). All functions are callable from any task. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "sp1_count.h"

#define SP1_HISTORY_MAX 8

typedef struct {
    sp1_state_t state;
    uint32_t count;
    uint32_t elapsed_ms;
    uint32_t rate_per_min;  /* bounces/min over elapsed, 0 if none */
    int32_t peak_mg;
    int battery_pct;        /* -1 unknown */
} sp1_status_t;

typedef struct {
    uint32_t count;
    uint32_t duration_ms;
    int32_t peak_mg;
    uint32_t ended_uptime_s;
    bool discarded;
} sp1_history_entry_t;

esp_err_t sp1_trampoline_start(i2c_master_bus_handle_t bus);

/* State transitions; false = invalid for current state. Stop/auto-end
 * of a kept session (>=5) sends the summary to Matty. */
bool sp1_trampoline_workout_start(void);
bool sp1_trampoline_workout_pause(void);
bool sp1_trampoline_workout_resume(void);
bool sp1_trampoline_workout_stop(void);
void sp1_trampoline_status(sp1_status_t *out);
/* State only, no battery/PMU read: safe from PSRAM-stack tasks. */
sp1_state_t sp1_trampoline_state(void);
/* Newest first; returns entries filled (<= max). */
int sp1_trampoline_history(sp1_history_entry_t *out, int max);

/* Ask the LVGL task to redraw the current trampoline flow (picker/PIN/
 * workout/idle). Safe from any task; used by the identity worker. */
void sp1_trampoline_refresh_ui(void);

/* Open the athlete picker overlay if the workout is idle. Safe from any
 * task; called from the Trampoline page's Choose athlete button. */
void sp1_trampoline_open_picker(void);

/* Latest accel sample (mg), published by counting task; false if none yet.
 * For avatar roll / snowball gravity — never read IMU directly elsewhere. */
typedef struct { int32_t x, y, z, mag; uint32_t now_ms; } sp1_accel_t;
bool sp1_trampoline_accel_snapshot(sp1_accel_t *out);

/* ---- ChowGym-Trampoline BLE control/telemetry interface (puck-lab#23) ---- */
typedef enum {
    SP1_BLE_STATE_IDLE = 0,
    SP1_BLE_STATE_COUNTING = 1,
    SP1_BLE_STATE_DONE = 2,
    SP1_BLE_STATE_PAUSED = 3,
} sp1_ble_state_t;

typedef struct {
    sp1_ble_state_t wire_state;
    uint32_t count;
    uint32_t elapsed_s;
    uint16_t last_airtime_ms;
    uint16_t last_peak_g_mg;
    uint16_t max_height_mm;
    uint16_t max_peak_g_mg;
    uint16_t arm_mg;
    uint16_t trig_mg;
    uint16_t lockout_ms;
} sp1_ble_snapshot_t;

bool sp1_trampoline_ble_start(void);
bool sp1_trampoline_ble_stop(void);
bool sp1_trampoline_ble_pause(const char *why);
bool sp1_trampoline_ble_resume(void);
void sp1_trampoline_ble_reset(void);
void sp1_trampoline_ble_set_thresholds(uint16_t arm_mg, uint16_t trig_mg);
void sp1_trampoline_ble_set_lockout(uint16_t lockout_ms);
/* Lock-protected snapshot with NO I2C/PMU/LVGL calls (safe from NimBLE host). */
void sp1_trampoline_ble_snapshot(sp1_ble_snapshot_t *out);
/* True while the user is in the Trampoline card flow or a workout is active. */
bool sp1_trampoline_ble_priority(void);
