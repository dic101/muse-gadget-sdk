/* Pure protocol implementation for the frozen ChowGym-Trampoline BLE service.
 * See sp1_chowgym_proto.h. */
#include "sp1_chowgym_proto.h"
#include <string.h>

/* 4FAFC201-1FB5-459E-8FCC-C5C9C331914B (LE) */
const uint8_t SP1_CHOWGYM_SVC_UUID128[16] = {
    0x4b, 0x91, 0x31, 0xc3, 0xc9, 0xc5, 0xcc, 0x8f,
    0x9e, 0x45, 0xb5, 0x1f, 0x01, 0xc2, 0xaf, 0x4f,
};

/* BEB5483E-36E1-4688-B7F5-EA07361B26A8 (LE) */
const uint8_t SP1_CHOWGYM_JUMP_UUID128[16] = {
    0xa8, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
    0x88, 0x46, 0xe1, 0x36, 0x3e, 0x48, 0xb5, 0xbe,
};

/* BEB5483F-36E1-4688-B7F5-EA07361B26A8 (LE) */
const uint8_t SP1_CHOWGYM_CTRL_UUID128[16] = {
    0xa8, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
    0x88, 0x46, 0xe1, 0x36, 0x3f, 0x48, 0xb5, 0xbe,
};

/* BEB54840-36E1-4688-B7F5-EA07361B26A8 (LE) */
const uint8_t SP1_CHOWGYM_RAW_UUID128[16] = {
    0xa8, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
    0x88, 0x46, 0xe1, 0x36, 0x40, 0x48, 0xb5, 0xbe,
};

/* BEB54841-36E1-4688-B7F5-EA07361B26A8 (LE) */
const uint8_t SP1_CHOWGYM_STATS_UUID128[16] = {
    0xa8, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
    0x88, 0x46, 0xe1, 0x36, 0x41, 0x48, 0xb5, 0xbe,
};

static inline void put_u16_le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void put_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline uint16_t get_u16_le(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

void sp1_chowgym_pack_jump(uint8_t out[SP1_CHOWGYM_JUMP_LEN], uint32_t count,
                           uint32_t elapsed_s, uint8_t wire_state)
{
    put_u32_le(&out[0], count);
    put_u32_le(&out[4], elapsed_s);
    out[8] = wire_state;
}

void sp1_chowgym_pack_ctrl(uint8_t out[SP1_CHOWGYM_CTRL_LEN], uint16_t arm_mg,
                           uint16_t trig_mg, uint16_t lockout_ms)
{
    put_u16_le(&out[0], arm_mg);
    put_u16_le(&out[2], trig_mg);
    put_u16_le(&out[4], lockout_ms);
}

void sp1_chowgym_pack_stats(uint8_t out[SP1_CHOWGYM_STATS_LEN],
                            uint16_t airtime_ms, uint16_t peak_g_mg,
                            uint16_t max_height_mm, uint16_t max_peak_g_mg)
{
    put_u16_le(&out[0], airtime_ms);
    put_u16_le(&out[2], peak_g_mg);
    put_u16_le(&out[4], max_height_mm);
    put_u16_le(&out[6], max_peak_g_mg);
}

void sp1_chowgym_pack_raw(uint8_t out[SP1_CHOWGYM_RAW_LEN], uint32_t t_ms,
                          int16_t ax_mg, int16_t ay_mg, int16_t az_mg)
{
    put_u32_le(&out[0], t_ms);
    put_u16_le(&out[4], (uint16_t)ax_mg);
    put_u16_le(&out[6], (uint16_t)ay_mg);
    put_u16_le(&out[8], (uint16_t)az_mg);
}

bool sp1_chowgym_parse_ctrl(const uint8_t *data, size_t len, uint8_t wire_state,
                            sp1_chowgym_cmd_t *out, const char **reject_reason)
{
    if (!data || len == 0 || len > SP1_CHOWGYM_CTRL_MAX_WRITE) {
        if (reject_reason) *reject_reason = "payload length";
        return false;
    }
    sp1_chowgym_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.op = data[0];

    switch (cmd.op) {
    case SP1_CHOWGYM_OP_START:
        if (len != 1) {
            if (reject_reason) *reject_reason = "payload length";
            return false;
        }
        if (wire_state != SP1_CHOWGYM_STATE_IDLE &&
            wire_state != SP1_CHOWGYM_STATE_DONE) {
            if (reject_reason) *reject_reason = "START needs IDLE or DONE";
            return false;
        }
        break;

    case SP1_CHOWGYM_OP_STOP:
        if (len != 1) {
            if (reject_reason) *reject_reason = "payload length";
            return false;
        }
        if (wire_state != SP1_CHOWGYM_STATE_COUNTING &&
            wire_state != SP1_CHOWGYM_STATE_PAUSED) {
            if (reject_reason) *reject_reason = "nothing to stop";
            return false;
        }
        break;

    case SP1_CHOWGYM_OP_PAUSE:
        if (len != 1) {
            if (reject_reason) *reject_reason = "payload length";
            return false;
        }
        if (wire_state != SP1_CHOWGYM_STATE_COUNTING) {
            if (reject_reason) *reject_reason = "PAUSE needs COUNTING";
            return false;
        }
        break;

    case SP1_CHOWGYM_OP_RESUME:
        if (len != 1) {
            if (reject_reason) *reject_reason = "payload length";
            return false;
        }
        if (wire_state != SP1_CHOWGYM_STATE_PAUSED) {
            if (reject_reason) *reject_reason = "RESUME needs PAUSED";
            return false;
        }
        break;

    case SP1_CHOWGYM_OP_RESET:
        if (len != 1) {
            if (reject_reason) *reject_reason = "payload length";
            return false;
        }
        break;

    case SP1_CHOWGYM_OP_SET_THRESHOLD:
        if (len != 5) {
            if (reject_reason) *reject_reason = "payload length";
            return false;
        }
        cmd.arm_mg = get_u16_le(&data[1]);
        cmd.trig_mg = get_u16_le(&data[3]);
        if (cmd.arm_mg < SP1_CHOWGYM_ARM_MIN_MG ||
            cmd.arm_mg > SP1_CHOWGYM_ARM_MAX_MG ||
            cmd.trig_mg < SP1_CHOWGYM_TRIG_MIN_MG ||
            cmd.trig_mg > SP1_CHOWGYM_TRIG_MAX_MG ||
            cmd.arm_mg >= cmd.trig_mg) {
            if (reject_reason) *reject_reason = "thresholds out of range";
            return false;
        }
        break;

    case SP1_CHOWGYM_OP_SET_LOCKOUT:
        if (len != 3) {
            if (reject_reason) *reject_reason = "payload length";
            return false;
        }
        cmd.lockout_ms = get_u16_le(&data[1]);
        if (cmd.lockout_ms < SP1_CHOWGYM_LOCKOUT_MIN_MS ||
            cmd.lockout_ms > SP1_CHOWGYM_LOCKOUT_MAX_MS) {
            if (reject_reason) *reject_reason = "lockout out of range";
            return false;
        }
        break;

    case SP1_CHOWGYM_OP_RAW_STREAM:
        if (len != 4) {
            if (reject_reason) *reject_reason = "payload length";
            return false;
        }
        cmd.raw_enable = data[1];
        cmd.raw_seconds = get_u16_le(&data[2]);
        if (cmd.raw_enable > 1) {
            if (reject_reason) *reject_reason = "enable must be 0 or 1";
            return false;
        }
        if (cmd.raw_enable == 1 && cmd.raw_seconds > SP1_CHOWGYM_RAW_MAX_S) {
            cmd.raw_seconds = SP1_CHOWGYM_RAW_MAX_S;
            cmd.clamped = true;
        }
        break;

    default:
        if (reject_reason) *reject_reason = "unknown opcode";
        return false;
    }

    if (out) *out = cmd;
    if (reject_reason) *reject_reason = NULL;
    return true;
}
