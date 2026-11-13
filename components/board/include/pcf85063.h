// PCF85063A real-time clock (RTC): keeps time while the ESP32 is off or rebooting.
//
// CONVENTION: the RTC always holds UTC. Timezones are applied by the system
// clock (the phone sends the timezone), so travel and daylight saving never
// touch the hardware clock.
//
// Register facts come from the NXP PCF85063A datasheet Rev. 7 (30 March 2018);
// section numbers are quoted in pcf85063.c.
#pragma once

#include <stdbool.h>
#include <time.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

// Attach to the RTC on the given I2C bus (the BSP's shared bus) and make sure
// it's in 24-hour mode. Doesn't change the time.
esp_err_t pcf85063_init(i2c_master_bus_handle_t bus);

// Read the current time (UTC) into `utc`.
// `time_is_valid` is false when the chip says its oscillator stopped at some
// point (e.g. it lost power), or the registers hold nonsense. In that case
// `utc` must not be trusted until the time is set again.
esp_err_t pcf85063_read_time(struct tm *utc, bool *time_is_valid);

// Set the RTC to `utc` (years 2000-2099). Also clears the "oscillator stopped"
// flag, so the time counts as valid from now on.
esp_err_t pcf85063_write_time(const struct tm *utc);
