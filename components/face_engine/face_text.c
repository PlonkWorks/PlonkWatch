// face_text: turns "{hour}:{minute}" into "04:36", and answers the yes/no and
// 0-to-1 questions a face asks about the watch. No LVGL in here, so it is
// unit-tested on the PC (test/host/test_face.c).

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "face_model.h"

#define BATTERY_LOW_PERCENT       20
#define BATTERY_CRITICAL_PERCENT  10

static const char *const WEEKDAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *const MONTHS[] = {"January", "February", "March", "April", "May", "June",
                                     "July", "August", "September", "October", "November", "December"};

// Shown in place of a value the watch doesn't have yet.
#define UNKNOWN_TEXT "--"

typedef enum {
    TOKEN_HOUR,           // "04" or "16", following the 12/24-hour setting
    TOKEN_HOUR_PLAIN,     // the same without the leading zero: "4"
    TOKEN_MINUTE,
    TOKEN_SECOND,
    TOKEN_AMPM,           // "AM" / "PM"; empty in 24-hour mode
    TOKEN_WEEKDAY,        // "Sat"
    TOKEN_WEEKDAY_LONG,   // "Saturday"
    TOKEN_MONTH,          // "May"
    TOKEN_MONTH_LONG,
    TOKEN_MONTH_NUMBER,   // "05"
    TOKEN_DAY,            // "20", or "5"
    TOKEN_DAY_PADDED,     // "05"
    TOKEN_YEAR,
    TOKEN_BATTERY,        // "41" (the face adds the % sign)
    TOKEN_UNREAD,         // unread notifications: "3"
    TOKEN_ICON_PHONE,     // LVGL's built-in symbols, for an element with "font": "symbols"
    TOKEN_ICON_BELL,
    TOKEN_ICON_CHARGE,
    TOKEN_COUNT,
} token_t;

static const char *const TOKEN_NAMES[TOKEN_COUNT] = {
    [TOKEN_HOUR] = "hour",
    [TOKEN_HOUR_PLAIN] = "hour_plain",
    [TOKEN_MINUTE] = "minute",
    [TOKEN_SECOND] = "second",
    [TOKEN_AMPM] = "ampm",
    [TOKEN_WEEKDAY] = "weekday",
    [TOKEN_WEEKDAY_LONG] = "weekday_long",
    [TOKEN_MONTH] = "month",
    [TOKEN_MONTH_LONG] = "month_long",
    [TOKEN_MONTH_NUMBER] = "month_number",
    [TOKEN_DAY] = "day",
    [TOKEN_DAY_PADDED] = "day_padded",
    [TOKEN_YEAR] = "year",
    [TOKEN_BATTERY] = "battery",
    [TOKEN_UNREAD] = "unread",
    [TOKEN_ICON_PHONE] = "icon_phone",
    [TOKEN_ICON_BELL] = "icon_bell",
    [TOKEN_ICON_CHARGE] = "icon_charge",
};

// Which token is `name` (`length` characters, no braces)? TOKEN_COUNT if none.
static token_t find_token(const char *name, size_t length)
{
    for (int token = 0; token < TOKEN_COUNT; token++) {
        if (strlen(TOKEN_NAMES[token]) == length && strncmp(TOKEN_NAMES[token], name, length) == 0) {
            return (token_t)token;
        }
    }
    return TOKEN_COUNT;
}

bool face_text_token_known(const char *token, size_t length)
{
    return find_token(token, length) != TOKEN_COUNT;
}

// The hour as the wearer reads it: 0..23, or 1..12.
static int shown_hour(const face_values_t *values)
{
    const int hour = values->local_time.tm_hour;
    if (values->clock_24_hour) {
        return hour;
    }
    return (hour % 12 == 0) ? 12 : hour % 12;
}

// Write the token's current text to `out`.
static void token_text(token_t token, const face_values_t *values, char *out, size_t out_size)
{
    const struct tm *now = &values->local_time;
    const bool is_time_token = token <= TOKEN_YEAR;
    if (is_time_token && !values->clock_set) {
        // A clock that was never set would say 1970. AM/PM just disappears.
        snprintf(out, out_size, "%s", token == TOKEN_AMPM ? "" : UNKNOWN_TEXT);
        return;
    }
    switch (token) {
    case TOKEN_HOUR:         snprintf(out, out_size, "%02d", shown_hour(values)); break;
    case TOKEN_HOUR_PLAIN:   snprintf(out, out_size, "%d", shown_hour(values)); break;
    case TOKEN_MINUTE:       snprintf(out, out_size, "%02d", now->tm_min); break;
    case TOKEN_SECOND:       snprintf(out, out_size, "%02d", now->tm_sec); break;
    case TOKEN_AMPM:
        snprintf(out, out_size, "%s", values->clock_24_hour ? "" : (now->tm_hour < 12 ? "AM" : "PM"));
        break;
    case TOKEN_WEEKDAY:      snprintf(out, out_size, "%.3s", WEEKDAYS[now->tm_wday % 7]); break;
    case TOKEN_WEEKDAY_LONG: snprintf(out, out_size, "%s", WEEKDAYS[now->tm_wday % 7]); break;
    case TOKEN_MONTH:        snprintf(out, out_size, "%.3s", MONTHS[now->tm_mon % 12]); break;
    case TOKEN_MONTH_LONG:   snprintf(out, out_size, "%s", MONTHS[now->tm_mon % 12]); break;
    case TOKEN_MONTH_NUMBER: snprintf(out, out_size, "%02d", now->tm_mon + 1); break;
    case TOKEN_DAY:          snprintf(out, out_size, "%d", now->tm_mday); break;
    case TOKEN_DAY_PADDED:   snprintf(out, out_size, "%02d", now->tm_mday); break;
    case TOKEN_YEAR:         snprintf(out, out_size, "%d", now->tm_year + 1900); break;
    case TOKEN_BATTERY:
        if (values->battery_known) {
            snprintf(out, out_size, "%u", (unsigned)values->battery_percent);
        } else {
            snprintf(out, out_size, "%s", UNKNOWN_TEXT);
        }
        break;
    case TOKEN_UNREAD:       snprintf(out, out_size, "%u", values->unread_count); break;
    case TOKEN_ICON_PHONE:   snprintf(out, out_size, "%s", LV_SYMBOL_BLUETOOTH); break;
    case TOKEN_ICON_BELL:    snprintf(out, out_size, "%s", LV_SYMBOL_BELL); break;
    case TOKEN_ICON_CHARGE:  snprintf(out, out_size, "%s", LV_SYMBOL_CHARGE); break;
    default:                 out[0] = '\0'; break;
    }
}

// Append `text` to `out` (which holds `*used` characters), never overflowing.
static void append(char *out, size_t out_size, size_t *used, const char *text, bool uppercase, bool is_icon)
{
    for (const char *c = text; *c != '\0' && *used + 1 < out_size; c++) {
        // Icons are multi-byte UTF-8: leave their bytes alone.
        out[(*used)++] = (uppercase && !is_icon) ? (char)toupper((unsigned char)*c) : *c;
    }
    out[*used] = '\0';
}

void face_text_expand(const char *template_text, const face_values_t *values, bool uppercase,
                      char *out, size_t out_size)
{
    size_t used = 0;
    out[0] = '\0';
    const char *cursor = template_text;
    while (*cursor != '\0') {
        const char *open = strchr(cursor, '{');
        const char *close = (open != NULL) ? strchr(open, '}') : NULL;
        if (close == NULL) {
            append(out, out_size, &used, cursor, uppercase, false);
            return;
        }
        // The literal text before the brace.
        char literal[FACE_TEXT_LENGTH];
        snprintf(literal, sizeof(literal), "%.*s", (int)(open - cursor), cursor);
        append(out, out_size, &used, literal, uppercase, false);

        const token_t token = find_token(open + 1, (size_t)(close - open - 1));
        if (token == TOKEN_COUNT) {
            // Not a token: keep it as written, braces and all, so the typo shows.
            snprintf(literal, sizeof(literal), "%.*s", (int)(close - open + 1), open);
            append(out, out_size, &used, literal, uppercase, false);
        } else {
            char value[24];
            token_text(token, values, value, sizeof(value));
            append(out, out_size, &used, value, uppercase, token >= TOKEN_ICON_PHONE);
        }
        cursor = close + 1;
    }
}

bool face_text_uses_seconds(const char *template_text)
{
    return strstr(template_text, "{second}") != NULL;
}

bool face_condition_holds(face_condition_t condition, const face_values_t *values)
{
    bool holds = true;
    switch (condition.kind) {
    case FACE_CONDITION_ALWAYS:          holds = true; break;
    case FACE_CONDITION_CLOCK_12_HOUR:   holds = !values->clock_24_hour; break;
    case FACE_CONDITION_CLOCK_SET:       holds = values->clock_set; break;
    case FACE_CONDITION_PHONE_CONNECTED: holds = values->phone_connected; break;
    case FACE_CONDITION_CHARGING:        holds = values->charging; break;
    case FACE_CONDITION_UNREAD:          holds = values->unread_count > 0; break;
    case FACE_CONDITION_BATTERY_LOW:
        holds = values->battery_known && !values->charging && values->battery_percent < BATTERY_LOW_PERCENT;
        break;
    case FACE_CONDITION_BATTERY_CRITICAL:
        holds = values->battery_known && !values->charging && values->battery_percent < BATTERY_CRITICAL_PERCENT;
        break;
    }
    return condition.negated ? !holds : holds;
}

float face_source_fraction(face_source_t source, const face_values_t *values)
{
    const struct tm *now = &values->local_time;
    if (source == FACE_SOURCE_BATTERY) {
        return values->battery_known ? (float)values->battery_percent / 100.0f : 0.0f;
    }
    if (!values->clock_set) {
        return 0.0f;   // hands rest at 12 until the clock is set
    }
    switch (source) {
    case FACE_SOURCE_SECOND: return (float)now->tm_sec / 60.0f;
    case FACE_SOURCE_MINUTE: return ((float)now->tm_min + (float)now->tm_sec / 60.0f) / 60.0f;
    case FACE_SOURCE_HOUR:   return ((float)(now->tm_hour % 12) + (float)now->tm_min / 60.0f) / 12.0f;
    default:                 return 0.0f;
    }
}
