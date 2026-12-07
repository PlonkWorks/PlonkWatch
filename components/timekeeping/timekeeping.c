#include "timekeeping.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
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

// ---------------------------------------------------------------------------
// Phone sync and drift diagnostics
// ---------------------------------------------------------------------------
// Two clocks keep time on this watch:
//   - the PCF85063 RTC: its own 32.768 kHz crystal, counts whole seconds;
//   - the ESP32 system clock: what the face shows. Through light sleep it runs
//     on the chip's internal RC oscillator, which drifts more.
// The phone (every ~5 min) is the reference. Each sync logs how far apart all
// three are, so a day of wear tells us both clocks' drift rates.

// Gadgetbridge sends whole seconds, truncated: the true time is 0-999 ms later.
// Assume the middle.
#define PHONE_TRUNCATION_MS        500
// Leave the RTC alone unless it is this far off the phone. Smaller errors are
// within what the phone's whole seconds can show, and the RTC must run free
// for its drift to be measurable.
#define RTC_REWRITE_THRESHOLD_MS   2000
// Give up waiting for the RTC's second to tick after this long (two ticks, in
// case the first one is seen too late to time it).
#define RTC_TICK_WAIT_MS           2400
// A tick is only timed if it was seen within this many ms of the previous
// read. A longer gap (another task ran) would blur the timing.
#define RTC_TICK_MAX_GAP_MS        4
// 288 syncs = 24 h of 5-minute check-ins. About 7 KB of RAM.
#define DRIFT_LOG_LENGTH           288
// The PCF85063A's OFFSET register, normal mode: 4.34 ppm per step (datasheet
// Rev 7.3, 7.2.3). A positive value slows the clock.
#define RTC_OFFSET_PPM_PER_STEP    4.34

typedef struct {
    uint32_t phone_utc;              // the phone's time, whole seconds
    int32_t  system_minus_phone_ms;  // when the line arrived (phone is truncated)
    int32_t  system_minus_rtc_ms;    // before this sync, at an RTC tick
    int32_t  system_step_ms;         // how far this sync moved the system clock
    int32_t  system_minus_rtc_after_ms;  // after this sync
    bool     rtc_measured;           // false: the RTC tick wasn't seen (or RTC invalid)
    bool     rtc_written;            // this sync rewrote the RTC
} drift_sample_t;

static drift_sample_t s_drift_log[DRIFT_LOG_LENGTH];
static uint32_t s_drift_count;       // syncs ever logged; the newest is at (count - 1) % LENGTH
static SemaphoreHandle_t s_drift_lock;

// The system clock in milliseconds since 1970.
static int64_t system_time_ms(void)
{
    struct timeval now;
    gettimeofday(&now, NULL);
    return (int64_t)now.tv_sec * 1000 + now.tv_usec / 1000;
}

// struct tm (UTC) to Unix seconds, without touching TZ: other tasks call
// localtime() at the same time, so the mktime() trick in timekeeping_init()
// would be a race here. Days-from-civil, Howard Hinnant's algorithm.
static int64_t utc_tm_to_unix(const struct tm *utc)
{
    int year = utc->tm_year + 1900;
    const int month = utc->tm_mon + 1;
    year -= month <= 2;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const int year_of_era = year - era * 400;
    const int day_of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + utc->tm_mday - 1;
    const int day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    const int64_t days = (int64_t)era * 146097 + day_of_era - 719468;
    return days * 86400 + utc->tm_hour * 3600 + utc->tm_min * 60 + utc->tm_sec;
}

// The RTC shows only whole seconds, so the one moment its sub-second phase is
// known is when its seconds digit changes. Poll it every millisecond until it
// does, and return system clock minus RTC at that instant (to about 1 ms).
// Usually blocks 0-1 s, at most RTC_TICK_WAIT_MS.
static esp_err_t measure_system_minus_rtc(int32_t *system_minus_rtc_ms)
{
    struct tm utc;
    bool valid = false;
    ESP_RETURN_ON_ERROR(pcf85063_read_time(&utc, &valid), TAG, "RTC read");
    ESP_RETURN_ON_FALSE(valid, ESP_ERR_INVALID_STATE, TAG, "RTC time not valid");

    int watched_second = utc.tm_sec;
    int64_t previous_read_ms = system_time_ms();
    const int64_t give_up_ms = previous_read_ms + RTC_TICK_WAIT_MS;

    while (previous_read_ms < give_up_ms) {
        vTaskDelay(1);   // 1 ms at CONFIG_FREERTOS_HZ=1000
        const int64_t read_ms = system_time_ms();
        ESP_RETURN_ON_ERROR(pcf85063_read_time(&utc, &valid), TAG, "RTC read");
        if (utc.tm_sec != watched_second) {
            if (read_ms - previous_read_ms <= RTC_TICK_MAX_GAP_MS) {
                // The tick fell between the previous read and this one: take the middle.
                const int64_t tick_ms = (previous_read_ms + read_ms) / 2;
                *system_minus_rtc_ms = (int32_t)(tick_ms - utc_tm_to_unix(&utc) * 1000);
                return ESP_OK;
            }
            watched_second = utc.tm_sec;   // seen too late: wait for the next tick
        }
        previous_read_ms = read_ms;
    }
    return ESP_ERR_TIMEOUT;
}

// Set the RTC from the system clock so that it ticks on the true second.
// Writes the next whole second T with the clock frozen (STOP), then releases it
// at T + 0.492 s: the first tick comes 0.508 s after release, at T + 1 exactly.
// Blocks for 0.5-1.5 s.
static esp_err_t set_rtc_on_the_second(void)
{
    const int64_t release_offset_ms = 1000 - PCF85063_FIRST_TICK_AFTER_RELEASE_US / 1000;   // 492
    const time_t next_second = (time_t)(system_time_ms() / 1000 + 1);
    struct tm utc;
    gmtime_r(&next_second, &utc);
    ESP_RETURN_ON_ERROR(pcf85063_write_time_stopped(&utc), TAG, "RTC write");

    const int64_t release_ms = (int64_t)next_second * 1000 + release_offset_ms;
    while (system_time_ms() < release_ms) {
        vTaskDelay(1);
    }
    return pcf85063_release_stop();
}

// One phone timestamp, and when (by the system clock) its line arrived.
typedef struct {
    time_t  phone_utc;
    int64_t received_ms;
} phone_time_t;

static QueueHandle_t s_sync_queue;

// The slow part of a phone sync: up to ~2.5 s of waiting for RTC ticks. Runs in
// its own task so the Bluetooth host task that delivered the line never waits.
static void sync_from_phone(const phone_time_t *phone)
{
    const int64_t phone_ms = (int64_t)phone->phone_utc * 1000;
    drift_sample_t sample = {
        .phone_utc = (uint32_t)phone->phone_utc,
        .system_minus_phone_ms = (int32_t)(phone->received_ms - phone_ms),
    };

    // 1. Where is the RTC, relative to the system clock and so to the phone?
    sample.rtc_measured = measure_system_minus_rtc(&sample.system_minus_rtc_ms) == ESP_OK;
    // RTC minus (the phone's time + the half second it truncated).
    const int32_t rtc_minus_phone_ms =
        sample.system_minus_phone_ms - PHONE_TRUNCATION_MS - sample.system_minus_rtc_ms;

    // 2. System clock: the phone's time, plus the half second it truncated,
    // plus however long it has been since the line arrived.
    const int64_t now_ms = system_time_ms();
    const int64_t target_ms = phone_ms + PHONE_TRUNCATION_MS + (now_ms - phone->received_ms);
    sample.system_step_ms = (int32_t)(target_ms - now_ms);
    const struct timeval target = {.tv_sec = target_ms / 1000, .tv_usec = (target_ms % 1000) * 1000};
    settimeofday(&target, NULL);
    s_time_valid = true;

    // 3. Rewrite the RTC only if it is invalid or clearly off, and then from the
    // system clock just set, not from the phone's timestamp, which is already
    // a second or two old by now.
    sample.rtc_written = !sample.rtc_measured || abs(rtc_minus_phone_ms) > RTC_REWRITE_THRESHOLD_MS;
    if (sample.rtc_written && set_rtc_on_the_second() != ESP_OK) {
        ESP_LOGE(TAG, "Phone sync: RTC write failed");
    }

    // 4. System minus RTC from here on, measured rather than worked out from
    // the step, so the next sync's drift figure only trusts measurements.
    const int32_t expected_after_ms = sample.system_minus_rtc_ms + sample.system_step_ms;
    if (measure_system_minus_rtc(&sample.system_minus_rtc_after_ms) != ESP_OK) {
        sample.rtc_measured = false;
    }

    xSemaphoreTake(s_drift_lock, portMAX_DELAY);
    s_drift_log[s_drift_count % DRIFT_LOG_LENGTH] = sample;
    s_drift_count++;
    xSemaphoreGive(s_drift_lock);

    ESP_LOGI(TAG, "Phone sync: system clock was %+ld ms off (moved %+ld ms), RTC %+ld ms off%s",
             (long)(sample.system_minus_phone_ms - PHONE_TRUNCATION_MS), (long)sample.system_step_ms,
             (long)rtc_minus_phone_ms,
             !sample.rtc_measured ? " (RTC not measured)"
             : sample.rtc_written ? " (rewritten)" : " (left running)");
    if (sample.rtc_measured && !sample.rtc_written &&
        abs(sample.system_minus_rtc_after_ms - expected_after_ms) > 5) {
        ESP_LOGW(TAG, "Phone sync: system-RTC after the step is %+ld ms, expected %+ld ms",
                 (long)sample.system_minus_rtc_after_ms, (long)expected_after_ms);
    }
}

static void sync_task(void *unused)
{
    phone_time_t phone;
    while (true) {
        if (xQueueReceive(s_sync_queue, &phone, portMAX_DELAY) == pdTRUE) {
            sync_from_phone(&phone);
        }
    }
}

esp_err_t timekeeping_sync_from_phone(time_t phone_utc_seconds)
{
    // Started on first use: only a phone sync needs it.
    if (s_sync_queue == NULL) {
        s_drift_lock = xSemaphoreCreateMutex();
        s_sync_queue = xQueueCreate(2, sizeof(phone_time_t));
        ESP_RETURN_ON_FALSE(s_drift_lock != NULL && s_sync_queue != NULL, ESP_ERR_NO_MEM, TAG, "no memory");
        ESP_RETURN_ON_FALSE(xTaskCreate(sync_task, "timesync", 3072, NULL, 4, NULL) == pdPASS,
                            ESP_ERR_NO_MEM, TAG, "task create");
    }
    const phone_time_t phone = {.phone_utc = phone_utc_seconds, .received_ms = system_time_ms()};
    // If a sync is somehow still queued, this one is newer: drop it rather than block.
    ESP_RETURN_ON_FALSE(xQueueSend(s_sync_queue, &phone, 0) == pdTRUE, ESP_ERR_TIMEOUT, TAG, "sync queue full");
    return ESP_OK;
}

void timekeeping_print_diagnostics(void)
{
    // Copy the log out, oldest first, so printing doesn't hold the lock.
    static drift_sample_t samples[DRIFT_LOG_LENGTH];
    uint32_t count = 0;
    if (s_drift_lock != NULL) {
        xSemaphoreTake(s_drift_lock, portMAX_DELAY);
        count = s_drift_count < DRIFT_LOG_LENGTH ? s_drift_count : DRIFT_LOG_LENGTH;
        for (uint32_t i = 0; i < count; i++) {
            samples[i] = s_drift_log[(s_drift_count - count + i) % DRIFT_LOG_LENGTH];
        }
        xSemaphoreGive(s_drift_lock);
    }

    unsigned rtc_writes = 0;
    for (uint32_t i = 0; i < count; i++) {
        rtc_writes += samples[i].rtc_written;
    }
    printf("timediag: %lu phone syncs logged (newest %u kept), RTC rewritten %u times\n",
           (unsigned long)s_drift_count, DRIFT_LOG_LENGTH, rtc_writes);

    // RTC drift against the phone: least-squares slope of (RTC - phone) over
    // the samples since the RTC was last rewritten. 1 ms per 1000 s = 1 ppm.
    uint32_t first = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (samples[i].rtc_written) {
            first = i + 1;
        }
    }
    double sum_x = 0, sum_y = 0, sum_xx = 0, sum_xy = 0;
    unsigned points = 0;
    for (uint32_t i = first; i < count; i++) {
        if (!samples[i].rtc_measured) {
            continue;
        }
        const double x = (double)(samples[i].phone_utc - samples[first].phone_utc);   // seconds
        const double y = samples[i].system_minus_phone_ms - PHONE_TRUNCATION_MS - samples[i].system_minus_rtc_ms;
        sum_x += x; sum_y += y; sum_xx += x * x; sum_xy += x * y;
        points++;
    }
    const double span_hours = (first < count) ? (samples[count - 1].phone_utc - samples[first].phone_utc) / 3600.0 : 0;
    const double denominator = points * sum_xx - sum_x * sum_x;
    if (points >= 3 && denominator > 0 && span_hours >= 1.0) {
        const double rtc_ppm = (points * sum_xy - sum_x * sum_y) / denominator * 1000.0;  // ms/s -> ppm
        const double steps = rtc_ppm / RTC_OFFSET_PPM_PER_STEP;
        printf("timediag: RTC vs phone: %+.1f ppm (%+.2f s/day, %s) over %.1f h, %u syncs\n",
               rtc_ppm, rtc_ppm * 0.0864, rtc_ppm >= 0 ? "fast" : "slow", span_hours, points);
        printf("timediag: RTC OFFSET that would cancel it: %+d (not written; under 6 h the estimate is rough)\n",
               (int)(steps + (steps >= 0 ? 0.5 : -0.5)));
    } else {
        printf("timediag: RTC vs phone: not enough data yet (%u syncs over %.1f h since the last RTC rewrite; "
               "needs 1 h, better a day)\n", points, span_hours);
    }

    // ESP32 system clock against the RTC: between two syncs, how far did
    // (system - RTC) move? The RTC is 1-2 orders of magnitude steadier. While
    // awake the system clock runs on the 40 MHz crystal, but every wake from
    // light sleep resets it to the RC-based RTC timer (ESP-IDF
    // esp_set_time_from_rtc), so with light sleep this is the RC's drift. On USB
    // (almost no light sleep) it should be near 0.
    double ppm_sum = 0, ppm_min = 1e9, ppm_max = -1e9;
    unsigned intervals = 0;
    for (uint32_t i = 1; i < count; i++) {
        if (!samples[i].rtc_measured || !samples[i - 1].rtc_measured) {
            continue;
        }
        const double seconds = (double)(samples[i].phone_utc - samples[i - 1].phone_utc);
        if (seconds < 30) {
            continue;   // too short: 1 ms in 30 s is already 33 ppm
        }
        const double drift_ms = samples[i].system_minus_rtc_ms - samples[i - 1].system_minus_rtc_after_ms;
        const double ppm = drift_ms / seconds * 1000.0;
        ppm_sum += ppm;
        ppm_min = ppm < ppm_min ? ppm : ppm_min;
        ppm_max = ppm > ppm_max ? ppm : ppm_max;
        intervals++;
    }
    if (intervals > 0) {
        const double mean = ppm_sum / intervals;
        printf("timediag: ESP32 system clock vs RTC: mean %+.0f ppm (%+.1f s/day), range %+.0f to %+.0f ppm, %u intervals\n",
               mean, mean * 0.0864, ppm_min, ppm_max, intervals);
    } else {
        printf("timediag: ESP32 system clock vs RTC: no intervals yet (needs two syncs 30 s or more apart)\n");
    }

    printf("timediag: csv phone_utc,system_minus_phone_ms,system_minus_rtc_ms,system_step_ms,system_minus_rtc_after_ms,rtc_measured,rtc_written\n");
    for (uint32_t i = 0; i < count; i++) {
        const drift_sample_t *s = &samples[i];
        printf("timediag: %lu,%ld,%ld,%ld,%ld,%d,%d\n", (unsigned long)s->phone_utc,
               (long)s->system_minus_phone_ms, (long)s->system_minus_rtc_ms, (long)s->system_step_ms,
               (long)s->system_minus_rtc_after_ms, s->rtc_measured, s->rtc_written);
    }
    printf("timediag: end\n");
}
