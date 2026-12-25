# Adding an App to PlonkWatch

Every feature on the watch is an **app**: one folder in `apps/`, one struct, two
registrations. This guide walks through adding one from scratch. It takes about five
minutes and touches **three files**:

| Step | File | What you add |
|---|---|---|
| 1 | `apps/<your_app>/<your_app>_app.c` (new) | the app itself |
| 2 | `apps/CMakeLists.txt` | one line: your `.c` file |
| 3 | `apps/app_list.c` | two lines: declare it, list it |

Then build and flash. Your app appears in the launcher (swipe left on the watch face).

For the why behind all this, see [architecture.md](architecture.md), section 4.

---

## Step 1: write the app

Copy this template to `apps/hello/hello_app.c` and rename `hello` throughout. It shows
everything an app normally needs: an event subscription, building a UI, a refresh timer,
and cleaning up.

```c
// Hello: a template app. Shows a counter and the battery level.

#include <stdio.h>

#include "theme.h"          // colors and fonts, by role (never hex values)
#include "watch_app.h"      // the app interface (watch_app_t)
#include "watch_events.h"   // the event bus
#include "watch_ui.h"       // the display lock, for event handlers

static lv_obj_t *s_label;                          // widgets you update later
static lv_timer_t *s_timer;                        // things you must stop in on_close
static unsigned s_ticks;

// lv_timer callbacks run in the LVGL task, with the display lock ALREADY held.
static void on_timer(lv_timer_t *timer)
{
    char text[32];
    snprintf(text, sizeof(text), "Hello!\n%u seconds", ++s_ticks);
    lv_label_set_text(s_label, text);
}

// Event handlers run in the EVENT LOOP task, also while the app is closed: take
// the lock, and check the app is open (on_close sets s_label to NULL).
static void on_battery(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const watch_battery_t *battery = data;
    if (!watch_ui_lock()) return;
    if (s_label != NULL) {
        theme_text_role(s_label, battery->percent < 20 ? THEME_ROLE_WARN : THEME_ROLE_TEXT);
    }
    watch_ui_unlock();
}

// Runs once, when the watch starts. The ONLY place to subscribe to events: doing
// it in hello_open or hello_close can freeze the whole screen (rule 3 below).
static void hello_boot(void)
{
    watch_events_subscribe(WATCH_EVENT_BATTERY_CHANGED, on_battery, NULL, NULL);
}

// Build the UI. `screen` is a fresh screen in the theme's background; the lock is held.
static void hello_open(lv_obj_t *screen)
{
    s_ticks = 0;
    s_label = lv_label_create(screen);
    lv_label_set_text(s_label, "Hello!");
    theme_text_font(s_label, THEME_FONT_BODY);
    theme_text_role(s_label, THEME_ROLE_TEXT);
    lv_obj_center(s_label);

    s_timer = lv_timer_create(on_timer, 1000, NULL);
}

// Stop EVERYTHING hello_open started. The screen itself is deleted for you.
static void hello_close(void)
{
    lv_timer_delete(s_timer);
    s_timer = NULL;
    s_label = NULL;          // tells the event handler "we're closed"
}

// The one thing other code sees. The name must be unique across apps.
const watch_app_t HELLO_APP = {
    .name     = "Hello",
    .icon     = LV_SYMBOL_EYE_OPEN,    // any LV_SYMBOL_* glyph
    .on_boot  = hello_boot,            // leave out if you don't need events
    .on_open  = hello_open,
    .on_close = hello_close,
};
```

## Step 2: add the file to the build

In `apps/CMakeLists.txt`, add your file to `SRCS`:

```cmake
    SRCS
        "app_list.c"
        "watchface/watchface_app.c"
        "notifications/notifications_app.c"
        "settings/settings_app.c"
        "system_info/system_info_app.c"
        "hello/hello_app.c"              # <- new
```

If your app uses another component (say `timekeeping`), make sure it's in `REQUIRES` there.

## Step 3: register it

In `apps/app_list.c`, at the two marked places:

```c
extern const watch_app_t HELLO_APP;    // (1) declare your app here
```
```c
const watch_app_t *const WATCH_APPS[] = {
    &NOTIFICATIONS_APP,
    &SETTINGS_APP,
    &SYSTEM_INFO_APP,
    &HELLO_APP,                          // (2) add your app here
};
```

The launcher lists apps in this order. (`WATCH_APP_CONFIG`, just below in the same file, also
names the watch face and the swipe-up app. You won't normally need to touch it.)

## Step 4: build, flash, try it

```bash
idf.py -p /dev/ttyACM0 build flash monitor
```

On the watch: **swipe left** on the watch face to open the launcher, then **tap your app**.
**Swipe right** (or press **PWR**) to go home. The log shows `Opened "Hello"`.

---

## The rules (and why)

These come from [architecture.md](architecture.md) section 4, in app terms:

1. **Talk to the rest of the watch only through events and service APIs.** Never include a
   driver header (`axp2101.h`, `qmi8658.h`, ...) in an app. That's what lets us change
   hardware details, or add iPhone support, without touching apps.
2. **Know which task you're in.** `on_open`, `on_close`, `lv_timer` callbacks and widget
   event callbacks run in the **LVGL task** with the display lock held: just use LVGL.
   **Event-bus handlers** run in the **event loop task**: wrap UI changes in
   `watch_ui_lock()` / `watch_ui_unlock()` and check your widget pointers aren't `NULL`.
3. **Subscribe to events in `on_boot`, and nowhere else.** `on_open` and `on_close` hold the
   display lock, and subscribing or unsubscribing waits for the event handler that is running
   now. If that handler is waiting for the display lock, both wait forever: the screen freezes
   until PWR is held for 6 seconds (#27). So stay subscribed, and let the handler ignore
   events while your app is closed.
4. **Clean up in `on_close`.** Delete every `lv_timer`, and set widget pointers to `NULL`.
   Don't delete the screen: the app manager does that.
5. **Colors and fonts come from the theme, by role.** `theme_text_role(label, THEME_ROLE_DATA)`,
   `theme_text_font(label, THEME_FONT_BODY)`, `theme_style_tile/card/wash()`. Never
   `lv_color_hex()`: `theme.c` is the only file with color values (architecture.md, rule 7).
   Mostly-black screens are cheapest: black AMOLED pixels are switched off.
6. **Readable over clever.** Clear names, and comments that explain *why*.

## What's available to apps

| Header | Gives you |
|---|---|
| `watch_app.h` | `watch_app_t`, the app interface |
| `watch_events.h` | the event list, `watch_events_subscribe()` (only in `on_boot`), `watch_events_last_battery()` |
| `watch_ui.h` | `watch_ui_lock()` / `watch_ui_unlock()` |
| `app_manager.h` | `app_manager_go_home()`, `app_manager_open()`, if your app navigates |
| `timekeeping.h` | the time and timezone (`timekeeping_is_valid()`, `timekeeping_get_timezone()`) |
| `notifications.h` | the phone's notifications: `notifications_get()`, `_count()`, `_dismiss()` |
| `display_text.h` | `display_text_prepare()`: make phone text drawable with our ASCII-only fonts (see the notifications app for the LVGL glyph check) |
| `theme.h` | colors by role, the type scale (`THEME_FONT_SMALL/BODY/HUGE` = Montserrat 16/24/48), shared styles, spacing |
| `settings.h` | your preferences, e.g. `settings_clock_24_hour()`. Changes post `WATCH_EVENT_SETTINGS_CHANGED`. |
| `lvgl.h` | all of LVGL 9 (via `watch_app.h`) |
