#include "timekeeping.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "esp_check.h"
#include "esp_log.h"
#include "nvs.h"

#include "pcf85063.h"

static const char *TAG = "timekeeping";

// Where the timezone lives in NVS.
#define NVS_NAMESPACE   "timekeeping"
#define NVS_KEY_TZ      "tz"

// Until a timezone is set, the watch runs in UTC.
#define DEFAULT_TIMEZONE "UTC0"

static char s_timezone[TIMEKEEPING_MAX_TZ_LENGTH + 1] = DEFAULT_TIMEZONE;
static bool s_time_valid = false;

// Apply a timezone to the C library (localtime(), strftime("%Z") etc.).
static void apply_timezone(const char *posix_tz)
{
    setenv("TZ", posix_tz, 1);
    tzset();
}

// A cheap sanity check, not a full parser: POSIX TZ strings only use these
// characters. (Example: "PST8PDT,M3.2.0,M11.1.0", or "<+0530>-5:30".)
static bool looks_like_posix_tz(const char *tz)
{
    const size_t length = strlen(tz);
    if (length == 0 || length > TIMEKEEPING_MAX_TZ_LENGTH) {
        return false;
    }
    return strspn(tz, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789,.:+-/<>") == length;
}

// Read the saved timezone from NVS into s_timezone (leaves the default if none).
static void load_saved_timezone(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return;  // nothing saved yet
    }
    size_t length = sizeof(s_timezone);
    char saved[TIMEKEEPING_MAX_TZ_LENGTH + 1];
    if (nvs_get_str(nvs, NVS_KEY_TZ, saved, &length) == ESP_OK && looks_like_posix_tz(saved)) {
        strlcpy(s_timezone, saved, sizeof(s_timezone));
    }
    nvs_close(nvs);
}

esp_err_t timekeeping_init(void)
{
    load_saved_timezone();
    apply_timezone(s_timezone);

    struct tm utc;
    bool rtc_valid = false;
    ESP_RETURN_ON_ERROR(pcf85063_read_time(&utc, &rtc_valid), TAG, "RTC read");

    if (!rtc_valid) {
        ESP_LOGW(TAG, "RTC time not valid (it lost power or was never set). "
                      "Set it with tools/set_watch_time.py. Timezone: %s", s_timezone);
        return ESP_OK;
    }

    // Convert the RTC's UTC to a Unix timestamp. timegm() isn't available here,
    // so use mktime() with TZ briefly set to UTC, then restore the real zone.
    apply_timezone(DEFAULT_TIMEZONE);
    const time_t utc_seconds = mktime(&utc);
    apply_timezone(s_timezone);

    const struct timeval now = {.tv_sec = utc_seconds, .tv_usec = 0};
    settimeofday(&now, NULL);
    s_time_valid = true;

    struct tm local;
    localtime_r(&utc_seconds, &local);
    char text[40];
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S %Z", &local);
    ESP_LOGI(TAG, "Clock loaded from RTC: %s (timezone %s)", text, s_timezone);
    return ESP_OK;
}

esp_err_t timekeeping_set_utc(time_t utc_seconds)
{
    struct tm utc;
    gmtime_r(&utc_seconds, &utc);
    ESP_RETURN_ON_ERROR(pcf85063_write_time(&utc), TAG, "RTC write");

    const struct timeval now = {.tv_sec = utc_seconds, .tv_usec = 0};
    settimeofday(&now, NULL);
    s_time_valid = true;

    char text[32];
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &utc);
    ESP_LOGI(TAG, "Clock set to %s UTC (RTC + system clock)", text);
    return ESP_OK;
}

esp_err_t timekeeping_set_timezone(const char *posix_tz)
{
    ESP_RETURN_ON_FALSE(posix_tz != NULL && looks_like_posix_tz(posix_tz), ESP_ERR_INVALID_ARG,
                        TAG, "not a POSIX TZ string");

    nvs_handle_t nvs;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs), TAG, "NVS open");
    esp_err_t err = nvs_set_str(nvs, NVS_KEY_TZ, posix_tz);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    ESP_RETURN_ON_ERROR(err, TAG, "NVS save");

    strlcpy(s_timezone, posix_tz, sizeof(s_timezone));
    apply_timezone(s_timezone);
    ESP_LOGI(TAG, "Timezone set to %s (saved)", s_timezone);
    return ESP_OK;
}

// The current zone's offset from UTC right now, in minutes (e.g. -480 for PST).
// Worked out by comparing local and UTC clock fields, since newlib's struct tm
// has no tm_gmtoff.
static int current_utc_offset_minutes(void)
{
    const time_t now = time(NULL);
    struct tm local, utc;
    localtime_r(&now, &local);
    gmtime_r(&now, &utc);

    int day_difference = local.tm_yday - utc.tm_yday;
    if (day_difference > 1) day_difference = -1;    // local is Dec 31, UTC already Jan 1
    if (day_difference < -1) day_difference = 1;    // local is Jan 1, UTC still Dec 31

    return day_difference * 24 * 60 + (local.tm_hour - utc.tm_hour) * 60 + (local.tm_min - utc.tm_min);
}

esp_err_t timekeeping_apply_utc_offset(int utc_offset_minutes)
{
    if (current_utc_offset_minutes() == utc_offset_minutes) {
        ESP_LOGI(TAG, "Phone offset %+d min matches zone %s: keeping it (and its DST rules)",
                 utc_offset_minutes, s_timezone);
        return ESP_OK;
    }

    // Build a fixed POSIX zone. POSIX counts the offset the "wrong" way round
    // (positive = WEST of UTC), so UTC-8 is "<-08>8" and UTC+5:30 is "<+0530>-5:30".
    const int hours = abs(utc_offset_minutes) / 60;
    const int minutes = abs(utc_offset_minutes) % 60;
    char posix_tz[TIMEKEEPING_MAX_TZ_LENGTH + 1];
    if (minutes == 0) {
        snprintf(posix_tz, sizeof(posix_tz), "<%c%02d>%s%d",
                 utc_offset_minutes < 0 ? '-' : '+', hours, utc_offset_minutes > 0 ? "-" : "", hours);
    } else {
        snprintf(posix_tz, sizeof(posix_tz), "<%c%02d%02d>%s%d:%02d",
                 utc_offset_minutes < 0 ? '-' : '+', hours, minutes,
                 utc_offset_minutes > 0 ? "-" : "", hours, minutes);
    }
    ESP_LOGI(TAG, "Phone offset %+d min differs from zone %s: switching to %s",
             utc_offset_minutes, s_timezone, posix_tz);
    return timekeeping_set_timezone(posix_tz);
}

const char *timekeeping_get_timezone(void)
{
    return s_timezone;
}

bool timekeeping_is_valid(void)
{
    return s_time_valid;
}
