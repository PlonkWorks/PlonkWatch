// face_fonts: fonts for faces, at any size, rendered from TrueType files.
//
// A face file asks for a family and a pixel size ("display" at 150). LVGL's
// tiny_ttf draws the glyphs from the TrueType data on demand and keeps the
// ones in use in a cache, so a face only pays for the characters it shows.
// Two elements that ask for the same family and size share one font.
//
// The family "symbols" is different: it is LVGL's own icon glyphs (Bluetooth,
// bell, charge), which exist only in the built-in Montserrat sizes.

#include <string.h>

#include "face_model.h"

#define MAX_FAMILIES     6
#define MAX_OPEN_FONTS   16   // distinct (family, size) pairs on one face

// How many glyphs one font keeps drawn. A face shows digits and a few letters,
// but the UI's body font shows whole sentences: with too few, a scrolling
// list would render the same letters over and over.
#define GLYPH_CACHE_COUNT 128

#define SYMBOLS_FAMILY "symbols"

typedef struct {
    char name[16];
    const void *data;
    size_t size;
} family_t;

typedef struct {
    int family;        // index into s_families
    int32_t size;
    lv_font_t *font;
    int users;
} open_font_t;

static family_t s_families[MAX_FAMILIES];
static int s_family_count;
static open_font_t s_open[MAX_OPEN_FONTS];

static int find_family(const char *family)
{
    for (int i = 0; i < s_family_count; i++) {
        if (strcmp(s_families[i].name, family) == 0) {
            return i;
        }
    }
    return -1;
}

void face_fonts_register(const char *family, const void *ttf_data, size_t ttf_size)
{
    if (find_family(family) >= 0) {
        return;   // already registered: the first registration stands
    }
    if (s_family_count >= MAX_FAMILIES || strlen(family) >= sizeof(s_families[0].name)) {
        return;
    }
    family_t *slot = &s_families[s_family_count++];
    strcpy(slot->name, family);
    slot->data = ttf_data;
    slot->size = ttf_size;
}

bool face_fonts_family_known(const char *family)
{
    return strcmp(family, SYMBOLS_FAMILY) == 0 || find_family(family) >= 0;
}

// The built-in icon font closest to `size`.
static lv_font_t *symbols_font(int32_t size)
{
    if (size >= 36) {
        return (lv_font_t *)&lv_font_montserrat_48;
    }
    if (size >= 20) {
        return (lv_font_t *)&lv_font_montserrat_24;
    }
    return (lv_font_t *)&lv_font_montserrat_16;
}

lv_font_t *face_fonts_create(const char *family, int32_t size)
{
    if (strcmp(family, SYMBOLS_FAMILY) == 0) {
        return symbols_font(size);
    }
    const int family_index = find_family(family);
    if (family_index < 0) {
        return NULL;
    }
    open_font_t *free_slot = NULL;
    for (int i = 0; i < MAX_OPEN_FONTS; i++) {
        if (s_open[i].users > 0 && s_open[i].family == family_index && s_open[i].size == size) {
            s_open[i].users++;
            return s_open[i].font;
        }
        if (s_open[i].users == 0 && free_slot == NULL) {
            free_slot = &s_open[i];
        }
    }
    if (free_slot == NULL) {
        return NULL;
    }
    lv_font_t *font = lv_tiny_ttf_create_data_ex(s_families[family_index].data, s_families[family_index].size,
                                                 size, LV_FONT_KERNING_NORMAL, GLYPH_CACHE_COUNT);
    if (font == NULL) {
        return NULL;
    }
    free_slot->family = family_index;
    free_slot->size = size;
    free_slot->font = font;
    free_slot->users = 1;
    return font;
}

void face_fonts_release(lv_font_t *font)
{
    for (int i = 0; i < MAX_OPEN_FONTS; i++) {
        if (s_open[i].users > 0 && s_open[i].font == font) {
            if (--s_open[i].users == 0) {
                lv_tiny_ttf_destroy(font);
                s_open[i].font = NULL;
            }
            return;
        }
    }
    // Not in the table: a built-in symbols font, which is never freed.
}
