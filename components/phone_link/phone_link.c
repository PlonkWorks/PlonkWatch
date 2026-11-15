#include "phone_link.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "ble_nus.h"
#include "gb_protocol.h"
#include "line_assembler.h"
#include "notifications.h"
#include "timekeeping.h"
#include "watch_events.h"

static const char *TAG = "phone_link";

// The name Gadgetbridge looks for: it must match "Espruino.*" (BangleJSCoordinator.java).
#define DEVICE_NAME "Espruino PlonkWatch"

// Every line we send to the phone MUST end in "\r\n", not just "\n".
// Gadgetbridge assumes Espruino's console line endings and always throws away
// the character before the "\n" (BangleJSDeviceSupport.java, onCharacteristicChanged:
// `receivedLine.substring(0, p-1)`). With a bare "\n" it eats the closing "}"
// and the JSON fails to parse. (Bug found 2026-11-13: battery showed "?".)
#define LINE_END "\r\n"

// Big buffers live here, not on the Bluetooth task's stack. They're only ever
// touched from that one task, one line at a time.
static line_assembler_t s_assembler;
static gb_message_t s_message;
// A notification's subject and body, joined (see handle_notification()).
static char s_subject_and_body[GB_SUBJECT_SIZE + GB_BODY_SIZE];
static esp_event_handler_instance_t s_battery_subscription;
static esp_event_handler_instance_t s_notification_removed_subscription;

// What we last told the phone about the battery. Radio time costs battery, so
// we only send when something changed (the battery service posts every 5 s).
#define NOTHING_SENT_YET 0xFF
static uint8_t s_sent_percent = NOTHING_SENT_YET;
static bool s_sent_charging;

// ---------------------------------------------------------------------------
// Watch -> phone
// ---------------------------------------------------------------------------

// Tell Gadgetbridge our battery level, if it hasn't heard this one yet.
// Format: one JSON object per line (BangleJSDeviceSupport.java,
// handleBatteryStatus: "bat", "chg", "volt").
//
// Only a SUCCESSFUL send counts as "sent": right after connecting, the phone
// isn't listening yet (it enables notifications a few seconds later), and a
// failed send must not stop us trying again. (Bug found 2026-11-13: Gadgetbridge
// showed "?" because the first send fell into that gap.)
static void send_battery_if_changed(const watch_battery_t *battery)
{
    if (battery->percent == s_sent_percent && battery->charging == s_sent_charging) {
        return;
    }
    char line[80];
    const int length = snprintf(line, sizeof(line), "{\"t\":\"status\",\"bat\":%u,\"chg\":%d,\"volt\":%.2f}" LINE_END,
                                battery->percent, battery->charging ? 1 : 0, battery->millivolts / 1000.0);
    if (ble_nus_send(line, (size_t)length) == ESP_OK) {
        s_sent_percent = battery->percent;
        s_sent_charging = battery->charging;
        ESP_LOGI(TAG, "Battery %u%%%s sent to the phone", battery->percent, battery->charging ? " (charging)" : "");
    }
}

// Runs in the event loop task whenever the battery service posts an update.
static void on_battery_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    send_battery_if_changed((const watch_battery_t *)data);
}

// You dismissed a notification on the watch: dismiss it on the phone too.
// Format: BangleJSDeviceSupport.java, handleNotificationControl ("n" = DISMISS).
// If the phone isn't connected the dismiss is simply lost: the notification
// stays on the phone, which is the safe way round.
static void on_notification_removed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const watch_notification_event_t *removed = data;
    if (!removed->dismissed_on_watch) {
        return;   // the phone removed it: nothing to tell the phone
    }
    char line[64];
    const int length = snprintf(line, sizeof(line), "{\"t\":\"notify\",\"id\":%ld,\"n\":\"DISMISS\"}" LINE_END,
                                (long)removed->id);
    if (ble_nus_send(line, (size_t)length) == ESP_OK) {
        ESP_LOGI(TAG, "Told the phone: notification %ld dismissed", (long)removed->id);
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

// Hand a notification to the notifications service (which buzzes).
static void handle_notification(const gb_message_t *message)
{
    // Most apps put the sender in "title". Emails also have a "subject": show
    // it as the first line of the body. Texts may leave "title" empty and use
    // "sender" instead.
    const char *title = message->title[0] != '\0' ? message->title : message->sender;
    if (message->subject[0] != '\0') {
        snprintf(s_subject_and_body, sizeof(s_subject_and_body), "%s\n%s", message->subject, message->body);
    } else {
        snprintf(s_subject_and_body, sizeof(s_subject_and_body), "%s", message->body);
    }
    notifications_add(message->id, message->src, title, s_subject_and_body);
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
        notifications_remove_from_phone(s_message.id);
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

// The phone is listening now: give it the battery level straight away
// instead of waiting for the next 5-second poll.
static void on_ready(void)
{
    watch_battery_t battery;
    if (watch_events_last_battery(&battery)) {
        send_battery_if_changed(&battery);
    }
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
    .on_ready      = on_ready,
    .on_receive    = on_receive,
};

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

esp_err_t phone_link_start(void)
{
    line_assembler_init(&s_assembler);
    watch_events_subscribe(WATCH_EVENT_BATTERY_CHANGED, on_battery_changed, NULL, &s_battery_subscription);
    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_REMOVED, on_notification_removed, NULL,
                           &s_notification_removed_subscription);
    return ble_nus_start(DEVICE_NAME, &BLE_CALLBACKS);
}

bool phone_link_is_connected(void)
{
    return ble_nus_is_connected();
}

void phone_link_print_power_report(void)
{
    ble_nus_timing_t timing;
    ble_nus_get_timing(&timing);
    if (!timing.connected) {
        printf("power: phone link: not connected\n");
        return;
    }
    // With a latency of N, the watch may skip N events in a row when it has
    // nothing to send, so it listens at least every (N + 1) intervals.
    printf("power: phone link: interval %.2f ms, peripheral latency %u (listens at least every %.0f ms), "
           "supervision timeout %u ms, %lu timing changes since connecting\n",
           timing.interval_ms, timing.peripheral_latency, timing.interval_ms * (timing.peripheral_latency + 1),
           timing.supervision_timeout_ms, (unsigned long)timing.updates);
}
