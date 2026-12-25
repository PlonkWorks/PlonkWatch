# PlonkWatch

ESP-IDF firmware for a smartwatch built on the Waveshare ESP32-S3-Touch-AMOLED-2.06
(the board ships in its own watch case with straps).

Hardware reference: [docs/hardware.md](docs/hardware.md)

## Build & flash

Needs ESP-IDF **v6.0.2**. Plug the watch in over USB-C; it appears as `/dev/ttyACM0`.

```bash
. ~/.espressif/v6.0.2/esp-idf/export.sh            # load ESP-IDF into this shell
idf.py -p /dev/ttyACM0 build flash monitor         # Ctrl+] quits the monitor
```

There is no `set-target` step: `sdkconfig.defaults` names the chip (`esp32s3`), and ESP-IDF
reads it from there on a fresh clone.

The first build downloads the Waveshare BSP and LVGL from the ESP Component Registry, so it
needs network access. Before reflashing someone else's watch, see "Factory firmware backup &
restore" in the hardware doc.

## Using the watch

| Do this | To get |
|---|---|
| Swipe **up** on the watch face | Notifications |
| Swipe **left** on the watch face | Apps: Notifications, **Settings**, System |
| Swipe **right**, or press **PWR** | Back to the watch face |
| Press **PWR** on the watch face | Screen off |
| **Raise your wrist** to look, while the screen is off | Screen on |
| Press **PWR**, or tap, while the screen is off | Screen on (a waking tap does nothing else) |

The screen turns itself off after the **Screen timeout** with no touch, going back to the watch
face first. Notifications buzz but leave it dark.

**Settings** (saved, so they survive reboots):

| Setting | Default |
|---|---|
| 24-hour clock | off (`1:05 PM`) |
| Screen timeout (tap the row to change) | 15 s (5 / 10 / 15 / 30 / 60) |
| Raise to wake (tuned for the left wrist) | on |
| Tap to wake | on |

The look is the PlonkWorks design system, on true black (see `docs/architecture.md`, rule 7).

## Measuring the battery

The watch keeps a record of its latest run on battery. Charge it, unplug, wear it for a few
hours, plug it back into the PC, then:

```bash
python tools/power_report.py
```

It prints how long it ran, the battery % and voltage at each end, the rate (% per hour, and
hours from full to empty), and how much of the time the chip spent in light sleep. For hunting
down a battery drain it also shows CPU use per task, what woke the chip and how often, interrupts
per wake pin, and the Bluetooth connection's timing (see `docs/architecture.md` section 6).
While it's plugged into a PC the watch never sleeps (so logs and flashing work), so measure on
battery. Plug it straight into the PC afterwards: a stop at a charger first starts a new
"run".

The report ends with the **battery diary**: a record every 10 minutes, kept in flash, so it
survives a flat battery and a reboot. It shows each 10-minute interval (battery, light sleep,
time at full speed, screen-on time, Bluetooth time, wake-ups) and a total for each stretch on
battery. Letting the battery run flat is fine. `--csv FILE` saves the raw records. If the
watch crashed, each boot that followed a crash shows where it died, as function names.

Latest result (2026-12-09, 6.8 h on the wrist, 100% to 74%): **about 3.8% per hour, roughly
26 hours from full to empty**, so one charge a day. It was about 2 hours before light sleep and
about 7 hours on 2026-11-14. No phone session ran during that wear, so the phone link's cost is
not in the number yet (issue #13).

The measuring that feeds this report (time per power mode, CPU per task, wake-ups, crash dumps)
is built into every build on purpose; `docs/architecture.md` section 6 lists the switches.

**Clock drift and power-chip registers.** Every phone check-in measures how far the watch's
clocks have drifted. After a day of wear (don't reboot it; the log lives in RAM):

```bash
python tools/diag_report.py --csv drift.csv     # clock drift + decoded AXP2101 registers
python tools/diag_report.py --only pmic          # just the power chip
```

## Connecting your phone (Android)

The watch talks to **Gadgetbridge**, an open-source companion app with no cloud.

1. Install **Gadgetbridge from F-Droid**: the standard build, not the "Bangle.js" one.
2. On Android 13 and newer: open Android's settings for Gadgetbridge, tap the **⋮** menu,
   and choose **"Allow restricted settings"**. Without this, Android won't let you give it
   notification access in the next step.
3. In Gadgetbridge, give it notification access when it asks.
4. Tap **+** to scan. The watch shows up as **"Espruino PlonkWatch"**. Tap it and pair; there's
   no PIN.
5. **Save battery:** in the watch's settings in Gadgetbridge, turn on **"Request low power"**
   (connection priority). The watch's radio then wakes about once a second instead of about
   three times a second. Notifications still arrive promptly and the link stays up (tested
   2026-11-14 for an afternoon out). It takes effect the next time the phone connects.

Once it's connected:
- the watch face shows a Bluetooth symbol;
- the watch takes its time and timezone from the phone;
- Gadgetbridge shows the watch's battery level;
- phone notifications **buzz** the watch (the screen isn't touched). The watch face shows
  "N new"; **swipe up** to read them. **Dismiss** on the watch clears it on the phone too, and
  clearing it on the phone clears it on the watch.

To try it, Gadgetbridge can send a test notification: the watch's ⋮ menu → Debug.

Emoji show up as text versions (Gadgetbridge converts them before sending). Leave the
Bangle.js **"Text as bitmaps"** option in Gadgetbridge **off**: it sends text as Bangle.js
images, which this watch can't draw.

The phone reconnects by itself after a reboot or a reflash.

Gadgetbridge thinks the watch is a Bangle.js, so any Bangle.js-specific menus it shows
(app loader, Bangle.js settings) don't apply here.

## Setting the clock and timezone from the PC (development)

The phone sets both whenever it connects. Without a phone, set them from the PC over the
same USB cable:

```bash
python tools/set_watch_time.py                  # PC's time + PC's timezone
python tools/set_watch_time.py --tz UTC0        # a different timezone (POSIX TZ string)
python tools/set_watch_time.py --no-tz          # time only
```

It sends the PC's time at the start of a second, then the PC's timezone (read from
`/etc/localtime`, daylight-saving rules included, e.g. `PST8PDT,M3.2.0,M11.1.0`), and prints
the watch's replies (`settime: OK ...`, `settz: OK ...`). Check the PC is NTP-synced first
(`timedatectl`).

You normally only need to do this once:
- **The time** lives in the battery-backed clock chip, so it survives resets, reflashing and
  power-offs.
- **The timezone** is saved in the watch's settings storage (NVS), so it survives resets and
  reflashing, from `idf.py` or from the web flasher. An `idf.py erase-flash` wipes it, and so
  does ticking the web flasher's "erase" option.

## Releasing

Firmware is distributed through **PlonkFlash** at <https://flash.plonklab.com/p/plonkwatch>: open it
in Chrome or Edge, plug in the watch, press Flash. Flashing keeps the settings, the timezone and
the phone pairing, because `partitions.csv` puts them behind the app, out of the image's reach.
Ticking the flasher's "erase" option wipes everything, as you'd expect. The firmware only runs on
the **Waveshare ESP32-S3-Touch-AMOLED-2.06**.

**To ship:**

1. Bump `./version.txt` on `develop` (plain `MAJOR.MINOR.PATCH`), then merge `develop` → `main`.
2. `.github/workflows/release.yml` builds in Espressif's ESP-IDF v6.0.2 container and uploads
   `PlonkWatch-factory-x.y.z.bin` (the complete install, written at 0x0) and
   `PlonkWatch-Launcher-x.y.z.bin` (the app alone), then opens an issue
   **"🔏 Sign PlonkWatch x.y.z"** with the exact command. It builds whenever the version
   **isn't published yet** on flash.plonklab.com (`tools/release_gate.sh`):
   - **Already published:** a merge builds nothing. A published version is never rebuilt.
   - **Not published yet:** every merge to `main` builds it again, so a fix that lands after the
     release merge is still in what gets signed. The new Sign issue replaces the old one.
   - **Server can't be reached:** the run fails instead of guessing. Re-run it later.
3. Run that command. It starts PlonkFlash's `sign.yml`, which checks that the build really came
   from this repo's `main`, then waits for your **approval** of the version, commit and sha256s.
4. Approve. It signs with the release key, publishes, and checks the release is live.

Nothing in this repo can sign or publish: no key, no token. An optional `RELEASE_NOTES` file in
the repo root (up to 1000 characters) is shown with the release on the site.

To make the same two images from a local build: `idf.py build && tools/package_release.sh`
(they land in `dist/`).

## Watch faces

A watch face is a JSON file, previewed on the PC and picked in Settings → Watch face.
[docs/making-a-face.md](docs/making-a-face.md) has the format; `faces/` has the built-in ones.

![The built-in faces](docs/faces/overview.png)

## License

Copyright (C) 2026 Aaron Wiley (PlonkWorks).

This program is free software: you can redistribute it and/or modify it under the terms of
the GNU General Public License as published by the Free Software Foundation, either version 3
of the License, or (at your option) any later version. It is distributed in the hope that it
will be useful, but WITHOUT ANY WARRANTY. See [LICENSE](LICENSE).

In short: use it, change it and sell watches running it, as long as whoever gets the firmware
from you also gets its source under the same license, and can install their own build.

It builds on other people's work, each under its own license:

| What | License |
|---|---|
| The fonts in `assets/fonts/` (Jost, IBM Plex Mono) | SIL Open Font License 1.1 (`assets/fonts/README.md`) |
| ESP-IDF | Apache-2.0 |
| LVGL, cJSON | MIT |
| Waveshare's board support package, which `components/board/patches/` modifies at build time | Apache-2.0 |

Those components are downloaded when you build; only the fonts and the patches are in this repository.
