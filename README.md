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
