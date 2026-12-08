#include "light_sleep.h"

#include <stdio.h>

#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "bsp/esp-bsp.h"

static const char *TAG = "light_sleep";

// CPU speeds. Full speed while the screen is on or something holds a
// "full speed" lock; otherwise the 40 MHz crystal's own speed, the slowest
// that needs no PLL.
#define CPU_MAX_MHZ 240
#define CPU_MIN_MHZ 40

// In light sleep ESP-IDF disconnects every pin except the wake pins (the S3's
// "GPIO reset workaround", sdkconfig.defaults). These outputs must keep
// driving high while the chip sleeps, or the display could reset or see a
// glitch on its bus. (The motor pin, GPIO18, can float: a 47 k pull-down on
// the board keeps the motor off.)
static const gpio_num_t KEEP_DRIVING_IN_SLEEP[] = {
    BSP_LCD_RST,         // GPIO8:  display reset, active low
    BSP_LCD_TOUCH_RST,   // GPIO9:  touch chip reset, active low
    BSP_LCD_CS,          // GPIO12: display chip-select, high = not selected
};

// The audio chips' I2S lines. Nothing plays or records yet, so these pins are
// never set up and would float into the ES8311 / ES7210 inputs (and light
// sleep disconnects them anyway). A floating CMOS input can draw current.
// Driving the ESP32's outputs low and pulling the codec's output down saved
// ~0.3 mA on this board (astronomical-watch, deep sleep, Waveshare issue #6).
// GPIO45 is a strapping pin, but only at reset; low is its default anyway.
// If audio is ever added, its I2S driver takes these pins over.
static const gpio_num_t AUDIO_OUTPUTS_TO_PARK[] = {
    GPIO_NUM_16,   // I2S MCLK
    GPIO_NUM_40,   // I2S DSDIN (playback data to the ES8311)
    GPIO_NUM_41,   // I2S SCLK
    GPIO_NUM_45,   // I2S LRCK
};
#define AUDIO_INPUT_TO_PARK GPIO_NUM_42   // I2S ASDOUT (data from the ES7210)

static esp_err_t park_unused_audio_pins(void)
{
    for (size_t i = 0; i < sizeof(AUDIO_OUTPUTS_TO_PARK) / sizeof(AUDIO_OUTPUTS_TO_PARK[0]); i++) {
        const gpio_num_t pin = AUDIO_OUTPUTS_TO_PARK[i];
        const gpio_config_t config = {
            .pin_bit_mask = 1ULL << pin,
            .mode         = GPIO_MODE_OUTPUT,
        };
        ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "GPIO%d", pin);
        ESP_RETURN_ON_ERROR(gpio_set_level(pin, 0), TAG, "GPIO%d low", pin);
        ESP_RETURN_ON_ERROR(gpio_sleep_sel_dis(pin), TAG, "keep GPIO%d in sleep", pin);   // stay low in sleep too
    }
    const gpio_config_t input = {
        .pin_bit_mask = 1ULL << AUDIO_INPUT_TO_PARK,
        .mode         = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&input), TAG, "GPIO%d", AUDIO_INPUT_TO_PARK);
    return gpio_sleep_sel_dis(AUDIO_INPUT_TO_PARK);
}

// ---------------------------------------------------------------------------
// Counted interrupts (see light_sleep_add_counted_isr in the header)
// ---------------------------------------------------------------------------
#define MAX_COUNTED_PINS 4   // PWR, IMU INT1, touch INT, and one spare

typedef struct {
    gpio_num_t        pin;
    const char       *name;
    gpio_isr_t        isr;          // the pin's real handler
    void             *isr_arg;
    volatile uint32_t interrupts;   // written only by counted_isr
} counted_pin_t;

static counted_pin_t s_counted_pins[MAX_COUNTED_PINS];
static size_t s_counted_pin_total;

static void IRAM_ATTR counted_isr(void *arg)
{
    counted_pin_t *counted = arg;
    counted->interrupts++;
    counted->isr(counted->isr_arg);
}

esp_err_t light_sleep_add_counted_isr(gpio_num_t pin, const char *name, gpio_isr_t isr, void *isr_arg)
{
    ESP_RETURN_ON_FALSE(s_counted_pin_total < MAX_COUNTED_PINS, ESP_ERR_NO_MEM, TAG,
                        "GPIO%d: raise MAX_COUNTED_PINS", pin);
    counted_pin_t *counted = &s_counted_pins[s_counted_pin_total++];
    counted->pin = pin;
    counted->name = name;
    counted->isr = isr;
    counted->isr_arg = isr_arg;
    counted->interrupts = 0;
    return gpio_isr_handler_add(pin, counted_isr, counted);
}

void light_sleep_print_interrupt_counts(void)
{
    printf("power: wake-pin interrupts since boot:\n");
    printf("power:   %-8s %-6s %10s  %s\n", "pin", "GPIO", "interrupts", "level now");
    for (size_t i = 0; i < s_counted_pin_total; i++) {
        const counted_pin_t *counted = &s_counted_pins[i];
        printf("power:   %-8s %-6d %10lu  %d\n", counted->name, counted->pin,
               (unsigned long)counted->interrupts, gpio_get_level(counted->pin));
    }
}

size_t light_sleep_get_interrupt_counts(uint32_t *counts, size_t max)
{
    for (size_t i = 0; i < s_counted_pin_total && i < max; i++) {
        counts[i] = s_counted_pins[i].interrupts;
    }
    return s_counted_pin_total;
}

const char *light_sleep_counted_pin_name(size_t index)
{
    return index < s_counted_pin_total ? s_counted_pins[index].name : "?";
}

// ---------------------------------------------------------------------------
// Wake-ups: why the chip woke, and how long it had slept
// ---------------------------------------------------------------------------
// Every wake-up costs power, so knowing WHO wakes the chip, and how often,
// tells us where to save. "timer" means a task's timeout or an esp_timer was
// due (ESP-IDF sleeps exactly until the next one), so its sleep lengths hint
// at which: e.g. 1 s = the watch face's tick, 5-20 ms = raise.c's 10 ms IMU
// polling.
//
// On the S3, Bluetooth's own wake-ups ALSO show up as "timer": over 540,000
// wake-ups with the phone connected, the Bluetooth row stayed at 0
// (2026-11-14). The row is kept in case another chip or IDF version reports it.
typedef enum {
    WAKE_TIMER,
    WAKE_PIN,
    WAKE_BLUETOOTH,
    WAKE_OTHER,
    WAKE_CAUSE_COUNT,
} wake_cause_t;

static const char *const WAKE_CAUSE_NAMES[WAKE_CAUSE_COUNT] = {"timer", "wake pin", "Bluetooth", "other"};

// Sleep-length columns: under 5 ms, under 20 ms, ... and the last one is
// "1 s or more".
static const uint32_t SLEEP_LENGTH_LIMITS_MS[] = {5, 20, 50, 100, 300, 1000};
#define SLEEP_LENGTH_COLUMNS (sizeof(SLEEP_LENGTH_LIMITS_MS) / sizeof(SLEEP_LENGTH_LIMITS_MS[0]) + 1)

// Written only by count_wake_up (one sleep at a time: ESP-IDF runs it under
// its own lock), read by the console task. A count read mid-update is off by
// one at most, which is fine for a report.
static volatile uint32_t s_wake_ups[WAKE_CAUSE_COUNT][SLEEP_LENGTH_COLUMNS];

static wake_cause_t wake_cause(void)
{
    const uint32_t causes = esp_sleep_get_wakeup_causes();
    if (causes & BIT(ESP_SLEEP_WAKEUP_GPIO)) {
        return WAKE_PIN;   // checked first: a pin is the more interesting answer
    }
    if (causes & BIT(ESP_SLEEP_WAKEUP_BT)) {
        return WAKE_BLUETOOTH;
    }
    if (causes & BIT(ESP_SLEEP_WAKEUP_TIMER)) {
        return WAKE_TIMER;
    }
    return WAKE_OTHER;
}

// ESP-IDF calls this after every automatic light sleep, from the IDLE task
// with interrupts off: keep it short, never block.
static esp_err_t IRAM_ATTR count_wake_up(int64_t slept_us, void *unused)
{
    if (slept_us <= 0) {
        return ESP_OK;   // it didn't sleep this time
    }
    size_t column = 0;
    while (column < SLEEP_LENGTH_COLUMNS - 1 && slept_us >= SLEEP_LENGTH_LIMITS_MS[column] * 1000LL) {
        column++;
    }
    s_wake_ups[wake_cause()][column]++;
    return ESP_OK;
}

_Static_assert(WAKE_CAUSE_COUNT == LIGHT_SLEEP_WAKE_CAUSES, "light_sleep.h lists the causes in this order");

void light_sleep_get_wake_totals(uint32_t totals[LIGHT_SLEEP_WAKE_CAUSES])
{
    for (size_t cause = 0; cause < WAKE_CAUSE_COUNT; cause++) {
        totals[cause] = 0;
        for (size_t column = 0; column < SLEEP_LENGTH_COLUMNS; column++) {
            totals[cause] += s_wake_ups[cause][column];
        }
    }
}

void light_sleep_print_wake_counts(void)
{
    printf("power: light-sleep wake-ups since boot, by cause and by how long it had slept:\n");
    printf("power:   %-10s", "cause");
    for (size_t column = 0; column < SLEEP_LENGTH_COLUMNS - 1; column++) {
        char heading[16];
        snprintf(heading, sizeof(heading), "<%lums", (unsigned long)SLEEP_LENGTH_LIMITS_MS[column]);
        printf(" %8s", heading);
    }
    printf(" %8s %9s\n", ">=1000ms", "total");

    for (size_t cause = 0; cause < WAKE_CAUSE_COUNT; cause++) {
        uint32_t total = 0;
        printf("power:   %-10s", WAKE_CAUSE_NAMES[cause]);
        for (size_t column = 0; column < SLEEP_LENGTH_COLUMNS; column++) {
            const uint32_t count = s_wake_ups[cause][column];
            total += count;
            printf(" %8lu", (unsigned long)count);
        }
        printf(" %9lu\n", (unsigned long)total);
    }
}

// ---------------------------------------------------------------------------
// Wake pins and light sleep
// ---------------------------------------------------------------------------

esp_err_t light_sleep_wake_pin(gpio_num_t pin, const char *name, int active_level, gpio_pull_mode_t pull,
                               gpio_isr_t isr, void *isr_arg)
{
    const gpio_int_type_t level = active_level ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL;
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << pin,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = (pull == GPIO_PULLUP_ONLY) ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = (pull == GPIO_PULLDOWN_ONLY) ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type    = level,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "GPIO%d setup", pin);
    ESP_RETURN_ON_ERROR(light_sleep_add_counted_isr(pin, name, isr, isr_arg), TAG, "GPIO%d interrupt", pin);
    return gpio_wakeup_enable(pin, level);
}

esp_err_t light_sleep_start(void)
{
    for (size_t i = 0; i < sizeof(KEEP_DRIVING_IN_SLEEP) / sizeof(KEEP_DRIVING_IN_SLEEP[0]); i++) {
        ESP_RETURN_ON_ERROR(gpio_sleep_sel_dis(KEEP_DRIVING_IN_SLEEP[i]), TAG, "keep GPIO%d",
                            KEEP_DRIVING_IN_SLEEP[i]);
    }

    ESP_RETURN_ON_ERROR(park_unused_audio_pins(), TAG, "audio pins");

    // Let the pins set up with light_sleep_wake_pin() (and screen.c's touch
    // pin) wake the chip.
    ESP_RETURN_ON_ERROR(esp_sleep_enable_gpio_wakeup(), TAG, "GPIO wake-up");

    // Count every wake-up, for the `power` report.
    esp_pm_sleep_cbs_register_config_t callbacks = {
        .exit_cb = count_wake_up,
    };
    ESP_RETURN_ON_ERROR(esp_pm_light_sleep_register_cbs(&callbacks), TAG, "wake-up counter");

    const esp_pm_config_t config = {
        .max_freq_mhz       = CPU_MAX_MHZ,
        .min_freq_mhz       = CPU_MIN_MHZ,
        .light_sleep_enable = true,
    };
    ESP_RETURN_ON_ERROR(esp_pm_configure(&config), TAG, "power management");

    ESP_LOGI(TAG, "On: %d-%d MHz, light sleep whenever idle (not while the screen is on, or USB is "
             "connected to a PC)", CPU_MIN_MHZ, CPU_MAX_MHZ);
    return ESP_OK;
}
