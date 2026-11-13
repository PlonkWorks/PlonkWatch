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

    // Build the app's UI onto `screen` (a fresh, full-size screen already in
    // the theme's background, text color and font: see theme.h).
    // Runs with the display lock held, in the LVGL task.
    void (*on_open)(lv_obj_t *screen);

    // Stop everything on_open started: delete lv_timers, unsubscribe events,
    // and forget widget pointers. The screen itself is deleted for you
    // afterwards. Runs with the display lock held. May be NULL if there's
    // nothing to clean up.
    void (*on_close)(void);
} watch_app_t;
