#include "settings.h"

#include <stdint.h>

#include "esp_check.h"
#include "esp_log.h"
#include "nvs.h"

#include "watch_events.h"

static const char *TAG = "settings";

// Where the settings live in NVS. Keys are at most 15 characters and must
// never change once shipped (a renamed key silently resets that setting).
#define NVS_NAMESPACE        "settings"
#define NVS_KEY_CLOCK_24H    "clock_24h"

// The defaults, used until you change something.
#define DEFAULT_CLOCK_24_HOUR  false   // 12-hour (Aaron, 2026-11-13)

// Plain bools: one task writes, any task reads, and a bool can't be half-written.
static bool s_clock_24_hour = DEFAULT_CLOCK_24_HOUR;

// Read a saved bool, keeping `fallback` if it was never saved.
static bool load_bool(nvs_handle_t nvs, const char *key, bool fallback)
{
    uint8_t value;
    return (nvs_get_u8(nvs, key, &value) == ESP_OK) ? (value != 0) : fallback;
}

static esp_err_t save_bool(const char *key, bool value)
{
    nvs_handle_t nvs;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs), TAG, "NVS open");
    esp_err_t err = nvs_set_u8(nvs, key, value ? 1 : 0);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    ESP_RETURN_ON_ERROR(err, TAG, "NVS save %s", key);
    return ESP_OK;
}

esp_err_t settings_init(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        s_clock_24_hour = load_bool(nvs, NVS_KEY_CLOCK_24H, DEFAULT_CLOCK_24_HOUR);
        nvs_close(nvs);
    }
    // (nvs_open fails on a fresh watch: nothing saved yet, so the defaults stand.)
    ESP_LOGI(TAG, "Clock: %s", s_clock_24_hour ? "24-hour" : "12-hour");
    return ESP_OK;
}

bool settings_clock_24_hour(void)
{
    return s_clock_24_hour;
}

esp_err_t settings_set_clock_24_hour(bool use_24_hour)
{
    if (use_24_hour == s_clock_24_hour) {
        return ESP_OK;
    }
    s_clock_24_hour = use_24_hour;
    watch_events_post(WATCH_EVENT_SETTINGS_CHANGED, NULL, 0);   // show it now, even if saving fails
    return save_bool(NVS_KEY_CLOCK_24H, use_24_hour);
}
