// System: what's going on inside the watch. Battery, clock, firmware, memory,
// uptime. Refreshed every couple of seconds while it's open.
//
// It only uses services (events, timekeeping) and ESP-IDF info calls, never
// the hardware directly (architecture.md, rule 1).

#include <stdio.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#include "timekeeping.h"
#include "watch_app.h"
#include "watch_events.h"

#define TITLE_COLOR      0xFF8C1A   // PlonkWatch orange
#define TEXT_COLOR       0xFFFFFF
#define REFRESH_MS       2000

static lv_obj_t *s_body_label;
static lv_timer_t *s_refresh_timer;

// Runs in the LVGL task (lock held).
static void refresh(lv_timer_t *timer)
{
    char battery_text[64] = "Battery: waiting...";
    watch_battery_t battery;
    if (watch_events_last_battery(&battery)) {
        snprintf(battery_text, sizeof(battery_text), "Battery: %u%%  %.2f V\n%s, USB %s",
                 battery.percent, battery.millivolts / 1000.0,
                 battery.charging ? "charging" : "not charging",
                 battery.usb_connected ? "connected" : "unplugged");
    }

    char time_text[40] = "not set";
    if (timekeeping_is_valid()) {
        const time_t now = time(NULL);
        struct tm local;
        localtime_r(&now, &local);
        strftime(time_text, sizeof(time_text), "%Y-%m-%d %H:%M:%S %Z", &local);
    }

    const int64_t uptime_s = esp_timer_get_time() / 1000000;
    const esp_app_desc_t *app = esp_app_get_description();

    char text[400];
    snprintf(text, sizeof(text),
             "%s\n\n"
             "Time: %s\n"
             "Zone: %s\n\n"
             "Firmware: %s\n"
             "Built: %s %s\n"
             "ESP-IDF: %s\n\n"
             "Uptime: %lldh %02lldm %02llds\n"
             "Free RAM: %u KB internal, %u KB PSRAM",
             battery_text,
             time_text, timekeeping_get_timezone(),
             app->version, app->date, app->time, app->idf_ver,
             (long long)(uptime_s / 3600), (long long)((uptime_s / 60) % 60), (long long)(uptime_s % 60),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    lv_label_set_text(s_body_label, text);
}

static void system_info_open(lv_obj_t *screen)
{
    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS " System");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(TITLE_COLOR), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    s_body_label = lv_label_create(screen);
    lv_label_set_long_mode(s_body_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_body_label, lv_pct(88));
    lv_obj_set_style_text_font(s_body_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_body_label, lv_color_hex(TEXT_COLOR), 0);
    lv_obj_align(s_body_label, LV_ALIGN_TOP_MID, 0, 80);

    s_refresh_timer = lv_timer_create(refresh, REFRESH_MS, NULL);
    refresh(s_refresh_timer);
}

static void system_info_close(void)
{
    lv_timer_delete(s_refresh_timer);
    s_refresh_timer = NULL;
    s_body_label = NULL;
}

const watch_app_t SYSTEM_INFO_APP = {
    .name     = "System",
    .icon     = LV_SYMBOL_SETTINGS,
    .on_open  = system_info_open,
    .on_close = system_info_close,
};
