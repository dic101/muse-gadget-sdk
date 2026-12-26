/* SP1 trampoline bounce counting core: pure logic, no ESP dependencies.
 * Frozen v1 recipe (puck-lab CONTEXT.md, do not retune): accel magnitude,
 * arm < 0.80 g, count > 1.40 g, 300 ms lockout, 20 s quiet auto-end,
 * sessions with < 5 bounces discarded. All magnitudes in milli-g.
 * Slice 3 adds the workout state machine (idle/counting/paused) around
 * the core: samples only count in the counting state, so handling the
 * puck while idle or paused never accumulates. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SP1_ARM_MG 800
#define SP1_COUNT_MG 1400
#define SP1_LOCKOUT_MS 300
#define SP1_AUTO_END_MS 20000
#define SP1_MIN_SESSION 5

/* Frozen MVP2c telemetry + pause constants (puck-lab trampoline-mvp2-ble.ino). */
#define SP1_AIR_MG 500
#define SP1_PEAK_END_MG 1200
#define SP1_PAUSE_AUTO_END_MS (10u * 60u * 1000u)

typedef struct {
    uint16_t last_airtime_ms;
    uint16_t last_peak_g_mg;
    uint16_t max_height_mm;
    uint16_t max_peak_g_mg;
    uint16_t best_airtime_ms;
    bool air_active;
    uint32_t air_start_ms;
    bool peak_tracking;
    int32_t peak_track_mg;
} sp1_stats_t;

typedef struct {
    uint32_t count;
    uint32_t duration_ms;   /* workout elapsed (excl. pause, excl. quiet tail) */
    int32_t peak_mg;
    bool discarded;         /* count < SP1_MIN_SESSION */
} sp1_session_t;

typedef struct {
    bool armed;
    bool active;
    uint32_t count;
    uint32_t start_ms;
    uint32_t last_count_ms;
    int32_t peak_mg;
    /* Volatile runtime tuning (0 = frozen default). Never persisted. */
    uint16_t arm_mg;
    uint16_t count_mg;
    uint16_t lockout_ms;
    sp1_stats_t stats;
} sp1_count_t;

/* Event flags returned by the update functions. */
#define SP1_EV_COUNTED 1u        /* a bounce was counted this sample */
#define SP1_EV_SESSION_END 2u    /* session ended; summary filled */

void sp1_count_init(sp1_count_t *s);
int32_t sp1_magnitude_mg(int32_t x_mg, int32_t y_mg, int32_t z_mg);
/* Feed one magnitude sample. On SP1_EV_SESSION_END, *ended (if non-NULL)
 * holds the finished session; the same sample is then processed fresh. */
unsigned sp1_count_update(sp1_count_t *s, int32_t mag_mg, uint32_t now_ms,
                          sp1_session_t *ended);

/* ---- Workout state machine (slice 3) ---- */
typedef enum {
    SP1_IDLE = 0,
    SP1_COUNTING = 1,
    SP1_PAUSED = 2,
} sp1_state_t;

typedef struct {
    sp1_count_t core;
    sp1_state_t state;
    uint32_t accum_ms;          /* elapsed from finished counting segments */
    uint32_t segment_start_ms;  /* start of the current counting segment */
    uint32_t paused_at_ms;
    uint32_t last_activity_ms;  /* session start or last counted bounce */
    uint32_t last_bounce_elapsed_ms; /* counting elapsed at last bounce */
    /* Volatile runtime tuning (preserved across sessions, reset on boot). */
    uint16_t arm_mg;
    uint16_t count_mg;
    uint16_t lockout_ms;
} sp1_workout_t;

void sp1_workout_init(sp1_workout_t *w);
/* Reset workout to IDLE (clears count/stats/elapsed), preserving volatile tuning. */
void sp1_workout_reset(sp1_workout_t *w);
/* Update volatile runtime tuning (caller validates ranges). */
void sp1_workout_set_thresholds(sp1_workout_t *w, uint16_t arm_mg, uint16_t count_mg);
void sp1_workout_set_lockout(sp1_workout_t *w, uint16_t lockout_ms);
void sp1_workout_get_tuning(const sp1_workout_t *w, uint16_t *arm_mg,
                            uint16_t *count_mg, uint16_t *lockout_ms);
/* idle -> counting. False if not idle. */
bool sp1_workout_start(sp1_workout_t *w, uint32_t now_ms);
/* counting -> paused. False if not counting. */
bool sp1_workout_pause(sp1_workout_t *w, uint32_t now_ms);
/* paused -> counting. False if not paused. Quiet timer restarts. */
bool sp1_workout_resume(sp1_workout_t *w, uint32_t now_ms);
/* counting/paused -> idle, filling *ended. False if idle. */
bool sp1_workout_stop(sp1_workout_t *w, uint32_t now_ms, sp1_session_t *ended);
/* Feed one sample. Idle/paused samples never count. In counting, 20 s
 * without a counted bounce (from start or last bounce) auto-ends. */
unsigned sp1_workout_update(sp1_workout_t *w, int32_t mag_mg, uint32_t now_ms,
                            sp1_session_t *ended);
/* Elapsed workout time excluding pauses. */
uint32_t sp1_workout_elapsed_ms(const sp1_workout_t *w, uint32_t now_ms);
const char *sp1_state_name(sp1_state_t state);
