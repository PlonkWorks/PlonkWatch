// Developer console: tiny line-based commands over the USB-C serial port.
//
// For development only. Commands (one per line):
//   settime <unix_seconds>   set the clock to this UTC time
//   settz <posix_tz>         set the timezone, e.g. settz PST8PDT,M3.2.0,M11.1.0
//   power                    battery report: the latest run on battery, time
//                            in light sleep, and what kept the chip awake
//   timediag                 clock drift: RTC vs phone, ESP32 vs RTC, raw log
//   pmic                     decoded AXP2101 registers (read-only)
//   powerlog                 the battery diary (power_log.h) and the last crash
//   crash                    crash on purpose (abort), to test crash capture
//   wakelab                  screen off, then wake it step by step, buzzing each step's number
//
// The PC side is tools/set_watch_time.py, tools/power_report.py and
// tools/diag_report.py. The
// console only parses commands; what they DO is up to the callbacks it's given.
#pragma once

#include <time.h>
#include "esp_err.h"

typedef struct {
    // A valid `settime` arrived. Return ESP_OK if the time was set.
    esp_err_t (*set_time)(time_t utc_seconds);
    // A `settz` arrived. Return ESP_OK if the timezone was accepted and saved.
    esp_err_t (*set_timezone)(const char *posix_tz);
    // `power` arrived: print the report, each line starting with "power:".
    void (*power_report)(void);
    // `timediag` arrived: print lines starting with "timediag:", ending "timediag: end".
    void (*time_report)(void);
    // `pmic` arrived: print lines starting with "pmic:", ending "pmic: end".
    void (*pmic_report)(void);
    // `powerlog` arrived: print lines starting with "powerlog:", ending "powerlog: end".
    void (*powerlog_report)(void);
    void (*wake_lab)(void);           // `wakelab`: a slow-motion screen wake
} dev_console_callbacks_t;

// Start listening for commands in a background task. `callbacks` must stay
// valid for as long as the console runs (e.g. a static const).
esp_err_t dev_console_start(const dev_console_callbacks_t *callbacks);
