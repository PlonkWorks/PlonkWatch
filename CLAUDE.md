# plonkwatch: notes for AI assistants

Smartwatch firmware (ESP-IDF) for the **Waveshare ESP32-S3-Touch-AMOLED-2.06**.

## Read first
- **[docs/hardware.md](docs/hardware.md)** is the hardware ground truth: pin map, shared I²C
  bus, display quirks, sleep/wake rules, versions, and open questions. Check it before
  assigning pins or picking a sleep mode. When you learn something new about the
  hardware, update it there and tick off its open question.

## Ground rules
- **Stack:** ESP-IDF (not Arduino or PlatformIO), LVGL **v9**.
- **Branches:** `develop` is the default working branch and `main` is for releases. Work on
  a feature branch off `develop` and open a PR back to `develop`. **Aaron merges, never the AI.**
- **Human-readable everything:** clear names, and comments that explain *why*.
