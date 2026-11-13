// Settings: your preferences, one row each. Changes apply straight away and
// are saved (components/settings).
//
// Adding a setting: add it to components/settings first, then a row here
// with add_switch_row() (or a new row kind, if it isn't on/off).

#include <stdbool.h>

#include "settings.h"
#include "theme.h"
#include "watch_app.h"

// Look: PlonkLab neon. Each setting is a card row: name + hint on the left,
// control on the right.
#define SIDE_MARGIN   THEME_SPACE_L
#define HEADER_TOP    THEME_SPACE_L
#define LIST_TOP      72
#define ROW_GAP       12

// One on/off setting: how to read it and how to change it.
typedef struct {
    bool (*get)(void);
    esp_err_t (*set)(bool on);
} switch_setting_t;

static const switch_setting_t CLOCK_24_HOUR = {
    .get = settings_clock_24_hour,
    .set = settings_set_clock_24_hour,
};

// Runs in the LVGL task when a switch is flipped.
static void on_switch_changed(lv_event_t *event)
{
    lv_obj_t *switch_obj = lv_event_get_target(event);
    const switch_setting_t *setting = lv_event_get_user_data(event);
    setting->set(lv_obj_has_state(switch_obj, LV_STATE_CHECKED));
}

// A card row: the setting's name and a one-line hint, with a switch on the right.
static void add_switch_row(lv_obj_t *list, const char *name, const char *hint, const switch_setting_t *setting)
{
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_add_style(row, theme_style_card(), 0);
    lv_obj_set_style_pad_all(row, THEME_SPACE_M, 0);
    lv_obj_set_style_pad_column(row, THEME_SPACE_M, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    // Name above hint, taking all the width the switch doesn't need.
    lv_obj_t *text = lv_obj_create(row);
    lv_obj_set_height(text, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_style_bg_opa(text, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(text, 0, 0);
    lv_obj_set_style_pad_all(text, 0, 0);
    lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(text, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(text, LV_OBJ_FLAG_CLICKABLE);   // taps go to the row, not this box

    lv_obj_t *name_label = lv_label_create(text);
    lv_label_set_text(name_label, name);
    theme_text_font(name_label, THEME_FONT_BODY);
    theme_text_role(name_label, THEME_ROLE_TEXT);

    lv_obj_t *hint_label = lv_label_create(text);
    lv_label_set_text(hint_label, hint);
    theme_text_font(hint_label, THEME_FONT_SMALL);
    theme_text_role(hint_label, THEME_ROLE_MUTED);

    lv_obj_t *switch_obj = lv_switch_create(row);
    theme_skin_switch(switch_obj);
    if (setting->get()) {
        lv_obj_add_state(switch_obj, LV_STATE_CHECKED);
    }
    // The setting struct is static, so it's safe as user data.
    lv_obj_add_event_cb(switch_obj, on_switch_changed, LV_EVENT_VALUE_CHANGED, (void *)setting);
}

static void settings_open(lv_obj_t *screen)
{
    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS " Settings");
    theme_text_font(title, THEME_FONT_BODY);
    theme_text_role(title, THEME_ROLE_BRAND);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, HEADER_TOP);

    // A transparent, vertically scrolling column of rows (like the launcher).
    lv_obj_t *list = lv_obj_create(screen);
    lv_obj_set_size(list, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_top(list, LIST_TOP, 0);
    lv_obj_set_style_pad_bottom(list, SIDE_MARGIN, 0);
    lv_obj_set_style_pad_hor(list, SIDE_MARGIN, 0);
    lv_obj_set_style_pad_row(list, ROW_GAP, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    add_switch_row(list, "24-hour clock", "Off: 1:05 PM    On: 13:05", &CLOCK_24_HOUR);
}

// Nothing to clean up: no timers or event subscriptions, and the screen (with
// every widget on it) is deleted by the app manager.
const watch_app_t SETTINGS_APP = {
    .name     = "Settings",
    .icon     = LV_SYMBOL_SETTINGS,
    .on_open  = settings_open,
    .on_close = NULL,
};
