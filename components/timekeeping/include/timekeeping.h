// Timekeeping service: the watch's sense of time.
//
// - The PCF85063 RTC holds UTC and keeps counting while the watch is off.
// - At boot, timekeeping_init() copies the RTC into the ESP32's system clock,
//   so time(), localtime() etc. just work everywhere.
// - The timezone is a POSIX TZ string (e.g. "PST8PDT,M3.2.0,M11.1.0", which
//   includes the daylight-saving rules). It's saved in NVS, so it survives
//   reboots. Until one is set, the watch runs in UTC.
// - For now the time and timezone are set from the PC (tools/set_watch_time.py
//   via the dev console); later the phone link (epic #7) will set them.
#pragma once

#include <stdbool.h>
#include <time.h>
#include "esp_err.h"

// Longest timezone string we store (POSIX TZ strings are typically under 40).
#define TIMEKEEPING_MAX_TZ_LENGTH 64

// Load the saved timezone and copy the RTC's time into the system clock.
// Call after nvs_flash_init() and pcf85063_init().
esp_err_t timekeeping_init(void);

// Set the clock (RTC + system clock) to a UTC time.
esp_err_t timekeeping_set_utc(time_t utc_seconds);

// Set and save the timezone (a POSIX TZ string).
esp_err_t timekeeping_set_timezone(const char *posix_tz);

// The current timezone string (never NULL; "UTC0" until one is set).
const char *timekeeping_get_timezone(void);

// True once the clock holds a real time: a valid RTC at boot, or set since.
bool timekeeping_is_valid(void);
