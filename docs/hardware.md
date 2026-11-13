# Hardware Reference: Waveshare ESP32-S3-Touch-AMOLED-2.06

This file is the hardware ground truth for **PlonkWatch**. It's written for humans and
for future LLM sessions. Read it before touching pins, drivers, or sleep modes.

- **Board:** Waveshare ESP32-S3-Touch-AMOLED-2.06 (SKU 31957; the `-EN` variant is SKU 31958)
- **Compiled:** 2026-11-13, from the official Waveshare docs (main page plus the Arduino,
  ESP-IDF, FAQ and Resources sub-pages). The schematic PDF has **not** been read yet.
- **Confidence tags used below:**
  - *(docs)*: stated on the Waveshare pages
  - *(verified)*: confirmed against another primary source (named in the text)
  - **NOT STATED**: unknown. Find out; don't assume.

---

## 1. At a glance

| Part | What it is | Bus / pins | Source |
|---|---|---|---|
| **MCU** | ESP32-S3R8 (Wi-Fi + BLE) | n/a | docs |
| **PSRAM** | 8 MB, **octal** (OPI) | in-package | verified (esptool) |
| **Flash** | 32 MB | n/a | verified (esptool) |
| **Display** | 2.06" AMOLED, **410 × 502**, CO5300 driver, 600 nit max | QSPI | docs |
| **Touch** | FT3168 capacitive | I²C + INT + RST | docs |
| **PMIC / charger** | AXP2101 | I²C, address **0x34** | docs |
| **IMU** | QMI8658C, 6-axis (accelerometer + gyro) | I²C + INT | docs |
| **RTC** | PCF85063ATL, battery-backed through the AXP2101 | I²C + INT | docs |
| **Audio out** | ES8311 codec → NS4150B speaker amplifier | I²C + I²S | docs |
| **Audio in** | ES7210 ADC, dual microphone | I²C + I²S | docs |
| **Storage** | microSD (TF) slot | SPI or SD_MMC 1-bit (see §6) | docs |
| **Buttons** | BOOT (GPIO0) and PWR (through the AXP2101, sensed on GPIO10) | GPIO | docs |
| **Battery** | 3.7 V Li-ion on an **MX1.25** connector; 400 mAh recommended | n/a | docs |
| **USB** | USB-C, native ESP32-S3 USB (power, charging, flashing, debug) | GPIO19/20 | docs |
| **Vibration motor** | Yes, on **GPIO18** (high = on). Not in Waveshare's docs. | GPIO | verified (buzz test) |

---

## 2. Full GPIO map *(docs)*

GPIO22 to GPIO37, GPIO47 and GPIO48 **don't appear** in Waveshare's table. Treat them as
unknown until the schematic is checked. GPIO18 is missing from their table too, but we found
what's on it: the vibration motor (row below).

| GPIO | Signal | Function / notes |
|---|---|---|
| 0 | BOOT | BOOT button, active **low**. Strapping pin: don't use it for a fixed peripheral. |
| 1 | SD_MOSI | TF card data out / CMD |
| 2 | SD_SCK | TF card clock |
| 3 | SD_MISO | TF card data in / D0 |
| 4 | QSPI_SIO0 | CO5300 data 0 |
| 5 | QSPI_SIO1 | CO5300 data 1 |
| 6 | QSPI_SIO2 | CO5300 data 2 |
| 7 | QSPI_SIO3 | CO5300 data 3 |
| 8 | LCD_RESET | CO5300 reset |
| 9 | TP_RESET | FT3168 reset |
| 10 | SYS_OUT | PWR button state, active **high** (high = pressed) |
| 11 | QSPI_SCL | CO5300 clock |
| 12 | LCD_CS | CO5300 chip select |
| 13 | LCD_TE | Display tearing-effect sync |
| 14 | I2C_SCL | **Shared** I²C clock (all six I²C chips) |
| 15 | I2C_SDA | **Shared** I²C data (all six I²C chips) |
| 16 | I2S_MCLK | Master clock, shared by ES8311 and ES7210 |
| 17 | SD_CS | TF card chip select |
| 18 | MOTOR | **Vibration motor, high = on.** *Not in Waveshare's table.* Found in their factory firmware (`VibrationTest.hpp`: `MOTOR_GPIO = GPIO_NUM_18`, pulses capped at 250 ms) and verified on our unit 2026-11-13: 3 × 200 ms pulses "buzzed well". Keep pulses short: Waveshare caps them at 250 ms, and a stalled-on motor drains the battery. |
| 19 | USB_N | Native USB D− (reusing it breaks flashing and debug) |
| 20 | USB_P | Native USB D+ (reusing it breaks flashing and debug) |
| 21 | QMI_INT1 | IMU interrupt |
| 38 | TP_INT | Touch interrupt |
| 39 | RTC_INT | RTC interrupt / alarm |
| 40 | I2S_DSDIN | Playback data → ES8311 |
| 41 | I2S_SCLK | Shared I²S bit clock |
| 42 | I2S_ASDOUT | Capture data ← ES7210 |
| 43 | U0TXD | UART0 TX (debug pad, normally logs) |
| 44 | U0RXD | UART0 RX (debug pad) |
| 45 | I2S_LRCK | Shared I²S word clock (L/R) |
| 46 | PA_CTRL | NS4150B amplifier enable |

**Reserved pads** on the board: I²C (GPIO14/15), UART0 (GPIO43/44), USB, VBUS, 3V3, GND.
Keep anything you hang off the 3.3 V pad **under 50 mA**. The regulator is rated about 1.5 A,
but the board and screen already use most of that.

---

## 3. The shared I²C bus (GPIO14 = SCL, GPIO15 = SDA)

Six chips share one bus:

```
               ESP32-S3
            GPIO14 (SCL) ─┬──────┬──────┬──────┬──────┬──────┐
            GPIO15 (SDA) ─┤      │      │      │      │      │
                       FT3168 AXP2101 QMI8658 PCF85063 ES8311 ES7210
                       touch   PMIC    IMU     RTC     DAC    mic ADC
                        0x38    0x34    0x6B    0x51    0x18    0x40
```

All six addresses were **verified by an I²C scan on real hardware** (2026-11-13; the scan
code is in `main/i2c_scan.c`). Exactly these six chips answer; nothing else is on the bus.

| Device | I²C address | Note |
|---|---|---|
| ES8311 audio codec | **0x18** | |
| AXP2101 power manager | **0x34** | also stated in Waveshare's docs |
| FT3168 touch | **0x38** | the BSP drives it with the `esp_lcd_touch_ft5x06` driver |
| ES7210 mic ADC | **0x40** | |
| PCF85063 RTC | **0x51** | |
| QMI8658 IMU | **0x6B** | SA0 is strapped high (the chip can also be 0x6A on other boards) |

Notes:
- Bus problems show up as "random" failures across *all* of these chips. When several
  peripherals misbehave at once, check the bus first.
- Create **one** `i2c_master` bus handle and add each chip to it as a device. The ESP-IDF
  I²C master operations are thread-safe through the driver's bus semaphore *(verified: IDF
  `docs/en/api-reference/peripherals/i2c.rst`, "Thread Safety")*. Never create a second bus on
  the same pins. Do add your own lock around **multi-transaction** sequences (for example
  read-modify-write of a register), because the driver only locks single operations.
- External I²C devices on the reserved pad must not clash with these addresses and must
  run at 3.3 V logic levels.

---

## 4. Display: CO5300 over QSPI

- **Resolution:** 410 × 502, 16.7 M colours
- **Pins:** SIO0–3 = GPIO4–7, CLK = GPIO11, CS = GPIO12, RST = GPIO8, TE = GPIO13
- **Brightness:** write 0x00 (off) to 0xFF (max) to register **0x51** over QSPI. There's no
  separate backlight pin, because AMOLED pixels make their own light.
- **⚠ 22-pixel column offset:** the panel's visible area starts 22 columns in. Forget it and
  everything draws shifted. **The IDF BSP already handles this** *(verified in the BSP source:
  `esp_lcd_panel_set_gap(panel_handle, 0x16, 0)`; 0x16 = 22)*, so only code that bypasses the
  BSP needs to care.
- **Driver:** the BSP drives the CO5300 with the `waveshare/esp_lcd_sh8601` driver (an
  SH8601-compatible command set). The panel boots at **full brightness**; set it with
  `bsp_display_brightness_set(percent)`.
- **Power tip:** a black pixel on an AMOLED uses essentially no power. Dark watch faces are
  the cheapest battery-life win there is.
- **TE pin:** sync frame pushes to TE to avoid tearing on animations.

---

## 5. Power, battery & sleep

### Battery & charging
- Charger: **AXP2101** (no separate charger IC).
- **Charge settings** *(verified: read from the chip, decoded with datasheet V1.0 §6.13.2.61/63)*:

  | Setting | Shipped value | PlonkWatch sets |
  |---|---|---|
  | Charge voltage (REG 64h) | 4.2 V (`0x03`) | unchanged |
  | Charge current limit (REG 62h) | **1100 mA** (`0x11`), about 2.75C for a 400 mAh cell | **400 mA** (`0x0A`), about 1C |

  - **Why 400 mA:** 1100 mA is hard on a small LiPo (wear and heat). Waveshare's own current
    factory firmware also sets 400 mA on every boot (`system_status.cpp`); its library refuses
    anything over 1000 mA. So the 1100 mA came from the chip's eFuse default or an older shipped
    firmware.
  - Decided with Aaron, 2026-11-13. The driver (`components/board/axp2101.c`) re-applies this on
    every boot and verifies it with a read-back.
  - **Charger registers survive reflashing and resets.** They only return to defaults when the
    chip fully loses power (battery disconnected). Any firmware that doesn't set the limit
    inherits whatever was there before.
- **Measured at idle on USB** (2026-11-13): battery 4.08 V at "100%, charged", USB 5.21 V,
  system rail 4.31 V. The charger stops at 4.2 V and the cell relaxes a little; charging only
  restarts once it falls about 100 mV below 4.2 V (datasheet §6.7.3.4).
- Waveshare's runtimes with the recommended 400 mAh cell *(docs, FAQ)*:

  | Use | Runtime |
  |---|---|
  | Screen at full brightness | about **1 h** |
  | Screen off | about 3–4 h |
  | Full low-power operation | about 6 h |

  For a real watch this means aggressive sleep is **mandatory**, not optional.
- **Battery percentage is approximate.** Waveshare says voltage is the real measure.
- Heat: about 46 °C peak (AXP2101 reading) after 30 min of Wi-Fi STA+AP while charging at 20 °C ambient.

### PWR button behaviour *(docs)*
- **Off → single click** = power on
- **Hold about 6 s** = hard power off (handled by the AXP2101)
- Charging works while powered off.

### Wake sources, deep sleep vs light sleep *(verified)*

On the ESP32-S3, only **RTC IO pins (GPIO0–21)** can wake the chip from **deep sleep**
(through ext0/ext1). This was confirmed in ESP-IDF source,
`components/soc/esp32s3/include/soc/rtc_io_channel.h` (RTCIO channels 0–21) and
`soc_caps.h` (`SOC_RTCIO_PIN_COUNT 22`). In **light sleep**, any GPIO can be a wake source.

| Wake source | GPIO | Deep-sleep wake? | Light-sleep wake? |
|---|---|---|---|
| PWR button (SYS_OUT, high = pressed) | 10 | ✅ yes | ✅ |
| IMU interrupt (wrist raise, tap) | 21 | ✅ yes | ✅ |
| BOOT button (low = pressed) | 0 | ✅ technically, but it's a strapping pin | ✅ |
| Touch interrupt | 38 | ❌ **no** | ✅ |
| RTC alarm | 39 | ❌ **no** | ✅ |

Design consequences:
- From **deep sleep**, the watch can only be woken by the **PWR button** or the **IMU**. Touch
  can't wake it, and neither can the PCF85063 alarm. For timed wake-ups in deep sleep, use
  the ESP32's own RTC timer instead of the external RTC.
- **Light sleep** keeps every wake source available, but it costs more current.

### Real-time clock: PCF85063A at 0x51 *(verified 2026-11-13)*

Driver: `components/board/pcf85063.c`. Datasheet: NXP PCF85063A Rev. 7.

- **Convention: the RTC holds UTC.** Timezones belong to the system clock.
- **As shipped, the RTC had never been set:** it read `2000-01-01 02:42:56` with the
  "oscillator stopped" (OS) flag on. That's the chip's power-on default (datasheet Table 8)
  plus however long it had been powered. Waveshare's demo never sets it.
- **The OS flag** (bit 7 of the seconds register) means "time can't be trusted". The driver
  reports `time_is_valid = false` while it's set, and writing a time clears it.
- **Time survives a reset and keeps counting:** set to 18:10:40 UTC, reset 20 s later, read
  back 18:11:01 (expected about 18:11:00.9).
- **Time survives a full power-off** (USB unplugged, PWR held about 6 s, about a minute off,
  powered on again): read back 18:18:14 against an expected 18:18:13.9, with the OS flag still
  clear. So it really is battery-backed.
- Read and write all 7 time registers in **one** I²C transaction (datasheet §8.4): the chip
  freezes its counters during an access, so this can't tear. The address auto-increments.
- 24-hour mode (the default) is the only mode the driver accepts.
- **CLKOUT** outputs 32.768 kHz from power-on (Control_2 COF bits). It's left untouched
  until we know what it's wired to: see open questions.
- To set the time during development: `python tools/set_watch_time.py` (see the README).

---

## 6. Audio & storage

**Audio:** the ES8311 (playback) and ES7210 (mics) share MCLK (GPIO16), SCLK (GPIO41) and
LRCK (GPIO45). Playback data goes on GPIO40, capture data on GPIO42. GPIO46 enables the
NS4150B amplifier. Keep it **off** when nothing is playing, to save power and avoid hiss.

**microSD:** the pin table lists SPI (MOSI 1, SCK 2, MISO 3, CS 17), but Waveshare's
Arduino example drives it as **SD_MMC 1-bit** with its own pin setup. The docs aren't
consistent here, so check the schematic before choosing a mode.

---

## 7. Software environment *(docs)*

**This project uses ESP-IDF.**

| Item | Version / name |
|---|---|
| ESP-IDF | **v5.5.5** or **v6.0.2** supported (v6.0.2 is already installed at `~/.espressif/v6.0.2`) |
| Target | `idf.py set-target esp32s3` |
| Board support package | `waveshare/esp32_s3_touch_amoled_2_06` (ESP Component Registry) |
| LVGL | **v9** (IDF examples list `lvgl/lvgl` 9.5.0). **Never mix LVGL v8 and v9.** |
| Other components | `espressif/esp_codec_dev ~1.5`, `espressif/usb ^1.4.1`, `waveshare/qmi8658`, `espressif/esp-dsp`, `espressif/avi_player`, `espressif/esp_new_jpeg` |

Waveshare's IDF examples: `01_AXP2101`, `02_lvgl_demo_v9`, `03_esp-brookesia`,
`04_Immersive_block` (needs IDF ≥ 5.5.0), `05_Spec_Analyzer`, `06_videoplayer`.

Gotchas:
- Run `idf.py fullclean` after switching IDF versions.
- Don't delete `idf_component.yml`, `dependencies.lock` or `sdkconfig.defaults`. The first
  build needs network access to the Component Registry.
- Don't copy `pin_config.h` (or any pin config) from a different-sized Waveshare AMOLED
  board. The pinouts differ.
- The FAQ mentions LVGL "9.2.0 → 8.3.11", while the IDF page lists 9.5.0. The docs disagree,
  so trust the version in the actual example's `idf_component.yml`.
- Waveshare's `02_lvgl_demo_v9` example sets `CONFIG_ESPTOOLPY_FLASHSIZE_16MB`, but the chip
  reports **32 MB** (`esptool flash-id`). This project uses 32 MB.
- **GCC 15 + LVGL 9.5:** with `CONFIG_LV_ATTRIBUTE_FAST_MEM_USE_IRAM=y`, LVGL fails to build
  under `-Werror` ("ignoring attribute 'section'... conflicts"). It's harmless; `main/CMakeLists.txt`
  adds `-Wno-error=attributes` for LVGL only, as Waveshare's example does.

**Verified on our unit with `esptool flash-id` (2026-11-13):** ESP32-S3, "Embedded PSRAM 8MB
(AP_3v3)", 32 MB flash, 40 MHz crystal, BT 5 (LE).

---

## 8. Flashing & recovery

- Flash over the USB-C port (native USB). It shows up as `/dev/ttyACM0` (USB ID `303a:1001`,
  "USB JTAG/serial debug unit"). Close any open serial monitor first.
- **Boot loop / crashed firmware:** power off completely, **hold BOOT**, power on. That
  forces download mode. After flashing, **power-cycle** to leave it. *(docs)*
- "waiting for download…" on the serial port means the board is in download mode. Just reboot it. *(docs)*

### Factory firmware backup & restore

The full 32 MB factory image (Waveshare's demo firmware) was backed up on 2026-11-13 before
the first PlonkWatch flash. It lives in `backup/factory-firmware-2026-11-13.bin` with a
`.sha256` file next to it. The `backup/` folder is git-ignored (32 MB), so it only exists on
Aaron's machine.

To restore the watch to exactly how it shipped:

```bash
sha256sum -c backup/factory-firmware-2026-11-13.bin.sha256   # check the image first
esptool --chip esp32s3 -p /dev/ttyACM0 write-flash 0 backup/factory-firmware-2026-11-13.bin
```

Factory partition layout, for reference: nvs 24K @0x9000, otadata 8K @0xF000, phy_init 4K,
`model` (spiffs) 952K @0x12000, factory app 9M @0x100000, ota_0 6M, ota_1 6M, storage (spiffs) 6M.

### ⚠ Gotcha: `esptool read-flash` fails on some regions

Reading flash over this USB port with esptool's default fast loader (the "stub") fails with
**`Packet content transfer stopped`** on certain regions. It fails every time in the same places
(on our unit: MB 2–5, 11, 13, 14), and other regions read fine. The root cause is unknown;
it isn't about blank vs. data regions.

**Workaround:** read the failing regions with the chip's ROM loader instead: add `--no-stub`.
It's slower (about 13 s per MB) but reliable. A ROM read and a stub read of the same region
were compared and came out byte-identical. Writing (flashing) is not affected.

---

## 9. Mechanical / case

- **The watch ships with its own case and straps** (confirmed by Aaron, 2026-11-13), so no
  custom enclosure is planned.
- Case screws: **KM1.7 × 5**.
- Waveshare provides **no 3D files** for the case. That only matters if we ever design an
  accessory that fits it (a charging stand, for example).
- Dimensional drawing (PDF, not yet read):
  https://files.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-2.06/Esp32-s3-touch-amoled-2_06_dimensions.pdf
- **Not waterproof.**
- **The battery cable is fragile.** Don't pull, twist, or force it during disassembly.

---

## 10. Links

| What | URL |
|---|---|
| Waveshare docs (start here) | https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.06 |
| Example code repo | https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06 |
| Schematic V1.0 (PDF) | https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06/raw/main/hardware/schematic/ESP32-S3-Touch-AMOLED-2.06-Schematic-V1.0.pdf |
| Factory firmware source | https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06/tree/main/factory_firmware |
| CO5300 (display) | https://files.waveshare.com/wiki/common/CO5300_Datasheet_V0.00.pdf |
| FT3168 (touch) | https://files.waveshare.com/wiki/common/FT3168.pdf |
| AXP2101 (PMIC) | https://files.waveshare.com/wiki/common/X-power-AXP2101_SWcharge_V1.0.pdf |
| QMI8658C (IMU) | https://files.waveshare.com/wiki/common/QMI8658C.pdf |
| PCF85063A (RTC) | https://files.waveshare.com/wiki/common/PCF85063A.pdf |
| ES8311 (codec) | https://files.waveshare.com/wiki/common/ES8311.DS.pdf · [user guide](https://files.waveshare.com/wiki/common/ES8311.user.Guide.pdf) |
| ES7210 (mic ADC) | https://files.waveshare.com/wiki/common/ES7210-datasheet.pdf |
| ESP32-S3 datasheet | https://documentation.espressif.com/esp32-s3_datasheet_en.pdf |
| ESP32-S3 TRM | https://documentation.espressif.com/esp32-s3_technical_reference_manual_en.pdf |

Community projects on this board are listed on Waveshare's Resources page. They're third-party
and unverified: Clawdmeter, waveshareControl, Tsixom0 AI Assistant, fbiego chronos-navio,
coyopedal, cspeer1978 waveshare-watch-rs.

---

## 11. Open questions (fill these in as they're answered)

- [x] I²C addresses for FT3168, QMI8658, PCF85063, ES8311, ES7210 → see section 3 (I²C scan, 2026-11-13)
- [x] Is there really no vibration motor? → **there is one, on GPIO18** (buzz test, 2026-11-13)
- [ ] What, if anything, is on GPIO22–37, 47, 48? (check the schematic; GPIO18 is now known)
- [ ] microSD: SPI or SD_MMC 1-bit wiring? (check the schematic)
- [x] AXP2101 charge current → shipped at 1100 mA; PlonkWatch sets 400 mA (section 5)
- [x] How the BSP handles the 22 px display column offset → it sets the gap itself (section 4)
- [ ] Board outline and button positions (read the dimensional drawing PDF)
- [ ] What is the RTC's CLKOUT pin connected to? It outputs 32.768 kHz by default; if
      nothing uses it, turning it off saves a little power (check the schematic)
- [x] Does the RTC keep time through a full power-off (PWR held about 6 s)? → **yes**
      (section 5, 2026-11-13)
