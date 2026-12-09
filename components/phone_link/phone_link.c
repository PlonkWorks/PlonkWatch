#include "phone_link.h"

#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/usb_serial_jtag.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "ble_nus.h"
#include "gb_protocol.h"
#include "line_assembler.h"
#include "motor.h"
#include "notifications.h"
#include "radio_session.h"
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
static esp_event_handler_instance_t s_rest_subscription;
// The watch hasn't moved for a while (WATCH_EVENT_REST_CHANGED): check in
// every 30 minutes instead of 5.
static volatile bool s_resting;

// The session machine is only touched while s_lock is held. The radio task
// is the one that starts and stops NimBLE, because stopping from the NimBLE
// host task waits for itself.
static radio_session_t s_session;
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_radio_task;
static esp_timer_handle_t s_timer;
static bool s_controller_on;

// Two short pulses. Same feel as before the radio went quiet: noticeable,
// and under the motor's 250 ms cap.
#define BUZZ_PULSES  2
#define BUZZ_ON_MS   200
#define BUZZ_OFF_MS  150

static void radio_kick(void)
{
    if (s_radio_task != NULL) {
        xTaskNotifyGive(s_radio_task);
    }
}

// What we last told the phone about the battery. Radio time costs battery, so
// we only send when something changed (the battery service posts every 5 s
// while the screen is on, every 60 s while it's off).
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

// You dismissed a notification on the watch. Remember it and bring the radio
// up. The send happens on the radio task, and only an ESP_OK send drops it
// from the queue, so a miss waits for the next session.
static void on_notification_removed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const watch_notification_event_t *removed = data;
    if (!removed->dismissed_on_watch) {
        return;   // the phone removed it: nothing to tell the phone
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    radio_session_dismiss(&s_session, removed->id);
    xSemaphoreGive(s_lock);
    radio_kick();
}

// Runs in the event loop task when the watch starts or stops resting. Re-tick,
// so a check-in that became overdue (moving again) starts now, and a resting
// watch's next deadline moves out.
static void on_rest_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    s_resting = *(const bool *)data;
    radio_kick();
}

static void send_queued_dismisses(void)
{
    for (;;) {
        int32_t id = 0;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool have = radio_session_peek_dismiss(&s_session, &id);
        xSemaphoreGive(s_lock);
        if (!have) {
            return;
        }
        char line[64];
        const int length = snprintf(line, sizeof(line), "{\"t\":\"notify\",\"id\":%ld,\"n\":\"DISMISS\"}" LINE_END,
                                    (long)id);
        if (ble_nus_send(line, (size_t)length) != ESP_OK) {
            return;   // still queued
        }
        ESP_LOGI(TAG, "Told the phone: notification %ld dismissed", (long)id);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        radio_session_ack_dismiss(&s_session, id);
        xSemaphoreGive(s_lock);
    }
}

// ---------------------------------------------------------------------------
// Phone -> watch
// ---------------------------------------------------------------------------

static void handle_set_time(const gb_message_t *message)
{
    // Hands the time to timekeeping's own task, which sets the clock a moment
    // later and measures both clocks' drift (see timekeeping.h).
    if (timekeeping_sync_from_phone((time_t)message->unix_seconds) != ESP_OK) {
        ESP_LOGE(TAG, "Couldn't set the clock from the phone");
        return;
    }
    if (message->has_timezone) {
        timekeeping_apply_utc_offset(message->utc_offset_minutes);
    }
    ESP_LOGI(TAG, "Time synced from the phone (UTC offset %+d min)", message->utc_offset_minutes);
    watch_events_post(WATCH_EVENT_TIME_SYNCED, NULL, 0);
}

// Hand a notification to the notifications service. True if this id is new,
// which is what latches the one buzz for the session.
static bool handle_notification(const gb_message_t *message)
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
    return notifications_add(message->id, message->src, title, s_subject_and_body);
}

// One complete line from the phone.
static void handle_line(const char *line, void *context)
{
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    radio_session_on_line(&s_session, now_ms);
    xSemaphoreGive(s_lock);

    switch (gb_parse_line(line, &s_message)) {
    case GB_MSG_SET_TIME:
        handle_set_time(&s_message);
        break;
    case GB_MSG_NOTIFY:
        if (handle_notification(&s_message)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            radio_session_on_notification_stored(&s_session);
            xSemaphoreGive(s_lock);
        }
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
    radio_kick();
}

// ---------------------------------------------------------------------------
// Bluetooth callbacks (run in the NimBLE host task)
// ---------------------------------------------------------------------------

static void on_connect(void)
{
    line_assembler_init(&s_assembler);   // never glue a new line onto an old fragment
    s_sent_percent = NOTHING_SENT_YET;   // a new phone session: send the battery again
    watch_events_post(WATCH_EVENT_PHONE_CONNECTED, NULL, 0);
    radio_kick();
}

// The phone is listening. The radio task sends; this callback must not, it
// runs on the NimBLE host task.
static void on_ready(void)
{
    radio_kick();
}

static void on_disconnect(void)
{
    watch_events_post(WATCH_EVENT_PHONE_DISCONNECTED, NULL, 0);
    radio_kick();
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

static void arm_timer(uint32_t deadline_ms, uint32_t now_ms)
{
    esp_timer_stop(s_timer);
    if (deadline_ms == UINT32_MAX) {
        // USB debug holds the radio. Wake once a second to notice the unplug.
        esp_timer_start_once(s_timer, 1000 * 1000);
        return;
    }
    if (deadline_ms <= now_ms) {
        radio_kick();
        return;
    }
    const uint64_t delay_us = (uint64_t)(deadline_ms - now_ms) * 1000ULL;
    esp_timer_start_once(s_timer, delay_us);
}

static void radio_timer(void *unused)
{
    radio_kick();
}

static void flush_while_listening(void)
{
    if (!ble_nus_tx_subscribed()) {
        return;
    }
    send_queued_dismisses();
    watch_battery_t battery;
    if (watch_events_last_battery(&battery)) {
        send_battery_if_changed(&battery);
    }
}

static void radio_task(void *unused)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        const radio_view_t view = {
            .now_ms = now_ms,
            .usb_debug = usb_serial_jtag_is_connected(),
            .connected = ble_nus_is_connected(),
            .tx_subscribed = ble_nus_tx_subscribed(),
            .resting = s_resting,
        };
        radio_command_t command;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        radio_session_tick(&s_session, &view, &command);
        xSemaphoreGive(s_lock);

        // Send before stopping, while the phone is still listening.
        // The tick above saw the queue still full, so it could not start
        // the 3 s quiet. Tick again once the acks have landed. Keep a buzz
        // the first tick already latched; the second tick starts clean.
        if (s_controller_on) {
            const bool buzz = command.buzz;
            flush_while_listening();
            xSemaphoreTake(s_lock, portMAX_DELAY);
            radio_session_tick(&s_session, &view, &command);
            xSemaphoreGive(s_lock);
            command.buzz = command.buzz || buzz;
        }

        bool stop_failed = false;
        if (command.controller_on && !s_controller_on) {
            if (ble_nus_start(DEVICE_NAME, &BLE_CALLBACKS) == ESP_OK) {
                s_controller_on = true;
            }
        } else if (!command.controller_on && s_controller_on) {
            if (ble_nus_stop() == ESP_OK) {
                s_controller_on = false;
            } else {
                stop_failed = true;
            }
        }

        if (command.buzz) {
            motor_buzz(BUZZ_PULSES, BUZZ_ON_MS, BUZZ_OFF_MS);
        }
        // A failed stop must be retried. Waiting out the 5 min gap would
        // leave the controller running while the scheduler thinks it is off.
        if (stop_failed) {
            arm_timer(now_ms + 1000, now_ms);
        } else {
            arm_timer(command.deadline_ms, now_ms);
        }
    }
}

esp_err_t phone_link_start(void)
{
    line_assembler_init(&s_assembler);
    radio_session_init(&s_session);
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG, "radio lock");

    const esp_timer_create_args_t timer_args = {
        .callback = radio_timer,
        .name = "radio",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer_args, &s_timer), TAG, "radio timer");

    watch_events_subscribe(WATCH_EVENT_BATTERY_CHANGED, on_battery_changed, NULL, &s_battery_subscription);
    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_REMOVED, on_notification_removed, NULL,
                           &s_notification_removed_subscription);
    watch_events_subscribe(WATCH_EVENT_REST_CHANGED, on_rest_changed, NULL, &s_rest_subscription);

    // Below the NimBLE host task. nimble_port_stop waits for the host, so
    // this task must not outrank it.
    if (xTaskCreate(radio_task, "radio", 4096, NULL, 5, &s_radio_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    radio_kick();
    return ESP_OK;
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
