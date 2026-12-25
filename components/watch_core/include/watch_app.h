// The one interface every app implements (architecture.md, rule 2).
// See docs/adding-an-app.md for a step-by-step guide and a template.
#pragma once

#include "lvgl.h"

typedef struct {
    // Shown in the launcher.
    const char *name;

    // Launcher icon: an LVGL symbol glyph, e.g. LV_SYMBOL_SETTINGS (they're
    // built into the Montserrat fonts). Image icons can come later.
    const char *icon;

    // Called once, at boot, before any app opens. This is the ONLY place to
    // subscribe to events: the subscriptions then stay for good, and a handler
    // ignores events while its app is closed. Runs WITHOUT the display lock,
    // so don't touch LVGL here. May be NULL.
    //
    // Why not in on_open / on_close: those hold the display lock, and
    // subscribing waits for the event handler that is running now. If that
    // handler is waiting for the display lock, both wait forever and the whole
    // screen freezes (#27).
    void (*on_boot)(void);

    // Build the app's UI onto `screen` (a fresh, full-size screen already in
    // the theme's background, text color and font: see theme.h).
    // Runs with the display lock held, in the LVGL task.
    void (*on_open)(lv_obj_t *screen);

    // Stop everything on_open started: delete lv_timers, and forget widget
    // pointers (set them to NULL: event handlers check them to see whether the
    // app is open). The screen itself is deleted for you afterwards. Runs with
    // the display lock held. May be NULL if there's nothing to clean up.
    void (*on_close)(void);
} watch_app_t;
