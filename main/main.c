// PlonkWatch: Phase 1 bring-up firmware.
//
// What this does (and nothing more, on purpose):
//   1. Starts the display + touch through the Waveshare BSP.
//   2. Scans the shared I2C bus and logs which chips answer.
//   3. Shows a "hello" screen with the scan results on the AMOLED.
//   4. Starts the AXP2101 power chip driver and shows battery/USB status,
//      refreshed every few seconds.
//   5. Starts the PCF85063 real-time clock, loads its time into the system
//      clock at boot, and shows HH:MM:SS (UTC) on screen.
//   6. Starts a developer console on the USB port so the PC can set the time
//      (tools/set_watch_time.py), until the phone can.
//
// This is a bring-up test, not the real watch architecture. The real structure
// (components/, apps/, the app manager) arrives with epics #4 onwards.

#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>

#include "esp_log.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "axp2101.h"
#include "pcf85063.h"
#include "dev_console.h"
#include "i2c_scan.h"

static const char *TAG = "plonkwatch";

// How often the bring-up screen refreshes the battery/USB readout.
#define POWER_STATUS_PERIOD_MS 5000

// How often the on-screen clock refreshes.
#define CLOCK_REFRESH_PERIOD_MS 1000

// Label at the bottom of the screen showing battery/USB status.
// Created in show_hello_screen(), updated by power_status_task().
static lv_obj_t *s_power_label;

// Label under the title showing the system time (UTC for now).
// Created in show_hello_screen(), updated by clock_task().
static lv_obj_t *s_clock_label;

// Not full brightness: the panel boots at 100%, which is hard on the eyes and the
// 400 mAh battery. Power management (epic #5) will own this properly.
#define BRINGUP_BRIGHTNESS_PERCENT 60

// More than enough room: six chips are expected on the bus.
#define MAX_I2C_HITS 16

// Build the hello screen. Must be called while holding the display lock.
static void show_hello_screen(const i2c_scan_hit_t *hits, size_t hit_count)
{
    lv_obj_t *screen = lv_screen_active();

    // Black background: black AMOLED pixels are switched off and cost no power.
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "PlonkWatch");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFF8C1A), 0);  // warm orange
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 60);

    s_clock_label = lv_label_create(screen);
    lv_label_set_text(s_clock_label, "--:--:--");
    lv_obj_set_style_text_font(s_clock_label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_clock_label, lv_color_white(), 0);
    lv_obj_align(s_clock_label, LV_ALIGN_TOP_MID, 0, 115);

    // List the I2C scan results, one chip per line.
    char text[512];
    int used = snprintf(text, sizeof(text), "I2C scan: %u chip(s)\n\n", (unsigned)hit_count);
    for (size_t i = 0; i < hit_count && i < MAX_I2C_HITS && used < (int)sizeof(text); i++) {
        used += snprintf(text + used, sizeof(text) - used, "0x%02X  %s\n",
                         hits[i].address, hits[i].likely_chip);
    }

    lv_obj_t *results = lv_label_create(screen);
    lv_label_set_text(results, text);
    lv_label_set_long_mode(results, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(results, BSP_LCD_H_RES - 40);  // 20 px margin each side
    lv_obj_set_style_text_font(results, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(results, lv_color_white(), 0);
    lv_obj_align(results, LV_ALIGN_TOP_MID, 0, 160);

    s_power_label = lv_label_create(screen);
    lv_label_set_text(s_power_label, "Power: reading...");
    lv_obj_set_width(s_power_label, BSP_LCD_H_RES - 40);
    lv_obj_set_style_text_align(s_power_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_power_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_power_label, lv_color_hex(0x7CFC9A), 0);  // soft green
    lv_obj_align(s_power_label, LV_ALIGN_BOTTOM_MID, 0, -50);
}

// At boot: if the real-time clock holds a valid time, copy it into the system
// clock (the RTC stores UTC, and so does the system clock until the phone
// sends a timezone).
static void load_system_clock_from_rtc(void)
{
    struct tm utc;
    bool valid;
    if (pcf85063_read_time(&utc, &valid) != ESP_OK) {
        ESP_LOGE(TAG, "RTC read failed");
        return;
    }

    char text[32];
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &utc);
    if (!valid) {
        ESP_LOGW(TAG, "RTC says %s UTC but it's NOT valid (oscillator stopped or bad data). "
                      "Set the time with tools/set_watch_time.py", text);
        return;
    }

    // mktime() reads struct tm as local time; local time is UTC here (TZ is
    // set to "UTC0" in app_main), so this gives the right Unix timestamp.
    const struct timeval now = {.tv_sec = mktime(&utc), .tv_usec = 0};
    settimeofday(&now, NULL);
    ESP_LOGI(TAG, "System clock set from RTC: %s UTC", text);
}

// Called by the developer console's `settime` command: set the RTC and the
// system clock to the same UTC time.
static esp_err_t set_clock(time_t utc_seconds)
{
    struct tm utc;
    gmtime_r(&utc_seconds, &utc);

    const esp_err_t result = pcf85063_write_time(&utc);
    if (result != ESP_OK) {
        return result;
    }
    const struct timeval now = {.tv_sec = utc_seconds, .tv_usec = 0};
    settimeofday(&now, NULL);

    char text[32];
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &utc);
    ESP_LOGI(TAG, "Clock set to %s UTC (RTC + system clock)", text);
    return ESP_OK;
}

// Once a second: show the system time on screen.
// Bring-up only. The real watch face arrives with epic #9.
static void clock_task(void *unused)
{
    char text[16];
    while (true) {
        const time_t now = time(NULL);
        struct tm utc;
        gmtime_r(&now, &utc);
        strftime(text, sizeof(text), "%H:%M:%S", &utc);

        bsp_display_lock(0);
        lv_label_set_text(s_clock_label, text);
        bsp_display_unlock();

        vTaskDelay(pdMS_TO_TICKS(CLOCK_REFRESH_PERIOD_MS));
    }
}

// Every few seconds: read the AXP2101, log it, and show it on screen.
// Bring-up only. The real version lives in the power service (epic #5).
static void power_status_task(void *unused)
{
    char text[160];

    while (true) {
        axp2101_status_t status;
        if (axp2101_read_status(&status) == ESP_OK) {
            ESP_LOGI(TAG, "Battery %u%% %u mV (%s, %s) | USB %s %u mV | system %u mV | battery %s",
                     status.battery_percent, status.battery_mv,
                     axp2101_charge_state_name(status.charge_state),
                     axp2101_battery_flow_name(status.battery_flow),
                     status.usb_power_good ? "good" : "absent", status.usb_mv,
                     status.system_mv,
                     status.battery_present ? "present" : "NOT detected");

            snprintf(text, sizeof(text), "Battery %u%%  %.2f V\n%s\nUSB %s",
                     status.battery_percent, status.battery_mv / 1000.0,
                     axp2101_charge_state_name(status.charge_state),
                     status.usb_power_good ? "connected" : "unplugged");
        } else {
            snprintf(text, sizeof(text), "Power chip read failed");
        }

        bsp_display_lock(0);
        lv_label_set_text(s_power_label, text);
        bsp_display_unlock();

        vTaskDelay(pdMS_TO_TICKS(POWER_STATUS_PERIOD_MS));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "PlonkWatch bring-up starting");

    // The system clock runs in UTC until the phone link (epic #7) sends a timezone.
    setenv("TZ", "UTC0", 1);
    tzset();

    // Display + touch. This also brings up the shared I2C bus (the touch chip
    // lives on it), so the touch controller is out of reset before we scan.
    if (bsp_display_start() == NULL) {
        ESP_LOGE(TAG, "Display failed to start: stopping here");
        return;
    }
    ESP_ERROR_CHECK(bsp_display_brightness_set(BRINGUP_BRIGHTNESS_PERCENT));

    // The BSP owns the bus; we only borrow its handle. Probes are thread-safe
    // with LVGL's touch polling (the IDF I2C master driver locks the bus).
    i2c_scan_hit_t hits[MAX_I2C_HITS];
    size_t hit_count = i2c_scan_bus(bsp_i2c_get_handle(), hits, MAX_I2C_HITS);

    bsp_display_lock(0);  // 0 = wait as long as it takes
    show_hello_screen(hits, hit_count);
    bsp_display_unlock();

    ESP_LOGI(TAG, "Bring-up screen is up");

    // Power chip: attach our driver to the same shared bus.
    if (axp2101_init(bsp_i2c_get_handle()) == ESP_OK) {
        xTaskCreate(power_status_task, "power_status", 4096, NULL, 5, NULL);
    } else {
        ESP_LOGE(TAG, "AXP2101 init failed: no battery readout");
    }

    // Real-time clock: load its time into the system clock, then show it.
    if (pcf85063_init(bsp_i2c_get_handle()) == ESP_OK) {
        load_system_clock_from_rtc();
        xTaskCreate(clock_task, "clock", 3072, NULL, 5, NULL);
        dev_console_start(set_clock);
    } else {
        ESP_LOGE(TAG, "PCF85063 init failed: no clock");
    }
}
