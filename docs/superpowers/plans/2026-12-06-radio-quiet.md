# Radio-quiet light sleep Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The watch light-sleeps with Bluetooth stopped, checks Gadgetbridge for 30 seconds every 5 minutes, and brings the radio up early only to deliver a dismiss.

**Architecture:** A pure C session machine decides when the controller should be up. `phone_link` is the only thing that starts and stops NimBLE from that decision. The screen cuts AXP2101 ALDO2 when it turns off, and the watch face stops its 1 Hz timer while the screen is dark.

**Tech Stack:** ESP-IDF v6.0.2, C, LVGL 9, NimBLE, host tests via `make -C test/host`.

**Spec:** `docs/superpowers/specs/2026-12-06-radio-quiet-design.md`

## Global Constraints

- Check-in interval is 5 minutes, measured from the moment a session ends.
- A session lasts at most 30 seconds from the moment it starts.
- Once Gadgetbridge has subscribed to TX and the dismiss queue is empty, 3 seconds with no received line ends the session early.
- The first session starts 5 seconds after boot. After that, only the interval and a dismiss start one.
- Advertise as `Espruino PlonkWatch`. Do not erase bonds.
- One buzz per session that stored at least one new notification. The screen does not come on for it.
- Raise, PWR, and tap do not start a session.
- Dismisses that `ble_nus_send` did not succeed stay in a RAM queue of 20. No NVS.
- While `usb_serial_jtag_is_connected()` is true, the controller stays up and the cap does not stop it. When that becomes false, the controller stops and the 5-minute wait starts.
- Battery poll stays at 5 seconds. No new settings row.
- Light sleep, not deep sleep. Do not retune raise-to-wake.
- Branch `feat/radio-quiet` off `develop`. PR to `develop`. Aaron merges.
- Work on that branch. Do not commit on `develop`.

## Review Focus

These need the watch and the phone. Host tests cannot see them.

- Gadgetbridge finds the watch within the 30-second window after four minutes of the controller being off, and queued notifications arrive. Task 2's wear step.
- A second session does not ask to pair again. Task 2's wear step.
- The watch face's 1 Hz timer does not keep waking the chip while the screen is off. Task 3's `power` report step.
- ALDO2 off, then on, still raises, still taps when Tap to wake is on, and comes back at the on brightness. Task 4's bench step. If tap or the picture dies, that same task ships sleep-in instead and writes the result in `docs/hardware.md`.
- A dismiss whose send fails is still on the phone after the next check-in. Task 2 acks the id only after `ble_nus_send` returns `ESP_OK`; the wear step dismisses one with the phone's Bluetooth briefly off.

## File structure

- Create `components/phone_link/radio_session.h` and `radio_session.c`. Pure policy. No ESP-IDF, no NimBLE.
- Create `test/host/test_radio_session.c`. Add it to `test/host/Makefile`.
- Modify `components/phone_link/phone_link.c` and `include/phone_link.h`. Own the controller from the machine.
- Modify `components/phone_link/CMakeLists.txt` to compile `radio_session.c`.
- Modify `apps/watchface/watchface_app.c`. Pause the 1 Hz timer on `SCREEN_OFF`.
- Modify `components/board/axp2101.c` and `include/axp2101.h`. One new write: ALDO2 enable.
- Modify `components/power/screen.c`. Panel power around brightness.
- Modify `docs/architecture.md` section 6 and `docs/hardware.md` section 4 when the bench result is known.

---

### Task 1: Session machine

**Files:**
- Create: `components/phone_link/radio_session.h`
- Create: `components/phone_link/radio_session.c`
- Create: `test/host/test_radio_session.c`
- Modify: `test/host/Makefile`
- Modify: `components/phone_link/CMakeLists.txt` (add `radio_session.c` to `SRCS`)

**Interfaces:**
- Consumes: nothing
- Produces:

```c
#define RADIO_BOOT_DELAY_MS    5000u
#define RADIO_INTERVAL_MS      (5u * 60u * 1000u)
#define RADIO_SESSION_CAP_MS   30000u
#define RADIO_QUIET_MS         3000u
#define RADIO_DISMISS_CAPACITY 20

typedef struct radio_session radio_session_t;

typedef struct {
    uint32_t now_ms;
    bool usb_debug;
    bool connected;
    bool tx_subscribed;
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
```

`radio_session_t` is a complete type in the header so tests can put it on the stack. Elapsed time uses unsigned subtraction.

- [ ] **Step 1: Write the failing test**

`test/host/test_radio_session.c`, same `CHECK` style as `test/host/check.h`. Cover all of these with one function each:

- Before 5000 ms, `controller_on` is false and `deadline_ms` is 5000. At 5000, `controller_on` is true.
- Connected but not subscribed at start+4000: still on. At start+30000: off, and the next deadline is now+`RADIO_INTERVAL_MS`.
- Subscribed at t=10000 with an empty queue: deadline is 13000. A line at 12900 moves the deadline to 15900. At 15900 the controller goes off.
- At start+30000 the controller goes off even if a line arrived at start+29900.
- `radio_session_dismiss` at 60000 while the controller is off turns it on at that tick. A second dismiss during that session does not move the cap (it still ends at 60000+30000).
- Dismiss ids peek in FIFO order. Ack of the front reveals the next. The same id twice occupies one slot. The 21st distinct id drops the oldest; the newest peeks after the older 19 are acked.
- `on_notification_stored` three times, then one tick: `buzz` is true. The next tick: `buzz` is false.
- `usb_debug` true from boot: `controller_on` stays true past 30000 and `deadline_ms` is `UINT32_MAX`. When `usb_debug` becomes false, `controller_on` is false and the deadline is now+`RADIO_INTERVAL_MS`.
- `on_notification_stored` while the controller is off does not buzz.

- [ ] **Step 2: Run the test to verify it fails**

Run: `make -C test/host`
Expected: compile fails because `radio_session.h` does not exist yet.

- [ ] **Step 3: Implement the machine**

Rules the tests do not already spell out:

- Quiet time is armed only while `tx_subscribed` is true. A line before that does not end the session.
- The quiet clock starts when `tx_subscribed` becomes true, and `radio_session_on_line` restarts it.
- `controller_on` is true for the whole session and whenever `usb_debug` is true.
- A dismiss while a session is running enqueues only. A dismiss while idle starts a session at `now_ms`.
- Ack of an id that is not queued does nothing.
- `buzz` is latched by the first `on_notification_stored` of a session and delivered on the next tick, then cleared.

- [ ] **Step 4: Run the test to verify it passes**

Run: `make -C test/host`
Expected: exit 0, including the existing phone-link, notification, and raise tests.

- [ ] **Step 5: Commit**

```bash
git add components/phone_link/radio_session.h components/phone_link/radio_session.c \
        components/phone_link/CMakeLists.txt test/host/test_radio_session.c test/host/Makefile \
        docs/superpowers/specs/2026-12-06-radio-quiet-design.md \
        docs/superpowers/plans/2026-12-06-radio-quiet.md
git commit -m "feat: decide when the phone radio is on"
```

---

### Task 2: phone_link runs the machine

**Files:**
- Modify: `components/phone_link/phone_link.c`
- Modify: `components/phone_link/include/phone_link.h`
- Modify: `components/notifications/notifications.c`
- Modify: `components/notifications/include/notifications.h`

**Interfaces:**
- Consumes: Task 1's `radio_session_*`. Existing `ble_nus_start`, `ble_nus_send`, `ble_nus_is_connected`.
- Produces: `phone_link_start()` arms the scheduler and does not leave the controller running. No new public function. Dismiss behavior stays on the existing `WATCH_EVENT_NOTIFICATION_REMOVED` path.

- [ ] **Step 1: Confirm the policy tests still describe the driver**

No new host test. The driver is ESP-IDF. Re-read Task 1's interface and keep these rules in `phone_link.c`:

- An `esp_timer` calls `radio_session_tick` and then starts or stops NimBLE so `controller_on` matches. Stopping uses `nimble_port_stop` from a task that is not the host task, then deinit. Bonds stay in NVS.
- Do not subscribe to `SCREEN_ON`, `WRIST_RAISED`, or the PWR button.
- On a watch-dismissed notification, `radio_session_dismiss` then tick. Peek, `ble_nus_send`, and `radio_session_ack_dismiss` only after `ESP_OK`.
- `notifications_add` returns `bool`: true only when the id was not already stored. It no longer calls `motor_buzz`. The header comment that says it buzzes has to say the phone link buzzes.
- Call `radio_session_on_line` for every assembled line. Call `radio_session_on_notification_stored` only when `notifications_add` returned true. If `command.buzz` is true, `motor_buzz(2, 200, 150)`, the pulse the notifications service used. An update of an id that was already stored does not buzz. USB-debug sessions use this same latch.
- When TX becomes subscribed, send the dismiss queue, then one battery status. A failed battery send does not stay queued.
- `usb_debug` is `usb_serial_jtag_is_connected()`.
- `phone_link_is_connected()` stays false while the controller is stopped.

- [ ] **Step 2: Implement that driver**

Add `ble_nus` stop if the current start API has no stop. Keep the device name and the existing GATT setup.

- [ ] **Step 3: Build**

Run: `. $HOME/.espressif/v6.0.2/esp-idf/export.sh && idf.py build`
Expected: build finishes with no errors.

- [ ] **Step 4: Check the screen does not start the radio**

Run: `rg "SCREEN_ON|WRIST_RAISED|screen_wake" components/phone_link`
Expected: no matches.

- [ ] **Step 5: Commit**

```bash
git add components/phone_link
git commit -m "feat: bring the phone radio up only for a check-in or a dismiss"
```

Wear, when Aaron has the watch and the phone: flash, leave it idle past one check-in, confirm a notification that arrived while it was quiet shows up and buzzes once, confirm a second check-in does not re-pair, and confirm a dismiss with the phone's Bluetooth off clears on the watch and clears on the phone after Bluetooth is back. The `power` report's %/hour is the number to put next to the old 13.8.

---

### Task 3: Dark watch face

**Files:**
- Modify: `apps/watchface/watchface_app.c`

**Interfaces:**
- Consumes: `WATCH_EVENT_SCREEN_OFF` and `WATCH_EVENT_SCREEN_ON` from `watch_events.h`.
- Produces: nothing other tasks call.

- [ ] **Step 1: Implement the pause**

`screen_sleep` already goes home before it posts `SCREEN_OFF`, so the watch face exists when the event arrives. Subscribe to both events. On `SCREEN_OFF`, `lv_timer_pause` the 1 Hz timer. On `SCREEN_ON`, clear the cached time string, run the tick once, and `lv_timer_resume`. Unsubscribe in `watchface_close`.

- [ ] **Step 2: Build**

Run: `. $HOME/.espressif/v6.0.2/esp-idf/export.sh && idf.py build`
Expected: build finishes with no errors.

- [ ] **Step 3: Commit**

```bash
git add apps/watchface/watchface_app.c
git commit -m "feat: stop the watch face tick while the screen is off"
```

On the watch, screen off for a minute, then the `power` console command. The new wake-ups should not be a stream of 1-second sleeps from the face.

---

### Task 4: Panel rail

**Files:**
- Modify: `components/board/include/axp2101.h`
- Modify: `components/board/axp2101.c`
- Modify: `components/power/screen.c`
- Modify: `components/power/include/screen.h`
- Modify: `docs/hardware.md`
- Modify: `docs/architecture.md`

**Interfaces:**
- Consumes: the existing AXP2101 I²C device inside `axp2101.c`.
- Produces:

```c
// Enable or disable ALDO2 only. Read-modify-write. Read it back.
// Does not change any other rail or the charge settings.
esp_err_t axp2101_set_aldo2(bool on);
```

- [ ] **Step 1: Add `axp2101_set_aldo2`**

The datasheet section numbers already cited in `axp2101.h` name the LDO enable register. Change only the ALDO2 bit. Log the read-back. This is an intentional third write; the header's "two writes" comment has to say so.

- [ ] **Step 2: Use it from the screen**

A file-scope `bool s_panel_rail_off`, default true.

Screen off, after brightness 0: if `s_panel_rail_off`, call `axp2101_set_aldo2(false)`.
Screen on, before brightness: if the rail was turned off, `axp2101_set_aldo2(true)`, then re-init the panel through the BSP the project already uses, then set brightness.

If the bench in Step 4 fails, set `s_panel_rail_off` to false and on screen off send the panel sleep-in (0x10) instead of cutting ALDO2. On screen on, sleep-out and brightness. Leave the failed ALDO2 attempt written in `docs/hardware.md`.

- [ ] **Step 3: Build**

Run: `. $HOME/.espressif/v6.0.2/esp-idf/export.sh && idf.py build`
Expected: build finishes with no errors.

- [ ] **Step 4: Bench**

Flash. Screen off, then raise. The face is bright, right way up, and a tap still wakes when Tap to wake is on. If it does not, apply the sleep-in fallback in this same task and try again.

- [ ] **Step 5: Write down what the panel actually did**

`docs/hardware.md` section 4: ALDO2 off worked, or it did not and sleep-in is what shipped.
`docs/architecture.md` section 6: replace the "brightness 0, Bluetooth stays connected" description with this spec's model. Keep the measured 7-hour row. Add that the radio-quiet wear result is not in yet.

- [ ] **Step 6: Commit**

```bash
git add components/board/axp2101.c components/board/include/axp2101.h \
        components/power/screen.c components/power/include/screen.h \
        docs/hardware.md docs/architecture.md
git commit -m "feat: power the panel down with the screen"
```

---

### Task 5: Host tests and the branch

- [ ] **Step 1: Run the host tests**

Run: `make -C test/host`
Expected: exit 0.

- [ ] **Step 2: Push and open the PR**

```bash
git push -u origin feat/radio-quiet
```

PR into `develop`. Summary from the commits. Note that the wear numbers are still Aaron's to take. Do not merge.
