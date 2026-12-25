// Host-test stand-in for ESP-IDF's esp_log.h: the tests don't print the log.
#pragma once

#define ESP_LOGI(tag, ...) ((void)(tag))
