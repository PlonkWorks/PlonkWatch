// Line assembler: Bluetooth delivers the phone's text in MTU-sized chunks that
// can split a line anywhere. This glues chunks back into whole lines.
//
// Pure C, no ESP-IDF: unit-tested on the PC (test/host).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Longest line we accept, in bytes. A notification body is at most 400
// characters, but escapes can make each one up to 6 bytes (\uNNNN), plus the
// other fields. Longer lines are dropped whole rather than half-parsed.
#define LINE_ASSEMBLER_MAX_LINE 4096

// Called for each complete line (NUL-terminated, without the '\n').
typedef void (*line_handler_t)(const char *line, void *context);

typedef struct {
    char   buffer[LINE_ASSEMBLER_MAX_LINE + 1];
    size_t length;
    bool   overflowed;     // the current line got too long: skip to its end
    unsigned dropped;      // how many lines were dropped for being too long
} line_assembler_t;

void line_assembler_init(line_assembler_t *assembler);

// Feed a chunk of received bytes; `handler` is called once per complete line.
void line_assembler_feed(line_assembler_t *assembler, const uint8_t *data, size_t length,
                         line_handler_t handler, void *context);
