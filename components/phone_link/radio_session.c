#include "radio_session.h"

#include <string.h>

static bool queued(const radio_session_t *session, int32_t id)
{
    for (uint8_t i = 0; i < session->count; i++) {
        if (session->queue[i] == id) {
            return true;
        }
    }
    return false;
}

static void enqueue(radio_session_t *session, int32_t id)
{
    if (queued(session, id)) {
        return;
    }
    if (session->count == RADIO_DISMISS_CAPACITY) {
        memmove(session->queue, session->queue + 1,
                (RADIO_DISMISS_CAPACITY - 1) * sizeof(session->queue[0]));
        session->count = RADIO_DISMISS_CAPACITY - 1;
    }
    session->queue[session->count++] = id;
}

static void begin_session(radio_session_t *session, uint32_t now_ms)
{
    session->in_session = true;
    session->boot_pending = false;
    session->start_requested = false;
    session->subscribed_seen = false;
    session->buzz_used = false;
    session->session_started_ms = now_ms;
}

static void end_session(radio_session_t *session, uint32_t now_ms)
{
    session->in_session = false;
    session->boot_pending = false;
    session->subscribed_seen = false;
    session->next_session_ms = now_ms + RADIO_INTERVAL_MS;
}

void radio_session_init(radio_session_t *session)
{
    memset(session, 0, sizeof(*session));
    session->boot_pending = true;
}

void radio_session_dismiss(radio_session_t *session, int32_t id)
{
    enqueue(session, id);
    session->start_requested = true;
}

bool radio_session_peek_dismiss(const radio_session_t *session, int32_t *id)
{
    if (session->count == 0) {
        return false;
    }
    *id = session->queue[0];
    return true;
}

void radio_session_ack_dismiss(radio_session_t *session, int32_t id)
{
    for (uint8_t i = 0; i < session->count; i++) {
        if (session->queue[i] != id) {
            continue;
        }
        memmove(&session->queue[i], &session->queue[i + 1],
                (session->count - i - 1) * sizeof(session->queue[0]));
        session->count--;
        return;
    }
}

void radio_session_on_line(radio_session_t *session, uint32_t now_ms)
{
    // A line before the phone is listening does not start the quiet clock.
    // The clock starts when TX is subscribed, inside the tick.
    if (session->in_session && session->subscribed_seen) {
        session->quiet_from_ms = now_ms;
    }
}

void radio_session_on_notification_stored(radio_session_t *session)
{
    if (!session->in_session || session->buzz_used) {
        return;
    }
    session->buzz_pending = true;
    session->buzz_used = true;
}

static uint32_t earlier(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

// When the next check-in is due. next_session_ms is always "5 minutes after
// the last session", so resting only pushes it further out, and when the
// watch moves again a check-in that is already overdue starts straight away.
static uint32_t next_due_ms(const radio_session_t *session, const radio_view_t *view)
{
    if (view->resting) {
        return session->next_session_ms + (RADIO_RESTING_INTERVAL_MS - RADIO_INTERVAL_MS);
    }
    return session->next_session_ms;
}

void radio_session_tick(radio_session_t *session, const radio_view_t *view, radio_command_t *command)
{
    command->controller_on = false;
    command->buzz = false;
    command->deadline_ms = UINT32_MAX;

    if (session->buzz_pending) {
        command->buzz = true;
        session->buzz_pending = false;
    }

    // A PC attached for logs keeps the link up. The cap does not apply.
    // It is still a session, so a new notification can buzz once.
    if (view->usb_debug) {
        session->usb_holding = true;
        if (!session->in_session) {
            begin_session(session, view->now_ms);
        }
        command->controller_on = true;
        return;
    }
    if (session->usb_holding) {
        session->usb_holding = false;
        session->start_requested = false;
        end_session(session, view->now_ms);
        command->deadline_ms = next_due_ms(session, view);
        return;
    }

    if (!session->in_session) {
        const bool boot_due = session->boot_pending && view->now_ms >= RADIO_BOOT_DELAY_MS;
        const bool interval_due = !session->boot_pending && view->now_ms >= next_due_ms(session, view);
        if (session->start_requested || boot_due || interval_due) {
            begin_session(session, view->now_ms);
        }
    } else {
        // A dismiss during a session joins it. It does not move the cap.
        session->start_requested = false;
    }

    if (!session->in_session) {
        command->deadline_ms = session->boot_pending ? RADIO_BOOT_DELAY_MS : next_due_ms(session, view);
        return;
    }

    command->controller_on = true;
    const uint32_t cap_at = session->session_started_ms + RADIO_SESSION_CAP_MS;

    if (view->tx_subscribed && !session->subscribed_seen) {
        session->subscribed_seen = true;
        session->quiet_from_ms = view->now_ms;
    }

    const bool cap_done = view->now_ms - session->session_started_ms >= RADIO_SESSION_CAP_MS;
    const bool quiet_done = session->subscribed_seen && session->count == 0
                            && view->now_ms - session->quiet_from_ms >= RADIO_QUIET_MS;
    if (cap_done || quiet_done) {
        end_session(session, view->now_ms);
        command->controller_on = false;
        command->deadline_ms = next_due_ms(session, view);
        return;
    }

    if (session->subscribed_seen && session->count == 0) {
        command->deadline_ms = earlier(session->quiet_from_ms + RADIO_QUIET_MS, cap_at);
    } else {
        command->deadline_ms = cap_at;
    }
}
