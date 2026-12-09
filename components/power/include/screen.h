// screen: turns the display off when you're not using it (power epic #5).
//
//   on  ──(no touch for the Screen timeout setting)──▶ off   (goes home first)
//   off ──(PWR press; a wrist raise or a tap, if those settings are on)──▶ on (showing the time)
//
// The PWR button, while the screen is on: on the watch face it turns the
// screen off; anywhere else it takes you home. A notification does NOT wake
// the screen: it buzzes, and you choose whether to look (architecture.md, 6).
//
// "Off": brightness 0, panel sleep-in, then deep standby, then cut AXP2101
// ALDO2 (the panel's DSI_PWR_EN). Waking turns the rail back on and resets
// and re-inits the panel. If that fails on the bench, s_panel_rail_off in
// screen.c flips to sleep-in only, with the rail left on. LVGL keeps running.
//
// A screen turned on by a raise is a "glance": it goes off after 5 s, or as
// soon as the arm goes down again, unless you touch it or press PWR.
//
// Power: while the screen is on, the chip never light sleeps, and it runs at
// full speed only while LVGL is drawing or handling a touch (40 MHz otherwise).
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

// Development: turn the screen off, then wake it one step at a time, buzzing
// each step's number first and pausing between steps (dev console `wakelab`).
// Runs in its own task for about half a minute; returns at once.
void screen_wake_lab(void);

bool screen_is_on(void);

// True while the screen is on because of a raise and nobody has touched it
// (see above). Any task.
bool screen_is_glance(void);
