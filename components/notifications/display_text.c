#include "display_text.h"

#include <string.h>

// What an invalid UTF-8 byte turns into.
#define INVALID_BYTE_STAND_IN "?"

// ---------------------------------------------------------------------------
// UTF-8 decoding
// ---------------------------------------------------------------------------

// Decode one character from `text`. Returns how many bytes it used (at least
// 1), and puts the character in *codepoint. An invalid sequence uses 1 byte
// and gives *valid = false.
static size_t decode_utf8(const char *text, uint32_t *codepoint, bool *valid)
{
    const unsigned char *bytes = (const unsigned char *)text;
    size_t length;
    uint32_t value;

    if (bytes[0] < 0x80) {                  // 0xxxxxxx: ASCII
        *codepoint = bytes[0];
        *valid = true;
        return 1;
    } else if ((bytes[0] & 0xE0) == 0xC0) { // 110xxxxx: 2 bytes
        length = 2;
        value = bytes[0] & 0x1F;
    } else if ((bytes[0] & 0xF0) == 0xE0) { // 1110xxxx: 3 bytes
        length = 3;
        value = bytes[0] & 0x0F;
    } else if ((bytes[0] & 0xF8) == 0xF0) { // 11110xxx: 4 bytes
        length = 4;
        value = bytes[0] & 0x07;
    } else {
        *valid = false;
        return 1;
    }

    for (size_t i = 1; i < length; i++) {
        if ((bytes[i] & 0xC0) != 0x80) {    // every following byte must be 10xxxxxx
            *valid = false;                 // (this also stops at the NUL terminator)
            return 1;
        }
        value = (value << 6) | (bytes[i] & 0x3F);
    }
    *codepoint = value;
    *valid = true;
    return length;
}

// ---------------------------------------------------------------------------
// Stand-ins for characters the font can't draw
// ---------------------------------------------------------------------------

// Latin-1 letters U+00C0 to U+00FF, without their accents.
static const char *const LATIN1_LETTERS[64] = {
    "A", "A", "A", "A", "A", "A", "AE", "C",   // C0-C7  À Á Â Ã Ä Å Æ Ç
    "E", "E", "E", "E", "I", "I", "I", "I",    // C8-CF  È É Ê Ë Ì Í Î Ï
    "D", "N", "O", "O", "O", "O", "O", "x",    // D0-D7  Ð Ñ Ò Ó Ô Õ Ö ×
    "O", "U", "U", "U", "U", "Y", "Th", "ss",  // D8-DF  Ø Ù Ú Û Ü Ý Þ ß
    "a", "a", "a", "a", "a", "a", "ae", "c",   // E0-E7  à á â ã ä å æ ç
    "e", "e", "e", "e", "i", "i", "i", "i",    // E8-EF  è é ê ë ì í î ï
    "d", "n", "o", "o", "o", "o", "o", "/",    // F0-F7  ð ñ ò ó ô õ ö ÷
    "o", "u", "u", "u", "u", "y", "th", "y",   // F8-FF  ø ù ú û ü ý þ ÿ
};

// A plain-ASCII stand-in for `codepoint`, or NULL if there's no good one.
static const char *ascii_stand_in(uint32_t codepoint)
{
    if (codepoint >= 0xC0 && codepoint <= 0xFF) {
        return LATIN1_LETTERS[codepoint - 0xC0];
    }
    switch (codepoint) {
    case 0x00A0:                 // no-break space
    case 0x2002: case 0x2003: case 0x2004: case 0x2005: case 0x2006:   // assorted
    case 0x2007: case 0x2008: case 0x2009: case 0x200A:                // typographic
    case 0x202F: case 0x205F:                                           // spaces
        return " ";
    case 0x2018: case 0x2019:    // ‘ ’ curly single quotes (’ is the usual apostrophe)
    case 0x201A: case 0x201B:    // ‚ ‛
    case 0x2032:                 // ′ prime
        return "'";
    case 0x201C: case 0x201D:    // “ ” curly double quotes
    case 0x201E: case 0x201F:    // „ ‟
    case 0x2033:                 // ″ double prime
        return "\"";
    case 0x2010: case 0x2011:    // hyphens
    case 0x2012: case 0x2013:    // figure dash, en dash
    case 0x2014: case 0x2015:    // em dash, horizontal bar
    case 0x2212:                 // minus sign
        return "-";
    case 0x2026:                 // … ellipsis
        return "...";
    case 0x2022:                 // • bullet
        return "*";
    case 0x00AB: return "<<";    // «
    case 0x00BB: return ">>";    // »
    case 0x00A9: return "(c)";   // ©
    case 0x00AE: return "(R)";   // ®
    case 0x2122: return "TM";    // ™
    case 0x00B0: return "deg";   // °
    case 0x20AC: return "EUR";   // €
    case 0x00A3: return "GBP";   // £
    default:
        return NULL;
    }
}

// Characters that are invisible on a phone but would each draw a box here.
static bool is_invisible(uint32_t codepoint)
{
    return codepoint == 0x00AD                              // soft hyphen
        || (codepoint >= 0x200B && codepoint <= 0x200F)     // zero-width space/joiners, direction marks
        || codepoint == 0x2060                              // word joiner
        || codepoint == 0xFEFF                              // byte-order mark
        || codepoint == 0xFE0E || codepoint == 0xFE0F       // text/emoji variation selectors
        || (codepoint >= 0x1F3FB && codepoint <= 0x1F3FF);  // emoji skin-tone modifiers
}

// ---------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------

typedef struct {
    char  *text;
    size_t size;     // capacity, including the NUL
    size_t length;
    bool   full;     // something didn't fit: stop adding
} output_t;

// Append `length` bytes as one unit: all of it, or (if it doesn't fit) none of
// it, so we never cut a character in half.
static void append(output_t *out, const char *bytes, size_t length)
{
    if (out->full) {
        return;
    }
    if (out->length + length >= out->size) {
        out->full = true;
        return;
    }
    memcpy(out->text + out->length, bytes, length);
    out->length += length;
}

static bool ends_with_space(const output_t *out)
{
    return out->length > 0 && out->text[out->length - 1] == ' ';
}

static bool is_space_or_newline(char c)
{
    return c == ' ' || c == '\n';
}

// Add a space: never at the very start, and in one-line mode never two in a row.
static void add_space(output_t *out, bool one_line)
{
    if (out->length == 0 || (one_line && ends_with_space(out))) {
        return;
    }
    append(out, " ", 1);
}

void display_text_prepare(char *dest, size_t dest_size, const char *source, display_text_layout_t layout,
                          display_text_has_glyph_t has_glyph, void *context)
{
    if (dest_size == 0) {
        return;
    }
    output_t out = { .text = dest, .size = dest_size };
    if (source == NULL) {
        source = "";
    }

    const bool one_line = (layout == DISPLAY_TEXT_ONE_LINE);

    while (*source != '\0' && !out.full) {
        uint32_t codepoint;
        bool valid;
        const char *character = source;
        const size_t length = decode_utf8(source, &codepoint, &valid);
        source += length;

        if (!valid) {
            append(&out, INVALID_BYTE_STAND_IN, strlen(INVALID_BYTE_STAND_IN));
            continue;
        }

        // Whitespace and control characters.
        if (codepoint == '\n' && !one_line) {
            append(&out, "\n", 1);
            continue;
        }
        if (codepoint == ' ' || codepoint == '\t' || codepoint == '\n') {
            add_space(&out, one_line);      // (a line break only gets here in one-line mode)
            continue;
        }
        if (codepoint < 0x20 || codepoint == 0x7F) {
            continue;                       // other control characters, including '\r': drop
        }

        // Plain ASCII: every font has it.
        if (codepoint < 0x80) {
            append(&out, character, 1);
            continue;
        }

        // Non-ASCII: keep it if the font can draw it...
        if (has_glyph != NULL && has_glyph(codepoint, context)) {
            append(&out, character, length);
            continue;
        }
        // ...otherwise drop it if it's invisible anyway, use a stand-in if
        // there's a good one, or keep it so LVGL draws its placeholder box.
        if (is_invisible(codepoint)) {
            continue;
        }
        const char *stand_in = ascii_stand_in(codepoint);
        if (stand_in != NULL && strcmp(stand_in, " ") == 0) {
            add_space(&out, one_line);      // an odd space is still a space
        } else if (stand_in != NULL) {
            append(&out, stand_in, strlen(stand_in));
        } else {
            append(&out, character, length);
        }
    }

    // Trim trailing spaces and line breaks.
    while (out.length > 0 && is_space_or_newline(out.text[out.length - 1])) {
        out.length--;
    }
    // Trim leading line breaks (leading spaces were never added).
    size_t start = 0;
    while (start < out.length && is_space_or_newline(out.text[start])) {
        start++;
    }
    memmove(out.text, out.text + start, out.length - start);
    out.length -= start;
    out.text[out.length] = '\0';
}
