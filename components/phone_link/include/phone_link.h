// Phone link: the watch's connection to Gadgetbridge on an Android phone.
//
// Talks Gadgetbridge's "Bangle.js" protocol (text lines over the Bluetooth LE
// Nordic UART Service) and advertises as "Espruino PlonkWatch", a name
// Gadgetbridge recognises (it matches "Espruino.*" in BangleJSCoordinator.java).
//
// What it does:
//   - phone sets the time  -> timekeeping (time + offset), WATCH_EVENT_TIME_SYNCED
//   - phone sends a notification -> notifications service (stores it, buzzes)
//   - phone removes one    -> notifications service
//   - you dismiss one on the watch -> queued, sent the next time the radio is up
//   - battery changes      -> tells the phone while a session is up
//   - connect / disconnect -> WATCH_EVENT_PHONE_CONNECTED / _DISCONNECTED
//
// The radio is not left running. A session comes up 5 seconds after boot,
// then for 30 seconds every 5 minutes, and whenever a dismiss is waiting.
// While a PC is attached over USB serial/JTAG it stays up.
//
// Protocol details and test vectors: gb_protocol.h, test/host/.
#pragma once

#include <stdbool.h>
#include "esp_err.h"

// Arm the radio scheduler. Does not leave the controller running.
// Call after watch_events_init(), timekeeping_init(), notifications_init(),
// and after NVS is initialised (bonds are stored there).
esp_err_t phone_link_start(void);

// True while a phone is connected. False while the controller is stopped.
bool phone_link_is_connected(void);

// Print a "power:" line for the `power` console command: the Bluetooth
// connection's timing (how often the radio wakes the chip).
void phone_link_print_power_report(void);
