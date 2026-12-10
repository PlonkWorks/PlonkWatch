// face_engine: draws a watch face from a face file.
//
// A face file is JSON: a name, a palette, and a list of elements (text,
// shapes, gauges) placed in pixels on the 410 x 502 screen. Text may hold
// {tokens} such as {hour} or {battery}, which the engine fills in from the
// values it is given. docs/making-a-face.md describes the format.
//
// The engine knows nothing about the clock chip, Bluetooth or the battery
// gauge: whoever shows the face passes the current values in (face_values_t).
// That keeps this code free of ESP-IDF, so tools/face_preview builds the same
// files on a PC and draws the same pixels.
//
// Everything that touches LVGL here must run with the display lock held.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "lvgl.h"

// What a face can show. Whoever owns the face fills this in.
typedef struct {
    struct tm local_time;     // the wearer's local time
    bool clock_set;           // false until the clock has ever been set: time shows as "--"
    bool clock_24_hour;       // the wearer's 12/24-hour setting
    uint8_t battery_percent;  // 0..100
    bool battery_known;       // false until the first reading: battery shows as "--"
    bool charging;
    bool phone_connected;
    unsigned unread_count;    // unread notifications
} face_values_t;

typedef struct face face_t;

// --- Fonts -----------------------------------------------------------------
// A face names a font family ("display", "label", "mono") and a size in
// pixels; the engine renders the glyphs from a TrueType file at that size.
// Register each family once at start-up. The data must stay valid forever
// (on the watch it is embedded in the firmware).
void face_fonts_register(const char *family, const void *ttf_data, size_t ttf_size);

// A font for `family` at `size` pixels, for the rest of the UI (theme.c). NULL
// if the family isn't registered. Asking twice for the same family and size
// gives the same font. Release it when nothing draws with it any more.
lv_font_t *face_fonts_create(const char *family, int32_t size);
void face_fonts_release(lv_font_t *font);

// --- A face's life ---------------------------------------------------------

// Read a face file. Returns NULL if it isn't a valid face, with the reason in
// `error` (a short sentence a face author can act on). Uses no LVGL, so it may
// run without the display lock; face_free() the result when done.
face_t *face_load(const char *json, size_t json_length, char *error, size_t error_size);

// The face's display name, from the file.
const char *face_name(const face_t *face);

// Does anything on this face change every second (a seconds token, a seconds
// hand)? If not, updating once a minute is enough, and the watch sleeps more.
bool face_shows_seconds(const face_t *face);

// Create the face's widgets on `screen` and show `values`.
void face_build(face_t *face, lv_obj_t *screen, const face_values_t *values);

// Show new values. Only what changed is redrawn.
void face_update(face_t *face, const face_values_t *values);

// Delete the face's widgets (the screen itself stays, and belongs to its
// owner) and release its fonts. The face can be built again afterwards.
void face_unbuild(face_t *face);

void face_free(face_t *face);
