// Watch face: the home screen. Big local time, the date, the battery, and how
// many notifications came in since you last looked.
//
// Mostly black on purpose: black AMOLED pixels are switched off and cost no
// power. A nicer, purpose-made font arrives with the UI epic (#9); for now the
// largest built-in font is scaled up.

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "notifications.h"
#include "phone_link.h"
#include "timekeeping.h"
#include "watch_app.h"
#include "watch_events.h"
#include "watch_ui.h"

#define TIME_COLOR       0xFFFFFF
#define DATE_COLOR       0xFF8C1A   // PlonkWatch orange
#define BATTERY_COLOR    0x7CFC9A   // soft green
#define PHONE_COLOR      0x4FA3FF   // Bluetooth blue
#define NEW_COLOR        0xFFD24F   // warm yellow: "something came in"
#define HINT_COLOR       0x555555   // dim grey

// The time is drawn in Montserrat 48 scaled up 2.5x. LVGL's scale unit is
// 1/256 (256 = 100%).
#define TIME_SCALE       (256 * 5 / 2)

// How often to check the clock. The display only changes once a minute.
#define TICK_PERIOD_MS   1000

static lv_obj_t *s_time_label;
static lv_obj_t *s_date_label;
static lv_obj_t *s_battery_label;
static lv_obj_t *s_phone_label;      // a Bluetooth symbol while the phone is connected
static lv_obj_t *s_new_label;        // "N new" notifications, or empty
static lv_timer_t *s_tick_timer;
static esp_event_handler_instance_t s_battery_subscription;
static esp_event_handler_instance_t s_phone_connected_subscription;
static esp_event_handler_instance_t s_phone_disconnected_subscription;
static esp_event_handler_instance_t s_notification_added_subscription;
static esp_event_handler_instance_t s_notification_removed_subscription;
// What's on screen now. Comparing the formatted text (not just the minute)
// means a timezone change shows up within a second, too.
static char s_shown_time[8];

// Pick a battery glyph for the level (glyphs are built into the Montserrat fonts).
static const char *battery_symbol(const watch_battery_t *battery)
{
    if (battery->charging) return LV_SYMBOL_CHARGE;
    if (battery->percent >= 90) return LV_SYMBOL_BATTERY_FULL;
    if (battery->percent >= 65) return LV_SYMBOL_BATTERY_3;
    if (battery->percent >= 35) return LV_SYMBOL_BATTERY_2;
    if (battery->percent >= 10) return LV_SYMBOL_BATTERY_1;
    return LV_SYMBOL_BATTERY_EMPTY;
}

// Must be called with the display lock held.
static void show_battery(const watch_battery_t *battery)
{
    char text[24];
    snprintf(text, sizeof(text), "%s %u%%", battery_symbol(battery), battery->percent);
    lv_label_set_text(s_battery_label, text);
}

// Runs in the LVGL task (lock held): refresh the time when the minute changes.
static void on_tick(lv_timer_t *timer)
{
    if (!timekeeping_is_valid()) {
        lv_label_set_text(s_time_label, "--:--");
        lv_label_set_text(s_date_label, "clock not set");
        return;
    }

    const time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);

    char time_text[sizeof(s_shown_time)];
    strftime(time_text, sizeof(time_text), "%H:%M", &local);
    if (strcmp(time_text, s_shown_time) == 0) {
        return;  // nothing visible changed
    }
    strcpy(s_shown_time, time_text);
    lv_label_set_text(s_time_label, time_text);

    char date_text[24];
    strftime(date_text, sizeof(date_text), "%a %d %b", &local);   // e.g. "Fri 13 Nov"
    lv_label_set_text(s_date_label, date_text);
}

// Runs in the event loop task: take the lock, and check we're still open.
static void on_battery_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_battery_label != NULL) {
        show_battery((const watch_battery_t *)data);
    }
    watch_ui_unlock();
}

// Must be called with the display lock held.
static void show_phone(bool connected)
{
    lv_label_set_text(s_phone_label, connected ? LV_SYMBOL_BLUETOOTH : "");
}

// Runs in the event loop task: take the lock, and check we're still open.
static void on_phone_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_phone_label != NULL) {
        show_phone(id == WATCH_EVENT_PHONE_CONNECTED);
    }
    watch_ui_unlock();
}

// Must be called with the display lock held.
static void show_new_notifications(void)
{
    const size_t unread = notifications_unread_count();
    if (unread == 0) {
        lv_label_set_text(s_new_label, "");
        return;
    }
    char text[24];
    snprintf(text, sizeof(text), LV_SYMBOL_BELL " %u new", (unsigned)unread);
    lv_label_set_text(s_new_label, text);
}

// Runs in the event loop task: take the lock, and check we're still open.
static void on_notifications_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_new_label != NULL) {
        show_new_notifications();
    }
    watch_ui_unlock();
}

static void watchface_open(lv_obj_t *screen)
{
    s_battery_label = lv_label_create(screen);
    lv_label_set_text(s_battery_label, "");
    lv_obj_set_style_text_font(s_battery_label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_battery_label, lv_color_hex(BATTERY_COLOR), 0);
    lv_obj_align(s_battery_label, LV_ALIGN_TOP_MID, 0, 40);

    s_phone_label = lv_label_create(screen);
    lv_obj_set_style_text_font(s_phone_label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_phone_label, lv_color_hex(PHONE_COLOR), 0);
    lv_obj_align(s_phone_label, LV_ALIGN_TOP_MID, 0, 80);

    s_time_label = lv_label_create(screen);
    lv_obj_set_style_text_font(s_time_label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_time_label, lv_color_hex(TIME_COLOR), 0);
    lv_obj_set_style_transform_scale(s_time_label, TIME_SCALE, 0);
    lv_obj_set_style_transform_pivot_x(s_time_label, lv_pct(50), 0);   // scale around the centre
    lv_obj_set_style_transform_pivot_y(s_time_label, lv_pct(50), 0);
    lv_obj_align(s_time_label, LV_ALIGN_CENTER, 0, -30);

    s_date_label = lv_label_create(screen);
    lv_obj_set_style_text_font(s_date_label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_date_label, lv_color_hex(DATE_COLOR), 0);
    lv_obj_align(s_date_label, LV_ALIGN_CENTER, 0, 70);

    s_new_label = lv_label_create(screen);
    lv_obj_set_style_text_font(s_new_label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_new_label, lv_color_hex(NEW_COLOR), 0);
    lv_obj_align(s_new_label, LV_ALIGN_CENTER, 0, 120);

    lv_obj_t *hint = lv_label_create(screen);
    lv_label_set_text(hint, LV_SYMBOL_UP " notifications    " LV_SYMBOL_LEFT " apps");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(HINT_COLOR), 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -40);

    // Show the battery straight away if we know it, then follow updates.
    watch_battery_t battery;
    if (watch_events_last_battery(&battery)) {
        show_battery(&battery);
    }
    watch_events_subscribe(WATCH_EVENT_BATTERY_CHANGED, on_battery_changed, NULL, &s_battery_subscription);

    // Same for the phone: current state now, then follow connect/disconnect.
    show_phone(phone_link_is_connected());
    watch_events_subscribe(WATCH_EVENT_PHONE_CONNECTED, on_phone_changed, NULL, &s_phone_connected_subscription);
    watch_events_subscribe(WATCH_EVENT_PHONE_DISCONNECTED, on_phone_changed, NULL, &s_phone_disconnected_subscription);

    // And notifications: the count now, then follow arrivals and removals.
    show_new_notifications();
    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_ADDED, on_notifications_changed, NULL,
                           &s_notification_added_subscription);
    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_REMOVED, on_notifications_changed, NULL,
                           &s_notification_removed_subscription);

    s_shown_time[0] = '\0';   // force the first draw
    s_tick_timer = lv_timer_create(on_tick, TICK_PERIOD_MS, NULL);
    on_tick(s_tick_timer);
}

static void watchface_close(void)
{
    lv_timer_delete(s_tick_timer);
    watch_events_unsubscribe(WATCH_EVENT_BATTERY_CHANGED, s_battery_subscription);
    watch_events_unsubscribe(WATCH_EVENT_PHONE_CONNECTED, s_phone_connected_subscription);
    watch_events_unsubscribe(WATCH_EVENT_PHONE_DISCONNECTED, s_phone_disconnected_subscription);
    watch_events_unsubscribe(WATCH_EVENT_NOTIFICATION_ADDED, s_notification_added_subscription);
    watch_events_unsubscribe(WATCH_EVENT_NOTIFICATION_REMOVED, s_notification_removed_subscription);
    s_tick_timer = NULL;
    s_time_label = NULL;      // the handler checks this before touching the UI
    s_date_label = NULL;
    s_battery_label = NULL;
    s_phone_label = NULL;
    s_new_label = NULL;
}

const watch_app_t WATCHFACE_APP = {
    .name     = "Watch face",
    .icon     = LV_SYMBOL_HOME,
    .on_open  = watchface_open,
    .on_close = watchface_close,
};
