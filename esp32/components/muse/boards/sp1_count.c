/* SP1 trampoline bounce counting core + workout state machine.
 * See sp1_count.h. Thresholds/lockout are the frozen v1 recipe. */
#include "sp1_count.h"
#include <stddef.h>

void sp1_count_init(sp1_count_t *s)
{
    *s = (sp1_count_t){ 0 };
}

int32_t sp1_magnitude_mg(int32_t x_mg, int32_t y_mg, int32_t z_mg)
{
    int64_t sq = (int64_t)x_mg * x_mg + (int64_t)y_mg * y_mg + (int64_t)z_mg * z_mg;
    int64_t r = 0;
    /* Integer sqrt; magnitudes here are at most ~7000 mg. */
    while ((r + 1) * (r + 1) <= sq) r++;
    return (int32_t)r;
}

unsigned sp1_count_update(sp1_count_t *s, int32_t mag_mg, uint32_t now_ms,
                          sp1_session_t *ended)
{
    unsigned ev = 0;
    uint16_t arm = s->arm_mg ? s->arm_mg : SP1_ARM_MG;
    uint16_t trig = s->count_mg ? s->count_mg : SP1_COUNT_MG;
    uint16_t lock = s->lockout_ms ? s->lockout_ms : SP1_LOCKOUT_MS;
    if (s->active && now_ms - s->last_count_ms >= SP1_AUTO_END_MS) {
        if (ended) {
            *ended = (sp1_session_t){
                .count = s->count,
                .duration_ms = s->last_count_ms - s->start_ms,
                .peak_mg = s->peak_mg,
                .discarded = s->count < SP1_MIN_SESSION,
            };
        }
        ev |= SP1_EV_SESSION_END;
        sp1_count_init(s);
        /* Preserve volatile tuning across core auto-end reset. */
        s->arm_mg = arm;
        s->count_mg = trig;
        s->lockout_ms = lock;
    }
    if (s->active && mag_mg > s->peak_mg) s->peak_mg = mag_mg;
    /* MVP2c airtime tracking: flight opens when magnitude dips below 0.50 g. */
    if (mag_mg < SP1_AIR_MG && !s->stats.air_active) {
        s->stats.air_active = true;
        s->stats.air_start_ms = now_ms;
    }
    if (mag_mg < arm) {
        s->armed = true;
    } else if (mag_mg > trig && s->armed) {
        /* Any armed peak crossing disarms, counted or lockout-blocked,
         * so ringing after the lockout can't recount without a new dip. */
        s->armed = false;
        if (!s->active || now_ms - s->last_count_ms >= lock) {
            if (!s->active) {
                s->active = true;
                s->start_ms = now_ms;
                s->peak_mg = mag_mg;
            }
            s->count++;
            s->last_count_ms = now_ms;
            ev |= SP1_EV_COUNTED;

            /* MVP2c Stats: airtime + max height (h = g*t^2/8, g=9.81 m/s^2). */
            uint16_t air = 0;
            if (s->stats.air_active) {
                uint32_t dt = now_ms - s->stats.air_start_ms;
                air = dt > 65000u ? 65000u : (uint16_t)dt;
            }
            s->stats.last_airtime_ms = air;
            if (air > s->stats.best_airtime_ms) {
                s->stats.best_airtime_ms = air;
                uint64_t mm = ((uint64_t)9810 * air * air + 4000000ULL) / 8000000ULL;
                s->stats.max_height_mm = mm > 65535ULL ? 65535u : (uint16_t)mm;
            }
            s->stats.air_active = false;
            s->stats.peak_tracking = true;
            s->stats.peak_track_mg = mag_mg;
        }
    }
    if (s->stats.peak_tracking) {
        if (mag_mg > s->stats.peak_track_mg) s->stats.peak_track_mg = mag_mg;
        if (mag_mg < SP1_PEAK_END_MG) {
            uint16_t pk = s->stats.peak_track_mg < 0 ? 0u :
                (s->stats.peak_track_mg > 65535 ? 65535u : (uint16_t)s->stats.peak_track_mg);
            s->stats.last_peak_g_mg = pk;
            if (pk > s->stats.max_peak_g_mg) s->stats.max_peak_g_mg = pk;
            s->stats.peak_tracking = false;
        }
    }
    return ev;
}

/* ---- Workout state machine ---- */

const char *sp1_state_name(sp1_state_t state)
{
    switch (state) {
    case SP1_COUNTING: return "counting";
    case SP1_PAUSED: return "paused";
    default: return "idle";
    }
}

void sp1_workout_init(sp1_workout_t *w)
{
    *w = (sp1_workout_t){ 0 };
    w->state = SP1_IDLE;
    w->arm_mg = SP1_ARM_MG;
    w->count_mg = SP1_COUNT_MG;
    w->lockout_ms = SP1_LOCKOUT_MS;
    w->core.arm_mg = SP1_ARM_MG;
    w->core.count_mg = SP1_COUNT_MG;
    w->core.lockout_ms = SP1_LOCKOUT_MS;
}

void sp1_workout_reset(sp1_workout_t *w)
{
    uint16_t arm = w->arm_mg ? w->arm_mg : SP1_ARM_MG;
    uint16_t trig = w->count_mg ? w->count_mg : SP1_COUNT_MG;
    uint16_t lock = w->lockout_ms ? w->lockout_ms : SP1_LOCKOUT_MS;
    sp1_workout_init(w);
    w->arm_mg = w->core.arm_mg = arm;
    w->count_mg = w->core.count_mg = trig;
    w->lockout_ms = w->core.lockout_ms = lock;
}

void sp1_workout_set_thresholds(sp1_workout_t *w, uint16_t arm_mg, uint16_t count_mg)
{
    w->arm_mg = w->core.arm_mg = arm_mg;
    w->count_mg = w->core.count_mg = count_mg;
}

void sp1_workout_set_lockout(sp1_workout_t *w, uint16_t lockout_ms)
{
    w->lockout_ms = w->core.lockout_ms = lockout_ms;
}

void sp1_workout_get_tuning(const sp1_workout_t *w, uint16_t *arm_mg,
                            uint16_t *count_mg, uint16_t *lockout_ms)
{
    if (arm_mg) *arm_mg = w->arm_mg ? w->arm_mg : SP1_ARM_MG;
    if (count_mg) *count_mg = w->count_mg ? w->count_mg : SP1_COUNT_MG;
    if (lockout_ms) *lockout_ms = w->lockout_ms ? w->lockout_ms : SP1_LOCKOUT_MS;
}

uint32_t sp1_workout_elapsed_ms(const sp1_workout_t *w, uint32_t now_ms)
{
    uint32_t e = w->accum_ms;
    if (w->state == SP1_COUNTING) e += now_ms - w->segment_start_ms;
    return e;
}

bool sp1_workout_start(sp1_workout_t *w, uint32_t now_ms)
{
    if (w->state != SP1_IDLE) return false;
    uint16_t arm = w->arm_mg ? w->arm_mg : SP1_ARM_MG;
    uint16_t trig = w->count_mg ? w->count_mg : SP1_COUNT_MG;
    uint16_t lock = w->lockout_ms ? w->lockout_ms : SP1_LOCKOUT_MS;
    sp1_count_init(&w->core);
    w->arm_mg = w->core.arm_mg = arm;
    w->count_mg = w->core.count_mg = trig;
    w->lockout_ms = w->core.lockout_ms = lock;
    w->accum_ms = 0;
    w->last_bounce_elapsed_ms = 0;
    w->segment_start_ms = now_ms;
    w->last_activity_ms = now_ms;
    w->state = SP1_COUNTING;
    return true;
}

bool sp1_workout_pause(sp1_workout_t *w, uint32_t now_ms)
{
    if (w->state != SP1_COUNTING) return false;
    w->accum_ms += now_ms - w->segment_start_ms;
    w->paused_at_ms = now_ms;
    w->core.armed = false;  /* handling while paused must not pre-arm */
    w->core.stats.air_active = false;
    w->core.stats.peak_tracking = false;
    w->state = SP1_PAUSED;
    return true;
}

bool sp1_workout_resume(sp1_workout_t *w, uint32_t now_ms)
{
    if (w->state != SP1_PAUSED) return false;
    /* Shift core timestamps past the pause so its auto-end/lockout
     * arithmetic sees counting time only. */
    uint32_t shift = now_ms - w->paused_at_ms;
    if (w->core.active) {
        w->core.start_ms += shift;
        w->core.last_count_ms += shift;
    }
    w->core.armed = false;
    w->core.stats.air_active = false;
    w->core.stats.peak_tracking = false;
    w->segment_start_ms = now_ms;
    w->last_activity_ms = now_ms;  /* quiet timer restarts on resume */
    w->state = SP1_COUNTING;
    return true;
}

static void finish(sp1_workout_t *w, uint32_t duration_ms, sp1_session_t *ended)
{
    if (ended) {
        *ended = (sp1_session_t){
            .count = w->core.count,
            .duration_ms = duration_ms,
            .peak_mg = w->core.peak_mg,
            .discarded = w->core.count < SP1_MIN_SESSION,
        };
    }
    sp1_workout_reset(w);
}

bool sp1_workout_stop(sp1_workout_t *w, uint32_t now_ms, sp1_session_t *ended)
{
    if (w->state == SP1_IDLE) return false;
    finish(w, sp1_workout_elapsed_ms(w, now_ms), ended);
    return true;
}

unsigned sp1_workout_update(sp1_workout_t *w, int32_t mag_mg, uint32_t now_ms,
                            sp1_session_t *ended)
{
    if (w->state != SP1_COUNTING) return 0;
    if (now_ms - w->last_activity_ms >= SP1_AUTO_END_MS) {
        /* Duration excludes the 20 s quiet tail. The triggering sample
         * is handling motion after the set: do not process it. */
        uint32_t duration = w->accum_ms +
            (w->last_activity_ms - w->segment_start_ms);
        finish(w, duration, ended);
        return SP1_EV_SESSION_END;
    }
    unsigned ev = sp1_count_update(&w->core, mag_mg, now_ms, NULL);
    if (ev & SP1_EV_COUNTED) {
        w->last_activity_ms = now_ms;
        w->last_bounce_elapsed_ms = sp1_workout_elapsed_ms(w, now_ms);
    }
    /* Core auto-end cannot fire first: wrapper threshold is <= core's
     * (last_activity is start or last count). Guard anyway. */
    if (ev & SP1_EV_SESSION_END) {
        finish(w, sp1_workout_elapsed_ms(w, now_ms), ended);
        return SP1_EV_SESSION_END;
    }
    return ev;
}
