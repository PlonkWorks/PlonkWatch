#include "screen.h"

#include <stdio.h>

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
#include "motor.h"
#include "rest.h"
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

// A "glance": the screen came on because you raised your wrist, and you
// haven't touched it. Most looks at a watch are a few seconds long (studies:
// ~4 s), so a glance goes off after this many seconds (or the Screen timeout
// setting, if that's shorter), or as soon as the arm goes down again
// (raise.c). Touching it makes it a normal screen-on with the full timeout.
#define GLANCE_TIMEOUT_S 5

// Panel shutdown (CO5300 datasheet 5.6.3): sleep-in, then wait at least 5
// frames (83 ms at 60 Hz) before cutting its supply. Then deep standby (7.5.37),
// so the controller, which stays on VCC3V3, draws ~3 uA instead of ~135 uA.
// Waking resets the panel, which is the only way out of deep standby.
#define PANEL_SLEEP_IN_SETTLE_MS 120

// CPU speed while the screen is on: full speed (240 MHz) only while LVGL is
// busy, i.e. drawing or handling a touch, then back down to 40 MHz once it's
// been idle this long. A watch face sitting there needs almost no CPU: until
// 2026-12-07 it was held at 240 MHz the whole time the screen was on.
// (240 MHz finishes a frame using less energy than 160 MHz would: ESP32-S3
// datasheet table 5-9, ~0.45 vs ~0.5 mA per MHz flat out. So: fast, then idle.)
#define BOOST_HOLD_MS 300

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

// While the screen is on, the chip stays out of light sleep (touch must be
// read at once, and LVGL's timers run). Full speed only while LVGL is busy.
static esp_pm_lock_handle_t s_boost_lock;
static esp_pm_lock_handle_t s_no_sleep_lock;
static bool s_boosted;              // holding s_boost_lock (lock held)
static uint32_t s_boost_last_ms;    // LVGL's clock, last time it was busy (lock held)

// See GLANCE_TIMEOUT_S. Read by raise.c's task, written with the lock held.
static volatile bool s_glance;
static esp_event_handler_instance_t s_wrist_lowered_subscription;

// True while the screen is off with Tap to wake on: touch then wakes the chip
// from light sleep (see "Touch" below). Read by an interrupt handler.
static volatile bool s_touch_wakes_chip;
static TaskHandle_t s_touch_rearm_task;

// ---------------------------------------------------------------------------
// Staying awake while the screen is on
// ---------------------------------------------------------------------------

static void stay_awake(bool awake)
{
    if (s_no_sleep_lock == NULL) {
        return;   // power management is off (see create_power_locks)
    }
    if (awake) {
        esp_pm_lock_acquire(s_no_sleep_lock);
    } else {
        esp_pm_lock_release(s_no_sleep_lock);
    }
}

// LVGL is about to do work: full speed now, and for BOOST_HOLD_MS after.
// Lock held (LVGL task, or a caller holding watch_ui_lock).
static void boost(void)
{
    s_boost_last_ms = lv_tick_get();
    if (!s_boosted && s_boost_lock != NULL) {
        esp_pm_lock_acquire(s_boost_lock);
        s_boosted = true;
    }
}

// Lock held.
static void end_boost(void)
{
    if (s_boosted) {
        esp_pm_lock_release(s_boost_lock);
        s_boosted = false;
    }
}

// LVGL only runs a refresh when something changed (lv_refr.c pauses its timer
// otherwise), so this is "about to draw".
// Only while the screen is on: the boost is released by on_timeout_check,
// which is paused while it's off, so a boost taken then (going home, a
// notification updating the face) would hold 240 MHz and block light sleep.
static void on_refresh_start(lv_event_t *event)
{
    if (s_on) {
        boost();
    }
}

// Runs in the LVGL task before the touched widget hears about the press.
// While off, a press lands on the wake shield, and wake() boosts if it wakes.
static void on_touch_pressed(lv_event_t *event)
{
    if (s_on) {
        boost();
        s_glance = false;   // you're using it: the full timeout applies now
    }
}

// Runs in the LVGL task when a touch turns out to be a swipe. LVGL would still
// "click" whatever the swipe started on once the finger lifts, unless the swipe
// happened to open another screen: swiping down from Dismiss dismissed (#28).
// So ignore the rest of the touch.
static void on_swipe(lv_event_t *event)
{
    // Who got the swipe? Normally a parent of the widget under the finger, up to
    // the app's screen. If it's that widget itself, it keeps its swipes (no
    // LV_OBJ_FLAG_GESTURE_BUBBLE: the wake shield, or a slider): leave it be.
    const lv_obj_t *swiped = lv_event_get_param(event);
    if (swiped != lv_indev_get_active_obj()) {
        lv_indev_wait_release(lv_indev_active());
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

// The dev console's `wakelab` runs the wake in slow motion: before each step
// the watch buzzes the step's number, so whoever watches the glass can say
// which step shows what (the wake's green/white flash, 2026-12-08).
#define WAKE_LAB_PAUSE_MS   4000   // time to look at the result of each step
#define WAKE_LAB_BUZZ_MS    120
#define WAKE_LAB_GAP_MS     250

// Does nothing in a normal wake (pause_ms 0).
static void lab_step(uint32_t pause_ms, uint8_t step, const char *what)
{
    if (pause_ms == 0) {
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(pause_ms));   // look at the last step
    printf("wakelab: %u buzz%s: %s\n", step, step == 1 ? "" : "es", what);
    motor_buzz(step, WAKE_LAB_BUZZ_MS, WAKE_LAB_GAP_MS);
    vTaskDelay(pdMS_TO_TICKS(step * (WAKE_LAB_BUZZ_MS + WAKE_LAB_GAP_MS) + 500));   // let the buzzing finish
}

static void wake_with_pauses(wake_reason_t reason, uint32_t lab_pause_ms)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (!s_on) {
        s_on = true;
        stay_awake(true);                    // no light sleep while it's on
        boost();                             // the panel re-init and first frame
        s_glance = (reason == WAKE_BY_RAISE);
        rest_note_activity();
        set_touch_wakes_chip(false);
        lv_display_trigger_activity(NULL);   // a full timeout from now
        lv_timer_resume(s_timeout_timer);
        // Both leave the panel's display OFF (black), whatever its frame
        // memory holds: random after the rail was off.
        if (s_rail_is_off) {
            lab_step(lab_pause_ms, 1, "panel power on (ALDO2)");
            axp2101_set_aldo2(true);
            lab_step(lab_pause_ms, 2, "panel reset and init, display off");
            bsp_display_reinit_panel();
            s_rail_is_off = false;
        } else if (!s_panel_rail_off) {
            lab_step(lab_pause_ms, 2, "panel sleep-out, display off");
            bsp_display_panel_on(true);    // sleep-out
        }
        // The panel's picture is gone (rail cut, deep standby), and anything
        // LVGL drew while it was off (going home) went nowhere. LVGL only
        // redraws what changed, so without this the old garbage stays on
        // screen as green bars wherever nothing updates (seen 2026-12-07).
        // Draw one whole frame into the panel while its display is off, then
        // show it, so nothing half-drawn is ever on the glass. (The bars came
        // back on 2026-12-08 because this redraw FAILED: see the BSP's
        // bsp-panel-dma-buffer.patch. `wakelab` on the dev console shows each step.)
        lab_step(lab_pause_ms, 3, "draw the whole screen, display off");
        lv_obj_invalidate(lv_screen_active());
        lv_refr_now(NULL);
        lab_step(lab_pause_ms, 4, "display on, brightness 0");
        // lv_refr_now() returns with the last chunk still queued. Display-on
        // waits for it: the SPI panel driver finishes every queued pixel
        // transfer before it sends a command (panel_io_spi_tx_param, IDF 6.0.2).
        bsp_display_show(true);
        lab_step(lab_pause_ms, 5, "brightness up");
        bsp_display_brightness_set(SCREEN_ON_BRIGHTNESS_PERCENT);
        if (lab_pause_ms != 0) {
            lab_step(lab_pause_ms, 6, "draw the whole screen again, display on");
            lv_obj_invalidate(lv_screen_active());
            lv_refr_now(NULL);
        }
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

static void wake(wake_reason_t reason)
{
    wake_with_pauses(reason, 0);
}

void screen_wake(void)
{
    wake(WAKE_BY_PWR);
}

// Its own task: the redraw needs more stack than the dev console has.
static void wake_lab_task(void *unused)
{
    printf("wakelab: screen off, then each wake step after its number of buzzes, %d s apart\n",
           WAKE_LAB_PAUSE_MS / 1000);
    screen_sleep();
    wake_with_pauses(WAKE_BY_PWR, WAKE_LAB_PAUSE_MS);
    printf("wakelab: done\n");
    vTaskDelete(NULL);
}

void screen_wake_lab(void)
{
    if (xTaskCreate(wake_lab_task, "wakelab", 8192, NULL, 3, NULL) != pdPASS) {
        printf("wakelab: no memory for its task\n");
    }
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
        s_glance = false;
        bsp_display_brightness_set(SCREEN_OFF_BRIGHTNESS_PERCENT);
        bsp_display_panel_on(false);      // display off (0x28), sleep-in (0x10)
        if (s_panel_rail_off) {
            vTaskDelay(pdMS_TO_TICKS(PANEL_SLEEP_IN_SETTLE_MS));
            bsp_display_panel_deep_standby();
            axp2101_set_aldo2(false);
            s_rail_is_off = true;
        }
        lv_timer_pause(s_timeout_timer);  // nothing to time out while off
        set_touch_wakes_chip(settings_tap_to_wake());
        end_boost();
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

bool screen_is_glance(void)
{
    return s_glance;
}

// ---------------------------------------------------------------------------
// What turns it on and off
// ---------------------------------------------------------------------------

// Runs in the LVGL task every TIMEOUT_CHECK_PERIOD_MS while the screen is on:
// off after the Screen timeout setting with no touch. (LVGL tracks the time
// since the last touch.)
static void on_timeout_check(lv_timer_t *timer)
{
    uint32_t timeout_s = settings_screen_timeout_s();
    if (s_glance && timeout_s > GLANCE_TIMEOUT_S) {
        timeout_s = GLANCE_TIMEOUT_S;
    }
    if (s_on && lv_display_get_inactive_time(NULL) >= timeout_s * 1000U) {
        screen_sleep();
        return;
    }
    // Nothing drawn or touched for a moment: back down to 40 MHz.
    if (s_boosted && lv_tick_elaps(s_boost_last_ms) >= BOOST_HOLD_MS) {
        end_boost();
    }
}

// Runs in the event loop task: after a raise, the arm went down again.
static void on_wrist_lowered(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (s_glance) {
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
    s_glance = false;   // a button press means you're using it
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

// The power locks: no light sleep while the screen is on, and full speed
// while LVGL is busy. With power management off in the build there's
// nothing to lock: carry on.
static void create_power_locks(void)
{
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "screen_busy", &s_boost_lock) != ESP_OK ||
        esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "screen_on", &s_no_sleep_lock) != ESP_OK) {
        ESP_LOGW(TAG, "No power locks (is CONFIG_PM_ENABLE off?): the chip won't sleep");
        s_boost_lock = NULL;
        s_no_sleep_lock = NULL;
    }
}

// Lock held. Hook LVGL's "about to draw" and "touched" moments for boost(),
// and set up how touches become swipes.
static void set_up_drawing_and_touch(void)
{
    lv_display_add_event_cb(lv_display_get_default(), on_refresh_start, LV_EVENT_REFR_START, NULL);
    for (lv_indev_t *indev = lv_indev_get_next(NULL); indev != NULL; indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) {
            lv_indev_add_event_cb(indev, on_touch_pressed, LV_EVENT_PRESSED, NULL);
            // Slow swipes count too. By default LVGL forgets a swipe whenever
            // the finger moves less than 3 px between two readings, so a
            // relaxed swipe did nothing, or pressed the button it started on,
            // even Dismiss (#28). A swipe must still cover LVGL's 50 px.
            lv_indev_set_gesture_min_velocity(indev, 0);
            lv_indev_add_event_cb(indev, on_swipe, LV_EVENT_GESTURE, NULL);
        }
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
    set_up_drawing_and_touch();
    boost();
    bsp_display_brightness_set(SCREEN_ON_BRIGHTNESS_PERCENT);
    lv_display_trigger_activity(NULL);
    s_timeout_timer = lv_timer_create(on_timeout_check, TIMEOUT_CHECK_PERIOD_MS, NULL);
    watch_ui_unlock();

    ESP_RETURN_ON_ERROR(take_over_touch_interrupt(), TAG, "touch interrupt");
    ESP_RETURN_ON_ERROR(watch_events_subscribe(WATCH_EVENT_WRIST_RAISED, on_wrist_raised, NULL,
                                               &s_wrist_raised_subscription), TAG, "raise events");
    ESP_RETURN_ON_ERROR(watch_events_subscribe(WATCH_EVENT_WRIST_LOWERED, on_wrist_lowered, NULL,
                                               &s_wrist_lowered_subscription), TAG, "lower events");
    return watch_events_subscribe(WATCH_EVENT_PWR_BUTTON_PRESSED, on_pwr_button, NULL, &s_pwr_button_subscription);
}
