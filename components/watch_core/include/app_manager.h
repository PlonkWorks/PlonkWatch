// App manager: decides which app is on screen and handles navigation.
//
//   Home = the watch face.
//   Watch face, swipe LEFT  -> app launcher
//   Any other app, swipe RIGHT -> back home
//   PWR button (short press)   -> back home, from anywhere
//
// (Swipe UP for notifications arrives with epic #8.)
//
// Every function here takes the display lock itself, and the lock is
// recursive, so they're safe to call from LVGL callbacks AND from other tasks.
#pragma once

#include <stddef.h>
#include "watch_app.h"

// Start the app manager and show the home app. `apps` are listed in the
// launcher in this order (the home app doesn't need to be among them).
void app_manager_start(const watch_app_t *home_app, const watch_app_t *const apps[], size_t app_count);

// Close the current app and open `app`.
void app_manager_open(const watch_app_t *app);

// Back to the watch face.
void app_manager_go_home(void);

// Open the app launcher.
void app_manager_open_launcher(void);
