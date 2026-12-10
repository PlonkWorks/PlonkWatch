// raise_detector: "did you just lift your wrist to look at the watch?"
//
// Pure C, no ESP-IDF: it's unit-tested on the PC against real recordings of
// Aaron's wrist (test/host/raise_recordings.h). Feed it accelerometer samples
// one at a time; it says when a raise has happened.
//
// The axes, as measured on the watch (left wrist, 2026-11-13):
//
//   x  along the forearm. +x points toward the HAND. So:
//        arm hanging down            x ≈ -1000 mg
//        forearm flat (desk, typing) x ≈  -200 mg
//        looking at the watch        x ≈  +500 … +850 mg  (hand above elbow)
//   y  across the wrist: rolls the face sideways (typing and "lazy tilts"
//      swing it by ±400 mg)
//   z  through the face: about -1000 mg with the face pointing at the sky,
//      about -300 … -800 mg when tipped toward your eyes
//
// The rule (tuned on the recording; see raise_detector.c for the numbers):
//   1. the arm was DOWN (x <= RAISE_X_DOWN_MG) within the last 2 seconds, and
//   2. it's now in the LOOKING pose: hand above elbow (x high), face up-ish
//      (z negative), not rolled sideways (|y| small),
//   3. held there for RAISE_HOLD_SAMPLES samples in a row (~190 ms).
//
// What it deliberately does NOT catch: a "lazy tilt" (rolling the wrist while
// it rests on the desk). In the data that looks exactly like typing, so
// catching it would wake the screen while you type. Tap to wake covers that.
//
// Only tuned for the LEFT wrist: on the right wrist x would point the other way.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool    arm_was_down;        // has the arm been down since the last raise?
    int64_t arm_down_ms;         // ...and when, most recently
    int     looking_samples;     // how many samples in a row in the looking pose
    int64_t last_raise_ms;       // when we last reported a raise
    bool    raised_before;       // has last_raise_ms been set?
} raise_detector_t;

// Start fresh: no history.
void raise_detector_init(raise_detector_t *detector);

// One accelerometer sample: when it was taken (any millisecond clock that only
// goes forward, e.g. uptime) and the three axes in milli-g. Returns true
// exactly once per raise, on the sample that completes it.
bool raise_detector_feed(raise_detector_t *detector, int64_t time_ms, int x_mg, int y_mg, int z_mg);

// The reverse, for a screen that a raise turned on: "you've put your arm down
// again", so the screen can go off without waiting for its timeout.
// Down means the same as rule 1 above (x <= RAISE_X_DOWN_MG: hanging, or flat
// on the desk), held for LOWER_HOLD_SAMPLES samples in a row (~140 ms), so a
// wobble while looking doesn't count.
typedef struct {
    int down_samples;   // how many samples in a row with the arm down
} lower_detector_t;

void lower_detector_init(lower_detector_t *detector);

// One sample's x axis (milli-g). Returns true once the arm has been down long enough.
bool lower_detector_feed(lower_detector_t *detector, int x_mg);
