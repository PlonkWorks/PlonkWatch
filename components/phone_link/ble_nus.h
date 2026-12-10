// Bluetooth LE "Nordic UART Service" (NUS) server: a serial-port-like text pipe
// to the phone. Internal to phone_link.
//
//   service 6e400001-b5a3-f393-e0a9-e50e24dcca9e
//     RX 6e400002-...  the phone WRITES here   (phone -> watch)
//     TX 6e400003-...  we NOTIFY on this       (watch -> phone)
// (Checked against Gadgetbridge's BangleJSConstants.java.)
//
// Callbacks run in the NimBLE host task: keep them short and don't block.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    void (*on_connect)(void);
    void (*on_disconnect)(void);
    // The phone turned on notifications: from now on ble_nus_send() reaches it.
    // (This comes a few seconds AFTER on_connect, so don't send before it.)
    void (*on_ready)(void);
    void (*on_receive)(const uint8_t *data, size_t length);
} ble_nus_callbacks_t;

// Start Bluetooth and advertise as `device_name`. `callbacks` must stay valid.
// A second call while already started does nothing and returns ESP_OK.
esp_err_t ble_nus_start(const char *device_name, const ble_nus_callbacks_t *callbacks);

// Stop advertising, drop the link, and shut the controller down so it can
// stay off during light sleep. Safe to call when already stopped. Must be
// called from a task that is not the NimBLE host task.
esp_err_t ble_nus_stop(void);

// True after the phone has subscribed to TX. False when the controller is stopped.
bool ble_nus_tx_subscribed(void);

// Send text to the phone, split into chunks that fit the connection's MTU.
// Returns ESP_ERR_INVALID_STATE if no phone is connected and listening.
esp_err_t ble_nus_send(const char *text, size_t length);

bool ble_nus_is_connected(void);

// The connection's timing, as agreed with the phone. The radio wakes the chip
// for every connection event, so this decides a lot of the battery use.
typedef struct {
    bool     connected;
    float    interval_ms;             // time between connection events
    uint16_t peripheral_latency;      // events the watch may skip when it has nothing to send
    uint16_t supervision_timeout_ms;  // silence after which the link counts as lost
    uint32_t updates;                 // timing changes since connecting (by the phone or us)
} ble_nus_timing_t;

// Copy the current timing out. Safe from any task.
void ble_nus_get_timing(ble_nus_timing_t *timing);
