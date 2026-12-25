// App manager: decides which app is on screen and handles navigation.
//
//   Home = the watch face.
//   Watch face, swipe LEFT     -> app launcher
//   Watch face, swipe UP       -> the "swipe up" app (notifications)
//   Any other app, swipe RIGHT -> back home
//   PWR button (short press)   -> back home (handled by components/power/screen.c,
//                                 which also uses it to turn the screen on and off)
//
// Every function here takes the display lock itself, and the lock is
// recursive, so they're safe to call from LVGL callbacks AND from other tasks.
// (The exception is app_manager_start(): call it without the lock.)
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "watch_app.h"

typedef struct {
    const watch_app_t *home;             // the watch face
    const watch_app_t *swipe_up;         // opened by swiping up on the watch face (may be NULL)
    const watch_app_t *const *apps;      // what the launcher lists, in this order
    size_t app_count;
} app_manager_config_t;

// Start the app manager: give every app its on_boot call, then show the home
// app. Call once, NOT holding the display lock. `config` must stay valid.
void app_manager_start(const app_manager_config_t *config);

// Close the current app and open `app`.
void app_manager_open(const watch_app_t *app);

// Back to the watch face.
void app_manager_go_home(void);

// Open the app launcher.
void app_manager_open_launcher(void);

// True while the watch face is showing.
bool app_manager_is_home(void);
