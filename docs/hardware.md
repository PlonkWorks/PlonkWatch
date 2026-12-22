# Hardware Reference: Waveshare ESP32-S3-Touch-AMOLED-2.06

This file is the hardware ground truth for **PlonkWatch**. It's written for humans and
for future LLM sessions. Read it before touching pins, drivers, or sleep modes.

- **Board:** Waveshare ESP32-S3-Touch-AMOLED-2.06 (SKU 31957; the `-EN` variant is SKU 31958)
- **Compiled:** 2026-11-13, from the official Waveshare docs (main page plus the Arduino,
  ESP-IDF, FAQ and Resources sub-pages), then checked against **Waveshare's schematic V1.0**
  (every block read at 600 dpi) and against tests on our unit.
- ⚠ **Version mismatch:** the board's silkscreen says **Rev1.1**, but the only published
  schematic is **V1.0**. Everything we've tested agrees with V1.0 so far, but treat
  schematic-only facts as "very likely" rather than certain.
- **Confidence tags used below:**
  - *(docs)*: stated on the Waveshare pages
  - *(verified)*: confirmed against another primary source (named in the text)
  - *(schematic)*: read from Waveshare's schematic V1.0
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

**Pins not in this table are not free for us** *(schematic)*:
- GPIO22–25 don't exist on the ESP32-S3.
- GPIO26–32 are the SPI flash/PSRAM bus.
- GPIO33–37 are used by the **octal PSRAM** inside the S3**R8** package; the schematic marks
  them no-connect.
- GPIO47 and GPIO48 are marked no-connect.

GPIO18 was missing from Waveshare's web table, but the schematic's own table lists it as
`MOTOR` (row below).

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
| 18 | MOTOR | **Vibration motor, high = on.** *Not in Waveshare's table.* Found in their factory firmware (`VibrationTest.hpp`: `MOTOR_GPIO = GPIO_NUM_18`, pulses capped at 250 ms) and verified on our unit 2026-11-13: 3 × 200 ms pulses "buzzed well". Circuit *(schematic)*: GPIO18 → 4.7 kΩ → MMBT3904 NPN low-side switch, with a 47 kΩ pull-down (off at boot). Motor + is fed from AXP2101 **ALDO3**, so it only works while ALDO3 is on. ⚠ **No flyback diode** across the motor. Keep pulses short: Waveshare caps them at 250 ms, and a stalled-on motor drains the battery. Our driver (`components/board/motor.c`) enforces the same 250 ms cap. |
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
| QMI8658 IMU | **0x6B** | SA0 is tied **low** *(schematic, which also prints "0X6B")*. The chip uses 0x6A when SA0 is high. INT1 → GPIO21; INT2 only goes to test pad TP15. |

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
  separate backlight pin, because AMOLED pixels make their own light. Display off (0x28) also
  shows black, and the frame memory can still be written while it's off.
- **⚠ Draw buffer must be DMA-capable internal RAM.** The BSP put LVGL's 100-line buffer
  (82 KB) in PSRAM, so the SPI driver copied every chunk into a temporary internal buffer,
  and internal RAM's largest free block is only ~62 KB: every full-screen redraw failed
  (`Failed to allocate priv TX buffer`), leaving green/white bars (2026-12-08). Letting DMA
  read PSRAM directly (`psram_dma_direct`) underflowed the 40 MHz QSPI and hung the display.
  Now: 24 lines (~20 KB), `buff_dma` (BSP patch `bsp-panel-dma-buffer.patch`).
- **⚠ Register the display as a SPI panel, not RGB.** The BSP called
  `lvgl_port_add_disp_rgb()`, which marks the display RGB-type and makes the flush callback
  signal the draw buffer free *synchronously* — right for an RGB framebuffer, wrong for QSPI,
  where `esp_lcd_panel_draw_bitmap()` only queues a DMA transfer. With the old PSRAM buffer the
  SPI driver copied each chunk first, so it didn't matter; the moment the buffer became
  DMA-capable (above), LVGL overwrote it mid-transfer and the screen filled with black
  horizontal bands (2026-12-09). Fix: `lvgl_port_add_disp()` (SPI path), which reuses the buffer
  only on `on_color_trans_done`. BSP patch `bsp-panel-qspi-flush.patch`.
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
- **Panel power** *(schematic)*: the panel's logic supplies (VCI, VDDIO) come from the main
  VCC3V3 rail, which can't be switched off. But its **`DSI_PWR_EN` pin is pulled up (10 kΩ)
  to AXP2101 ALDO2**, and nothing else uses ALDO2. So switching ALDO2 off should fully power
  down the panel's internal supply.
  Firmware (2026-12-06) does that: screen off sets brightness to 0, then
  `axp2101_set_aldo2(false)`. Screen on turns ALDO2 back on and re-inits the panel
  (`bsp_display_reinit_panel`: reset, init, the same 22-column gap, display on) before
  brightness. The panel handle is static inside the Waveshare BSP, and `managed_components/`
  is gitignored, so those two helpers are a patch
  (`components/board/patches/bsp-panel-power.patch`, applied at configure against BSP 2.0.0).
  A component update that rejects the patch fails the build until the patch is refreshed.
  **Glass check (Aaron, 2026-12-06, firmware `3448991`, USB still attached):** the face
  came back bright and the right way up, and raising the wrist after the screen went dark
  still works. `s_panel_rail_off` stays true. The sleep-in fallback (command 0x10) was not
  needed. How much current ALDO2 off saves has not been measured.
  **Since 2026-12-07** screen off follows the datasheet's power-off order (§5.6.3) and adds
  deep standby (§7.5.37): brightness 0 → sleep-in (0x10) → wait 120 ms (≥ 5 frames) → deep
  standby (0x4F, 0x01) → ALDO2 off. The controller logic stays on VCC3V3, so without the
  commands it kept running; sleep-in draws ~135 µA and deep standby ~3 µA (datasheet §6.2 and
  V0.01, via astronomical-watch). LilyGo measured ~600 µA extra on its 2.06" AMOLED when the
  panel's power was cut without sleeping it first. Only a RESX low pulse ≥ 3 ms leaves deep
  standby, and the re-init's reset is 10 ms, so the wake path is unchanged. The deep-standby
  helper is a second patch, `components/board/patches/bsp-panel-deep-standby.patch`.
- Interface straps *(schematic)*: IM1 high, IM0 low = QSPI mode. The touch controller (FT3168)
  sits inside the display module on the same connector (TP_SCL/SDA/INT/RESET).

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
- **The system clock follows the RC oscillator, not the crystal** *(ESP-IDF v6.0.2 source,
  `esp_libc/src/port/esp_time_impl.c:93`, called from `esp_hw_support/sleep_modes.c:1573`;
  seen 2026-12-07)*. While awake, `time()` runs on the 40 MHz crystal timer, but **every wake
  from light sleep resets it to the RTC slow-clock timer**, which counts the internal ~136 kHz
  RC oscillator. `settimeofday()` only moves the boot-time base. So the clock jumps at each
  light-sleep wake by however far the RC has drifted since the previous wake. Seen on USB
  (almost no light sleep): system clock vs the PCF85063 held to 1 ms for 32 s, then jumped
  +96 ms at the first light sleep about 42 s after boot, roughly **0.2 % fast (~3 min/day)**.
  The 5-minute phone sync hides it (up to ~0.6 s between syncs at that rate). The PCF85063 is
  the better clock; re-reading it into the system clock (on screen-on and every few minutes)
  is the fix. Measure over a day of wear with `tools/diag_report.py` first.
- **Light sleep on this board** *(ESP-IDF v6.0.2 source, 2026-11-13; details in
  architecture.md section 6)*:
  - Bluetooth has to keep its sleep clock on the **main 40 MHz crystal** (powered during light
    sleep), because there's no 32.768 kHz crystal. Without
    `CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP` Bluetooth blocks light sleep entirely.
  - Only a **level** can wake the S3 from light sleep, never an edge, and any GPIO can do it
    (deep sleep is different: GPIO0–21 only, see "Wake sources" below).
  - In light sleep every pin is disconnected unless exempted: our firmware keeps **GPIO8
    (LCD reset), GPIO9 (touch reset) and GPIO12 (LCD chip-select)** driving.
  - A wake pin that **stays** at its wake level stops the chip sleeping at all. That's why the
    IMU's INT1 must be reset after each event (see "Motion sensor" below).
- Heat: about 46 °C peak (AXP2101 reading) after 30 min of Wi-Fi STA+AP while charging at 20 °C ambient.

### Power rails *(schematic)*

The AXP2101's outputs and what each one feeds. This is the map for any future
power-saving rail switching, and every such switch must be a deliberate, documented
decision (see `components/board/include/axp2101.h`).

| AXP2101 output | Net | Feeds |
|---|---|---|
| DCDC1 | VCC3V3 | **The main 3.3 V rail**: ESP32, flash, display logic, IMU, speaker amp, SD card, I²C pull-ups. The only buck converter used; the DCDC2/3/4 pins are unconnected. |
| ALDO1 | A3V3 (3.3 V) | Audio analog: ES8311 AVDD and the ES7210 mic ADC |
| ALDO2 | ALDO2 (3.3 V) | **Only** the display's `DSI_PWR_EN` (see section 4) |
| ALDO3 | ALDO3 (3.3 V, "VCC3V") | Vibration motor + side |
| ALDO4 | ALDO4 (1.8 V) | **Nothing visible on the schematic** |
| RTCLDO | VCC-RTC | The PCF85063 RTC. Stays on from the battery while the watch is off. |
| BLDO1/2, DLDO1/2, CPUSLDO | n/a | Not connected |

**Switched off at every boot** (`axp2101_switch_off_unused()`, 2026-12-07): DCDC2–4,
BLDO1/2, CPUSLDO and DLDO1/2, the outputs that feed nothing. Read back on this unit: REG80
`0F → 01`, REG90 `FF → 0F` (ALDO1–4 untouched), REG91 `01 → 00`. ALDO4 stays on until the open
question below is settled.

Other AXP2101 wiring:
- **IRQ is not connected to the ESP32.** It goes to a net called `AXP_IRQ`/`EXIO5` that no
  GPIO receives, so battery and charger events must be **polled**.
- **PWROK → ESP32 `CHIP_PU`:** the AXP2101 holds the ESP32 in reset until its rails are good.
- **The IRQ pin has a 10 kΩ pull-up (RP5) to the always-on `VCC-RTC`** *(schematic)*. The chip
  holds IRQ low while any *enabled* interrupt is pending, which costs ~0.33 mA, even with the
  watch off. **On this unit it is held low** (dev console `pmic`, 2026-12-07): most interrupts
  are enabled by default (REG40/41/42 = `FF FC 5F`) and nothing clears them, so "gauge new SOC",
  key presses, USB plug-in, charge done and "LDO over-current" were all pending. **Fixed
  2026-12-07:** boot disables every interrupt (REG40–42 = `00`, nothing reads the pin) and
  clears the pending ones; `pmic` then reads "IRQ line idle".
- **Registers read on this unit** (`pmic`, 2026-12-07, on USB, charged): TS pin REG50 = `0x12`
  (already a fixed input, current source off: nothing to fix); precharge 150 mA, termination
  125 mA enabled (REG61/63 = `06`/`15`); power-off voltage 2.6 V (REG24 = `00`, the lowest);
  key: on after 128 ms, hard off 6 s, long press 1.5 s (REG27 = `14`); rails DCDC1–4 all on
  (REG80 = `0F`), every LDO on (REG90 = `FF`, REG91 = `01`), although DCDC2–4, BLDO, DLDO and
  CPUSLDO feed nothing. Power-on reason: PWR key; last power-off: PWR key held.
- **The LDO over-current interrupt (REG4A bit 6) was pending** on this unit. It is reset only
  when the PMU powers off, so it happened at some point since the last 6 s PWR hold. Which LDO
  is unknown; ALDO2 switching with the screen, and the motor on ALDO3, are the suspects.
- **An ESP32 reset does not reset the AXP2101** *(datasheet V1.0 §6.13, register reset types)*.
  A crash, watchdog reset, `esp_restart()` or reflash leaves every AXP2101 register as it was.
  Rail enables (REG80–9A) and IRQ enables only return to their eFuse defaults when the PMU
  itself powers off and on (for example a 6 s PWR hold), and charger and key settings only
  when the battery is disconnected. So boot must set every rail it relies on: firmware turns
  ALDO2 on before starting the display (2026-12-07), because a reset while the screen was
  off used to leave the panel unpowered.
- **TS pin → a fixed 10 kΩ resistor** (RP2, labelled "thermistor" but sitting on the board,
  not on the battery). Battery-temperature sensing therefore reads a constant ~25 °C.
  Waveshare's factory firmware calls `disableTSPinMeasure()`.
- **No 32.768 kHz crystal on the ESP32:** its XTAL_32K pins are used as GPIO15 (I²C SDA) and
  GPIO16 (I²S MCLK). For BLE during light sleep, the ESP32 must use its internal RC
  oscillator or keep the 40 MHz crystal running, so the connected-idle current is a real
  unknown (power epic #5).
- **USB-C:** proper 5.1 kΩ CC pull-downs (sink) and a TVS diode on VBUS.
- **The battery is 400 mAh on our unit** (Aaron confirmed, 2026-12-07), as Waveshare's docs
  say, so 1 %/h ≈ 4 mA and the 400 mA charge limit is ~1C. Others reported much smaller cells
  in their boards (huseyinkozan, astronomical-watch: ~150 mAh against a known load; Waveshare
  issue #6: ~100 mAh), so other batches may differ.
- **Known fixed drains** (not firmware): R11, the 10 kΩ pull-up on the PWR key's MOSFET, draws
  ~0.33 mA whenever 3.3 V is up. astronomical-watch also found ~0.9 mA of unexplained floor on
  the main board in ESP32 deep sleep (~1.2 mA total).

### PWR button behaviour *(docs + schematic)*
- **Off → single click** = power on
- **Hold about 6 s** = hard power off (handled by the AXP2101)
- Charging works while powered off.
- **Circuit** *(schematic)*: the button pulls the AXP2101's `PWRON` low, through 510 Ω. A
  BSS138 MOSFET mirrors that onto **`SYS_OUT` = GPIO10** (10 kΩ pull-up to 3.3 V):
  **GPIO10 high = pressed**. This is the only way the ESP32 sees short presses, since the
  AXP2101 IRQ isn't wired.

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
- **CLKOUT is turned off by the driver.** It outputs 32.768 kHz from power-on, but the pin
  is a no-connect on this board *(schematic)*. Off, the chip draws ~0.2 µA instead of
  ~3.8 µA (datasheet Fig 27, 3.3 V). That matters because the RTC runs from the battery
  even while the watch is off. Verified by read-back: Control_2 `0x00 → 0x07`.
- Control_2's alarm/timer flags are cleared by writing 0 and left alone by writing 1
  (datasheet §8.2.2.1), so the driver writes them as 1 when changing other bits. Verified:
  written as 1, read back as 0 (unchanged).
- Powered from AXP2101 **RTCLDO** (`VCC-RTC`), with its own 32.768 kHz crystal (Y1) and 22 pF
  load capacitors *(schematic)*. INT → GPIO39.
- ⚠ **Those 22 pF caps (C22/C23) sit on top of the chip's own integrated load** (7 pF with
  CAP_SEL = 0, the default; 12.5 pF with 1). The total, roughly 19–20 pF, is above any standard
  crystal rating, so the RTC is expected to run **slow**: an estimated 40–250 ppm (3.5–22 s/day)
  depending on the crystal's rated load, which the schematic doesn't give. Not measured yet:
  `tools/diag_report.py` reports it after a day of phone syncs. The fix is the OFFSET register
  (02h): 4.34 ppm per step in normal mode, **a positive value slows the clock**, so a slow RTC
  needs a negative value (PCF85063A datasheet Rev 7.3 §7.2.3; Linux agrees). OFFSET resets to 0
  if the RTC loses power. Keep CAP_SEL = 0, the lighter load.
- **The datasheet is now Rev 7.3** (July 2026), which renumbers sections to 7.x; the §8.x
  references in this section and `pcf85063.c` are Rev 7's numbering.
- To set the time during development: `python tools/set_watch_time.py` (see the README).

### Motion sensor: QMI8658 at 0x6B *(verified 2026-11-13)*

Driver: `components/board/qmi8658.c`. Datasheet: QST QMI8658C Rev 0.6, but **our chip is newer
silicon** (REVISION_ID **0x7C**; the datasheet describes 0x68). The driver's header comment
lists every difference and how each was established. In short:

| What | Datasheet Rev 0.6 says | Our chip actually needs |
|---|---|---|
| Startup | nothing special | a **soft reset** (0xB0 → 0x60, wait for 0x4D == 0x80). The IMU is on the main 3.3 V rail, so it keeps the previous firmware's state across ESP32 resets. |
| CTRL9 command handshake | STATUS1 bit 0 | **STATUSINT bit 7**, then ACK with CTRL9 = 0x00 |
| INT1 pin | always on | must be enabled (CTRL1 bit 3) |
| First accelerometer enable after reset | works | **ignored**: the driver primes it once (on, off) |

Behaviour to design around:
- **Wake-on-motion mode publishes no samples.** The data registers keep the last sample from
  before. Raise-to-wake therefore runs in two steps: WoM wakes us, then a short burst of
  **streaming** (21 Hz) reads the orientation. The first fresh sample arrives 51–126 ms after
  switching.
- The **sample timestamp** (0x30–0x32) restarts at 0 whenever the accelerometer is
  re-enabled. It's the reliable "is this data fresh?" signal.
- Accelerometer-only **normal-mode** data rates (e.g. 31.25 Hz) never produced samples on our
  chip. We only use the low-power rates (e.g. 21 Hz), which work.
- Wake-on-motion verified end to end with the vibration motor as the shaker: INT1 → GPIO21 →
  STATUS1 = `0x04` (bit 2) on every buzz, with no events while still.
- **Reading STATUS1 doesn't always reset INT1** *(seen 2026-11-14)*. Datasheet Rev 0.9
  section 9.3 says the read resets INT1 to its initial value (low, for us). On our chip INT1
  once stayed high for minutes, with the watch still on a desk, while STATUS1 was read every
  500 ms. Re-arming wake-on-motion resets it (9.4: arming "configures the pin according to the
  settings"). Over an hour of wear the read left INT1 high 44 times; re-arming fixed it every
  time. `raise.c` does this, because a high INT1 is also a light-sleep wake signal: while it
  stays high, the chip can't sleep.
- **Axes on the wrist** *(measured 2026-11-13, worn on the left wrist, milli-g)*:

  | Axis | Points | Arm hanging | Flat on a desk | Looking at the watch |
  |---|---|---|---|---|
  | x | along the forearm, + toward the hand | ≈ −1000 | ≈ −200 … +100 | +500 … +870 |
  | y | across the wrist (roll) | ≈ 0 (gravity is all on x) | ±400 while typing | within ±160 |
  | z | through the screen, − = face up | ≈ 0 | ≈ −1000 | −300 … −820 |

  On the right wrist x and y would flip sign; raise-to-wake is tuned for the left only.
- **The motor shakes the board by only 10–53 mg**, so at the 100 mg threshold a notification
  buzz won't wake the watch. Keep the threshold above that.
- Waveshare's `waveshare/qmi8658` component never sends the CTRL9 command that applies the
  wake-on-motion settings, so its WoM can't work. That's why we have our own driver.

---

## 6. Audio & storage

**Audio:** the ES8311 (playback) and ES7210 (mics) share MCLK (GPIO16), SCLK (GPIO41) and
LRCK (GPIO45). Playback data goes on GPIO40, capture data on GPIO42. GPIO46 enables the
NS4150B amplifier. Keep it **off** when nothing is playing, to save power and avoid hiss.

**Audio wiring** *(schematic)*:
- ES8311: CE tied low (address 0x18). Its analog supply comes from ALDO1 (A3V3).
- ES7210: AD0/AD1 tied low (address 0x40), also powered from ALDO1.
- The speaker output is looped back into the ES7210's **MIC3** input as an **echo-cancellation
  reference**. MIC1 and MIC2 are analog MEMS mics.
- The NS4150B amp is on VCC3V3, and its enable (GPIO46) has a 10 kΩ pull-down, so it's off
  at boot.

**microSD** *(schematic)*: wired for **SPI**: CS/D3 = GPIO17, CMD = MOSI (GPIO1), CLK = GPIO2,
D0 = MISO (GPIO3), with 10 kΩ pull-ups.
- **D1 and D2 are not connected**, so 4-bit SD mode is impossible. SPI mode or SD_MMC 1-bit
  mode (which Waveshare's Arduino example uses) both work.
- The card-detect pin is tied to GND, so **the watch can't tell whether a card is inserted.**

---

## 7. Software environment *(docs)*

**This project uses ESP-IDF.**

| Item | Version / name |
|---|---|
| ESP-IDF | **v5.5.5** or **v6.0.2** supported (v6.0.2 is installed at `~/.espressif/v6.0.2/esp-idf`; load it with `. ~/.espressif/v6.0.2/esp-idf/export.sh`) |
| Target | `esp32s3`, set by `CONFIG_IDF_TARGET` in `sdkconfig.defaults`, so a fresh clone needs no `idf.py set-target` |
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
- **Don't turn on `CONFIG_LV_ATTRIBUTE_FAST_MEM_USE_IRAM`** (Waveshare's example has it on).
  Together with Bluetooth it breaks the link step: `xtensa_vectors.S: dangerous relocation:
  j: cannot encode: xt_debugexception`. Copying LVGL's drawing code into IRAM pushes an
  exception handler out of reach of a short jump. It's a layout problem, not a lack of space:
  DIRAM was only 33% used. With the option off, LVGL also builds without the GCC 15
  "ignoring attribute 'section'" warning that used to need `-Wno-error=attributes`, so that
  workaround is gone (2026-11-13).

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
- [x] What, if anything, is on GPIO22–37, 47, 48? → nothing usable (section 2, schematic)
- [x] microSD: SPI or SD_MMC 1-bit wiring? → SPI wiring; D1/D2 unconnected, no card detect (section 6)
- [x] AXP2101 charge current → shipped at 1100 mA; PlonkWatch sets 400 mA (section 5)
- [x] How the BSP handles the 22 px display column offset → it sets the gap itself (section 4)
- [ ] Board outline and button positions (read the dimensional drawing PDF)
- [x] What is the RTC's CLKOUT pin connected to? → nothing (no-connect); the driver turns it off (section 5)
- [x] Does the RTC keep time through a full power-off (PWR held about 6 s)? → **yes**
      (section 5, 2026-11-13)
- [ ] ALDO4 (1.8 V) feeds nothing visible on the schematic. Confirm with the Rev1.1 board
      before ever switching it off (power epic #5).
- [ ] Board is Rev1.1 but the schematic is V1.0. What changed? (Ask Waveshare, or watch for
      anything that disagrees with V1.0.)
- [x] Does the panel come back cleanly after ALDO2 off? → **yes** (Aaron, 2026-12-06,
      firmware `3448991`: face bright, right way up, raise still wakes). Section 4.
- [ ] Does switching ALDO2 off save real power? Not measured separately: it went in with the
      rest of the battery work, which together reached 3.8 %/hour (architecture.md section 6).
- [ ] How fast does the RTC drift (crystal over-loaded by C22/C23, section 5)? Wear a day with
      the phone, then `python tools/diag_report.py`.
- [ ] How fast does the ESP32 system clock drift in light sleep (internal RC oscillator, no
      32 kHz crystal)? Same report. First sight: about 0.2 % fast (section 5).
- [ ] Which LDO tripped the AXP2101's over-current interrupt (section 5)? (Interrupts are now
      disabled and cleared at boot, so `pmic` can no longer show it.)
- [x] What is the stock cell's real capacity (section 5)? → 400 mAh on our unit (Aaron, 2026-12-07)
