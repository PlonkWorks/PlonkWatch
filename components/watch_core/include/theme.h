// theme: the PlonkLab neon look ("Dialect B"), as code.
//
// This is the ONE place colors live. It implements the PlonkLab UI Style Guide
// (Aaron's house standard for device UIs; reference implementation:
// TentacleMonster's components/theme) for this watch.
//
// The rules:
//   1. Ask for a ROLE, never a color: theme_text_role(label, THEME_ROLE_DATA),
//      never lv_color_hex(0x00E5FF). No color hex appears outside theme.c.
//   2. Style through the SHARED styles below, not local style calls. They're
//      built from the palette in one place, so a future Settings > Colors
//      screen can re-theme every widget live by rebuilding them.
//
// Role cheat-sheet (what each color MEANS):
//
//   THEME_ROLE_BG      screen background: TRUE black         #000000 (guide: #0a0618;
//                      AMOLED pixels off, see theme.c)
//   THEME_ROLE_PANEL   card / row surface                    #150f22
//   THEME_ROLE_FIELD   input and track backgrounds           #1c1428
//   THEME_ROLE_TEXT    default text                          #e8e2f0
//   THEME_ROLE_MUTED   captions, hints, "off"                #8d84a0
//   THEME_ROLE_BRAND   pink: titles, alerts, "new"           #ff2ec4
//   THEME_ROLE_DATA    cyan: live values, focus, selection   #00e5ff
//   THEME_ROLE_ACCENT  purple: secondary accent              #b14dff
//   THEME_ROLE_OK      healthy / connected / confirmed       #37e0a6
//   THEME_ROLE_WARN    caution                               #ffb020
//   THEME_ROLE_ERROR   failure / destructive                 #ff5c5c
//
// Cyan = data, pink = brand + alerts, purple = secondary, green/amber/red = status.
#pragma once

#include "lvgl.h"

typedef enum {
    THEME_ROLE_BG = 0,
    THEME_ROLE_PANEL,
    THEME_ROLE_FIELD,
    THEME_ROLE_TEXT,
    THEME_ROLE_MUTED,
    THEME_ROLE_BRAND,
    THEME_ROLE_DATA,
    THEME_ROLE_ACCENT,
    THEME_ROLE_OK,
    THEME_ROLE_WARN,
    THEME_ROLE_ERROR,
    THEME_ROLE_COUNT,   // not a role: how many there are
} theme_role_t;

// Type scale: the Montserrat sizes built into this firmware. ASCII plus "°",
// "•" and the LV_SYMBOL_* icons only (see components/notifications/display_text.h
// for how phone text copes with that).
typedef enum {
    THEME_FONT_SMALL = 0,   // 16 px: captions, secondary lines
    THEME_FONT_BODY,        // 24 px: default text, titles, buttons
    THEME_FONT_HUGE,        // 48 px: the clock (scaled up further on the watch face)
    THEME_FONT_COUNT,
} theme_font_t;

// Shapes (style guide section 5) and spacing.
#define THEME_RADIUS      14   // tiles, cards, rows
#define THEME_BORDER      2    // neon border width
#define THEME_GLOW        10   // glow shadow width
#define THEME_SPACE_S     8
#define THEME_SPACE_M     16
#define THEME_SPACE_L     24
#define THEME_TOUCH_MIN   64   // anything tappable is at least this tall (~6 mm here)

// Build the shared styles. Call once at boot, before any screen is built.
// (The getters below call it too, so forgetting is harmless.)
void theme_init(void);

// The color of a role, for one-off drawing. For widgets, prefer the styles below.
lv_color_t theme_color(theme_role_t role);

// A font from the type scale.
const lv_font_t *theme_font(theme_font_t font);

// Color a label (or any object's text) by role, through a shared style. Calling
// it again with a different role swaps the color; with the same role it does
// nothing (no redraw), so a refresh timer may call it every time.
void theme_text_role(lv_obj_t *obj, theme_role_t role);

// Set an object's font from the type scale (a font isn't a color, so this is
// a plain local style).
void theme_text_font(lv_obj_t *obj, theme_font_t font);

// --- Shared styles (pointers stay valid forever) ---------------------------

// Full-screen background: near-black, default text color and font.
lv_style_t *theme_style_screen(void);

// Glow tile (style guide section 5): rounded, 2 px neon border in `role`'s
// color, matching glow, translucent fill. For a handful of things on screen
// at once (launcher rows, buttons): a glow is costly to redraw while scrolling.
lv_style_t *theme_style_tile(theme_role_t role);

// Card: a Panel-colored surface with a faint cyan edge and NO glow. For long
// scrolling lists (notifications), where a glow per row would stutter.
lv_style_t *theme_style_card(void);

// A translucent `role`-colored fill, for the pressed state:
//     lv_obj_add_style(row, theme_style_wash(THEME_ROLE_DATA), LV_STATE_PRESSED);
lv_style_t *theme_style_wash(theme_role_t role);

// Give an lv_switch the neon look: a Field-colored track with a faint edge,
// which fills cyan (with a glow) when switched on; a Text-colored knob.
void theme_skin_switch(lv_obj_t *switch_obj);
