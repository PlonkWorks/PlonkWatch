#include "pcf85063.h"

#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "pcf85063";

// ---------------------------------------------------------------------------
// Bus settings
// ---------------------------------------------------------------------------
#define PCF85063_I2C_ADDRESS   0x51    // datasheet 8.4: A2h/A3h as 8-bit write/read
#define PCF85063_I2C_SPEED_HZ  400000  // datasheet 1: max 400 kbit/s
#define I2C_TIMEOUT_MS         50

// ---------------------------------------------------------------------------
// Registers (datasheet 8.1, Table 5)
// ---------------------------------------------------------------------------
#define REG_CONTROL_1          0x00  // 8.2.1
#define REG_CONTROL_2          0x01  // 8.2.2
#define REG_SECONDS            0x04  // 8.3.1, first of the 7 time registers (04h-0Ah)
#define TIME_REGISTER_COUNT    7     // seconds, minutes, hours, days, weekdays, months, years

// Control_1 bits
#define CONTROL_1_STOP         (1 << 5)  // 1 = prescaler held in reset, clock frozen (7.2.1.2 in Rev 7.3)
#define CONTROL_1_12_HOUR_MODE (1 << 1)  // 0 = 24-hour mode (the default, and what we use)

// Control_2 fields (8.2.2, Table 9 and Table 11)
#define CONTROL_2_ALARM_FLAG       (1 << 6)  // AF: write 0 clears it, write 1 leaves it unchanged
#define CONTROL_2_TIMER_FLAG       (1 << 3)  // TF: same "write 1 = unchanged" rule (8.2.2.1)
#define CONTROL_2_CLKOUT_MASK      0x07      // COF[2:0]
#define CONTROL_2_CLKOUT_OFF       0x07      // COF = 111: CLKOUT disabled, pin held LOW

// Seconds register bit 7: "oscillator stop" (8.3.1.1). 1 = time can't be trusted.
#define SECONDS_OSCILLATOR_STOPPED (1 << 7)

// Masks for the BCD fields of each time register (8.3.1 to 8.3.7)
#define SECONDS_MASK  0x7F
#define MINUTES_MASK  0x7F
#define HOURS_MASK    0x3F  // 24-hour mode
#define DAYS_MASK     0x3F
#define WEEKDAY_MASK  0x07
#define MONTHS_MASK   0x1F
#define YEARS_MASK    0xFF

// The chip stores a 2-digit year; we treat it as 2000-2099. struct tm counts from 1900.
#define CHIP_YEAR_ZERO_AS_TM_YEAR  100

static i2c_master_dev_handle_t s_device;

// ---------------------------------------------------------------------------
// BCD helpers: the chip stores each number as two decimal digits in one byte,
// e.g. 59 is stored as 0x59.
// ---------------------------------------------------------------------------
static bool bcd_is_valid(uint8_t bcd)
{
    return (bcd & 0x0F) <= 9 && (bcd >> 4) <= 9;
}

static int bcd_to_int(uint8_t bcd)
{
    return (bcd >> 4) * 10 + (bcd & 0x0F);
}

static uint8_t int_to_bcd(int value)
{
    return (uint8_t)(((value / 10) << 4) | (value % 10));
}

// ---------------------------------------------------------------------------
// Register access
// ---------------------------------------------------------------------------
static esp_err_t read_registers(uint8_t first_reg, uint8_t *values, size_t count)
{
    // The chip auto-increments its register address (datasheet 8), so one
    // transaction reads `count` consecutive registers.
    return i2c_master_transmit_receive(s_device, &first_reg, 1, values, count, I2C_TIMEOUT_MS);
}

static esp_err_t write_registers(uint8_t first_reg, const uint8_t *values, size_t count)
{
    uint8_t frame[1 + TIME_REGISTER_COUNT];
    if (count > TIME_REGISTER_COUNT) {
        return ESP_ERR_INVALID_SIZE;
    }
    frame[0] = first_reg;
    for (size_t i = 0; i < count; i++) {
        frame[1 + i] = values[i];
    }
    return i2c_master_transmit(s_device, frame, 1 + count, I2C_TIMEOUT_MS);
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
esp_err_t pcf85063_init(i2c_master_bus_handle_t bus)
{
    ESP_RETURN_ON_FALSE(bus != NULL, ESP_ERR_INVALID_ARG, TAG, "no I2C bus");
    ESP_RETURN_ON_FALSE(s_device == NULL, ESP_ERR_INVALID_STATE, TAG, "already initialised");

    const i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = PCF85063_I2C_ADDRESS,
        .scl_speed_hz    = PCF85063_I2C_SPEED_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &device_config, &s_device),
                        TAG, "add device at 0x%02X", PCF85063_I2C_ADDRESS);

    // We only speak 24-hour mode (the chip's default). If something switched it
    // to 12-hour mode, switch it back. The stored hours were written in 12-hour
    // format, so the time is wrong until it's set again: we warn loudly.
    uint8_t control_1;
    ESP_RETURN_ON_ERROR(read_registers(REG_CONTROL_1, &control_1, 1), TAG, "read Control_1");
    if (control_1 & CONTROL_1_12_HOUR_MODE) {
        ESP_LOGW(TAG, "RTC was in 12-hour mode; switching to 24-hour. Set the time again.");
        const uint8_t fixed = control_1 & ~CONTROL_1_12_HOUR_MODE;
        ESP_RETURN_ON_ERROR(write_registers(REG_CONTROL_1, &fixed, 1), TAG, "write Control_1");
    }

    // Turn off the CLKOUT pin. It outputs 32.768 kHz from power-on, but on this
    // board it's not connected to anything (schematic V1.0: pin 9 is marked
    // no-connect). Off, the chip draws ~0.2 uA instead of ~3.8 uA (datasheet
    // Fig 27, 3.3 V); that matters because this chip runs from the battery even
    // while the watch is powered off.
    //
    // The alarm (AF) and timer (TF) flags in the same register are cleared by
    // writing 0 and left alone by writing 1 (8.2.2.1), so we always write them
    // as 1: a flag that happens to fire mid-update can't get wiped.
    uint8_t control_2;
    ESP_RETURN_ON_ERROR(read_registers(REG_CONTROL_2, &control_2, 1), TAG, "read Control_2");
    if ((control_2 & CONTROL_2_CLKOUT_MASK) != CONTROL_2_CLKOUT_OFF) {
        const uint8_t wanted = (control_2 & ~CONTROL_2_CLKOUT_MASK) | CONTROL_2_CLKOUT_OFF |
                               CONTROL_2_ALARM_FLAG | CONTROL_2_TIMER_FLAG;
        ESP_RETURN_ON_ERROR(write_registers(REG_CONTROL_2, &wanted, 1), TAG, "write Control_2");
    }
    uint8_t check;
    ESP_RETURN_ON_ERROR(read_registers(REG_CONTROL_2, &check, 1), TAG, "re-read Control_2");
    ESP_LOGI(TAG, "CLKOUT %s (Control_2: 0x%02X -> 0x%02X)",
             (check & CONTROL_2_CLKOUT_MASK) == CONTROL_2_CLKOUT_OFF ? "off" : "STILL ON",
             control_2, check);

    ESP_LOGI(TAG, "Ready at 0x%02X", PCF85063_I2C_ADDRESS);
    return ESP_OK;
}

esp_err_t pcf85063_read_time(struct tm *utc, bool *time_is_valid)
{
    ESP_RETURN_ON_FALSE(utc != NULL && time_is_valid != NULL, ESP_ERR_INVALID_ARG, TAG, "NULL argument");
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call pcf85063_init first");

    // All 7 time registers in ONE transaction: the chip freezes its counters
    // during an access, so this can't return minutes from one second and hours
    // from the next (datasheet 8.4).
    uint8_t raw[TIME_REGISTER_COUNT];
    ESP_RETURN_ON_ERROR(read_registers(REG_SECONDS, raw, sizeof(raw)), TAG, "read time");

    const bool oscillator_stopped = (raw[0] & SECONDS_OSCILLATOR_STOPPED) != 0;

    const uint8_t seconds = raw[0] & SECONDS_MASK;
    const uint8_t minutes = raw[1] & MINUTES_MASK;
    const uint8_t hours   = raw[2] & HOURS_MASK;
    const uint8_t days    = raw[3] & DAYS_MASK;
    const uint8_t weekday = raw[4] & WEEKDAY_MASK;
    const uint8_t months  = raw[5] & MONTHS_MASK;
    const uint8_t years   = raw[6] & YEARS_MASK;

    const bool digits_ok = bcd_is_valid(seconds) && bcd_is_valid(minutes) && bcd_is_valid(hours) &&
                           bcd_is_valid(days) && bcd_is_valid(months) && bcd_is_valid(years);

    *utc = (struct tm){
        .tm_sec   = bcd_to_int(seconds),
        .tm_min   = bcd_to_int(minutes),
        .tm_hour  = bcd_to_int(hours),
        .tm_mday  = bcd_to_int(days),
        .tm_wday  = weekday,                   // 0 = Sunday, same as the chip (Table 25)
        .tm_mon   = bcd_to_int(months) - 1,    // chip: 1-12, struct tm: 0-11
        .tm_year  = bcd_to_int(years) + CHIP_YEAR_ZERO_AS_TM_YEAR,
        .tm_isdst = 0,                         // UTC has no daylight saving
    };

    const bool in_range = utc->tm_sec <= 59 && utc->tm_min <= 59 && utc->tm_hour <= 23 &&
                          utc->tm_mday >= 1 && utc->tm_mday <= 31 &&
                          utc->tm_mon >= 0 && utc->tm_mon <= 11 && weekday <= 6;

    *time_is_valid = !oscillator_stopped && digits_ok && in_range;
    return ESP_OK;
}

esp_err_t pcf85063_write_time(const struct tm *utc)
{
    ESP_RETURN_ON_FALSE(utc != NULL, ESP_ERR_INVALID_ARG, TAG, "NULL argument");
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call pcf85063_init first");

    const int chip_year = utc->tm_year - CHIP_YEAR_ZERO_AS_TM_YEAR;
    ESP_RETURN_ON_FALSE(chip_year >= 0 && chip_year <= 99, ESP_ERR_INVALID_ARG, TAG,
                        "year %d is outside 2000-2099", utc->tm_year + 1900);

    // Writing the seconds register with bit 7 = 0 also clears the "oscillator
    // stopped" flag (datasheet 8.3.1.1). All 7 registers go in ONE transaction
    // (datasheet 8.4). The new second starts counting from the chip's running
    // prescaler, so the set time can be up to ~1 s early; fine for a watch that
    // re-syncs from the phone.
    const uint8_t raw[TIME_REGISTER_COUNT] = {
        int_to_bcd(utc->tm_sec),
        int_to_bcd(utc->tm_min),
        int_to_bcd(utc->tm_hour),
        int_to_bcd(utc->tm_mday),
        (uint8_t)utc->tm_wday,
        int_to_bcd(utc->tm_mon + 1),
        int_to_bcd(chip_year),
    };
    ESP_RETURN_ON_ERROR(write_registers(REG_SECONDS, raw, sizeof(raw)), TAG, "write time");
    return ESP_OK;
}

// Control_1 as it was before pcf85063_write_time_stopped() set STOP, so the
// release is one short write that restores every other bit.
static uint8_t s_control_1_running;

esp_err_t pcf85063_write_time_stopped(const struct tm *utc)
{
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call pcf85063_init first");

    uint8_t control_1;
    ESP_RETURN_ON_ERROR(read_registers(REG_CONTROL_1, &control_1, 1), TAG, "read Control_1");
    s_control_1_running = control_1 & ~CONTROL_1_STOP;
    const uint8_t stopped = control_1 | CONTROL_1_STOP;
    ESP_RETURN_ON_ERROR(write_registers(REG_CONTROL_1, &stopped, 1), TAG, "set STOP");

    const esp_err_t err = pcf85063_write_time(utc);
    if (err != ESP_OK) {
        // Never leave the clock frozen.
        write_registers(REG_CONTROL_1, &s_control_1_running, 1);
    }
    return err;
}

esp_err_t pcf85063_release_stop(void)
{
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call pcf85063_init first");
    return write_registers(REG_CONTROL_1, &s_control_1_running, 1);
}
