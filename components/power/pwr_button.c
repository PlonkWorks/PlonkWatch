#include "pwr_button.h"

#include <stdbool.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "light_sleep.h"
#include "watch_events.h"

static const char *TAG = "pwr_button";

#define PWR_BUTTON_GPIO      GPIO_NUM_10
#define PWR_PRESSED_LEVEL    1
#define PWR_DEBOUNCE_MS      30    // the level must still be "pressed" after this
#define PWR_REPEAT_GUARD_MS  300   // ignore bounces/repeats closer than this
#define RELEASE_POLL_MS      20    // how often to check whether it's been let go
#define PWR_TASK_STACK       3072
#define PWR_TASK_PRIORITY    6

static TaskHandle_t s_pwr_button_task;

static void IRAM_ATTR pwr_button_isr(void *unused)
{
    // Level-triggered (light_sleep.h): mask the pin until the task has seen
    // the button released, or this would fire nonstop while it's held.
    gpio_intr_disable(PWR_BUTTON_GPIO);

    BaseType_t higher_priority_task_woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_pwr_button_task, &higher_priority_task_woken);
    portYIELD_FROM_ISR(higher_priority_task_woken);
}

static void pwr_button_task(void *unused)
{
    int64_t last_press_us = 0;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        vTaskDelay(pdMS_TO_TICKS(PWR_DEBOUNCE_MS));
        const int64_t now_us = esp_timer_get_time();
        if (gpio_get_level(PWR_BUTTON_GPIO) == PWR_PRESSED_LEVEL &&
            now_us - last_press_us > PWR_REPEAT_GUARD_MS * 1000LL) {
            last_press_us = now_us;
            ESP_LOGI(TAG, "Pressed");
            watch_events_post(WATCH_EVENT_PWR_BUTTON_PRESSED, NULL, 0);
        }

        // One press, one event: wait for the release, then listen again.
        while (gpio_get_level(PWR_BUTTON_GPIO) == PWR_PRESSED_LEVEL) {
            vTaskDelay(pdMS_TO_TICKS(RELEASE_POLL_MS));
        }
        gpio_intr_enable(PWR_BUTTON_GPIO);
    }
}

esp_err_t pwr_button_start(void)
{
    ESP_RETURN_ON_FALSE(xTaskCreate(pwr_button_task, "pwr_button", PWR_TASK_STACK, NULL, PWR_TASK_PRIORITY,
                                    &s_pwr_button_task) == pdPASS, ESP_ERR_NO_MEM, TAG, "task");
    // No internal pull: the board has its own resistor on GPIO10.
    return light_sleep_wake_pin(PWR_BUTTON_GPIO, "PWR", PWR_PRESSED_LEVEL, GPIO_FLOATING, pwr_button_isr, NULL);
}
