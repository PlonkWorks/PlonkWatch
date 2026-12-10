#include "motor.h"

#include <stdbool.h>

#include "esp_check.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "motor";

#define MOTOR_GPIO        GPIO_NUM_18
#define MOTOR_TASK_STACK  2048
#define MOTOR_TASK_PRIO   5

typedef struct {
    uint8_t  pulses;
    uint16_t on_ms;
    uint16_t off_ms;
} buzz_pattern_t;

// Holds at most ONE waiting pattern: motor_buzz() overwrites it, so the newest
// request always wins.
static QueueHandle_t s_requests;

// Wait up to `ms` for a new request. Returns true (and fills `next`) if one
// arrived, which means "stop this pattern and play that one instead".
static bool new_request_within(uint32_t ms, buzz_pattern_t *next)
{
    return xQueueReceive(s_requests, next, pdMS_TO_TICKS(ms)) == pdTRUE;
}

// Play one pattern. Returns true if it was cut short by a new request, which
// is then in `pattern`.
static bool play(buzz_pattern_t *pattern)
{
    const buzz_pattern_t current = *pattern;   // `pattern` may be overwritten below

    for (uint8_t pulse = 0; pulse < current.pulses; pulse++) {
        gpio_set_level(MOTOR_GPIO, 1);
        const bool interrupted = new_request_within(current.on_ms, pattern);
        gpio_set_level(MOTOR_GPIO, 0);           // always off before anything else
        if (interrupted) {
            return true;
        }

        const bool last_pulse = (pulse + 1 == current.pulses);
        if (!last_pulse && new_request_within(current.off_ms, pattern)) {
            return true;
        }
    }
    return false;
}

static void motor_task(void *unused)
{
    buzz_pattern_t pattern;
    while (true) {
        xQueueReceive(s_requests, &pattern, portMAX_DELAY);
        while (play(&pattern)) {
            // A newer pattern interrupted this one: play that instead.
        }
    }
}

esp_err_t motor_init(void)
{
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << MOTOR_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,   // the board has a 47 k pull-down already
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_set_level(MOTOR_GPIO, 0), TAG, "pin level");
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "pin config");

    s_requests = xQueueCreate(1, sizeof(buzz_pattern_t));
    ESP_RETURN_ON_FALSE(s_requests != NULL, ESP_ERR_NO_MEM, TAG, "queue");
    ESP_RETURN_ON_FALSE(xTaskCreate(motor_task, "motor", MOTOR_TASK_STACK, NULL, MOTOR_TASK_PRIO, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "task");
    return ESP_OK;
}

void motor_buzz(uint8_t pulses, uint16_t on_ms, uint16_t off_ms)
{
    if (s_requests == NULL) {
        ESP_LOGW(TAG, "motor_buzz() before motor_init(): ignored");
        return;
    }
    const buzz_pattern_t pattern = {
        .pulses = pulses,
        .on_ms  = (on_ms > MOTOR_MAX_PULSE_MS) ? MOTOR_MAX_PULSE_MS : on_ms,
        .off_ms = off_ms,
    };
    xQueueOverwrite(s_requests, &pattern);
}
