// Watch face: the home screen.
//
// What the face looks like is not in this file. A face is a JSON file
// (faces/*.json, docs/making-a-face.md) drawn by components/face_engine; the
// wearer picks one in Settings. This file is the plumbing: it collects the
// values a face can show (time, battery, phone, notifications), hands them to
// the engine, and does so again whenever one of them changes.

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"

#include "face_store.h"
#include "notifications.h"
#include "phone_link.h"
#include "settings.h"
#include "theme.h"
#include "timekeeping.h"
#include "watch_app.h"
#include "watch_events.h"
#include "watch_ui.h"

static const char *TAG = "watchface";

#define ONE_SECOND_MS  1000
#define ONE_MINUTE_S   60

static face_t *s_face;               // the face on screen; NULL while the app is closed
static lv_timer_t *s_tick_timer;
static esp_event_handler_instance_t s_battery_subscription;
static esp_event_handler_instance_t s_phone_connected_subscription;
static esp_event_handler_instance_t s_phone_disconnected_subscription;
static esp_event_handler_instance_t s_notification_added_subscription;
static esp_event_handler_instance_t s_notification_removed_subscription;
static esp_event_handler_instance_t s_settings_subscription;
static esp_event_handler_instance_t s_screen_off_subscription;
static esp_event_handler_instance_t s_screen_on_subscription;

// Everything a face can show, as it is right now.
static void read_values(face_values_t *values)
{
    memset(values, 0, sizeof(*values));

    const time_t now = time(NULL);
    localtime_r(&now, &values->local_time);
    values->clock_set = timekeeping_is_valid();
    values->clock_24_hour = settings_clock_24_hour();

    watch_battery_t battery;
    if (watch_events_last_battery(&battery)) {
        values->battery_known = true;
        values->battery_percent = battery.percent;
        values->charging = battery.charging;
    }
    values->phone_connected = phone_link_is_connected();
    values->unread_count = (unsigned)notifications_unread_count();
}

// Lock held. Show the current values, and wake up again when the face next
// has something new to show.
static void refresh(void)
{
    face_values_t values;
    read_values(&values);
    face_update(s_face, &values);

    // A face with no seconds on it changes once a minute, so it sleeps until
    // the minute turns instead of waking every second to find nothing new.
    uint32_t wait_ms = ONE_SECOND_MS;
    if (!face_shows_seconds(s_face) && values.clock_set) {
        wait_ms = (uint32_t)(ONE_MINUTE_S - values.local_time.tm_sec % ONE_MINUTE_S) * ONE_SECOND_MS;
    }
    lv_timer_set_period(s_tick_timer, wait_ms);
    lv_timer_reset(s_tick_timer);
}

// Runs in the LVGL task (lock held).
static void on_tick(lv_timer_t *timer)
{
    refresh();
}

// Runs in the event loop task whenever something a face shows has changed
// (battery, phone, notifications, a setting): take the lock, check the app is
// still open, and redraw.
static void on_values_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_face != NULL) {
        refresh();
    }
    watch_ui_unlock();
}

// The tick wakes the chip. While the screen is off there is nothing to paint,
// so the tick pauses. On wake the face shows the current time at once, then
// the tick resumes. Runs on the event loop, so it takes the display lock.
static void on_screen(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_face != NULL) {
        if (id == WATCH_EVENT_SCREEN_OFF) {
            lv_timer_pause(s_tick_timer);
        } else {
            lv_timer_resume(s_tick_timer);
            refresh();
        }
    }
    watch_ui_unlock();
}

// The face the wearer chose. If its file is broken, fall back to the first
// built-in face: the watch must always tell the time.
static face_t *load_chosen_face(void)
{
    char error[96];
    const size_t chosen = face_store_index_of(settings_watch_face());
    face_t *face = face_store_load(chosen, error, sizeof(error));
    if (face == NULL) {
        ESP_LOGE(TAG, "Face \"%s\" won't load: %s", face_store_id(chosen), error);
        face = face_store_load(0, error, sizeof(error));
        if (face == NULL) {
            ESP_LOGE(TAG, "The first face won't load either: %s", error);
        }
    }
    return face;
}

static void watchface_open(lv_obj_t *screen)
{
    s_face = load_chosen_face();
    if (s_face == NULL) {
        // Only a broken build gets here. Say so on the screen, not just in the log.
        lv_obj_t *label = lv_label_create(screen);
        lv_label_set_text(label, "No watch face");
        theme_text_role(label, THEME_ROLE_ERROR);
        lv_obj_center(label);
        return;
    }
    ESP_LOGI(TAG, "Face: %s", face_name(s_face));

    face_values_t values;
    read_values(&values);
    face_build(s_face, screen, &values);

    s_tick_timer = lv_timer_create(on_tick, ONE_SECOND_MS, NULL);
    refresh();   // sets the tick's real period

    watch_events_subscribe(WATCH_EVENT_BATTERY_CHANGED, on_values_changed, NULL, &s_battery_subscription);
    watch_events_subscribe(WATCH_EVENT_PHONE_CONNECTED, on_values_changed, NULL, &s_phone_connected_subscription);
    watch_events_subscribe(WATCH_EVENT_PHONE_DISCONNECTED, on_values_changed, NULL,
                           &s_phone_disconnected_subscription);
    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_ADDED, on_values_changed, NULL,
                           &s_notification_added_subscription);
    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_REMOVED, on_values_changed, NULL,
                           &s_notification_removed_subscription);
    watch_events_subscribe(WATCH_EVENT_SETTINGS_CHANGED, on_values_changed, NULL, &s_settings_subscription);
    watch_events_subscribe(WATCH_EVENT_SCREEN_OFF, on_screen, NULL, &s_screen_off_subscription);
    watch_events_subscribe(WATCH_EVENT_SCREEN_ON, on_screen, NULL, &s_screen_on_subscription);
}

static void watchface_close(void)
{
    if (s_face == NULL) {
        return;   // the face never loaded: nothing was started
    }
    lv_timer_delete(s_tick_timer);
    s_tick_timer = NULL;
    watch_events_unsubscribe(WATCH_EVENT_BATTERY_CHANGED, s_battery_subscription);
    watch_events_unsubscribe(WATCH_EVENT_PHONE_CONNECTED, s_phone_connected_subscription);
    watch_events_unsubscribe(WATCH_EVENT_PHONE_DISCONNECTED, s_phone_disconnected_subscription);
    watch_events_unsubscribe(WATCH_EVENT_NOTIFICATION_ADDED, s_notification_added_subscription);
    watch_events_unsubscribe(WATCH_EVENT_NOTIFICATION_REMOVED, s_notification_removed_subscription);
    watch_events_unsubscribe(WATCH_EVENT_SETTINGS_CHANGED, s_settings_subscription);
    watch_events_unsubscribe(WATCH_EVENT_SCREEN_OFF, s_screen_off_subscription);
    watch_events_unsubscribe(WATCH_EVENT_SCREEN_ON, s_screen_on_subscription);

    // The handlers check s_face before touching the UI, so clear it first.
    face_t *face = s_face;
    s_face = NULL;
    face_unbuild(face);
    face_free(face);
}

const watch_app_t WATCHFACE_APP = {
    .name     = "Watch face",
    .icon     = LV_SYMBOL_HOME,
    .on_open  = watchface_open,
    .on_close = watchface_close,
};
