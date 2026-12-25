// Host-test stand-in for ESP-IDF's esp_err.h (same values).
#pragma once

typedef int esp_err_t;

#define ESP_OK                 0
#define ESP_FAIL               -1
#define ESP_ERR_INVALID_STATE  0x103
