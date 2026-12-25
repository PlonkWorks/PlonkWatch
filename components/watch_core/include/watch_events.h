// The watch's event bus (architecture.md, rule 1).
//
// Services POST events ("the battery changed", "the PWR button was pressed").
// Apps SUBSCRIBE to the ones they care about. Apps never talk to hardware or
// to each other directly, which is what keeps them easy to add and remove.
//
// Built on ESP-IDF's default event loop (esp_event). Handlers run in the event
// loop task, NOT in the LVGL task: a handler that touches the UI must take the
// display lock (bsp_display_lock) and check its widgets still exist.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_event.h"

ESP_EVENT_DECLARE_BASE(WATCH_EVENTS);

typedef enum {
    WATCH_EVENT_TIME_SYNCED,            // the clock and/or timezone was set. No data.
    WATCH_EVENT_PHONE_CONNECTED,        // (phone link, epic #7)
    WATCH_EVENT_PHONE_DISCONNECTED,     // (phone link, epic #7)
    WATCH_EVENT_NOTIFICATION_ADDED,     // a notification arrived (or was updated). data: watch_notification_event_t
    WATCH_EVENT_NOTIFICATION_REMOVED,   // one went away. data: watch_notification_event_t
    WATCH_EVENT_BATTERY_CHANGED,        // data: watch_battery_t
    WATCH_EVENT_SCREEN_ON,              // the screen turned on (components/power). No data.
    WATCH_EVENT_SCREEN_OFF,             // the screen turned off. No data.
    WATCH_EVENT_WRIST_RAISED,           // you lifted your wrist to look (components/power/raise.c). No data.
    WATCH_EVENT_PWR_BUTTON_PRESSED,     // a short press of the PWR button. No data.
    WATCH_EVENT_SETTINGS_CHANGED,       // a setting changed (settings.h): re-read what you show. No data.
    WATCH_EVENT_WRIST_LOWERED,          // after a raise woke the screen, the arm went down again (raise.c). No data.
    WATCH_EVENT_REST_CHANGED,           // the watch started or stopped resting (components/power/rest.c). data: bool, true = resting
} watch_event_id_t;

// Data for WATCH_EVENT_BATTERY_CHANGED.
typedef struct {
    uint8_t  percent;        // fuel-gauge estimate, 0-100 (approximate)
    uint16_t millivolts;     // battery voltage
    bool     charging;
    bool     usb_connected;
} watch_battery_t;

// Data for WATCH_EVENT_NOTIFICATION_ADDED / _REMOVED. The text itself lives in
// the notifications service (notifications_get()), not in the event.
typedef struct {
    int32_t id;                 // the phone's ID for the notification
    bool    dismissed_on_watch; // REMOVED only: true = you dismissed it on the watch,
                                // so the phone should be told; false = the phone removed it
} watch_notification_event_t;

// Create the event loop. Call once at boot, before anything posts or subscribes.
esp_err_t watch_events_init(void);

// Post an event. `data` is copied (it may be NULL when size is 0).
esp_err_t watch_events_post(watch_event_id_t id, const void *data, size_t size);

// Subscribe / unsubscribe a handler. `instance` is only needed to unsubscribe
// later; pass NULL to stay subscribed for good, as apps do (watch_app.h, on_boot).
//
// NEVER call either one while holding the display lock (so not in an app's
// on_open or on_close). Both wait for the handler that is running now, and
// handlers wait for the display lock: the screen would freeze for good (#27).
// watch_events_post() is safe anywhere: it doesn't wait for handlers.
esp_err_t watch_events_subscribe(watch_event_id_t id, esp_event_handler_t handler, void *handler_arg,
                                 esp_event_handler_instance_t *instance);
esp_err_t watch_events_unsubscribe(watch_event_id_t id, esp_event_handler_instance_t instance);

// The most recent battery state posted, so a newly opened app can show it
// straight away instead of waiting for the next event. Returns false if no
// battery event has been posted yet.
bool watch_events_last_battery(watch_battery_t *battery);
