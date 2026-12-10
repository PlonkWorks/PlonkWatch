#include "dev_console.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "dev_console";

#define MAX_LINE_LENGTH   80
#define TASK_STACK_BYTES  4096
#define TASK_PRIORITY     3

// Sanity window for `settime`: refuse anything before 2024 or after 2099
// (the RTC only counts 2000-2099), so a typo can't set the watch to 1970.
#define EARLIEST_ACCEPTED_TIME  1704067200   // 2024-01-01 00:00:00 UTC
#define LATEST_ACCEPTED_TIME    4102444799   // 2099-12-31 23:59:59 UTC

static const dev_console_callbacks_t *s_callbacks;

static void handle_line(char *line)
{
    // Strip the trailing newline / carriage return.
    line[strcspn(line, "\r\n")] = '\0';

    // The PC tool looks for reply lines starting with "settime:" / "settz:".
    if (strncmp(line, "settime ", 8) == 0) {
        char *end;
        errno = 0;
        const long long seconds = strtoll(line + 8, &end, 10);
        if (errno != 0 || *end != '\0' || seconds < EARLIEST_ACCEPTED_TIME || seconds > LATEST_ACCEPTED_TIME) {
            printf("settime: REJECTED (expected unix seconds between 2024 and 2099)\n");
            return;
        }
        const esp_err_t result = s_callbacks->set_time((time_t)seconds);
        printf("settime: %s %lld\n", result == ESP_OK ? "OK" : "FAILED", seconds);
        return;
    }

    if (strncmp(line, "settz ", 6) == 0) {
        const char *posix_tz = line + 6;
        const esp_err_t result = s_callbacks->set_timezone(posix_tz);
        printf("settz: %s %s\n", result == ESP_OK ? "OK" : "REJECTED", posix_tz);
        return;
    }

    if (strcmp(line, "power") == 0) {
        s_callbacks->power_report();
        return;
    }

    if (strcmp(line, "timediag") == 0) {
        s_callbacks->time_report();
        return;
    }

    if (strcmp(line, "pmic") == 0) {
        s_callbacks->pmic_report();
        return;
    }

    if (strcmp(line, "powerlog") == 0) {
        s_callbacks->powerlog_report();
        return;
    }

    if (strcmp(line, "wakelab") == 0) {
        s_callbacks->wake_lab();
        return;
    }

    // Crash on purpose, to check that a crash reaches the battery diary
    // (power_log.c copies it from the core dump at the next boot).
    if (strcmp(line, "crash") == 0) {
        printf("dev_console: crashing on purpose\n");
        fflush(stdout);
        abort();
    }

    if (line[0] != '\0') {
        printf("dev_console: unknown command \"%s\"\n", line);
    }
}

// Read straight from the driver's receive buffer, NOT with fgets(stdin).
// ESP-IDF's stdin for this port returns an error at once whenever no PC is
// listening (usb_serial_jtag_vfs.c: "if (!usb_serial_jtag_is_connected())
// return -1", IDF 6.0.2), so an fgets() loop spun a whole core at 240 MHz on
// battery and the chip never reached light sleep: ~140-180 mA, the battery
// flat in 2-3 h (power_log diary, 2026-12-08). This read waits on the ring
// buffer whether or not a PC is attached, costing nothing while it waits.
static void console_task(void *unused)
{
    char line[MAX_LINE_LENGTH];
    size_t length = 0;
    while (true) {
        char c;
        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) != 1) {
            continue;   // only on a spurious wake-up: it blocks until a byte arrives
        }
        if (c == '\r') {
            continue;   // the PC tools send LF; ignore CR from a terminal
        }
        if (c == '\n') {
            line[length] = '\0';
            handle_line(line);
            length = 0;
        } else if (length < sizeof(line) - 1) {
            line[length++] = c;
        }
        // A line longer than the buffer is cut short; handle_line rejects it.
    }
}

esp_err_t dev_console_start(const dev_console_callbacks_t *callbacks)
{
    ESP_RETURN_ON_FALSE(callbacks != NULL && callbacks->set_time != NULL && callbacks->set_timezone != NULL &&
                        callbacks->power_report != NULL && callbacks->time_report != NULL &&
                        callbacks->pmic_report != NULL && callbacks->powerlog_report != NULL &&
                        callbacks->wake_lab != NULL,
                        ESP_ERR_INVALID_ARG, TAG, "missing callbacks");
    s_callbacks = callbacks;

    // Install the interrupt-driven driver and route stdout (printf, logs)
    // through it. Input is read from the driver directly (console_task).
    usb_serial_jtag_driver_config_t config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(usb_serial_jtag_driver_install(&config), TAG, "driver install");
    usb_serial_jtag_vfs_use_driver();

    BaseType_t created = xTaskCreate(console_task, "dev_console", TASK_STACK_BYTES, NULL, TASK_PRIORITY, NULL);
    ESP_RETURN_ON_FALSE(created == pdPASS, ESP_ERR_NO_MEM, TAG, "task create");

    ESP_LOGI(TAG, "Listening on USB serial (commands: settime <unix_seconds>, settz <posix_tz>, power, powerlog, timediag, pmic, crash, wakelab)");
    return ESP_OK;
}
