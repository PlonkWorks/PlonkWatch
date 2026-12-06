#include "axp2101.h"

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "axp2101";

// ---------------------------------------------------------------------------
// Bus settings
// ---------------------------------------------------------------------------
#define AXP2101_I2C_ADDRESS    0x34    // datasheet 6.3: 0x68/0x69 as 8-bit write/read
#define AXP2101_I2C_SPEED_HZ   400000  // datasheet 6.3: "Fast mode" max 400 kHz
#define I2C_TIMEOUT_MS         50

// ---------------------------------------------------------------------------
// Registers we use. Each one cites its datasheet section.
// ---------------------------------------------------------------------------
#define REG_STATUS1            0x00  // 6.13.2.1 PMU status 1 (read-only)
#define REG_STATUS2            0x01  // 6.13.2.2 PMU status 2 (read-only)
#define REG_CHARGER_GAUGE_CTRL 0x18  // 6.13.2.14 charger / fuel gauge enables (we only READ it)
#define REG_ADC_ENABLE         0x30  // 6.13.2.30 ADC channel enables (our one write)
#define REG_CHARGE_CURRENT     0x62  // 6.13.2.61 constant-current charge limit (we only READ it)
#define REG_CHARGE_VOLTAGE     0x64  // 6.13.2.63 charge target voltage (we only READ it)
#define REG_VBAT_HIGH          0x34  // 6.13.2.31 battery voltage, bits 13:8 (bits 7:6 = debug mode; never write!)
#define REG_VBAT_LOW           0x35  // 6.13.2.32 battery voltage, bits 7:0
#define REG_VBUS_HIGH          0x38  // 6.13.2.35 USB voltage, bits 13:8
#define REG_VBUS_LOW           0x39  // 6.13.2.36 USB voltage, bits 7:0
#define REG_VSYS_HIGH          0x3A  // 6.13.2.37 system voltage, bits 13:8
#define REG_VSYS_LOW           0x3B  // 6.13.2.38 system voltage, bits 7:0
#define REG_BATTERY_PERCENT    0xA4  // 6.13.2.88 fuel gauge result, 0-100 (read-only)
#define REG_LDO_ONOFF          0x90  // LDO on/off control 0. Bit 1 is ALDO2
                                     // (X-Powers AXP2101; XPowersLib enableALDO2).

#define ALDO2_ENABLE           (1 << 1)

// REG 00h bits
#define STATUS1_VBUS_GOOD          (1 << 5)
#define STATUS1_BATTERY_PRESENT    (1 << 3)

// REG 01h fields
#define STATUS2_CHARGE_STATE_MASK  0x07   // bits 2:0
#define STATUS2_FLOW_SHIFT         5      // bits 6:5
#define STATUS2_FLOW_MASK          0x03

// REG 18h bits (both default ON; we only report them)
#define CTRL_FUEL_GAUGE_ENABLE     (1 << 3)
#define CTRL_CHARGING_ENABLE       (1 << 1)

// REG 62h: constant-current charge limit, bits 4:0 (bits 7:5 are read-only).
// Code 0x0A = 400 mA (datasheet 6.13.2.61: "01010: 400mA"). See axp2101.h for why.
#define CHARGE_CURRENT_MASK        0x1F
#define CHARGE_CURRENT_400MA_CODE  0x0A

// REG 30h bits. Battery voltage (bit 0) is on by default; USB and system voltage are not.
#define ADC_ENABLE_VBUS            (1 << 2)
#define ADC_ENABLE_VSYS            (1 << 3)

// ADC readings are 14 bits wide (6 in the high register, 8 in the low).
// For battery, USB and system voltage, 1 count = 1 mV (datasheet table 6-7).
#define ADC_HIGH_BITS_MASK         0x3F

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static i2c_master_dev_handle_t s_device;
// Guards multi-step sequences (the read-modify-write in init, and reading a
// whole status snapshot) so two tasks can't interleave them.
static SemaphoreHandle_t s_lock;

// ---------------------------------------------------------------------------
// Low-level register access
// ---------------------------------------------------------------------------
static esp_err_t read_register(uint8_t reg, uint8_t *value)
{
    return i2c_master_transmit_receive(s_device, &reg, 1, value, 1, I2C_TIMEOUT_MS);
}

static esp_err_t write_register(uint8_t reg, uint8_t value)
{
    const uint8_t frame[2] = {reg, value};
    return i2c_master_transmit(s_device, frame, sizeof(frame), I2C_TIMEOUT_MS);
}

// Read a 14-bit ADC value. The datasheet (6.10) requires reading the HIGH register
// first and then the LOW one, so these are two separate reads in that order.
// (The datasheet doesn't promise auto-increment, so we don't rely on it.)
static esp_err_t read_adc_mv(uint8_t high_reg, uint8_t low_reg, uint16_t *millivolts)
{
    uint8_t high, low;
    ESP_RETURN_ON_ERROR(read_register(high_reg, &high), TAG, "read 0x%02X", high_reg);
    ESP_RETURN_ON_ERROR(read_register(low_reg, &low), TAG, "read 0x%02X", low_reg);
    *millivolts = (uint16_t)(((high & ADC_HIGH_BITS_MASK) << 8) | low);
    return ESP_OK;
}

// Decode REG 64h bits 2:0 (datasheet 6.13.2.63) into millivolts; 0 = reserved code.
static unsigned charge_voltage_mv(uint8_t reg_value)
{
    switch (reg_value & 0x07) {
    case 1:  return 4000;
    case 2:  return 4100;
    case 3:  return 4200;
    case 4:  return 4350;
    case 5:  return 4400;
    default: return 0;
    }
}

// Decode REG 62h bits 4:0 (datasheet 6.13.2.61) into milliamps:
// 25 mA per step up to code 8 (200 mA), then 100 mA per step up to code 21 (1500 mA).
// Returns 0 for reserved codes.
static unsigned charge_current_ma(uint8_t reg_value)
{
    const unsigned code = reg_value & 0x1F;
    if (code <= 8) {
        return 25 * code;
    }
    if (code <= 21) {
        return 200 + 100 * (code - 8);
    }
    return 0;
}

// Log the charge settings. Raw register values are logged too, so the decode
// can be checked by hand against the datasheet tables.
static void log_charge_settings(const char *when)
{
    uint8_t voltage_reg, current_reg;
    if (read_register(REG_CHARGE_VOLTAGE, &voltage_reg) == ESP_OK &&
        read_register(REG_CHARGE_CURRENT, &current_reg) == ESP_OK) {
        ESP_LOGI(TAG, "Charge target %u mV (REG64=0x%02X) at up to %u mA (REG62=0x%02X) [%s]",
                 charge_voltage_mv(voltage_reg), voltage_reg,
                 charge_current_ma(current_reg), current_reg, when);
    }
}

// Limit the charge current to 400 mA (see axp2101.h for why), then read it back
// to prove the chip accepted it. Only the 5 current bits change.
static esp_err_t limit_charge_current_to_400ma(void)
{
    uint8_t current_reg;
    ESP_RETURN_ON_ERROR(read_register(REG_CHARGE_CURRENT, &current_reg), TAG, "read REG62");

    if ((current_reg & CHARGE_CURRENT_MASK) == CHARGE_CURRENT_400MA_CODE) {
        return ESP_OK;  // already 400 mA: nothing to write
    }

    const uint8_t wanted = (current_reg & ~CHARGE_CURRENT_MASK) | CHARGE_CURRENT_400MA_CODE;
    ESP_RETURN_ON_ERROR(write_register(REG_CHARGE_CURRENT, wanted), TAG, "write REG62");

    uint8_t check;
    ESP_RETURN_ON_ERROR(read_register(REG_CHARGE_CURRENT, &check), TAG, "re-read REG62");
    ESP_RETURN_ON_FALSE((check & CHARGE_CURRENT_MASK) == CHARGE_CURRENT_400MA_CODE, ESP_FAIL, TAG,
                        "charge current did not stick: REG62=0x%02X", check);
    return ESP_OK;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
esp_err_t axp2101_init(i2c_master_bus_handle_t bus)
{
    ESP_RETURN_ON_FALSE(bus != NULL, ESP_ERR_INVALID_ARG, TAG, "no I2C bus");
    ESP_RETURN_ON_FALSE(s_device == NULL, ESP_ERR_INVALID_STATE, TAG, "already initialised");

    const i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = AXP2101_I2C_ADDRESS,
        .scl_speed_hz    = AXP2101_I2C_SPEED_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &device_config, &s_device),
                        TAG, "add device at 0x%02X", AXP2101_I2C_ADDRESS);

    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG, "no memory for mutex");

    xSemaphoreTake(s_lock, portMAX_DELAY);

    // Report (don't change) the charger and fuel gauge switches. Both should be
    // on from the factory; if one is off, that's worth knowing, not "fixing".
    uint8_t control = 0;
    esp_err_t err = read_register(REG_CHARGER_GAUGE_CTRL, &control);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Charger %s, fuel gauge %s (left unchanged)",
                 (control & CTRL_CHARGING_ENABLE) ? "enabled" : "DISABLED",
                 (control & CTRL_FUEL_GAUGE_ENABLE) ? "enabled" : "DISABLED");
    }

    // Write 1 of 2: charge current limit -> 400 mA, logged before and after.
    if (err == ESP_OK) {
        log_charge_settings("before");
        err = limit_charge_current_to_400ma();
        log_charge_settings("after");
    }

    // Write 2 of 2: turn on the USB-voltage and system-voltage ADC channels,
    // keeping every other bit exactly as it was (read-modify-write).
    uint8_t adc_enable = 0;
    if (err == ESP_OK) {
        err = read_register(REG_ADC_ENABLE, &adc_enable);
    }
    if (err == ESP_OK) {
        const uint8_t wanted = adc_enable | ADC_ENABLE_VBUS | ADC_ENABLE_VSYS;
        if (wanted != adc_enable) {
            err = write_register(REG_ADC_ENABLE, wanted);
        }
        ESP_LOGI(TAG, "ADC channels: 0x%02X -> 0x%02X", adc_enable, wanted);
    }

    xSemaphoreGive(s_lock);
    ESP_RETURN_ON_ERROR(err, TAG, "init failed");

    ESP_LOGI(TAG, "Ready at 0x%02X", AXP2101_I2C_ADDRESS);
    return ESP_OK;
}

esp_err_t axp2101_set_aldo2(bool on)
{
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call axp2101_init first");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t reg = 0;
    esp_err_t err = read_register(REG_LDO_ONOFF, &reg);
    if (err == ESP_OK) {
        const uint8_t wanted = on ? (uint8_t)(reg | ALDO2_ENABLE) : (uint8_t)(reg & ~ALDO2_ENABLE);
        if (wanted != reg) {
            err = write_register(REG_LDO_ONOFF, wanted);
        }
        uint8_t check = 0;
        if (err == ESP_OK) {
            err = read_register(REG_LDO_ONOFF, &check);
        }
        if (err == ESP_OK && ((check & ALDO2_ENABLE) != 0) != on) {
            ESP_LOGE(TAG, "ALDO2 did not stick: REG90=0x%02X, wanted %s", check, on ? "on" : "off");
            err = ESP_FAIL;
        } else if (err == ESP_OK) {
            ESP_LOGI(TAG, "ALDO2 %s (REG90=0x%02X)", on ? "on" : "off", check);
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t axp2101_read_status(axp2101_status_t *status)
{
    ESP_RETURN_ON_FALSE(status != NULL, ESP_ERR_INVALID_ARG, TAG, "status is NULL");
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call axp2101_init first");

    uint8_t status1, status2, percent;
    esp_err_t err;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    err = read_register(REG_STATUS1, &status1);
    if (err == ESP_OK) err = read_register(REG_STATUS2, &status2);
    if (err == ESP_OK) err = read_adc_mv(REG_VBAT_HIGH, REG_VBAT_LOW, &status->battery_mv);
    if (err == ESP_OK) err = read_adc_mv(REG_VBUS_HIGH, REG_VBUS_LOW, &status->usb_mv);
    if (err == ESP_OK) err = read_adc_mv(REG_VSYS_HIGH, REG_VSYS_LOW, &status->system_mv);
    if (err == ESP_OK) err = read_register(REG_BATTERY_PERCENT, &percent);
    xSemaphoreGive(s_lock);

    ESP_RETURN_ON_ERROR(err, TAG, "status read failed");

    status->usb_power_good  = (status1 & STATUS1_VBUS_GOOD) != 0;
    status->battery_present = (status1 & STATUS1_BATTERY_PRESENT) != 0;

    const uint8_t charge_code = status2 & STATUS2_CHARGE_STATE_MASK;
    status->charge_state = (charge_code <= AXP2101_CHARGE_NOT_CHARGING)
                               ? (axp2101_charge_state_t)charge_code
                               : AXP2101_CHARGE_UNKNOWN;

    status->battery_flow = (axp2101_battery_flow_t)((status2 >> STATUS2_FLOW_SHIFT) & STATUS2_FLOW_MASK);

    // The gauge should never exceed 100, but clamp so a glitch can't show "255%".
    status->battery_percent = (percent > 100) ? 100 : percent;

    return ESP_OK;
}

const char *axp2101_charge_state_name(axp2101_charge_state_t state)
{
    switch (state) {
    case AXP2101_CHARGE_TRICKLE:          return "trickle charging";
    case AXP2101_CHARGE_PRECHARGE:        return "pre-charging";
    case AXP2101_CHARGE_CONSTANT_CURRENT: return "charging (constant current)";
    case AXP2101_CHARGE_CONSTANT_VOLTAGE: return "charging (topping off)";
    case AXP2101_CHARGE_DONE:             return "charged";
    case AXP2101_CHARGE_NOT_CHARGING:     return "not charging";
    default:                              return "unknown";
    }
}

const char *axp2101_battery_flow_name(axp2101_battery_flow_t flow)
{
    switch (flow) {
    case AXP2101_BATTERY_IDLE:        return "idle";
    case AXP2101_BATTERY_CHARGING:    return "charging";
    case AXP2101_BATTERY_DISCHARGING: return "discharging";
    default:                          return "unknown";
    }
}
