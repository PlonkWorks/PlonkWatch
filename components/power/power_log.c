#include "power_log.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_check.h"
#include "esp_core_dump.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_pm.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "light_sleep.h"
#include "rest.h"
#include "screen.h"
#include "watch_events.h"

static const char *TAG = "power_log";

#define PARTITION_LABEL   "powerlog"
#define RECORD_MAGIC      0x31474C50u   // "PLG1" in memory order
#define SECTOR_BYTES      4096u         // the flash erase unit

#define LOGGED_LOCKS      14    // we create about 8; the busiest 14 are kept
#define LOGGED_TASKS      8     // the busiest tasks, IDLE left out
#define LOGGED_PINS       4     // light_sleep.c counts up to 4 pins
#define NAME_BYTES        12    // names are cut to 11 characters
#define POWER_MODES       4     // ESP-IDF's: SLEEP, APB_MIN, APB_MAX, CPU_MAX

#define TASK_STACK_BYTES  4096
#define TASK_PRIORITY     2
#define FIRST_BATTERY_WAIT_MS 15000   // at boot, wait this long for a battery reading
#define MAX_TASKS_SEEN    40          // we run about 25
#define CRASH_NAME_BYTES  8           // the crashed task's name, cut to 8 (no terminator needed)
#define CRASH_FRAMES      3           // crash PC, its caller, and the caller's caller

// Why a record was written. The PC tool prints these names.
typedef enum {
    REASON_BOOT = 0,
    REASON_PERIODIC,
    REASON_USB_PLUGGED,
    REASON_USB_UNPLUGGED,
    REASON_LOW_BATTERY,     // a 1% step below POWER_LOG_LOW_PERCENT
} record_reason_t;

// Record flags: the state at the moment of writing.
#define FLAG_USB        0x01
#define FLAG_CHARGING   0x02
#define FLAG_SCREEN_ON  0x04
#define FLAG_RESTING    0x08

typedef struct {
    char     name[NAME_BYTES];
    uint32_t times_taken;
    uint32_t held_ms;
} logged_lock_t;

typedef struct {
    char     name[NAME_BYTES];
    uint32_t run_ms;
} logged_task_t;

// One record, exactly 512 bytes so 8 fit a flash sector. Every count is a
// total since this boot. Never reorder fields: tools/power_report.py doesn't
// parse the bytes, but old records on the watch would turn to garbage.
typedef struct {
    uint32_t magic;
    uint32_t sequence;          // counts up across boots; the newest record has the highest
    uint16_t boot;              // counts up at every boot
    uint8_t  reason;            // record_reason_t
    uint8_t  flags;             // FLAG_*
    uint8_t  battery_percent;
    uint8_t  reset_reason;      // esp_reset_reason_t of this boot (a crash shows up here)
    uint16_t battery_mv;
    uint32_t unix_time;         // 0 if the clock wasn't set yet
    uint32_t uptime_ms;
    uint32_t mode_ms[POWER_MODES];
    uint32_t light_sleeps;
    uint32_t light_sleep_rejects;
    uint32_t wake_ups[LIGHT_SLEEP_WAKE_CAUSES];
    uint32_t pin_interrupts[LOGGED_PINS];
    logged_lock_t locks[LOGGED_LOCKS];
    logged_task_t tasks[LOGGED_TASKS];
    // Boot records after a crash only (else all zero): where the last boot
    // died, copied from the core dump so a run of crashes doesn't lose all but
    // the last. Was `reserved[20]`, so older records read as "no crash".
    char     crash_task[CRASH_NAME_BYTES];
    uint32_t crash_frames[CRASH_FRAMES];
    uint32_t crc;               // CRC-32 of everything above
} power_record_t;

_Static_assert(sizeof(power_record_t) == 512, "one record must stay 512 bytes");
_Static_assert(SECTOR_BYTES % sizeof(power_record_t) == 0, "records must not straddle sectors");

#define RECORDS_PER_SECTOR (SECTOR_BYTES / sizeof(power_record_t))

static const esp_partition_t *s_partition;
static size_t s_slot_count;
static size_t s_next_slot;       // where the next record goes
static uint32_t s_next_sequence;
static uint16_t s_boot;
static TaskHandle_t s_task;

// Latest battery reading, from WATCH_EVENT_BATTERY_CHANGED.
static portMUX_TYPE s_battery_lock = portMUX_INITIALIZER_UNLOCKED;
static watch_battery_t s_battery;
static bool s_have_battery;
static esp_event_handler_instance_t s_battery_subscription;   // watch_events wants one; never unsubscribed

// What woke the logging task early (task notification bits).
#define WAKE_USB_CHANGED  0x1
#define WAKE_LOW_BATTERY  0x2

// ---------------------------------------------------------------------------
// Reading ESP-IDF's power-management numbers
// ---------------------------------------------------------------------------
// ESP-IDF only offers the time per power mode, and each lock's time held, as
// printed text (esp_pm_dump_locks), so print it into memory and read it back.
static char s_dump[3072];

static void copy_name(char dest[NAME_BYTES], const char *src)
{
    strncpy(dest, src, NAME_BYTES - 1);
    dest[NAME_BYTES - 1] = '\0';
}

static int longest_held_first(const void *a, const void *b)
{
    const logged_lock_t *lock_a = a;
    const logged_lock_t *lock_b = b;
    return (lock_a->held_ms < lock_b->held_ms) - (lock_a->held_ms > lock_b->held_ms);
}

static void read_power_management(power_record_t *record)
{
    FILE *stream = fmemopen(s_dump, sizeof(s_dump), "w");
    if (stream == NULL) {
        ESP_LOGW(TAG, "fmemopen failed: no power-mode numbers in this record");
        return;
    }
    esp_pm_dump_locks(stream);
    fclose(stream);
    s_dump[sizeof(s_dump) - 1] = '\0';

    static const char *const MODE_NAMES[POWER_MODES] = {"SLEEP", "APB_MIN", "APB_MAX", "CPU_MAX"};
    logged_lock_t locks[24];
    size_t lock_count = 0;

    char *save = NULL;
    for (char *line = strtok_r(s_dump, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save)) {
        char name[16];
        char type[16];
        int arg, active, taken;
        long long held_us;
        unsigned mhz;
        unsigned long sleeps, rejects;

        // A lock:  "screen_on       NO_LIGHT_SLEEP  0  0  1  15187598  73 %"
        if (sscanf(line, "%15s %15s %d %d %d %lld", name, type, &arg, &active, &taken, &held_us) == 6) {
            if (lock_count < sizeof(locks) / sizeof(locks[0])) {
                copy_name(locks[lock_count].name, name);
                locks[lock_count].times_taken = (uint32_t)taken;
                locks[lock_count].held_ms = (uint32_t)(held_us / 1000);
                lock_count++;
            }
            continue;
        }
        // A power mode:  "APB_MIN   40 M        8409213     40%"
        if (sscanf(line, "%15s %u M %lld", name, &mhz, &held_us) == 3) {
            for (size_t mode = 0; mode < POWER_MODES; mode++) {
                if (strcmp(name, MODE_NAMES[mode]) == 0) {
                    record->mode_ms[mode] = (uint32_t)(held_us / 1000);
                }
            }
            continue;
        }
        // "light_sleep_counts:0  light_sleep_reject_counts:0"
        if (sscanf(line, "light_sleep_counts:%lu light_sleep_reject_counts:%lu", &sleeps, &rejects) == 2) {
            record->light_sleeps = (uint32_t)sleeps;
            record->light_sleep_rejects = (uint32_t)rejects;
        }
    }

    qsort(locks, lock_count, sizeof(locks[0]), longest_held_first);
    for (size_t i = 0; i < lock_count && i < LOGGED_LOCKS; i++) {
        record->locks[i] = locks[i];
    }
}

static int busiest_task_first(const void *a, const void *b)
{
    const TaskStatus_t *task_a = a;
    const TaskStatus_t *task_b = b;
    return (task_a->ulRunTimeCounter < task_b->ulRunTimeCounter) -
           (task_a->ulRunTimeCounter > task_b->ulRunTimeCounter);
}

static void read_busiest_tasks(power_record_t *record)
{
    static TaskStatus_t tasks[MAX_TASKS_SEEN];   // static: too big for the stack
    configRUN_TIME_COUNTER_TYPE total = 0;
    const UBaseType_t count = uxTaskGetSystemState(tasks, MAX_TASKS_SEEN, &total);
    qsort(tasks, count, sizeof(tasks[0]), busiest_task_first);

    size_t kept = 0;
    for (UBaseType_t i = 0; i < count && kept < LOGGED_TASKS; i++) {
        if (strncmp(tasks[i].pcTaskName, "IDLE", 4) == 0) {
            continue;   // idle time is the light-sleep story, told by the modes
        }
        copy_name(record->tasks[kept].name, tasks[i].pcTaskName);
        record->tasks[kept].run_ms = (uint32_t)(tasks[i].ulRunTimeCounter / 1000);   // counter is in us
        kept++;
    }
}

// ---------------------------------------------------------------------------
// The flash ring
// ---------------------------------------------------------------------------

static uint32_t record_crc(const power_record_t *record)
{
    return esp_rom_crc32_le(0, (const uint8_t *)record, offsetof(power_record_t, crc));
}

static bool read_slot(size_t slot, power_record_t *record)
{
    if (esp_partition_read(s_partition, slot * sizeof(*record), record, sizeof(*record)) != ESP_OK) {
        return false;
    }
    return record->magic == RECORD_MAGIC && record->crc == record_crc(record);
}

// True if this slot was never written since its sector was erased (all 0xFF).
static bool slot_is_blank(size_t slot)
{
    static uint32_t words[sizeof(power_record_t) / sizeof(uint32_t)];   // static: 512 bytes, main task
    if (esp_partition_read(s_partition, slot * sizeof(power_record_t), words, sizeof(words)) != ESP_OK) {
        return false;
    }
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        if (words[i] != UINT32_MAX) {
            return false;
        }
    }
    return true;
}

// Find the newest record and carry on in the slot after it, if that slot is
// still blank. If it isn't (power died mid-write), start at the NEXT sector:
// flash can only be rewritten after an erase. (It always skipped a sector
// until 2026-12-08, which erased 8 records per boot: a run of crashes wiped
// most of the diary.)
static void find_where_to_write(void)
{
    static power_record_t record;   // static: 512 bytes
    bool found = false;
    uint32_t newest_sequence = 0;
    size_t newest_slot = 0;
    uint16_t newest_boot = 0;

    for (size_t slot = 0; slot < s_slot_count; slot++) {
        if (read_slot(slot, &record) && (!found || record.sequence > newest_sequence)) {
            found = true;
            newest_sequence = record.sequence;
            newest_slot = slot;
            newest_boot = record.boot;
        }
    }

    if (!found) {
        s_next_slot = 0;
        s_next_sequence = 1;
        s_boot = 1;
        return;
    }
    const size_t following_slot = (newest_slot + 1) % s_slot_count;
    if (following_slot % RECORDS_PER_SECTOR != 0 && slot_is_blank(following_slot)) {
        s_next_slot = following_slot;   // same sector, already erased
    } else {
        const size_t next_sector_start = (newest_slot / RECORDS_PER_SECTOR + 1) * RECORDS_PER_SECTOR;
        s_next_slot = next_sector_start % s_slot_count;   // write_record() erases it first
    }
    s_next_sequence = newest_sequence + 1;
    s_boot = newest_boot + 1;
}

static void write_record(power_record_t *record)
{
    record->magic = RECORD_MAGIC;
    record->sequence = s_next_sequence;
    record->crc = record_crc(record);

    const size_t offset = s_next_slot * sizeof(*record);
    if (s_next_slot % RECORDS_PER_SECTOR == 0) {
        // Starting a sector: erase it (this drops the 8 oldest records).
        if (esp_partition_erase_range(s_partition, offset, SECTOR_BYTES) != ESP_OK) {
            ESP_LOGW(TAG, "erase at slot %u failed", (unsigned)s_next_slot);
            return;
        }
    }
    if (esp_partition_write(s_partition, offset, record, sizeof(*record)) != ESP_OK) {
        ESP_LOGW(TAG, "write at slot %u failed", (unsigned)s_next_slot);
        return;
    }
    s_next_slot = (s_next_slot + 1) % s_slot_count;
    s_next_sequence++;
}

// ---------------------------------------------------------------------------
// Where the last boot crashed
// ---------------------------------------------------------------------------

// True for the resets where ESP-IDF's panic handler ran, and so saved a core dump.
static bool reset_was_a_crash(esp_reset_reason_t reason)
{
    return reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT;
}

// Copy the crashed task and the top of its backtrace from the core dump into
// a boot record. The flash holds only ONE dump, and the next crash overwrites
// it: 2026-12-08 the watch crashed 13 times on one wear and only the last
// survived. The dump stays in flash for `idf.py coredump-info`.
static void read_last_crash(power_record_t *record)
{
#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
    if (!reset_was_a_crash(esp_reset_reason()) || esp_core_dump_image_check() != ESP_OK) {
        return;
    }
    esp_core_dump_summary_t *summary = calloc(1, sizeof(*summary));   // ~300 bytes, off this task's stack
    if (summary == NULL) {
        return;
    }
    if (esp_core_dump_get_summary(summary) == ESP_OK) {
        // Cut to 8 characters, with no terminator if it fills them (the record was zeroed).
        const size_t length = strnlen(summary->exc_task, sizeof(summary->exc_task));
        memcpy(record->crash_task, summary->exc_task, length < CRASH_NAME_BYTES ? length : CRASH_NAME_BYTES);
        // After abort() the top frames are ESP-IDF's own (panic_abort,
        // esp_system_abort, abort); its panic reason names the caller, so
        // start there and keep the frames that say who gave up.
        uint32_t first = 0;
        char reason[64] = "";
        uint32_t abort_caller = 0;
        if (esp_core_dump_get_panic_reason(reason, sizeof(reason)) == ESP_OK &&
            sscanf(reason, "abort() was called at PC 0x%" SCNx32, &abort_caller) == 1) {
            for (uint32_t i = 0; i < summary->exc_bt_info.depth; i++) {
                if (summary->exc_bt_info.bt[i] == abort_caller) {
                    first = i;
                    break;
                }
            }
        }
        for (uint32_t i = 0; i < CRASH_FRAMES && first + i < summary->exc_bt_info.depth; i++) {
            record->crash_frames[i] = summary->exc_bt_info.bt[first + i];
        }
        if (record->crash_frames[0] == 0) {
            record->crash_frames[0] = summary->exc_pc;   // no backtrace: at least where it stopped
        }
    } else {
        ESP_LOGW(TAG, "a crash dump is saved but can't be read (see `idf.py coredump-info`)");
    }
    free(summary);
#else
    (void)record;
#endif
}

// ---------------------------------------------------------------------------
// Taking a record
// ---------------------------------------------------------------------------

static void take_record(record_reason_t reason)
{
    static power_record_t record;   // static: only this task writes records
    memset(&record, 0, sizeof(record));

    watch_battery_t battery;
    taskENTER_CRITICAL(&s_battery_lock);
    battery = s_battery;
    taskEXIT_CRITICAL(&s_battery_lock);

    record.boot = s_boot;
    record.reason = (uint8_t)reason;
    record.reset_reason = (uint8_t)esp_reset_reason();
    record.battery_percent = battery.percent;
    record.battery_mv = battery.millivolts;
    record.flags = (battery.usb_connected ? FLAG_USB : 0) | (battery.charging ? FLAG_CHARGING : 0) |
                   (screen_is_on() ? FLAG_SCREEN_ON : 0) | (rest_is_resting() ? FLAG_RESTING : 0);
    const time_t now = time(NULL);
    record.unix_time = now > 1704067200 ? (uint32_t)now : 0;   // before 2024 = never set
    record.uptime_ms = (uint32_t)(esp_timer_get_time() / 1000);

    read_power_management(&record);
    light_sleep_get_wake_totals(record.wake_ups);
    light_sleep_get_interrupt_counts(record.pin_interrupts, LOGGED_PINS);
    read_busiest_tasks(&record);
    if (reason == REASON_BOOT) {
        read_last_crash(&record);
    }

    write_record(&record);
}

static void on_battery_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const watch_battery_t *battery = data;
    uint32_t wake = 0;

    taskENTER_CRITICAL(&s_battery_lock);
    if (s_have_battery && battery->usb_connected != s_battery.usb_connected) {
        wake |= WAKE_USB_CHANGED;
    }
    if (s_have_battery && !battery->usb_connected && battery->percent < s_battery.percent &&
        battery->percent < POWER_LOG_LOW_PERCENT) {
        wake |= WAKE_LOW_BATTERY;
    }
    s_battery = *battery;
    s_have_battery = true;
    taskEXIT_CRITICAL(&s_battery_lock);

    if (wake != 0 && s_task != NULL) {
        xTaskNotify(s_task, wake, eSetBits);
    }
}

static void power_log_task(void *unused)
{
    // The first record needs a battery reading; the battery service posts one
    // within a few seconds of boot.
    for (int waited = 0; !s_have_battery && waited < FIRST_BATTERY_WAIT_MS; waited += 500) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    take_record(REASON_BOOT);

    const TickType_t interval = pdMS_TO_TICKS(POWER_LOG_INTERVAL_MIN * 60 * 1000);
    TickType_t last = xTaskGetTickCount();
    while (true) {
        const TickType_t elapsed = xTaskGetTickCount() - last;
        const TickType_t wait = elapsed < interval ? interval - elapsed : 0;
        uint32_t wake = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &wake, wait) == pdTRUE) {
            bool plugged;
            taskENTER_CRITICAL(&s_battery_lock);
            plugged = s_battery.usb_connected;
            taskEXIT_CRITICAL(&s_battery_lock);
            if (wake & WAKE_USB_CHANGED) {
                take_record(plugged ? REASON_USB_PLUGGED : REASON_USB_UNPLUGGED);
            } else {
                take_record(REASON_LOW_BATTERY);
            }
            continue;   // the periodic clock keeps its own beat
        }
        take_record(REASON_PERIODIC);
        last = xTaskGetTickCount();
    }
}

esp_err_t power_log_start(void)
{
    s_partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, PARTITION_LABEL);
    ESP_RETURN_ON_FALSE(s_partition != NULL, ESP_ERR_NOT_FOUND, TAG,
                        "no \"%s\" partition (flash the partition table too)", PARTITION_LABEL);
    s_slot_count = s_partition->size / sizeof(power_record_t);
    ESP_RETURN_ON_FALSE(s_slot_count >= 2 * RECORDS_PER_SECTOR, ESP_ERR_INVALID_SIZE, TAG, "partition too small");

    find_where_to_write();

    ESP_RETURN_ON_ERROR(watch_events_subscribe(WATCH_EVENT_BATTERY_CHANGED, on_battery_changed, NULL,
                                                &s_battery_subscription),
                        TAG, "battery events");
    watch_battery_t battery;
    if (watch_events_last_battery(&battery)) {
        taskENTER_CRITICAL(&s_battery_lock);
        s_battery = battery;
        s_have_battery = true;
        taskEXIT_CRITICAL(&s_battery_lock);
    }

    const BaseType_t created = xTaskCreate(power_log_task, "power_log", TASK_STACK_BYTES, NULL, TASK_PRIORITY,
                                           &s_task);
    ESP_RETURN_ON_FALSE(created == pdPASS, ESP_ERR_NO_MEM, TAG, "task create");

    ESP_LOGI(TAG, "Boot %u: a record every %d min into \"%s\" (%u records), next slot %u",
             s_boot, POWER_LOG_INTERVAL_MIN, PARTITION_LABEL, (unsigned)s_slot_count, (unsigned)s_next_slot);
    return ESP_OK;
}

// ---------------------------------------------------------------------------
// Printing (dev console `powerlog`)
// ---------------------------------------------------------------------------

typedef struct {
    uint32_t sequence;
    uint16_t slot;
} slot_order_t;

static int oldest_first(const void *a, const void *b)
{
    const slot_order_t *slot_a = a;
    const slot_order_t *slot_b = b;
    return (slot_a->sequence > slot_b->sequence) - (slot_a->sequence < slot_b->sequence);
}

// The last crash, from the core dump partition (partitions.csv), so a panic
// on battery leaves a trace. Decode the addresses on the PC with
//   xtensa-esp32s3-elf-addr2line -pfiaC -e build/plonkwatch.elf <addresses>
// using the SAME build that crashed (or run `idf.py coredump-info`).
static void print_last_crash(void)
{
#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
    if (esp_core_dump_image_check() != ESP_OK) {
        printf("powerlog: last crash: none saved\n");
        return;
    }
    char reason[96] = "?";
    esp_core_dump_get_panic_reason(reason, sizeof(reason));
    esp_core_dump_summary_t *summary = calloc(1, sizeof(*summary));   // ~300 bytes, off the console's stack
    if (summary == NULL || esp_core_dump_get_summary(summary) != ESP_OK) {
        printf("powerlog: last crash: \"%s\" (no summary)\n", reason);
        free(summary);
        return;
    }
    printf("powerlog: last crash: task \"%s\", \"%s\", PC 0x%08" PRIx32 ", backtrace", summary->exc_task, reason,
           summary->exc_pc);
    for (uint32_t i = 0; i < summary->exc_bt_info.depth && i < 16; i++) {
        printf(" 0x%08" PRIx32, summary->exc_bt_info.bt[i]);
    }
    printf("%s, build ", summary->exc_bt_info.corrupted ? " (corrupted)" : "");
    for (int i = 0; i < 8; i++) {
        printf("%c", summary->app_elf_sha256[i]);
    }
    printf("\n");
    free(summary);
#else
    printf("powerlog: last crash: core dumps are off (CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH)\n");
#endif
}

static void print_record(const power_record_t *r)
{
    printf("powerlog: rec seq=%" PRIu32 " boot=%u reason=%u reset=%u flags=%u pct=%u mv=%u unix=%" PRIu32
           " up_ms=%" PRIu32 " modes=%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 " sleeps=%" PRIu32
           " rejects=%" PRIu32 " wakes=%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 " pins=%" PRIu32 ",%" PRIu32
           ",%" PRIu32 ",%" PRIu32,
           r->sequence, r->boot, r->reason, r->reset_reason, r->flags, r->battery_percent, r->battery_mv,
           r->unix_time, r->uptime_ms, r->mode_ms[0], r->mode_ms[1], r->mode_ms[2], r->mode_ms[3],
           r->light_sleeps, r->light_sleep_rejects, r->wake_ups[0], r->wake_ups[1], r->wake_ups[2],
           r->wake_ups[3], r->pin_interrupts[0], r->pin_interrupts[1], r->pin_interrupts[2],
           r->pin_interrupts[3]);
    if (r->crash_frames[0] != 0) {
        // crash=<task>,<pc>,<caller>,<caller's caller>; spaces in the name
        // become '_' so the PC tool can still split this line on spaces.
        char name[CRASH_NAME_BYTES + 1];
        memcpy(name, r->crash_task, CRASH_NAME_BYTES);
        name[CRASH_NAME_BYTES] = '\0';
        for (char *c = name; *c != '\0'; c++) {
            if (*c == ' ') *c = '_';
        }
        printf(" crash=%s", name[0] ? name : "?");
        for (size_t i = 0; i < CRASH_FRAMES; i++) {
            printf(",0x%08" PRIx32, r->crash_frames[i]);
        }
    }
    printf(" locks=");
    for (size_t i = 0; i < LOGGED_LOCKS && r->locks[i].name[0] != '\0'; i++) {
        printf("%s%.*s:%" PRIu32 ":%" PRIu32, i ? ";" : "", NAME_BYTES, r->locks[i].name,
               r->locks[i].times_taken, r->locks[i].held_ms);
    }
    printf(" tasks=");
    for (size_t i = 0; i < LOGGED_TASKS && r->tasks[i].name[0] != '\0'; i++) {
        printf("%s%.*s:%" PRIu32, i ? ";" : "", NAME_BYTES, r->tasks[i].name, r->tasks[i].run_ms);
    }
    printf("\n");
}

void power_log_print(void)
{
    if (s_partition == NULL) {
        printf("powerlog: not running (see the boot log)\npowerlog: end\n");
        return;
    }
    print_last_crash();
    printf("powerlog: pins");
    for (size_t i = 0; i < LOGGED_PINS; i++) {
        printf("%s%s", i ? "," : " ", light_sleep_counted_pin_name(i));
    }
    printf("\n");

    slot_order_t *order = calloc(s_slot_count, sizeof(*order));
    if (order == NULL) {
        printf("powerlog: out of memory\npowerlog: end\n");
        return;
    }
    static power_record_t record;   // static: only the console task prints
    size_t found = 0;
    for (size_t slot = 0; slot < s_slot_count; slot++) {
        if (read_slot(slot, &record)) {
            order[found].sequence = record.sequence;
            order[found].slot = (uint16_t)slot;
            found++;
        }
    }
    qsort(order, found, sizeof(*order), oldest_first);
    for (size_t i = 0; i < found; i++) {
        if (read_slot(order[i].slot, &record)) {
            print_record(&record);
        }
    }
    free(order);
    printf("powerlog: end\n");
}
