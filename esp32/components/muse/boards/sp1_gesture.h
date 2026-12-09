/* SP1 touch gesture classifier: pure logic, no ESP/LVGL dependencies.
 * Slice 3.1 (Dave 2026-12-09: swipe is the long-term start/stop):
 * swipe up from the idle bottom-edge strip starts a workout, swipe
 * down on the workout overlay stops it, tap on the overlay toggles
 * pause/resume. Thresholds sized for the 368x448 AMOLED. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#define SP1_GESTURE_SWIPE_MIN_PX 60    /* vertical travel for a swipe */
#define SP1_GESTURE_SWIPE_MAX_MS 800   /* slower than this is a drag */
#define SP1_GESTURE_TAP_MAX_PX 20      /* tap stays inside this box */
#define SP1_GESTURE_TAP_MAX_MS 500
/* Idle start strip height at the screen bottom edge. A catcher there
 * (not full-screen) keeps stock touch intact: face tap/hold-PTT and
 * the vertical volume drag everywhere above the strip. */
#define SP1_GESTURE_EDGE_STRIP_PX 72

typedef enum {
    SP1_GESTURE_NONE = 0,
    SP1_GESTURE_TAP,
    SP1_GESTURE_SWIPE_UP,
    SP1_GESTURE_SWIPE_DOWN,
} sp1_gesture_t;

static inline sp1_gesture_t sp1_gesture_classify(int dx, int dy,
                                                 uint32_t dt_ms)
{
    int adx = abs(dx), ady = abs(dy);
    if (ady >= SP1_GESTURE_SWIPE_MIN_PX && ady > adx &&
        dt_ms <= SP1_GESTURE_SWIPE_MAX_MS)
        return dy < 0 ? SP1_GESTURE_SWIPE_UP : SP1_GESTURE_SWIPE_DOWN;
    if (adx <= SP1_GESTURE_TAP_MAX_PX && ady <= SP1_GESTURE_TAP_MAX_PX &&
        dt_ms <= SP1_GESTURE_TAP_MAX_MS)
        return SP1_GESTURE_TAP;
    return SP1_GESTURE_NONE;
}

static inline const char *sp1_gesture_name(sp1_gesture_t g)
{
    switch (g) {
    case SP1_GESTURE_TAP: return "tap";
    case SP1_GESTURE_SWIPE_UP: return "swipe-up";
    case SP1_GESTURE_SWIPE_DOWN: return "swipe-down";
    default: return "none";
    }
}
