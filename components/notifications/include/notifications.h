// Notifications service (epic #8): holds the phone's notifications and tells
// you when one arrives.
//
//   phone sends one     -> notifications_add()            -> WATCH_EVENT_NOTIFICATION_ADDED
//                          (the phone link buzzes; this service does not)
//   phone removes one   -> notifications_remove_from_phone() -> WATCH_EVENT_NOTIFICATION_REMOVED
//   you dismiss one     -> notifications_dismiss()        -> WATCH_EVENT_NOTIFICATION_REMOVED
//                          (dismissed_on_watch = true, so phone_link tells the phone)
//
// A new notification does NOT light the screen: you choose whether to look
// (Aaron, 2026-11-13; docs/architecture.md section 6). The phone link buzzes,
// once per radio session, so a batch does not buzz once per message.
//
// The watch keeps the newest NOTIFICATION_STORE_CAPACITY; they're in RAM only,
// so a reboot clears them (the phone still has them).
//
// Every function is thread-safe. Apps read through notifications_get(), which
// hands out a COPY, so nothing can change underneath the UI.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "notification_store.h"

// Call once at boot, after watch_events_init() and motor_init(), and before
// the phone link starts.
esp_err_t notifications_init(void);

// A notification from the phone: store it (replacing one with the same ID)
// and post WATCH_EVENT_NOTIFICATION_ADDED. Returns true only when this id
// was not already stored.
bool notifications_add(int32_t id, const char *app, const char *title, const char *body);

// The phone says this notification is gone (you dealt with it on the phone).
void notifications_remove_from_phone(int32_t id);

// You dismissed this notification on the watch. Returns false if it was
// already gone.
bool notifications_dismiss(int32_t id);

// How many notifications the watch holds, and how many you haven't looked at.
size_t notifications_count(void);
size_t notifications_unread_count(void);

// Copy the notification at `index` (0 = newest) into `copy`. Returns false if
// there isn't one at that index.
bool notifications_get(size_t index, notification_t *copy);

// You've looked at the list: nothing is "new" any more.
void notifications_mark_all_read(void);
