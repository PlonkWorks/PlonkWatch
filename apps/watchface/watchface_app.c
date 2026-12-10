// Watch face: the home screen.
//
// The layout follows docs/face_example.png, in the PlonkLab neon colors
// (theme.h) on true black: on an AMOLED, dark pixels cost (almost) no power.
//
//   +------------------------------------+
//   |  May     20        [ Sat ]         |   date row: month, day, weekday box
//   |  MONTH   DAY                       |
//   |  ================================  |   divider
//   |  [PM]                              |   AM/PM pill (12-hour mode only)
//   |                                    |
//   |        0 4 : 3 6                   |   the time, as big as fits
//   |  (bt)                         19   |   phone link mark, seconds
//   |     ____________________________   |
//   |    / BATTERY     |  NEW         \  |   bottom panel
//   |   /    41%       |  (bell) 1     \ |
//   +------------------------------------+
//
// Colors by role: cyan = live values (time, date, battery), pink = captions,
// frames and "something new". A low battery still turns amber, then red.
// A purpose-made font arrives with the UI epic (#9); for now the largest
// built-in font is scaled up for the time.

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

// How often to check the clock. The seconds change every tick; the rest of
// the face only changes once a minute.
#define TICK_PERIOD_MS   1000

// ---------------------------------------------------------------------------
// Layout, in pixels on the 410 x 502 screen. The panel's corners are rounded,
// so nothing sits closer to an edge than SIDE_MARGIN.
// ---------------------------------------------------------------------------
#define SCREEN_WIDTH        410
#define SIDE_MARGIN         24
#define LINE_WIDTH          3     // the divider and the bottom panel's outline

// Date row.
#define DATE_ROW_Y          30    // top of "May", "20" and the weekday box
#define DATE_CAPTION_Y      86    // top of "MONTH" and "DAY", just under the values
#define DAY_NUMBER_X        170   // left edge of "20" (clears the widest month, "May")
// The weekday box sits in the top-right corner, where the glass is rounded: at
// the full 48 px font (a 130 x 64 box) its corner was clipped on the watch. So
// the text is drawn at 75% and the box shrinks around it. LVGL's scale unit is
// 1/256 (256 = 100%).
#define WEEKDAY_TEXT_SCALE  (256 * 3 / 4)
#define WEEKDAY_BOX_WIDTH   104   // fits the widest weekday, "Wed", at 75%
#define WEEKDAY_BOX_HEIGHT  48
#define WEEKDAY_BOX_Y       (DATE_ROW_Y + 8)   // keeps it centred on the month and day
#define DIVIDER_Y           114

// AM/PM pill.
#define AMPM_PILL_Y         130
#define AMPM_PILL_WIDTH     76
#define AMPM_PILL_HEIGHT    40
#define AMPM_PILL_RADIUS    12

// The time is drawn in Montserrat 48 scaled up 2.5x: "04:36" is then about
// 309 px wide and 135 px tall. LVGL's scale unit is 1/256 (256 = 100%).
#define TIME_SCALE          (256 * 5 / 2)
#define TIME_CENTER_Y       (-2)  // the time's centre, relative to the screen's centre
#define UNDER_TIME_Y        320   // top of the seconds and the phone mark, below the digits

// Bottom panel: a box with slanted sides, split in two.
//
//        SLANT
//       |<--->|
//        _____________________     ^
//       /          |          \    | PANEL_HEIGHT
//      /           |           \   v
//     |<------ PANEL_WIDTH ---->|
#define PANEL_TOP_Y         372
#define PANEL_HEIGHT        100   // stops 30 px short of the bottom, clear of the rounded corners
#define PANEL_WIDTH         (SCREEN_WIDTH - 2 * SIDE_MARGIN)
#define PANEL_SLANT         40
#define PANEL_CAPTION_Y     (PANEL_TOP_Y + 10)
#define PANEL_VALUE_Y       (PANEL_TOP_Y + 36)
// Each half's contents are centred this far left / right of the screen's
// centre. A little less than a quarter of the panel, because the slant eats
// into the outer side of each half.
#define PANEL_HALF_CENTER_X 78

static lv_obj_t *s_month_label;
static lv_obj_t *s_day_label;
static lv_obj_t *s_weekday_label;
static lv_obj_t *s_ampm_pill;        // hidden in 24-hour mode
static lv_obj_t *s_ampm_label;
static lv_obj_t *s_time_label;
static lv_obj_t *s_seconds_label;
static lv_obj_t *s_phone_label;      // a Bluetooth symbol while the phone is connected
static lv_obj_t *s_battery_caption;  // "BATTERY", or "CHARGING"
static lv_obj_t *s_battery_label;
static lv_obj_t *s_new_label;        // a bell and how many notifications are unread
static lv_timer_t *s_tick_timer;
static esp_event_handler_instance_t s_battery_subscription;
static esp_event_handler_instance_t s_phone_connected_subscription;
static esp_event_handler_instance_t s_phone_disconnected_subscription;
static esp_event_handler_instance_t s_notification_added_subscription;
static esp_event_handler_instance_t s_notification_removed_subscription;
static esp_event_handler_instance_t s_settings_subscription;
static esp_event_handler_instance_t s_screen_off_subscription;
static esp_event_handler_instance_t s_screen_on_subscription;
// What's on screen now ("04:36PM" or "16:36"). Comparing the formatted text
// (not just the minute) means a timezone or 12/24-hour change shows up
// within a second, too.
static char s_shown_time[16];

// The bottom panel's outline and its middle divider. lv_line keeps a pointer
// to its points, so they must outlive the widget: hence static.
static const lv_point_precise_t PANEL_OUTLINE[] = {
    {0, PANEL_HEIGHT},
    {PANEL_SLANT, 0},
    {PANEL_WIDTH - PANEL_SLANT, 0},
    {PANEL_WIDTH, PANEL_HEIGHT},
};
static const lv_point_precise_t PANEL_DIVIDER[] = {
    {PANEL_WIDTH / 2, 0},
    {PANEL_WIDTH / 2, PANEL_HEIGHT},
};

// ---------------------------------------------------------------------------
// Battery
// ---------------------------------------------------------------------------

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
    char text[8];
    snprintf(text, sizeof(text), "%u%%", battery->percent);
    lv_label_set_text(s_battery_label, text);
    theme_text_role(s_battery_label, battery_role(battery));
    // "100%" in the big font fills its half of the panel, so charging is
    // shown in the caption instead of with a symbol next to the number.
    lv_label_set_text(s_battery_caption, battery->charging ? "CHARGING" : "BATTERY");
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

// ---------------------------------------------------------------------------
// Time and date
// ---------------------------------------------------------------------------

// "16:36" in 24-hour mode; "04:36" + "PM" in 12-hour mode (Settings). The
// leading zero stays, as in the example face: the digits keep their place.
static void format_time(const struct tm *local, char *digits, size_t digits_size, char *ampm, size_t ampm_size)
{
    if (settings_clock_24_hour()) {
        strftime(digits, digits_size, "%H:%M", local);
        ampm[0] = '\0';
        return;
    }
    strftime(digits, digits_size, "%I:%M", local);   // "04:36"
    strftime(ampm, ampm_size, "%p", local);          // "AM" / "PM"
}

// Lock held. The clock has never been set: show placeholders, not 1970.
static void show_clock_not_set(void)
{
    lv_label_set_text(s_time_label, "--:--");
    lv_label_set_text(s_seconds_label, "");
    lv_label_set_text(s_month_label, "---");
    lv_label_set_text(s_day_label, "--");
    lv_label_set_text(s_weekday_label, "---");
    lv_obj_add_flag(s_ampm_pill, LV_OBJ_FLAG_HIDDEN);
    s_shown_time[0] = '\0';   // so the real time is drawn the moment the clock is set
}

// Runs in the LVGL task (lock held) once a second: the seconds every time,
// everything else only when the minute (or the clock format) changes.
static void on_tick(lv_timer_t *timer)
{
    if (!timekeeping_is_valid()) {
        show_clock_not_set();
        return;
    }

    const time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);

    char seconds[4];
    strftime(seconds, sizeof(seconds), "%S", &local);
    lv_label_set_text(s_seconds_label, seconds);

    char digits[8];
    char ampm[4];
    format_time(&local, digits, sizeof(digits), ampm, sizeof(ampm));

    char shown[sizeof(s_shown_time)];
    snprintf(shown, sizeof(shown), "%s%s", digits, ampm);
    if (strcmp(shown, s_shown_time) == 0) {
        return;  // nothing but the seconds changed
    }
    strcpy(s_shown_time, shown);
    lv_label_set_text(s_time_label, digits);

    if (ampm[0] == '\0') {
        lv_obj_add_flag(s_ampm_pill, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(s_ampm_label, ampm);
        lv_obj_remove_flag(s_ampm_pill, LV_OBJ_FLAG_HIDDEN);
    }

    // The date can only change when the time does (at midnight).
    char text[8];
    strftime(text, sizeof(text), "%b", &local);   // "May"
    lv_label_set_text(s_month_label, text);
    strftime(text, sizeof(text), "%d", &local);   // "20"
    lv_label_set_text(s_day_label, text);
    strftime(text, sizeof(text), "%a", &local);   // "Sat"
    lv_label_set_text(s_weekday_label, text);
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

// ---------------------------------------------------------------------------
// Phone link and notifications
// ---------------------------------------------------------------------------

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

// Must be called with the display lock held. Pink when there is something
// new to read, cyan (plain data) when the count is zero.
static void show_new_notifications(void)
{
    const size_t unread = notifications_unread_count();
    char text[16];
    snprintf(text, sizeof(text), LV_SYMBOL_BELL " %u", (unsigned)unread);
    lv_label_set_text(s_new_label, text);
    theme_text_role(s_new_label, unread > 0 ? THEME_ROLE_BRAND : THEME_ROLE_DATA);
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

// ---------------------------------------------------------------------------
// Building the screen
// ---------------------------------------------------------------------------

// A label with `text` in the given font and color role.
static lv_obj_t *add_label(lv_obj_t *parent, const char *text, theme_font_t font, theme_role_t role)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    theme_text_font(label, font);
    theme_text_role(label, role);
    return label;
}

// A plain box with no fill, border, padding or scrolling: a blank to style.
static lv_obj_t *add_box(lv_obj_t *parent, int32_t width, int32_t height)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, width, height);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    return box;
}

// A neon line through `points`, positioned by its top-left corner.
static void add_line(lv_obj_t *parent, const lv_point_precise_t *points, uint32_t point_count,
                     theme_role_t role, int32_t x, int32_t y)
{
    lv_obj_t *line = lv_line_create(parent);
    lv_line_set_points(line, points, point_count);
    lv_obj_set_style_line_width(line, LINE_WIDTH, 0);
    lv_obj_set_style_line_color(line, theme_color(role), 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    lv_obj_set_pos(line, x, y);
}

// Month and day (with their captions) on the left, the weekday in a box on
// the right, and a divider underneath.
static void build_date_row(lv_obj_t *screen)
{
    s_month_label = add_label(screen, "", THEME_FONT_HUGE, THEME_ROLE_DATA);
    lv_obj_set_pos(s_month_label, SIDE_MARGIN, DATE_ROW_Y);
    lv_obj_t *month_caption = add_label(screen, "MONTH", THEME_FONT_SMALL, THEME_ROLE_BRAND);
    lv_obj_set_pos(month_caption, SIDE_MARGIN, DATE_CAPTION_Y);

    s_day_label = add_label(screen, "", THEME_FONT_HUGE, THEME_ROLE_DATA);
    lv_obj_set_pos(s_day_label, DAY_NUMBER_X, DATE_ROW_Y);
    lv_obj_t *day_caption = add_label(screen, "DAY", THEME_FONT_SMALL, THEME_ROLE_BRAND);
    lv_obj_set_pos(day_caption, DAY_NUMBER_X, DATE_CAPTION_Y);

    lv_obj_t *weekday_box = add_box(screen, WEEKDAY_BOX_WIDTH, WEEKDAY_BOX_HEIGHT);
    lv_obj_set_style_border_width(weekday_box, THEME_BORDER, 0);
    lv_obj_set_style_border_color(weekday_box, theme_color(THEME_ROLE_BRAND), 0);
    lv_obj_set_style_radius(weekday_box, THEME_RADIUS, 0);
    lv_obj_align(weekday_box, LV_ALIGN_TOP_RIGHT, -SIDE_MARGIN, WEEKDAY_BOX_Y);
    // The label's own (unscaled) size is bigger than the box, and a box clips
    // its children: let this one draw past its edges, since the scaled text fits.
    lv_obj_add_flag(weekday_box, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    s_weekday_label = add_label(weekday_box, "", THEME_FONT_HUGE, THEME_ROLE_BRAND);
    lv_obj_set_style_transform_scale(s_weekday_label, WEEKDAY_TEXT_SCALE, 0);
    lv_obj_set_style_transform_pivot_x(s_weekday_label, lv_pct(50), 0);   // scale around the centre
    lv_obj_set_style_transform_pivot_y(s_weekday_label, lv_pct(50), 0);
    lv_obj_center(s_weekday_label);

    lv_obj_t *divider = add_box(screen, SCREEN_WIDTH - 2 * SIDE_MARGIN, LINE_WIDTH);
    lv_obj_set_style_bg_color(divider, theme_color(THEME_ROLE_DATA), 0);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);
    lv_obj_set_pos(divider, SIDE_MARGIN, DIVIDER_Y);
}

// The AM/PM pill, the big digits, and under them the phone mark (left) and
// the seconds (right).
static void build_time(lv_obj_t *screen)
{
    // A filled pink pill with the text "cut out" in the background color.
    s_ampm_pill = add_box(screen, AMPM_PILL_WIDTH, AMPM_PILL_HEIGHT);
    lv_obj_set_style_bg_color(s_ampm_pill, theme_color(THEME_ROLE_BRAND), 0);
    lv_obj_set_style_bg_opa(s_ampm_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_ampm_pill, AMPM_PILL_RADIUS, 0);
    lv_obj_set_pos(s_ampm_pill, SIDE_MARGIN, AMPM_PILL_Y);
    s_ampm_label = add_label(s_ampm_pill, "", THEME_FONT_BODY, THEME_ROLE_BG);
    lv_obj_center(s_ampm_label);

    s_time_label = add_label(screen, "", THEME_FONT_HUGE, THEME_ROLE_DATA);
    lv_obj_set_style_transform_scale(s_time_label, TIME_SCALE, 0);
    lv_obj_set_style_transform_pivot_x(s_time_label, lv_pct(50), 0);   // scale around the centre
    lv_obj_set_style_transform_pivot_y(s_time_label, lv_pct(50), 0);
    lv_obj_align(s_time_label, LV_ALIGN_CENTER, 0, TIME_CENTER_Y);

    s_phone_label = add_label(screen, "", THEME_FONT_BODY, THEME_ROLE_DATA);
    lv_obj_set_pos(s_phone_label, SIDE_MARGIN, UNDER_TIME_Y);

    s_seconds_label = add_label(screen, "", THEME_FONT_BODY, THEME_ROLE_BRAND);
    lv_obj_align(s_seconds_label, LV_ALIGN_TOP_RIGHT, -SIDE_MARGIN, UNDER_TIME_Y);
}

// The slanted box at the bottom: battery on the left, unread notifications
// on the right.
static void build_bottom_panel(lv_obj_t *screen)
{
    add_line(screen, PANEL_OUTLINE, sizeof(PANEL_OUTLINE) / sizeof(PANEL_OUTLINE[0]),
             THEME_ROLE_DATA, SIDE_MARGIN, PANEL_TOP_Y);
    add_line(screen, PANEL_DIVIDER, sizeof(PANEL_DIVIDER) / sizeof(PANEL_DIVIDER[0]),
             THEME_ROLE_DATA, SIDE_MARGIN, PANEL_TOP_Y);

    s_battery_caption = add_label(screen, "BATTERY", THEME_FONT_SMALL, THEME_ROLE_BRAND);
    lv_obj_align(s_battery_caption, LV_ALIGN_TOP_MID, -PANEL_HALF_CENTER_X, PANEL_CAPTION_Y);
    s_battery_label = add_label(screen, "", THEME_FONT_HUGE, THEME_ROLE_DATA);
    lv_obj_align(s_battery_label, LV_ALIGN_TOP_MID, -PANEL_HALF_CENTER_X, PANEL_VALUE_Y);

    lv_obj_t *new_caption = add_label(screen, "NEW", THEME_FONT_SMALL, THEME_ROLE_BRAND);
    lv_obj_align(new_caption, LV_ALIGN_TOP_MID, PANEL_HALF_CENTER_X, PANEL_CAPTION_Y);
    s_new_label = add_label(screen, "", THEME_FONT_HUGE, THEME_ROLE_DATA);
    lv_obj_align(s_new_label, LV_ALIGN_TOP_MID, PANEL_HALF_CENTER_X, PANEL_VALUE_Y);
}

static void watchface_open(lv_obj_t *screen)
{
    build_date_row(screen);
    build_time(screen);
    build_bottom_panel(screen);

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

    // And settings (12/24-hour), and the screen going off and on.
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
    s_time_label = NULL;      // the handlers check these before touching the UI
    s_battery_label = NULL;
    s_phone_label = NULL;
    s_new_label = NULL;
    s_month_label = NULL;
    s_day_label = NULL;
    s_weekday_label = NULL;
    s_ampm_pill = NULL;
    s_ampm_label = NULL;
    s_seconds_label = NULL;
    s_battery_caption = NULL;
}

const watch_app_t WATCHFACE_APP = {
    .name     = "Watch face",
    .icon     = LV_SYMBOL_HOME,
    .on_open  = watchface_open,
    .on_close = watchface_close,
};
