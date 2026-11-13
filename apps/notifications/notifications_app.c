// Notifications: what the phone sent, newest first. Tap one to read it all,
// then Dismiss it (which dismisses it on the phone too) or go Back.
//
// Open it by swiping UP on the watch face, or from the launcher. Opening the
// list counts as "seen": the watch face's "new" count goes back to zero.
//
// Two views on one screen:
//   list   - one row per notification: app + time, title, start of the body
//   detail - one notification in full, scrollable, with Back and Dismiss.
//            Swiping right here goes back to the list (not home).

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "display_text.h"
#include "notifications.h"
#include "theme.h"
#include "watch_app.h"
#include "watch_events.h"
#include "watch_ui.h"

// Look: PlonkLab neon (theme.h). Rows are theme "cards" (no glow: a list of
// up to 20 glowing rows would stutter while scrolling); the two buttons are
// glow tiles. Colors by role:
//   app + time  cyan (data), or pink while the notification is new
//   title       text            body preview  muted
//   Back        cyan tile       Dismiss       red tile (destructive)
#define SIDE_MARGIN       THEME_SPACE_L
#define HEADER_TOP        THEME_SPACE_L
#define LIST_TOP          72
#define ROW_GAP           12
#define ROW_PADDING       THEME_SPACE_M
#define BUTTON_HEIGHT     THEME_TOUCH_MIN
#define EMPTY_TEXT_TOP    120   // "No notifications" sits roughly mid-screen

// List rows show just the start of the body (it's cut to one line anyway).
#define PREVIEW_SIZE      160

static lv_obj_t *s_screen;
static lv_obj_t *s_list;       // the list view; NULL once the app is closed
static lv_obj_t *s_detail;     // the detail view; NULL unless it's showing
static int32_t s_detail_id;    // which notification the detail view shows
static esp_event_handler_instance_t s_added_subscription;
static esp_event_handler_instance_t s_removed_subscription;

// Scratch space. Only touched with the display lock held, so one user at a time.
static notification_t s_notification;
static char s_app_text[NOTIFICATION_APP_SIZE];
static char s_title_text[NOTIFICATION_TITLE_SIZE];
static char s_body_text[NOTIFICATION_BODY_SIZE];

static void build_list(void);

// ---------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------

// For display_text_prepare(): can this LVGL font really draw the character?
// (With placeholders on, LVGL "finds" every character, so check the flag.)
static bool font_has_glyph(uint32_t codepoint, void *font)
{
    lv_font_glyph_dsc_t glyph;
    return lv_font_get_glyph_dsc(font, &glyph, codepoint, 0) && !glyph.is_placeholder;
}

static void prepare(char *dest, size_t size, const char *source, display_text_layout_t layout, theme_font_t font)
{
    display_text_prepare(dest, size, source, layout, font_has_glyph, (void *)theme_font(font));
}

// When it arrived: "14:05" today, "Thu 14:05" on another day, "" if unknown.
static void format_received(int64_t received, char *text, size_t size)
{
    text[0] = '\0';
    if (received == 0) {
        return;
    }
    const time_t then = (time_t)received;
    const time_t now = time(NULL);
    struct tm then_local, now_local;
    localtime_r(&then, &then_local);
    localtime_r(&now, &now_local);

    const bool today = then_local.tm_year == now_local.tm_year && then_local.tm_yday == now_local.tm_yday;
    strftime(text, size, today ? "%H:%M" : "%a %H:%M", &then_local);
}

// A label in the given font and color role, as wide as its parent.
static lv_obj_t *add_label(lv_obj_t *parent, const char *text, theme_font_t font, theme_role_t role)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_width(label, lv_pct(100));
    theme_text_font(label, font);
    theme_text_role(label, role);
    return label;
}

// The same, but exactly one line tall, ending in "..." if it's too long.
static lv_obj_t *add_one_line_label(lv_obj_t *parent, const char *text, theme_font_t font, theme_role_t role)
{
    lv_obj_t *label = add_label(parent, text, font, role);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(label, lv_font_get_line_height(theme_font(font)));
    return label;
}

// "Signal  14:05", with a dot in front if it's new.
static void format_row_header(const notification_t *notification, char *text, size_t size)
{
    char when[16];
    format_received(notification->received, when, sizeof(when));
    prepare(s_app_text, sizeof(s_app_text), notification->app, DISPLAY_TEXT_ONE_LINE, THEME_FONT_SMALL);
    snprintf(text, size, "%s%s  %s", notification->unread ? LV_SYMBOL_BULLET " " : "",
             s_app_text[0] != '\0' ? s_app_text : "Phone", when);
}

// ---------------------------------------------------------------------------
// Detail view
// ---------------------------------------------------------------------------

static void close_detail(void)
{
    if (s_detail == NULL) {
        return;
    }
    // Async: we're usually inside one of the detail view's own callbacks.
    lv_obj_delete_async(s_detail);
    s_detail = NULL;
    lv_obj_remove_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    build_list();
}

static void on_back_clicked(lv_event_t *event)
{
    close_detail();
}

static void on_dismiss_clicked(lv_event_t *event)
{
    notifications_dismiss(s_detail_id);   // also tells the phone (phone_link)
    close_detail();
}

// Swipe right in the detail view = back to the list (not all the way home).
static void on_detail_gesture(lv_event_t *event)
{
    if (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_RIGHT) {
        close_detail();
    }
}

// A glow-tile button whose border, glow and pressed fill are `role`'s color.
static lv_obj_t *add_button(lv_obj_t *parent, const char *text, theme_role_t role, lv_event_cb_t on_click)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_height(button, BUTTON_HEIGHT);
    lv_obj_set_flex_grow(button, 1);
    lv_obj_add_style(button, theme_style_tile(role), 0);
    lv_obj_add_style(button, theme_style_wash(role), LV_STATE_PRESSED);
    lv_obj_add_event_cb(button, on_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    theme_text_font(label, THEME_FONT_BODY);
    theme_text_role(label, THEME_ROLE_TEXT);
    lv_obj_center(label);
    return button;
}

// Find the notification with this ID and copy it into s_notification.
static bool fetch_by_id(int32_t id)
{
    for (size_t i = 0; notifications_get(i, &s_notification); i++) {
        if (s_notification.id == id) {
            return true;
        }
    }
    return false;
}

static void show_detail(int32_t id)
{
    if (!fetch_by_id(id)) {
        return;   // it went away (dismissed on the phone) since the list was drawn
    }
    s_detail_id = id;

    // A full-screen, vertically scrolling page on top of the list, in the
    // screen's own background so the list doesn't show through.
    s_detail = lv_obj_create(s_screen);
    lv_obj_set_size(s_detail, lv_pct(100), lv_pct(100));
    lv_obj_add_style(s_detail, theme_style_screen(), 0);
    lv_obj_set_style_border_width(s_detail, 0, 0);
    lv_obj_set_style_radius(s_detail, 0, 0);
    lv_obj_set_style_pad_hor(s_detail, SIDE_MARGIN, 0);
    lv_obj_set_style_pad_ver(s_detail, HEADER_TOP, 0);
    lv_obj_set_style_pad_row(s_detail, ROW_GAP, 0);
    lv_obj_set_flex_flow(s_detail, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_detail, LV_DIR_VER);
    // Keep swipes here: right means "back to the list", not "home".
    lv_obj_remove_flag(s_detail, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_detail, on_detail_gesture, LV_EVENT_GESTURE, NULL);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);

    char header[NOTIFICATION_APP_SIZE + 32];
    format_row_header(&s_notification, header, sizeof(header));
    add_label(s_detail, header, THEME_FONT_SMALL, THEME_ROLE_DATA);

    prepare(s_title_text, sizeof(s_title_text), s_notification.title, DISPLAY_TEXT_KEEP_LINES, THEME_FONT_BODY);
    if (s_title_text[0] != '\0') {
        add_label(s_detail, s_title_text, THEME_FONT_BODY, THEME_ROLE_BRAND);   // the title, as a title
    }
    prepare(s_body_text, sizeof(s_body_text), s_notification.body, DISPLAY_TEXT_KEEP_LINES, THEME_FONT_BODY);
    if (s_body_text[0] != '\0') {
        add_label(s_detail, s_body_text, THEME_FONT_BODY, THEME_ROLE_TEXT);
    }

    // Back and Dismiss, side by side, after the text.
    lv_obj_t *buttons = lv_obj_create(s_detail);
    lv_obj_set_size(buttons, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(buttons, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(buttons, 0, 0);
    lv_obj_set_style_pad_all(buttons, 0, 0);
    lv_obj_set_style_pad_top(buttons, ROW_GAP, 0);
    lv_obj_set_style_pad_column(buttons, ROW_GAP, 0);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(buttons, LV_OBJ_FLAG_SCROLLABLE);
    add_button(buttons, LV_SYMBOL_LEFT " Back", THEME_ROLE_DATA, on_back_clicked);
    add_button(buttons, LV_SYMBOL_TRASH " Dismiss", THEME_ROLE_ERROR, on_dismiss_clicked);
}

// ---------------------------------------------------------------------------
// List view
// ---------------------------------------------------------------------------

static void on_row_clicked(lv_event_t *event)
{
    show_detail((int32_t)(intptr_t)lv_event_get_user_data(event));
}

static void add_row(const notification_t *notification)
{
    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_add_style(row, theme_style_card(), 0);
    lv_obj_add_style(row, theme_style_wash(THEME_ROLE_DATA), LV_STATE_PRESSED);
    lv_obj_set_style_pad_all(row, ROW_PADDING, 0);
    lv_obj_set_style_pad_row(row, 4, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    // The ID (not the index) identifies it: the list can change under us.
    lv_obj_add_event_cb(row, on_row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)notification->id);

    char header[NOTIFICATION_APP_SIZE + 32];
    format_row_header(notification, header, sizeof(header));
    add_label(row, header, THEME_FONT_SMALL, notification->unread ? THEME_ROLE_BRAND : THEME_ROLE_DATA);

    prepare(s_title_text, sizeof(s_title_text), notification->title, DISPLAY_TEXT_ONE_LINE, THEME_FONT_BODY);
    add_one_line_label(row, s_title_text, THEME_FONT_BODY, THEME_ROLE_TEXT);

    char preview[PREVIEW_SIZE];
    prepare(preview, sizeof(preview), notification->body, DISPLAY_TEXT_ONE_LINE, THEME_FONT_SMALL);
    if (preview[0] != '\0') {
        add_one_line_label(row, preview, THEME_FONT_SMALL, THEME_ROLE_MUTED);
    }
}

// (Re)draw the list from the notifications service. Lock held.
static void build_list(void)
{
    lv_obj_clean(s_list);

    size_t shown = 0;
    while (notifications_get(shown, &s_notification)) {
        add_row(&s_notification);
        shown++;
    }

    if (shown == 0) {
        lv_obj_t *empty = add_label(s_list, "No notifications", THEME_FONT_BODY, THEME_ROLE_MUTED);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_pad_top(empty, EMPTY_TEXT_TOP, 0);
    }

    // You're looking at them now: they're not "new" any more. (The rows above
    // were drawn first, so this visit still shows which ones were new.)
    notifications_mark_all_read();
}

// ---------------------------------------------------------------------------
// Events (run in the event loop task: take the lock, check we're still open)
// ---------------------------------------------------------------------------

static void on_notifications_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!watch_ui_lock()) {
        return;
    }
    // Only redraw the list while it's showing; closing the detail view
    // redraws it anyway.
    if (s_list != NULL && s_detail == NULL) {
        build_list();
    }
    watch_ui_unlock();
}

// ---------------------------------------------------------------------------
// App lifecycle
// ---------------------------------------------------------------------------

static void notifications_open(lv_obj_t *screen)
{
    s_screen = screen;
    s_detail = NULL;

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "Notifications");
    theme_text_font(title, THEME_FONT_BODY);
    theme_text_role(title, THEME_ROLE_BRAND);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, HEADER_TOP);

    // A transparent, vertically scrolling column of rows (like the launcher).
    s_list = lv_obj_create(screen);
    lv_obj_set_size(s_list, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_list, 0, 0);
    lv_obj_set_style_pad_top(s_list, LIST_TOP, 0);
    lv_obj_set_style_pad_bottom(s_list, SIDE_MARGIN, 0);
    lv_obj_set_style_pad_hor(s_list, SIDE_MARGIN, 0);
    lv_obj_set_style_pad_row(s_list, ROW_GAP, 0);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);

    build_list();

    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_ADDED, on_notifications_changed, NULL, &s_added_subscription);
    watch_events_subscribe(WATCH_EVENT_NOTIFICATION_REMOVED, on_notifications_changed, NULL, &s_removed_subscription);
}

static void notifications_close(void)
{
    watch_events_unsubscribe(WATCH_EVENT_NOTIFICATION_ADDED, s_added_subscription);
    watch_events_unsubscribe(WATCH_EVENT_NOTIFICATION_REMOVED, s_removed_subscription);
    s_screen = NULL;     // the handler checks s_list before touching the UI
    s_list = NULL;
    s_detail = NULL;
}

const watch_app_t NOTIFICATIONS_APP = {
    .name     = "Notifications",
    .icon     = LV_SYMBOL_BELL,
    .on_open  = notifications_open,
    .on_close = notifications_close,
};
