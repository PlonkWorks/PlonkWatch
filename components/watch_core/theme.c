#include "theme.h"

#include <stdbool.h>

#include "lvgl_private.h"   // lv_obj_t internals, to see which styles an object already has

// --- The palette ------------------------------------------------------------
//
// PlonkLab UI Style Guide section 1, "Dialect B" (Aaron's locked standard,
// 2026-09-28). The ONLY color literals in the firmware. Order matches theme_role_t.
//
// One watch-specific difference: the background is TRUE black, not the
// guide's #0a0618. On an AMOLED a black pixel is switched off, so it costs no
// power and blends into the bezel (Aaron's call, 2026-11-13).
static const uint32_t PALETTE_RGB[THEME_ROLE_COUNT] = {
    [THEME_ROLE_BG]     = 0x000000,   // style guide: 0x0A0618 (see above)
    [THEME_ROLE_PANEL]  = 0x150F22,
    [THEME_ROLE_FIELD]  = 0x1C1428,
    [THEME_ROLE_TEXT]   = 0xE8E2F0,
    [THEME_ROLE_MUTED]  = 0x8D84A0,
    [THEME_ROLE_BRAND]  = 0xFF2EC4,
    [THEME_ROLE_DATA]   = 0x00E5FF,
    [THEME_ROLE_ACCENT] = 0xB14DFF,
    [THEME_ROLE_OK]     = 0x37E0A6,
    [THEME_ROLE_WARN]   = 0xFFB020,
    [THEME_ROLE_ERROR]  = 0xFF5C5C,
};

// Opacities (same values as TentacleMonster, the reference implementation).
#define TILE_FILL_OPA     180   // translucent tile fill over the background
#define CARD_EDGE_OPA     90    // faint neon edge on cards (~35%)
#define PRESSED_WASH_OPA  90    // ~35% role-colored fill while pressed

static const lv_font_t *const FONTS[THEME_FONT_COUNT] = {
    [THEME_FONT_SMALL] = &lv_font_montserrat_16,
    [THEME_FONT_BODY]  = &lv_font_montserrat_24,
    [THEME_FONT_HUGE]  = &lv_font_montserrat_48,
};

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

    lv_style_init(&s_screen);
    lv_style_set_bg_color(&s_screen, role_color(THEME_ROLE_BG));
    lv_style_set_bg_opa(&s_screen, LV_OPA_COVER);
    lv_style_set_text_color(&s_screen, role_color(THEME_ROLE_TEXT));
    lv_style_set_text_font(&s_screen, FONTS[THEME_FONT_BODY]);

    // Cards: no glow. A glow on every row of a long list is expensive to
    // redraw while scrolling (TentacleMonster found the same), and visually loud.
    lv_style_init(&s_card);
    lv_style_set_radius(&s_card, THEME_RADIUS);
    lv_style_set_bg_color(&s_card, role_color(THEME_ROLE_PANEL));
    lv_style_set_bg_opa(&s_card, LV_OPA_COVER);
    lv_style_set_border_width(&s_card, THEME_BORDER);
    lv_style_set_border_color(&s_card, role_color(THEME_ROLE_DATA));
    lv_style_set_border_opa(&s_card, CARD_EDGE_OPA);
    lv_style_set_shadow_width(&s_card, 0);

    // Switch: dark track with a faint edge; fills cyan and glows when on.
    lv_style_init(&s_switch_track);
    lv_style_set_bg_color(&s_switch_track, role_color(THEME_ROLE_FIELD));
    lv_style_set_bg_opa(&s_switch_track, LV_OPA_COVER);
    lv_style_set_border_width(&s_switch_track, THEME_BORDER);
    lv_style_set_border_color(&s_switch_track, role_color(THEME_ROLE_MUTED));
    lv_style_set_border_opa(&s_switch_track, CARD_EDGE_OPA);

    lv_style_init(&s_switch_on);
    lv_style_set_bg_color(&s_switch_on, role_color(THEME_ROLE_DATA));
    lv_style_set_bg_opa(&s_switch_on, LV_OPA_COVER);
    lv_style_set_shadow_width(&s_switch_on, THEME_GLOW);
    lv_style_set_shadow_color(&s_switch_on, role_color(THEME_ROLE_DATA));
    lv_style_set_shadow_opa(&s_switch_on, LV_OPA_50);

    lv_style_init(&s_switch_knob);
    lv_style_set_bg_color(&s_switch_knob, role_color(THEME_ROLE_TEXT));
    lv_style_set_bg_opa(&s_switch_knob, LV_OPA_COVER);

    for (int role = 0; role < THEME_ROLE_COUNT; role++) {
        const lv_color_t color = role_color((theme_role_t)role);

        // Glow tile (style guide section 5): radius 14, 2 px border, glow 10 at 50%.
        lv_style_init(&s_tile[role]);
        lv_style_set_radius(&s_tile[role], THEME_RADIUS);
        lv_style_set_border_width(&s_tile[role], THEME_BORDER);
        lv_style_set_border_color(&s_tile[role], color);
        lv_style_set_border_opa(&s_tile[role], LV_OPA_COVER);
        lv_style_set_shadow_width(&s_tile[role], THEME_GLOW);
        lv_style_set_shadow_spread(&s_tile[role], 0);
        lv_style_set_shadow_offset_x(&s_tile[role], 0);
        lv_style_set_shadow_offset_y(&s_tile[role], 0);
        lv_style_set_shadow_color(&s_tile[role], color);
        lv_style_set_shadow_opa(&s_tile[role], LV_OPA_50);
        lv_style_set_bg_color(&s_tile[role], role_color(THEME_ROLE_BG));
        lv_style_set_bg_opa(&s_tile[role], TILE_FILL_OPA);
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
    return (font >= 0 && font < THEME_FONT_COUNT) ? FONTS[font] : FONTS[THEME_FONT_BODY];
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
    return &s_tile[valid_role(role, THEME_ROLE_BRAND)];
}

lv_style_t *theme_style_card(void)
{
    theme_init();
    return &s_card;
}

lv_style_t *theme_style_wash(theme_role_t role)
{
    theme_init();
    return &s_wash[valid_role(role, THEME_ROLE_DATA)];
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
