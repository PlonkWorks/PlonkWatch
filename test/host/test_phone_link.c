// Host-side unit tests for the phone link's pure-C parts: the Gadgetbridge
// protocol parser and the line assembler. Runs on the PC, no hardware needed.
//
//   make -C test/host        (builds and runs; exit code 0 = all passed)
//
// Test lines follow Gadgetbridge's own encoder exactly (BangleJSDeviceSupport.java:
// transmitTime(), uartTxJSON(), jsonToString()).
//
// NOTE on writing escapes here: a "\u" followed by hex digits is written as
// "\\" "uXXXX" (two adjacent C strings) so that no editor or tool can turn it
// into the literal character by accident.

#include <stdio.h>
#include <string.h>

#include "gb_protocol.h"
#include "line_assembler.h"

static int s_checks = 0;
static int s_failures = 0;

#define CHECK(condition) do {                                                    \
        s_checks++;                                                              \
        if (!(condition)) {                                                      \
            s_failures++;                                                        \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);        \
        }                                                                        \
    } while (0)

#define CHECK_STR(actual, expected) do {                                         \
        s_checks++;                                                              \
        if (strcmp((actual), (expected)) != 0) {                                 \
            s_failures++;                                                        \
            printf("  FAIL %s:%d: got \"%s\", expected \"%s\"\n",                 \
                   __FILE__, __LINE__, (actual), (expected));                    \
        }                                                                        \
    } while (0)

// True if `s` is valid UTF-8 (so LVGL can draw it).
static int is_valid_utf8(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int extra;
        if (*p < 0x80) extra = 0;
        else if ((*p & 0xE0) == 0xC0) extra = 1;
        else if ((*p & 0xF0) == 0xE0) extra = 2;
        else if ((*p & 0xF8) == 0xF0) extra = 3;
        else return 0;
        p++;
        for (int i = 0; i < extra; i++, p++) {
            if ((*p & 0xC0) != 0x80) return 0;
        }
    }
    return 1;
}

static gb_message_t s_message;   // big (1.9 KB): keep it off the stack

// ---------------------------------------------------------------------------
static void test_set_time(void)
{
    printf("set time\n");
    // Exactly what transmitTime() sends, for UTC-8.
    const char *line = "\x10" "setTime(1794600012);E.setTimeZone(-8.0);"
                       "(s=>s&&(s.timezone=-8.0,require('Storage').write('setting.json',s)))"
                       "(require('Storage').readJSON('setting.json',1))";
    CHECK(gb_parse_line(line, &s_message) == GB_MSG_SET_TIME);
    CHECK(s_message.unix_seconds == 1794600012LL);
    CHECK(s_message.has_timezone);
    CHECK(s_message.utc_offset_minutes == -480);

    // Half- and quarter-hour zones (India, Nepal) and UTC.
    CHECK(gb_parse_line("\x10" "setTime(1);E.setTimeZone(5.5);", &s_message) == GB_MSG_SET_TIME);
    CHECK(s_message.utc_offset_minutes == 330);
    CHECK(gb_parse_line("\x10" "setTime(1);E.setTimeZone(5.75);", &s_message) == GB_MSG_SET_TIME);
    CHECK(s_message.utc_offset_minutes == 345);
    CHECK(gb_parse_line("\x10" "setTime(1);E.setTimeZone(0.0);", &s_message) == GB_MSG_SET_TIME);
    CHECK(s_message.utc_offset_minutes == 0 && s_message.has_timezone);

    // Time without a timezone part.
    CHECK(gb_parse_line("setTime(42);", &s_message) == GB_MSG_SET_TIME);
    CHECK(s_message.unix_seconds == 42 && !s_message.has_timezone);

    // Broken setTime lines are ignored.
    CHECK(gb_parse_line("\x10" "setTime(abc);", &s_message) == GB_MSG_NONE);
    CHECK(gb_parse_line("\x10" "setTime(123", &s_message) == GB_MSG_NONE);
}

// ---------------------------------------------------------------------------
static void test_notify(void)
{
    printf("notify\n");
    const char *line = "\x10" "GB({\"t\":\"notify\",\"id\":1234,\"src\":\"Signal\",\"title\":\"Becky\","
                       "\"subject\":\"\",\"body\":\"Dinner at 7?\",\"sender\":\"Becky\",\"tel\":null})";
    CHECK(gb_parse_line(line, &s_message) == GB_MSG_NOTIFY);
    CHECK(s_message.id == 1234);
    CHECK_STR(s_message.src, "Signal");
    CHECK_STR(s_message.title, "Becky");
    CHECK_STR(s_message.subject, "");
    CHECK_STR(s_message.body, "Dinner at 7?");
    CHECK_STR(s_message.sender, "Becky");
    CHECK_STR(s_message.kind, "notify");

    // Removal.
    CHECK(gb_parse_line("\x10" "GB({\"t\":\"notify-\",\"id\":1234})", &s_message) == GB_MSG_NOTIFY_REMOVE);
    CHECK(s_message.id == 1234);

    // Something we don't handle yet, e.g. what Gadgetbridge sends on connect.
    CHECK(gb_parse_line("\x10" "GB({\"t\":\"is_gps_active\"})", &s_message) == GB_MSG_OTHER);
    CHECK_STR(s_message.kind, "is_gps_active");

    // Fields we don't use, nested arrays/objects, numbers, booleans: all skipped.
    line = "\x10" "GB({\"t\":\"notify\",\"id\":7,\"actions\":[{\"title\":\"Reply\"},{\"title\":\"Mark read\"}],"
           "\"reply\":true,\"n\":-3.5e2,\"title\":\"After the skip\"})";
    CHECK(gb_parse_line(line, &s_message) == GB_MSG_NOTIFY);
    CHECK(s_message.id == 7);
    CHECK_STR(s_message.title, "After the skip");
}

// ---------------------------------------------------------------------------
static void test_string_encodings(void)
{
    printf("string encodings\n");

    // Raw Latin-1 byte (Gadgetbridge sends ISO-8859-1): 0xE9 is e-acute.
    CHECK(gb_parse_line("GB({\"t\":\"notify\",\"body\":\"Caf\xE9\"})", &s_message) == GB_MSG_NOTIFY);
    CHECK_STR(s_message.body, "Caf\xC3\xA9");

    // \xNN escapes (Gadgetbridge uses these for 0xC2-0xF4 and control characters).
    CHECK(gb_parse_line("GB({\"t\":\"notify\",\"body\":\"\\xe9\\xC3\"})", &s_message) == GB_MSG_NOTIFY);
    CHECK_STR(s_message.body, "\xC3\xA9\xC3\x83");

    // \uNNNN: a snowman (U+2603), and a surrogate pair for an emoji (U+1F600).
    CHECK(gb_parse_line("GB({\"t\":\"notify\",\"body\":\"\\" "u2603 \\" "ud83d\\" "ude00\"})", &s_message)
          == GB_MSG_NOTIFY);
    CHECK_STR(s_message.body, "\xE2\x98\x83 \xF0\x9F\x98\x80");

    // A lone surrogate becomes the replacement character, not broken UTF-8.
    CHECK(gb_parse_line("GB({\"t\":\"notify\",\"body\":\"x\\" "ud83dy\"})", &s_message) == GB_MSG_NOTIFY);
    CHECK_STR(s_message.body, "x\xEF\xBF\xBDy");

    // Simple escapes, including the quote and backslash.
    CHECK(gb_parse_line("GB({\"t\":\"notify\",\"body\":\"a\\nb\\tc\\\"d\\\\e\"})", &s_message) == GB_MSG_NOTIFY);
    CHECK_STR(s_message.body, "a\nb\tc\"d\\e");

    // Octal escapes: "\1" (Gadgetbridge: chars < 8) and "\20" (DLE).
    CHECK(gb_parse_line("GB({\"t\":\"notify\",\"body\":\"a\\1b\\20c\"})", &s_message) == GB_MSG_NOTIFY);
    CHECK_STR(s_message.body, "a\x01" "b\x10" "c");

    // A NUL in the middle (\0) is dropped instead of cutting the text short.
    CHECK(gb_parse_line("GB({\"t\":\"notify\",\"body\":\"a\\0b\"})", &s_message) == GB_MSG_NOTIFY);
    CHECK_STR(s_message.body, "ab");

    // atob("..."): Gadgetbridge base64-encodes strings when that's shorter.
    CHECK(gb_parse_line("GB({\"t\":\"notify\",\"title\":atob(\"SGVsbG8gV29ybGQ=\")})", &s_message)
          == GB_MSG_NOTIFY);
    CHECK_STR(s_message.title, "Hello World");
    // ...and the decoded bytes are Latin-1 too: "Caf\xE9" in base64.
    CHECK(gb_parse_line("GB({\"t\":\"notify\",\"title\":atob(\"Q2Fm6Q==\")})", &s_message) == GB_MSG_NOTIFY);
    CHECK_STR(s_message.title, "Caf\xC3\xA9");
}

// ---------------------------------------------------------------------------
static void test_truncation(void)
{
    printf("truncation\n");
    // A body far longer than the buffer, made of 2-byte characters (e-acute),
    // must be cut cleanly: valid UTF-8, never overflowing, as long as possible.
    static char line[8192];
    char *p = line;
    p += sprintf(p, "GB({\"t\":\"notify\",\"body\":\"");
    for (int i = 0; i < 3000; i++) {
        *p++ = (char)0xE9;
    }
    sprintf(p, "\",\"title\":\"still parsed\"})");

    CHECK(gb_parse_line(line, &s_message) == GB_MSG_NOTIFY);
    CHECK(strlen(s_message.body) < GB_BODY_SIZE);
    CHECK(strlen(s_message.body) >= GB_BODY_SIZE - 2);   // filled as far as whole characters go
    CHECK(is_valid_utf8(s_message.body));
    CHECK_STR(s_message.title, "still parsed");          // later fields still read
}

// ---------------------------------------------------------------------------
static void test_garbage(void)
{
    printf("garbage in, nothing out (and no crash)\n");
    const char *lines[] = {
        "", "\x10", "hello", "GB(", "GB({", "GB({\"t\":", "GB({\"t\":\"notify\",\"body\":\"unterminated",
        "GB({\"t\":\"notify\",\"body\":\"bad escape \\x4\"})", "GB({\"t\":\"notify\",\"title\":atob(\"QQ==\"",
        "GB([1,2,3])", "GB({\"t\" \"no colon\"})", "print(\"hi\")",
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        CHECK(gb_parse_line(lines[i], &s_message) == GB_MSG_NONE);
    }
    CHECK(gb_parse_line(NULL, &s_message) == GB_MSG_NONE);
}

// ---------------------------------------------------------------------------
// Line assembler

static char s_lines[8][128];
static int s_line_count;

static void collect_line(const char *line, void *context)
{
    (void)context;
    if (s_line_count < 8) {
        snprintf(s_lines[s_line_count], sizeof(s_lines[0]), "%s", line);
    }
    s_line_count++;
}

static void feed_text(line_assembler_t *a, const char *text)
{
    line_assembler_feed(a, (const uint8_t *)text, strlen(text), collect_line, NULL);
}

static void test_line_assembler(void)
{
    printf("line assembler\n");
    static line_assembler_t a;

    // One line split across several Bluetooth chunks.
    line_assembler_init(&a);
    s_line_count = 0;
    feed_text(&a, "\x10GB({\"t\":");
    feed_text(&a, "\"notify\",\"id\"");
    CHECK(s_line_count == 0);                    // not complete yet
    feed_text(&a, ":1})\n");
    CHECK(s_line_count == 1);
    CHECK_STR(s_lines[0], "\x10GB({\"t\":\"notify\",\"id\":1})");

    // Several lines in one chunk, and a partial one left over.
    s_line_count = 0;
    feed_text(&a, "one\ntwo\nthr");
    CHECK(s_line_count == 2);
    CHECK_STR(s_lines[0], "one");
    CHECK_STR(s_lines[1], "two");
    feed_text(&a, "ee\n");
    CHECK(s_line_count == 3);
    CHECK_STR(s_lines[2], "three");

    // A line longer than the limit is dropped whole; the next one is fine.
    s_line_count = 0;
    static char big[LINE_ASSEMBLER_MAX_LINE + 100];
    memset(big, 'x', sizeof(big));
    line_assembler_feed(&a, (const uint8_t *)big, sizeof(big), collect_line, NULL);
    feed_text(&a, "\nafter\n");
    CHECK(s_line_count == 1);
    CHECK_STR(s_lines[0], "after");
    CHECK(a.dropped == 1);

    // A line of exactly the limit still gets through.
    s_line_count = 0;
    memset(big, 'y', LINE_ASSEMBLER_MAX_LINE);
    line_assembler_feed(&a, (const uint8_t *)big, LINE_ASSEMBLER_MAX_LINE, collect_line, NULL);
    feed_text(&a, "\n");
    CHECK(s_line_count == 1);
}

// ---------------------------------------------------------------------------
int main(void)
{
    test_set_time();
    test_notify();
    test_string_encodings();
    test_truncation();
    test_garbage();
    test_line_assembler();

    printf("\n%d checks, %d failed\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
