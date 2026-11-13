// PlonkWatch: Phase 1 bring-up firmware.
//
// What this does (and nothing more, on purpose):
//   1. Starts the display + touch through the Waveshare BSP.
//   2. Scans the shared I2C bus and logs which chips answer.
//   3. Shows a "hello" screen with the scan results on the AMOLED.
//   4. Starts the AXP2101 power chip driver and shows battery/USB status,
//      refreshed every few seconds.
//
// This is a bring-up test, not the real watch architecture. The real structure
// (components/, apps/, the app manager) arrives with epics #4 onwards.

#include <stdio.h>

#include "esp_log.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "axp2101.h"
#include "i2c_scan.h"

static const char *TAG = "plonkwatch";

// How often the bring-up screen refreshes the battery/USB readout.
#define POWER_STATUS_PERIOD_MS 5000

// Label at the bottom of the screen showing battery/USB status.
// Created in show_hello_screen(), updated by power_status_task().
static lv_obj_t *s_power_label;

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
    lv_obj_align(results, LV_ALIGN_TOP_MID, 0, 150);

    s_power_label = lv_label_create(screen);
    lv_label_set_text(s_power_label, "Power: reading...");
    lv_obj_set_width(s_power_label, BSP_LCD_H_RES - 40);
    lv_obj_set_style_text_align(s_power_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_power_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_power_label, lv_color_hex(0x7CFC9A), 0);  // soft green
    lv_obj_align(s_power_label, LV_ALIGN_BOTTOM_MID, 0, -50);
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
}
