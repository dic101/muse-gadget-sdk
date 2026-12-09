/* SP1 toggleable BLE scanner ("repeater"): duty-cycled presence
 * scan-and-report on the shared NimBLE host. NOT an ESPHome
 * bluetooth_proxy: no active connections, no GATT, advertisements
 * only. Default OFF, persisted in NVS ("sp1"/"ble_scan").
 *
 * Commands: ble.repeater_on / ble.repeater_off / ble.repeater_status
 * (stock ble.* commands don't build on Muse boards, so no collision;
 * Settings > SP1 has the same toggle).
 *
 * Scanning auto-pauses while a trampoline workout is counting or
 * paused, so the radio never fights counting (or slice 4's ChowGym
 * GATT). All functions callable from any task. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define SP1_BLE_TABLE_MAX 64   /* dedup table, evict oldest */
#define SP1_BLE_RECENT_MAX 16  /* status payload cap */
#define SP1_BLE_SCAN_MS 5000   /* scan burst */
#define SP1_BLE_REST_MS 15000  /* rest between bursts */

typedef struct {
    uint8_t addr[6];       /* little-endian, as NimBLE keeps it */
    uint8_t addr_type;     /* 0 public, 1 random, ... */
    int8_t rssi;
    bool connectable;
    char name[32];         /* advertised name, "" if none */
    uint32_t last_seen_uptime_s;
    uint32_t seen_count;   /* scan cycles present, not raw reports */
} sp1_ble_device_t;

typedef struct {
    bool enabled;          /* toggle (NVS) */
    bool scanning_now;     /* inside a scan burst */
    bool paused_workout;   /* enabled but held off by a workout */
    uint32_t scan_ms;      /* duty cycle */
    uint32_t rest_ms;
    uint32_t devices_seen_total; /* unique addrs ever (this boot) */
    uint32_t reports_total;      /* advertising reports (this boot) */
    uint32_t scan_cycles;        /* completed bursts */
    uint32_t last_scan_uptime_s; /* 0 = never */
    int table_n;                 /* devices currently in table */
} sp1_ble_status_t;

/* Start the scanner task (board init). Reads the persisted toggle;
 * scanning itself waits for NimBLE host sync each cycle. */
esp_err_t sp1_ble_scanner_start(void);

/* Toggle + persist. Returns the new enabled state. */
bool sp1_ble_scanner_set_enabled(bool on);
bool sp1_ble_scanner_enabled(void);

void sp1_ble_scanner_status(sp1_ble_status_t *out);
/* Most-recently-seen first; returns entries filled (<= max). */
int sp1_ble_scanner_recent(sp1_ble_device_t *out, int max);
