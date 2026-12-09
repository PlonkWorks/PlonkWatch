#include "raise.h"

#include <stdbool.h>
#include <stdio.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "light_sleep.h"
#include "qmi8658.h"
#include "raise_detector.h"
#include "rest.h"
#include "screen.h"
#include "settings.h"
#include "watch_events.h"

static const char *TAG = "raise";

#define IMU_INT1_GPIO            GPIO_NUM_21   // also a deep-sleep wake pin
// Movement that starts a check. Above the motor's own 10-53 mg shake, so a
// notification buzz can't wake the screen. Every recorded raise crossed it.
#define MOTION_THRESHOLD_MG      100
// How long to watch after a movement. Recorded raises took 0.3 - 1 s from
// leaving "down" to the looking pose, plus ~190 ms held there. Every second
// spent watching keeps the chip waking ~21 times, so no longer than needed.
// (Was 2.5 s until 2026-12-07.)
#define WATCH_WINDOW_MS          1500
// After a raise turned the screen on: how long to watch a movement for the
// arm going down again.
#define LOWER_WATCH_WINDOW_MS    1500
#define FRESH_SAMPLE_TIMEOUT_MS  500
// The IMU makes a sample every ~48 ms (21 Hz). We sleep until the next one is
// due, then read it. If it isn't there yet, try again a little later.
// (Until 2026-12-07 we asked every 10 ms: 97 % of ALL the chip's wake-ups in a
// day's wear were those reads, and most found nothing new.)
#define IMU_SAMPLE_PERIOD_MS     48
#define STALE_RETRY_MS           6
#define FIRST_SAMPLE_POLL_MS     10            // only while waiting for streaming to start
// If INT1 is STILL high even after re-arming wake-on-motion (see
// make_sure_int1_is_low), wait this long before listening again, so a stuck
// pin can't make the task spin (and keep the chip awake).
#define STUCK_INT1_BACKOFF_MS    500
#define RAISE_TASK_STACK         4096
#define RAISE_TASK_PRIORITY      5

static TaskHandle_t s_raise_task;

// The detector keeps its memory between movements ("the arm was down a
// moment ago"), just like the recordings it was tested on.
static raise_detector_t s_detector;

// How INT1 behaves after we've handled it, for the `power` report. Written by
// raise_task, read by the console task, so guarded by a spinlock.
typedef struct {
    // Times reading STATUS1 left INT1 high, so we re-armed wake-on-motion.
    uint32_t left_high_by_read;
    // INT1 high even after re-arming: how often, and for how long.
    bool     stuck_now;
    int64_t  stuck_since_us;
    uint32_t episodes;
    int64_t  finished_episodes_us;   // total time of the episodes that have ended
} stuck_int1_t;

static stuck_int1_t s_stuck;
static portMUX_TYPE s_stuck_lock = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR imu_int1_isr(void *unused)
{
    // Level-triggered (light_sleep.h): mask the pin until raise_task has read
    // STATUS1, which sets INT1 low again.
    gpio_intr_disable(IMU_INT1_GPIO);

    BaseType_t higher_priority_task_woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_raise_task, &higher_priority_task_woken);
    portYIELD_FROM_ISR(higher_priority_task_woken);
}

// Switch the IMU to streaming and wait for a FRESH sample: one whose sample
// number differs from what was in the registers before. Returns false on timeout.
static bool stream_one_fresh_sample(qmi8658_accel_t *accel)
{
    qmi8658_accel_t before = {0};
    qmi8658_read_accel(&before);

    const int64_t started_us = esp_timer_get_time();
    if (qmi8658_start_streaming() != ESP_OK) {
        return false;
    }
    while (esp_timer_get_time() - started_us < FRESH_SAMPLE_TIMEOUT_MS * 1000LL) {
        if (qmi8658_read_accel(accel) == ESP_OK && accel->sample_number != before.sample_number) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(FIRST_SAMPLE_POLL_MS));
    }
    return false;
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// Where we are in the IMU's stream of samples.
typedef struct {
    uint32_t last_sample;     // the IMU's number for the last sample we used
    int64_t  last_fresh_ms;   // when we read it
} sample_clock_t;

// Wait for the IMU's next sample, sleeping until it's due rather than asking
// over and over: each read wakes the chip. False once `until_ms` has passed.
static bool next_sample(sample_clock_t *clock, qmi8658_accel_t *accel, int64_t until_ms)
{
    int64_t read_at = clock->last_fresh_ms + IMU_SAMPLE_PERIOD_MS;
    while (true) {
        const int64_t now = now_ms();
        if (read_at > now) {
            vTaskDelay(pdMS_TO_TICKS(read_at - now));
        }
        if (now_ms() >= until_ms) {
            return false;
        }
        if (qmi8658_read_accel(accel) == ESP_OK && accel->sample_number != clock->last_sample) {
            clock->last_sample = accel->sample_number;
            clock->last_fresh_ms = now_ms();
            return true;
        }
        read_at = now_ms() + STALE_RETRY_MS;   // a little early: try again shortly
    }
}

// After a movement: stream for up to WATCH_WINDOW_MS, feeding every new
// sample to the detector. Returns true if it saw a raise.
static bool watch_for_raise(void)
{
    qmi8658_accel_t accel = {0};
    if (!stream_one_fresh_sample(&accel)) {
        return false;
    }
    sample_clock_t clock = {.last_sample = accel.sample_number, .last_fresh_ms = now_ms()};
    const int64_t until_ms = clock.last_fresh_ms + WATCH_WINDOW_MS;
    if (raise_detector_feed(&s_detector, now_ms(), accel.x_mg, accel.y_mg, accel.z_mg)) {
        return true;
    }

    while (next_sample(&clock, &accel, until_ms)) {
        if (raise_detector_feed(&s_detector, now_ms(), accel.x_mg, accel.y_mg, accel.z_mg)) {
            ESP_LOGI(TAG, "Raise (x %d y %d z %d mg)", accel.x_mg, accel.y_mg, accel.z_mg);
            return true;
        }
    }
    return false;
}

// The screen is on because of a raise, and the wrist moved: did the arm go
// down again (raise_detector.h, lower_detector)? Stops early if the screen
// stops being a glance (touched, or already off).
static bool watch_for_lowering(void)
{
    qmi8658_accel_t accel = {0};
    if (!stream_one_fresh_sample(&accel)) {
        return false;
    }
    lower_detector_t lower;
    lower_detector_init(&lower);
    sample_clock_t clock = {.last_sample = accel.sample_number, .last_fresh_ms = now_ms()};
    const int64_t until_ms = clock.last_fresh_ms + LOWER_WATCH_WINDOW_MS;
    bool lowered = lower_detector_feed(&lower, accel.x_mg);
    while (!lowered && screen_is_glance() && next_sample(&clock, &accel, until_ms)) {
        lowered = lower_detector_feed(&lower, accel.x_mg);
    }
    if (lowered) {
        ESP_LOGI(TAG, "Wrist lowered (x %d mg)", accel.x_mg);
    }
    return lowered;
}

// INT1 went high: was it a movement, and was that movement a raise?
// `status1` gets the raw STATUS1 that was read, for the stuck-pin log.
static void handle_int1(uint8_t *status1)
{
    // INT1 can also pulse for other reasons, so check STATUS1 rather than
    // trusting the pin. (Reading it is meant to reset INT1 too, but doesn't
    // always: see make_sure_int1_is_low.)
    bool motion = false;
    qmi8658_check_motion(&motion, status1);
    if (!motion) {
        return;
    }
    rest_note_activity();   // it moved: not resting (rest.h)

    if (!settings_raise_to_wake()) {
        return;   // not wanted: stay in wake-on-motion
    }

    if (screen_is_on()) {
        // Only a screen that a raise turned on, and that nobody has touched,
        // goes off when the arm goes down. Otherwise nothing to do.
        if (!screen_is_glance()) {
            return;
        }
        if (watch_for_lowering()) {
            watch_events_post(WATCH_EVENT_WRIST_LOWERED, NULL, 0);
        }
    } else if (watch_for_raise()) {
        watch_events_post(WATCH_EVENT_WRIST_RAISED, NULL, 0);
    }
    if (qmi8658_start_motion_wake(MOTION_THRESHOLD_MG) != ESP_OK) {
        ESP_LOGE(TAG, "Could not re-arm wake-on-motion");
    }
}

// Keep track of INT1 staying high. Logs once when it gets stuck and once when
// it lets go, not on every retry.
static void note_int1_level(bool still_high, uint8_t status1)
{
    const int64_t now_us = esp_timer_get_time();
    bool started = false;
    int64_t ended_after_us = -1;

    taskENTER_CRITICAL(&s_stuck_lock);
    if (still_high && !s_stuck.stuck_now) {
        s_stuck.stuck_now = true;
        s_stuck.stuck_since_us = now_us;
        s_stuck.episodes++;
        started = true;
    } else if (!still_high && s_stuck.stuck_now) {
        s_stuck.stuck_now = false;
        ended_after_us = now_us - s_stuck.stuck_since_us;
        s_stuck.finished_episodes_us += ended_after_us;
    }
    taskEXIT_CRITICAL(&s_stuck_lock);

    if (started) {
        ESP_LOGW(TAG, "INT1 stuck high even after re-arming (STATUS1 was 0x%02X), IMU mode \"%s\"; "
                 "checking every %d ms", status1, qmi8658_mode_name(), STUCK_INT1_BACKOFF_MS);
    } else if (ended_after_us >= 0) {
        ESP_LOGI(TAG, "INT1 low again after %lld ms", ended_after_us / 1000);
    }
}

// INT1 must be low before we listen again: it's a level-triggered interrupt
// AND a light-sleep wake pin, so a high INT1 means no sleep.
//
// Datasheet 9.3 says reading STATUS1 resets INT1, but on our chip it doesn't
// always. Seen 2026-11-14: INT1 stayed high for minutes with the watch still
// on the desk, while STATUS1 was read every 500 ms. Re-arming wake-on-motion
// should reset it: datasheet 9.4 says that on arming, "the selected interrupt
// pin is configured according to the settings" (idle low). The `power` report
// counts whether that's enough.
static void make_sure_int1_is_low(uint8_t status1)
{
    bool still_high = gpio_get_level(IMU_INT1_GPIO) == 1;
    if (still_high) {
        taskENTER_CRITICAL(&s_stuck_lock);
        s_stuck.left_high_by_read++;
        taskEXIT_CRITICAL(&s_stuck_lock);

        if (qmi8658_start_motion_wake(MOTION_THRESHOLD_MG) != ESP_OK) {
            ESP_LOGE(TAG, "Could not re-arm wake-on-motion");
        }
        still_high = gpio_get_level(IMU_INT1_GPIO) == 1;
    }

    note_int1_level(still_high, status1);
    if (still_high) {
        vTaskDelay(pdMS_TO_TICKS(STUCK_INT1_BACKOFF_MS));
    }
}

static void raise_task(void *unused)
{
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);  // sleep until INT1 goes high
        uint8_t status1 = 0;
        handle_int1(&status1);
        make_sure_int1_is_low(status1);
        gpio_intr_enable(IMU_INT1_GPIO);   // listen for the next movement
    }
}

void raise_print_power_report(void)
{
    taskENTER_CRITICAL(&s_stuck_lock);
    const stuck_int1_t stuck = s_stuck;
    taskEXIT_CRITICAL(&s_stuck_lock);

    int64_t total_us = stuck.finished_episodes_us;
    if (stuck.stuck_now) {
        total_us += esp_timer_get_time() - stuck.stuck_since_us;
    }
    printf("power: IMU INT1 left high by a STATUS1 read: %lu times (re-armed each time)\n",
           (unsigned long)stuck.left_high_by_read);
    printf("power: IMU INT1 stuck high even after re-arming: %lu times, %.0f s in total "
           "(now: %s; IMU mode \"%s\")\n",
           (unsigned long)stuck.episodes, total_us / 1e6, stuck.stuck_now ? "STUCK" : "ok",
           qmi8658_mode_name());
}

esp_err_t raise_start(i2c_master_bus_handle_t bus)
{
    raise_detector_init(&s_detector);
    ESP_RETURN_ON_ERROR(qmi8658_init(bus), TAG, "QMI8658 init failed: no raise-to-wake");

    // Prove the accelerometer samples before relying on it.
    qmi8658_accel_t accel = {0};
    if (stream_one_fresh_sample(&accel)) {
        ESP_LOGI(TAG, "IMU OK: X %d Y %d Z %d mg", accel.x_mg, accel.y_mg, accel.z_mg);
    } else {
        ESP_LOGE(TAG, "IMU: no sample within %d ms", FRESH_SAMPLE_TIMEOUT_MS);
    }

    ESP_RETURN_ON_FALSE(xTaskCreate(raise_task, "raise", RAISE_TASK_STACK, NULL, RAISE_TASK_PRIORITY,
                                    &s_raise_task) == pdPASS, ESP_ERR_NO_MEM, TAG, "task");

    // INT1 idles low and goes high on motion; pull down so it never floats.
    // It also wakes the chip from light sleep.
    ESP_RETURN_ON_ERROR(light_sleep_wake_pin(IMU_INT1_GPIO, "IMU INT1", 1, GPIO_PULLDOWN_ONLY, imu_int1_isr, NULL),
                        TAG, "INT1 pin");

    // Arm wake-on-motion LAST, so no interrupt can arrive before we're listening.
    ESP_RETURN_ON_ERROR(qmi8658_start_motion_wake(MOTION_THRESHOLD_MG), TAG, "wake-on-motion");
    return ESP_OK;
}
