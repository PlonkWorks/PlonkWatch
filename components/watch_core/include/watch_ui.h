// The display lock, for apps (architecture.md, rule 4).
//
// LVGL may only be touched while holding this lock. App code that runs in the
// LVGL task (on_open, on_close, lv_timer callbacks, widget event callbacks)
// ALREADY holds it. Code that runs anywhere else, like an event-bus handler,
// must take it, and must check its widgets still exist (the app may have been
// closed in the meantime):
//
//     static void on_battery_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
//     {
//         if (!watch_ui_lock()) return;
//         if (s_battery_label != NULL) {        // NULL once on_close has run
//             lv_label_set_text(s_battery_label, ...);
//         }
//         watch_ui_unlock();
//     }
//
// The lock is recursive, so taking it while already holding it is fine.
#pragma once

#include <stdbool.h>

// Wait for the display lock. Returns false only if something is badly wrong.
bool watch_ui_lock(void);
void watch_ui_unlock(void);
