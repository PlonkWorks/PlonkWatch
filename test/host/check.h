// Tiny test helpers shared by the host tests: CHECK, CHECK_STR, is_valid_utf8().
// Each test program includes this once and prints s_checks / s_failures at the end.
#pragma once

#include <stdio.h>
#include <string.h>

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
static inline int is_valid_utf8(const char *s)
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
