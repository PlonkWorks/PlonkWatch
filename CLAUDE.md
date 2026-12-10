# PlonkWatch: notes for AI assistants

Smartwatch firmware (ESP-IDF) for the **Waveshare ESP32-S3-Touch-AMOLED-2.06**.

## Read first
- **[docs/hardware.md](docs/hardware.md)** is the hardware ground truth: pin map, shared I²C
  bus, display quirks, sleep/wake rules, versions, and open questions. Check it before
  assigning pins or picking a sleep mode. When you learn something new about the
  hardware, update it there and tick off its open question.

- **[docs/architecture.md](docs/architecture.md)** describes how the firmware is built: layers,
  design rules (events, app interface, display lock, one I²C bus), the power model, and the
  Gadgetbridge protocol. Follow its rules; if a change needs to break one, say so and update the doc.
- **[docs/making-a-face.md](docs/making-a-face.md)**: how a watch face is made (a JSON file, previewed on
  the PC). Keep its tables in step with `components/face_engine`.
- **[docs/adding-an-app.md](docs/adding-an-app.md)**: how to add a feature (an app). Use its template
  and rules; keep it accurate if the framework changes.

## Ground rules
- **Stack:** ESP-IDF (not Arduino or PlatformIO), LVGL **v9**.
- **Branches:** `develop` is the default working branch and `main` is for releases. Work on
  a feature branch off `develop` and open a PR back to `develop`. **Aaron merges, never the AI.**
- **Human-readable everything:** clear names, and comments that explain *why*.
