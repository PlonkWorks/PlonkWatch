// settings: your preferences, saved in NVS so they survive reboots and
// ordinary reflashing (an `idf.py erase-flash` resets them to the defaults).
//
// Changing one posts WATCH_EVENT_SETTINGS_CHANGED, so anything showing it
// (the watch face, say) can update straight away.
//
// Adding a setting: a getter + setter here, a value + NVS key in settings.c,
// and a row in apps/settings/settings_app.c.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Load the saved settings (or the defaults). Call once at boot, after NVS is
// initialised and before any app reads a setting.
esp_err_t settings_init(void);

// Clock format: false = 12-hour ("1:05 PM", the default), true = 24-hour ("13:05").
bool settings_clock_24_hour(void);
esp_err_t settings_set_clock_24_hour(bool use_24_hour);

// Screen timeout: seconds without a touch before the screen turns off.
// Only these values are allowed (anything else is ignored), default 15.
#define SETTINGS_SCREEN_TIMEOUT_CHOICE_COUNT 5
extern const uint8_t SETTINGS_SCREEN_TIMEOUT_CHOICES[SETTINGS_SCREEN_TIMEOUT_CHOICE_COUNT];
uint8_t settings_screen_timeout_s(void);
esp_err_t settings_set_screen_timeout_s(uint8_t seconds);

// Tap to wake: does touching the dark screen turn it on? (Default on. The PWR
// button always wakes it.)
bool settings_tap_to_wake(void);
esp_err_t settings_set_tap_to_wake(bool enabled);

// Raise to wake: does lifting your wrist to look turn the screen on? (Default on.)
bool settings_raise_to_wake(void);
esp_err_t settings_set_raise_to_wake(bool enabled);

// Watch face: the id of the face to show ("workshop", "dial", ...; the list is
// in apps/watchface/face_store.c). Empty until you pick one, which means "the
// first face". An id that no longer exists is treated the same way.
#define SETTINGS_WATCH_FACE_LENGTH 24   // including the terminating zero
const char *settings_watch_face(void);
esp_err_t settings_set_watch_face(const char *face_id);
