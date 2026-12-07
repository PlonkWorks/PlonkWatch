#include "raise_detector.h"

#include <stdlib.h>

// The numbers, from Aaron's recording (2026-11-13, left wrist, 21 Hz).
// Raises peaked at x = +500 … +870 mg; typing, lazy tilts and reaching never
// went above x = +300 mg. A replay of the whole recording with these values
// caught every raise and woke on nothing else (test/host/test_raise.c).

// Looking pose: hand clearly above the elbow...
#define RAISE_X_LOOKING_MG     400
// ...face pointing up-ish, toward your eyes (raises measured -300 … -820)...
#define RAISE_Z_FACE_UP_MG    (-200)
// ...and not rolled sideways (raises measured |y| <= 160).
#define RAISE_Y_MAX_ROLL_MG    400

// "Arm down": anything from hanging (-1000) to flat on the desk (-200 … +100).
#define RAISE_X_DOWN_MG        100
// The raise must start from "arm down" this recently. Real raises took
// 0.3 … 1 s from leaving "down" to settling in the looking pose.
#define RAISE_DOWN_MEMORY_MS   2000

// Samples in a row in the looking pose: 4 at 21 Hz ≈ 190 ms. 3, 4 and 5 all
// gave the same result on the recording; 4 keeps a margin and still feels quick.
#define RAISE_HOLD_SAMPLES     4

// After reporting a raise, ignore the same pose for this long, so one raise is
// reported once even if the arm wobbles in and out of the looking pose.
#define RAISE_REPEAT_GAP_MS    1500

// Arm down for this many samples in a row: 3 at 21 Hz ≈ 140 ms.
#define LOWER_HOLD_SAMPLES     3

void raise_detector_init(raise_detector_t *detector)
{
    detector->arm_was_down = false;
    detector->arm_down_ms = 0;
    detector->looking_samples = 0;
    detector->last_raise_ms = 0;
    detector->raised_before = false;
}

static bool is_looking_pose(int x_mg, int y_mg, int z_mg)
{
    return x_mg >= RAISE_X_LOOKING_MG && z_mg <= RAISE_Z_FACE_UP_MG && abs(y_mg) <= RAISE_Y_MAX_ROLL_MG;
}

bool raise_detector_feed(raise_detector_t *detector, int64_t time_ms, int x_mg, int y_mg, int z_mg)
{
    // 1. Remember when the arm was last down.
    if (x_mg <= RAISE_X_DOWN_MG) {
        detector->arm_was_down = true;
        detector->arm_down_ms = time_ms;
    }

    // 3. Count how long it's been in the looking pose (2.).
    if (is_looking_pose(x_mg, y_mg, z_mg)) {
        detector->looking_samples++;
    } else {
        detector->looking_samples = 0;
    }

    const bool held_long_enough = detector->looking_samples >= RAISE_HOLD_SAMPLES;
    const bool came_from_down = detector->arm_was_down && time_ms - detector->arm_down_ms <= RAISE_DOWN_MEMORY_MS;
    const bool not_just_reported = !detector->raised_before || time_ms - detector->last_raise_ms > RAISE_REPEAT_GAP_MS;

    if (held_long_enough && came_from_down && not_just_reported) {
        detector->raised_before = true;
        detector->last_raise_ms = time_ms;
        detector->arm_was_down = false;   // the next raise must start from "down" again
        return true;
    }
    return false;
}

void lower_detector_init(lower_detector_t *detector)
{
    detector->down_samples = 0;
}

bool lower_detector_feed(lower_detector_t *detector, int x_mg)
{
    if (x_mg <= RAISE_X_DOWN_MG) {
        detector->down_samples++;
    } else {
        detector->down_samples = 0;
    }
    return detector->down_samples >= LOWER_HOLD_SAMPLES;
}
