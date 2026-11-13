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
esp_err_t ble_nus_start(const char *device_name, const ble_nus_callbacks_t *callbacks);

// Send text to the phone, split into chunks that fit the connection's MTU.
// Returns ESP_ERR_INVALID_STATE if no phone is connected and listening.
esp_err_t ble_nus_send(const char *text, size_t length);

bool ble_nus_is_connected(void);
