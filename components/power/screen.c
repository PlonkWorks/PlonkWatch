#include "screen.h"

#include "esp_log.h"
#include "bsp/esp-bsp.h"

#include "app_manager.h"
#include "settings.h"
#include "watch_events.h"
#include "watch_ui.h"

static const char *TAG = "screen";

// Brightness while on. Not 100%: the panel boots at full brightness, which is
// hard on the eyes and the 400 mAh battery. (A Brightness setting can come later.)
#define SCREEN_ON_BRIGHTNESS_PERCENT  60
#define SCREEN_OFF_BRIGHTNESS_PERCENT 0

// How often to check whether the timeout has passed. Small enough that the
// screen goes off within a quarter-second of the setting.
#define TIMEOUT_CHECK_PERIOD_MS 250

// All of these are only touched with the display lock held.
static bool s_on = true;
static lv_obj_t *s_wake_shield;      // covers the dark screen; NULL while on
static esp_event_handler_instance_t s_pwr_button_subscription;

// ---------------------------------------------------------------------------
// The wake shield (lock held: these run in the LVGL task)
// ---------------------------------------------------------------------------

static void wake(bool woken_by_tap);

// A finger landed on the dark screen.
static void on_shield_pressed(lv_event_t *event)
{
    if (settings_tap_to_wake()) {
        wake(true);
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

static void wake(bool woken_by_tap)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (!s_on) {
        s_on = true;
        lv_display_trigger_activity(NULL);   // a full timeout from now
        bsp_display_brightness_set(SCREEN_ON_BRIGHTNESS_PERCENT);
        // Woken by PWR: drop the shield now. Woken by a tap: the finger is
        // still on the shield, so on_shield_released() drops it.
        if (!woken_by_tap && s_wake_shield != NULL) {
            lv_obj_delete(s_wake_shield);
            s_wake_shield = NULL;
        }
        ESP_LOGI(TAG, "On (%s)", woken_by_tap ? "tap" : "PWR");
        watch_events_post(WATCH_EVENT_SCREEN_ON, NULL, 0);
    }
    watch_ui_unlock();
}

void screen_wake(void)
{
    wake(false);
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

// Runs in the LVGL task every TIMEOUT_CHECK_PERIOD_MS: off after the Screen
// timeout setting with no touch. (LVGL tracks the time since the last touch.)
static void on_timeout_check(lv_timer_t *timer)
{
    const uint32_t timeout_ms = settings_screen_timeout_s() * 1000U;
    if (s_on && lv_display_get_inactive_time(NULL) >= timeout_ms) {
        screen_sleep();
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

esp_err_t screen_start(void)
{
    if (!watch_ui_lock()) {
        return ESP_FAIL;
    }
    bsp_display_brightness_set(SCREEN_ON_BRIGHTNESS_PERCENT);
    lv_display_trigger_activity(NULL);
    lv_timer_create(on_timeout_check, TIMEOUT_CHECK_PERIOD_MS, NULL);
    watch_ui_unlock();

    return watch_events_subscribe(WATCH_EVENT_PWR_BUTTON_PRESSED, on_pwr_button, NULL, &s_pwr_button_subscription);
}
