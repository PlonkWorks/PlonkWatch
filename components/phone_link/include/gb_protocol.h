// Gadgetbridge "Bangle.js" protocol: turn one line from the phone into a message.
//
// Pure C, no ESP-IDF: it's unit-tested on the PC (test/host). Every format
// detail below was checked against Gadgetbridge's own source
// (BangleJSDeviceSupport.java: transmitTime(), uartTxJSON(), jsonToString()).
//
// What the phone sends (each line starts with 0x10 and ends with '\n'):
//
//   setTime(1794600012);E.setTimeZone(-8.0);(s=>...settings write...)
//       -> the time (Unix seconds, UTC) and the CURRENT UTC offset in hours
//
//   GB({"t":"notify","id":1234,"src":"Signal","title":"Becky","body":"Dinner?",...})
//       -> a notification
//   GB({"t":"notify-","id":1234})
//       -> that notification was dismissed on the phone
//   GB({"t":"<anything else>",...})
//       -> music, weather, calls... (reported as GB_MSG_OTHER for now)
//
// The GB(...) payload is "JSON-ish", NOT standard JSON. Strings are ISO-8859-1
// (Latin-1) bytes with JavaScript escapes (\xNN, \uNNNN incl. surrogate pairs,
// octal \N and \20, \b \t \n \v \f), and may arrive base64-encoded as
// atob("..."). This parser decodes all of that to UTF-8, ready for LVGL.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Room for each decoded text field, in BYTES of UTF-8 (including the NUL).
// Gadgetbridge crops title/subject to 80 characters and body to 400; a
// character can take up to 3 UTF-8 bytes (4 for a surrogate pair, which is 2
// characters). Longer text is cut cleanly at a character boundary.
#define GB_SRC_SIZE      128
#define GB_TITLE_SIZE    256
#define GB_SUBJECT_SIZE  256
#define GB_BODY_SIZE     1216
#define GB_SENDER_SIZE   128
#define GB_KIND_SIZE     32

// How deep {...} and [...] may nest inside a field we skip. Real messages use
// one or two levels (a notification's list of buttons). Each level costs stack,
// and the line comes from outside the watch, so a deeper one is refused.
#define GB_MAX_NESTING   8

typedef enum {
    GB_MSG_NONE,             // nothing we understand (empty, garbage, or a JS command we ignore)
    GB_MSG_SET_TIME,         // fields: unix_seconds, has_timezone, utc_offset_minutes
    GB_MSG_NOTIFY,           // fields: id, src, title, subject, body, sender
    GB_MSG_NOTIFY_REMOVE,    // fields: id
    GB_MSG_OTHER,            // a GB({...}) we don't handle yet; field: kind (the "t" value)
} gb_message_type_t;

typedef struct {
    gb_message_type_t type;

    // GB_MSG_SET_TIME
    int64_t unix_seconds;
    bool    has_timezone;
    int     utc_offset_minutes;   // e.g. -480 for UTC-8, 330 for UTC+5:30

    // GB_MSG_NOTIFY / GB_MSG_NOTIFY_REMOVE
    int32_t id;
    char src[GB_SRC_SIZE];          // the app, e.g. "Signal" ("SMS Message" for texts)
    char title[GB_TITLE_SIZE];
    char subject[GB_SUBJECT_SIZE];
    char body[GB_BODY_SIZE];
    char sender[GB_SENDER_SIZE];

    // GB_MSG_OTHER (also filled for the types above)
    char kind[GB_KIND_SIZE];        // the "t" field, e.g. "musicinfo"
} gb_message_t;

// Parse one line (NUL-terminated, without the trailing '\n'; a leading 0x10 is
// fine). Fills `message` and returns its type. Never crashes on garbage: an
// unrecognised or malformed line gives GB_MSG_NONE.
gb_message_type_t gb_parse_line(const char *line, gb_message_t *message);
