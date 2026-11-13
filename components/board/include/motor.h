// Vibration motor (GPIO18, high = on).
//
// Not in Waveshare's docs: found in their factory firmware and verified on our
// unit (docs/hardware.md, GPIO table). The circuit is a plain NPN low-side
// switch with NO flyback diode, and the motor is fed from the AXP2101's ALDO3
// rail (on by default; our AXP2101 driver never touches rail enables).
//
// Safety: every "on" pulse is capped at MOTOR_MAX_PULSE_MS, like Waveshare's
// own firmware, so a bug can never leave the motor running and drain the
// battery.
#pragma once

#include <stdint.h>
#include "esp_err.h"

#define MOTOR_MAX_PULSE_MS 250

// Set up the pin (motor off) and start the small background task that plays
// buzz patterns. Call once at boot.
esp_err_t motor_init(void);

// Buzz `pulses` times: on for `on_ms`, then off for `off_ms` between pulses.
// Returns straight away; the buzzing happens in the background. A new call
// replaces a pattern that's still playing. `on_ms` is capped at
// MOTOR_MAX_PULSE_MS. Safe to call from any task (not from an interrupt).
void motor_buzz(uint8_t pulses, uint16_t on_ms, uint16_t off_ms);
