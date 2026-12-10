// Host tests for the radio session policy. No Bluetooth, no hardware.
//
//   make -C test/host

#include <stdint.h>
#include <stdio.h>

#include "check.h"
#include "radio_session.h"

static radio_command_t tick_resting(radio_session_t *session, uint32_t now, bool usb, bool connected,
                                    bool subscribed, bool resting)
{
    radio_view_t view = {
        .now_ms = now,
        .usb_debug = usb,
        .connected = connected,
        .tx_subscribed = subscribed,
        .resting = resting,
    };
    radio_command_t command;
    radio_session_tick(session, &view, &command);
    return command;
}

static radio_command_t tick(radio_session_t *session, uint32_t now, bool usb, bool connected, bool subscribed)
{
    return tick_resting(session, now, usb, connected, subscribed, false);
}

static void test_resting(void)
{
    printf("resting: check-ins every 30 min; moving again catches up at once\n");
    radio_session_t session;
    radio_session_init(&session);
    tick(&session, RADIO_BOOT_DELAY_MS, false, false, false);
    const uint32_t ended = RADIO_BOOT_DELAY_MS + RADIO_SESSION_CAP_MS;
    tick(&session, ended, false, false, false);   // the boot session hits its cap

    // Resting: the 5-minute mark passes quietly; the deadline is 30 min out.
    radio_command_t quiet = tick_resting(&session, ended + RADIO_INTERVAL_MS, false, false, false, true);
    CHECK(!quiet.controller_on);
    CHECK(quiet.deadline_ms == ended + RADIO_RESTING_INTERVAL_MS);

    // Still resting at 30 min: it checks in.
    radio_command_t due = tick_resting(&session, ended + RADIO_RESTING_INTERVAL_MS, false, false, false, true);
    CHECK(due.controller_on);

    // A fresh session: rest for 10 min, then move. 10 min > 5 min, so the
    // check-in is overdue and starts on that tick.
    radio_session_init(&session);
    tick(&session, RADIO_BOOT_DELAY_MS, false, false, false);
    tick(&session, ended, false, false, false);
    radio_command_t resting = tick_resting(&session, ended + 10u * 60u * 1000u, false, false, false, true);
    CHECK(!resting.controller_on);
    radio_command_t moved = tick_resting(&session, ended + 10u * 60u * 1000u, false, false, false, false);
    CHECK(moved.controller_on);
}

static void test_boot_delay(void)
{
    printf("boot waits 5 s, then the radio comes up\n");
    radio_session_t session;
    radio_session_init(&session);

    radio_command_t before = tick(&session, 0, false, false, false);
    CHECK(!before.controller_on);
    CHECK(before.deadline_ms == RADIO_BOOT_DELAY_MS);

    radio_command_t still = tick(&session, RADIO_BOOT_DELAY_MS - 1, false, false, false);
    CHECK(!still.controller_on);

    radio_command_t up = tick(&session, RADIO_BOOT_DELAY_MS, false, false, false);
    CHECK(up.controller_on);
}

static void test_cap_without_subscribe(void)
{
    printf("unsubscribed session ends at the 30 s cap\n");
    radio_session_t session;
    radio_session_init(&session);
    tick(&session, RADIO_BOOT_DELAY_MS, false, false, false);

    const uint32_t started = RADIO_BOOT_DELAY_MS;
    radio_command_t mid = tick(&session, started + 4000, false, true, false);
    CHECK(mid.controller_on);
    CHECK(mid.deadline_ms == started + RADIO_SESSION_CAP_MS);

    radio_command_t end = tick(&session, started + RADIO_SESSION_CAP_MS, false, true, false);
    CHECK(!end.controller_on);
    CHECK(end.deadline_ms == started + RADIO_SESSION_CAP_MS + RADIO_INTERVAL_MS);
}

static void test_quiet_after_subscribe(void)
{
    printf("subscribed and idle for 3 s ends the session; a line resets it\n");
    radio_session_t session;
    radio_session_init(&session);
    tick(&session, RADIO_BOOT_DELAY_MS, false, false, false);

    radio_command_t subscribed = tick(&session, 10000, false, true, true);
    CHECK(subscribed.controller_on);
    CHECK(subscribed.deadline_ms == 13000);

    radio_session_on_line(&session, 12900);
    radio_command_t after_line = tick(&session, 12900, false, true, true);
    CHECK(after_line.controller_on);
    CHECK(after_line.deadline_ms == 15900);

    radio_command_t end = tick(&session, 15900, false, true, true);
    CHECK(!end.controller_on);
}

static void test_cap_beats_a_late_line(void)
{
    printf("the 30 s cap ends the session even if a line just arrived\n");
    radio_session_t session;
    radio_session_init(&session);
    tick(&session, RADIO_BOOT_DELAY_MS, false, false, false);
    tick(&session, 10000, false, true, true);

    const uint32_t cap = RADIO_BOOT_DELAY_MS + RADIO_SESSION_CAP_MS;
    radio_session_on_line(&session, cap - 100);
    radio_command_t end = tick(&session, cap, false, true, true);
    CHECK(!end.controller_on);
}

static void test_dismiss_starts_a_session_and_does_not_reset_the_cap(void)
{
    printf("dismiss while idle starts a session; a second one does not move the cap\n");
    radio_session_t session;
    radio_session_init(&session);
    tick(&session, RADIO_BOOT_DELAY_MS, false, false, false);
    tick(&session, RADIO_BOOT_DELAY_MS + RADIO_SESSION_CAP_MS, false, false, false);

    radio_session_dismiss(&session, 7);
    radio_command_t up = tick(&session, 60000, false, false, false);
    CHECK(up.controller_on);

    radio_session_dismiss(&session, 8);
    radio_command_t still = tick(&session, 60000 + RADIO_SESSION_CAP_MS - 1, false, false, false);
    CHECK(still.controller_on);
    radio_command_t end = tick(&session, 60000 + RADIO_SESSION_CAP_MS, false, false, false);
    CHECK(!end.controller_on);
}

static void test_dismiss_queue(void)
{
    printf("dismiss queue is FIFO, unique, and keeps the newest 20\n");
    radio_session_t session;
    radio_session_init(&session);

    radio_session_dismiss(&session, 10);
    radio_session_dismiss(&session, 20);
    radio_session_dismiss(&session, 30);
    int32_t id = 0;
    CHECK(radio_session_peek_dismiss(&session, &id) && id == 10);
    radio_session_ack_dismiss(&session, 10);
    CHECK(radio_session_peek_dismiss(&session, &id) && id == 20);
    radio_session_ack_dismiss(&session, 20);
    CHECK(radio_session_peek_dismiss(&session, &id) && id == 30);
    radio_session_ack_dismiss(&session, 99);   // not queued
    CHECK(radio_session_peek_dismiss(&session, &id) && id == 30);
    radio_session_ack_dismiss(&session, 30);
    CHECK(!radio_session_peek_dismiss(&session, &id));

    radio_session_init(&session);
    radio_session_dismiss(&session, 1);
    radio_session_dismiss(&session, 1);
    CHECK(radio_session_peek_dismiss(&session, &id) && id == 1);
    radio_session_ack_dismiss(&session, 1);
    CHECK(!radio_session_peek_dismiss(&session, &id));

    radio_session_init(&session);
    for (int32_t n = 1; n <= RADIO_DISMISS_CAPACITY + 1; n++) {
        radio_session_dismiss(&session, n);
    }
    CHECK(radio_session_peek_dismiss(&session, &id) && id == 2);
    for (int i = 0; i < RADIO_DISMISS_CAPACITY - 1; i++) {
        radio_session_ack_dismiss(&session, id);
        CHECK(radio_session_peek_dismiss(&session, &id));
    }
    CHECK(id == RADIO_DISMISS_CAPACITY + 1);
}

static void test_one_buzz_per_session(void)
{
    printf("one buzz for the session, on the tick after the first new notification\n");
    radio_session_t session;
    radio_session_init(&session);
    tick(&session, RADIO_BOOT_DELAY_MS, false, false, false);

    radio_session_on_notification_stored(&session);
    radio_session_on_notification_stored(&session);
    radio_session_on_notification_stored(&session);
    radio_command_t first = tick(&session, 6000, false, false, false);
    CHECK(first.buzz);
    radio_command_t second = tick(&session, 6001, false, false, false);
    CHECK(!second.buzz);
}

static void test_usb_holds_the_radio(void)
{
    printf("USB debug keeps the radio up; unplugging starts the 5 min wait\n");
    radio_session_t session;
    radio_session_init(&session);

    radio_command_t held = tick(&session, 0, true, false, false);
    CHECK(held.controller_on);
    CHECK(held.deadline_ms == UINT32_MAX);

    radio_command_t still = tick(&session, RADIO_SESSION_CAP_MS + 1, true, false, false);
    CHECK(still.controller_on);
    CHECK(still.deadline_ms == UINT32_MAX);

    const uint32_t unplugged = 40000;
    radio_command_t down = tick(&session, unplugged, false, false, false);
    CHECK(!down.controller_on);
    CHECK(down.deadline_ms == unplugged + RADIO_INTERVAL_MS);
}

static void test_usb_buzzes_once(void)
{
    printf("a tethered session buzzes once for a new notification\n");
    radio_session_t session;
    radio_session_init(&session);

    tick(&session, 0, true, false, false);
    radio_session_on_notification_stored(&session);
    radio_session_on_notification_stored(&session);
    radio_command_t buzzed = tick(&session, 1000, true, true, true);
    CHECK(buzzed.buzz);
    CHECK(buzzed.controller_on);

    radio_session_on_notification_stored(&session);
    radio_command_t quiet = tick(&session, 2000, true, true, true);
    CHECK(!quiet.buzz);
    CHECK(quiet.controller_on);
}

static void test_ack_lets_the_quiet_clock_run(void)
{
    printf("acking the last dismiss lets the 3 s quiet clock run\n");
    radio_session_t session;
    radio_session_init(&session);
    tick(&session, RADIO_BOOT_DELAY_MS, false, false, false);
    tick(&session, RADIO_BOOT_DELAY_MS + RADIO_SESSION_CAP_MS, false, false, false);

    radio_session_dismiss(&session, 7);
    const uint32_t started = 60000;
    tick(&session, started, false, false, false);

    radio_command_t waiting = tick(&session, started + 1000, false, true, true);
    CHECK(waiting.controller_on);
    CHECK(waiting.deadline_ms == started + RADIO_SESSION_CAP_MS);

    radio_session_ack_dismiss(&session, 7);
    radio_command_t quiet = tick(&session, started + 1000, false, true, true);
    CHECK(quiet.controller_on);
    CHECK(quiet.deadline_ms == started + 1000 + RADIO_QUIET_MS);
}

static void test_buzz_ignored_while_idle(void)
{
    printf("a stored notification while the radio is off does not buzz\n");
    radio_session_t session;
    radio_session_init(&session);
    radio_session_on_notification_stored(&session);
    radio_command_t command = tick(&session, 0, false, false, false);
    CHECK(!command.buzz);
    CHECK(!command.controller_on);
}

int main(void)
{
    test_resting();
    test_boot_delay();
    test_cap_without_subscribe();
    test_quiet_after_subscribe();
    test_cap_beats_a_late_line();
    test_dismiss_starts_a_session_and_does_not_reset_the_cap();
    test_dismiss_queue();
    test_one_buzz_per_session();
    test_usb_holds_the_radio();
    test_usb_buzzes_once();
    test_ack_lets_the_quiet_clock_run();
    test_buzz_ignored_while_idle();

    printf("\n%d checks, %d failed\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
