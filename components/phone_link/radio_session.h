// When the phone radio is allowed to be on.
//
// Pure policy: no NimBLE, no timers. phone_link feeds it the clock and does
// what the command says. The watch is quiet for five minutes at a time.
// Gadgetbridge is the side that connects, so "radio on" means we are
// connectable, and "radio off" means the controller is stopped.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RADIO_BOOT_DELAY_MS    5000u
#define RADIO_INTERVAL_MS      (5u * 60u * 1000u)
// While the watch is resting (no movement for a while: off the wrist, or you
// are asleep), check in this often instead. Moving again makes an overdue
// check-in happen at once.
#define RADIO_RESTING_INTERVAL_MS (30u * 60u * 1000u)
#define RADIO_SESSION_CAP_MS   30000u
#define RADIO_QUIET_MS         3000u
#define RADIO_DISMISS_CAPACITY 20

typedef struct radio_session {
    bool in_session;
    bool boot_pending;
    bool usb_holding;
    bool start_requested;
    bool subscribed_seen;
    bool buzz_pending;
    bool buzz_used;
    uint32_t session_started_ms;
    uint32_t quiet_from_ms;
    uint32_t next_session_ms;
    int32_t queue[RADIO_DISMISS_CAPACITY];
    uint8_t count;
} radio_session_t;

typedef struct {
    uint32_t now_ms;
    bool usb_debug;
    bool connected;
    bool tx_subscribed;
    bool resting;          // no movement for a while (components/power/rest.c)
} radio_view_t;

typedef struct {
    bool controller_on;
    bool buzz;             // true for exactly one tick per session
    uint32_t deadline_ms;  // absolute, same clock as now_ms. UINT32_MAX if nothing is pending
} radio_command_t;

void radio_session_init(radio_session_t *session);
void radio_session_dismiss(radio_session_t *session, int32_t id);
bool radio_session_peek_dismiss(const radio_session_t *session, int32_t *id);
void radio_session_ack_dismiss(radio_session_t *session, int32_t id);
void radio_session_on_line(radio_session_t *session, uint32_t now_ms);
void radio_session_on_notification_stored(radio_session_t *session);
void radio_session_tick(radio_session_t *session, const radio_view_t *view, radio_command_t *command);
