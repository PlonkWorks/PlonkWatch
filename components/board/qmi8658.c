#include "qmi8658.h"

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "qmi8658";

// ---------------------------------------------------------------------------
// Bus settings
// ---------------------------------------------------------------------------
#define QMI8658_I2C_ADDRESS    0x6B    // SA0 tied low on this board (schematic V1.0)
#define QMI8658_I2C_SPEED_HZ   400000
#define I2C_TIMEOUT_MS         50

// ---------------------------------------------------------------------------
// Registers (datasheet Table 20, "UI Register Overview")
// ---------------------------------------------------------------------------
#define REG_WHO_AM_I     0x00
#define REG_REVISION_ID  0x01
#define REG_CTRL1        0x02  // serial interface (+ INT pin enables on newer silicon)
#define REG_CTRL2        0x03  // accelerometer range + data rate
#define REG_CTRL7        0x08  // sensor enables
#define REG_CTRL8        0x09  // "reserved" in Rev 0.6; selects the CTRL9 handshake bit on newer silicon
#define REG_CTRL9        0x0A  // host commands (the "CTRL9 protocol", 5.8)
#define REG_CAL1_L       0x0B  // command data buffer, low byte
#define REG_CAL1_H       0x0C  // command data buffer, high byte
#define REG_STATUSINT    0x2D  // CTRL9 "command done" (bit 7) on newer silicon
#define REG_STATUS1      0x2F  // wake-on-motion = bit 2 (datasheet 9.3)
// One burst from TIMESTAMP_L covers: timestamp (0x30-0x32, 24-bit sample
// counter), temperature (0x33-0x34), then AX_L..AZ_H (0x35-0x3A).
#define REG_TIMESTAMP_L  0x30
#define SAMPLE_BURST_LEN 11
#define REG_RESET_RESULT 0x4D  // reads 0x80 once a soft reset has finished (newer silicon)
#define REG_RESET        0x60  // soft reset (Table 20); the value comes from SensorLib

#define WHO_AM_I_QMI8658 0x05

// ---------------------------------------------------------------------------
// ⚠ NEWER SILICON THAN OUR DATASHEET, AND SOME QUIRKS
// Our chip reports REVISION_ID 0x7C; datasheet Rev 0.6 describes 0x68. What
// differs, and how we know (tested on our unit 2026-11-13 unless marked):
//   1. SOFT RESET first: write 0xB0 to RESET (0x60), wait for 0x4D == 0x80.
//      The IMU is on the main 3.3 V rail, so it does NOT reset with the ESP32
//      and keeps the previous firmware's state. Tested: without it, no samples.
//   2. CTRL9 handshake: "command done" is STATUSINT bit 7 (not STATUS1 bit 0);
//      the host ACKs by writing 0x00 to CTRL9, then waits for the bit to clear.
//      Tested: the Rev 0.6 handshake times out.
//   3. CTRL8 bit 7 selects STATUSINT bit 7 as that handshake flag. From
//      SensorLib; set for certainty, not independently tested.
//   4. CTRL1 bit 3 enables the INT1 pin (bit 4 = INT2); "reserved" in Rev 0.6.
//      From SensorLib. Tested: with it, wake-on-motion reaches GPIO21.
//   5. QUIRK: the FIRST accelerometer enable after a soft reset doesn't start
//      sampling, even though CTRL2/CTRL7 read back correctly; the second one
//      does, instantly. Not a timing issue (a 100 ms pause doesn't help).
//      Tested over 4 experiments, tracked with the sample timestamp (0x30).
//      So init() "primes" the accelerometer once.
//   6. In wake-on-motion mode the chip publishes NO samples: the timestamp
//      freezes and the data registers hold the last sample from before. To read
//      orientation after a wake, switch to streaming mode. Tested.
//   7. The sample timestamp restarts from 0 whenever the accelerometer is
//      re-enabled, so "fresh" means "different from before", not "bigger". Tested.
//   8. Datasheet Rev 0.9 section 9.3 says reading STATUS1 resets INT1 to its
//      initial value. Not always on our chip: seen 2026-11-14, INT1 stayed
//      high for minutes, with the watch still on a desk in wake-on-motion
//      mode, while STATUS1 was read every 500 ms. raise.c re-arms
//      wake-on-motion when that happens (9.4: arming sets the pin up afresh).
// Wake-on-motion end to end (tested with the vibration motor as the shaker):
// motion sets STATUS1 bit 2 (0x04), as datasheet 9.3 says; the register table
// calling STATUS1 bits 7:1 "reserved" is wrong. The motor shakes the board by
// only 10-53 mg, so at a 100 mg threshold a notification buzz won't wake us.
// Source for 1-4: SensorLib (MIT, github.com/lewisxhe/SensorLib,
// SensorQMI8658.hpp: reset(), initImpl(), writeCommand(), enableINT()), the
// library Waveshare's own Arduino examples use on this board.
// ---------------------------------------------------------------------------

// Soft reset (quirk 1)
#define RESET_COMMAND        0xB0
#define RESET_DONE_VALUE     0x80
#define RESET_SETTLE_MS      2     // the chip ignores I2C while it resets
#define RESET_TIMEOUT_MS     100   // SensorLib: "maximum 15 ms"

// CTRL1 (Table 24): bit 6 = register address auto-increment (needed for burst
// reads), bit 5 = big-endian (we want LITTLE-endian, so 0; documented as
// SPI-only, set explicitly anyway). Bit 3 = INT1 pin enable (quirk 4).
#define CTRL1_AUTO_INCREMENT_LITTLE_ENDIAN 0x40
#define CTRL1_INT1_ENABLE                  (1 << 3)

// CTRL2 (Table 24): bits 6:4 = range, bits 3:0 = data rate.
#define CTRL2_RANGE_4G           (0x1 << 4)   // +/-4 g
#define CTRL2_ODR_LOW_POWER_21HZ 0x0D         // 1101: low-power mode, 21 Hz, 58% duty
#define CTRL2_ACCEL_SETTINGS     (CTRL2_RANGE_4G | CTRL2_ODR_LOW_POWER_21HZ)
#define ACCEL_LSB_PER_G          8192         // at +/-4 g (Table 7)

// CTRL7 (Table 24): bit 0 = accelerometer on. Gyro (bit 1) deliberately off.
#define CTRL7_ALL_OFF            0x00
#define CTRL7_ACCEL_ON           0x01

// CTRL8 bit 7 = use STATUSINT bit 7 as the CTRL9 "command done" flag (quirk 3).
#define CTRL8_HANDSHAKE_VIA_STATUSINT 0x80

// CTRL9 commands (Table 30, "CTRL9 Register CMND Values")
#define CTRL9_CMD_ACK               0x00  // host acknowledges "command done" (quirk 2)
#define CTRL9_CMD_WRITE_WOM_SETTING 0x08

// Status bits
#define STATUSINT_CMD_DONE       (1 << 7)  // quirk 2
#define STATUS1_WAKE_ON_MOTION   (1 << 2)  // datasheet 9.3; SensorLib agrees; tested (0x04)

// CAL1_H for wake-on-motion (Table 33): bits 7:6 = interrupt pin + idle level,
// bits 5:0 = blanking time in accelerometer samples (ignored at startup).
#define WOM_USE_INT1_IDLE_LOW    (0x0 << 6)   // 00: INT1, initial value 0
#define WOM_BLANKING_SAMPLES     4            // ~190 ms at 21 Hz: skip startup wobble
#define WOM_THRESHOLD_DISABLED   0            // threshold 0 = WoM off (Table 33, 9.6)

// The one-time "prime" in init (quirk 5): accelerometer on this long, then off.
#define PRIME_ON_MS              50

// Polling for CTRL9 commands and the soft reset.
#define CTRL9_TIMEOUT_MS         100
#define POLL_INTERVAL_MS         2

// What the chip is doing right now; decides how to leave the current mode.
typedef enum {
    MODE_OFF,          // sensors off
    MODE_STREAMING,    // accelerometer sampling at 21 Hz; data readable
    MODE_MOTION_WAKE,  // wake-on-motion armed; NO data published (quirk 6)
} imu_mode_t;

static i2c_master_dev_handle_t s_device;
static imu_mode_t s_mode = MODE_OFF;
// Guards multi-step sequences (mode changes and their CTRL9 handshakes).
static SemaphoreHandle_t s_lock;

// ---------------------------------------------------------------------------
// Register access
// ---------------------------------------------------------------------------
static esp_err_t read_registers(uint8_t first_reg, uint8_t *values, size_t count)
{
    return i2c_master_transmit_receive(s_device, &first_reg, 1, values, count, I2C_TIMEOUT_MS);
}

static esp_err_t write_register(uint8_t reg, uint8_t value)
{
    const uint8_t frame[2] = {reg, value};
    return i2c_master_transmit(s_device, frame, sizeof(frame), I2C_TIMEOUT_MS);
}

// Wait until STATUSINT's "command done" bit equals `want_set` (or time out).
static esp_err_t wait_for_cmd_done(bool want_set, uint8_t command)
{
    for (int waited_ms = 0; waited_ms < CTRL9_TIMEOUT_MS; waited_ms += POLL_INTERVAL_MS) {
        uint8_t statusint;
        ESP_RETURN_ON_ERROR(read_registers(REG_STATUSINT, &statusint, 1), TAG, "read STATUSINT");
        if (((statusint & STATUSINT_CMD_DONE) != 0) == want_set) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_INTERVAL_MS));
    }
    ESP_LOGE(TAG, "CTRL9 command 0x%02X: timed out waiting for done=%d", command, want_set);
    return ESP_ERR_TIMEOUT;
}

// Run one CTRL9 command with this silicon's handshake (quirk 2): write the
// command, wait for "done", ACK it, wait for "done" to clear.
static esp_err_t run_ctrl9_command(uint8_t command)
{
    ESP_RETURN_ON_ERROR(write_register(REG_CTRL9, command), TAG, "write CTRL9");
    ESP_RETURN_ON_ERROR(wait_for_cmd_done(true, command), TAG, "command not done");
    ESP_RETURN_ON_ERROR(write_register(REG_CTRL9, CTRL9_CMD_ACK), TAG, "write CTRL9 ACK");
    ESP_RETURN_ON_ERROR(wait_for_cmd_done(false, command), TAG, "ACK not taken");
    return ESP_OK;
}

// Write the wake-on-motion settings and apply them (datasheet 9.4 steps 3-4).
// A threshold of 0 turns WoM off (datasheet 9.6).
static esp_err_t write_wom_settings(uint8_t threshold_mg)
{
    ESP_RETURN_ON_ERROR(write_register(REG_CAL1_L, threshold_mg), TAG, "write CAL1_L");
    ESP_RETURN_ON_ERROR(write_register(REG_CAL1_H, WOM_USE_INT1_IDLE_LOW | WOM_BLANKING_SAMPLES),
                        TAG, "write CAL1_H");
    // The CTRL9 command that applies CAL1: Waveshare's component leaves this out.
    return run_ctrl9_command(CTRL9_CMD_WRITE_WOM_SETTING);
}

// Soft reset and wait for the chip to report it's done (quirk 1).
static esp_err_t soft_reset(void)
{
    // A write during the reset may not be acknowledged, so ignore its result.
    write_register(REG_RESET, RESET_COMMAND);
    vTaskDelay(pdMS_TO_TICKS(RESET_SETTLE_MS));
    for (int waited_ms = 0; waited_ms < RESET_TIMEOUT_MS; waited_ms += POLL_INTERVAL_MS) {
        uint8_t result;
        if (read_registers(REG_RESET_RESULT, &result, 1) == ESP_OK && result == RESET_DONE_VALUE) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_INTERVAL_MS));
    }
    ESP_LOGE(TAG, "soft reset did not complete");
    return ESP_ERR_TIMEOUT;
}

// Switch the accelerometer on once and off again, so the NEXT enable actually
// starts sampling (quirk 5).
static esp_err_t prime_accelerometer(void)
{
    ESP_RETURN_ON_ERROR(write_register(REG_CTRL2, CTRL2_ACCEL_SETTINGS), TAG, "write CTRL2");
    ESP_RETURN_ON_ERROR(write_register(REG_CTRL7, CTRL7_ACCEL_ON), TAG, "write CTRL7");
    vTaskDelay(pdMS_TO_TICKS(PRIME_ON_MS));
    return write_register(REG_CTRL7, CTRL7_ALL_OFF);
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
esp_err_t qmi8658_init(i2c_master_bus_handle_t bus)
{
    ESP_RETURN_ON_FALSE(bus != NULL, ESP_ERR_INVALID_ARG, TAG, "no I2C bus");
    ESP_RETURN_ON_FALSE(s_device == NULL, ESP_ERR_INVALID_STATE, TAG, "already initialised");

    const i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = QMI8658_I2C_ADDRESS,
        .scl_speed_hz    = QMI8658_I2C_SPEED_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &device_config, &s_device),
                        TAG, "add device at 0x%02X", QMI8658_I2C_ADDRESS);

    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG, "no memory for mutex");

    ESP_RETURN_ON_ERROR(soft_reset(), TAG, "reset");

    // Make sure we're talking to the right chip before configuring anything.
    uint8_t who_am_i, revision;
    ESP_RETURN_ON_ERROR(read_registers(REG_WHO_AM_I, &who_am_i, 1), TAG, "read WHO_AM_I");
    ESP_RETURN_ON_ERROR(read_registers(REG_REVISION_ID, &revision, 1), TAG, "read REVISION_ID");
    ESP_RETURN_ON_FALSE(who_am_i == WHO_AM_I_QMI8658, ESP_ERR_NOT_FOUND, TAG,
                        "WHO_AM_I is 0x%02X, expected 0x%02X", who_am_i, WHO_AM_I_QMI8658);

    ESP_RETURN_ON_ERROR(write_register(REG_CTRL1, CTRL1_AUTO_INCREMENT_LITTLE_ENDIAN | CTRL1_INT1_ENABLE),
                        TAG, "write CTRL1");
    ESP_RETURN_ON_ERROR(write_register(REG_CTRL8, CTRL8_HANDSHAKE_VIA_STATUSINT), TAG, "write CTRL8");
    ESP_RETURN_ON_ERROR(prime_accelerometer(), TAG, "prime");
    s_mode = MODE_OFF;

    ESP_LOGI(TAG, "Ready at 0x%02X (WHO_AM_I 0x%02X, revision 0x%02X)", QMI8658_I2C_ADDRESS, who_am_i, revision);
    return ESP_OK;
}

esp_err_t qmi8658_start_streaming(void)
{
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call qmi8658_init first");

    esp_err_t err;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    do {
        // Sensors off before changing anything.
        if ((err = write_register(REG_CTRL7, CTRL7_ALL_OFF)) != ESP_OK) break;
        // Leaving wake-on-motion: threshold 0 + the CTRL9 command (datasheet 9.6).
        if (s_mode == MODE_MOTION_WAKE && (err = write_wom_settings(WOM_THRESHOLD_DISABLED)) != ESP_OK) break;
        if ((err = write_register(REG_CTRL2, CTRL2_ACCEL_SETTINGS)) != ESP_OK) break;
        err = write_register(REG_CTRL7, CTRL7_ACCEL_ON);
    } while (0);
    if (err == ESP_OK) {
        s_mode = MODE_STREAMING;
    }
    xSemaphoreGive(s_lock);

    ESP_RETURN_ON_ERROR(err, TAG, "start streaming failed");
    return ESP_OK;
}

esp_err_t qmi8658_start_motion_wake(uint8_t threshold_mg)
{
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call qmi8658_init first");
    // 0 means "WoM disabled" to the chip (Table 33), so refuse it here.
    ESP_RETURN_ON_FALSE(threshold_mg > 0, ESP_ERR_INVALID_ARG, TAG, "threshold must be 1-255 mg");

    // The datasheet's procedure, step by step (section 9.4, Figure 10).
    esp_err_t err;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    do {
        // 1. Disable sensors.
        if ((err = write_register(REG_CTRL7, CTRL7_ALL_OFF)) != ESP_OK) break;
        // 2. Accelerometer range and data rate (a low-power rate, as WoM requires).
        if ((err = write_register(REG_CTRL2, CTRL2_ACCEL_SETTINGS)) != ESP_OK) break;
        // 3 + 4. Threshold, interrupt pin, blanking; then apply with CTRL9.
        if ((err = write_wom_settings(threshold_mg)) != ESP_OK) break;
        // 5. Accelerometer on.
        err = write_register(REG_CTRL7, CTRL7_ACCEL_ON);
    } while (0);
    if (err == ESP_OK) {
        s_mode = MODE_MOTION_WAKE;
    }
    xSemaphoreGive(s_lock);

    ESP_RETURN_ON_ERROR(err, TAG, "wake-on-motion setup failed");
    return ESP_OK;
}

esp_err_t qmi8658_check_motion(bool *motion_detected, uint8_t *raw_status1)
{
    ESP_RETURN_ON_FALSE(motion_detected != NULL, ESP_ERR_INVALID_ARG, TAG, "NULL argument");
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call qmi8658_init first");

    uint8_t status1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t err = read_registers(REG_STATUS1, &status1, 1);
    xSemaphoreGive(s_lock);
    ESP_RETURN_ON_ERROR(err, TAG, "read STATUS1");

    *motion_detected = (status1 & STATUS1_WAKE_ON_MOTION) != 0;
    if (raw_status1 != NULL) {
        *raw_status1 = status1;
    }
    return ESP_OK;
}

esp_err_t qmi8658_read_accel(qmi8658_accel_t *accel)
{
    ESP_RETURN_ON_FALSE(accel != NULL, ESP_ERR_INVALID_ARG, TAG, "NULL argument");
    ESP_RETURN_ON_FALSE(s_device != NULL, ESP_ERR_INVALID_STATE, TAG, "call qmi8658_init first");

    // Timestamp + temperature + acceleration in one burst (auto-increment is on),
    // so the sample counter and the data always belong together.
    uint8_t raw[SAMPLE_BURST_LEN];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t err = read_registers(REG_TIMESTAMP_L, raw, sizeof(raw));
    xSemaphoreGive(s_lock);
    ESP_RETURN_ON_ERROR(err, TAG, "read accel");

    // raw[0..2] = timestamp (little-endian), raw[3..4] = temperature (unused),
    // raw[5..10] = X, Y, Z as little-endian 16-bit pairs.
    accel->sample_number = (uint32_t)raw[0] | ((uint32_t)raw[1] << 8) | ((uint32_t)raw[2] << 16);
    const int16_t x = (int16_t)((raw[6] << 8) | raw[5]);
    const int16_t y = (int16_t)((raw[8] << 8) | raw[7]);
    const int16_t z = (int16_t)((raw[10] << 8) | raw[9]);

    // counts -> milli-g. 32-bit math so the multiply can't overflow.
    accel->x_mg = (int16_t)((int32_t)x * 1000 / ACCEL_LSB_PER_G);
    accel->y_mg = (int16_t)((int32_t)y * 1000 / ACCEL_LSB_PER_G);
    accel->z_mg = (int16_t)((int32_t)z * 1000 / ACCEL_LSB_PER_G);
    return ESP_OK;
}

const char *qmi8658_mode_name(void)
{
    switch (s_mode) {
    case MODE_OFF:         return "off";
    case MODE_STREAMING:   return "streaming";
    case MODE_MOTION_WAKE: return "motion wake";
    }
    return "unknown";
}
