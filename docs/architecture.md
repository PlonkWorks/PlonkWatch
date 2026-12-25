# PlonkWatch Architecture

How the firmware is put together, and the rules that keep it easy to extend. For the
hardware itself (pins, chips, sleep/wake limits), see [hardware.md](hardware.md).

- **Status:** agreed design (2026-11-13). Phase 1 is in progress, so most of the layout below
  doesn't exist in code yet. Today the repo holds only the bring-up firmware in `main/`.
- **Tracking:** GitHub `PlonkWorks/PlonkWatch`. Project Index #1, epics #2–#9.
  The project moved from Forgejo on 2026-12-09 and only the open issues came along,
  under new numbers. **An issue or PR number in code and docs written before that
  day is a Forgejo number:**

  | Forgejo | GitHub | What |
  |---|---|---|
  | #1 | #1 | Project Index |
  | #3 … #10 | #2 … #9 | The epics, in the same order (power epic #5 is now #4, phone link #7 is #6, notifications #8 is #7) |
  | #16 | #10 | Vibration motor driver |
  | #24 | #11 | Sub-second accurate RTC set |
  | #36 | #12 | Raise right after a notification buzz |
  | #43 | #13 | Battery life: where the 55 mA goes |
  | anything else | (not moved) | Closed work: its history stays on Forgejo |
- **Releases:** signed and published by PlonkFlash at <https://flash.plonklab.com/p/plonkwatch>
  (README, "Releasing"). `partitions.csv` keeps everything the watch saves behind the app,
  because a flash from the site overwrites everything from 0x0 to the end of the app.

---

## 1. What PlonkWatch is

A daily-wear smartwatch. It:

- shows the time on an AMOLED watch face when you raise your wrist;
- stays connected to **Gadgetbridge** on an Android phone, which keeps the clock and timezone synced;
- shows the phone's notifications, and lets you dismiss them in either direction;
- is built so that **each new feature is one new folder**.

| v1.0 goals | Not in v1 |
|---|---|
| Accurate, phone-synced, timezone-aware time | iPhone (ANCS) support |
| Android notifications: app, title, body; two-way dismiss | Apps installed at runtime / scripting |
| Instant raise-to-wake, plus the PWR button | Wi-Fi features, OTA updates |
| At least 24 h of normal wear *(proposed; set properly after Phase 1 measurements)* | Health/fitness, voice, audio playback |
| New app = new folder + one line in the app list | A custom case (the watch ships with one) |

---

## 2. Decisions

| Decision | Choice | Why |
|---|---|---|
| Framework | **ESP-IDF v6.0.2**, C | Full control of sleep and power, which a watch lives or dies by. Waveshare supports 6.0.2. |
| UI | **LVGL 9.5.0** | Matches Waveshare's BSP and examples. Never mix in LVGL 8. |
| Board layer | **Waveshare BSP** `waveshare/esp32_s3_touch_amoled_2_06` ^2.0.0 | Covers display, touch, I²C, SD and audio. Shares its I²C bus via `bsp_i2c_get_handle()`. |
| Phone link | **Gadgetbridge**, speaking the **Bangle.js protocol** | Open source (AGPL), F-Droid, no cloud. Officially supports any device that speaks this protocol. Gives notifications with IDs, two-way dismiss, time + timezone, and later music, weather, find-phone and alarms. |
| Extensibility | **Built-in app modules** | Simple, fast and readable. Runtime-loadable apps would need an interpreter, costing RAM, battery and complexity. |
| Watch faces | **Data files** drawn by one engine (`components/face_engine`, [making-a-face.md](making-a-face.md)) | Aaron, 2026-12-09: a face should be something you make and change without writing firmware. A face is a JSON list of elements, not code, so it needs no interpreter. The same engine is compiled on the PC (`tools/face_preview`) to draw a face before it is ever flashed. |
| Screen | **Raise-to-wake**, fully off otherwise | The 400 mAh battery lasts about 1 h with the screen at full brightness. |
| Alerts | **Buzz only; the screen stays off.** Raise your wrist or press PWR to see what came in. | Your choice whether to look (Aaron, 2026-11-13), and lighting the AMOLED is the expensive part. The motor is on GPIO18; it's not in Waveshare's docs and was found and verified 2026-11-13. A speaker beep stays available as an option. |
| Charging | Limit charge current to **400 mA** (~1C) | The chip shipped at 1100 mA, too hard on a ~400 mAh LiPo. Matches Waveshare's own firmware. See hardware.md section 5. |

Rejected phone-link options:

- **Chronos:** a closed-source app with ads and Firebase analytics. Its notifications have no IDs and can't be dismissed.
- **Our own Android app:** too much ongoing work against Android's background limits.

---

## 3. Layers

```
 ┌─────────── apps/  (one folder per app; add freely) ───────────┐
 │  watchface    notifications    settings    (future apps...)   │
 └───────▲───────────────────────────────────────▲───────────────┘
         │ app manager API                       │ events (esp_event)
 ┌───────┴───────────────────────────────────────┴───────────────┐
 │ components/                                                   │
 │   watch_core     app manager, navigation, event IDs, theme    │
 │   power          screen state machine, sleep, battery         │
 │   timekeeping    system clock <-> PCF85063, timezone          │
 │   settings       your preferences, saved in NVS               │
 │   phone_link     NimBLE NUS + Gadgetbridge (Bangle.js) protocol│
 │   notifications  notification store + alerts                  │
 │   board          AXP2101, QMI8658, PCF85063, motor drivers    │
 └───────▲───────────────────────────────────────────────────────┘
         │
 ┌───────┴──── Waveshare BSP (display, touch, I²C, SD, audio) ───┐
 └───────────────────────────────────────────────────────────────┘
```

**Layout** (the parts marked *planned* don't exist yet):

| Folder | Holds |
|---|---|
| `main/` | The boot sequence, plus the developer console and some temporary bring-up services (battery poller, PWR button, motion cycle) until they move into `components/power` (epic #5) |
| `components/<service>/` | One ESP-IDF component per service. Each has a small public header and private internals. Today: `board` (chip drivers + motor), `timekeeping`, `watch_core` (the app framework + theme), `settings`, `phone_link`, `notifications`, `power` (screen on/off; sleep modes and the battery service move here later). |
| `apps/` | **All apps, as one component**: `apps/<app>/` per app, plus `app_list.c` (the list) and `CMakeLists.txt`. Today: `watchface`, `notifications`, `settings`, `system_info`. |
| `test/host/` | Unit tests for the pure-logic code, run on the PC: `make -C test/host` |
| `tools/` | PC-side developer tools (e.g. `set_watch_time.py`, which sets the clock over USB) |
| `docs/` | This file, `hardware.md`, and `adding-an-app.md` |

**Dependencies only point downward.** Apps use services; services use the board layer; nothing
below knows about anything above.

---

## 4. Design rules

### Rule 1: apps talk through events and small service APIs
Apps never talk to each other, to BLE, or to the hardware directly.

- **Incoming:** apps receive events.
- **Outgoing:** apps act by calling a service, e.g. `notifications_dismiss(id)`.

That's what lets us swap the phone protocol, or add iPhone support later, by touching only
`components/phone_link/`.

**System events** (one `esp_event` base; IDs defined in `watch_core`):

| Event | Posted by | Means |
|---|---|---|
| `NOTIFICATION_ADDED` / `NOTIFICATION_REMOVED` | notifications | The store changed (from the phone or the watch) |
| `TIME_SYNCED` | timekeeping | The phone set the clock and/or timezone |
| `PHONE_CONNECTED` / `PHONE_DISCONNECTED` | phone_link | BLE link state changed |
| `BATTERY_CHANGED` | power | New battery %, voltage or charging state |
| `SCREEN_ON` / `SCREEN_OFF` | power | Apps should pause or resume animations |
| `WRIST_RAISED` | power | The IMU saw a raise gesture |
| `PWR_BUTTON_PRESSED` | bring-up: `main.c` | A short press of PWR. `power/screen.c` owns it: wake, screen off, or home. |

Defined in `components/watch_core/include/watch_events.h`. `BATTERY_CHANGED` carries a
`watch_battery_t`, and the bus remembers the last one (`watch_events_last_battery()`), so a
newly opened app can show the battery straight away. The notification events carry a
`watch_notification_event_t` (the ID, and whether you dismissed it on the watch); the text
itself comes from `notifications_get()`.

### Rule 2: one app interface
Every app provides one of these:

```c
// One per app, in apps/<name>/<name>_app.c (see watch_app.h)
typedef struct {
    const char *name;                  // shown in the launcher
    const char *icon;                  // an LV_SYMBOL_* glyph (image icons can come later)
    void (*on_boot)(void);             // once, at boot: subscribe to events (rule 4 says why here)
    void (*on_open)(lv_obj_t *screen); // build the UI onto this fresh screen
    void (*on_close)(void);            // stop timers, forget widgets
} watch_app_t;
```

Step-by-step guide with a template: [adding-an-app.md](adding-an-app.md).

### Rule 3: the app list is explicit
`apps/app_list.c` is a plain array of `watch_app_t` pointers. Adding an app means: its `.c` file
in `apps/CMakeLists.txt`, plus two lines in `app_list.c` (declare it, list it).

There's no linker-section or constructor magic: an obvious list beats a clever one, and the
order of the array is the order in the launcher.

### Rule 4: LVGL only under the display lock
Only touch LVGL while holding the display lock. Apps use `watch_ui_lock()` /
`watch_ui_unlock()` (`watch_core`, a thin wrapper over the BSP's lock), so they don't depend
on the BSP directly.

- BLE and sensor tasks **never** call LVGL. They post events.
- App code in the LVGL task (`on_open`, `on_close`, `lv_timer` and widget callbacks) already
  holds the lock.
- Event-bus handlers take the lock, **check their widgets still exist** (the app may be
  closed), update, and release.
- **Never subscribe or unsubscribe while holding the lock.** Both wait for the event handler
  that is running now, and handlers wait for the lock, so the two can wait for each other
  forever: touch, screen and PWR all stop (#27). Apps subscribe once, in `on_boot`, which
  runs without the lock. Posting an event is safe anywhere.
- The lock is recursive (`esp_lvgl_port` uses a recursive mutex, verified), so nested
  locking is safe.

### Rule 5: one I²C bus, owned by the BSP
Every chip driver attaches to `bsp_i2c_get_handle()`. Never create a second bus on GPIO14/15.

Single transfers are thread-safe through the IDF driver. **Multi-step sequences**, such as a
read-modify-write of a register, are guarded by a mutex inside *that chip's* driver (for
example, our AXP2101 driver). The IDF driver only locks single transfers.

### Rule 6: readable over clever
Clear names, comments that explain *why*, and no magic numbers. A pure-logic module (a parser,
a store) gets host-side unit tests.

### Rule 7: colors, fonts and shapes come from the theme, by role
The look is the **PlonkWorks design system** (Aaron, 2026-12-09: the watch moved from the
PlonkLab neon look to PlonkWorks): midcentury modern, flat color, square ruled frames, no
shadows or glows, in the system's dark "Shop" theme. It is implemented in
`components/watch_core/theme.c`, the **only** code with color values in it.
- Ask for a **role**, never a color: `theme_text_role(label, THEME_ROLE_BRAND)`. Copper =
  brand and action (titles, the thing a tap changes, "new", a switch that is on), turquoise =
  live values and "all good", mustard = a shape fill and never text, amber/red = warning/error
  and always next to a word, muted = hints.
- Style through the **shared styles** (`theme_style_screen/tile/card/wash`,
  `theme_skin_switch`), so the look changes in one place.
- **Frames** (`theme_style_tile`: square, a 2 px rule) for the few things you tap; **cards**
  (a hairline edge) for rows in a list. Boxes are square: roundness belongs to shapes.
- **Type:** Jost for words, IBM Plex Mono for values (`THEME_FONT_VALUE`): a time, a
  percentage, a version. Both are drawn from the TrueType files in `assets/fonts/`.
- **Watch faces are the exception.** A face file (`faces/*.json`) carries its own palette, so a
  face can be anything its author likes. Everything else follows the rule.
- **One watch-specific change:** the background is **true black** `#000000`, not the system's
  ground `#17140f`. AMOLED black pixels are off: no power, and the screen edge disappears into
  the bezel (Aaron, 2026-11-13: "I can barely tell a difference and it saves on battery").
- **Look before you flash:** `tools/face_preview --ui launcher|kit` draws the real theme on the PC.

---

## 5. Navigation

```
                 ┌──────────────────┐
                 │  notifications   │
                 └────────▲─────────┘
                          │ swipe up
 ┌──────────────┐  swipe  ┌┴─────────────────┐
 │ app launcher │ ◀────── │   WATCH FACE     │ ◀── PWR press or edge swipe
 └──────────────┘  left   │     (home)       │     from anywhere
                          └──────────────────┘
```

---

## 6. Power & sleep model

- **Screen** (`components/power/screen.c`, done 2026-11-13):
  ```
  on  ──(no touch for "Screen timeout": 5/10/15/30/60 s, default 15)──▶ go home, then off
  off ──(PWR; a wrist raise if "Raise to wake" is on; a tap if "Tap to wake" is on)──▶ on, showing the time
  ```
  - **PWR while on:** on the watch face → screen off; anywhere else → home.
  - **"Off"** sets panel brightness to 0, turns its display off (0x28), sends it to sleep (0x10), waits 120 ms, puts it
    in deep standby (0x4F), then cuts AXP2101 ALDO2 (the panel's `DSI_PWR_EN`): the datasheet's
    power-off order, and the controller (still on VCC3V3) drops to ~3 µA (2026-12-07).
    **"On"** turns that rail back on, resets and re-inits the panel through the BSP (the reset
    is what leaves deep standby) with its display still OFF, redraws the WHOLE screen into it
    with `lv_refr_now`, then sets the brightness and turns the display on (0x29,
    `bsp_display_show`). The panel's frame memory is garbage after deep standby, and LVGL only
    redraws what changed: without the full redraw, green bars stayed wherever nothing updated
    (2026-12-07). The bars kept coming back because the full redraw itself FAILED: the draw
    buffer was in PSRAM and the SPI driver couldn't get an 82 KB internal bounce buffer
    (hardware.md, "Draw buffer"); fixed 2026-12-08 with a 24-line DMA buffer. That DMA buffer
    then exposed a second bug: the BSP registered the display as an RGB panel, whose flush path
    frees the draw buffer before the QSPI DMA has sent it, so LVGL overwrote it mid-transfer and
    every frame grew black horizontal bands (2026-12-09). Fixed by registering it as a SPI panel
    (`lvgl_port_add_disp`), which frees the buffer on `on_color_trans_done`; BSP patch
    `bsp-panel-qspi-flush.patch` (hardware.md, "Register the display as a SPI panel").
    BSP patch `bsp-panel-dark-wake.patch` takes display-on and full brightness out of the init
    table, which lit the garbage at full brightness before anything was drawn.
    A PWR press or wrist raise runs this wake in the event-loop task (`sys_evt`), and the
    whole-screen redraw needs about 3.6 KB of stack: on the default 2304 bytes it overflowed, so
    every button or raise wake crashed and rebooted, which looked like a white flash on wake
    (2026-12-09). Tap wakes run in the LVGL task and were fine. Fixed with
    `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=8192` (sdkconfig.defaults). Any event handler that
    draws under the display lock runs on that stack. The dev console's
    `wakelab` runs the wake step by step, buzzing each step's number, to see which step shows what.
    **Boot** also turns ALDO2 on, before the display starts: an ESP32 reset (crash, watchdog,
    reflash) does not reset the AXP2101, so a reset while the screen was off would otherwise
    boot to a black screen.
    LVGL keeps running either way. The watch face's 1 Hz timer pauses on `SCREEN_OFF` and
    paints once on `SCREEN_ON`, so a dark face does not wake the chip every second.
    **Glass check (Aaron, 2026-12-06, firmware `3448991`):** the face came back bright and
    the right way up, and a raise after the screen went dark still wakes it. `s_panel_rail_off`
    stays true. The sleep-in fallback in `screen.c` was not needed (`docs/hardware.md`
    section 4). How much current that rail saves is not measured yet. Brightness 0 alone was
    verified totally dark on the CO5300 (2026-11-13).
  - **Glance** (2026-12-07): a screen turned on by a raise goes off after **5 s** (or the
    Screen timeout setting, if shorter), or as soon as the arm goes **down** again: after a
    movement, raise.c streams for up to 1.5 s and `lower_detector` (raise_detector.h) looks
    for x ≤ 100 mg for 3 samples in a row. A touch or a PWR press ends the glance, and the
    normal timeout applies. Tested on the recording: all 8 recorded raises were followed by a
    detected lowering (`test/host/test_raise.c`).
  - **Wake shield:** while off, an invisible object on LVGL's top layer covers the screen, so
    the waking tap (or a sleeve brush) can't press anything underneath. Verified: a wake tap
    has no other effect.
  - Posts `SCREEN_ON` / `SCREEN_OFF`.
- **Notifications buzz; they don't light the screen** (Aaron, 2026-11-13). You choose
  whether to look. *Proposed:* a raise within about 10 s of a buzz opens that notification
  instead of the watch face.
- **Raise-to-wake** (`components/power/raise.c` + `raise_detector.c`, done 2026-11-13) runs in
  two steps, because the IMU publishes no data while it watches for motion (hardware.md
  section 5):
  ```
  IMU in wake-on-motion (lowest power, no data)
     │  movement > 100 mg → INT1 → GPIO21
     │  (ignored if the screen is already on, or "Raise to wake" is off)
     ▼
  stream at 21 Hz for up to 1.5 s, feeding each sample to raise_detector
     │  a raise → WRIST_RAISED → screen.c turns the screen on
     ▼
  back to wake-on-motion
  ```
  - **The rule** (milli-g, axes in hardware.md section 5): the arm was **down** (x ≤ 100)
    within the last 2 s, then held in the **looking pose** for 4 samples in a row (≈ 190 ms):
    x ≥ 400 (hand above the elbow), z ≤ −200 (face toward your eyes), |y| ≤ 400 (not rolled
    sideways). After a raise it waits 1.5 s before reporting another.
  - **Where the numbers came from:** a recording of Aaron's **left** wrist (raises, lazy tilts,
    typing, reaching, arm to the side, resting), replayed in `test/host/test_raise.c`. Every
    raise is caught and nothing else wakes it. Raises peaked at x = +500…+870; nothing else
    went above +300.
  - **Verified on the wrist** (2026-11-13, an untethered grocery trip): raises woke it; typing,
    walking and reaching left it dark.
  - **Known limits:** a lazy tilt with the arm already on the desk doesn't wake it (it looks
    like typing; tap to wake covers it). It's tuned for the left wrist only.
  - The 100 mg threshold sits above the motor's own 10–53 mg shake, so a buzz can't start it.
- **Normal idle = automatic light sleep.** ESP-IDF power management puts the chip into light
  sleep whenever every task is waiting, and scales the CPU between 40 and 240 MHz
  (`components/power/light_sleep.c`, 2026-11-13). From 2026-12-06 the Bluetooth controller is
  stopped between phone check-ins (below). The 2026-11-14 numbers are the connected baseline.

  | State | CPU | Light sleep | Who decides |
  |---|---|---|---|
  | Screen on | 240 MHz while LVGL draws or handles a touch, then 40 MHz after 300 ms idle | never | `screen.c`: a no-sleep lock while on, a full-speed lock only while busy (2026-12-07) |
  | Screen off | 40 MHz when awake | between events | ESP-IDF |
  | USB to a PC | as above | never | `CONFIG_USJ_NO_AUTO_LS_ON_CONNECTION`: logs and flashing keep working |

  - **What wakes it while the screen is off:** the battery poll (60 s; 5 s while the screen
    is on), a phone check-in when
    one is due, and three **level-triggered** wake pins: PWR (GPIO10, `pwr_button.c`), IMU
    INT1 (GPIO21, `raise.c`) and touch INT (GPIO38, `screen.c`, only with Tap to wake on).
    The watch face's 1 Hz timer is paused while the screen is off, so it is not a wake source
    in the dark. Light sleep can only wake on a level, never an edge, so each pin's interrupt
    masks itself and its task unmasks it after handling (`light_sleep.h`).
  - **LVGL reads its clock from esp_timer** instead of being ticked by esp_lvgl_port's 5 ms
    timer, which would wake the chip 200 times a second. LVGL then only wakes for its own
    timers, and its clock never stops, so the face is current on wake. Only the home app is
    open while the screen is off (sleep goes home first), so its timers are the ones that
    cost battery: keep them slow.
  - **Bluetooth sleep clock = the main 40 MHz crystal**, kept powered in light sleep: there's
    no 32.768 kHz crystal, and ESP-IDF warns the 136 kHz RC is too inaccurate for a connection.
  - **Pins in light sleep:** ESP-IDF disconnects every pin except the wake pins (forced on for
    the S3: a static pulse on a floating input can reset the chip). The display's reset
    (GPIO8), the touch reset (GPIO9) and the display's chip-select (GPIO12) are exempted, so
    they keep driving.
  - **IMU INT1 must not stay high:** reading STATUS1 doesn't always reset it on our chip
    (hardware.md, "Motion sensor"), and a high wake pin means no sleep. So after each event
    `raise.c` checks the pin, and re-arms wake-on-motion if it's still high.
  - **Measuring it:** `python tools/power_report.py` (the `power` console command) prints:
    - the latest run on battery (time, % and mV at each end, % per hour);
    - ESP-IDF's table of time per power mode and per power lock since boot
      (`CONFIG_PM_PROFILING`);
    - CPU per task since boot (FreeRTOS run-time stats), to see which task keeps a core busy;
    - **light-sleep wake-ups** since boot, by cause and by how long the chip had slept first
      (`CONFIG_PM_LIGHT_SLEEP_CALLBACKS`). The sleep length says who it was: 5–20 ms =
      raise-to-wake's 10 ms polling, ~1 s = the watch face's tick or Bluetooth. ⚠ On the S3,
      **Bluetooth's wake-ups are counted as "timer"**: its own row stayed at 0 over 540,000
      wake-ups with the phone connected;
    - interrupts per wake pin since boot. Interrupt time doesn't show up in the task table
      (it's billed to whatever task was interrupted), so an interrupt storm is only visible here;
    - how often IMU INT1 needed re-arming, and whether it ever stayed high anyway;
    - the Bluetooth connection's timing (below);
    - **the battery diary** (`power_log.c`, the `powerlog` command): everything above is in
      RAM and is lost when the battery runs flat (it was, 2026-12-07). So every 10 minutes,
      at every USB plug/unplug, and at each 1 % step below 10 %, the watch writes a 512-byte
      record to the `powerlog` flash partition (a 256-record ring, about 42 h): battery % and
      mV, time per power mode, light sleeps and refusals, wake-ups by cause, wake-pin
      interrupts, the 14 longest-held locks and the 8 busiest tasks, the reset reason (a crash
      loop shows up), and screen-on/resting flags. Totals are since boot; the PC tool
      subtracts neighbouring records and prints a row per interval and a summary per stretch
      on battery. A boot carries on in the slot after the newest record if it's still blank,
      and otherwise starts at the next flash sector, so a record half-written when the power
      died is never written over unerased. It also prints the **last crash** from the
      `coredump` partition (task, panic reason, backtrace addresses), or run
      `idf.py coredump-info`.
    - **Every crash goes in the diary.** The flash holds one core dump and each crash
      overwrites it (2026-12-08: 13 crashes on one wear, only the last left). So the boot record
      after a crash (panic or watchdog) copies the crashed task (8 characters) and three
      backtrace frames from the dump; after an `abort()` they start at its caller. The PC tool
      names them with addr2line and `build/plonkwatch.elf` (right only if the watch runs that
      build). The dev console's `crash` command aborts on purpose to test this. The
      `coredump` partition **must sit below 16 MB**: the watch maps it to read it, and only
      the first 16 MB of flash can be mapped (24-bit addresses); at 0x1030000 every read failed.
    - **Third finding (2026-12-08): a crash could set off more crashes.** A crash restart
      resets only the CPUs. The GPIO block keeps its settings, and the IMU and touch chips keep
      their interrupt lines asserted. A pin we'd left as a level wake interrupt (IMU INT1 held
      high, touch held low) was still enabled at the next boot, and when the BSP installed the
      GPIO interrupt service it fired forever with no handler: interrupt watchdog, reboot,
      again. `app_main()` now disables every GPIO interrupt first; each driver enables its own
      again when it sets its pin up.
    - **First finding (2026-12-08):** the dev console's `fgets(stdin)` loop spun a whole core at
      240 MHz whenever no PC was attached, so the chip never light-slept: 35–44 %/h. ESP-IDF
      6.0.2's stdin for the USB serial port returns an error at once when nothing is listening
      (`usb_serial_jtag_vfs.c`, "TODO: IDF-14303"). It only blocked properly on a PC, which is
      why every check on USB looked fine. The console now reads the driver's ring buffer
      directly (`dev_console.c`). **Never read stdin in a loop on this port.**
    - **Second finding (2026-12-08): the radio stop crashed the watch.** Five panics in a day,
      all reboots. The core dump: `nimble_host` read address 0 in
      `npl_freertos_callout_is_active` while `radio_task` was in `nimble_port_stop()`. A NimBLE
      race: once `ble_hs_stop()` marks the host off, a host-timer event already queued runs
      `ble_hs_timer_exp()`, whose first `ble_hs_timer_sched()` deletes the timer and whose next
      one asks whether the deleted timer is active. Stopping the radio after every check-in
      (radio quiet) made it likely. `ble_nus.c` swaps a NULL-safe version of that one check into
      NimBLE's function table (`npl_funcs`, re-made at every `nimble_port_init()`); NimBLE's own
      stop and deinit already cope with a deleted timer.

    **The measuring switches stay on** (Aaron, 2026-12-11). They were added as temporary, for
    the battery work, but the battery diary and `power_report.py` are how a drain or a crash
    on the wrist gets explained, so they stay in every build, releases included. All are in
    `sdkconfig.defaults`:

    | Switch | What it records | Who reads it |
    |---|---|---|
    | `CONFIG_PM_PROFILING` | Time per power mode and per power lock | `power`, the diary |
    | `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS` (with `RUN_TIME_COUNTER_TYPE_U64`, `RUN_TIME_STATS_USING_ESP_TIMER`, `VTASKLIST_INCLUDE_COREID`) | CPU time per task, and which core it runs on | `power`, the diary's "busiest tasks" |
    | `CONFIG_PM_LIGHT_SLEEP_CALLBACKS` | Every light-sleep wake-up, by cause and by how long the chip had slept | `power`, the diary's wake-ups |
    | `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH` | The last crash, in the `coredump` partition | `powerlog`, `idf.py coredump-info` |

    What they cost: a little work on every power-lock change, every task switch and every
    wake-up, and nothing for the crash dump until a crash. **That cost has not been measured.**
    The 3.8 %/h result below was measured with all of them on, so it includes it. Switching
    one off is not just a config change: only the crash dump's readers are guarded with
    `#if`. The `power` command (`main/main.c`), the diary (`power_log.c`) and the wake-up
    counter (`light_sleep.c`) call the first three's functions directly, so expect the build
    to fail until those calls are guarded too. Not tried.
  - **Bluetooth connection timing.** The radio wakes the chip for every connection event it
    doesn't skip. The phone decides the timing: the watch never asks. Gadgetbridge requests
    Android's "balanced" priority after every connect, or "low power" if the watch's **"Request
    low power"** setting is on (`AbstractBTLESingleDeviceSupport.java`). Measured with Aaron's
    phone (`ble_nus.c` logs each change):

    | Gadgetbridge setting | Interval | Events it may skip (latency) | So it listens at least every |
    |---|---|---|---|
    | Balanced (default) | 48.75 ms | 5 | ≈ 290 ms |
    | **Request low power** | **123.75 ms** | **7** | **≈ 990 ms** |

    Each connect starts at 18.75 ms, goes to 48.75 ms, then to the final value. Low power was
    worn for an afternoon out (2026-11-14) with no late notifications and no reconnects, so
    it's a setup step in the README. With it on, Gadgetbridge also waits 45 s instead of 5 s
    before giving up on a connect attempt (`BtLEQueue.java`, `connectImp`). We chose not to have the watch ask for its own
    timing: Gadgetbridge asks again on every connect and would undo it.
  - **Results** (worn on battery; % from the fuel gauge, which reads a little high right after
    charging; nothing here is from a current meter). **Where it stands (2026-12-09): 3.8 %/hour,
    about 15 mA, about 26 h from full to empty**, which meets the target of one charge a day
    (≤ ~16 mA). The story in order: light sleep (2026-11-14, first table), the battery work
    (2026-12-07), and the three bugs that hid it (2026-12-08, second table).

    First table, 2026-11-13 and 2026-11-14:

    | Build | Worn for | % per hour | Full to empty | Time in light sleep |
    |---|---|---|---|---|
    | Before light sleep (2026-11-13) | 1 h 45 min | ≈ 46 | ≈ 2 h | 0 |
    | Light sleep, INT1 sometimes stuck high | 1 h | 17.5 | ≈ 6 h | 79 % |
    | Light sleep, INT1 re-armed when stuck | 1 h | 14.9 | ≈ 7 h | 79 % |
    | + Gadgetbridge "Request low power" | 3 h 28 min | **13.8** | **≈ 7 h** | 65 %* |

    \* That last run isn't a clean comparison: the screen was on about 3.5 min an hour (vs
    about 1) and the wrist moved about 870 times an hour (vs 510), both of which cost
    battery. Its light-sleep figure is since boot, which includes time on USB, where the
    chip never sleeps.

    **What's left:** in that run **97 % of all wake-ups (522,000 of 541,000) came after a
    5–20 ms sleep: raise-to-wake's polling.** After every movement `raise.c` reads the IMU
    every 10 ms for up to 2.5 s, but the IMU only makes a sample every ~48 ms, so most reads
    find nothing new. Everything else (Bluetooth, the 1 s tick, the battery poll, the wake
    pins) adds up to only about 1.3 wake-ups a second. **Done 2026-12-07:** raise.c now sleeps
    until the IMU's next sample is due (~48 ms) and reads it once, instead of every 10 ms, and
    watches for 1.5 s instead of 2.5 s: about 5 times fewer wake-ups per movement, and a
    window 40 % shorter.

    **Battery work, 2026-12-07:** everything in this section dated 2026-12-07. The research
    behind it (other watches, this board's current budget) is summarised in hardware.md
    section 5. **First wear (2026-12-07): worse, not better**: 100 % at 11:45 to 6 % at 14:56,
    about 30 %/h (~120 mA on the 400 mAh cell), then flat. The RAM-only `power` numbers died
    with the battery, so the battery diary (power_log.h) was added to find the cause, and it
    did: the three findings above, the dev console's spinning core first. Target: one charge a
    day, ≤ ~16 mA average.

    Second table, with the diary (2026-12-07 to 2026-12-09):

    | Wear | % per hour | Average | Full to empty | Time in light sleep |
    |---|---|---|---|---|
    | 2026-12-07, battery work, first wear | ≈ 30 | ≈ 120 mA | ≈ 3 h, ran flat | not recorded |
    | 2026-12-08, same build, diary on | 35–44 | 140–180 mA | | 0 % (console spin) |
    | 2026-12-08/09, console fixed | ≈ 4 | ≈ 16 mA | ≈ 25 h | 95 %, but 13 reboots |
    | **2026-12-09, crashes fixed: 6.8 h, 100 % → 74 %, no reboot** | **3.8** | **≈ 15 mA** | **≈ 26 h** | **96 %** |

    In that last wear the screen was on 5.2 min over 57 wakes, the chip was at 240 MHz 3 % of
    the time, and it woke 12.2 times a second; `raise` was still the busiest task (118 CPU
    seconds of the 6.8 h). **It has no Bluetooth in it:** the diary shows 0 phone sessions
    for the whole stretch, and why is not known yet (issue #13). So the phone link's cost on
    top of the 15 mA is still unmeasured. Also unmeasured: how the saving splits between the
    changes of 2026-12-07, which went in together.

    **Radio quiet (2026-12-06).** Between check-ins the NimBLE controller is
    stopped, so the watch is not connectable and the 40 MHz crystal can drop. A check-in
    starts 5 s after boot, then every 5 minutes after the previous session ended, and also
    when a notification is dismissed on the watch. A session advertises for up to 30 s, takes
    what the phone sends, sends queued dismisses and one battery status, and stops. Raise,
    PWR, and tap do not start one. While USB serial/JTAG is attached to a PC the controller
    stays up, so logs and flashing stay live. A dumb charger does not. The phone icon shows
    disconnected while the controller is stopped. One buzz per session, and only for a
    notification id that was not already stored. Not measured yet: the only good wear so far
    (2026-12-09, above) recorded no phone session at all.
- **Rest** (`components/power/rest.c`, 2026-12-07): no movement for **30 min** (off the wrist,
  or asleep) posts `WATCH_EVENT_REST_CHANGED`, and phone check-ins go from every 5 to every
  **30 minutes**. The first movement or screen-on ends it, and a check-in that is overdue by
  the 5-minute rule starts at once. The chip stays in light sleep throughout, so PWR, raise and
  tap work as usual.
- **ESP32 deep sleep: not used** (decided 2026-12-07). After the changes above, the chip's
  light-sleep floor is ~0.4 mA (0.24 mA + 0.14 mA for the PSRAM, datasheet table 5-10), so deep
  sleep (~0.01 mA chip) would save about 0.4 mA while resting, ~2 % of the battery a night,
  minus a full boot (~0.4 s at up to 50 mA) at every wake. Against that: the notification store
  (~31 KB) is in RAM and RTC memory holds 16 KB, so deep sleep would lose your notifications
  or write them to flash at every rest; touch can't wake it (GPIO38 isn't an RTC pin); and
  the first raise after a wake is missed while it boots. From deep sleep only **PWR (GPIO10)**
  and the **IMU (GPIO21)** can wake the watch (hardware.md section 5). Revisit if the floor is
  ever measured to be much higher than this.
- **Biggest unknown:** how much current the watch draws idle while BLE stays connected. The
  schematic confirms **no 32.768 kHz crystal on the ESP32**, so BLE light sleep keeps the
  40 MHz crystal on (above). It's measured in Phase 1 (epic #5) before the battery target is
  fixed.
- **First real-wear result** (2026-11-13, Aaron): **100 % → 20 % in about 1 h 45 min**. With
  the recommended 400 mAh cell that's roughly 180 mA average, close to Waveshare's own
  "screen off: 3–4 h". It's expected at this stage: power management isn't on yet
  (`CONFIG_PM_ENABLE` is unset, the CPU runs at 240 MHz all the time, there's no light sleep),
  and "screen off" only sets brightness to 0. That's where the battery work starts: light
  sleep is step 1; next come the Bluetooth connection interval and the panel itself.
- **Rail switching** (from the schematic's rail map, hardware.md section 5): ALDO1 = audio,
  ALDO2 = display power-enable, ALDO3 = motor, ALDO4 = apparently unused. Screen off cuts
  ALDO2, and the panel came back cleanly on the glass (hardware.md section 4). The current
  that saves is not measured. Boot switches off the outputs that feed nothing (DCDC2–4,
  BLDO1/2, CPUSLDO, DLDO1/2) and every AXP2101 interrupt, whose pending flags held the IRQ
  pull-up low (~0.33 mA). ALDO1, ALDO3 and ALDO4 stay as the chip left them.
- **Unused audio pins are parked** (`light_sleep.c`, 2026-12-07): the I²S lines (GPIO16, 40,
  41, 45) are driven low and GPIO42 is pulled down, in light sleep too, instead of floating
  into the codecs (~0.3 mA on this board, measured by astronomical-watch in deep sleep).
- **Faster to sleep** (`sdkconfig.defaults`, 2026-12-07): `CONFIG_PM_SLP_IRAM_OPT` and
  `CONFIG_PM_RTOS_IDLE_OPT` put the sleep code in IRAM, so the chip may light-sleep for any idle
  gap of **3 ms** or more (it was 8 ms: shorter gaps were spent awake at 40 MHz).
  `CONFIG_ESP_PHY_MAC_BB_PD` powers the radio's MAC and baseband down in light sleep during a
  phone session.
- **Power-chip events must be polled:** the AXP2101's IRQ pin isn't wired to the ESP32.
  Short PWR presses are visible directly on GPIO10 (`components/power/pwr_button.c`).

---

## 7. Phone link: Gadgetbridge / Bangle.js protocol

The watch is a BLE **Nordic UART Service** (NUS) peripheral. Gadgetbridge recognises it by
**name**, so the watch advertises as `Espruino PlonkWatch`.

| Characteristic | UUID |
|---|---|
| NUS service | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` |
| Phone writes to (watch RX) | `6e400002-…` |
| Phone subscribes to (watch TX) | `6e400003-…` |

**Phone → watch:** lines like `\x10GB({...})\n`.

- Gadgetbridge splits them at the BLE MTU, so the watch buffers until `\n`.
- Message types: `notify` (fields `id, src, title, subject, body, sender, tel`), `notify-`
  (remove by id), `musicinfo`, `musicstate`, `weather`, `find`, `call`, `alarm`, `calendar`.

**Watch → phone:** one JSON object per line, **ending in `\r\n`**.

- **⚠ Always `\r\n`, never a bare `\n`.** Gadgetbridge assumes Espruino's console line
  endings and always drops the character just before the `\n`
  (`onCharacteristicChanged`: `receivedLine.substring(0, p-1)`). With a bare `\n` it eats
  the closing `}`, the JSON fails to parse, and the phone shows a "Malformed JSON" toast. Found
  2026-11-13 when the battery showed "?". `phone_link.c` uses a `LINE_END` constant for this.

- Dismiss: `{"t":"notify","id":N,"n":"DISMISS"}`.
- Battery: `{"t":"status","bat":<percent>,"chg":<1 if charging>,"volt":<volts>}`. Only `bat` is
  needed; `chg` and `volt` are optional.
- Both formats were checked against Gadgetbridge's `BangleJSDeviceSupport.java`
  (`handleBatteryStatus`, `handleNotificationControl`).

**⚠ The payload is "JSON-ish", not strict JSON.** A standard JSON parser will choke on it.

- It uses JS escapes (`\xNN`), Latin-1 text and `atob("…")` for some strings.
- **Time arrives as JavaScript:** `\x10setTime(<unix seconds>);E.setTimeZone(<hours>);…`.

`phone_link` therefore has its own small tolerant parser, which converts text to UTF-8 for LVGL.
It's pure C and unit-tested on the host against captured real messages.

**What a connection looks like** (seen in the watch log, 2026-11-13):

1. The phone connects. Bonded phones turn encryption on straight away.
2. **A few seconds later** the phone subscribes to TX. Anything sent before this is lost, so
   `ble_nus` raises an `on_ready` callback at this point, and `phone_link` sends the battery
   level right then. A battery send only counts as done when it actually succeeds.
3. The MTU goes up to 256.
4. `setTime(...)` + `E.setTimeZone(...)`, then `GB({"t":"is_gps_active"})`.

Gadgetbridge sends the time (whole seconds, truncated) on every connect, on an Android time or
zone change, 5 s after each DST change, and every ~43.9 h (`BangleJSDeviceSupport.transmitTime`,
`TimeChangeReceiver`). With the radio off between check-ins, the next 5-minute reconnect is what
delivers it.

**Time-sync policy** (`timekeeping_sync_from_phone`). The system clock (what the face shows) is
set to the phone's time + 0.5 s, the middle of the second the phone truncated. The RTC is only
rewritten when it is more than 2 s off: rewriting it every 5 minutes added up to 1 s of error each
time and hid its drift (a rewrite uses the RTC's STOP bit so it ticks on the true second). Each
sync also measures system clock minus RTC to about 1 ms, before and after, by waiting for the
RTC's second ticks, and keeps a 24-hour log; the dev console's `timediag`
(`tools/diag_report.py`) turns it into both clocks' drift rates. That waiting takes 1–3 s, so it
runs in timekeeping's own `timesync` task, never in the Bluetooth host task.

**Timezone policy.** The phone only sends the current UTC offset (e.g. `-8.0`), not the
zone's name or its daylight-saving rules. So:
- If the watch's saved POSIX zone (e.g. `PST8PDT,M3.2.0,M11.1.0`) gives the **same offset
  right now**, keep it. It knows when daylight saving changes; a bare offset doesn't.
- Otherwise switch to a fixed zone for that offset (e.g. `<-08>8`), which the next sync corrects
  if it changes.
This lives in `timekeeping_apply_utc_offset()`.

**Bluetooth settings** (`sdkconfig.defaults`): NimBLE, peripheral role only, one connection,
bonds saved in NVS, host memory in PSRAM. Pairing is "Just Works" with Secure Connections:
the watch has no keypad, so there's no PIN. If a phone that was "forgotten" pairs again, the
watch deletes its old bond and accepts the new one.

**Status (epic #7):** pairing, time + timezone sync, battery reporting and notifications
(both directions of dismiss) work. Other messages (`find`, `call`, `musicinfo`, …) are logged
as "not handled yet".

---

## 7a. Notifications (epic #8)

```
 phone ──GB notify──▶ phone_link ──notifications_add()──▶ notifications
                         │                                    │
                         │ true only when this id is new      │ WATCH_EVENT_NOTIFICATION_ADDED
                         ▼                                    ▼
              one buzz per radio session          watch face "N new", notifications app
 you tap Dismiss ──notifications_dismiss()──▶ WATCH_EVENT_NOTIFICATION_REMOVED
                                              (dismissed_on_watch) ──▶ phone_link ──DISMISS──▶ phone
 phone clears it ──GB notify-──▶ phone_link ──notifications_remove_from_phone()──▶ gone on the watch
```

- **Store** (`notification_store.c`, pure C, host-tested): the newest 20, newest first, in
  PSRAM. Same ID again = an update (a second message in that chat): replaced, moved to the
  top, unread again. RAM only: a reboot clears it (the phone still has them).
- **Alert:** 2 × 200 ms buzzes, once per radio session, and only when a notification id was
  not already stored. An update of an existing id does not buzz. The screen isn't touched.
  The buzz comes from the phone link (`motor_buzz(2, 200, 150)`), not from `notifications_add`.
- **Email subject** goes in as the first line of the body; texts with no title use the sender.
- **Text the font can't draw** (`display_text.c`, pure C, host-tested): the Montserrat fonts are
  ASCII-only, so before text reaches a label, curly quotes, dashes, accented letters, `…` etc.
  become ASCII stand-ins, and invisible characters (zero-width joiners, emoji variation
  selectors, skin tones) are dropped. The font is asked which characters it has, so a bigger
  font later needs no code change.
- **Emoji:** Gadgetbridge converts them to plain-text versions *before sending*
  (`EmojiConverter.convertUnicodeEmojiToAscii()` in `BangleJSDeviceSupport.renderUnicodeAsImage`),
  so they normally arrive as text. That's how they showed on the watch (Aaron, 2026-11-13).
  Any emoji that still arrives draws as LVGL's placeholder box.
- **⚠ Leave Gadgetbridge's Bangle.js "Text as bitmaps" option OFF.** With it on, emoji and
  non-Latin text are sent as Bangle.js images, which this watch can't draw.
- **App** (`apps/notifications/`): swipe up on the watch face. List → tap → full text with
  Back / Dismiss. Opening the list marks everything read. In the detail view a right swipe
  goes back to the list instead of home.

**References:**
- Protocol: https://www.espruino.com/Gadgetbridge
- Gadgetbridge source: `BangleJSDeviceSupport.java` on https://codeberg.org/Freeyourgadget/Gadgetbridge

**Phone setup:** see "Connecting your phone" in the [README](../README.md).

---

## 8. Phases

| Phase | Done when |
|---|---|
| **1 · Core** *(current)* | Raise wrist → correct time. Gadgetbridge pairs, syncs time and timezone, and delivers notifications that buzz (screen stays off; raise to read). App framework with two apps. Idle current measured. `docs/adding-an-app.md` written. |
| 2 · Feature complete | Two-way dismiss, notification list, settings, battery/charging/connection status, deep-sleep saver, first extra apps |
| 3 · Stabilization | Battery target hit, robust reconnects, multi-day soak, coredumps, UTF-8/emoji edge cases |
| 4 · v1.0 | A week of daily wear without problems; `v1.0` tag on `main` |
| 5 · Post-1.0 | Own Gadgetbridge device type, OTA, iPhone (ANCS), Wi-Fi |
