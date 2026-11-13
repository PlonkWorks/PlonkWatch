#include "app_manager.h"

#include "esp_log.h"
#include "bsp/esp-bsp.h"

#include "launcher.h"
#include "watch_events.h"
#include "watch_ui.h"

static const char *TAG = "app_manager";

// How long the slide between screens takes. Short: a watch should feel snappy.
#define SCREEN_SLIDE_MS 180

// The launcher, wrapped as an app so it follows the same open/close lifecycle.
static void launcher_on_open(lv_obj_t *screen);
static const watch_app_t LAUNCHER_APP = {
    .name     = "Apps",
    .icon     = LV_SYMBOL_LIST,
    .on_open  = launcher_on_open,
    .on_close = NULL,
};

static const app_manager_config_t *s_config;
static const watch_app_t *s_current_app;  // what's on screen now
static esp_event_handler_instance_t s_pwr_button_subscription;

static void launcher_on_open(lv_obj_t *screen)
{
    launcher_build(screen, s_config->apps, s_config->app_count);
}

static void switch_to(const watch_app_t *app, lv_screen_load_anim_t slide);

// Swipe handling, attached to every app's screen.
static void on_gesture(lv_event_t *event)
{
    const lv_dir_t direction = lv_indev_get_gesture_dir(lv_indev_active());

    const bool at_home = (s_current_app == s_config->home);

    if (at_home && direction == LV_DIR_LEFT) {
        app_manager_open_launcher();
    } else if (at_home && direction == LV_DIR_TOP && s_config->swipe_up != NULL) {
        switch_to(s_config->swipe_up, LV_SCREEN_LOAD_ANIM_MOVE_TOP);   // slides up from the bottom
    } else if (!at_home && direction == LV_DIR_RIGHT) {
        app_manager_go_home();
    }
}

// The PWR button takes you home from anywhere. Runs in the event loop task.
static void on_pwr_button(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    app_manager_go_home();
}

// Close the current app and show `app`, with the given slide animation.
static void switch_to(const watch_app_t *app, lv_screen_load_anim_t slide)
{
    if (app == NULL || app == s_current_app) {
        return;
    }

    bsp_display_lock(0);

    // 1. Let the old app stop its timers and event subscriptions. Its screen
    //    stays visible during the slide, then LVGL deletes it (auto_del below).
    if (s_current_app != NULL && s_current_app->on_close != NULL) {
        s_current_app->on_close();
    }

    // 2. A fresh black screen for the new app.
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(screen, on_gesture, LV_EVENT_GESTURE, NULL);

    // 3. Let the new app build its UI, then slide it in.
    s_current_app = app;
    app->on_open(screen);
    lv_screen_load_anim(screen, slide, SCREEN_SLIDE_MS, 0, true);

    bsp_display_unlock();
    ESP_LOGI(TAG, "Opened \"%s\"", app->name);
}

// The display lock, for apps (see watch_ui.h). 0 = wait as long as it takes.
bool watch_ui_lock(void)
{
    return bsp_display_lock(0);
}

void watch_ui_unlock(void)
{
    bsp_display_unlock();
}

void app_manager_start(const app_manager_config_t *config)
{
    s_config = config;

    if (watch_events_subscribe(WATCH_EVENT_PWR_BUTTON_PRESSED, on_pwr_button, NULL,
                               &s_pwr_button_subscription) != ESP_OK) {
        ESP_LOGW(TAG, "Couldn't subscribe to the PWR button: it won't take you home");
    }

    switch_to(config->home, LV_SCREEN_LOAD_ANIM_NONE);
}

void app_manager_open(const watch_app_t *app)
{
    switch_to(app, LV_SCREEN_LOAD_ANIM_MOVE_LEFT);   // new app slides in from the right
}

void app_manager_go_home(void)
{
    switch_to(s_config->home, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT);  // home slides in from the left
}

void app_manager_open_launcher(void)
{
    switch_to(&LAUNCHER_APP, LV_SCREEN_LOAD_ANIM_MOVE_LEFT);
}
