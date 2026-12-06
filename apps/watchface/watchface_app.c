// Watch face: the home screen. Big local time, the date, the battery, and how
// many notifications came in since you last looked.
//
// PlonkLab neon (theme.h), and mostly empty on purpose: on an AMOLED, dark
// pixels cost (almost) no power. Colors by role: cyan = data (time, battery),
// purple = secondary (date), green = connected, pink = "something new".
// A nicer, purpose-made font arrives with the UI epic (#9); for now the
// largest built-in font is scaled up.

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "notifications.h"
#include "phone_link.h"
#include "settings.h"
#include "theme.h"
#include "timekeeping.h"
#include "watch_app.h"
#include "watch_events.h"
#include "watch_ui.h"

// Below these battery levels the reading turns amber, then red.
#define BATTERY_WARN_PERCENT   20
#define BATTERY_ERROR_PERCENT  10

// The time is drawn in Montserrat 48 scaled up 2.5x. LVGL's scale unit is
// 1/256 (256 = 100%).
#define TIME_SCALE       (256 * 5 / 2)

// Where the time sits: this far above the screen's centre.
#define TIME_Y           (-30)

// 12-hour mode: the gap between the digits and "AM"/"PM". The widest pair
// ("10:08 PM") is ~358 px of the 410 px screen (digits ~309 px at 2.5x).
#define AMPM_GAP         8

// How often to check the clock. The display only changes once a minute.
#define TICK_PERIOD_MS   1000

static lv_obj_t *s_time_label;
static lv_obj_t *s_ampm_label;       // "AM"/"PM" in 12-hour mode, else empty
static lv_obj_t *s_date_label;
static lv_obj_t *s_battery_label;
static lv_obj_t *s_phone_label;      // a Bluetooth symbol while the phone is connected
static lv_obj_t *s_new_label;        // "N new" notifications, or empty
static lv_timer_t *s_tick_timer;
static esp_event_handler_instance_t s_battery_subscription;
static esp_event_handler_instance_t s_phone_connected_subscription;
static esp_event_handler_instance_t s_phone_disconnected_subscription;
static esp_event_handler_instance_t s_notification_added_subscription;
static esp_event_handler_instance_t s_notification_removed_subscription;
static esp_event_handler_instance_t s_settings_subscription;
static esp_event_handler_instance_t s_screen_off_subscription;
static esp_event_handler_instance_t s_screen_on_subscription;
// What's on screen now ("1:05PM" or "13:05"). Comparing the formatted text
// (not just the minute) means a timezone or 12/24-hour change shows up
// within a second, too.
static char s_shown_time[16];

// Pick a battery glyph for the level (glyphs are built into the Montserrat fonts).
static const char *battery_symbol(const watch_battery_t *battery)
{
    if (battery->charging) return LV_SYMBOL_CHARGE;
    if (battery->percent >= 90) return LV_SYMBOL_BATTERY_FULL;
    if (battery->percent >= 65) return LV_SYMBOL_BATTERY_3;
    if (battery->percent >= 35) return LV_SYMBOL_BATTERY_2;
    if (battery->percent >= 10) return LV_SYMBOL_BATTERY_1;
    return LV_SYMBOL_BATTERY_EMPTY;
}

// The battery reading's color: a normal reading is data (cyan); low is a
// warning, very low an error. Charging is never a warning.
static theme_role_t battery_role(const watch_battery_t *battery)
{
    if (battery->charging) return THEME_ROLE_DATA;
    if (battery->percent < BATTERY_ERROR_PERCENT) return THEME_ROLE_ERROR;
    if (battery->percent < BATTERY_WARN_PERCENT) return THEME_ROLE_WARN;
    return THEME_ROLE_DATA;
}

// Must be called with the display lock held.
static void show_battery(const watch_battery_t *battery)
{
    char text[24];
    snprintf(text, sizeof(text), "%s %u%%", battery_symbol(battery), battery->percent);
    lv_label_set_text(s_battery_label, text);
    theme_text_role(s_battery_label, battery_role(battery));
}

// Runs in the LVGL task (lock held): refresh the time when the minute changes.
// "13:05" in 24-hour mode; "1:05" + "PM" in 12-hour mode (Settings).
static void format_time(const struct tm *local, char *digits, size_t digits_size, char *ampm, size_t ampm_size)
{
    if (settings_clock_24_hour()) {
        strftime(digits, digits_size, "%H:%M", local);
        ampm[0] = '\0';
        return;
    }
    strftime(digits, digits_size, "%I:%M", local);              // "01:05"
    if (digits[0] == '0') {
        memmove(digits, digits + 1, strlen(digits));            // -> "1:05" (moves the NUL too)
    }
    strftime(ampm, ampm_size, "%p", local);                     // "AM" / "PM"
}

// The time is drawn scaled up around its centre, and LVGL's layout doesn't
// know about that, so we place things by hand: in 12-hour mode the digits and
// AM/PM are centred as a pair, with AM/PM sitting on the digits' baseline.
// Must be called with the display lock held, after the texts are set.
static void place_time(void)
{
    lv_obj_update_layout(s_time_label);
    lv_obj_update_layout(s_ampm_label);
    const int32_t digits_width = lv_obj_get_width(s_time_label) * TIME_SCALE / 256;   // as drawn
    const bool has_ampm = lv_label_get_text(s_ampm_label)[0] != '\0';
    if (!has_ampm) {
        lv_obj_align(s_time_label, LV_ALIGN_CENTER, 0, TIME_Y);
        return;
    }

    const int32_t ampm_width = lv_obj_get_width(s_ampm_label);
    const int32_t pair_width = digits_width + AMPM_GAP + ampm_width;
    lv_obj_align(s_time_label, LV_ALIGN_CENTER, -pair_width / 2 + digits_width / 2, TIME_Y);

    // A one-line label's baseline is (line height / 2 - base_line) below its
    // centre; the digits' is scaled up with them.
    const lv_font_t *digits_font = theme_font(THEME_FONT_HUGE);
    const lv_font_t *ampm_font = theme_font(THEME_FONT_BODY);
    const int32_t digits_baseline = (digits_font->line_height / 2 - digits_font->base_line) * TIME_SCALE / 256;
    const int32_t ampm_baseline = ampm_font->line_height / 2 - ampm_font->base_line;
    lv_obj_align(s_ampm_label, LV_ALIGN_CENTER, pair_width / 2 - ampm_width / 2,
                 TIME_Y + digits_baseline - ampm_baseline);
}

static void on_tick(lv_timer_t *timer)
{
    if (!timekeeping_is_valid()) {
        lv_label_set_text(s_time_label, "--:--");
        lv_label_set_text(s_ampm_label, "");
        lv_label_set_text(s_date_label, "clock not set");
        place_time();
        return;
    }

    const time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);

    char digits[8];
    char ampm[4];
    format_time(&local, digits, sizeof(digits), ampm, sizeof(ampm));

    char shown[sizeof(s_shown_time)];
    snprintf(shown, sizeof(shown), "%s%s", digits, ampm);
    if (strcmp(shown, s_shown_time) == 0) {
        return;  // nothing visible changed
    }
    strcpy(s_shown_time, shown);
    lv_label_set_text(s_time_label, digits);
    lv_label_set_text(s_ampm_label, ampm);
    place_time();

    char date_text[24];
    strftime(date_text, sizeof(date_text), "%a %d %b", &local);   // e.g. "Fri 13 Nov"
    lv_label_set_text(s_date_label, date_text);
}

// Runs in the event loop task: take the lock, and check we're still open.
static void on_battery_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_battery_label != NULL) {
        show_battery((const watch_battery_t *)data);
    }
    watch_ui_unlock();
}

// The 1 Hz tick wakes the chip. While the screen is off there is nothing to
// paint, so the tick pauses. On wake it paints the current time once, then
// resumes. Runs on the event loop, so it takes the display lock.
static void on_screen(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_tick_timer != NULL) {
        if (id == WATCH_EVENT_SCREEN_OFF) {
            lv_timer_pause(s_tick_timer);
        } else {
            s_shown_time[0] = '\0';
            on_tick(s_tick_timer);
            lv_timer_resume(s_tick_timer);
        }
    }
    watch_ui_unlock();
}

// Runs in the event loop task: a setting changed (maybe 12/24-hour), so redraw
// the time now rather than at the next minute.
static void on_settings_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_time_label != NULL) {
        s_shown_time[0] = '\0';   // force a redraw
        on_tick(s_tick_timer);
    }
    watch_ui_unlock();
}

// Must be called with the display lock held.
static void show_phone(bool connected)
{
    lv_label_set_text(s_phone_label, connected ? LV_SYMBOL_BLUETOOTH : "");
}

// Runs in the event loop task: take the lock, and check we're still open.
static void on_phone_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_phone_label != NULL) {
        show_phone(id == WATCH_EVENT_PHONE_CONNECTED);
    }
    watch_ui_unlock();
}

// Must be called with the display lock held.
static void show_new_notifications(void)
{
    const size_t unread = notifications_unread_count();
    if (unread == 0) {
        lv_label_set_text(s_new_label, "");
        return;
    }
    char text[24];
    snprintf(text, sizeof(text), LV_SYMBOL_BELL " %u new", (unsigned)unread);
    lv_label_set_text(s_new_label, text);
}

// Runs in the event loop task: take the lock, and check we're still open.
static void on_notifications_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    if (s_new_label != NULL) {
        show_new_notifications();
    }
    watch_ui_unlock();
}

// An empty label in the given font and color role.
static lv_obj_t *add_label(lv_obj_t *screen, theme_font_t font, theme_role_t role)
{
    lv_obj_t *label = lv_label_create(screen);
    lv_label_set_text(label, "");
    theme_text_font(label, font);
    theme_text_role(label, role);
    return label;
}

static void watchface_open(lv_obj_t *screen)
{
    s_battery_label = add_label(screen, THEME_FONT_BODY, THEME_ROLE_DATA);
    lv_obj_align(s_battery_label, LV_ALIGN_TOP_MID, 0, 40);

    s_phone_label = add_label(screen, THEME_FONT_BODY, THEME_ROLE_OK);     // green = connected
    lv_obj_align(s_phone_label, LV_ALIGN_TOP_MID, 0, 80);

    s_time_label = add_label(screen, THEME_FONT_HUGE, THEME_ROLE_DATA);
    lv_obj_set_style_transform_scale(s_time_label, TIME_SCALE, 0);
    lv_obj_set_style_transform_pivot_x(s_time_label, lv_pct(50), 0);   // scale around the centre
    lv_obj_set_style_transform_pivot_y(s_time_label, lv_pct(50), 0);
    lv_obj_align(s_time_label, LV_ALIGN_CENTER, 0, TIME_Y);

    s_ampm_label = add_label(screen, THEME_FONT_BODY, THEME_ROLE_DATA);   // placed by place_time()

    s_date_label = add_label(screen, THEME_FONT_BODY, THEME_ROLE_ACCENT);
    lv_obj_align(s_date_label, LV_ALIGN_CENTER, 0, 70);

    s_new_label = add_label(screen, THEME_FONT_BODY, THEME_ROLE_BRAND);    // pink = "something new"
    lv_obj_align(s_new_label, LV_ALIGN_CENTER, 0, 120);

    lv_obj_t *hint = add_label(screen, THEME_FONT_SMALL, THEME_ROLE_MUTED);
    lv_label_set_text(hint, LV_SYMBOL_UP " notifications    " LV_SYMBOL_LEFT " apps");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -40);

    // Show the battery straight away if we know it, then follow updates.
    watch_battery_t battery;
    if (watch_events_last_battery(&battery)) {
        show_battery(&battery);
    }
    watch_events_subscribe(WATCH_EVENT_BATTERY_CHANGED, on_battery_changed, NULL, &s_battery_subscription);

    // Same for the phone: current state now, then follow connect/disconnect.
    show_phone(phone_link_is_connected());
    watch_events_subscribe(WATCH_EVENT_PHONE_CONNECTED, on_phone_changed, NULL, &s_phone_connected_subscription);
    watch_events_subscribe(WATCH_EVENT_PHONE_DISCONNECTED, on_phone_changed, NULL, &s_phone_disconnected_subscription);

    // And notifications: the count now, then follow arrivals and removals.
    show_new_notifications();
    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_ADDED, on_notifications_changed, NULL,
                           &s_notification_added_subscription);
    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_REMOVED, on_notifications_changed, NULL,
                           &s_notification_removed_subscription);

    // And settings: redraw the time if 12/24-hour changes.
    watch_events_subscribe(WATCH_EVENT_SETTINGS_CHANGED, on_settings_changed, NULL, &s_settings_subscription);
    watch_events_subscribe(WATCH_EVENT_SCREEN_OFF, on_screen, NULL, &s_screen_off_subscription);
    watch_events_subscribe(WATCH_EVENT_SCREEN_ON, on_screen, NULL, &s_screen_on_subscription);

    s_shown_time[0] = '\0';   // force the first draw
    s_tick_timer = lv_timer_create(on_tick, TICK_PERIOD_MS, NULL);
    on_tick(s_tick_timer);
}

static void watchface_close(void)
{
    lv_timer_delete(s_tick_timer);
    watch_events_unsubscribe(WATCH_EVENT_BATTERY_CHANGED, s_battery_subscription);
    watch_events_unsubscribe(WATCH_EVENT_PHONE_CONNECTED, s_phone_connected_subscription);
    watch_events_unsubscribe(WATCH_EVENT_PHONE_DISCONNECTED, s_phone_disconnected_subscription);
    watch_events_unsubscribe(WATCH_EVENT_NOTIFICATION_ADDED, s_notification_added_subscription);
    watch_events_unsubscribe(WATCH_EVENT_NOTIFICATION_REMOVED, s_notification_removed_subscription);
    watch_events_unsubscribe(WATCH_EVENT_SETTINGS_CHANGED, s_settings_subscription);
    watch_events_unsubscribe(WATCH_EVENT_SCREEN_OFF, s_screen_off_subscription);
    watch_events_unsubscribe(WATCH_EVENT_SCREEN_ON, s_screen_on_subscription);
    s_tick_timer = NULL;
    s_time_label = NULL;      // the handler checks this before touching the UI
    s_ampm_label = NULL;
    s_date_label = NULL;
    s_battery_label = NULL;
    s_phone_label = NULL;
    s_new_label = NULL;
}

const watch_app_t WATCHFACE_APP = {
    .name     = "Watch face",
    .icon     = LV_SYMBOL_HOME,
    .on_open  = watchface_open,
    .on_close = watchface_close,
};
