#include "screen.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bsp/esp-bsp.h"
#include "esp_lvgl_port.h"

#include "app_manager.h"
#include "axp2101.h"
#include "light_sleep.h"
#include "settings.h"
#include "watch_events.h"
#include "watch_ui.h"

static const char *TAG = "screen";

// Brightness while on. Not 100%: the panel boots at full brightness, which is
// hard on the eyes and the 400 mAh battery. (A Brightness setting can come later.)
#define SCREEN_ON_BRIGHTNESS_PERCENT  60
#define SCREEN_OFF_BRIGHTNESS_PERCENT 0

// true: screen off cuts AXP2101 ALDO2 (the panel's DSI_PWR_EN).
// false: leave the rail on and send the panel to sleep instead. Flip this
// if a bench shows ALDO2 off kills the picture or tap-to-wake, and write
// what happened in docs/hardware.md.
static bool s_panel_rail_off = true;
static bool s_rail_is_off;

// How often to check whether the timeout has passed. Small enough that the
// screen goes off within a quarter-second of the setting.
#define TIMEOUT_CHECK_PERIOD_MS 250

// The touch chip's INT pin: low while it has a touch to report.
#define TOUCH_INT_GPIO            BSP_LCD_TOUCH_INT
// While the screen is off, how long the touch interrupt stays masked after
// each pulse. Long enough for LVGL to read the touch (one I2C read).
#define TOUCH_REARM_MS            20
#define TOUCH_REARM_TASK_STACK    2048
#define TOUCH_REARM_TASK_PRIORITY 5

// What woke the screen (for the log, and because a tap needs its shield
// kept until the finger lifts).
typedef enum {
    WAKE_BY_PWR,
    WAKE_BY_TAP,
    WAKE_BY_RAISE,
} wake_reason_t;

static const char *const WAKE_REASON_NAMES[] = {
    [WAKE_BY_PWR]   = "PWR",
    [WAKE_BY_TAP]   = "tap",
    [WAKE_BY_RAISE] = "raise",
};

// All of these are only touched with the display lock held.
static bool s_on = true;
static lv_obj_t *s_wake_shield;      // covers the dark screen; NULL while on
static lv_timer_t *s_timeout_timer;  // paused while the screen is off
static esp_event_handler_instance_t s_pwr_button_subscription;
static esp_event_handler_instance_t s_wrist_raised_subscription;

// While the screen is on, these keep the chip at full speed and out of light
// sleep, so the UI feels exactly as it did before power management.
static esp_pm_lock_handle_t s_full_speed_lock;
static esp_pm_lock_handle_t s_no_sleep_lock;

// True while the screen is off with Tap to wake on: touch then wakes the chip
// from light sleep (see "Touch" below). Read by an interrupt handler.
static volatile bool s_touch_wakes_chip;
static TaskHandle_t s_touch_rearm_task;

// ---------------------------------------------------------------------------
// Staying awake while the screen is on
// ---------------------------------------------------------------------------

static void stay_awake(bool awake)
{
    if (s_full_speed_lock == NULL) {
        return;   // power management is off (see create_power_locks)
    }
    if (awake) {
        esp_pm_lock_acquire(s_full_speed_lock);
        esp_pm_lock_acquire(s_no_sleep_lock);
    } else {
        esp_pm_lock_release(s_no_sleep_lock);
        esp_pm_lock_release(s_full_speed_lock);
    }
}

// ---------------------------------------------------------------------------
// LVGL's clock
//
// esp_lvgl_port normally counts LVGL's time with a 5 ms periodic timer. That
// would wake the chip 200 times a second, screen on or off. Instead, LVGL
// reads the time from esp_timer whenever it needs it, so it only wakes for its
// own timers: the watch face's 1 s tick, and (while on) the timeout check.
// Because the clock never stops, the watch face is current the moment the
// screen comes back on.
// ---------------------------------------------------------------------------

static uint32_t lvgl_clock_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// Lock held.
static void use_esp_timer_as_lvgl_clock(void)
{
    lv_tick_set_cb(lvgl_clock_ms);
    // lvgl_port_stop() stops the port's 5 ms tick timer, but it also pauses
    // every LVGL timer, so switch those straight back on.
    lvgl_port_stop();
    lv_timer_enable(true);
}

// ---------------------------------------------------------------------------
// Touch
//
// esp_lvgl_port reads a touch when the touch chip pulls its INT pin low
// (falling edge). In light sleep only a LEVEL can wake the chip, so while the
// screen is off with Tap to wake on, the pin switches to "wake on low". A low
// level would interrupt nonstop, so the handler masks the pin after each
// pulse, and touch_rearm_task unmasks it a moment later.
//
// This file owns the pin's interrupt handler. It replaces esp_lvgl_port's
// own, which does nothing except the lvgl_port_task_wake() call below
// (esp_lvgl_port 2.9.0, esp_lvgl_port_touch.c).
// ---------------------------------------------------------------------------

static void IRAM_ATTR touch_isr(void *unused)
{
    BaseType_t higher_priority_task_woken = pdFALSE;
    if (s_touch_wakes_chip) {
        gpio_intr_disable(TOUCH_INT_GPIO);
        vTaskNotifyGiveFromISR(s_touch_rearm_task, &higher_priority_task_woken);
    }
    lvgl_port_task_wake(LVGL_PORT_EVENT_TOUCH, NULL);   // LVGL reads the touch
    portYIELD_FROM_ISR(higher_priority_task_woken);
}

static void touch_rearm_task(void *unused)
{
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        vTaskDelay(pdMS_TO_TICKS(TOUCH_REARM_MS));
        if (s_touch_wakes_chip) {
            gpio_intr_enable(TOUCH_INT_GPIO);
        }
    }
}

// Lock held.
static void set_touch_wakes_chip(bool wakes)
{
    if (wakes == s_touch_wakes_chip) {
        return;
    }
    s_touch_wakes_chip = wakes;
    if (wakes) {
        gpio_wakeup_enable(TOUCH_INT_GPIO, GPIO_INTR_LOW_LEVEL);   // also makes the interrupt level-triggered
    } else {
        gpio_wakeup_disable(TOUCH_INT_GPIO);
        gpio_set_intr_type(TOUCH_INT_GPIO, GPIO_INTR_NEGEDGE);     // back to esp_lcd_touch's own setting
        gpio_intr_enable(TOUCH_INT_GPIO);
    }
}

static esp_err_t take_over_touch_interrupt(void)
{
    ESP_RETURN_ON_FALSE(xTaskCreate(touch_rearm_task, "touch_rearm", TOUCH_REARM_TASK_STACK, NULL,
                                    TOUCH_REARM_TASK_PRIORITY, &s_touch_rearm_task) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "touch task");
    // Counted, like the other wake pins, for the `power` report.
    return light_sleep_add_counted_isr(TOUCH_INT_GPIO, "touch", touch_isr, NULL);
}

// ---------------------------------------------------------------------------
// The wake shield (lock held: these run in the LVGL task)
// ---------------------------------------------------------------------------

static void wake(wake_reason_t reason);

// A finger landed on the dark screen.
static void on_shield_pressed(lv_event_t *event)
{
    if (settings_tap_to_wake()) {
        wake(WAKE_BY_TAP);
    }
}

// The finger lifted: if the screen is on now, the shield's job is done. It
// stays until the lift so the rest of that touch can't reach the app below.
static void on_shield_released(lv_event_t *event)
{
    if (s_on && s_wake_shield != NULL) {
        lv_obj_delete_async(s_wake_shield);   // async: we're in its own callback
        s_wake_shield = NULL;
    }
}

static void add_wake_shield(void)
{
    s_wake_shield = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_wake_shield);                    // invisible: no fill, border or padding
    lv_obj_set_size(s_wake_shield, lv_pct(100), lv_pct(100));
    lv_obj_add_flag(s_wake_shield, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_wake_shield, LV_OBJ_FLAG_GESTURE_BUBBLE);   // no swipes reach the app either
    lv_obj_add_event_cb(s_wake_shield, on_shield_pressed, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_wake_shield, on_shield_released, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_wake_shield, on_shield_released, LV_EVENT_PRESS_LOST, NULL);
}

// ---------------------------------------------------------------------------
// On / off
// ---------------------------------------------------------------------------

static void wake(wake_reason_t reason)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (!s_on) {
        s_on = true;
        stay_awake(true);                    // full speed for the UI, no light sleep
        set_touch_wakes_chip(false);
        lv_display_trigger_activity(NULL);   // a full timeout from now
        lv_timer_resume(s_timeout_timer);
        if (s_rail_is_off) {
            axp2101_set_aldo2(true);
            bsp_display_reinit_panel();
            s_rail_is_off = false;
        } else if (!s_panel_rail_off) {
            bsp_display_panel_on(true);
        }
        bsp_display_brightness_set(SCREEN_ON_BRIGHTNESS_PERCENT);
        // Woken by a tap: the finger is still on the shield, so
        // on_shield_released() drops it. Otherwise drop it now.
        if (reason != WAKE_BY_TAP && s_wake_shield != NULL) {
            lv_obj_delete(s_wake_shield);
            s_wake_shield = NULL;
        }
        ESP_LOGI(TAG, "On (%s)", WAKE_REASON_NAMES[reason]);
        watch_events_post(WATCH_EVENT_SCREEN_ON, NULL, 0);
    }
    watch_ui_unlock();
}

void screen_wake(void)
{
    wake(WAKE_BY_PWR);
}

void screen_sleep(void)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_on) {
        s_on = false;
        app_manager_go_home();            // so waking always shows the time
        add_wake_shield();
        bsp_display_brightness_set(SCREEN_OFF_BRIGHTNESS_PERCENT);
        if (s_panel_rail_off) {
            axp2101_set_aldo2(false);
            s_rail_is_off = true;
        } else {
            bsp_display_panel_on(false);
        }
        lv_timer_pause(s_timeout_timer);  // nothing to time out while off
        set_touch_wakes_chip(settings_tap_to_wake());
        stay_awake(false);                // the chip may sleep between events now
        ESP_LOGI(TAG, "Off");
        watch_events_post(WATCH_EVENT_SCREEN_OFF, NULL, 0);
    }
    watch_ui_unlock();
}

bool screen_is_on(void)
{
    return s_on;
}

// ---------------------------------------------------------------------------
// What turns it on and off
// ---------------------------------------------------------------------------

// Runs in the LVGL task every TIMEOUT_CHECK_PERIOD_MS while the screen is on:
// off after the Screen timeout setting with no touch. (LVGL tracks the time
// since the last touch.)
static void on_timeout_check(lv_timer_t *timer)
{
    const uint32_t timeout_ms = settings_screen_timeout_s() * 1000U;
    if (s_on && lv_display_get_inactive_time(NULL) >= timeout_ms) {
        screen_sleep();
    }
}

// Runs in the event loop task: raise.c saw you lift your wrist to look.
static void on_wrist_raised(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (settings_raise_to_wake()) {
        wake(WAKE_BY_RAISE);
    }
}

// Runs in the event loop task on a short PWR press.
static void on_pwr_button(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!screen_is_on()) {
        screen_wake();
    } else if (app_manager_is_home()) {
        screen_sleep();
    } else {
        app_manager_go_home();
        // Pressing PWR counts as using the watch: restart the timeout.
        if (watch_ui_lock()) {
            lv_display_trigger_activity(NULL);
            watch_ui_unlock();
        }
    }
}

// The two power locks that keep the chip awake while the screen is on. With
// power management off in the build there's nothing to lock: carry on.
static void create_power_locks(void)
{
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "screen_on", &s_full_speed_lock) != ESP_OK ||
        esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "screen_on", &s_no_sleep_lock) != ESP_OK) {
        ESP_LOGW(TAG, "No power locks (is CONFIG_PM_ENABLE off?): the chip won't sleep");
        s_full_speed_lock = NULL;
        s_no_sleep_lock = NULL;
    }
}

esp_err_t screen_start(void)
{
    create_power_locks();
    stay_awake(true);   // the screen starts on

    if (!watch_ui_lock()) {
        return ESP_FAIL;
    }
    use_esp_timer_as_lvgl_clock();
    bsp_display_brightness_set(SCREEN_ON_BRIGHTNESS_PERCENT);
    lv_display_trigger_activity(NULL);
    s_timeout_timer = lv_timer_create(on_timeout_check, TIMEOUT_CHECK_PERIOD_MS, NULL);
    watch_ui_unlock();

    ESP_RETURN_ON_ERROR(take_over_touch_interrupt(), TAG, "touch interrupt");
    ESP_RETURN_ON_ERROR(watch_events_subscribe(WATCH_EVENT_WRIST_RAISED, on_wrist_raised, NULL,
                                               &s_wrist_raised_subscription), TAG, "raise events");
    return watch_events_subscribe(WATCH_EVENT_PWR_BUTTON_PRESSED, on_pwr_button, NULL, &s_pwr_button_subscription);
}
