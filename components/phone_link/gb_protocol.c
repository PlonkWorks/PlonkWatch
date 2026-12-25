#include "gb_protocol.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

// The DLE byte Gadgetbridge puts at the start of every line.
#define DLE 0x10

// ===========================================================================
// UTF-8 output buffer
// ===========================================================================

// Collects decoded text. Never overflows, never leaves half a character, and
// is always NUL-terminated. `out` may be NULL to decode-and-discard.
typedef struct {
    char *out;
    size_t size;      // capacity including the NUL
    size_t length;    // bytes written so far
    bool full;        // a character didn't fit: the text has been cut here
} text_buffer_t;

static void text_start(text_buffer_t *text, char *out, size_t size)
{
    text->out = out;
    text->size = size;
    text->length = 0;
    text->full = false;
    if (out != NULL && size > 0) {
        out[0] = '\0';
    }
}

// Append one Unicode code point as UTF-8. If it doesn't fit, the text is cut
// there: nothing more is added, even a smaller character that would fit, so
// the result is always a clean prefix of the real text.
static void text_append(text_buffer_t *text, uint32_t code_point)
{
    if (text->out == NULL || text->full || code_point == 0) {
        return;   // discarding, already cut, or a NUL (which would end a C string early)
    }
    char bytes[4];
    size_t count;
    if (code_point < 0x80) {
        bytes[0] = (char)code_point;
        count = 1;
    } else if (code_point < 0x800) {
        bytes[0] = (char)(0xC0 | (code_point >> 6));
        bytes[1] = (char)(0x80 | (code_point & 0x3F));
        count = 2;
    } else if (code_point < 0x10000) {
        bytes[0] = (char)(0xE0 | (code_point >> 12));
        bytes[1] = (char)(0x80 | ((code_point >> 6) & 0x3F));
        bytes[2] = (char)(0x80 | (code_point & 0x3F));
        count = 3;
    } else if (code_point <= 0x10FFFF) {
        bytes[0] = (char)(0xF0 | (code_point >> 18));
        bytes[1] = (char)(0x80 | ((code_point >> 12) & 0x3F));
        bytes[2] = (char)(0x80 | ((code_point >> 6) & 0x3F));
        bytes[3] = (char)(0x80 | (code_point & 0x3F));
        count = 4;
    } else {
        return;   // not a valid code point
    }
    if (text->length + count + 1 > text->size) {
        text->full = true;
        return;
    }
    memcpy(text->out + text->length, bytes, count);
    text->length += count;
    text->out[text->length] = '\0';
}

// ===========================================================================
// Reader over the line
// ===========================================================================

typedef struct {
    const char *p;   // current position (the line is NUL-terminated)
} reader_t;

static void skip_spaces(reader_t *r)
{
    while (*r->p == ' ' || *r->p == '\t' || *r->p == '\r') {
        r->p++;
    }
}

static bool starts_with(const reader_t *r, const char *prefix)
{
    return strncmp(r->p, prefix, strlen(prefix)) == 0;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Read exactly `digits` hex digits; returns -1 if they aren't all there.
static long read_hex(reader_t *r, int digits)
{
    long value = 0;
    for (int i = 0; i < digits; i++) {
        const int v = hex_value(r->p[i]);
        if (v < 0) return -1;
        value = value * 16 + v;
    }
    r->p += digits;
    return value;
}

// ===========================================================================
// Strings: "..." with JS escapes, and atob("...")
// ===========================================================================

// Read a "..." string literal at r->p, decoding it into `text`.
// Bytes that aren't escaped are Latin-1 (ISO-8859-1), so byte = code point.
static bool read_quoted_string(reader_t *r, text_buffer_t *text)
{
    if (*r->p != '"') return false;
    r->p++;

    while (*r->p != '\0' && *r->p != '"') {
        const unsigned char c = (unsigned char)*r->p++;
        if (c != '\\') {
            text_append(text, c);   // Latin-1 byte -> same code point
            continue;
        }

        // An escape sequence.
        const char e = *r->p++;
        switch (e) {
        case 'n':  text_append(text, '\n'); break;
        case 't':  text_append(text, '\t'); break;
        case 'r':  text_append(text, '\r'); break;
        case 'b':  text_append(text, '\b'); break;
        case 'f':  text_append(text, '\f'); break;
        case 'v':  text_append(text, '\v'); break;
        case 'x': {                                   // \xNN: a Latin-1 byte
            const long v = read_hex(r, 2);
            if (v < 0) return false;
            text_append(text, (uint32_t)v);
            break;
        }
        case 'u': {                                   // \uNNNN: a UTF-16 unit
            long unit = read_hex(r, 4);
            if (unit < 0) return false;
            // A high surrogate followed by \uDC00-\uDFFF is one character (e.g. an emoji).
            if (unit >= 0xD800 && unit <= 0xDBFF && r->p[0] == '\\' && r->p[1] == 'u') {
                reader_t peek = {r->p + 2};
                const long low = read_hex(&peek, 4);
                if (low >= 0xDC00 && low <= 0xDFFF) {
                    unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                    r->p = peek.p;
                }
            }
            if (unit >= 0xD800 && unit <= 0xDFFF) {
                unit = 0xFFFD;   // a lone surrogate: show the replacement character
            }
            text_append(text, (uint32_t)unit);
            break;
        }
        case '\0':
            return false;                             // line ended mid-escape
        default:
            if (e >= '0' && e <= '7') {               // octal: \N, \NN or \NNN
                int value = e - '0';
                for (int i = 0; i < 2 && *r->p >= '0' && *r->p <= '7'; i++) {
                    value = value * 8 + (*r->p++ - '0');
                }
                text_append(text, (uint32_t)(value & 0xFF));
            } else {
                text_append(text, (unsigned char)e);  // \" \\ \/ \' and anything else
            }
            break;
        }
    }

    if (*r->p != '"') return false;   // unterminated string
    r->p++;
    return true;
}

static int base64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// Read atob("BASE64") at r->p: Gadgetbridge sends long Latin-1 strings this way.
// The decoded bytes are Latin-1, so each byte becomes one code point.
static bool read_atob_string(reader_t *r, text_buffer_t *text)
{
    r->p += strlen("atob(");
    if (*r->p != '"') return false;
    r->p++;

    uint32_t bits = 0;
    int bit_count = 0;
    while (*r->p != '\0' && *r->p != '"') {
        const int v = base64_value(*r->p++);
        if (v < 0) continue;   // '=' padding and anything unexpected: skip
        bits = (bits << 6) | (uint32_t)v;
        bit_count += 6;
        if (bit_count >= 8) {
            bit_count -= 8;
            text_append(text, (bits >> bit_count) & 0xFF);
        }
    }
    if (*r->p != '"') return false;
    r->p++;
    skip_spaces(r);
    if (*r->p != ')') return false;
    r->p++;
    return true;
}

static bool read_string_value(reader_t *r, text_buffer_t *text)
{
    if (starts_with(r, "atob(")) {
        return read_atob_string(r, text);
    }
    return read_quoted_string(r, text);
}

// ===========================================================================
// Values and objects
// ===========================================================================

static bool skip_value(reader_t *r, int levels_left);

// Skip a {...} or [...] (anything nested inside is skipped properly).
// Each level calls skip_value() again, which costs stack, and the line comes
// from outside the watch: so refuse it once `levels_left` runs out (#29).
static bool skip_container(reader_t *r, char open, char close, int levels_left)
{
    if (levels_left == 0) return false;
    if (*r->p != open) return false;
    r->p++;
    while (true) {
        skip_spaces(r);
        if (*r->p == close) { r->p++; return true; }
        if (*r->p == '\0') return false;
        if (*r->p == ',' || *r->p == ':') { r->p++; continue; }
        if (!skip_value(r, levels_left - 1)) return false;
    }
}

// Skip any value: string, atob(...), object, array, number, true/false/null.
// Objects and arrays may nest up to `levels_left` deep.
static bool skip_value(reader_t *r, int levels_left)
{
    skip_spaces(r);
    text_buffer_t discard;
    text_start(&discard, NULL, 0);
    if (*r->p == '"' || starts_with(r, "atob(")) return read_string_value(r, &discard);
    if (*r->p == '{') return skip_container(r, '{', '}', levels_left);
    if (*r->p == '[') return skip_container(r, '[', ']', levels_left);
    // A bare token: number, true, false, null. Runs until a delimiter.
    const char *start = r->p;
    while (*r->p != '\0' && *r->p != ',' && *r->p != '}' && *r->p != ']' && *r->p != ':') {
        r->p++;
    }
    return r->p != start;
}

// The object fields we care about. Each points at where its value goes:
// a text buffer for strings, or a double for numbers. Unknown keys are skipped.
typedef struct {
    const char *key;
    char *text;            // for string fields (NULL if it's a number field)
    size_t text_size;
    double *number;        // for number fields
} field_t;

// Read a {"key":value,...} object, filling in the fields we know.
static bool read_object(reader_t *r, const field_t *fields, size_t field_count)
{
    skip_spaces(r);
    if (*r->p != '{') return false;
    r->p++;

    while (true) {
        skip_spaces(r);
        if (*r->p == '}') { r->p++; return true; }
        if (*r->p == ',') { r->p++; continue; }

        // Key: Gadgetbridge always writes keys as plain "key" (no escapes).
        char key[32];
        text_buffer_t key_text;
        text_start(&key_text, key, sizeof(key));
        if (!read_quoted_string(r, &key_text)) return false;
        skip_spaces(r);
        if (*r->p != ':') return false;
        r->p++;
        skip_spaces(r);

        const field_t *field = NULL;
        for (size_t i = 0; i < field_count; i++) {
            if (strcmp(key, fields[i].key) == 0) {
                field = &fields[i];
                break;
            }
        }

        bool ok;
        if (field != NULL && field->text != NULL && (*r->p == '"' || starts_with(r, "atob("))) {
            text_buffer_t text;
            text_start(&text, field->text, field->text_size);
            ok = read_string_value(r, &text);
        } else if (field != NULL && field->number != NULL && (isdigit((unsigned char)*r->p) || *r->p == '-')) {
            char *end;
            *field->number = strtod(r->p, &end);
            ok = end != r->p;
            r->p = end;
        } else {
            ok = skip_value(r, GB_MAX_NESTING);   // a field we don't use, or an unexpected type (e.g. null)
        }
        if (!ok) return false;
    }
}

// ===========================================================================
// The two kinds of line
// ===========================================================================

// setTime(<unix seconds>);E.setTimeZone(<hours>);...
static gb_message_type_t parse_set_time(reader_t *r, gb_message_t *message)
{
    r->p += strlen("setTime(");
    char *end;
    const long long seconds = strtoll(r->p, &end, 10);
    if (end == r->p || *end != ')') {
        return GB_MSG_NONE;
    }
    message->unix_seconds = seconds;

    const char *zone = strstr(end, "E.setTimeZone(");
    if (zone != NULL) {
        zone += strlen("E.setTimeZone(");
        const double hours = strtod(zone, &end);
        if (end != zone && *end == ')') {
            message->has_timezone = true;
            message->utc_offset_minutes = (int)lround(hours * 60.0);
        }
    }
    message->type = GB_MSG_SET_TIME;
    return message->type;
}

// GB({...})
static gb_message_type_t parse_gb_object(reader_t *r, gb_message_t *message)
{
    r->p += strlen("GB(");
    double id = 0;
    const field_t fields[] = {
        {"t",       message->kind,    sizeof(message->kind),    NULL},
        {"id",      NULL,             0,                        &id},
        {"src",     message->src,     sizeof(message->src),     NULL},
        {"title",   message->title,   sizeof(message->title),   NULL},
        {"subject", message->subject, sizeof(message->subject), NULL},
        {"body",    message->body,    sizeof(message->body),    NULL},
        {"sender",  message->sender,  sizeof(message->sender),  NULL},
    };
    if (!read_object(r, fields, sizeof(fields) / sizeof(fields[0]))) {
        return GB_MSG_NONE;
    }
    message->id = (int32_t)id;

    if (strcmp(message->kind, "notify") == 0) {
        message->type = GB_MSG_NOTIFY;
    } else if (strcmp(message->kind, "notify-") == 0) {
        message->type = GB_MSG_NOTIFY_REMOVE;
    } else if (message->kind[0] != '\0') {
        message->type = GB_MSG_OTHER;
    }
    return message->type;
}

gb_message_type_t gb_parse_line(const char *line, gb_message_t *message)
{
    memset(message, 0, sizeof(*message));
    message->type = GB_MSG_NONE;
    if (line == NULL) {
        return GB_MSG_NONE;
    }

    reader_t r = {line};
    while (*r.p == DLE || *r.p == ' ' || *r.p == '\t' || *r.p == '\r') {
        r.p++;
    }
    if (starts_with(&r, "setTime(")) {
        return parse_set_time(&r, message);
    }
    if (starts_with(&r, "GB(")) {
        return parse_gb_object(&r, message);
    }
    return GB_MSG_NONE;
}
