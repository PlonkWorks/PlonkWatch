// power_log: a battery diary kept in flash, so it survives a flat battery.
//
// Why: the `power` report's numbers live in RAM. On 2026-12-07 the watch ran
// flat mid-wear and every number went with it, so we knew the battery was
// draining twice as fast but not why. This log keeps the answer.
//
// What: every POWER_LOG_INTERVAL_MIN minutes, and the moment USB is plugged in
// or pulled out, one record goes into the "powerlog" flash partition
// (partitions.csv): the battery level, time in each power mode, light sleeps
// and refusals, wake-ups by cause, wake-pin interrupts, the power locks that
// were held (how often and how long), and the busiest tasks. All counts are
// totals since boot, so the PC tool subtracts neighbouring records to see
// what each interval cost. Below POWER_LOG_LOW_PERCENT it also records every
// 1% step, so the last record lands close to the moment the battery died.
//
// The partition is a ring of 256 records (about 42 h at one every 10 min).
// Writing costs a few milliseconds of flash time per record.
//
// Read it with the dev console's `powerlog` command, or tools/power_report.py.
#pragma once

#include "esp_err.h"

#define POWER_LOG_INTERVAL_MIN 10
#define POWER_LOG_LOW_PERCENT  10

// Start logging. Call once at boot, after light_sleep_start() and after the
// battery service has started (the first record waits for a battery reading).
esp_err_t power_log_start(void);

// Print every record, oldest first, one "powerlog: rec ..." line each, then
// "powerlog: end". For the dev console; reads flash only.
void power_log_print(void);
