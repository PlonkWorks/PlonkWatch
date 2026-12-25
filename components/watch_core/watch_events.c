#include "watch_events.h"

#include "esp_check.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "watch_events";

ESP_EVENT_DEFINE_BASE(WATCH_EVENTS);

// How long a post may wait if the event queue is full.
#define POST_TIMEOUT_MS 50

// The last battery state, remembered for watch_events_last_battery().
// Guarded by a spinlock: it's written by the poster and read by any task.
static watch_battery_t s_last_battery;
static bool s_have_battery = false;
static portMUX_TYPE s_battery_lock = portMUX_INITIALIZER_UNLOCKED;

esp_err_t watch_events_init(void)
{
    const esp_err_t err = esp_event_loop_create_default();
    // Something else (e.g. a future Wi-Fi/BLE stack) may have created it already.
    if (err == ESP_ERR_INVALID_STATE) {
        return ESP_OK;
    }
    return err;
}

esp_err_t watch_events_post(watch_event_id_t id, const void *data, size_t size)
{
    if (id == WATCH_EVENT_BATTERY_CHANGED && data != NULL && size == sizeof(watch_battery_t)) {
        portENTER_CRITICAL(&s_battery_lock);
        s_last_battery = *(const watch_battery_t *)data;
        s_have_battery = true;
        portEXIT_CRITICAL(&s_battery_lock);
    }
    return esp_event_post(WATCH_EVENTS, id, data, size, pdMS_TO_TICKS(POST_TIMEOUT_MS));
}

esp_err_t watch_events_subscribe(watch_event_id_t id, esp_event_handler_t handler, void *handler_arg,
                                 esp_event_handler_instance_t *instance)
{
    ESP_RETURN_ON_FALSE(handler != NULL, ESP_ERR_INVALID_ARG, TAG, "NULL handler");
    // Logged here because most subscribers do this once, at boot: a failure
    // would otherwise go unnoticed until the next restart.
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(WATCH_EVENTS, id, handler, handler_arg, instance),
                        TAG, "subscribe to event %d", (int)id);
    return ESP_OK;
}

esp_err_t watch_events_unsubscribe(watch_event_id_t id, esp_event_handler_instance_t instance)
{
    return esp_event_handler_instance_unregister(WATCH_EVENTS, id, instance);
}

bool watch_events_last_battery(watch_battery_t *battery)
{
    portENTER_CRITICAL(&s_battery_lock);
    const bool have = s_have_battery;
    if (have && battery != NULL) {
        *battery = s_last_battery;
    }
    portEXIT_CRITICAL(&s_battery_lock);
    return have;
}
