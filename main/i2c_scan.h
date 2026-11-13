// I2C bus scan for board bring-up.
//
// Probes every 7-bit address on the board's shared I2C bus (GPIO14 = SCL,
// GPIO15 = SDA) and reports which chips answer. Used to confirm the
// addresses that Waveshare's docs don't state (see docs/hardware.md, section 3).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "driver/i2c_master.h"

// One chip that answered the scan.
typedef struct {
    uint8_t address;          // 7-bit I2C address
    const char *likely_chip;  // our best guess at which chip it is (see i2c_scan.c)
} i2c_scan_hit_t;

// Scan the bus and log every hit. Fills `hits` (up to `max_hits` entries) and
// returns how many chips answered.
size_t i2c_scan_bus(i2c_master_bus_handle_t bus, i2c_scan_hit_t *hits, size_t max_hits);
