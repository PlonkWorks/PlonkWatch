// Make phone text drawable with the watch's fonts.
//
// The problem: notifications arrive as full Unicode (UTF-8), but LVGL's
// built-in Montserrat fonts only have ASCII, plus "°", "•" and some symbols.
// Anything else is drawn as an empty box. That's fine for an emoji (there's no
// good substitute) but ugly for the very common cases: a curly apostrophe ’,
// an accented letter é, a dash —.
//
// The fix: before text goes into a label, swap each character the font CAN'T
// draw for a close ASCII stand-in (’ -> ', é -> e, — -> -, … -> ...), drop
// invisible formatting characters (zero-width joiners, emoji variation
// selectors, skin-tone modifiers) that would otherwise each draw a box, and
// tidy the whitespace. Characters with no stand-in (emoji, CJK...) are kept,
// so LVGL draws its placeholder box: at least you can see something was there.
//
// Whether the font has a character is asked through a callback, so this stays
// correct if we switch to a bigger font later. Pure C: tested on the PC.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Return true if the font can draw this Unicode character.
// Only asked about non-ASCII characters (ASCII is in every font we use).
typedef bool (*display_text_has_glyph_t)(uint32_t codepoint, void *context);

typedef enum {
    DISPLAY_TEXT_KEEP_LINES,   // keep line breaks (a notification body)
    DISPLAY_TEXT_ONE_LINE,     // line breaks and tabs become spaces, runs of spaces become one (a list row)
} display_text_layout_t;

// Copy `source` (UTF-8) into `dest` (`dest_size` bytes, always NUL-terminated),
// made drawable as described above. Leading and trailing whitespace is
// trimmed. If it doesn't fit, it's cut at a character boundary. Invalid UTF-8
// bytes become "?". `has_glyph` may be NULL, meaning "the font is ASCII only".
void display_text_prepare(char *dest, size_t dest_size, const char *source, display_text_layout_t layout,
                          display_text_has_glyph_t has_glyph, void *context);
