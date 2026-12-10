#include "face_store.h"

#include <string.h>

#include "theme.h"

// A file that the build stored inside the firmware (EMBED_TXTFILES in
// apps/CMakeLists.txt). The linker names its first byte
// _binary_<file name>_start and the byte after its last one _binary_..._end.
#define EMBEDDED(symbol) \
    extern const char symbol##_start[] asm("_binary_" #symbol "_start"); \
    extern const char symbol##_end[] asm("_binary_" #symbol "_end")

EMBEDDED(workshop_json);
EMBEDDED(dial_json);
EMBEDDED(neon_json);

typedef struct {
    const char *id;      // saved in Settings: never rename one
    const char *name;    // the same as "name" in the file, so the list needs no parsing
    const char *start;
    const char *end;
} built_in_face_t;

// The first one is the face a new watch shows.
// Adding a built-in face: the file in faces/, a line in apps/CMakeLists.txt,
// an EMBEDDED() line above and a row here.
static const built_in_face_t FACES[] = {
    {"workshop", "Workshop", workshop_json_start, workshop_json_end},
    {"dial",     "Dial",     dial_json_start,     dial_json_end},
    {"neon",     "Neon",     neon_json_start,     neon_json_end},
};
#define FACE_COUNT (sizeof(FACES) / sizeof(FACES[0]))

void face_store_init(void)
{
    // Faces draw with the fonts the theme registers (watch_core/theme_fonts.c).
    theme_init();
}

size_t face_store_count(void)
{
    return FACE_COUNT;
}

const char *face_store_id(size_t index)
{
    return FACES[index % FACE_COUNT].id;
}

const char *face_store_name(size_t index)
{
    return FACES[index % FACE_COUNT].name;
}

size_t face_store_index_of(const char *face_id)
{
    for (size_t i = 0; i < FACE_COUNT; i++) {
        if (strcmp(FACES[i].id, face_id) == 0) {
            return i;
        }
    }
    return 0;
}

face_t *face_store_load(size_t index, char *error, size_t error_size)
{
    face_store_init();
    const built_in_face_t *entry = &FACES[index % FACE_COUNT];
    // EMBED_TXTFILES adds a terminating zero, which is not part of the JSON.
    return face_load(entry->start, (size_t)(entry->end - entry->start) - 1, error, error_size);
}
