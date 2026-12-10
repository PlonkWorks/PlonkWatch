// Timekeeping service: the watch's sense of time.
//
// - The PCF85063 RTC holds UTC and keeps counting while the watch is off.
// - At boot, timekeeping_init() copies the RTC into the ESP32's system clock,
//   so time(), localtime() etc. just work everywhere.
// - The timezone is a POSIX TZ string (e.g. "PST8PDT,M3.2.0,M11.1.0", which
//   includes the daylight-saving rules). It's saved in NVS, so it survives
//   reboots. Until one is set, the watch runs in UTC.
// - The phone sets the time at every check-in (timekeeping_sync_from_phone);
//   the PC can set it too (tools/set_watch_time.py via the dev console).
// - The ESP32 keeps the system clock through light sleep on its internal RC
//   oscillator (there is no 32 kHz crystal for it on this board), so it drifts
//   more than the RTC. docs/hardware.md section 5 has the numbers once measured.
#pragma once

#include <stdbool.h>
#include <time.h>
#include "esp_err.h"

// Longest timezone string we store (POSIX TZ strings are typically under 40).
#define TIMEKEEPING_MAX_TZ_LENGTH 64

// Load the saved timezone and copy the RTC's time into the system clock.
// Call after nvs_flash_init() and pcf85063_init().
esp_err_t timekeeping_init(void);

// Set the clock (RTC + system clock) to a UTC time. For an explicit set (the
// dev console's `settime`): always rewrites the RTC.
esp_err_t timekeeping_set_utc(time_t utc_seconds);

// The phone sent its time (whole seconds; Gadgetbridge drops the milliseconds).
// Unlike timekeeping_set_utc(), this:
//   - sets the system clock to phone + 0.5 s, the middle of the second the
//     phone truncated;
//   - rewrites the RTC only when it is more than 2 s off. Rewriting it at every
//     5-minute check-in would add up to 1 s of error each time and hide how
//     fast the RTC drifts;
//   - measures, to about 1 ms, how far the system clock and the RTC are apart
//     before and after, by waiting for the RTC's second ticks, and keeps that
//     in a 24-hour log for timekeeping_print_diagnostics().
// That takes 1-3 s, so it happens in a small "timesync" task: this call only
// notes when the time arrived and returns at once. The clock is set a moment later.
esp_err_t timekeeping_sync_from_phone(time_t phone_utc_seconds);

// Diagnostics for the dev console's `timediag` command: how fast the RTC drifts
// against the phone, how fast the ESP32's sleep clock drifts against the RTC,
// and the raw log. Lines start with "timediag:", the last is "timediag: end".
void timekeeping_print_diagnostics(void);

// Set and save the timezone (a POSIX TZ string).
esp_err_t timekeeping_set_timezone(const char *posix_tz);

// The phone reports only the CURRENT offset from UTC (e.g. -480 minutes), not
// the daylight-saving rules. Policy:
//   - if the saved zone gives that same offset right now, keep it: it knows
//     when DST starts and ends;
//   - otherwise (you travelled, or the zone was never set) switch to a fixed
//     zone with the phone's offset, e.g. "<-08>8", and save it.
// The phone is the source of truth; we just don't throw away DST rules for nothing.
esp_err_t timekeeping_apply_utc_offset(int utc_offset_minutes);

// The current timezone string (never NULL; "UTC0" until one is set).
const char *timekeeping_get_timezone(void);

// True once the clock holds a real time: a valid RTC at boot, or set since.
bool timekeeping_is_valid(void);
