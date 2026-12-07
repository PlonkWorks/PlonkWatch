// rest: "has the watch been still for a while?"
//
// No movement for REST_AFTER_STILL_MS (off the wrist on a table, or you are
// asleep) means nobody is looking at it, so background work can slow right
// down: the phone check-in goes from every 5 to every 30 minutes
// (components/phone_link/radio_session.h). The first movement, or the screen
// turning on, ends the rest at once, and an overdue check-in then runs straight away.
//
// The chip stays in automatic light sleep the whole time, so the wake pins
// (PWR, raise, tap) work exactly as usual. (ESP32 deep sleep would save only
// ~0.4 mA more, and would lose the notifications held in RAM: docs/architecture.md section 6.)
//
// Posts WATCH_EVENT_REST_CHANGED (data: bool, true = now resting).
#pragma once

#include <stdbool.h>
#include "esp_err.h"

#define REST_AFTER_STILL_MS (30u * 60u * 1000u)

// Start counting. Call once at boot, after the event bus.
esp_err_t rest_start(void);

// Something happened that means the watch is in use: a movement (raise.c) or
// the screen turning on (screen.c). Ends a rest and restarts the count.
// Any task; not from an interrupt.
void rest_note_activity(void);

bool rest_is_resting(void);
