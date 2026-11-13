// PlonkWatch: boot sequence.
//
// Starts everything in order, then hands the screen to the app manager:
//   1. settings storage (NVS), the event bus, and your saved preferences
//   2. display + touch (Waveshare BSP), and an I2C scan for the log
//   3. drivers and services: power chip, real-time clock + timekeeping, IMU,
//      vibration motor + notifications, and the phone link (Gadgetbridge over
//      Bluetooth LE)
//   4. small bring-up services that POST events (battery, PWR button, motion)
//   5. the developer console (set time/timezone from the PC)
//   6. the app manager, which shows the watch face
//   7. screen sleep (components/power): timeout, PWR button, tap to wake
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
#include "qmi8658.h"
#include "motor.h"
#include "i2c_scan.h"
#include "timekeeping.h"
#include "notifications.h"
#include "phone_link.h"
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
// Motion: the IMU wake-on-motion cycle. Bring-up version of raise-to-wake
// (task #21): for now it only logs the orientation after each movement.
//   idle in wake-on-motion -> INT1 fires -> confirm it was motion ->
//   stream briefly and read the orientation -> back to wake-on-motion.
// ---------------------------------------------------------------------------
#define IMU_INT1_GPIO            GPIO_NUM_21   // also a deep-sleep wake pin
#define MOTION_THRESHOLD_MG      100           // above the motor's 10-53 mg shake; tune on the wrist
#define FRESH_SAMPLE_TIMEOUT_MS  500
#define FRESH_SAMPLE_POLL_MS     10

static TaskHandle_t s_motion_task;

static void IRAM_ATTR imu_int1_isr(void *unused)
{
    BaseType_t higher_priority_task_woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_motion_task, &higher_priority_task_woken);
    portYIELD_FROM_ISR(higher_priority_task_woken);
}

// Switch the IMU to streaming and wait for a FRESH sample: one whose sample
// number differs from what was in the registers before. Returns how long that
// took in ms, or -1 on timeout.
static int stream_one_fresh_sample(qmi8658_accel_t *accel)
{
    qmi8658_accel_t before = {0};
    qmi8658_read_accel(&before);

    const int64_t started_us = esp_timer_get_time();
    if (qmi8658_start_streaming() != ESP_OK) {
        return -1;
    }
    while (esp_timer_get_time() - started_us < FRESH_SAMPLE_TIMEOUT_MS * 1000LL) {
        if (qmi8658_read_accel(accel) == ESP_OK && accel->sample_number != before.sample_number) {
            return (int)((esp_timer_get_time() - started_us) / 1000);
        }
        vTaskDelay(pdMS_TO_TICKS(FRESH_SAMPLE_POLL_MS));
    }
    return -1;
}

static void motion_task(void *unused)
{
    unsigned motion_count = 0;

    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);  // sleep until INT1 rises

        // INT1 can also pulse for other reasons, so check STATUS1 rather than
        // trusting the pin. Reading it also resets INT1 for the next motion.
        bool motion = false;
        uint8_t status1 = 0;
        qmi8658_check_motion(&motion, &status1);
        if (!motion) {
            continue;
        }
        motion_count++;

        // Wake-on-motion publishes no samples, so stream to see the orientation.
        qmi8658_accel_t accel = {0};
        if (stream_one_fresh_sample(&accel) >= 0) {
            ESP_LOGI(TAG, "Motion #%u: X %d Y %d Z %d mg", motion_count, accel.x_mg, accel.y_mg, accel.z_mg);
        }

        if (qmi8658_start_motion_wake(MOTION_THRESHOLD_MG) != ESP_OK) {
            ESP_LOGE(TAG, "Could not re-arm wake-on-motion");
        }
    }
}

// ---------------------------------------------------------------------------
// Interrupt pins (shared setup for the PWR button and IMU INT1)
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

    // IMU: prove the accelerometer samples, then arm wake-on-motion LAST, so no
    // interrupt can arrive before we're listening.
    if (qmi8658_init(bsp_i2c_get_handle()) != ESP_OK) {
        ESP_LOGE(TAG, "QMI8658 init failed: no motion sensing");
        return;
    }
    qmi8658_accel_t accel = {0};
    if (stream_one_fresh_sample(&accel) >= 0) {
        ESP_LOGI(TAG, "IMU OK: X %d Y %d Z %d mg", accel.x_mg, accel.y_mg, accel.z_mg);
    } else {
        ESP_LOGE(TAG, "IMU: no sample within %d ms", FRESH_SAMPLE_TIMEOUT_MS);
    }
    xTaskCreate(motion_task, "motion", 4096, NULL, 5, &s_motion_task);
    // INT1 idles low and goes high on motion; pull down so it never floats.
    ESP_ERROR_CHECK(watch_rising_edge(IMU_INT1_GPIO, GPIO_PULLDOWN_ONLY, imu_int1_isr));
    if (qmi8658_start_motion_wake(MOTION_THRESHOLD_MG) != ESP_OK) {
        ESP_LOGE(TAG, "Wake-on-motion setup failed");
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
