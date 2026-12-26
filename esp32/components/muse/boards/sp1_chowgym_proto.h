/* Pure protocol helpers for the frozen ChowGym-Trampoline BLE service
 * (dic101/puck-lab trampoline-mvp2/trampoline-mvp2-ble.ino + DECISION-4.md,
 * dic101/ChowGym ChowGym/TrampolineClient.swift). Zero ESP/NimBLE deps so
 * host unit tests compile this directly. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SP1_CHOWGYM_ADV_NAME "ChowGym-Trampoline"

/* Wire state ordinals (Jump Data byte 8). */
#define SP1_CHOWGYM_STATE_IDLE     0u
#define SP1_CHOWGYM_STATE_COUNTING 1u
#define SP1_CHOWGYM_STATE_DONE     2u
#define SP1_CHOWGYM_STATE_PAUSED   3u

/* Control characteristic opcodes (write-with-response). */
#define SP1_CHOWGYM_OP_START         0x01u
#define SP1_CHOWGYM_OP_STOP          0x02u
#define SP1_CHOWGYM_OP_PAUSE         0x03u
#define SP1_CHOWGYM_OP_RESUME        0x04u
#define SP1_CHOWGYM_OP_RESET         0x05u
#define SP1_CHOWGYM_OP_SET_THRESHOLD 0x06u
#define SP1_CHOWGYM_OP_SET_LOCKOUT   0x07u
#define SP1_CHOWGYM_OP_RAW_STREAM    0x08u

/* Frozen payload sizes and validation limits. */
#define SP1_CHOWGYM_JUMP_LEN  9u
#define SP1_CHOWGYM_CTRL_LEN  6u
#define SP1_CHOWGYM_STATS_LEN 8u
#define SP1_CHOWGYM_RAW_LEN   10u
#define SP1_CHOWGYM_CTRL_MAX_WRITE 8u

#define SP1_CHOWGYM_ARM_MIN_MG     300u
#define SP1_CHOWGYM_ARM_MAX_MG     1000u
#define SP1_CHOWGYM_TRIG_MIN_MG    1100u
#define SP1_CHOWGYM_TRIG_MAX_MG    3000u
#define SP1_CHOWGYM_LOCKOUT_MIN_MS 100u
#define SP1_CHOWGYM_LOCKOUT_MAX_MS 1000u
#define SP1_CHOWGYM_RAW_MAX_S      60u

/* 128-bit UUIDs in NimBLE little-endian byte order. */
extern const uint8_t SP1_CHOWGYM_SVC_UUID128[16];   /* 4FAFC201-1FB5-459E-8FCC-C5C9C331914B */
extern const uint8_t SP1_CHOWGYM_JUMP_UUID128[16];  /* BEB5483E-36E1-4688-B7F5-EA07361B26A8 */
extern const uint8_t SP1_CHOWGYM_CTRL_UUID128[16];  /* BEB5483F-36E1-4688-B7F5-EA07361B26A8 */
extern const uint8_t SP1_CHOWGYM_RAW_UUID128[16];   /* BEB54840-36E1-4688-B7F5-EA07361B26A8 */
extern const uint8_t SP1_CHOWGYM_STATS_UUID128[16]; /* BEB54841-36E1-4688-B7F5-EA07361B26A8 */

typedef struct {
    uint8_t op;
    uint16_t arm_mg;      /* OP_SET_THRESHOLD */
    uint16_t trig_mg;     /* OP_SET_THRESHOLD */
    uint16_t lockout_ms;  /* OP_SET_LOCKOUT */
    uint8_t raw_enable;   /* OP_RAW_STREAM: 0 or 1 */
    uint16_t raw_seconds; /* OP_RAW_STREAM: clamped to SP1_CHOWGYM_RAW_MAX_S */
    bool clamped;         /* OP_RAW_STREAM: true if caller sent > 60 s */
} sp1_chowgym_cmd_t;

void sp1_chowgym_pack_jump(uint8_t out[SP1_CHOWGYM_JUMP_LEN], uint32_t count,
                           uint32_t elapsed_s, uint8_t wire_state);
void sp1_chowgym_pack_ctrl(uint8_t out[SP1_CHOWGYM_CTRL_LEN], uint16_t arm_mg,
                           uint16_t trig_mg, uint16_t lockout_ms);
void sp1_chowgym_pack_stats(uint8_t out[SP1_CHOWGYM_STATS_LEN],
                            uint16_t airtime_ms, uint16_t peak_g_mg,
                            uint16_t max_height_mm, uint16_t max_peak_g_mg);
void sp1_chowgym_pack_raw(uint8_t out[SP1_CHOWGYM_RAW_LEN], uint32_t t_ms,
                          int16_t ax_mg, int16_t ay_mg, int16_t az_mg);

/* Validate and decode a Control write against the current wire state.
 * Returns true and fills *out if valid; false and sets *reject_reason
 * (static string, if non-NULL) if it must be ignored and logged. */
bool sp1_chowgym_parse_ctrl(const uint8_t *data, size_t len, uint8_t wire_state,
                            sp1_chowgym_cmd_t *out, const char **reject_reason);
