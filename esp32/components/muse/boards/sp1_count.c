/* SP1 trampoline bounce counting core. See sp1_count.h. */
#include "sp1_count.h"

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
