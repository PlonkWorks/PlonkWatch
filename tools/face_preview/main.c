// face_preview: draw a watch face on the PC and save it as a PNG.
//
//   face_preview <face.json> <out.png> [scene]
//   face_preview --ui launcher|kit <out.png>      the rest of the UI (theme.c)
//
// A scene is the moment the face is shown at:
//   day        10:08:36 on a Saturday, battery 82 %, phone connected  (the default)
//   night      23:47, 24-hour clock, 3 unread notifications
//   low        battery 8 %, phone not connected
//   charging   on the charger at 41 %
//   unset      the clock has never been set
//
// The fonts are read from assets/fonts/ in the repo (the watch has the same
// files built in), so run it from anywhere inside the repo checkout.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "face_engine.h"
#include "launcher.h"
#include "lvgl.h"
#include "theme.h"
#include "watch_app.h"

// The watch's screen (docs/hardware.md).
#define SCREEN_WIDTH   410
#define SCREEN_HEIGHT  502
// The glass has rounded corners. The preview blacks them out, so a face
// author sees what the wearer sees. (Measured by eye on the watch: about this.)
#define CORNER_RADIUS  62

#ifndef FONT_DIR
#define FONT_DIR "assets/fonts"
#endif

static uint32_t s_pixels[SCREEN_WIDTH * SCREEN_HEIGHT];   // XRGB8888, what LVGL draws into

static void on_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;   // LVGL drew straight into s_pixels: nothing to copy
    lv_display_flush_ready(display);
}

// Read a whole file. The caller keeps the memory (fonts must outlive the face).
static void *read_file(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "can't open %s\n", path);
        return NULL;
    }
    fseek(file, 0, SEEK_END);
    *size = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    void *data = malloc(*size + 1);
    if (data == NULL || fread(data, 1, *size, file) != *size) {
        fprintf(stderr, "can't read %s\n", path);
        fclose(file);
        return NULL;
    }
    ((char *)data)[*size] = '\0';
    fclose(file);
    return data;
}

static const char *repo_dir(void);

static void register_font(const char *family, const char *file_name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s/%s", repo_dir(), FONT_DIR, file_name);
    size_t size = 0;
    void *data = read_file(path, &size);
    if (data == NULL) {
        exit(1);
    }
    face_fonts_register(family, data, size);
}

// The PC's version of watch_core/theme_fonts.c: the same three families, from
// the same files, read from disk instead of from the firmware image.
void theme_fonts_register(void)
{
    register_font("display", "Jost-700-Bold.ttf");
    register_font("label", "Jost-600-Semi.ttf");
    register_font("mono", "IBMPlexMono-Medium.ttf");
}

// --- The rest of the UI -----------------------------------------------------
//
// The launcher is the watch's real one (watch_core/launcher.c). The "kit" is a
// screen with one of everything theme.h offers, laid out as the Settings and
// Notifications apps lay theirs out, to judge the look without flashing.

void app_manager_open(const watch_app_t *app)   // what a tap on a launcher row would call
{
    (void)app;
}

static void add_kit_row(lv_obj_t *list, const char *name, const char *hint, const char *value, bool switch_on)
{
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_add_style(row, theme_style_card(), 0);
    lv_obj_set_style_pad_all(row, THEME_SPACE_M, 0);
    lv_obj_set_style_pad_column(row, THEME_SPACE_M, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *text = lv_obj_create(row);
    lv_obj_remove_style_all(text);
    lv_obj_set_height(text, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *name_label = lv_label_create(text);
    lv_label_set_text(name_label, name);
    theme_text_font(name_label, THEME_FONT_BODY);
    theme_text_role(name_label, THEME_ROLE_TEXT);
    lv_obj_t *hint_label = lv_label_create(text);
    lv_label_set_text(hint_label, hint);
    theme_text_font(hint_label, THEME_FONT_SMALL);
    theme_text_role(hint_label, THEME_ROLE_MUTED);

    if (value != NULL) {
        lv_obj_t *value_label = lv_label_create(row);
        lv_label_set_text(value_label, value);
        theme_text_font(value_label, THEME_FONT_VALUE);
        theme_text_role(value_label, THEME_ROLE_BRAND);
    } else {
        lv_obj_t *switch_obj = lv_switch_create(row);
        theme_skin_switch(switch_obj);
        if (switch_on) {
            lv_obj_add_state(switch_obj, LV_STATE_CHECKED);
        }
    }
}

static void add_kit_button(lv_obj_t *parent, const char *text, theme_role_t role)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_height(button, 64);
    lv_obj_set_flex_grow(button, 1);
    lv_obj_add_style(button, theme_style_tile(role), 0);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    theme_text_role(label, THEME_ROLE_TEXT);
    lv_obj_center(label);
}

static void build_kit(lv_obj_t *screen)
{
    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS " Settings");
    theme_text_role(title, THEME_ROLE_BRAND);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, THEME_SPACE_L);

    lv_obj_t *list = lv_obj_create(screen);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_top(list, 72, 0);
    lv_obj_set_style_pad_hor(list, THEME_SPACE_L, 0);
    lv_obj_set_style_pad_row(list, 12, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);

    add_kit_row(list, "24-hour clock", "Off: 1:05 PM    On: 13:05", NULL, false);
    add_kit_row(list, "Screen timeout", "Screen off after no touch", "15 s", false);
    add_kit_row(list, "Raise to wake", "Lift your wrist to look", NULL, true);

    lv_obj_t *buttons = lv_obj_create(list);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_size(buttons, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(buttons, THEME_SPACE_M, 0);
    add_kit_button(buttons, LV_SYMBOL_LEFT " Back", THEME_ROLE_RULE);
    add_kit_button(buttons, LV_SYMBOL_TRASH " Dismiss", THEME_ROLE_ERROR);
}

static const watch_app_t KIT_APPS[] = {
    {.name = "Notifications", .icon = LV_SYMBOL_BELL},
    {.name = "Settings", .icon = LV_SYMBOL_SETTINGS},
    {.name = "System", .icon = LV_SYMBOL_DRIVE},
};
static const watch_app_t *const KIT_APP_LIST[] = {&KIT_APPS[0], &KIT_APPS[1], &KIT_APPS[2]};

// --- Scenes -----------------------------------------------------------------

static bool make_scene(const char *scene, face_values_t *values)
{
    memset(values, 0, sizeof(*values));
    // Saturday 20 May 2027, 10:08:36: the hands of a watch advert.
    values->local_time.tm_year = 2027 - 1900;
    values->local_time.tm_mon = 4;
    values->local_time.tm_mday = 20;
    values->local_time.tm_wday = 6;
    values->local_time.tm_hour = 10;
    values->local_time.tm_min = 8;
    values->local_time.tm_sec = 36;
    values->clock_set = true;
    values->battery_known = true;
    values->battery_percent = 82;
    values->phone_connected = true;

    if (strcmp(scene, "day") == 0) {
        return true;
    }
    if (strcmp(scene, "night") == 0) {
        values->local_time.tm_hour = 23;
        values->local_time.tm_min = 47;
        values->clock_24_hour = true;
        values->unread_count = 3;
        return true;
    }
    if (strcmp(scene, "low") == 0) {
        values->battery_percent = 8;
        values->phone_connected = false;
        return true;
    }
    if (strcmp(scene, "charging") == 0) {
        values->battery_percent = 41;
        values->charging = true;
        return true;
    }
    if (strcmp(scene, "unset") == 0) {
        values->clock_set = false;
        values->battery_known = false;
        return true;
    }
    return false;
}

// --- PNG --------------------------------------------------------------------

static void write_be32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static void write_chunk(FILE *file, const char *type, const uint8_t *data, uint32_t length)
{
    uint8_t header[8];
    write_be32(header, length);
    memcpy(header + 4, type, 4);
    fwrite(header, 1, 8, file);
    if (length > 0) {
        fwrite(data, 1, length, file);
    }
    uint32_t crc = (uint32_t)crc32(0, header + 4, 4);
    if (length > 0) {
        crc = (uint32_t)crc32(crc, data, length);
    }
    uint8_t crc_bytes[4];
    write_be32(crc_bytes, crc);
    fwrite(crc_bytes, 1, 4, file);
}

// Is this pixel outside the glass's rounded corners?
static bool outside_glass(int x, int y)
{
    const int from_left = x < CORNER_RADIUS ? CORNER_RADIUS - x : 0;
    const int from_right = x >= SCREEN_WIDTH - CORNER_RADIUS ? x - (SCREEN_WIDTH - CORNER_RADIUS - 1) : 0;
    const int from_top = y < CORNER_RADIUS ? CORNER_RADIUS - y : 0;
    const int from_bottom = y >= SCREEN_HEIGHT - CORNER_RADIUS ? y - (SCREEN_HEIGHT - CORNER_RADIUS - 1) : 0;
    const int dx = from_left > from_right ? from_left : from_right;
    const int dy = from_top > from_bottom ? from_top : from_bottom;
    return dx > 0 && dy > 0 && dx * dx + dy * dy > CORNER_RADIUS * CORNER_RADIUS;
}

static bool write_png(const char *path)
{
    // One filter byte, then RGB, per row.
    const size_t row_size = 1 + (size_t)SCREEN_WIDTH * 3;
    uint8_t *raw = malloc(row_size * SCREEN_HEIGHT);
    uLongf packed_size = compressBound(row_size * SCREEN_HEIGHT);
    uint8_t *packed = malloc(packed_size);
    if (raw == NULL || packed == NULL) {
        return false;
    }
    for (int y = 0; y < SCREEN_HEIGHT; y++) {
        uint8_t *row = raw + (size_t)y * row_size;
        *row++ = 0;   // filter: none
        for (int x = 0; x < SCREEN_WIDTH; x++) {
            const uint32_t pixel = outside_glass(x, y) ? 0 : s_pixels[y * SCREEN_WIDTH + x];
            *row++ = (uint8_t)(pixel >> 16);
            *row++ = (uint8_t)(pixel >> 8);
            *row++ = (uint8_t)pixel;
        }
    }
    if (compress2(packed, &packed_size, raw, row_size * SCREEN_HEIGHT, Z_BEST_COMPRESSION) != Z_OK) {
        return false;
    }

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        fprintf(stderr, "can't write %s\n", path);
        return false;
    }
    static const uint8_t SIGNATURE[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    fwrite(SIGNATURE, 1, sizeof(SIGNATURE), file);
    uint8_t header[13];
    write_be32(header, SCREEN_WIDTH);
    write_be32(header + 4, SCREEN_HEIGHT);
    header[8] = 8;    // bits per channel
    header[9] = 2;    // RGB
    header[10] = 0;
    header[11] = 0;
    header[12] = 0;
    write_chunk(file, "IHDR", header, sizeof(header));
    write_chunk(file, "IDAT", packed, (uint32_t)packed_size);
    write_chunk(file, "IEND", NULL, 0);
    fclose(file);
    free(raw);
    free(packed);
    return true;
}

// The repo's root: the folder above the one that holds this face's "faces" folder
// is not knowable in general, so it is passed in by the build (REPO_DIR) and can
// be overridden with the PLONKWATCH_REPO environment variable.
static const char *repo_dir(void)
{
    const char *from_env = getenv("PLONKWATCH_REPO");
    if (from_env != NULL) {
        return from_env;
    }
#ifdef REPO_DIR
    return REPO_DIR;
#else
    return ".";
#endif
}

int main(int argc, char **argv)
{
    const bool ui_mode = argc == 4 && strcmp(argv[1], "--ui") == 0;
    if (argc < 3 || argc > 4) {
        fprintf(stderr, "usage: face_preview <face.json> <out.png> [day|night|low|charging|unset]\n"
                        "       face_preview --ui launcher|kit <out.png>\n");
        return 2;
    }
    face_values_t values;
    const char *scene = (argc == 4 && !ui_mode) ? argv[3] : "day";
    if (!make_scene(scene, &values)) {
        fprintf(stderr, "unknown scene \"%s\"\n", scene);
        return 2;
    }

    lv_init();
    lv_display_t *display = lv_display_create(SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_display_set_buffers(display, s_pixels, NULL, sizeof(s_pixels), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, on_flush);

    theme_init();   // registers the fonts (theme_fonts_register, above)

    if (ui_mode) {
        lv_obj_add_style(lv_screen_active(), theme_style_screen(), 0);
        if (strcmp(argv[2], "launcher") == 0) {
            launcher_build(lv_screen_active(), KIT_APP_LIST, 3);
        } else if (strcmp(argv[2], "kit") == 0) {
            build_kit(lv_screen_active());
        } else {
            fprintf(stderr, "unknown screen \"%s\"\n", argv[2]);
            return 2;
        }
        lv_refr_now(display);
        return write_png(argv[3]) ? 0 : 1;
    }

    size_t json_size = 0;
    char *json = read_file(argv[1], &json_size);
    if (json == NULL) {
        return 1;
    }
    char error[160];
    face_t *face = face_load(json, json_size, error, sizeof(error));
    if (face == NULL) {
        fprintf(stderr, "%s: %s\n", argv[1], error);
        return 1;
    }

    face_build(face, lv_screen_active(), &values);
    lv_refr_now(display);

    if (!write_png(argv[2])) {
        return 1;
    }
    printf("%s (\"%s\", %s%s) -> %s\n", argv[1], face_name(face), scene,
           face_shows_seconds(face) ? ", updates every second" : ", updates every minute", argv[2]);
    face_unbuild(face);
    face_free(face);
    return 0;
}
