// PlonkWatch: boot sequence.
//
// Starts everything in order, then hands the screen to the app manager:
//   1. settings storage (NVS), the event bus, and your saved preferences
//   2. the shared I2C bus and the power chip, which turns the display rail
//      (ALDO2) on: an ESP32 reset leaves it off if the screen was off
//   3. display + touch (Waveshare BSP), and an I2C scan for the log
//   4. drivers and services: real-time clock + timekeeping,
//      raise-to-wake (IMU), vibration motor + notifications, and the phone
//      link (Gadgetbridge over Bluetooth LE)
//      and small services that POST events: the battery poll (here) and the
//      PWR button (components/power)
//   5. the app manager, which shows the watch face
//   6. screen sleep (components/power): timeout, PWR button, raise and tap to wake,
//      and rest detection (still for 30 min: check in with the phone less often)
//   7. automatic light sleep (components/power): the chip sleeps whenever
//      the screen is off and nothing needs it
//   8. the battery diary in flash
//   9. the developer console (set time/timezone, battery, clock-drift and
//      power-chip reports, from the PC), last: its commands call into
//      everything above
//
// The battery service in this file is a temporary home: it moves into
// components/power with the power epic (#5). See docs/architecture.md.

#include <time.h>

#include <stdio.h>
#include <stdlib.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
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
#include "light_sleep.h"
#include "power_log.h"
#include "rest.h"
#include "pwr_button.h"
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
// Every poll wakes the chip. With the screen on you might be looking at the
// battery, so keep it fresh; with it off, once a minute is plenty.
#define BATTERY_POLL_SCREEN_ON_MS  5000
#define BATTERY_POLL_SCREEN_OFF_MS 60000

// The latest stretch on battery: where it started and where it got to. The
// `power` console command reports it, as the battery measurement for the power
// epic (#5). Written by battery_task, read by the console task.
typedef struct {
    bool     recorded;      // false until the watch has run on battery at all
    bool     ongoing;       // true while still unplugged
    int64_t  start_us, last_us;
    uint8_t  start_percent, last_percent;
    uint16_t start_mv, last_mv;
} battery_run_t;

static battery_run_t s_battery_run;
static portMUX_TYPE s_battery_run_lock = portMUX_INITIALIZER_UNLOCKED;

static void track_battery_run(const watch_battery_t *battery)
{
    const int64_t now_us = esp_timer_get_time();
    taskENTER_CRITICAL(&s_battery_run_lock);
    if (battery->usb_connected) {
        s_battery_run.ongoing = false;      // the run ended at the last reading on battery
    } else {
        if (!s_battery_run.ongoing) {       // just unplugged (or booted on battery): a new run
            s_battery_run.recorded      = true;
            s_battery_run.ongoing       = true;
            s_battery_run.start_us      = now_us;
            s_battery_run.start_percent = battery->percent;
            s_battery_run.start_mv      = battery->millivolts;
        }
        s_battery_run.last_us      = now_us;
        s_battery_run.last_percent = battery->percent;
        s_battery_run.last_mv      = battery->millivolts;
    }
    taskEXIT_CRITICAL(&s_battery_run_lock);
}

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
            track_battery_run(&battery);

            // Log only when something you'd notice changes, not every poll.
            if (battery.percent != last_logged.percent || battery.charging != last_logged.charging ||
                battery.usb_connected != last_logged.usb_connected) {
                ESP_LOGI(TAG, "Battery %u%% %u mV (%s) | USB %s",
                         battery.percent, battery.millivolts,
                         axp2101_charge_state_name(status.charge_state),
                         battery.usb_connected ? "connected" : "unplugged");
                last_logged = battery;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(screen_is_on() ? BATTERY_POLL_SCREEN_ON_MS : BATTERY_POLL_SCREEN_OFF_MS));
    }
}

// ---------------------------------------------------------------------------
// Interrupt pins: the PWR button and the IMU's INT1, both in components/power
// ---------------------------------------------------------------------------
static void start_interrupt_services(void)
{
    // The BSP has usually installed the shared GPIO interrupt service already
    // (IDF then logs an "already installed" error, which is harmless).
    const esp_err_t isr_service = gpio_install_isr_service(0);
    if (isr_service != ESP_OK && isr_service != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "GPIO interrupt service failed: %s", esp_err_to_name(isr_service));
        return;
    }

    if (pwr_button_start() != ESP_OK) {
        ESP_LOGE(TAG, "PWR button failed to start");
    }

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

// `power`: how fast the battery went down on its latest run on battery, and how
// much of the time the chip spent in light sleep. Lines start with "power:" so
// tools/power_report.py can pick them out of the log.
#define MINUTES_TOO_SHORT_TO_JUDGE 20   // under this, 1% steps make the rate meaningless
#define MAX_TASKS_IN_REPORT        40   // we run about 25 tasks

static int busiest_task_first(const void *a, const void *b)
{
    const TaskStatus_t *task_a = a;
    const TaskStatus_t *task_b = b;
    if (task_a->ulRunTimeCounter == task_b->ulRunTimeCounter) {
        return 0;
    }
    return (task_a->ulRunTimeCounter > task_b->ulRunTimeCounter) ? -1 : 1;
}

// How much CPU each task has used since boot, busiest first, as a % of ONE
// core. Light sleep needs BOTH cores idle, so "IDLE0" and "IDLE1" should be
// near 100% while the screen is off; a low one means a task on that core
// never rests. Needs CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS.
static void print_cpu_per_task(void)
{
    static TaskStatus_t tasks[MAX_TASKS_IN_REPORT];   // static: too big for the console task's stack
    configRUN_TIME_COUNTER_TYPE microseconds_since_boot = 0;
    const UBaseType_t task_count = uxTaskGetSystemState(tasks, MAX_TASKS_IN_REPORT, &microseconds_since_boot);
    if (task_count == 0 || microseconds_since_boot == 0) {
        printf("power: (no CPU-per-task numbers: over %d tasks?)\n", MAX_TASKS_IN_REPORT);
        return;
    }
    qsort(tasks, task_count, sizeof(tasks[0]), busiest_task_first);

    printf("power: CPU per task since boot, %% of one core (pinned: which core it may run on)\n");
    printf("power:   %-16s %-7s %6s\n", "task", "pinned", "CPU");
    for (UBaseType_t i = 0; i < task_count; i++) {
        char pinned[sizeof("core -2147483648")];   // room for any int, to satisfy -Wformat-truncation
        if (tasks[i].xCoreID == tskNO_AFFINITY) {
            snprintf(pinned, sizeof(pinned), "either");
        } else {
            snprintf(pinned, sizeof(pinned), "core %d", (int)tasks[i].xCoreID);
        }
        printf("power:   %-16s %-7s %5.1f%%\n", tasks[i].pcTaskName, pinned,
               100.0 * (double)tasks[i].ulRunTimeCounter / (double)microseconds_since_boot);
    }
}

static void console_power_report(void)
{
    taskENTER_CRITICAL(&s_battery_run_lock);
    const battery_run_t run = s_battery_run;
    taskEXIT_CRITICAL(&s_battery_run_lock);

    if (!run.recorded) {
        printf("power: no run on battery since boot (unplug USB, wear it, plug back in)\n");
    } else {
        const double minutes = (run.last_us - run.start_us) / 60e6;
        const int used_percent = (int)run.start_percent - (int)run.last_percent;
        printf("power: %s on battery: %.0f min, %u%% -> %u%% (%u -> %u mV)\n",
               run.ongoing ? "still" : "last run", minutes,
               run.start_percent, run.last_percent, run.start_mv, run.last_mv);
        if (minutes < MINUTES_TOO_SHORT_TO_JUDGE) {
            printf("power: too short to judge the rate (under %d min)\n", MINUTES_TOO_SHORT_TO_JUDGE);
        } else if (used_percent <= 0) {
            printf("power: used under 1%%: too little to measure a rate yet\n");
        } else {
            const double percent_per_hour = used_percent / (minutes / 60.0);
            printf("power: %.1f%% per hour, so about %.0f h from full to empty\n",
                   percent_per_hour, 100.0 / percent_per_hour);
        }
    }

    // ESP-IDF's own table: time in each power mode ("SLEEP" = light sleep)
    // and each power lock, since boot. Needs CONFIG_PM_PROFILING.
    printf("power: since boot, time per power mode and lock:\n");
    esp_pm_dump_locks(stdout);
    print_cpu_per_task();
    // Internal RAM is what DMA (the display's SPI) can read; PSRAM mostly isn't.
    printf("power: memory: internal free %u KB (DMA-capable %u KB, largest DMA block %u KB, lowest ever %u KB),"
           " PSRAM free %u KB\n",
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
           (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    light_sleep_print_wake_counts();
    light_sleep_print_interrupt_counts();
    raise_print_power_report();
    phone_link_print_power_report();
    printf("power: end\n");
}

static const dev_console_callbacks_t CONSOLE_CALLBACKS = {
    .set_time     = console_set_time,
    .set_timezone = console_set_timezone,
    .power_report = console_power_report,
    .time_report  = timekeeping_print_diagnostics,
    .pmic_report  = axp2101_print_registers,
    .powerlog_report = power_log_print,
    .wake_lab     = screen_wake_lab,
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

// A crash or watchdog restart resets only the CPUs: the GPIO block keeps its
// settings, and the IMU and touch chips keep their interrupt lines asserted.
// So a pin we left as a LEVEL wake interrupt (light_sleep.c: IMU INT1 held
// high, touch held low) is still enabled at the next boot, and the moment the
// BSP installs the GPIO interrupt service it fires with no handler to quiet
// it, forever: the interrupt watchdog resets us, and round it goes.
// 2026-12-08: boots 26 and 27 died this way in bsp_display_start(). Every
// driver enables its own pin's interrupt again when it sets the pin up.
static void forget_gpio_interrupts_from_before_reset(void)
{
    for (int pin = 0; pin < GPIO_NUM_MAX; pin++) {
        if (GPIO_IS_VALID_GPIO(pin)) {
            gpio_intr_disable(pin);   // also clears a pending one
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "PlonkWatch starting");
    forget_gpio_interrupts_from_before_reset();   // first: before anything installs the GPIO interrupt service

    // 1. Settings storage and the event bus.
    init_settings_storage();
    ESP_ERROR_CHECK(watch_events_init());
    settings_init();   // your preferences (12/24-hour clock, ...), before any app reads them

    // 2. The shared I2C bus and the power chip, before the display.
    // An ESP32 reset (crash, watchdog, reflash) does not reset the AXP2101, so
    // if the screen was off at that moment its rail (ALDO2) is still off. Turn
    // it on before the panel is initialised, or the watch boots to a black screen.
    ESP_ERROR_CHECK(bsp_i2c_init());   // bsp_display_start() calls it again; that's harmless
    const bool pmic_ok = axp2101_init(bsp_i2c_get_handle()) == ESP_OK;
    if (!pmic_ok) {
        ESP_LOGE(TAG, "AXP2101 init failed: no battery readout");
    } else {
        if (axp2101_set_aldo2(true) != ESP_OK) {
            ESP_LOGE(TAG, "Could not turn the display rail (ALDO2) on");
        }
        // Battery: interrupts nothing reads, and rails that feed nothing, off.
        if (axp2101_switch_off_unused() != ESP_OK) {
            ESP_LOGE(TAG, "Could not switch off the power chip's unused rails/interrupts");
        }
    }

    // 3. Display + touch.
    if (bsp_display_start() == NULL) {
        ESP_LOGE(TAG, "Display failed to start: stopping here");
        return;
    }

    i2c_scan_hit_t hits[MAX_I2C_HITS];
    i2c_scan_bus(bsp_i2c_get_handle(), hits, MAX_I2C_HITS);   // logs what it finds

    // 4. Drivers, services and the bring-up services that post events.
    if (pmic_ok) {
        xTaskCreate(battery_task, "battery", 4096, NULL, 4, NULL);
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

    // 5. The app manager takes over the screen.
    app_manager_start(&WATCH_APP_CONFIG);

    // 6. Screen sleep: off after the timeout, PWR (or a tap) wakes it. Also
    //    sets the screen's brightness, and owns the PWR button from here on.
    if (screen_start() != ESP_OK) {
        ESP_LOGE(TAG, "Screen sleep failed to start: the screen will stay on");
    }
    // Rest: still for 30 min = check in with the phone less often (rest.h).
    if (rest_start() != ESP_OK) {
        ESP_LOGE(TAG, "Rest detection failed to start");
    }

    // 7. Light sleep: everything that keeps the chip awake when it must
    //    (the screen's power locks, the wake pins) is in place now.
    if (light_sleep_start() != ESP_OK) {
        ESP_LOGE(TAG, "Light sleep failed to start: the battery will drain fast");
    }
    // 8. The battery diary in flash (power_log.h): survives a flat battery.
    if (power_log_start() != ESP_OK) {
        ESP_LOGE(TAG, "Power log failed to start: `powerlog` will be empty");
    }

    // 9. Developer console, last: its commands call into everything above.
    //    It used to start before the app manager, so a `wakelab` that arrived
    //    during boot (a PC script opening the port resets the chip, then sends
    //    at once) crashed in app_manager_go_home() on a NULL config, 2026-12-09.
    dev_console_start(&CONSOLE_CALLBACKS);
}
