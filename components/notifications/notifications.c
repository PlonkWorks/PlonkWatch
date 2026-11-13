#include "notifications.h"

#include <time.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "motor.h"
#include "timekeeping.h"
#include "watch_events.h"

static const char *TAG = "notifications";

// The buzz for a new notification: two short pulses. Short on purpose: it's
// noticeable on the wrist, cheap on the battery, and well under the motor's
// 250 ms safety cap. (3 x 200 ms "buzzed well" in the bring-up test.)
//
// Updates buzz too: messaging apps re-post the SAME notification when another
// message arrives in that chat, and you'd want to feel that.
#define NEW_NOTIFICATION_PULSES  2
#define NEW_NOTIFICATION_ON_MS   200
#define NEW_NOTIFICATION_OFF_MS  150

// About 31 KB, so it lives in PSRAM, not internal RAM.
static notification_store_t *s_store;
static SemaphoreHandle_t s_lock;

static void lock(void)   { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }

static void post(watch_event_id_t event, int32_t id, bool dismissed_on_watch)
{
    const watch_notification_event_t data = { .id = id, .dismissed_on_watch = dismissed_on_watch };
    watch_events_post(event, &data, sizeof(data));
}

esp_err_t notifications_init(void)
{
    s_store = heap_caps_calloc(1, sizeof(notification_store_t), MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(s_store != NULL, ESP_ERR_NO_MEM, TAG, "no PSRAM for the store");
    notification_store_init(s_store);

    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG, "mutex");
    return ESP_OK;
}

void notifications_add(int32_t id, const char *app, const char *title, const char *body)
{
    if (s_store == NULL) {
        return;
    }
    // When it arrived, if we know the time (0 = "unknown", shown as no time).
    const int64_t received = timekeeping_is_valid() ? (int64_t)time(NULL) : 0;

    lock();
    const notification_store_result_t result = notification_store_put(s_store, id, received, app, title, body);
    unlock();

    // Outside the lock: buzzing and posting don't need it.
    ESP_LOGI(TAG, "%s %ld from %s", result == NOTIFICATION_STORE_ADDED ? "New" : "Updated",
             (long)id, (app != NULL && app[0] != '\0') ? app : "?");
    motor_buzz(NEW_NOTIFICATION_PULSES, NEW_NOTIFICATION_ON_MS, NEW_NOTIFICATION_OFF_MS);
    post(WATCH_EVENT_NOTIFICATION_ADDED, id, false);
}

// Remove `id` and, if it was there, tell everyone.
static bool remove_and_post(int32_t id, bool dismissed_on_watch)
{
    if (s_store == NULL) {
        return false;
    }
    lock();
    const bool removed = notification_store_remove(s_store, id);
    unlock();

    if (removed) {
        post(WATCH_EVENT_NOTIFICATION_REMOVED, id, dismissed_on_watch);
    }
    return removed;
}

void notifications_remove_from_phone(int32_t id)
{
    remove_and_post(id, false);
}

bool notifications_dismiss(int32_t id)
{
    return remove_and_post(id, true);
}

size_t notifications_count(void)
{
    if (s_store == NULL) {
        return 0;
    }
    lock();
    const size_t count = notification_store_count(s_store);
    unlock();
    return count;
}

size_t notifications_unread_count(void)
{
    if (s_store == NULL) {
        return 0;
    }
    lock();
    const size_t unread = notification_store_unread_count(s_store);
    unlock();
    return unread;
}

bool notifications_get(size_t index, notification_t *copy)
{
    if (s_store == NULL || copy == NULL) {
        return false;
    }
    lock();
    const notification_t *found = notification_store_at(s_store, index);
    if (found != NULL) {
        *copy = *found;
    }
    unlock();
    return found != NULL;
}

void notifications_mark_all_read(void)
{
    if (s_store == NULL) {
        return;
    }
    lock();
    notification_store_mark_all_read(s_store);
    unlock();
}
