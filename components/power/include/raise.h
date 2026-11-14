// raise: raise-to-wake (task #21). Watches the IMU and posts
// WATCH_EVENT_WRIST_RAISED when you lift your wrist to look at the watch;
// screen.c turns the screen on (if the "Raise to wake" setting is on).
//
// It runs in two steps, because the IMU publishes no data while it watches for
// motion (docs/hardware.md, section 5):
//
//   wake-on-motion (lowest power, no data)
//      │  movement > MOTION_THRESHOLD_MG → INT1 → GPIO21
//      ▼
//   only if the screen is off and Raise to wake is on: stream at 21 Hz for up
//   to 2.5 s, feeding raise_detector (the rule, tuned on Aaron's wrist)
//      │  raise → WATCH_EVENT_WRIST_RAISED
//      ▼
//   back to wake-on-motion
//
// While the screen is on there's nothing to wake, so a movement doesn't start
// the IMU streaming at all: that saves power.
#pragma once

#include "esp_err.h"
#include "driver/i2c_master.h"

// Set up the IMU on the given I2C bus (the BSP's shared bus), and start
// watching for raises. Call once at boot, after the GPIO interrupt service is
// installed, and after settings_init().
esp_err_t raise_start(i2c_master_bus_handle_t bus);
