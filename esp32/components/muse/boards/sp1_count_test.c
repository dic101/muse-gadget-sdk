/* Host test for the SP1 counting core. Build/run:
 *   cc -std=c11 -Wall -Wextra -o /tmp/sp1_count_test sp1_count.c sp1_count_test.c
 *   /tmp/sp1_count_test
 * Synthetic traces at 100 Hz (10 ms steps). */
#include <stdio.h>
#include <stdlib.h>
#include "sp1_count.h"

static int failures;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); failures++; } \
    else printf("ok: %s\n", msg); } while (0)

/* One bounce: dip to 500 mg (airborne), peak 2000 mg (landing), rest 1000. */
static unsigned bounce(sp1_count_t *s, uint32_t *t, sp1_session_t *ended)
{
    unsigned ev = 0;
    ev |= sp1_count_update(s, 500, *t, ended); *t += 10;
    ev |= sp1_count_update(s, 2000, *t, ended); *t += 10;
    for (int i = 0; i < 48; i++) { ev |= sp1_count_update(s, 1000, *t, ended); *t += 10; }
    return ev;   /* 500 ms per bounce */
}

int main(void)
{
    CHECK(sp1_magnitude_mg(0, 0, 1000) == 1000, "magnitude rest 1g");
    CHECK(sp1_magnitude_mg(600, 800, 0) == 1000, "magnitude 3-4-5");

    sp1_count_t s; sp1_session_t ended; uint32_t t = 0;
    sp1_count_init(&s);
    /* Rest: never counts (no dip, no peak). */
    for (int i = 0; i < 200; i++) { sp1_count_update(&s, 1000, t, &ended); t += 10; }
    CHECK(s.count == 0 && !s.active, "rest does not count");
    /* Peak without dip: not armed, no count. */
    sp1_count_update(&s, 2500, t, &ended); t += 10;
    CHECK(s.count == 0, "peak without arm dip does not count");
    /* Frame-leg style: dips but peaks stay under 1.40 g. */
    for (int i = 0; i < 5; i++) {
        sp1_count_update(&s, 600, t, &ended); t += 10;
        sp1_count_update(&s, 1200, t, &ended); t += 490;
    }
    CHECK(s.count == 0, "sub-threshold peaks rejected");

    /* 11 hand slaps. */
    sp1_count_init(&s); t = 100000;
    for (int i = 0; i < 11; i++) bounce(&s, &t, &ended);
    CHECK(s.count == 11, "11 bounces counted");
    /* Quiet 20 s: auto-end, session kept. */
    unsigned ev = sp1_count_update(&s, 1000, t + SP1_AUTO_END_MS, &ended);
    CHECK(ev & SP1_EV_SESSION_END, "auto-end after 20s quiet");
    CHECK(ended.count == 11 && !ended.discarded && ended.peak_mg == 2000,
          "session summary 11, kept, peak 2g");
    CHECK(ended.duration_ms == 5000, "duration first-to-last 5s");

    /* Lockout: dip+peak 100 ms after a count is blocked, and ringing
     * peak after lockout without a new dip does not recount. */
    sp1_count_init(&s); t = 200000;
    bounce(&s, &t, &ended);                       /* count 1 at t-490 */
    uint32_t t1 = t - 490;
    sp1_count_update(&s, 500, t1 + 100, &ended);
    sp1_count_update(&s, 2000, t1 + 110, &ended); /* inside lockout */
    CHECK(s.count == 1, "lockout blocks recount at 110ms");
    sp1_count_update(&s, 2000, t1 + 400, &ended); /* ringing, no new dip */
    CHECK(s.count == 1, "ringing peak without dip does not recount");
    sp1_count_update(&s, 500, t1 + 500, &ended);
    sp1_count_update(&s, 2000, t1 + 510, &ended);
    CHECK(s.count == 2, "dip+peak after lockout counts");

    /* Discard: 3 bounces then quiet. */
    sp1_count_init(&s); t = 300000;
    for (int i = 0; i < 3; i++) bounce(&s, &t, &ended);
    ev = sp1_count_update(&s, 1000, t + SP1_AUTO_END_MS, &ended);
    CHECK((ev & SP1_EV_SESSION_END) && ended.count == 3 && ended.discarded,
          "session <5 discarded");

    printf(failures ? "SP1 COUNT TEST: %d FAILURES\n" : "SP1 COUNT TEST: ALL PASS\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
