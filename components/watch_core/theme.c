#include "theme.h"

#include <stdbool.h>

#include "face_engine.h"    // the TrueType fonts (face_fonts_*)
#include "lvgl_private.h"   // lv_obj_t internals, to see which styles an object already has

// --- The palette ------------------------------------------------------------
//
// The PlonkWorks design system's "Shop" (dark) theme. The ONLY color literals
// in the firmware besides face files. Order matches theme_role_t.
//
// One watch-specific difference: the background is TRUE black, not the
// system's ground #17140f. On an AMOLED a black pixel is switched off, so it
// costs no power and blends into the bezel (Aaron's call, 2026-11-13).
static const uint32_t PALETTE_RGB[THEME_ROLE_COUNT] = {
    [THEME_ROLE_BG]       = 0x000000,   // design system: 0x17140F (see above)
    [THEME_ROLE_PANEL]    = 0x1F1B15,   // surface
    [THEME_ROLE_FIELD]    = 0x29241D,   // raised
    [THEME_ROLE_TEXT]     = 0xF3E9D2,   // ink
    [THEME_ROLE_MUTED]    = 0xB2A690,   // ink-muted
    [THEME_ROLE_BRAND]    = 0xFF8A4B,   // copper
    [THEME_ROLE_DATA]     = 0x4FD3C8,   // trace
    [THEME_ROLE_ACCENT]   = 0xF2B43A,   // mustard
    [THEME_ROLE_OK]       = 0x4FD3C8,   // trace (success is an alias of it)
    [THEME_ROLE_WARN]     = 0xF0B444,   // warn
    [THEME_ROLE_ERROR]    = 0xFF8B7E,   // danger
    [THEME_ROLE_RULE]     = 0x7B715F,   // border-strong
    [THEME_ROLE_HAIRLINE] = 0x3D372D,   // border
};

#define PRESSED_WASH_OPA  90    // ~35% role-colored fill while pressed

// The type scale: a font family (as registered with the face engine's fonts)
// and a pixel size. The icons (LV_SYMBOL_*) are not in Jost or Plex, so each
// font falls back to the built-in Montserrat of about its size for those.
typedef struct {
    const char *family;
    int32_t size;
    const lv_font_t *icons;
} font_spec_t;

static const font_spec_t FONT_SPECS[THEME_FONT_COUNT] = {
    [THEME_FONT_SMALL] = {"label",   18, &lv_font_montserrat_16},
    [THEME_FONT_BODY]  = {"label",   24, &lv_font_montserrat_24},
    [THEME_FONT_HUGE]  = {"display", 48, &lv_font_montserrat_48},
    [THEME_FONT_VALUE] = {"mono",    22, &lv_font_montserrat_24},
};

static const lv_font_t *s_fonts[THEME_FONT_COUNT];

// --- Shared styles ------------------------------------------------------------

static bool s_built = false;
static lv_style_t s_screen;
static lv_style_t s_card;
static lv_style_t s_tile[THEME_ROLE_COUNT];
static lv_style_t s_wash[THEME_ROLE_COUNT];
static lv_style_t s_text_role[THEME_ROLE_COUNT];
static lv_style_t s_switch_track;
static lv_style_t s_switch_on;
static lv_style_t s_switch_knob;

static lv_color_t role_color(theme_role_t role)
{
    return lv_color_hex(PALETTE_RGB[role]);
}

// Out-of-range roles fall back to something visible rather than crashing.
static theme_role_t valid_role(theme_role_t role, theme_role_t fallback)
{
    return (role >= 0 && role < THEME_ROLE_COUNT) ? role : fallback;
}

void theme_init(void)
{
    if (s_built) {
        return;
    }
    s_built = true;

    // Fonts first: the screen style needs the body font.
    theme_fonts_register();
    for (int font = 0; font < THEME_FONT_COUNT; font++) {
        lv_font_t *created = face_fonts_create(FONT_SPECS[font].family, FONT_SPECS[font].size);
        if (created != NULL) {
            created->fallback = FONT_SPECS[font].icons;
            s_fonts[font] = created;
        } else {
            s_fonts[font] = FONT_SPECS[font].icons;   // no TrueType data: still readable
        }
    }

    lv_style_init(&s_screen);
    lv_style_set_bg_color(&s_screen, role_color(THEME_ROLE_BG));
    lv_style_set_bg_opa(&s_screen, LV_OPA_COVER);
    lv_style_set_text_color(&s_screen, role_color(THEME_ROLE_TEXT));
    lv_style_set_text_font(&s_screen, s_fonts[THEME_FONT_BODY]);

    // Cards: flat, square, a hairline edge. No shadow anywhere in this look:
    // depth comes from overlap, and flat rows also scroll fastest.
    lv_style_init(&s_card);
    lv_style_set_radius(&s_card, THEME_RADIUS);
    lv_style_set_bg_color(&s_card, role_color(THEME_ROLE_PANEL));
    lv_style_set_bg_opa(&s_card, LV_OPA_COVER);
    lv_style_set_border_width(&s_card, THEME_HAIRLINE);
    lv_style_set_border_color(&s_card, role_color(THEME_ROLE_HAIRLINE));
    lv_style_set_border_opa(&s_card, LV_OPA_COVER);
    lv_style_set_shadow_width(&s_card, 0);

    // Switch: a squared dark track with a rule edge; fills copper when on.
    lv_style_init(&s_switch_track);
    lv_style_set_radius(&s_switch_track, THEME_RADIUS_CONTROL);
    lv_style_set_bg_color(&s_switch_track, role_color(THEME_ROLE_FIELD));
    lv_style_set_bg_opa(&s_switch_track, LV_OPA_COVER);
    lv_style_set_border_width(&s_switch_track, THEME_BORDER);
    lv_style_set_border_color(&s_switch_track, role_color(THEME_ROLE_RULE));
    lv_style_set_border_opa(&s_switch_track, LV_OPA_COVER);

    lv_style_init(&s_switch_on);
    lv_style_set_radius(&s_switch_on, THEME_RADIUS_CONTROL);
    lv_style_set_bg_color(&s_switch_on, role_color(THEME_ROLE_BRAND));
    lv_style_set_bg_opa(&s_switch_on, LV_OPA_COVER);
    lv_style_set_shadow_width(&s_switch_on, 0);

    lv_style_init(&s_switch_knob);
    lv_style_set_radius(&s_switch_knob, THEME_RADIUS_CONTROL);
    lv_style_set_bg_color(&s_switch_knob, role_color(THEME_ROLE_TEXT));
    lv_style_set_bg_opa(&s_switch_knob, LV_OPA_COVER);

    for (int role = 0; role < THEME_ROLE_COUNT; role++) {
        const lv_color_t color = role_color((theme_role_t)role);

        // Frame: square, a 2 px rule in the role's color, a flat Panel fill.
        lv_style_init(&s_tile[role]);
        lv_style_set_radius(&s_tile[role], THEME_RADIUS_CONTROL);
        lv_style_set_border_width(&s_tile[role], THEME_BORDER);
        lv_style_set_border_color(&s_tile[role], color);
        lv_style_set_border_opa(&s_tile[role], LV_OPA_COVER);
        // All four sides: LVGL's own list rows come with a bottom edge only.
        lv_style_set_border_side(&s_tile[role], LV_BORDER_SIDE_FULL);
        lv_style_set_shadow_width(&s_tile[role], 0);
        lv_style_set_bg_color(&s_tile[role], role_color(THEME_ROLE_PANEL));
        lv_style_set_bg_opa(&s_tile[role], LV_OPA_COVER);
        lv_style_set_text_color(&s_tile[role], role_color(THEME_ROLE_TEXT));

        lv_style_init(&s_wash[role]);
        lv_style_set_bg_color(&s_wash[role], color);
        lv_style_set_bg_opa(&s_wash[role], PRESSED_WASH_OPA);

        lv_style_init(&s_text_role[role]);
        lv_style_set_text_color(&s_text_role[role], color);
    }
}

lv_color_t theme_color(theme_role_t role)
{
    return role_color(valid_role(role, THEME_ROLE_TEXT));
}

const lv_font_t *theme_font(theme_font_t font)
{
    theme_init();
    return s_fonts[(font >= 0 && font < THEME_FONT_COUNT) ? font : THEME_FONT_BODY];
}

// Does `obj` already have this shared style (in its default state)?
static bool has_style(const lv_obj_t *obj, const lv_style_t *style)
{
    for (uint32_t i = 0; i < obj->style_cnt; i++) {
        if (obj->styles[i].style == style && obj->styles[i].selector == 0) {
            return true;
        }
    }
    return false;
}

void theme_text_role(lv_obj_t *obj, theme_role_t role)
{
    if (obj == NULL) {
        return;
    }
    theme_init();
    role = valid_role(role, THEME_ROLE_TEXT);
    if (has_style(obj, &s_text_role[role])) {
        return;   // already that color: don't make LVGL redraw it
    }
    for (int other = 0; other < THEME_ROLE_COUNT; other++) {
        lv_obj_remove_style(obj, &s_text_role[other], 0);
    }
    lv_obj_add_style(obj, &s_text_role[role], 0);
}

void theme_text_font(lv_obj_t *obj, theme_font_t font)
{
    if (obj != NULL) {
        lv_obj_set_style_text_font(obj, theme_font(font), 0);
    }
}

lv_style_t *theme_style_screen(void)
{
    theme_init();
    return &s_screen;
}

lv_style_t *theme_style_tile(theme_role_t role)
{
    theme_init();
    return &s_tile[valid_role(role, THEME_ROLE_RULE)];
}

lv_style_t *theme_style_card(void)
{
    theme_init();
    return &s_card;
}

lv_style_t *theme_style_wash(theme_role_t role)
{
    theme_init();
    return &s_wash[valid_role(role, THEME_ROLE_BRAND)];
}

void theme_skin_switch(lv_obj_t *switch_obj)
{
    if (switch_obj == NULL) {
        return;
    }
    theme_init();
    lv_obj_add_style(switch_obj, &s_switch_track, LV_PART_MAIN);
    lv_obj_add_style(switch_obj, &s_switch_on, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_style(switch_obj, &s_switch_knob, LV_PART_KNOB);
}
