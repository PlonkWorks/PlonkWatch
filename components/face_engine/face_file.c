// face_file: reads a face file (JSON) into the engine's model.
//
// A face file is written by a person, so every refusal says what is wrong and
// where ("element 4 (text): unknown font \"dispaly\""). Nothing is guessed: a
// face with a mistake in it does not load, rather than loading half-right.

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "face_model.h"

// The only version of the format so far. A file must say "format": 1, so a
// later firmware can tell an old file from a new one.
#define FACE_FORMAT_VERSION 1

typedef struct {
    char name[20];
    lv_color_t color;
} named_color_t;

// What the reader carries around while it works through one file.
typedef struct {
    face_t *face;
    named_color_t colors[FACE_MAX_COLORS];
    int color_count;
    char *error;
    size_t error_size;
    bool failed;
} reader_t;

// Record why the file is refused. The first reason is kept: later ones are
// usually consequences of it.
static void fail(reader_t *reader, const char *format, ...)
{
    if (reader->failed) {
        return;
    }
    reader->failed = true;
    if (reader->error != NULL && reader->error_size > 0) {
        va_list args;
        va_start(args, format);
        vsnprintf(reader->error, reader->error_size, format, args);
        va_end(args);
    }
}

// --- Small readers ----------------------------------------------------------

static bool parse_hex_color(const char *text, lv_color_t *color)
{
    if (text[0] != '#' || strlen(text) != 7) {
        return false;
    }
    char *end = NULL;
    const unsigned long value = strtoul(text + 1, &end, 16);
    if (*end != '\0') {
        return false;
    }
    *color = lv_color_hex((uint32_t)value);
    return true;
}

// A color is "#rrggbb" or a name from the file's own "colors" list.
static bool read_color(reader_t *reader, const cJSON *item, const char *where, const char *key, lv_color_t *color)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(item, key);
    if (value == NULL) {
        return false;
    }
    if (!cJSON_IsString(value)) {
        fail(reader, "%s: \"%s\" must be a color name or \"#rrggbb\"", where, key);
        return false;
    }
    if (parse_hex_color(value->valuestring, color)) {
        return true;
    }
    for (int i = 0; i < reader->color_count; i++) {
        if (strcmp(reader->colors[i].name, value->valuestring) == 0) {
            *color = reader->colors[i].color;
            return true;
        }
    }
    fail(reader, "%s: unknown color \"%s\" (not \"#rrggbb\", and not in \"colors\")", where, value->valuestring);
    return false;
}

static int32_t read_number(reader_t *reader, const cJSON *item, const char *where, const char *key,
                           int32_t fallback, bool required)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(item, key);
    if (value == NULL) {
        if (required) {
            fail(reader, "%s: \"%s\" is missing", where, key);
        }
        return fallback;
    }
    if (!cJSON_IsNumber(value)) {
        fail(reader, "%s: \"%s\" must be a number", where, key);
        return fallback;
    }
    return (int32_t)value->valuedouble;
}

static bool read_flag(reader_t *reader, const cJSON *item, const char *where, const char *key)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(item, key);
    if (value == NULL) {
        return false;
    }
    if (!cJSON_IsBool(value)) {
        fail(reader, "%s: \"%s\" must be true or false", where, key);
        return false;
    }
    return cJSON_IsTrue(value);
}

// Copy a string value into `out`. Returns false (and leaves `out` alone) if absent.
static bool read_string(reader_t *reader, const cJSON *item, const char *where, const char *key,
                        char *out, size_t out_size)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(item, key);
    if (value == NULL) {
        return false;
    }
    if (!cJSON_IsString(value)) {
        fail(reader, "%s: \"%s\" must be text", where, key);
        return false;
    }
    if (strlen(value->valuestring) >= out_size) {
        fail(reader, "%s: \"%s\" is longer than %u characters", where, key, (unsigned)(out_size - 1));
        return false;
    }
    strcpy(out, value->valuestring);
    return true;
}

// Which of `names` is `text`? -1 if none.
static int find_name(const char *text, const char *const *names, int name_count)
{
    for (int i = 0; i < name_count; i++) {
        if (strcmp(text, names[i]) == 0) {
            return i;
        }
    }
    return -1;
}

static const char *const TYPE_NAMES[] = {"text", "rect", "circle", "line", "stripes", "arc", "hand", "group"};
static const char *const ANCHOR_NAMES[] = {"top_left", "top", "top_right", "left", "center", "right",
                                           "bottom_left", "bottom", "bottom_right"};
// In the order of face_condition_kind_t, after FACE_CONDITION_ALWAYS.
static const char *const CONDITION_NAMES[] = {"clock_12_hour", "clock_set", "phone_connected", "charging",
                                              "unread", "battery_low", "battery_critical"};
static const char *const SOURCE_NAMES[] = {"battery", "second", "minute", "hour"};
#define COUNT_OF(array) ((int)(sizeof(array) / sizeof((array)[0])))

// A condition is a name from CONDITION_NAMES, optionally with "!" in front for "not".
static void read_condition(reader_t *reader, const cJSON *item, const char *where, const char *key,
                           face_condition_t *condition)
{
    char text[24];
    condition->kind = FACE_CONDITION_ALWAYS;
    condition->negated = false;
    if (!read_string(reader, item, where, key, text, sizeof(text))) {
        return;
    }
    const char *name = text;
    if (name[0] == '!') {
        condition->negated = true;
        name++;
    }
    const int index = find_name(name, CONDITION_NAMES, COUNT_OF(CONDITION_NAMES));
    if (index < 0) {
        fail(reader, "%s: unknown condition \"%s\"", where, text);
        return;
    }
    condition->kind = (face_condition_kind_t)(index + 1);
}

// Every {token} in a text must be one the engine knows: a typo is caught when
// the face is loaded, not discovered on the wrist.
static void check_tokens(reader_t *reader, const char *where, const char *text)
{
    const char *cursor = text;
    while ((cursor = strchr(cursor, '{')) != NULL) {
        const char *close = strchr(cursor, '}');
        if (close == NULL) {
            fail(reader, "%s: \"{\" without \"}\" in \"%s\"", where, text);
            return;
        }
        if (!face_text_token_known(cursor + 1, (size_t)(close - cursor - 1))) {
            fail(reader, "%s: unknown token \"%.*s\"", where, (int)(close - cursor + 1), cursor);
            return;
        }
        cursor = close + 1;
    }
}

// --- Elements ---------------------------------------------------------------

static void read_states(reader_t *reader, const cJSON *item, const char *where, face_element_t *element)
{
    const cJSON *states = cJSON_GetObjectItemCaseSensitive(item, "states");
    if (states == NULL) {
        return;
    }
    if (!cJSON_IsArray(states) || cJSON_GetArraySize(states) > FACE_MAX_STATES) {
        fail(reader, "%s: \"states\" must be a list of at most %d", where, FACE_MAX_STATES);
        return;
    }
    const cJSON *entry = NULL;
    cJSON_ArrayForEach(entry, states) {
        face_state_t *state = &element->states[element->state_count++];
        read_condition(reader, entry, where, "when", &state->when);
        if (state->when.kind == FACE_CONDITION_ALWAYS && !reader->failed) {
            fail(reader, "%s: a state needs a \"when\"", where);
        }
        state->has_color = read_color(reader, entry, where, "color", &state->color);
        state->has_text = read_string(reader, entry, where, "text", state->text, sizeof(state->text));
        if (state->has_text) {
            check_tokens(reader, where, state->text);
            element->uses_seconds |= face_text_uses_seconds(state->text);
        }
        state->hidden = read_flag(reader, entry, where, "hidden");
    }
}

static void read_points(reader_t *reader, const cJSON *item, const char *where, face_element_t *element)
{
    const cJSON *points = cJSON_GetObjectItemCaseSensitive(item, "points");
    const int count = cJSON_IsArray(points) ? cJSON_GetArraySize(points) : 0;
    if (count < 2 || count > FACE_MAX_LINE_POINTS) {
        fail(reader, "%s: \"points\" must be a list of 2 to %d [x, y] pairs", where, FACE_MAX_LINE_POINTS);
        return;
    }
    const cJSON *point = NULL;
    cJSON_ArrayForEach(point, points) {
        const cJSON *px = cJSON_GetArrayItem(point, 0);
        const cJSON *py = cJSON_GetArrayItem(point, 1);
        if (!cJSON_IsArray(point) || cJSON_GetArraySize(point) != 2 || !cJSON_IsNumber(px) || !cJSON_IsNumber(py)) {
            fail(reader, "%s: each point must be [x, y]", where);
            return;
        }
        element->points[element->point_count].x = (lv_value_precise_t)px->valuedouble;
        element->points[element->point_count].y = (lv_value_precise_t)py->valuedouble;
        element->point_count++;
    }
}

static void read_elements(reader_t *reader, const cJSON *list, int parent);

static void read_element(reader_t *reader, const cJSON *item, int parent)
{
    face_t *face = reader->face;
    if (face->element_count >= FACE_MAX_ELEMENTS) {
        fail(reader, "more than %d elements", FACE_MAX_ELEMENTS);
        return;
    }
    const int index = face->element_count++;
    face_element_t *element = &face->elements[index];
    memset(element, 0, sizeof(*element));
    element->parent = (int16_t)parent;

    char type_name[12] = "";
    char where[40];
    snprintf(where, sizeof(where), "element %d", index + 1);
    if (!cJSON_IsObject(item) || !read_string(reader, item, where, "type", type_name, sizeof(type_name))) {
        fail(reader, "%s: needs a \"type\"", where);
        return;
    }
    const int type = find_name(type_name, TYPE_NAMES, COUNT_OF(TYPE_NAMES));
    if (type < 0) {
        fail(reader, "%s: unknown type \"%s\"", where, type_name);
        return;
    }
    element->type = (face_element_type_t)type;
    snprintf(where, sizeof(where), "element %d (%s)", index + 1, type_name);

    // What every element has.
    element->x = read_number(reader, item, where, "x", 0, true);
    element->y = read_number(reader, item, where, "y", 0, true);
    element->has_color = read_color(reader, item, where, "color", &element->color);
    const int32_t opacity_percent = read_number(reader, item, where, "opacity", 100, false);
    if (opacity_percent < 0 || opacity_percent > 100) {
        fail(reader, "%s: \"opacity\" is a percentage, 0 to 100", where);
    }
    element->opacity = (uint8_t)(opacity_percent * 255 / 100);
    read_condition(reader, item, where, "show_when", &element->show_when);

    // Circles, arcs and hands are placed by their centre; everything else by
    // its top-left corner, unless the file says otherwise.
    const bool centred = type == FACE_ELEMENT_CIRCLE || type == FACE_ELEMENT_ARC || type == FACE_ELEMENT_HAND;
    element->anchor = centred ? FACE_ANCHOR_CENTER : FACE_ANCHOR_TOP_LEFT;
    char anchor_name[16];
    if (read_string(reader, item, where, "anchor", anchor_name, sizeof(anchor_name))) {
        const int anchor = find_name(anchor_name, ANCHOR_NAMES, COUNT_OF(ANCHOR_NAMES));
        if (anchor < 0) {
            fail(reader, "%s: unknown anchor \"%s\"", where, anchor_name);
        } else if (type == FACE_ELEMENT_LINE || type == FACE_ELEMENT_HAND) {
            fail(reader, "%s: a %s has no \"anchor\"", where, type_name);
        } else {
            element->anchor = (face_anchor_t)anchor;
        }
    }

    switch (element->type) {
    case FACE_ELEMENT_TEXT:
        if (!read_string(reader, item, where, "text", element->text, sizeof(element->text))) {
            fail(reader, "%s: needs \"text\"", where);
        }
        check_tokens(reader, where, element->text);
        element->uses_seconds = face_text_uses_seconds(element->text);
        strcpy(element->font_family, "label");
        read_string(reader, item, where, "font", element->font_family, sizeof(element->font_family));
        if (!reader->failed && !face_fonts_family_known(element->font_family)) {
            fail(reader, "%s: unknown font \"%s\"", where, element->font_family);
        }
        element->font_size = read_number(reader, item, where, "size", 24, false);
        if (element->font_size < 8 || element->font_size > 240) {
            fail(reader, "%s: \"size\" must be 8 to 240 pixels", where);
        }
        element->letter_spacing = read_number(reader, item, where, "letter_spacing", 0, false);
        element->uppercase = read_flag(reader, item, where, "uppercase");
        if (!element->has_color) {
            fail(reader, "%s: needs a \"color\"", where);
        }
        break;

    case FACE_ELEMENT_RECT:
    case FACE_ELEMENT_STRIPES:
    case FACE_ELEMENT_GROUP:
        element->width = read_number(reader, item, where, "width", 0, true);
        element->height = read_number(reader, item, where, "height", 0, true);
        element->radius = read_number(reader, item, where, "radius", 0, false);
        if (element->type == FACE_ELEMENT_STRIPES) {
            element->pitch = read_number(reader, item, where, "pitch", 0, true);
            element->thickness = read_number(reader, item, where, "thickness", 0, true);
            element->vertical = read_flag(reader, item, where, "vertical");
            if (!reader->failed && (element->thickness < 1 || element->pitch <= element->thickness)) {
                fail(reader, "%s: \"pitch\" must be larger than \"thickness\"", where);
            }
            if (!element->has_color) {
                fail(reader, "%s: needs a \"color\"", where);
            }
        }
        break;

    case FACE_ELEMENT_CIRCLE:
        element->width = read_number(reader, item, where, "diameter", 0, true);
        element->height = element->width;
        break;

    case FACE_ELEMENT_LINE:
        read_points(reader, item, where, element);
        element->line_width = read_number(reader, item, where, "width", 2, false);
        if (!element->has_color) {
            fail(reader, "%s: needs a \"color\"", where);
        }
        break;

    case FACE_ELEMENT_ARC:
    case FACE_ELEMENT_HAND: {
        char source_name[12] = "";
        read_string(reader, item, where, "source", source_name, sizeof(source_name));
        const int source = find_name(source_name, SOURCE_NAMES, COUNT_OF(SOURCE_NAMES));
        if (source < 0) {
            fail(reader, "%s: \"source\" must be battery, second, minute or hour", where);
        }
        element->source = (face_source_t)(source < 0 ? 0 : source);
        element->uses_seconds = element->source == FACE_SOURCE_SECOND;
        element->line_width = read_number(reader, item, where, "width", 6, false);
        if (!element->has_color) {
            fail(reader, "%s: needs a \"color\"", where);
        }
        if (element->type == FACE_ELEMENT_ARC) {
            element->width = read_number(reader, item, where, "diameter", 0, true);
            element->height = element->width;
            element->start_angle = read_number(reader, item, where, "start_angle", 0, false);
            element->sweep_angle = read_number(reader, item, where, "sweep_angle", 360, false);
            if (element->sweep_angle < 1 || element->sweep_angle > 360) {
                fail(reader, "%s: \"sweep_angle\" must be 1 to 360 degrees", where);
            }
            element->has_track = read_color(reader, item, where, "track_color", &element->track_color);
        } else {
            element->length = read_number(reader, item, where, "length", 0, true);
            element->tail = read_number(reader, item, where, "tail", 0, false);
        }
        break;
    }
    }

    // An outline, for the shapes that can have one.
    const cJSON *border = cJSON_GetObjectItemCaseSensitive(item, "border");
    if (border != NULL) {
        if (element->type != FACE_ELEMENT_RECT && element->type != FACE_ELEMENT_CIRCLE) {
            fail(reader, "%s: only a rect or a circle has a \"border\"", where);
        } else if (!read_color(reader, border, where, "color", &element->border_color)) {
            fail(reader, "%s: \"border\" needs a \"color\"", where);
        }
        element->border_width = read_number(reader, border, where, "width", 2, false);
    }
    if ((element->type == FACE_ELEMENT_RECT || element->type == FACE_ELEMENT_CIRCLE) &&
        !element->has_color && element->border_width == 0) {
        fail(reader, "%s: needs a \"color\", a \"border\", or both", where);
    }

    read_states(reader, item, where, element);
    face->shows_seconds |= element->uses_seconds;

    if (element->type == FACE_ELEMENT_GROUP) {
        if (parent >= 0) {
            fail(reader, "%s: a group can't sit inside another group", where);
            return;
        }
        const cJSON *children = cJSON_GetObjectItemCaseSensitive(item, "elements");
        if (!cJSON_IsArray(children)) {
            fail(reader, "%s: needs an \"elements\" list", where);
            return;
        }
        read_elements(reader, children, index);
    }
}

static void read_elements(reader_t *reader, const cJSON *list, int parent)
{
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, list) {
        read_element(reader, item, parent);
        if (reader->failed) {
            return;
        }
    }
}

// The file's own palette: "colors": {"copper": "#ff8a4b", ...}
static void read_palette(reader_t *reader, const cJSON *root)
{
    const cJSON *colors = cJSON_GetObjectItemCaseSensitive(root, "colors");
    if (colors == NULL) {
        return;
    }
    if (!cJSON_IsObject(colors)) {
        fail(reader, "\"colors\" must be a list of names and \"#rrggbb\" values");
        return;
    }
    const cJSON *entry = NULL;
    cJSON_ArrayForEach(entry, colors) {
        if (reader->color_count >= FACE_MAX_COLORS) {
            fail(reader, "more than %d colors", FACE_MAX_COLORS);
            return;
        }
        named_color_t *slot = &reader->colors[reader->color_count];
        if (!cJSON_IsString(entry) || !parse_hex_color(entry->valuestring, &slot->color) ||
            strlen(entry->string) >= sizeof(slot->name)) {
            fail(reader, "color \"%s\" must be \"#rrggbb\" (and its name under %u characters)",
                 entry->string, (unsigned)sizeof(slot->name));
            return;
        }
        strcpy(slot->name, entry->string);
        reader->color_count++;
    }
}

face_t *face_load(const char *json, size_t json_length, char *error, size_t error_size)
{
    reader_t reader = {.error = error, .error_size = error_size};
    if (error != NULL && error_size > 0) {
        error[0] = '\0';
    }

    cJSON *root = cJSON_ParseWithLength(json, json_length);
    if (root == NULL) {
        fail(&reader, "not valid JSON");
        return NULL;
    }
    face_t *face = calloc(1, sizeof(face_t));
    if (face == NULL) {
        fail(&reader, "out of memory");
        cJSON_Delete(root);
        return NULL;
    }
    reader.face = face;

    if (read_number(&reader, root, "face", "format", 0, true) != FACE_FORMAT_VERSION && !reader.failed) {
        fail(&reader, "\"format\" must be %d", FACE_FORMAT_VERSION);
    }
    if (!read_string(&reader, root, "face", "name", face->name, sizeof(face->name)) || face->name[0] == '\0') {
        fail(&reader, "the face needs a \"name\"");
    }
    read_palette(&reader, root);
    face->background = lv_color_black();   // black pixels are off on an AMOLED: the default costs nothing
    read_color(&reader, root, "face", "background", &face->background);

    const cJSON *elements = cJSON_GetObjectItemCaseSensitive(root, "elements");
    if (!cJSON_IsArray(elements) || cJSON_GetArraySize(elements) == 0) {
        fail(&reader, "the face needs an \"elements\" list");
    } else {
        read_elements(&reader, elements, -1);
    }

    cJSON_Delete(root);
    if (reader.failed) {
        free(face);
        return NULL;
    }
    return face;
}

const char *face_name(const face_t *face)
{
    return face->name;
}

bool face_shows_seconds(const face_t *face)
{
    return face->shows_seconds;
}

void face_free(face_t *face)
{
    free(face);
}
