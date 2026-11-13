// settings: your preferences, saved in NVS so they survive reboots and
// ordinary reflashing (an `idf.py erase-flash` resets them to the defaults).
//
// Changing one posts WATCH_EVENT_SETTINGS_CHANGED, so anything showing it
// (the watch face, say) can update straight away.
//
// Adding a setting: a getter + setter here, a field + NVS key in settings.c,
// and a row in apps/settings/settings_app.c.
#pragma once

#include <stdbool.h>
#include "esp_err.h"

// Load the saved settings (or the defaults). Call once at boot, after NVS is
// initialised and before any app reads a setting.
esp_err_t settings_init(void);

// Clock format: false = 12-hour ("1:05 PM", the default), true = 24-hour ("13:05").
bool settings_clock_24_hour(void);
esp_err_t settings_set_clock_24_hour(bool use_24_hour);
