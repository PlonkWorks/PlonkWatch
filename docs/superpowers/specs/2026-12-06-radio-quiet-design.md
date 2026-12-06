# Radio-quiet light sleep

Date: 2026-12-06. Status: approved by Aaron, 2026-12-06. The boot session is 5 seconds after boot (the plan's reading of "a few seconds").

## Intent

The watch lasts about 7 hours because Bluetooth stays connected. A Fitbit Versa lasts days. This design makes the steady state a watch with the radio off: the screen still wakes when you lift your arm, and the phone is checked on a schedule instead of continuously.

Aaron, 2026-12-06: five minutes between check-ins, including while he is looking at the watch. The radio comes up only for that check-in, or when he does something that needs the phone. He chose light sleep over deep sleep so a raise stays a raise.

## Goals

- Arm down and screen off, the ESP32-S3 is in automatic light sleep with the Bluetooth controller stopped.
- Every five minutes the watch becomes connectable, lets Gadgetbridge attach, takes whatever the phone has been holding, buzzes once if anything new arrived, sends anything the watch owes the phone, and shuts the radio off again.
- Lifting the arm, pressing PWR, or tapping (when those settings are on) turns the screen on and shows the time. None of those start a check-in.
- Dismiss is the user action that needs the radio. It removes the notification on the watch immediately, then brings the radio up to tell the phone.
- Screen-off cuts the panel's power rail (AXP2101 ALDO2). Screen-on brings that rail back and shows a live face.
- A wear on battery, measured with the existing `power` report, shows a clear drop from the 13.8 %/hour baseline (2026-11-14, Gadgetbridge "Request low power").

## Non-goals

- Deep sleep. A later wear can reopen it if light sleep is still too hungry. This design does not build it.
- A setting for the interval. Five minutes and a 30-second session cap are constants.
- Live phone calls, music, and find-my-phone. A Gadgetbridge `call` / `musicinfo` / `find` line is still ignored. A call that arrives as an ordinary notification waits for the next check-in.
- Retuning raise-to-wake's 10 ms IMU polling. That is follow-up work if a wear shows motion polling dominating once the radio is off.
- Staying connected and skipping Bluetooth events. That keeps the 40 MHz crystal powered, which is the seven-hour watch.

## Anti-goals

- A mode that looks quiet in the settings and still leaves the controller running.
- A check-in that turns the screen on. A buzz is the only sign something arrived. He chooses whether to look. (Locked 2026-11-13.)
- Losing a dismiss because the phone was not connected at the moment he tapped it.

## Constraints

- The watch is a BLE peripheral named `Espruino PlonkWatch`. Gadgetbridge connects to it. The watch cannot dial the phone. Gadgetbridge has no "connect every five minutes" switch, and with auto-reconnect on it keeps trying while the link is down. Radio off means the controller is stopped and the watch is not connectable. At a check-in it advertises and the phone's existing reconnect finds it.
- There is no 32.768 kHz crystal. A live Bluetooth connection keeps the main 40 MHz crystal powered in light sleep (`CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP`). Stopping the controller is what lets that crystal drop.
- Bonds stay in NVS. A check-in must not re-pair.
- Deep-sleep wake limits do not apply. Light sleep can still wake from PWR (GPIO10), IMU INT1 (GPIO21), and touch INT (GPIO38).
- ALDO2 feeds only the panel's `DSI_PWR_EN`. The panel's logic rails are on VCC3V3 and cannot be switched. ALDO2 off is untested. The panel needs a BSP re-init afterwards (`docs/hardware.md` section 4). Tap-to-wake has to survive ALDO2 off. If the bench shows touch died with the panel, do not ship a dead tap: leave ALDO2 on, send the panel to sleep-in (command 0x10) instead, and write what happened in `docs/hardware.md`.
- One shared I²C bus. ALDO2 writes take the same lock the rest of the board uses.
- Notifications and the outbound dismiss queue live in RAM. A reboot clears them. The phone still has them. That matches today.
- While a PC is attached over USB serial/JTAG, light sleep already stays off so logs and flashing work (`CONFIG_USJ_NO_AUTO_LS_ON_CONNECTION`). In that same condition Bluetooth stays up, as it does today, so a debug session is live. A charger that does not enumerate as a USB host does not count. The quiet schedule runs on battery and on a dumb charger.
- Aaron merges. The work lands on a feature branch and a PR to `develop`.

## Approaches

1. **Light sleep, controller stopped between sessions, ALDO2 off with the screen. Chosen.** Raise stays in RAM, tap-to-wake stays, the notification list stays. The radio schedule above is the whole product change.
2. **Deep sleep between sessions.** Rejected for this round. Longer life. A lift reboots the watch, tap-to-wake is impossible (touch INT is GPIO38), and the notification list has to be saved first.
3. **Stay linked and skip connection events.** Rejected. The crystal stays on. That is the current seven-hour watch.

## Behavior

```
screen off, radio off, light sleep
    │
    ├─ every 5 min after the last session ended ─▶ radio session (screen stays as it is)
    ├─ Dismiss ─▶ remember the id, radio session now
    ├─ raise / PWR / tap ─▶ screen on, time, radio stays off
    │
screen on
    │  timeout, or PWR on the watch face ─▶ go home, screen off, ALDO2 off
    └─ Dismiss still starts a radio session; looking around does not
```

A radio session:

1. Start NimBLE and advertise as `Espruino PlonkWatch`. Do not turn the screen on.
2. Wait until Gadgetbridge connects and subscribes to TX, or until 30 seconds from the start of the session.
3. Take the lines it sends (time sync and notifications, same path as today).
4. Send the queued dismisses, then the battery status.
5. End the session 3 seconds after the phone has subscribed, our outbound queue is empty, and no line has arrived. Any received line restarts that 3 seconds. The whole session still ends at 30 seconds even if lines are still arriving. Whatever did not arrive waits for the next session.
6. Disconnect, stop the controller, and restart the five-minute timer from this moment. A session that nobody joined also restarts the timer. It does not retry early.

The first session starts a few seconds after boot, so a watch whose clock was set before still gets a sync without staying linked. After that, only the five-minute timer and Dismiss start one.

If a Dismiss happens during a session, it goes out on that session. If a scheduled session and a Dismiss overlap, there is one session, not two.

One buzz per session that stored at least one new notification. Not one buzz per notification. The screen stays off unless it was already on.

The watch-face phone mark shows disconnected whenever the controller is stopped. That is the truth. It is not a bug.

## Screen and the other wake-ups

Screen off, in order: go home (already true), brightness 0, ALDO2 off, pause the watch-face 1 Hz timer. Screen on, in order: ALDO2 on, BSP re-init, brightness restored, paint the current time immediately, resume the 1 Hz timer.

The 1 Hz timer has to pause. Today it keeps firing while the screen is off, and each fire wakes the chip. The face does not need to repaint in the dark. On wake it paints the RTC time once, then ticks.

The battery poll stays at 5 seconds. It is a fuel-gauge read, and charging state should not wait five minutes. It is not a reason to bring the radio up. The phone hears the battery only inside a radio session.

Raise-to-wake is unchanged.

## What changes in the code

- `phone_link` grows a session: start controller, advertise, exchange, stop controller. `phone_link_start()` at boot arms the scheduler. It does not leave the controller running.
- Dismisses that do not get a successful `ble_nus_send` sit in a small RAM queue and are sent on the next session. Today's "if the phone is gone, the dismiss is lost" path goes away.
- `screen` gains ALDO2 off/on around the brightness change, with the sleep-in fallback above.
- The watch face pauses its tick on `SCREEN_OFF` and paints immediately on `SCREEN_ON`.
- Host tests cover the session rules (when a session starts, the 30-second cap, the 3-second quiet, the five-minute restart, the dismiss queue, one buzz per session). The radio and the panel stay on the device.
- `docs/architecture.md` section 6 is updated to this model when the code lands. `docs/hardware.md` is updated with whatever ALDO2 actually did on the bench.

## Left to the builder

- NimBLE stop/start sequencing, including not deadlocking the host task, and keeping bonds.
- How ALDO2 is toggled on the AXP2101, and the exact BSP re-init call.
- The bench check that decides ALDO2-off versus sleep-in. Ship the one that still raises, taps, and comes back bright.
- The wear: flash it, Aaron wears it, the `power` report is the evidence.

## My calls (Aaron can reject these)

- 30-second session cap, 3 seconds of quiet once the phone is listening and our queue is empty, five minutes measured from the end of the session.
- One session a few seconds after boot, then the schedule.
- One buzz per session, not per message.
- Dismiss queue is RAM-only.
- USB serial/JTAG attached keeps Bluetooth up. A dumb charger does not.
- Battery poll stays at 5 seconds.
- No new settings row.
