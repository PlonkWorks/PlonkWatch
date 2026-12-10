#include "line_assembler.h"

#include <string.h>

void line_assembler_init(line_assembler_t *assembler)
{
    memset(assembler, 0, sizeof(*assembler));
}

void line_assembler_feed(line_assembler_t *assembler, const uint8_t *data, size_t length,
                         line_handler_t handler, void *context)
{
    for (size_t i = 0; i < length; i++) {
        const uint8_t byte = data[i];

        if (byte == '\n') {
            if (assembler->overflowed) {
                assembler->dropped++;             // a too-long line ends here: drop it
            } else {
                assembler->buffer[assembler->length] = '\0';
                handler(assembler->buffer, context);
            }
            assembler->length = 0;
            assembler->overflowed = false;
            continue;
        }

        if (assembler->overflowed) {
            continue;                             // still inside a too-long line
        }
        if (assembler->length == LINE_ASSEMBLER_MAX_LINE) {
            assembler->overflowed = true;         // drop this line when it ends
            continue;
        }
        assembler->buffer[assembler->length++] = (char)byte;
    }
}
