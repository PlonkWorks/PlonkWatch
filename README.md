# PlonkWatch

ESP-IDF firmware for a smartwatch built on the Waveshare ESP32-S3-Touch-AMOLED-2.06
(the board ships in its own watch case with straps).

Hardware reference: [docs/hardware.md](docs/hardware.md)

## Build & flash

Needs ESP-IDF **v6.0.2**. Plug the watch in over USB-C; it appears as `/dev/ttyACM0`.

```bash
source ~/.espressif/tools/activate_idf_v6.0.2.sh   # load ESP-IDF into this shell
idf.py set-target esp32s3                          # first time only
idf.py -p /dev/ttyACM0 build flash monitor         # Ctrl+] quits the monitor
```

The first build downloads the Waveshare BSP and LVGL from the ESP Component Registry, so it
needs network access. Before reflashing someone else's watch, see "Factory firmware backup &
restore" in the hardware doc.

## Setting the clock and timezone (development)

Until the phone can do it, set both from the PC over the same USB cable:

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
  ordinary reflashing. An `idf.py erase-flash` wipes it.
