// AXP2101 power management chip (PMIC): battery, charger and USB status.
//
// SAFETY FIRST: this chip powers the ESP32, the display and every other rail,
// and it controls the Li-ion charger. This driver is deliberately READ-MOSTLY.
// It makes exactly two writes at init:
//   1. Turn on the USB-voltage and system-voltage measurement (ADC) channels.
//   2. Limit the battery charge current to 400 mA. This unit shipped set to
//      1100 mA (about 2.75C for the ~400 mAh cell), which is hard on a small
//      LiPo. 400 mA (~1C) matches what Waveshare's own factory firmware sets.
//      Decided with Aaron, 2026-11-13.
// A third write, axp2101_set_aldo2(), toggles only ALDO2's enable bit: off
// while the screen is off, and on at every boot (an ESP32 reset leaves the
// AXP2101's rails as they were). It does not change rail voltages or the charger.
// axp2101_switch_off_unused() (battery work, 2026-12-07) turns off interrupts
// nothing reads and rails that feed nothing. It never touches DCDC1 (the
// ESP32's own supply), ALDO1-4, voltages, or the charger.
//
// Register facts come from the X-Powers AXP2101 datasheet V1.0 (section 6.13);
// the section number is quoted next to each register in axp2101.c.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

// What the charger is doing right now (REG 01h bits 2:0, datasheet 6.13.2.2).
typedef enum {
    AXP2101_CHARGE_TRICKLE          = 0,  // battery very flat (< ~2 V), tiny trickle current
    AXP2101_CHARGE_PRECHARGE        = 1,  // battery below ~3 V, reduced current
    AXP2101_CHARGE_CONSTANT_CURRENT = 2,  // main charging phase
    AXP2101_CHARGE_CONSTANT_VOLTAGE = 3,  // topping off near 4.2 V
    AXP2101_CHARGE_DONE             = 4,
    AXP2101_CHARGE_NOT_CHARGING     = 5,
    AXP2101_CHARGE_UNKNOWN          = 6,  // a reserved code (6 or 7) was read
} axp2101_charge_state_t;

// Which way current is flowing at the battery (REG 01h bits 6:5).
typedef enum {
    AXP2101_BATTERY_IDLE        = 0,  // "standby"
    AXP2101_BATTERY_CHARGING    = 1,
    AXP2101_BATTERY_DISCHARGING = 2,
    AXP2101_BATTERY_UNKNOWN     = 3,  // reserved code
} axp2101_battery_flow_t;

// One snapshot of everything the driver reports.
typedef struct {
    bool usb_power_good;   // USB is plugged in and usable
    bool battery_present;  // NOTE: the chip only re-checks this while USB is plugged in
    axp2101_charge_state_t charge_state;
    axp2101_battery_flow_t battery_flow;
    uint16_t battery_mv;   // battery voltage, millivolts
    uint16_t usb_mv;       // USB (VBUS) voltage, millivolts; ~0 when unplugged
    uint16_t system_mv;    // system rail (VSYS) voltage, millivolts
    uint8_t  battery_percent;  // fuel gauge estimate, 0-100. Treat as approximate.
} axp2101_status_t;

// Attach to the AXP2101 on the given I2C bus (the BSP's shared bus) and turn on
// the USB-voltage and system-voltage measurement channels. Safe to call once at boot.
esp_err_t axp2101_init(i2c_master_bus_handle_t bus);

// Read a fresh status snapshot. Thread-safe.
esp_err_t axp2101_read_status(axp2101_status_t *status);

// Enable or disable ALDO2 only. Read-modify-write of REG 90h bit 1, then
// read it back. Does not change any other rail or the charge settings.
// ALDO2 is the panel's DSI_PWR_EN (docs/hardware.md section 4).
esp_err_t axp2101_set_aldo2(bool on);

// Battery saving, once at boot:
//  - disable every interrupt and clear the pending ones. The IRQ pin isn't
//    wired to the ESP32, but a pending enabled interrupt holds it low through
//    a 10 k pull-up: ~0.33 mA all day.
//  - switch off the rails that feed nothing on this board: DCDC2-4, BLDO1/2,
//    CPUSLDO, DLDO1/2 (docs/hardware.md section 5).
// Each change is read-modify-write and read back. The chip restores its own
// defaults after a full power-off, so this runs at every boot.
esp_err_t axp2101_switch_off_unused(void);

// Diagnostics: print a decoded, READ-ONLY dump of the registers that matter for
// power and charging (power-on/off reasons, pending interrupts, charger, TS pin,
// key timing, rails), each line starting with "pmic:", ending with "pmic: end".
// For the dev console's `pmic` command. Writes nothing to the chip.
void axp2101_print_registers(void);

// Human-readable names, for logs and the UI.
const char *axp2101_charge_state_name(axp2101_charge_state_t state);
const char *axp2101_battery_flow_name(axp2101_battery_flow_t flow);
