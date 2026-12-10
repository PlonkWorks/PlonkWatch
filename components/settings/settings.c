#include "settings.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "nvs.h"

#include "watch_events.h"

static const char *TAG = "settings";

// Where the settings live in NVS. Keys are at most 15 characters and must
// never change once shipped (a renamed key silently resets that setting).
#define NVS_NAMESPACE          "settings"
#define NVS_KEY_CLOCK_24H      "clock_24h"
#define NVS_KEY_SCREEN_TIMEOUT "screen_off_s"
#define NVS_KEY_TAP_TO_WAKE    "tap_wake"
#define NVS_KEY_RAISE_TO_WAKE  "raise_wake"
#define NVS_KEY_WATCH_FACE     "watch_face"

// The defaults, used until you change something.
#define DEFAULT_CLOCK_24_HOUR     false   // 12-hour (Aaron, 2026-11-13)
#define DEFAULT_SCREEN_TIMEOUT_S  15
#define DEFAULT_TAP_TO_WAKE       true    // for glances at the desk, which raise-to-wake can't see
#define DEFAULT_RAISE_TO_WAKE     true

const uint8_t SETTINGS_SCREEN_TIMEOUT_CHOICES[SETTINGS_SCREEN_TIMEOUT_CHOICE_COUNT] = { 5, 10, 15, 30, 60 };

// Plain values: one task writes, any task reads, and a byte can't be half-written.
static bool    s_clock_24_hour    = DEFAULT_CLOCK_24_HOUR;
static uint8_t s_screen_timeout_s = DEFAULT_SCREEN_TIMEOUT_S;
static bool    s_tap_to_wake      = DEFAULT_TAP_TO_WAKE;
static bool    s_raise_to_wake    = DEFAULT_RAISE_TO_WAKE;
// Only the LVGL task (the Settings app) writes this, and only the LVGL task
// (the watch face) reads it, so a half-written string is never seen.
static char    s_watch_face[SETTINGS_WATCH_FACE_LENGTH] = "";

static bool is_timeout_choice(uint8_t seconds)
{
    for (size_t i = 0; i < SETTINGS_SCREEN_TIMEOUT_CHOICE_COUNT; i++) {
        if (SETTINGS_SCREEN_TIMEOUT_CHOICES[i] == seconds) {
            return true;
        }
    }
    return false;
}

// Read a saved byte, keeping `fallback` if it was never saved.
static uint8_t load_u8(nvs_handle_t nvs, const char *key, uint8_t fallback)
{
    uint8_t value;
    return (nvs_get_u8(nvs, key, &value) == ESP_OK) ? value : fallback;
}

static esp_err_t save_u8(const char *key, uint8_t value)
{
    nvs_handle_t nvs;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs), TAG, "NVS open");
    esp_err_t err = nvs_set_u8(nvs, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    ESP_RETURN_ON_ERROR(err, TAG, "NVS save %s", key);
    return ESP_OK;
}

// Every setter: change it, tell everyone (even if saving then fails, you see
// the change now), then save it.
static esp_err_t changed_save(const char *key, uint8_t value)
{
    watch_events_post(WATCH_EVENT_SETTINGS_CHANGED, NULL, 0);
    return save_u8(key, value);
}

esp_err_t settings_init(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        s_clock_24_hour = load_u8(nvs, NVS_KEY_CLOCK_24H, DEFAULT_CLOCK_24_HOUR) != 0;
        s_tap_to_wake   = load_u8(nvs, NVS_KEY_TAP_TO_WAKE, DEFAULT_TAP_TO_WAKE) != 0;
        s_raise_to_wake = load_u8(nvs, NVS_KEY_RAISE_TO_WAKE, DEFAULT_RAISE_TO_WAKE) != 0;
        const uint8_t timeout = load_u8(nvs, NVS_KEY_SCREEN_TIMEOUT, DEFAULT_SCREEN_TIMEOUT_S);
        s_screen_timeout_s = is_timeout_choice(timeout) ? timeout : DEFAULT_SCREEN_TIMEOUT_S;
        size_t face_length = sizeof(s_watch_face);
        if (nvs_get_str(nvs, NVS_KEY_WATCH_FACE, s_watch_face, &face_length) != ESP_OK) {
            s_watch_face[0] = '\0';   // never chosen: the first face
        }
        nvs_close(nvs);
    }
    // (nvs_open fails on a fresh watch: nothing saved yet, so the defaults stand.)
    ESP_LOGI(TAG, "Clock %s, screen off after %u s, tap to wake %s, raise to wake %s",
             s_clock_24_hour ? "24-hour" : "12-hour", s_screen_timeout_s,
             s_tap_to_wake ? "on" : "off", s_raise_to_wake ? "on" : "off");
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
    return changed_save(NVS_KEY_CLOCK_24H, use_24_hour);
}

uint8_t settings_screen_timeout_s(void)
{
    return s_screen_timeout_s;
}

esp_err_t settings_set_screen_timeout_s(uint8_t seconds)
{
    if (!is_timeout_choice(seconds)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (seconds == s_screen_timeout_s) {
        return ESP_OK;
    }
    s_screen_timeout_s = seconds;
    return changed_save(NVS_KEY_SCREEN_TIMEOUT, seconds);
}

bool settings_tap_to_wake(void)
{
    return s_tap_to_wake;
}

esp_err_t settings_set_tap_to_wake(bool enabled)
{
    if (enabled == s_tap_to_wake) {
        return ESP_OK;
    }
    s_tap_to_wake = enabled;
    return changed_save(NVS_KEY_TAP_TO_WAKE, enabled);
}

bool settings_raise_to_wake(void)
{
    return s_raise_to_wake;
}

esp_err_t settings_set_raise_to_wake(bool enabled)
{
    if (enabled == s_raise_to_wake) {
        return ESP_OK;
    }
    s_raise_to_wake = enabled;
    return changed_save(NVS_KEY_RAISE_TO_WAKE, enabled);
}

const char *settings_watch_face(void)
{
    return s_watch_face;
}

esp_err_t settings_set_watch_face(const char *face_id)
{
    if (strlen(face_id) >= sizeof(s_watch_face)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (strcmp(face_id, s_watch_face) == 0) {
        return ESP_OK;
    }
    strcpy(s_watch_face, face_id);
    watch_events_post(WATCH_EVENT_SETTINGS_CHANGED, NULL, 0);

    nvs_handle_t nvs;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs), TAG, "NVS open");
    esp_err_t err = nvs_set_str(nvs, NVS_KEY_WATCH_FACE, face_id);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    ESP_RETURN_ON_ERROR(err, TAG, "NVS save %s", NVS_KEY_WATCH_FACE);
    return ESP_OK;
}
