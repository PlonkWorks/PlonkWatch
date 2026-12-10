// Host-side unit tests for the notifications component's pure-C parts: the
// notification store and the display-text cleaner. Runs on the PC.
//
//   make -C test/host        (builds and runs; exit code 0 = all passed)
//
// NOTE on writing non-ASCII text here: every special character is a named
// macro built from \x byte escapes (e.g. E_ACUTE). A \x escape swallows ANY
// following hex digit, so "\xC3\xA9e" would be wrong; macros joined to other
// strings ("caf" E_ACUTE) avoid that trap, and no tool can mangle them.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "display_text.h"
#include "notification_store.h"

// UTF-8 for the characters used below.
#define E_ACUTE      "\xC3\xA9"           // é  U+00E9
#define AE_CAPITAL   "\xC3\x86"           // Æ  U+00C6
#define SHARP_S      "\xC3\x9F"           // ß  U+00DF
#define NBSP         "\xC2\xA0"           //    U+00A0 no-break space
#define DEGREE       "\xC2\xB0"           // °  U+00B0
#define RSQUO        "\xE2\x80\x99"       // ’  U+2019 (the usual phone apostrophe)
#define LDQUO        "\xE2\x80\x9C"       // “  U+201C
#define RDQUO        "\xE2\x80\x9D"       // ”  U+201D
#define EM_DASH      "\xE2\x80\x94"       // —  U+2014
#define ELLIPSIS     "\xE2\x80\xA6"       // …  U+2026
#define ZWJ          "\xE2\x80\x8D"       //    U+200D zero-width joiner
#define VS16         "\xEF\xB8\x8F"       //    U+FE0F "show as emoji"
#define HEART        "\xE2\x9D\xA4"       // ❤  U+2764
#define PILE_OF_POO  "\xF0\x9F\x92\xA9"   // U+1F4A9
#define THUMBS_UP    "\xF0\x9F\x91\x8D"   // U+1F44D
#define SKIN_TONE    "\xF0\x9F\x8F\xBD"   // U+1F3FD medium skin tone

static char s_out[256];

// The two fonts we pretend to have.
static bool ascii_only(uint32_t codepoint, void *context)
{
    return false;   // never asked about ASCII
}
static bool has_latin1_and_quotes(uint32_t codepoint, void *context)
{
    return (codepoint >= 0xA0 && codepoint <= 0xFF) || codepoint == 0x2019;
}

static const char *one_line(const char *text)
{
    display_text_prepare(s_out, sizeof(s_out), text, DISPLAY_TEXT_ONE_LINE, ascii_only, NULL);
    return s_out;
}
static const char *keep_lines(const char *text)
{
    display_text_prepare(s_out, sizeof(s_out), text, DISPLAY_TEXT_KEEP_LINES, ascii_only, NULL);
    return s_out;
}

// ---------------------------------------------------------------------------
static void test_display_text_stand_ins(void)
{
    printf("display text: stand-ins for characters the font lacks\n");
    CHECK_STR(one_line("Plain ASCII, unchanged!"), "Plain ASCII, unchanged!");
    CHECK_STR(one_line("I" RSQUO "m here"), "I'm here");
    CHECK_STR(one_line(LDQUO "Hi" RDQUO), "\"Hi\"");
    CHECK_STR(one_line("caf" E_ACUTE), "cafe");
    CHECK_STR(one_line(AE_CAPITAL "sop, Stra" SHARP_S "e"), "AEsop, Strasse");
    CHECK_STR(one_line("Wait" EM_DASH "what" ELLIPSIS), "Wait-what...");
    CHECK_STR(one_line("21" DEGREE "C"), "21degC");

    // If the font HAS the character, it's kept as-is.
    display_text_prepare(s_out, sizeof(s_out), "caf" E_ACUTE " I" RSQUO "m 21" DEGREE, DISPLAY_TEXT_ONE_LINE,
                         has_latin1_and_quotes, NULL);
    CHECK_STR(s_out, "caf" E_ACUTE " I" RSQUO "m 21" DEGREE);

    // A NULL callback means "ASCII only".
    display_text_prepare(s_out, sizeof(s_out), "caf" E_ACUTE, DISPLAY_TEXT_ONE_LINE, NULL, NULL);
    CHECK_STR(s_out, "cafe");
}

static void test_display_text_emoji(void)
{
    printf("display text: emoji\n");
    // No stand-in: kept, so LVGL draws its placeholder box.
    CHECK_STR(one_line("lol " PILE_OF_POO), "lol " PILE_OF_POO);
    // Invisible helpers are dropped, or each would draw an extra box.
    CHECK_STR(one_line(HEART VS16), HEART);
    CHECK_STR(one_line(THUMBS_UP SKIN_TONE), THUMBS_UP);
    CHECK_STR(one_line("a" ZWJ "b"), "ab");
    CHECK(is_valid_utf8(one_line(PILE_OF_POO THUMBS_UP SKIN_TONE HEART VS16)));
}

static void test_display_text_whitespace(void)
{
    printf("display text: whitespace\n");
    // One line: breaks, tabs and runs of spaces become single spaces.
    CHECK_STR(one_line("Hi\nthere\r\n\tyou   all"), "Hi there you all");
    CHECK_STR(one_line("a" NBSP " b"), "a b");
    // Keep lines: line breaks stay, \r goes, tabs become spaces.
    CHECK_STR(keep_lines("Hi\r\nthere\tyou"), "Hi\nthere you");
    // Both trim leading and trailing spaces and line breaks.
    CHECK_STR(keep_lines("  \n hello \n "), "hello");
    CHECK_STR(one_line("\n\n  hello  \n"), "hello");
    CHECK_STR(one_line(NBSP "x" NBSP), "x");
    // Other control characters are dropped.
    CHECK_STR(one_line("a\x01" "b\x7F" "c"), "abc");
}

static void test_display_text_edges(void)
{
    printf("display text: invalid input, small buffers\n");
    CHECK_STR(one_line("a\xFF" "b"), "a?b");
    CHECK_STR(one_line("x\xE2\x80"), "x??");        // a character cut off mid-way
    CHECK_STR(one_line(""), "");

    display_text_prepare(s_out, sizeof(s_out), NULL, DISPLAY_TEXT_ONE_LINE, ascii_only, NULL);
    CHECK_STR(s_out, "");

    // Too long: cut between characters, never inside one.
    char small[6];
    display_text_prepare(small, sizeof(small), "caf" E_ACUTE E_ACUTE, DISPLAY_TEXT_ONE_LINE,
                         has_latin1_and_quotes, NULL);
    CHECK_STR(small, "caf" E_ACUTE);
    CHECK(is_valid_utf8(small));

    // A stand-in that doesn't fit whole is left out whole.
    display_text_prepare(small, sizeof(small), "abc" ELLIPSIS, DISPLAY_TEXT_ONE_LINE, ascii_only, NULL);
    CHECK_STR(small, "abc");

    char one_byte[1] = { 'x' };
    display_text_prepare(one_byte, sizeof(one_byte), "hello", DISPLAY_TEXT_ONE_LINE, ascii_only, NULL);
    CHECK(one_byte[0] == '\0');
}

// ---------------------------------------------------------------------------
static notification_store_t s_store;   // ~31 KB: keep it off the stack

static void test_store_basics(void)
{
    printf("store: add, order, update, remove\n");
    notification_store_init(&s_store);
    CHECK(notification_store_count(&s_store) == 0);
    CHECK(notification_store_at(&s_store, 0) == NULL);

    CHECK(notification_store_put(&s_store, 101, 1000, "Signal", "Becky", "Dinner?") == NOTIFICATION_STORE_ADDED);
    CHECK(notification_store_put(&s_store, 102, 1001, "Gmail", "Bank", "Statement") == NOTIFICATION_STORE_ADDED);
    CHECK(notification_store_put(&s_store, 103, 1002, "SMS", "Mum", "Call me") == NOTIFICATION_STORE_ADDED);
    CHECK(notification_store_count(&s_store) == 3);
    CHECK(notification_store_unread_count(&s_store) == 3);

    // Newest first.
    CHECK(notification_store_at(&s_store, 0)->id == 103);
    CHECK(notification_store_at(&s_store, 1)->id == 102);
    CHECK(notification_store_at(&s_store, 2)->id == 101);
    CHECK_STR(notification_store_at(&s_store, 2)->app, "Signal");
    CHECK_STR(notification_store_at(&s_store, 2)->title, "Becky");
    CHECK_STR(notification_store_at(&s_store, 2)->body, "Dinner?");
    CHECK(notification_store_at(&s_store, 2)->received == 1000);
    CHECK(notification_store_at(&s_store, 3) == NULL);

    // Same ID again (a second message in that chat): replaced, moved to the top, unread.
    notification_store_mark_all_read(&s_store);
    CHECK(notification_store_unread_count(&s_store) == 0);
    CHECK(notification_store_put(&s_store, 101, 1003, "Signal", "Becky", "Dinner? 7pm") == NOTIFICATION_STORE_UPDATED);
    CHECK(notification_store_count(&s_store) == 3);
    CHECK(notification_store_at(&s_store, 0)->id == 101);
    CHECK_STR(notification_store_at(&s_store, 0)->body, "Dinner? 7pm");
    CHECK(notification_store_at(&s_store, 0)->unread);
    CHECK(notification_store_unread_count(&s_store) == 1);
    CHECK(notification_store_at(&s_store, 1)->id == 103);
    CHECK(notification_store_at(&s_store, 2)->id == 102);

    // Remove from the middle: the order of the rest is kept.
    CHECK(notification_store_remove(&s_store, 103));
    CHECK(!notification_store_remove(&s_store, 103));    // already gone
    CHECK(!notification_store_remove(&s_store, 999));    // never there
    CHECK(notification_store_count(&s_store) == 2);
    CHECK(notification_store_at(&s_store, 0)->id == 101);
    CHECK(notification_store_at(&s_store, 1)->id == 102);

    // NULL text is stored as empty.
    notification_store_put(&s_store, 104, 0, NULL, NULL, NULL);
    CHECK_STR(notification_store_at(&s_store, 0)->app, "");
    CHECK_STR(notification_store_at(&s_store, 0)->title, "");
    CHECK_STR(notification_store_at(&s_store, 0)->body, "");
}

static void test_store_full(void)
{
    printf("store: when full, the oldest goes\n");
    notification_store_init(&s_store);
    const int extra = 5;
    for (int id = 0; id < NOTIFICATION_STORE_CAPACITY + extra; id++) {
        notification_store_put(&s_store, id, id, "App", "Title", "Body");
    }
    CHECK(notification_store_count(&s_store) == NOTIFICATION_STORE_CAPACITY);
    CHECK(notification_store_at(&s_store, 0)->id == NOTIFICATION_STORE_CAPACITY + extra - 1);  // newest
    CHECK(notification_store_at(&s_store, NOTIFICATION_STORE_CAPACITY - 1)->id == extra);      // oldest kept

    // Updating one while full doesn't drop anything.
    CHECK(notification_store_put(&s_store, extra, 0, "App", "Title", "New body") == NOTIFICATION_STORE_UPDATED);
    CHECK(notification_store_count(&s_store) == NOTIFICATION_STORE_CAPACITY);
    CHECK(notification_store_at(&s_store, 0)->id == extra);
    CHECK(notification_store_at(&s_store, NOTIFICATION_STORE_CAPACITY - 1)->id == extra + 1);
}

static void test_store_long_text(void)
{
    printf("store: long text is cut at a character boundary\n");
    notification_store_init(&s_store);

    // 300 x "é" (600 bytes) into a 256-byte title: 127 whole characters fit.
    static char long_title[700];
    long_title[0] = '\0';
    for (int i = 0; i < 300; i++) {
        strcat(long_title, E_ACUTE);
    }
    notification_store_put(&s_store, 1, 0, "App", long_title, "");
    const notification_t *stored = notification_store_at(&s_store, 0);
    CHECK(strlen(stored->title) == 254);
    CHECK(is_valid_utf8(stored->title));

    // notification_copy_text on its own.
    char dest[4];
    notification_copy_text(dest, sizeof(dest), "ab" E_ACUTE);   // 4 bytes + NUL won't fit
    CHECK_STR(dest, "ab");
    notification_copy_text(dest, sizeof(dest), "abc");         // exact fit
    CHECK_STR(dest, "abc");
    notification_copy_text(dest, sizeof(dest), "a" E_ACUTE);    // 3 bytes: fits
    CHECK_STR(dest, "a" E_ACUTE);
}

int main(void)
{
    test_display_text_stand_ins();
    test_display_text_emoji();
    test_display_text_whitespace();
    test_display_text_edges();
    test_store_basics();
    test_store_full();
    test_store_long_text();

    printf("\n%d checks, %d failed\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
