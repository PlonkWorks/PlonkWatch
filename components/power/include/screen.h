// screen: turns the display off when you're not using it (power epic #5).
//
//   on  ──(no touch for the Screen timeout setting)──▶ off   (goes home first)
//   off ──(PWR press; a wrist raise or a tap, if those settings are on)──▶ on (showing the time)
//
// The PWR button, while the screen is on: on the watch face it turns the
// screen off; anywhere else it takes you home. A notification does NOT wake
// the screen: it buzzes, and you choose whether to look (architecture.md, 6).
//
// "Off" today = panel brightness 0 (the only display control the Waveshare
// BSP exposes; see docs/architecture.md section 6). LVGL keeps running, so
// the watch face is up to date the moment you wake it.
//
// Power: while the screen is on, the chip runs at full speed and never light
// sleeps (two power-management locks), so the UI feels as it always did.
// While it's off, the chip sleeps between events (light_sleep.h), and with
// Tap to wake on, the touch chip's INT pin is one of the things that wake it.
// LVGL reads its time from esp_timer instead of being ticked every 5 ms.
//
// While the screen is off, an invisible "wake shield" covers it, so a tap
// can't press a button you can't see: it only wakes the screen (or does
// nothing, with Tap to wake off).
//
// Posts WATCH_EVENT_SCREEN_ON / WATCH_EVENT_SCREEN_OFF.
#pragma once

#include <stdbool.h>
#include "esp_err.h"

// Start managing the screen: set the "on" brightness, start the timeout
// check, handle PWR presses, and take over the touch INT pin's interrupt.
// Call once at boot, after the app manager has started.
esp_err_t screen_start(void);

// Turn the screen on (it's then on for a full timeout). Thread-safe.
void screen_wake(void);

// Go home and turn the screen off. Thread-safe.
void screen_sleep(void);

bool screen_is_on(void);
