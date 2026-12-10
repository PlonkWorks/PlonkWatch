// theme: the PlonkWorks look, as code.
//
// This is the ONE place the UI's colors, fonts and shapes live. It follows the
// PlonkWorks design system (Aaron, 2026-12-09: the watch moved from the
// PlonkLab neon look to PlonkWorks): midcentury modern, flat color, square
// ruled frames, no shadows or glows. It uses the system's dark "Shop" theme.
//
// The rules:
//   1. Ask for a ROLE, never a color: theme_text_role(label, THEME_ROLE_DATA),
//      never lv_color_hex(0x4FD3C8). No color hex appears outside theme.c.
//      (Watch faces are the exception: a face file carries its own palette.)
//   2. Style through the SHARED styles below, not local style calls. They're
//      built from the palette in one place, so the look changes in one place.
//
// Role cheat-sheet (what each color MEANS), with the design system's token:
//
//   THEME_ROLE_BG        screen background: TRUE black         #000000 (system: ground
//                        #17140f; AMOLED pixels off, see theme.c)
//   THEME_ROLE_PANEL     card / row surface (surface)          #1f1b15
//   THEME_ROLE_FIELD     input and track backgrounds (raised)  #29241d
//   THEME_ROLE_TEXT      default text (ink)                    #f3e9d2
//   THEME_ROLE_MUTED     captions, hints, "off" (ink-muted)    #b2a690
//   THEME_ROLE_BRAND     copper: titles, actions, "new", on    #ff8a4b
//   THEME_ROLE_DATA      turquoise: live values (trace)        #4fd3c8
//   THEME_ROLE_ACCENT    mustard: a SHAPE fill, never text     #f2b43a
//   THEME_ROLE_OK        healthy / connected (trace)           #4fd3c8
//   THEME_ROLE_WARN      caution                               #f0b444
//   THEME_ROLE_ERROR     failure / destructive (danger)        #ff8b7e
//   THEME_ROLE_RULE      frame edges and rules (border-strong) #7b715f
//   THEME_ROLE_HAIRLINE  dividers inside things (border)       #3d372d
//
// Copper = brand and action, turquoise = live values and "all good", mustard =
// shapes only, amber/red = status, and always next to a word.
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
    THEME_ROLE_RULE,
    THEME_ROLE_HAIRLINE,
    THEME_ROLE_COUNT,   // not a role: how many there are
} theme_role_t;

// Type scale. Jost (the design system's display face) for words, IBM Plex
// Mono for values you would read off a datasheet: a time, a percentage, a
// version. Both are drawn from TrueType files (face_engine's fonts), and the
// LV_SYMBOL_* icons still work in every one of them.
typedef enum {
    THEME_FONT_SMALL = 0,   // Jost Semibold 18: captions, secondary lines
    THEME_FONT_BODY,        // Jost Semibold 24: default text, titles, buttons
    THEME_FONT_HUGE,        // Jost Bold 48: the one big thing on a screen
    THEME_FONT_VALUE,       // IBM Plex Mono 22: values
    THEME_FONT_COUNT,
} theme_font_t;

// Shapes and spacing. Containers are square: in this design system roundness
// lives in shapes (a disc, a quarter-round), never in boxes.
#define THEME_RADIUS          0    // cards, rows, frames
#define THEME_RADIUS_CONTROL  2    // buttons and switches: a hair off square
#define THEME_BORDER          2    // frame rule width
#define THEME_HAIRLINE        1    // card edge width
#define THEME_SPACE_S     8
#define THEME_SPACE_M     16
#define THEME_SPACE_L     24
#define THEME_TOUCH_MIN   64   // anything tappable is at least this tall (~6 mm here)

// Build the shared styles and fonts. Call once at boot, before any screen is
// built. (The getters below call it too, so forgetting is harmless.)
void theme_init(void);

// Give the font engine the TrueType files (theme_fonts.c: they are built into
// the firmware). theme_init() calls it. tools/face_preview has its own, which
// reads the same files from assets/fonts/.
void theme_fonts_register(void);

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

// Full-screen background: black, default text color and font.
lv_style_t *theme_style_screen(void);

// Frame: square, a 2 px rule in `role`'s color on a Panel fill. For the few
// things you tap (launcher rows, buttons). THEME_ROLE_RULE is the plain frame;
// a status role (ERROR for "Dismiss") colors the rule.
lv_style_t *theme_style_tile(theme_role_t role);

// Card: a Panel-colored surface with a hairline edge, for rows in a list.
lv_style_t *theme_style_card(void);

// A translucent `role`-colored fill, for the pressed state:
//     lv_obj_add_style(row, theme_style_wash(THEME_ROLE_DATA), LV_STATE_PRESSED);
lv_style_t *theme_style_wash(theme_role_t role);

// Give an lv_switch the PlonkWorks look: a squared Field-colored track with a
// rule edge, which fills copper when switched on; a squared ink knob.
void theme_skin_switch(lv_obj_t *switch_obj);
