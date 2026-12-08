#include "dev_console.h"

#include <errno.h>
#include <fcntl.h>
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

    if (line[0] != '\0') {
        printf("dev_console: unknown command \"%s\"\n", line);
    }
}

static void console_task(void *unused)
{
    char line[MAX_LINE_LENGTH];
    while (true) {
        // Blocks until a full line arrives (stdin is driver-backed, see below).
        if (fgets(line, sizeof(line), stdin) != NULL) {
            handle_line(line);
        }
    }
}

esp_err_t dev_console_start(const dev_console_callbacks_t *callbacks)
{
    ESP_RETURN_ON_FALSE(callbacks != NULL && callbacks->set_time != NULL && callbacks->set_timezone != NULL &&
                        callbacks->power_report != NULL && callbacks->time_report != NULL &&
                        callbacks->pmic_report != NULL && callbacks->powerlog_report != NULL,
                        ESP_ERR_INVALID_ARG, TAG, "missing callbacks");
    s_callbacks = callbacks;

    // Same setup sequence as ESP-IDF's own console for this port
    // (esp_console_new_repl_usb_serial_jtag in components/console):
    //   1. lines from the PC end in '\n' (tools/set_watch_time.py sends LF)
    //   2. make stdin blocking
    //   3. install the interrupt-driven driver
    //   4. route stdin/stdout through that driver
    usb_serial_jtag_vfs_set_rx_line_endings(ESP_LINE_ENDINGS_LF);
    fcntl(fileno(stdin), F_SETFL, 0);

    usb_serial_jtag_driver_config_t config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(usb_serial_jtag_driver_install(&config), TAG, "driver install");
    usb_serial_jtag_vfs_use_driver();

    BaseType_t created = xTaskCreate(console_task, "dev_console", TASK_STACK_BYTES, NULL, TASK_PRIORITY, NULL);
    ESP_RETURN_ON_FALSE(created == pdPASS, ESP_ERR_NO_MEM, TAG, "task create");

    ESP_LOGI(TAG, "Listening on USB serial (commands: settime <unix_seconds>, settz <posix_tz>, power, powerlog, timediag, pmic)");
    return ESP_OK;
}
