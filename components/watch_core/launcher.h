// The app launcher's UI: a scrolling list of apps. Internal to watch_core;
// app_manager wraps it as an app.
#pragma once

#include <stddef.h>
#include "watch_app.h"

// Build the launcher onto `screen`. Tapping an app calls app_manager_open().
void launcher_build(lv_obj_t *screen, const watch_app_t *const apps[], size_t app_count);
