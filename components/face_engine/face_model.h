// The face as the engine holds it in memory, after face_file.c has read the
// JSON. Private to the engine.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "face_engine.h"

// Limits. A face file that goes past one is refused with a message that says
// so, instead of being cut short silently.
#define FACE_MAX_ELEMENTS      64
#define FACE_MAX_COLORS        16
#define FACE_MAX_STATES        4     // per element
#define FACE_MAX_LINE_POINTS   8
#define FACE_NAME_LENGTH       32
#define FACE_TEXT_LENGTH       64    // a text element's template, e.g. "{hour}:{minute}"

typedef enum {
    FACE_ELEMENT_TEXT,
    FACE_ELEMENT_RECT,
    FACE_ELEMENT_CIRCLE,
    FACE_ELEMENT_LINE,
    FACE_ELEMENT_STRIPES,
    FACE_ELEMENT_ARC,       // a ring that fills with a value (battery, seconds...)
    FACE_ELEMENT_HAND,      // a clock hand
    FACE_ELEMENT_GROUP,     // a box that clips the elements inside it
} face_element_type_t;

// Which point of an element its x/y names.
typedef enum {
    FACE_ANCHOR_TOP_LEFT,
    FACE_ANCHOR_TOP,
    FACE_ANCHOR_TOP_RIGHT,
    FACE_ANCHOR_LEFT,
    FACE_ANCHOR_CENTER,
    FACE_ANCHOR_RIGHT,
    FACE_ANCHOR_BOTTOM_LEFT,
    FACE_ANCHOR_BOTTOM,
    FACE_ANCHOR_BOTTOM_RIGHT,
} face_anchor_t;

// A yes/no fact about the watch that an element can depend on.
typedef enum {
    FACE_CONDITION_ALWAYS,
    FACE_CONDITION_CLOCK_12_HOUR,
    FACE_CONDITION_CLOCK_SET,
    FACE_CONDITION_PHONE_CONNECTED,
    FACE_CONDITION_CHARGING,
    FACE_CONDITION_UNREAD,            // at least one unread notification
    FACE_CONDITION_BATTERY_LOW,       // under 20 % and not charging
    FACE_CONDITION_BATTERY_CRITICAL,  // under 10 % and not charging
} face_condition_kind_t;

typedef struct {
    face_condition_kind_t kind;
    bool negated;                     // "!charging"
} face_condition_t;

// A number between 0 and 1 that a gauge or a hand follows.
typedef enum {
    FACE_SOURCE_BATTERY,
    FACE_SOURCE_SECOND,
    FACE_SOURCE_MINUTE,
    FACE_SOURCE_HOUR,       // 12-hour dial; moves with the minutes too
} face_source_t;

// "While this is true, look like this instead." The first state whose
// condition holds wins.
typedef struct {
    face_condition_t when;
    bool has_color;
    lv_color_t color;
    bool has_text;
    char text[FACE_TEXT_LENGTH];
    bool hidden;
} face_state_t;

typedef struct {
    face_element_type_t type;
    int16_t parent;                   // index of the group this sits in, or -1 for the screen
    int32_t x, y;
    int32_t width, height;            // rect, stripes, group; circle and arc use width as the diameter
    face_anchor_t anchor;
    face_condition_t show_when;
    lv_color_t color;
    bool has_color;                   // a rect or circle with no color is an outline only
    uint8_t opacity;                  // 0..255
    int32_t radius;                   // rect and group corner radius
    lv_color_t border_color;
    int32_t border_width;
    // text
    char text[FACE_TEXT_LENGTH];
    char font_family[16];
    int32_t font_size;
    int32_t letter_spacing;
    bool uppercase;
    // line (points relative to x/y) and hand
    lv_point_precise_t points[FACE_MAX_LINE_POINTS];
    uint8_t point_count;
    int32_t line_width;
    // stripes
    int32_t pitch;                    // distance from one stripe's start to the next
    int32_t thickness;
    bool vertical;
    // arc and hand
    face_source_t source;
    int32_t start_angle;              // degrees clockwise from 12 o'clock
    int32_t sweep_angle;              // how far a full value reaches
    bool has_track;
    lv_color_t track_color;
    int32_t length;                   // hand: from the centre to the tip
    int32_t tail;                     // hand: how far it sticks out behind the centre
    // states
    face_state_t states[FACE_MAX_STATES];
    uint8_t state_count;
    bool uses_seconds;                // set by the reader: redraw this every second
} face_element_t;

// What face_render.c remembers about an element while the face is on screen.
typedef struct {
    lv_obj_t *obj;
    lv_font_t *font;                  // text: the font created for it (released on unbuild)
    char shown_text[FACE_TEXT_LENGTH * 2];
    lv_point_precise_t hand_points[2];
} face_widget_t;

struct face {
    char name[FACE_NAME_LENGTH];
    lv_color_t background;
    face_element_t elements[FACE_MAX_ELEMENTS];
    face_widget_t widgets[FACE_MAX_ELEMENTS];
    uint8_t element_count;
    bool shows_seconds;
    lv_obj_t *screen;                 // where the widgets are, while the face is built
    bool built;
};

// --- face_text.c ------------------------------------------------------------

// Does `condition` hold for `values`?
bool face_condition_holds(face_condition_t condition, const face_values_t *values);

// Fill in the {tokens} of `template_text`. Unknown tokens are left as written,
// so a typo is visible on the face. Returns true if any token changes every second.
void face_text_expand(const char *template_text, const face_values_t *values, bool uppercase,
                      char *out, size_t out_size);
bool face_text_uses_seconds(const char *template_text);

// Is `token` (without braces) one the engine knows?
bool face_text_token_known(const char *token, size_t length);

// The value a gauge or hand follows, from 0 to 1.
float face_source_fraction(face_source_t source, const face_values_t *values);

// --- face_fonts.c -----------------------------------------------------------

// (face_fonts_create and face_fonts_release are public: face_engine.h.)
bool face_fonts_family_known(const char *family);
