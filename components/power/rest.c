#include "rest.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "screen.h"
#include "watch_events.h"

static const char *TAG = "rest";

// One one-shot timer, pushed back by every movement. It costs nothing while it
// waits: ESP-IDF only wakes the chip when a timer is actually due.
static esp_timer_handle_t s_still_timer;
static volatile bool s_resting;

static void post_change(bool resting)
{
    s_resting = resting;
    if (resting) {
        ESP_LOGI(TAG, "Resting: no movement for %u min, slowing background work", REST_AFTER_STILL_MS / 60000u);
    } else {
        ESP_LOGI(TAG, "Moving again: back to normal");
    }
    watch_events_post(WATCH_EVENT_REST_CHANGED, &resting, sizeof(resting));
}

// Runs in the esp_timer task when the watch has been still long enough.
static void on_still_long_enough(void *unused)
{
    if (screen_is_on()) {
        // Someone is reading it without moving: not resting. Ask again later.
        esp_timer_start_once(s_still_timer, REST_AFTER_STILL_MS * 1000ULL);
        return;
    }
    post_change(true);
}

void rest_note_activity(void)
{
    if (s_still_timer == NULL) {
        return;   // not started
    }
    // Stop, then start. esp_timer_restart() looks like the obvious call, but it
    // refuses a timer that has already fired, which is exactly the state after
    // a rest: the countdown never started again, so the watch rested only once
    // per boot (#26).
    esp_timer_stop(s_still_timer);   // fails harmlessly if it already fired
    esp_timer_start_once(s_still_timer, REST_AFTER_STILL_MS * 1000ULL);
    if (s_resting) {
        post_change(false);
    }
}

bool rest_is_resting(void)
{
    return s_resting;
}

esp_err_t rest_start(void)
{
    const esp_timer_create_args_t args = {
        .callback = on_still_long_enough,
        .name = "rest",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&args, &s_still_timer), TAG, "timer");
    return esp_timer_start_once(s_still_timer, REST_AFTER_STILL_MS * 1000ULL);
}
