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

    // Let the pins set up with light_sleep_wake_pin() (and screen.c's touch
    // pin) wake the chip.
    ESP_RETURN_ON_ERROR(esp_sleep_enable_gpio_wakeup(), TAG, "GPIO wake-up");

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
