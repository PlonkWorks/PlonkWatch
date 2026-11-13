#include "i2c_scan.h"

#include "esp_log.h"

static const char *TAG = "i2c_scan";

// Valid 7-bit addresses. 0x00-0x07 and 0x78-0x7F are reserved by the I2C spec.
#define FIRST_ADDRESS 0x08
#define LAST_ADDRESS  0x77

// How long to wait for an ACK at each address. Generous: a scan only runs at boot.
#define PROBE_TIMEOUT_MS 50

// The chips we EXPECT on this bus, with the address each one usually uses.
// Only the AXP2101's address is stated by Waveshare. The rest are datasheet
// defaults or other people's board configs, so this scan is what confirms them.
typedef struct {
    uint8_t address;
    const char *chip;
} expected_chip_t;

static const expected_chip_t EXPECTED_CHIPS[] = {
    {0x18, "ES8311 audio codec (datasheet default)"},
    {0x34, "AXP2101 power manager (Waveshare docs)"},
    {0x38, "FT3168 touch (chronos-navio board profile)"},
    {0x40, "ES7210 mic ADC (datasheet default)"},
    {0x51, "PCF85063 RTC (datasheet: fixed address)"},
    {0x6A, "QMI8658 IMU (SA0 low)"},
    {0x6B, "QMI8658 IMU (SA0 high)"},
};

static const char *guess_chip(uint8_t address)
{
    for (size_t i = 0; i < sizeof(EXPECTED_CHIPS) / sizeof(EXPECTED_CHIPS[0]); i++) {
        if (EXPECTED_CHIPS[i].address == address) {
            return EXPECTED_CHIPS[i].chip;
        }
    }
    return "unknown";
}

size_t i2c_scan_bus(i2c_master_bus_handle_t bus, i2c_scan_hit_t *hits, size_t max_hits)
{
    size_t hit_count = 0;

    ESP_LOGI(TAG, "Scanning I2C bus, addresses 0x%02X-0x%02X...", FIRST_ADDRESS, LAST_ADDRESS);

    for (uint8_t address = FIRST_ADDRESS; address <= LAST_ADDRESS; address++) {
        esp_err_t result = i2c_master_probe(bus, address, PROBE_TIMEOUT_MS);

        if (result == ESP_OK) {
            const char *chip = guess_chip(address);
            ESP_LOGI(TAG, "  found 0x%02X  -> %s", address, chip);
            if (hit_count < max_hits) {
                hits[hit_count].address = address;
                hits[hit_count].likely_chip = chip;
            }
            hit_count++;
        } else if (result == ESP_ERR_TIMEOUT) {
            // A timeout (not a plain "nobody home") points at a bus problem,
            // e.g. a chip holding SDA low. Worth shouting about.
            ESP_LOGW(TAG, "  0x%02X timed out: is the bus stuck?", address);
        }
        // ESP_ERR_NOT_FOUND = nothing at this address, which is normal.
    }

    ESP_LOGI(TAG, "Scan done: %u chip(s) answered", (unsigned)hit_count);
    return hit_count;
}
