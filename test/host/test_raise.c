// Host-side tests for the raise-to-wake detector (components/power), replayed
// against REAL recordings of Aaron's left wrist (raise_recordings.h), plus a
// few hand-made edge cases.
//
//   make -C test/host        (builds and runs; exit code 0 = all passed)

#include <stdbool.h>
#include <stdio.h>

#include "check.h"
#include "raise_detector.h"
#include "raise_recordings.h"

#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

// Feed a whole recording through a fresh detector; return how many raises it saw.
static int count_raises(const recorded_sample_t *samples, size_t count)
{
    raise_detector_t detector;
    raise_detector_init(&detector);
    int raises = 0;
    for (size_t i = 0; i < count; i++) {
        if (raise_detector_feed(&detector, samples[i].ms, samples[i].x, samples[i].y, samples[i].z)) {
            raises++;
        }
    }
    return raises;
}

static void test_recordings(void)
{
    printf("recordings: raises wake, everything else doesn't\n");

    // Aaron did 8 raises, quicker than one every 5 s, sometimes dipping back
    // towards "down" mid-raise, so a few count twice. Extra detections while
    // the screen is already on are harmless; MISSING one isn't.
    const int raises = count_raises(RAISES, COUNT_OF(RAISES));
    printf("  RAISES: %d detected (8 performed)\n", raises);
    CHECK(raises >= 8);
    CHECK(raises <= 12);

    CHECK(count_raises(TYPING, COUNT_OF(TYPING)) == 0);
    CHECK(count_raises(REACHES, COUNT_OF(REACHES)) == 0);
    CHECK(count_raises(ARM_SIDE_BACK, COUNT_OF(ARM_SIDE_BACK)) == 0);
    CHECK(count_raises(DESK_STILL, COUNT_OF(DESK_STILL)) == 0);

    // A known limitation, kept as a test so a change to it is deliberate:
    // lazy tilts look like typing, so they don't wake (Tap to wake covers them).
    CHECK(count_raises(LAZY_TILTS, COUNT_OF(LAZY_TILTS)) == 0);
}

// Hand-made samples, 48 ms apart (21 Hz).
#define SAMPLE_MS 48

static void test_edge_cases(void)
{
    printf("edge cases\n");
    raise_detector_t detector;

    // Down, then looking for 4 samples: fires on the 4th, exactly once.
    raise_detector_init(&detector);
    int64_t t = 0;
    CHECK(!raise_detector_feed(&detector, t, -900, 0, -300));              // arm down
    for (int i = 1; i <= 3; i++) {
        CHECK(!raise_detector_feed(&detector, t += SAMPLE_MS, 700, 0, -600));
    }
    CHECK(raise_detector_feed(&detector, t += SAMPLE_MS, 700, 0, -600));    // 4th: raise!
    CHECK(!raise_detector_feed(&detector, t += SAMPLE_MS, 700, 0, -600));   // still there: not again

    // Already looking, never "down": no raise (e.g. it booted held up).
    raise_detector_init(&detector);
    t = 0;
    int fired = 0;
    for (int i = 0; i < 20; i++) {
        fired += raise_detector_feed(&detector, t += SAMPLE_MS, 700, 0, -600);
    }
    CHECK(fired == 0);

    // Down too long ago (more than 2 s before looking): no raise.
    raise_detector_init(&detector);
    raise_detector_feed(&detector, 0, -900, 0, -300);
    t = 2500;
    fired = 0;
    for (int i = 0; i < 6; i++) {
        fired += raise_detector_feed(&detector, t += SAMPLE_MS, 700, 0, -600);
    }
    CHECK(fired == 0);

    // Rolled sideways (|y| big) or face pointing away (z positive): not looking.
    raise_detector_init(&detector);
    raise_detector_feed(&detector, 0, -900, 0, -300);
    t = 0;
    fired = 0;
    for (int i = 0; i < 6; i++) {
        fired += raise_detector_feed(&detector, t += SAMPLE_MS, 700, 600, -600);   // rolled
    }
    for (int i = 0; i < 6; i++) {
        fired += raise_detector_feed(&detector, t += SAMPLE_MS, 700, 0, 300);      // face away
    }
    CHECK(fired == 0);

    // Two separate raises, each from "down", fire twice.
    raise_detector_init(&detector);
    t = 0;
    fired = 0;
    for (int raise = 0; raise < 2; raise++) {
        fired += raise_detector_feed(&detector, t += 2000, -900, 0, -300);
        for (int i = 0; i < 6; i++) {
            fired += raise_detector_feed(&detector, t += SAMPLE_MS, 700, 0, -600);
        }
    }
    CHECK(fired == 2);
}

// Replay like the watch does: after a raise turns the screen on, watch for
// the arm going down again. Returns how many times it did.
static int count_lowerings_after_raises(const recorded_sample_t *samples, size_t count)
{
    raise_detector_t raise;
    lower_detector_t lower;
    raise_detector_init(&raise);
    bool screen_on = false;
    int lowerings = 0;
    for (size_t i = 0; i < count; i++) {
        if (raise_detector_feed(&raise, samples[i].ms, samples[i].x, samples[i].y, samples[i].z)) {
            screen_on = true;
            lower_detector_init(&lower);
        } else if (screen_on && lower_detector_feed(&lower, samples[i].x)) {
            screen_on = false;
            lowerings++;
        }
    }
    return lowerings;
}

static void test_lowering(void)
{
    printf("lowering: the arm going down after a raise turns the screen off\n");

    // Each of the 8 recorded raises ends with the arm lowered again.
    const int lowerings = count_lowerings_after_raises(RAISES, COUNT_OF(RAISES));
    printf("  RAISES: %d lowerings detected (8 performed)\n", lowerings);
    CHECK(lowerings >= 8);

    // Held in the looking pose: never "lowered", however long.
    lower_detector_t lower;
    lower_detector_init(&lower);
    bool fired = false;
    for (int i = 0; i < 200; i++) {
        fired |= lower_detector_feed(&lower, 600);
    }
    CHECK(!fired);

    // A single dip (a wobble) doesn't count; three samples in a row do.
    lower_detector_init(&lower);
    CHECK(!lower_detector_feed(&lower, 50));
    CHECK(!lower_detector_feed(&lower, 600));
    CHECK(!lower_detector_feed(&lower, 50));
    CHECK(!lower_detector_feed(&lower, 50));
    CHECK(lower_detector_feed(&lower, 50));
}

int main(void)
{
    test_recordings();
    test_edge_cases();
    test_lowering();

    printf("\n%d checks, %d failed\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
