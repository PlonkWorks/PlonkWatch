#include "phone_link.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "ble_nus.h"
#include "gb_protocol.h"
#include "line_assembler.h"
#include "timekeeping.h"
#include "watch_events.h"

static const char *TAG = "phone_link";

// The name Gadgetbridge looks for: it must match "Espruino.*" (BangleJSCoordinator.java).
#define DEVICE_NAME "Espruino PlonkWatch"

// How much of a notification to put in the log (it's for debugging, not reading).
#define LOG_PREVIEW_CHARS 60

// Big buffers live here, not on the Bluetooth task's stack. They're only ever
// touched from that one task, one line at a time.
static line_assembler_t s_assembler;
static gb_message_t s_message;
static esp_event_handler_instance_t s_battery_subscription;

// What we last told the phone about the battery. Radio time costs battery, so
// we only send when something changed (the battery service posts every 5 s).
#define NOTHING_SENT_YET 0xFF
static uint8_t s_sent_percent = NOTHING_SENT_YET;
static bool s_sent_charging;

// ---------------------------------------------------------------------------
// Watch -> phone
// ---------------------------------------------------------------------------

// Tell Gadgetbridge our battery level. Format: one JSON object per line
// (BangleJSDeviceSupport.java, handleBatteryStatus: "bat", "chg", "volt").
static void send_battery(const watch_battery_t *battery)
{
    char line[80];
    const int length = snprintf(line, sizeof(line), "{\"t\":\"status\",\"bat\":%u,\"chg\":%d,\"volt\":%.2f}\n",
                                battery->percent, battery->charging ? 1 : 0, battery->millivolts / 1000.0);
    ble_nus_send(line, (size_t)length);
}

// Runs in the event loop task whenever the battery service posts an update.
// Sends only if the phone hasn't heard this level yet (also covers "just
// connected": on_connect forgets what we sent).
static void on_battery_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const watch_battery_t *battery = data;
    const bool changed = battery->percent != s_sent_percent || battery->charging != s_sent_charging;
    if (changed && ble_nus_is_connected()) {
        send_battery(battery);
        s_sent_percent = battery->percent;
        s_sent_charging = battery->charging;
    }
}

// ---------------------------------------------------------------------------
// Phone -> watch
// ---------------------------------------------------------------------------

static void handle_set_time(const gb_message_t *message)
{
    if (timekeeping_set_utc((time_t)message->unix_seconds) != ESP_OK) {
        ESP_LOGE(TAG, "Couldn't set the clock from the phone");
        return;
    }
    if (message->has_timezone) {
        timekeeping_apply_utc_offset(message->utc_offset_minutes);
    }
    ESP_LOGI(TAG, "Time synced from the phone (UTC offset %+d min)", message->utc_offset_minutes);
    watch_events_post(WATCH_EVENT_TIME_SYNCED, NULL, 0);
}

static void handle_notification(const gb_message_t *message)
{
    // Logged for now; the notification store and app arrive with epic #8.
    ESP_LOGI(TAG, "Notification %ld from %s: \"%.*s\" - \"%.*s\"",
             (long)message->id, message->src[0] ? message->src : "?",
             LOG_PREVIEW_CHARS, message->title, LOG_PREVIEW_CHARS, message->body);
}

// One complete line from the phone.
static void handle_line(const char *line, void *context)
{
    switch (gb_parse_line(line, &s_message)) {
    case GB_MSG_SET_TIME:
        handle_set_time(&s_message);
        break;
    case GB_MSG_NOTIFY:
        handle_notification(&s_message);
        break;
    case GB_MSG_NOTIFY_REMOVE:
        ESP_LOGI(TAG, "Notification %ld dismissed on the phone", (long)s_message.id);
        break;
    case GB_MSG_OTHER:
        ESP_LOGI(TAG, "Phone sent \"%s\" (not handled yet)", s_message.kind);
        break;
    case GB_MSG_NONE:
    default:
        break;   // e.g. JavaScript meant for a real Bangle.js: ignore
    }
}

// ---------------------------------------------------------------------------
// Bluetooth callbacks (run in the NimBLE host task)
// ---------------------------------------------------------------------------

static void on_connect(void)
{
    line_assembler_init(&s_assembler);   // never glue a new line onto an old fragment
    s_sent_percent = NOTHING_SENT_YET;   // a new phone session: send the battery again
    watch_events_post(WATCH_EVENT_PHONE_CONNECTED, NULL, 0);
}

static void on_disconnect(void)
{
    watch_events_post(WATCH_EVENT_PHONE_DISCONNECTED, NULL, 0);
}

static void on_receive(const uint8_t *data, size_t length)
{
    line_assembler_feed(&s_assembler, data, length, handle_line, NULL);
}

static const ble_nus_callbacks_t BLE_CALLBACKS = {
    .on_connect    = on_connect,
    .on_disconnect = on_disconnect,
    .on_receive    = on_receive,
};

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

esp_err_t phone_link_start(void)
{
    line_assembler_init(&s_assembler);
    watch_events_subscribe(WATCH_EVENT_BATTERY_CHANGED, on_battery_changed, NULL, &s_battery_subscription);
    return ble_nus_start(DEVICE_NAME, &BLE_CALLBACKS);
}

bool phone_link_is_connected(void)
{
    return ble_nus_is_connected();
}
