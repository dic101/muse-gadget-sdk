/* SP1 trampoline bounce counting core: pure logic, no ESP dependencies.
 * Frozen v1 recipe (puck-lab CONTEXT.md, do not retune): accel magnitude,
 * arm < 0.80 g, count > 1.40 g, 300 ms lockout, 20 s quiet auto-end,
 * sessions with < 5 bounces discarded. All magnitudes in milli-g. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SP1_ARM_MG 800
#define SP1_COUNT_MG 1400
#define SP1_LOCKOUT_MS 300
#define SP1_AUTO_END_MS 20000
#define SP1_MIN_SESSION 5

typedef struct {
    uint32_t count;
    uint32_t duration_ms;   /* first to last counted bounce */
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
} sp1_count_t;

/* Event flags returned by sp1_count_update(). */
#define SP1_EV_COUNTED 1u        /* a bounce was counted this sample */
#define SP1_EV_SESSION_END 2u    /* session auto-ended; summary filled */

void sp1_count_init(sp1_count_t *s);
int32_t sp1_magnitude_mg(int32_t x_mg, int32_t y_mg, int32_t z_mg);
/* Feed one magnitude sample. On SP1_EV_SESSION_END, *ended (if non-NULL)
 * holds the finished session; the same sample is then processed fresh. */
unsigned sp1_count_update(sp1_count_t *s, int32_t mag_mg, uint32_t now_ms,
                          sp1_session_t *ended);
