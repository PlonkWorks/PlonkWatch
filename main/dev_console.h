// Developer console: tiny line-based commands over the USB-C serial port.
//
// For development only, until the phone link (epic #7) can set the clock.
// Commands (one per line):
//   settime <unix_seconds>   set the clock to this UTC time
//
// The PC side is tools/set_watch_time.py.
#pragma once

#include <time.h>
#include "esp_err.h"

// Called when a valid `settime` command arrives. Return ESP_OK if the time was set.
typedef esp_err_t (*dev_console_set_time_cb_t)(time_t utc_seconds);

// Start listening for commands in a background task.
esp_err_t dev_console_start(dev_console_set_time_cb_t on_set_time);
