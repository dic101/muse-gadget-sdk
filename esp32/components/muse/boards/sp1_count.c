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
    }
    if (s->active && mag_mg > s->peak_mg) s->peak_mg = mag_mg;
    if (mag_mg < SP1_ARM_MG) {
        s->armed = true;
    } else if (mag_mg > SP1_COUNT_MG && s->armed) {
        /* Any armed peak crossing disarms, counted or lockout-blocked,
         * so ringing after the lockout can't recount without a new dip. */
        s->armed = false;
        if (!s->active || now_ms - s->last_count_ms >= SP1_LOCKOUT_MS) {
            if (!s->active) {
                s->active = true;
                s->start_ms = now_ms;
                s->peak_mg = mag_mg;
            }
            s->count++;
            s->last_count_ms = now_ms;
            ev |= SP1_EV_COUNTED;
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
    sp1_count_init(&w->core);
    w->accum_ms = 0;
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
    sp1_workout_init(w);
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
    if (ev & SP1_EV_COUNTED) w->last_activity_ms = now_ms;
    /* Core auto-end cannot fire first: wrapper threshold is <= core's
     * (last_activity is start or last count). Guard anyway. */
    if (ev & SP1_EV_SESSION_END) {
        finish(w, sp1_workout_elapsed_ms(w, now_ms), ended);
        return SP1_EV_SESSION_END;
    }
    return ev;
}
