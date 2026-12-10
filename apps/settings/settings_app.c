// Settings: your preferences, one row each. Changes apply straight away and
// are saved (components/settings).
//
// Adding a setting: add it to components/settings first, then a row here:
//   add_switch_row()  for on/off
//   add_choice_row()  for one of a few values (tap the row to step through them)
// The watch face has its own row (add_face_row): its values are names, from face_store.

#include <stdbool.h>
#include <stdio.h>

#include "face_store.h"
#include "settings.h"
#include "theme.h"
#include "watch_app.h"

// Look: PlonkWorks (theme.h). Each setting is a card row: name + hint on the left,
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

static const switch_setting_t RAISE_TO_WAKE = {
    .get = settings_raise_to_wake,
    .set = settings_set_raise_to_wake,
};

static const switch_setting_t TAP_TO_WAKE = {
    .get = settings_tap_to_wake,
    .set = settings_set_tap_to_wake,
};

// One setting with a few allowed values: how to read and change it, the
// values in order, and how to show one (e.g. "%u s").
typedef struct {
    uint8_t (*get)(void);
    esp_err_t (*set)(uint8_t value);
    const uint8_t *choices;
    size_t choice_count;
    const char *format;
} choice_setting_t;

static const choice_setting_t SCREEN_TIMEOUT = {
    .get          = settings_screen_timeout_s,
    .set          = settings_set_screen_timeout_s,
    .choices      = SETTINGS_SCREEN_TIMEOUT_CHOICES,
    .choice_count = SETTINGS_SCREEN_TIMEOUT_CHOICE_COUNT,
    .format       = "%u s",
};

// Runs in the LVGL task when a switch is flipped.
static void on_switch_changed(lv_event_t *event)
{
    lv_obj_t *switch_obj = lv_event_get_target(event);
    const switch_setting_t *setting = lv_event_get_user_data(event);
    setting->set(lv_obj_has_state(switch_obj, LV_STATE_CHECKED));
}

// A card row with the setting's name and a one-line hint on the left. The
// caller puts the control on the right.
static lv_obj_t *add_row(lv_obj_t *list, const char *name, const char *hint)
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
    return row;
}

// A row with a switch on the right.
static void add_switch_row(lv_obj_t *list, const char *name, const char *hint, const switch_setting_t *setting)
{
    lv_obj_t *row = add_row(list, name, hint);

    lv_obj_t *switch_obj = lv_switch_create(row);
    theme_skin_switch(switch_obj);
    if (setting->get()) {
        lv_obj_add_state(switch_obj, LV_STATE_CHECKED);
    }
    // The setting struct is static, so it's safe as user data.
    lv_obj_add_event_cb(switch_obj, on_switch_changed, LV_EVENT_VALUE_CHANGED, (void *)setting);
}

// Show a choice setting's current value in its label, e.g. "15 s".
static void show_choice(lv_obj_t *value_label, const choice_setting_t *setting)
{
    char text[16];
    snprintf(text, sizeof(text), setting->format, (unsigned)setting->get());
    lv_label_set_text(value_label, text);
}

// Runs in the LVGL task: the row was tapped, so step to the next value
// (wrapping round from the last to the first).
static void on_choice_row_clicked(lv_event_t *event)
{
    lv_obj_t *row = lv_event_get_current_target(event);
    const choice_setting_t *setting = lv_event_get_user_data(event);

    const uint8_t current = setting->get();
    size_t next = 0;
    for (size_t i = 0; i < setting->choice_count; i++) {
        if (setting->choices[i] == current) {
            next = (i + 1) % setting->choice_count;
            break;
        }
    }
    setting->set(setting->choices[next]);

    // The value label is the row's last child (added last in add_choice_row).
    show_choice(lv_obj_get_child(row, -1), setting);
}

// A row showing the current value on the right, as a value (mono, copper:
// it is also what a tap changes); tap the row to change it.
static void add_choice_row(lv_obj_t *list, const char *name, const char *hint, const choice_setting_t *setting)
{
    lv_obj_t *row = add_row(list, name, hint);
    lv_obj_add_style(row, theme_style_wash(THEME_ROLE_BRAND), LV_STATE_PRESSED);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *value_label = lv_label_create(row);
    theme_text_font(value_label, THEME_FONT_VALUE);
    theme_text_role(value_label, THEME_ROLE_BRAND);
    show_choice(value_label, setting);

    // The setting struct is static, so it's safe as user data.
    lv_obj_add_event_cb(row, on_choice_row_clicked, LV_EVENT_CLICKED, (void *)setting);
}

// Runs in the LVGL task: the "Watch face" row was tapped, so step to the next
// face (wrapping round). The watch face app loads it the next time it opens.
static void on_face_row_clicked(lv_event_t *event)
{
    lv_obj_t *row = lv_event_get_current_target(event);
    const size_t next = (face_store_index_of(settings_watch_face()) + 1) % face_store_count();
    settings_set_watch_face(face_store_id(next));
    // The value label is the row's last child (added last in add_face_row).
    lv_label_set_text(lv_obj_get_child(row, -1), face_store_name(next));
}

// A row showing the chosen watch face's name on the right; tap it to change.
static void add_face_row(lv_obj_t *list)
{
    lv_obj_t *row = add_row(list, "Watch face", "Tap for the next one");
    lv_obj_add_style(row, theme_style_wash(THEME_ROLE_BRAND), LV_STATE_PRESSED);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *value_label = lv_label_create(row);
    theme_text_font(value_label, THEME_FONT_BODY);
    theme_text_role(value_label, THEME_ROLE_BRAND);
    lv_label_set_text(value_label, face_store_name(face_store_index_of(settings_watch_face())));

    lv_obj_add_event_cb(row, on_face_row_clicked, LV_EVENT_CLICKED, NULL);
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

    add_face_row(list);
    add_switch_row(list, "24-hour clock", "Off: 1:05 PM    On: 13:05", &CLOCK_24_HOUR);
    add_choice_row(list, "Screen timeout", "Screen off after no touch", &SCREEN_TIMEOUT);
    add_switch_row(list, "Raise to wake", "Lift your wrist to look", &RAISE_TO_WAKE);
    add_switch_row(list, "Tap to wake", "Touch the dark screen to turn it on", &TAP_TO_WAKE);
}

// Nothing to clean up: no timers or event subscriptions, and the screen (with
// every widget on it) is deleted by the app manager.
const watch_app_t SETTINGS_APP = {
    .name     = "Settings",
    .icon     = LV_SYMBOL_SETTINGS,
    .on_open  = settings_open,
    .on_close = NULL,
};
