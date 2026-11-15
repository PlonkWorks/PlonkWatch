#include "raise.h"

#include <stdbool.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "qmi8658.h"
#include "raise_detector.h"
#include "screen.h"
#include "settings.h"
#include "watch_events.h"

static const char *TAG = "raise";

#define IMU_INT1_GPIO            GPIO_NUM_21   // also a deep-sleep wake pin
// Movement that starts a check. Above the motor's own 10-53 mg shake, so a
// notification buzz can't wake the screen. Every recorded raise crossed it.
#define MOTION_THRESHOLD_MG      100
// How long to watch after a movement. Recorded raises took 0.3 - 1 s.
#define WATCH_WINDOW_MS          2500
#define FRESH_SAMPLE_TIMEOUT_MS  500
#define SAMPLE_POLL_MS           10            // the IMU makes a sample every ~48 ms
#define RAISE_TASK_STACK         4096
#define RAISE_TASK_PRIORITY      5

static TaskHandle_t s_raise_task;

// The detector keeps its memory between movements ("the arm was down a
// moment ago"), just like the recordings it was tested on.
static raise_detector_t s_detector;

static void IRAM_ATTR imu_int1_isr(void *unused)
{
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
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_POLL_MS));
    }
    return false;
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// After a movement: stream for up to WATCH_WINDOW_MS, feeding every new
// sample to the detector. Returns true if it saw a raise.
static bool watch_for_raise(void)
{
    qmi8658_accel_t accel = {0};
    if (!stream_one_fresh_sample(&accel)) {
        return false;
    }
    const int64_t started_ms = now_ms();
    uint32_t last_sample = accel.sample_number;
    if (raise_detector_feed(&s_detector, now_ms(), accel.x_mg, accel.y_mg, accel.z_mg)) {
        return true;
    }

    while (now_ms() - started_ms < WATCH_WINDOW_MS) {
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_POLL_MS));
        if (qmi8658_read_accel(&accel) != ESP_OK || accel.sample_number == last_sample) {
            continue;   // no new sample yet
        }
        last_sample = accel.sample_number;
        if (raise_detector_feed(&s_detector, now_ms(), accel.x_mg, accel.y_mg, accel.z_mg)) {
            ESP_LOGI(TAG, "Raise (x %d y %d z %d mg)", accel.x_mg, accel.y_mg, accel.z_mg);
            return true;
        }
    }
    return false;
}

static void raise_task(void *unused)
{
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);  // sleep until INT1 rises

        // INT1 can also pulse for other reasons, so check STATUS1 rather than
        // trusting the pin. Reading it also resets INT1 for the next motion.
        bool motion = false;
        qmi8658_check_motion(&motion, NULL);
        if (!motion) {
            continue;
        }

        // Nothing to wake (screen on), or not wanted: stay in wake-on-motion.
        if (screen_is_on() || !settings_raise_to_wake()) {
            continue;
        }

        if (watch_for_raise()) {
            watch_events_post(WATCH_EVENT_WRIST_RAISED, NULL, 0);
        }
        if (qmi8658_start_motion_wake(MOTION_THRESHOLD_MG) != ESP_OK) {
            ESP_LOGE(TAG, "Could not re-arm wake-on-motion");
        }
    }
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
    const gpio_config_t int1_config = {
        .pin_bit_mask = 1ULL << IMU_INT1_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type    = GPIO_INTR_POSEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&int1_config), TAG, "INT1 pin");
    ESP_RETURN_ON_ERROR(gpio_isr_handler_add(IMU_INT1_GPIO, imu_int1_isr, NULL), TAG, "INT1 interrupt");

    // Arm wake-on-motion LAST, so no interrupt can arrive before we're listening.
    ESP_RETURN_ON_ERROR(qmi8658_start_motion_wake(MOTION_THRESHOLD_MG), TAG, "wake-on-motion");
    return ESP_OK;
}
