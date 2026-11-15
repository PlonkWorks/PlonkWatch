// pwr_button: posts WATCH_EVENT_PWR_BUTTON_PRESSED on a short press of PWR.
// What a press DOES is screen.c's job.
//
// GPIO10 (SYS_OUT) is HIGH while the button is held (schematic: a MOSFET
// mirrors the AXP2101's PWRON line; an external 10 k resistor sets the idle
// level). Holding it about 6 s still powers the watch off: the AXP2101 does
// that by itself.
//
// The pin also wakes the chip from light sleep (light_sleep.h).
#pragma once

#include "esp_err.h"

// Start listening. Call once at boot, after the GPIO interrupt service is
// installed.
esp_err_t pwr_button_start(void);
