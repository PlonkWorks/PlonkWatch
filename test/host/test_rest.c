// Host-side unit tests for rest detection (components/power/rest.c): the watch
// "rests" after 30 minutes without movement, and any movement ends the rest.
//
// The real rest.c runs here on a fake clock. The fake timer refuses the same
// calls ESP-IDF's does (esp_timer.c, v6.0.2): starting a timer that is already
// running, and stopping or RESTARTING one that is not, for example because it
// has fired. That last one is how the watch used to rest only once per boot.

#include <stdbool.h>
#include <stdio.h>

#include "check.h"
#include "esp_timer.h"
#include "rest.h"
#include "screen.h"
#include "watch_events.h"

#define US_PER_MINUTE 60000000LL

// ---------------------------------------------------------------------------
// The fake clock and its one timer
// ---------------------------------------------------------------------------

struct fake_timer {
    esp_timer_create_args_t args;
    bool running;
    int64_t due_us;
};

static struct fake_timer s_timer;
static int64_t s_now_us;

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *timer)
{
    s_timer = (struct fake_timer){ .args = *args };
    *timer = &s_timer;
    return ESP_OK;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t timeout_us)
{
    if (timer->running) {
        return ESP_ERR_INVALID_STATE;
    }
    timer->running = true;
    timer->due_us = s_now_us + (int64_t)timeout_us;
    return ESP_OK;
}

esp_err_t esp_timer_restart(esp_timer_handle_t timer, uint64_t timeout_us)
{
    if (!timer->running) {
        return ESP_ERR_INVALID_STATE;
    }
    timer->due_us = s_now_us + (int64_t)timeout_us;
    return ESP_OK;
}

esp_err_t esp_timer_stop(esp_timer_handle_t timer)
{
    if (!timer->running) {
        return ESP_ERR_INVALID_STATE;
    }
    timer->running = false;
    return ESP_OK;
}

// Let time pass, firing the timer whenever it is due.
static void minutes_pass(int minutes)
{
    const int64_t end_us = s_now_us + minutes * US_PER_MINUTE;
    while (s_timer.running && s_timer.due_us <= end_us) {
        s_now_us = s_timer.due_us;
        s_timer.running = false;   // a one-shot timer has stopped by the time its callback runs
        s_timer.args.callback(s_timer.args.arg);
    }
    s_now_us = end_us;
}

// ---------------------------------------------------------------------------
// The rest of the watch
// ---------------------------------------------------------------------------

static bool s_screen_on;
static int s_rests_started;
static int s_rests_ended;

bool screen_is_on(void)
{
    return s_screen_on;
}

esp_err_t watch_events_post(watch_event_id_t id, const void *data, size_t size)
{
    CHECK(id == WATCH_EVENT_REST_CHANGED);
    CHECK(size == sizeof(bool));
    if (*(const bool *)data) {
        s_rests_started++;
    } else {
        s_rests_ended++;
    }
    return ESP_OK;
}

static void restart_the_watch(void)
{
    if (rest_is_resting()) {
        rest_note_activity();   // rest.c keeps its state in a static: leave it "not resting"
    }
    s_now_us = 0;
    s_screen_on = false;
    s_rests_started = 0;
    s_rests_ended = 0;
    CHECK(rest_start() == ESP_OK);
}

// ---------------------------------------------------------------------------
static void test_rests_after_30_still_minutes(void)
{
    printf("rests after 30 still minutes\n");
    restart_the_watch();
    minutes_pass(29);
    CHECK(!rest_is_resting());
    minutes_pass(1);
    CHECK(rest_is_resting());
    CHECK(s_rests_started == 1);

    // Every movement starts the 30 minutes again.
    restart_the_watch();
    minutes_pass(29);
    rest_note_activity();
    minutes_pass(29);
    CHECK(!rest_is_resting());
    CHECK(s_rests_started == 0 && s_rests_ended == 0);   // and there is nothing to announce
    minutes_pass(1);
    CHECK(rest_is_resting());
}

// ---------------------------------------------------------------------------
// The bug in #26: the second rest never came.
static void test_rests_again_after_a_movement(void)
{
    printf("rests again after a movement, all night long\n");
    restart_the_watch();
    for (int turn = 1; turn <= 10; turn++) {
        minutes_pass(45);
        CHECK(rest_is_resting());
        CHECK(s_rests_started == turn);

        rest_note_activity();          // you turn over
        CHECK(!rest_is_resting());
        CHECK(s_rests_ended == turn);
    }
}

// ---------------------------------------------------------------------------
static void test_does_not_rest_while_the_screen_is_on(void)
{
    printf("doesn't rest while the screen is on\n");
    restart_the_watch();
    s_screen_on = true;                // someone reads without moving
    minutes_pass(65);
    CHECK(!rest_is_resting());

    s_screen_on = false;               // it asks again every 30 min, so at 90 min
    minutes_pass(24);
    CHECK(!rest_is_resting());
    minutes_pass(1);
    CHECK(rest_is_resting());
}

// ---------------------------------------------------------------------------
int main(void)
{
    test_rests_after_30_still_minutes();
    test_rests_again_after_a_movement();
    test_does_not_rest_while_the_screen_is_on();

    printf("\n%d checks, %d failed\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
