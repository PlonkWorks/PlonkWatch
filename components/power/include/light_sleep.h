// light_sleep: let the chip sleep whenever nothing needs it (power epic #5).
//
// With power management on, ESP-IDF puts the chip into LIGHT SLEEP whenever
// every task is waiting, and wakes it for the next timer, Bluetooth event or
// wake pin. While it's awake but not busy, the CPU slows down to 40 MHz.
//
//   screen on    full speed, never sleeps (screen.c holds two power locks),
//                so the UI feels exactly as before
//   screen off   sleeps between events: Bluetooth, the battery poll, the
//                watch face's 1 s tick, and these wake pins:
//                  PWR button  GPIO10   pwr_button.c
//                  IMU INT1    GPIO21   raise.c
//                  touch INT   GPIO38   screen.c (only with Tap to wake on)
//   USB to a PC  never sleeps, so logs and flashing keep working
//                (CONFIG_USJ_NO_AUTO_LS_ON_CONNECTION, sdkconfig.defaults)
//
// Wake pins are LEVEL-triggered, because in light sleep only a level can wake
// the chip, not an edge (gpio_wakeup_enable). A level interrupt fires again
// and again for as long as the pin stays active, so:
//
//   - the pin's interrupt handler masks itself:  gpio_intr_disable(pin)
//   - its task unmasks it once it has dealt with the event, and the pin has
//     gone back to idle:                         gpio_intr_enable(pin)
//
// A level never gets missed the way an edge can: if the pin is still active
// when it's unmasked, the interrupt simply fires again.
//
// Every OTHER pin is disconnected during light sleep (ESP-IDF's S3 "GPIO reset
// workaround"), except the display's reset and chip-select outputs, which
// light_sleep.c keeps driving.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "driver/gpio.h"

// Turn on automatic light sleep and CPU speed scaling. Call once at boot,
// after screen_start() (which keeps the chip awake while the screen is on).
esp_err_t light_sleep_start(void);

// Set `pin` up as an input whose interrupt, and light-sleep wake-up, happen
// while it's at `active_level` (0 or 1). `isr` must mask the pin, see above.
// `name` labels it in the `power` report. The GPIO interrupt service must
// already be installed.
esp_err_t light_sleep_wake_pin(gpio_num_t pin, const char *name, int active_level, gpio_pull_mode_t pull,
                               gpio_isr_t isr, void *isr_arg);

// Like gpio_isr_handler_add(), but every call of `isr` is also COUNTED, for
// the `power` report. light_sleep_wake_pin() uses it; screen.c uses it for the
// touch pin. Why count: an interrupt that fires nonstop keeps a core busy,
// yet that time shows up as the interrupted task's (often "IDLE"), so the
// per-task CPU table can't see it. Call at boot only (not thread-safe).
esp_err_t light_sleep_add_counted_isr(gpio_num_t pin, const char *name, gpio_isr_t isr, void *isr_arg);

// Print a "power:" line per counted pin: its interrupts since boot, and its
// level right now.
void light_sleep_print_interrupt_counts(void);

// Print a "power:" table of light-sleep wake-ups since boot: what woke the
// chip (a timer, a wake pin, Bluetooth), and how long it had slept each time.
// On the S3 Bluetooth's wake-ups count as "timer" (see light_sleep.c).
void light_sleep_print_wake_counts(void);

// For power_log.c: wake-up totals since boot, per cause, in the order
// timer, wake pin, Bluetooth, other.
#define LIGHT_SLEEP_WAKE_CAUSES 4
void light_sleep_get_wake_totals(uint32_t totals[LIGHT_SLEEP_WAKE_CAUSES]);

// For power_log.c: interrupts since boot of each counted pin, in the order
// they were added (PWR, IMU INT1, touch). Fills up to `max` and returns how
// many pins there are. light_sleep_counted_pin_name(i) names pin i.
size_t light_sleep_get_interrupt_counts(uint32_t *counts, size_t max);
const char *light_sleep_counted_pin_name(size_t index);
