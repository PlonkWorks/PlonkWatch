// Developer console: tiny line-based commands over the USB-C serial port.
//
// For development only, until the phone link (epic #7) can set the clock.
// Commands (one per line):
//   settime <unix_seconds>   set the clock to this UTC time
//   settz <posix_tz>         set the timezone, e.g. settz PST8PDT,M3.2.0,M11.1.0
//
// The PC side is tools/set_watch_time.py. The console only parses commands;
// what they DO is up to the callbacks it's given.
#pragma once

#include <time.h>
#include "esp_err.h"

typedef struct {
    // A valid `settime` arrived. Return ESP_OK if the time was set.
    esp_err_t (*set_time)(time_t utc_seconds);
    // A `settz` arrived. Return ESP_OK if the timezone was accepted and saved.
    esp_err_t (*set_timezone)(const char *posix_tz);
} dev_console_callbacks_t;

// Start listening for commands in a background task. `callbacks` must stay
// valid for as long as the console runs (e.g. a static const).
esp_err_t dev_console_start(const dev_console_callbacks_t *callbacks);
