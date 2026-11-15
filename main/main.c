// PlonkWatch: boot sequence.
//
// Starts everything in order, then hands the screen to the app manager:
//   1. settings storage (NVS), the event bus, and your saved preferences
//   2. display + touch (Waveshare BSP), and an I2C scan for the log
//   3. drivers and services: power chip, real-time clock + timekeeping,
//      raise-to-wake (IMU), vibration motor + notifications, and the phone
//      link (Gadgetbridge over Bluetooth LE)
//   4. small bring-up services that POST events (battery, PWR button)
//   5. the developer console (set time/timezone from the PC)
//   6. the app manager, which shows the watch face
//   7. screen sleep (components/power): timeout, PWR button, raise and tap to wake
//
// The bring-up services in this file are temporary homes: they move into
// components/power with the power epic (#5). See docs/architecture.md.

#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "bsp/esp-bsp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"

#include "axp2101.h"
#include "pcf85063.h"
#include "motor.h"
#include "i2c_scan.h"
#include "timekeeping.h"
#include "notifications.h"
#include "phone_link.h"
#include "raise.h"
#include "screen.h"
#include "settings.h"
#include "watch_events.h"
#include "app_manager.h"
#include "app_list.h"
#include "dev_console.h"

static const char *TAG = "plonkwatch";

// More than enough room: six chips are expected on the bus.
#define MAX_I2C_HITS 16

// ---------------------------------------------------------------------------
// Battery: poll the power chip and post WATCH_EVENT_BATTERY_CHANGED.
// (The AXP2101's interrupt pin isn't wired to the ESP32, so we must poll.)
// ---------------------------------------------------------------------------
#define BATTERY_POLL_PERIOD_MS 5000

static void battery_task(void *unused)
{
    watch_battery_t last_logged = {0};

    while (true) {
        axp2101_status_t status;
        if (axp2101_read_status(&status) == ESP_OK) {
            const watch_battery_t battery = {
                .percent       = status.battery_percent,
                .millivolts    = status.battery_mv,
                .charging      = status.battery_flow == AXP2101_BATTERY_CHARGING,
                .usb_connected = status.usb_power_good,
            };
            watch_events_post(WATCH_EVENT_BATTERY_CHANGED, &battery, sizeof(battery));

            // Log only when something you'd notice changes, not every 5 s.
            if (battery.percent != last_logged.percent || battery.charging != last_logged.charging ||
                battery.usb_connected != last_logged.usb_connected) {
                ESP_LOGI(TAG, "Battery %u%% %u mV (%s) | USB %s",
                         battery.percent, battery.millivolts,
                         axp2101_charge_state_name(status.charge_state),
                         battery.usb_connected ? "connected" : "unplugged");
                last_logged = battery;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(BATTERY_POLL_PERIOD_MS));
    }
}

// ---------------------------------------------------------------------------
// PWR button: post WATCH_EVENT_PWR_BUTTON_PRESSED on a short press.
// GPIO10 (SYS_OUT) is HIGH while the button is pressed (schematic: a MOSFET
// mirrors the AXP2101's PWRON line). Holding it ~6 s still powers the watch
// off: the AXP2101 does that by itself.
// ---------------------------------------------------------------------------
#define PWR_BUTTON_GPIO        GPIO_NUM_10
#define PWR_DEBOUNCE_MS        30    // the level must still be high after this
#define PWR_REPEAT_GUARD_MS    300   // ignore bounces/repeats closer than this

static TaskHandle_t s_pwr_button_task;

static void IRAM_ATTR pwr_button_isr(void *unused)
{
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
        if (gpio_get_level(PWR_BUTTON_GPIO) == 1 && now_us - last_press_us > PWR_REPEAT_GUARD_MS * 1000LL) {
            last_press_us = now_us;
            ESP_LOGI(TAG, "PWR button pressed");
            watch_events_post(WATCH_EVENT_PWR_BUTTON_PRESSED, NULL, 0);
        }
    }
}

// ---------------------------------------------------------------------------
// Interrupt pins: the PWR button here; the IMU's INT1 in components/power/raise.c
// ---------------------------------------------------------------------------
static esp_err_t watch_rising_edge(gpio_num_t pin, gpio_pull_mode_t pull, gpio_isr_t isr)
{
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << pin,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = (pull == GPIO_PULLDOWN_ONLY) ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_POSEDGE,
    };
    ESP_ERROR_CHECK(gpio_config(&config));
    return gpio_isr_handler_add(pin, isr, NULL);
}

static void start_interrupt_services(void)
{
    // The BSP has usually installed the shared GPIO interrupt service already
    // (IDF then logs an "already installed" error, which is harmless).
    const esp_err_t isr_service = gpio_install_isr_service(0);
    if (isr_service != ESP_OK && isr_service != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "GPIO interrupt service failed: %s", esp_err_to_name(isr_service));
        return;
    }

    // PWR button: GPIO10 has an external 10 k pull-up, so no internal pull.
    xTaskCreate(pwr_button_task, "pwr_button", 3072, NULL, 6, &s_pwr_button_task);
    ESP_ERROR_CHECK(watch_rising_edge(PWR_BUTTON_GPIO, GPIO_FLOATING, pwr_button_isr));

    // IMU: raise-to-wake (components/power/raise.c).
    if (raise_start(bsp_i2c_get_handle()) != ESP_OK) {
        ESP_LOGE(TAG, "Raise-to-wake failed to start: wake the screen with PWR or a tap");
    }
}

// ---------------------------------------------------------------------------
// Developer console (tools/set_watch_time.py): set time/timezone, then tell
// everyone via WATCH_EVENT_TIME_SYNCED.
// ---------------------------------------------------------------------------
static esp_err_t console_set_time(time_t utc_seconds)
{
    const esp_err_t err = timekeeping_set_utc(utc_seconds);
    if (err == ESP_OK) {
        watch_events_post(WATCH_EVENT_TIME_SYNCED, NULL, 0);
    }
    return err;
}

static esp_err_t console_set_timezone(const char *posix_tz)
{
    const esp_err_t err = timekeeping_set_timezone(posix_tz);
    if (err == ESP_OK) {
        watch_events_post(WATCH_EVENT_TIME_SYNCED, NULL, 0);
    }
    return err;
}

static const dev_console_callbacks_t CONSOLE_CALLBACKS = {
    .set_time     = console_set_time,
    .set_timezone = console_set_timezone,
};

// ---------------------------------------------------------------------------
// Boot
// ---------------------------------------------------------------------------

// NVS (key/value storage in flash) holds settings such as the timezone.
// If the partition is full or from an older layout, erase it and start fresh.
static void init_settings_storage(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS needs erasing (%s); settings start fresh", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

void app_main(void)
{
    ESP_LOGI(TAG, "PlonkWatch starting");

    // 1. Settings storage and the event bus.
    init_settings_storage();
    ESP_ERROR_CHECK(watch_events_init());
    settings_init();   // your preferences (12/24-hour clock, ...), before any app reads them

    // 2. Display + touch. This also brings up the shared I2C bus.
    if (bsp_display_start() == NULL) {
        ESP_LOGE(TAG, "Display failed to start: stopping here");
        return;
    }

    i2c_scan_hit_t hits[MAX_I2C_HITS];
    i2c_scan_bus(bsp_i2c_get_handle(), hits, MAX_I2C_HITS);   // logs what it finds

    // 3 + 4. Drivers, services and the bring-up services that post events.
    if (axp2101_init(bsp_i2c_get_handle()) == ESP_OK) {
        xTaskCreate(battery_task, "battery", 4096, NULL, 4, NULL);
    } else {
        ESP_LOGE(TAG, "AXP2101 init failed: no battery readout");
    }

    if (pcf85063_init(bsp_i2c_get_handle()) != ESP_OK || timekeeping_init() != ESP_OK) {
        ESP_LOGE(TAG, "Clock init failed");
    }

    start_interrupt_services();

    // Notifications: stored here, and they buzz the motor. Before the phone link,
    // which feeds them in.
    if (motor_init() != ESP_OK) {
        ESP_LOGE(TAG, "Motor init failed: notifications won't buzz");
    }
    if (notifications_init() != ESP_OK) {
        ESP_LOGE(TAG, "Notifications init failed");
    }

    // Phone link: Gadgetbridge over Bluetooth LE (sets the time, sends notifications).
    if (phone_link_start() != ESP_OK) {
        ESP_LOGE(TAG, "Phone link failed to start");
    }

    // 5. Developer console.
    dev_console_start(&CONSOLE_CALLBACKS);

    // 6. The app manager takes over the screen.
    app_manager_start(&WATCH_APP_CONFIG);

    // 7. Screen sleep: off after the timeout, PWR (or a tap) wakes it. Also
    //    sets the screen's brightness, and owns the PWR button from here on.
    if (screen_start() != ESP_OK) {
        ESP_LOGE(TAG, "Screen sleep failed to start: the screen will stay on");
    }
}
