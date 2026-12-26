/* Host unit test for the frozen ChowGym-Trampoline BLE protocol helpers
 * and the MVP2c stats/volatile-tuning extensions in sp1_count.c.
 *
 * Build/run:
 *   cc -std=c11 -Wall -Wextra -Werror -o /tmp/sp1_chowgym_ble_test \
 *     sp1_count.c sp1_chowgym_proto.c sp1_chowgym_ble_test.c
 *   /tmp/sp1_chowgym_ble_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sp1_chowgym_proto.h"
#include "sp1_count.h"

static int failures;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); failures++; } \
    else printf("ok: %s\n", msg); } while (0)

static void test_packers(void)
{
    uint8_t j[SP1_CHOWGYM_JUMP_LEN];
    const uint8_t j_exp[9] = { 0x78, 0x56, 0x34, 0x12, 0x34, 0x12, 0x00, 0x00, 0x03 };
    sp1_chowgym_pack_jump(j, 0x12345678u, 0x00001234u, SP1_CHOWGYM_STATE_PAUSED);
    CHECK(memcmp(j, j_exp, sizeof(j_exp)) == 0, "pack_jump exact 9B LE layout");

    uint8_t c[SP1_CHOWGYM_CTRL_LEN];
    const uint8_t c_exp[6] = { 0x20, 0x03, 0x78, 0x05, 0x2C, 0x01 }; /* 800, 1400, 300 */
    sp1_chowgym_pack_ctrl(c, 800, 1400, 300);
    CHECK(memcmp(c, c_exp, sizeof(c_exp)) == 0, "pack_ctrl exact 6B LE layout");

    uint8_t st[SP1_CHOWGYM_STATS_LEN];
    const uint8_t st_exp[8] = { 0xF4, 0x01, 0xD0, 0x07, 0x33, 0x01, 0x88, 0x13 };
    sp1_chowgym_pack_stats(st, 500, 2000, 307, 5000);
    CHECK(memcmp(st, st_exp, sizeof(st_exp)) == 0, "pack_stats exact 8B LE layout");

    uint8_t r[SP1_CHOWGYM_RAW_LEN];
    const uint8_t r_exp[10] = { 0x10, 0x27, 0x00, 0x00, 0x0C, 0xFE, 0xF4, 0x01, 0xE8, 0x03 };
    sp1_chowgym_pack_raw(r, 10000u, -500, 500, 1000);
    CHECK(memcmp(r, r_exp, sizeof(r_exp)) == 0, "pack_raw exact 10B LE layout");

    /* Sanity check UUID trailing bytes match BEB5483E..41 and 4FAFC201. */
    CHECK(SP1_CHOWGYM_SVC_UUID128[12] == 0x01 && SP1_CHOWGYM_SVC_UUID128[15] == 0x4f,
          "svc UUID LE prefix/suffix");
    CHECK(SP1_CHOWGYM_JUMP_UUID128[12] == 0x3e &&
          SP1_CHOWGYM_CTRL_UUID128[12] == 0x3f &&
          SP1_CHOWGYM_RAW_UUID128[12] == 0x40 &&
          SP1_CHOWGYM_STATS_UUID128[12] == 0x41,
          "char UUIDs 3E/3F/40/41 LE");
}

static void test_parse_ctrl(void)
{
    sp1_chowgym_cmd_t cmd;
    const char *why = NULL;

    /* Empty / over-long / unknown */
    CHECK(!sp1_chowgym_parse_ctrl(NULL, 0, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject len 0");
    uint8_t too_long[9] = { 0x01 };
    CHECK(!sp1_chowgym_parse_ctrl(too_long, 9, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject len 9");
    uint8_t bad_op[1] = { 0x99 };
    CHECK(!sp1_chowgym_parse_ctrl(bad_op, 1, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject unknown op");

    /* START allowed in IDLE and DONE only */
    uint8_t start_op[1] = { SP1_CHOWGYM_OP_START };
    CHECK(sp1_chowgym_parse_ctrl(start_op, 1, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "START in IDLE");
    CHECK(sp1_chowgym_parse_ctrl(start_op, 1, SP1_CHOWGYM_STATE_DONE, &cmd, &why), "START in DONE");
    CHECK(!sp1_chowgym_parse_ctrl(start_op, 1, SP1_CHOWGYM_STATE_COUNTING, &cmd, &why), "reject START in COUNTING");
    CHECK(!sp1_chowgym_parse_ctrl(start_op, 1, SP1_CHOWGYM_STATE_PAUSED, &cmd, &why), "reject START in PAUSED");
    uint8_t start_bad[2] = { SP1_CHOWGYM_OP_START, 0 };
    CHECK(!sp1_chowgym_parse_ctrl(start_bad, 2, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject START len 2");

    /* STOP allowed in COUNTING and PAUSED only */
    uint8_t stop_op[1] = { SP1_CHOWGYM_OP_STOP };
    CHECK(!sp1_chowgym_parse_ctrl(stop_op, 1, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject STOP in IDLE");
    CHECK(!sp1_chowgym_parse_ctrl(stop_op, 1, SP1_CHOWGYM_STATE_DONE, &cmd, &why), "reject STOP in DONE");
    CHECK(sp1_chowgym_parse_ctrl(stop_op, 1, SP1_CHOWGYM_STATE_COUNTING, &cmd, &why), "STOP in COUNTING");
    CHECK(sp1_chowgym_parse_ctrl(stop_op, 1, SP1_CHOWGYM_STATE_PAUSED, &cmd, &why), "STOP in PAUSED");

    /* PAUSE allowed in COUNTING only */
    uint8_t pause_op[1] = { SP1_CHOWGYM_OP_PAUSE };
    CHECK(sp1_chowgym_parse_ctrl(pause_op, 1, SP1_CHOWGYM_STATE_COUNTING, &cmd, &why), "PAUSE in COUNTING");
    CHECK(!sp1_chowgym_parse_ctrl(pause_op, 1, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject PAUSE in IDLE");
    CHECK(!sp1_chowgym_parse_ctrl(pause_op, 1, SP1_CHOWGYM_STATE_PAUSED, &cmd, &why), "reject PAUSE in PAUSED");

    /* RESUME allowed in PAUSED only */
    uint8_t res_op[1] = { SP1_CHOWGYM_OP_RESUME };
    CHECK(sp1_chowgym_parse_ctrl(res_op, 1, SP1_CHOWGYM_STATE_PAUSED, &cmd, &why), "RESUME in PAUSED");
    CHECK(!sp1_chowgym_parse_ctrl(res_op, 1, SP1_CHOWGYM_STATE_COUNTING, &cmd, &why), "reject RESUME in COUNTING");

    /* RESET allowed in any state, len 1 */
    uint8_t rst_op[1] = { SP1_CHOWGYM_OP_RESET };
    CHECK(sp1_chowgym_parse_ctrl(rst_op, 1, SP1_CHOWGYM_STATE_IDLE, &cmd, &why) &&
          sp1_chowgym_parse_ctrl(rst_op, 1, SP1_CHOWGYM_STATE_COUNTING, &cmd, &why) &&
          sp1_chowgym_parse_ctrl(rst_op, 1, SP1_CHOWGYM_STATE_DONE, &cmd, &why) &&
          sp1_chowgym_parse_ctrl(rst_op, 1, SP1_CHOWGYM_STATE_PAUSED, &cmd, &why),
          "RESET valid in all states");

    /* SET_THRESHOLD pair validation */
    uint8_t thr_ok[5] = { SP1_CHOWGYM_OP_SET_THRESHOLD, 0xBC, 0x02, 0xDC, 0x05 }; /* 700, 1500 */
    CHECK(sp1_chowgym_parse_ctrl(thr_ok, 5, SP1_CHOWGYM_STATE_IDLE, &cmd, &why) &&
          cmd.arm_mg == 700 && cmd.trig_mg == 1500, "SET_THRESHOLD valid 700/1500");
    uint8_t thr_short[4] = { SP1_CHOWGYM_OP_SET_THRESHOLD, 0xBC, 0x02, 0xDC };
    CHECK(!sp1_chowgym_parse_ctrl(thr_short, 4, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject SET_THRESHOLD len 4");
    uint8_t thr_low[5] = { SP1_CHOWGYM_OP_SET_THRESHOLD, 0xC7, 0x00, 0xDC, 0x05 }; /* 199, 1500 */
    CHECK(!sp1_chowgym_parse_ctrl(thr_low, 5, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject SET_THRESHOLD arm < 300");
    uint8_t thr_hi[5] = { SP1_CHOWGYM_OP_SET_THRESHOLD, 0x20, 0x03, 0xB9, 0x0B }; /* 800, 3001 */
    CHECK(!sp1_chowgym_parse_ctrl(thr_hi, 5, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject SET_THRESHOLD trig > 3000");
    uint8_t thr_inv[5] = { SP1_CHOWGYM_OP_SET_THRESHOLD, 0xE8, 0x03, 0xE8, 0x03 }; /* 1000, 1000 */
    CHECK(!sp1_chowgym_parse_ctrl(thr_inv, 5, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject SET_THRESHOLD arm >= trig");

    /* SET_LOCKOUT validation */
    uint8_t lck_ok[3] = { SP1_CHOWGYM_OP_SET_LOCKOUT, 0xF4, 0x01 }; /* 500 ms */
    CHECK(sp1_chowgym_parse_ctrl(lck_ok, 3, SP1_CHOWGYM_STATE_IDLE, &cmd, &why) &&
          cmd.lockout_ms == 500, "SET_LOCKOUT valid 500 ms");
    uint8_t lck_low[3] = { SP1_CHOWGYM_OP_SET_LOCKOUT, 0x63, 0x00 }; /* 99 ms */
    CHECK(!sp1_chowgym_parse_ctrl(lck_low, 3, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject SET_LOCKOUT < 100");
    uint8_t lck_hi[3] = { SP1_CHOWGYM_OP_SET_LOCKOUT, 0xE9, 0x03 }; /* 1001 ms */
    CHECK(!sp1_chowgym_parse_ctrl(lck_hi, 3, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject SET_LOCKOUT > 1000");

    /* RAW_STREAM validation + 60 s clamp */
    uint8_t raw_on[4] = { SP1_CHOWGYM_OP_RAW_STREAM, 1, 0x0A, 0x00 }; /* 10 s */
    CHECK(sp1_chowgym_parse_ctrl(raw_on, 4, SP1_CHOWGYM_STATE_IDLE, &cmd, &why) &&
          cmd.raw_enable == 1 && cmd.raw_seconds == 10 && !cmd.clamped, "RAW_STREAM on 10 s");
    uint8_t raw_clamp[4] = { SP1_CHOWGYM_OP_RAW_STREAM, 1, 0x78, 0x00 }; /* 120 s -> 60 s */
    CHECK(sp1_chowgym_parse_ctrl(raw_clamp, 4, SP1_CHOWGYM_STATE_DONE, &cmd, &why) &&
          cmd.raw_enable == 1 && cmd.raw_seconds == 60 && cmd.clamped, "RAW_STREAM clamps 120 s -> 60 s");
    uint8_t raw_inf[4] = { SP1_CHOWGYM_OP_RAW_STREAM, 1, 0x00, 0x00 }; /* 0 = until disabled */
    CHECK(sp1_chowgym_parse_ctrl(raw_inf, 4, SP1_CHOWGYM_STATE_IDLE, &cmd, &why) &&
          cmd.raw_enable == 1 && cmd.raw_seconds == 0 && !cmd.clamped, "RAW_STREAM 0 = until disabled");
    uint8_t raw_off[4] = { SP1_CHOWGYM_OP_RAW_STREAM, 0, 0x00, 0x00 };
    CHECK(sp1_chowgym_parse_ctrl(raw_off, 4, SP1_CHOWGYM_STATE_COUNTING, &cmd, &why) &&
          cmd.raw_enable == 0, "RAW_STREAM off");
    uint8_t raw_bad[4] = { SP1_CHOWGYM_OP_RAW_STREAM, 2, 0x05, 0x00 };
    CHECK(!sp1_chowgym_parse_ctrl(raw_bad, 4, SP1_CHOWGYM_STATE_IDLE, &cmd, &why), "reject RAW_STREAM enable=2");
}

static void test_stats_and_tuning(void)
{
    sp1_workout_t w;
    sp1_session_t ended;
    sp1_workout_init(&w);
    uint32_t t = 1000;

    CHECK(sp1_workout_start(&w, t), "workout start for stats");

    /* Bounce 1: dip 400 mg at t=1000, cross 1600 mg at t=1300 (300 ms air -> 110 mm),
     * peak 2400 mg at t=1310, settle 1000 mg at t=1320. */
    sp1_workout_update(&w, 400, 1000, &ended);
    sp1_workout_update(&w, 1600, 1300, &ended);
    sp1_workout_update(&w, 2400, 1310, &ended);
    sp1_workout_update(&w, 1000, 1320, &ended);
    CHECK(w.core.count == 1, "bounce 1 counted");
    CHECK(w.core.stats.last_airtime_ms == 300, "bounce 1 airtime 300 ms");
    CHECK(w.core.stats.max_height_mm == 110, "bounce 1 height 110 mm (h=g*t^2/8)");
    CHECK(w.core.stats.last_peak_g_mg == 2400 && w.core.stats.max_peak_g_mg == 2400,
          "bounce 1 peak 2400 mg");

    /* Bounce 2: dip 350 mg at t=2000, cross 1500 mg at t=2500 (500 ms air -> 307 mm),
     * peak 2800 mg at t=2510, settle 1000 mg at t=2520. */
    sp1_workout_update(&w, 350, 2000, &ended);
    sp1_workout_update(&w, 1500, 2500, &ended);
    sp1_workout_update(&w, 2800, 2510, &ended);
    sp1_workout_update(&w, 1000, 2520, &ended);
    CHECK(w.core.count == 2, "bounce 2 counted");
    CHECK(w.core.stats.last_airtime_ms == 500, "bounce 2 airtime 500 ms");
    CHECK(w.core.stats.max_height_mm == 307, "bounce 2 height 307 mm (h=g*t^2/8)");
    CHECK(w.core.stats.last_peak_g_mg == 2800 && w.core.stats.max_peak_g_mg == 2800,
          "bounce 2 peak 2800 mg");

    /* Bounce 3: dip 650 mg (arms <800 but never <500) -> counts, airtime 0, best preserved. */
    sp1_workout_update(&w, 650, 3200, &ended);
    sp1_workout_update(&w, 1900, 3300, &ended);
    sp1_workout_update(&w, 1000, 3310, &ended);
    CHECK(w.core.count == 3, "bounce 3 counted");
    CHECK(w.core.stats.last_airtime_ms == 0, "bounce 3 airtime 0 (never <500 mg)");
    CHECK(w.core.stats.max_height_mm == 307 && w.core.stats.max_peak_g_mg == 2800,
          "bounce 3 keeps session bests");
    CHECK(w.last_bounce_elapsed_ms == 2300, "last_bounce_elapsed_ms tracks counting elapsed");

    /* Volatile tuning preserved across STOP/START/RESET, reset on init(). */
    sp1_workout_set_thresholds(&w, 600, 1800);
    sp1_workout_set_lockout(&w, 500);
    CHECK(sp1_workout_stop(&w, 5000, &ended), "stop clears session");
    uint16_t arm = 0, trig = 0, lock = 0;
    sp1_workout_get_tuning(&w, &arm, &trig, &lock);
    CHECK(arm == 600 && trig == 1800 && lock == 500, "tuning preserved after stop");
    CHECK(w.core.stats.max_height_mm == 0 && w.core.stats.max_peak_g_mg == 0,
          "stats cleared after stop");

    CHECK(sp1_workout_start(&w, 6000), "restart with retuned values");
    sp1_workout_update(&w, 700, 6100, &ended);   /* not < 600: should NOT arm */
    sp1_workout_update(&w, 1900, 6110, &ended);
    CHECK(w.core.count == 0, "retuned arm=600 blocks dip at 700");
    sp1_workout_update(&w, 550, 6200, &ended);   /* arms < 600 */
    sp1_workout_update(&w, 1700, 6210, &ended);  /* not > 1800: stays armed, no count */
    CHECK(w.core.count == 0, "retuned trig=1800 blocks peak at 1700");
    sp1_workout_update(&w, 1900, 6220, &ended);  /* counts */
    CHECK(w.core.count == 1, "retuned 600/1800 counts bounce");
    sp1_workout_update(&w, 550, 6600, &ended);   /* 380 ms < 500 ms lockout */
    sp1_workout_update(&w, 1900, 6610, &ended);
    CHECK(w.core.count == 1, "retuned lockout=500 blocks 390 ms bounce");

    sp1_workout_reset(&w);
    sp1_workout_get_tuning(&w, &arm, &trig, &lock);
    CHECK(arm == 600 && trig == 1800 && lock == 500 && w.core.count == 0,
          "reset clears count/stats and keeps volatile tuning");

    sp1_workout_init(&w);
    sp1_workout_get_tuning(&w, &arm, &trig, &lock);
    CHECK(arm == SP1_ARM_MG && trig == SP1_COUNT_MG && lock == SP1_LOCKOUT_MS,
          "boot init restores frozen defaults 800/1400/300");
}

int main(void)
{
    test_packers();
    test_parse_ctrl();
    test_stats_and_tuning();
    printf(failures ? "SP1 CHOWGYM BLE TEST: %d FAILURES\n" : "SP1 CHOWGYM BLE TEST: ALL PASS\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
