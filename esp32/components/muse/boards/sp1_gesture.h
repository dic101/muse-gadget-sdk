/* SP1 touch gesture classifier: pure logic, no ESP/LVGL dependencies.
 * Used by the athlete picker (swipe left/right to change athlete, swipe
 * down to cancel) and the display cards (tap or swipe down dismiss).
 * Thresholds sized for the 368x448 AMOLED. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#define SP1_GESTURE_SWIPE_MIN_PX 60    /* travel for a swipe */
#define SP1_GESTURE_SWIPE_MAX_MS 800   /* slower than this is a drag */
#define SP1_GESTURE_TAP_MAX_PX 20      /* tap stays inside this box */
#define SP1_GESTURE_TAP_MAX_MS 500

typedef enum {
    SP1_GESTURE_NONE = 0,
    SP1_GESTURE_TAP,
    SP1_GESTURE_SWIPE_UP,
    SP1_GESTURE_SWIPE_DOWN,
    SP1_GESTURE_SWIPE_LEFT,
    SP1_GESTURE_SWIPE_RIGHT,
} sp1_gesture_t;

static inline sp1_gesture_t sp1_gesture_classify(int dx, int dy,
                                                 uint32_t dt_ms)
{
    int adx = abs(dx), ady = abs(dy);
    if (adx >= SP1_GESTURE_SWIPE_MIN_PX && adx > ady &&
        dt_ms <= SP1_GESTURE_SWIPE_MAX_MS)
        return dx < 0 ? SP1_GESTURE_SWIPE_LEFT : SP1_GESTURE_SWIPE_RIGHT;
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
    case SP1_GESTURE_SWIPE_LEFT: return "swipe-left";
    case SP1_GESTURE_SWIPE_RIGHT: return "swipe-right";
    default: return "none";
    }
}
