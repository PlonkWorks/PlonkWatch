// QMI8658C 6-axis IMU: accelerometer + wake-on-motion, for raise-to-wake.
//
// How PlonkWatch uses it (on purpose, to save power): accelerometer only,
// +/-4 g, low-power 21 Hz. The gyroscope stays OFF. Two modes:
//
//   MOTION WAKE  (idle)  wake-on-motion armed. Movement toggles INT1, which is
//                        wired to GPIO21, a pin that can wake the ESP32 from
//                        deep sleep. ⚠ The chip publishes NO samples in this
//                        mode, so qmi8658_read_accel() returns stale data.
//   STREAMING    (check) samples at 21 Hz, so orientation can be read, e.g.
//                        to decide whether a movement was a wrist raise.
//
// Typical cycle: start_motion_wake() -> INT1 fires -> check_motion() ->
// start_streaming() -> read_accel() for a moment -> start_motion_wake() again.
//
// Register facts come from the QST QMI8658C datasheet Rev 0.6, plus several
// differences on our newer silicon (REVISION_ID 0x7C) that are listed, with
// how we know each one, at the top of qmi8658.c.
//
// Why not Waveshare's `waveshare/qmi8658` component: its wake-on-motion writes
// the CAL1 registers but never sends the CTRL9 command that applies them
// (datasheet 5.8 / 9.4), so WoM is never actually configured.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

// One acceleration reading, in milli-g (1000 = 1 g = gravity).
typedef struct {
    int16_t x_mg;
    int16_t y_mg;
    int16_t z_mg;
    // The chip's sample counter (24-bit, wraps). It changes when a new sample
    // arrives, so comparing two readings tells you whether the data is fresh.
    uint32_t sample_number;
} qmi8658_accel_t;

// Attach to the IMU on the given I2C bus (the BSP's shared bus), soft-reset it,
// check it's really a QMI8658, and get it ready. Sensors end up off.
esp_err_t qmi8658_init(i2c_master_bus_handle_t bus);

// STREAMING mode: accelerometer sampling at 21 Hz, readable with read_accel().
// Leaves wake-on-motion properly if it was armed (datasheet 9.6).
// The first sample arrives roughly 1-2 sample periods (50-100 ms) later.
esp_err_t qmi8658_start_streaming(void);

// MOTION WAKE mode: wake-on-motion armed; any movement bigger than
// `threshold_mg` (1-255 mg) on any axis toggles INT1. Follows the datasheet's
// procedure exactly (section 9.4, Figure 10). No samples are published.
esp_err_t qmi8658_start_motion_wake(uint8_t threshold_mg);

// Read and clear the motion status. Call this after INT1 goes high.
// ⚠ The datasheet says reading STATUS1 also resets INT1 to low; on our chip it
// doesn't always (quirk 8 in qmi8658.c). Re-arm with start_motion_wake() if
// INT1 is still high afterwards.
// `raw_status1` is optional (may be NULL): the raw register, for diagnostics.
esp_err_t qmi8658_check_motion(bool *motion_detected, uint8_t *raw_status1);

// Read the latest acceleration. Only fresh in STREAMING mode.
esp_err_t qmi8658_read_accel(qmi8658_accel_t *accel);

// The mode this driver last put the chip in: "off", "streaming" or
// "motion wake". For diagnostics: it's what we ASKED for, not read back.
const char *qmi8658_mode_name(void);
