/* Host test for the SP1 counting core. Build/run:
 *   cc -std=c11 -Wall -Wextra -o /tmp/sp1_count_test sp1_count.c sp1_count_test.c
 *   /tmp/sp1_count_test
 * Synthetic traces at 100 Hz (10 ms steps). */
#include <stdio.h>
#include <stdlib.h>
#include "sp1_count.h"
#include "sp1_gesture.h"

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

    /* ---- Workout state machine (slice 3) ---- */
    sp1_workout_t w;
    /* Idle handling never counts. */
    sp1_workout_init(&w); t = 400000;
    for (int i = 0; i < 11; i++) {
        sp1_workout_update(&w, 500, t, &ended); t += 10;
        sp1_workout_update(&w, 2000, t, &ended); t += 490;
    }
    CHECK(w.core.count == 0 && w.state == SP1_IDLE, "idle handling does not count");
    CHECK(!sp1_workout_pause(&w, t) && !sp1_workout_resume(&w, t) &&
          !sp1_workout_stop(&w, t, &ended), "idle pause/resume/stop rejected");

    /* Start, 6 bounces, pause (handling ignored), resume, 5 more, stop. */
    CHECK(sp1_workout_start(&w, t), "start from idle");
    CHECK(!sp1_workout_start(&w, t), "double start rejected");
    uint32_t t_start = t;
    for (int i = 0; i < 6; i++) {
        sp1_workout_update(&w, 500, t, &ended); t += 10;
        sp1_workout_update(&w, 2000, t, &ended); t += 490;
    }
    CHECK(w.core.count == 6, "6 counted while counting");
    CHECK(sp1_workout_pause(&w, t), "pause");
    uint32_t elapsed_at_pause = sp1_workout_elapsed_ms(&w, t);
    t += 60000;  /* a minute paused, handling the puck */
    for (int i = 0; i < 11; i++) {
        sp1_workout_update(&w, 500, t, &ended); t += 10;
        sp1_workout_update(&w, 2000, t, &ended); t += 490;
    }
    CHECK(w.core.count == 6, "paused handling does not count");
    CHECK(sp1_workout_elapsed_ms(&w, t) == elapsed_at_pause,
          "elapsed frozen while paused");
    CHECK(sp1_workout_resume(&w, t), "resume after long pause");
    for (int i = 0; i < 5; i++) {
        sp1_workout_update(&w, 500, t, &ended); t += 10;
        sp1_workout_update(&w, 2000, t, &ended); t += 490;
    }
    CHECK(w.core.count == 11, "11 total after resume");
    CHECK(sp1_workout_stop(&w, t, &ended), "stop");
    CHECK(ended.count == 11 && !ended.discarded && w.state == SP1_IDLE,
          "stop summary 11 kept, back to idle");
    (void)t_start;
    CHECK(ended.duration_ms == 5500, "duration 3s + 2.5s, pause excluded");

    /* Auto-end inside a started session, incl. zero-bounce start. */
    sp1_workout_init(&w); t = 600000;
    sp1_workout_start(&w, t);
    ev = sp1_workout_update(&w, 1000, t + SP1_AUTO_END_MS, &ended);
    CHECK((ev & SP1_EV_SESSION_END) && ended.count == 0 && ended.discarded &&
          w.state == SP1_IDLE, "zero-bounce session auto-ends discarded");
    sp1_workout_start(&w, t);
    for (int i = 0; i < 7; i++) {
        sp1_workout_update(&w, 500, t, &ended); t += 10;
        sp1_workout_update(&w, 2000, t, &ended); t += 490;
    }
    ev = sp1_workout_update(&w, 2000, t + SP1_AUTO_END_MS, &ended);
    CHECK((ev & SP1_EV_SESSION_END) && ended.count == 7 && !ended.discarded,
          "auto-end keeps 7, handling sample not counted");


    /* Gesture classifier (picker carousel + card dismiss). */
    CHECK(sp1_gesture_classify(5, -120, 300) == SP1_GESTURE_SWIPE_UP,
          "swipe up");
    CHECK(sp1_gesture_classify(-8, 90, 250) == SP1_GESTURE_SWIPE_DOWN,
          "swipe down");
    CHECK(sp1_gesture_classify(-120, 8, 300) == SP1_GESTURE_SWIPE_LEFT,
          "swipe left");
    CHECK(sp1_gesture_classify(120, -20, 300) == SP1_GESTURE_SWIPE_RIGHT,
          "swipe right");
    CHECK(sp1_gesture_classify(3, -4, 120) == SP1_GESTURE_TAP, "tap");
    CHECK(sp1_gesture_classify(0, -59, 300) == SP1_GESTURE_NONE,
          "59px up is not a swipe");
    CHECK(sp1_gesture_classify(0, -60, 800) == SP1_GESTURE_SWIPE_UP,
          "60px/800ms boundary swipe");
    CHECK(sp1_gesture_classify(0, -120, 801) == SP1_GESTURE_NONE,
          "slow drag is not a swipe");
    CHECK(sp1_gesture_classify(120, -90, 300) == SP1_GESTURE_SWIPE_RIGHT,
          "horizontal-dominant is a horizontal swipe");
    CHECK(sp1_gesture_classify(0, 120, 300) != SP1_GESTURE_TAP,
          "swipe never also taps");
    CHECK(sp1_gesture_classify(25, 0, 200) == SP1_GESTURE_NONE,
          "25px drift is not a tap");
    CHECK(sp1_gesture_classify(0, 0, 900) == SP1_GESTURE_NONE,
          "long hold is not a tap");

    printf(failures ? "SP1 COUNT TEST: %d FAILURES\n" : "SP1 COUNT TEST: ALL PASS\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
