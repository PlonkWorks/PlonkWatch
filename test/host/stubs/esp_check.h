// Host-test stand-in for ESP-IDF's esp_check.h.
#pragma once

#include "esp_err.h"

#define ESP_RETURN_ON_ERROR(expression, tag, ...) do { \
        const esp_err_t error = (expression);          \
        (void)(tag);                                   \
        if (error != ESP_OK) {                         \
            return error;                              \
        }                                              \
    } while (0)
