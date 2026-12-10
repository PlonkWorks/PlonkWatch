// face_render: builds a face's LVGL widgets and keeps them up to date.
//
// One widget per element. Everything here runs with the display lock held.

#include <math.h>
#include <string.h>

#include "face_model.h"

#define DEGREES_TO_RADIANS (3.14159265f / 180.0f)

// A plain box with no fill, border, padding or scrolling: a blank to style.
static lv_obj_t *add_blank(lv_obj_t *parent, int32_t width, int32_t height)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, width, height);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return box;
}

// Put `obj` so that its `anchor` point sits at (x, y) in its parent.
static void place(lv_obj_t *obj, face_anchor_t anchor, int32_t x, int32_t y)
{
    lv_obj_update_layout(obj);   // a label only knows its size after this
    const int32_t width = lv_obj_get_width(obj);
    const int32_t height = lv_obj_get_height(obj);
    const int column = (int)anchor % 3;   // 0 left, 1 middle, 2 right
    const int row = (int)anchor / 3;      // 0 top, 1 middle, 2 bottom
    lv_obj_set_pos(obj, x - column * width / 2, y - row * height / 2);
}

// --- Stripes: drawn by hand, because 40 stripes as 40 widgets would be slow.

static void on_draw_stripes(lv_event_t *event)
{
    const face_element_t *element = lv_event_get_user_data(event);
    lv_obj_t *obj = lv_event_get_target_obj(event);
    lv_layer_t *layer = lv_event_get_layer(event);

    lv_area_t box;
    lv_obj_get_coords(obj, &box);

    lv_draw_rect_dsc_t stripe;
    lv_draw_rect_dsc_init(&stripe);
    stripe.bg_color = element->color;
    stripe.bg_opa = element->opacity;

    const int32_t span = element->vertical ? lv_area_get_width(&box) : lv_area_get_height(&box);
    for (int32_t offset = 0; offset + element->thickness <= span; offset += element->pitch) {
        lv_area_t area = box;
        if (element->vertical) {
            area.x1 = box.x1 + offset;
            area.x2 = area.x1 + element->thickness - 1;
        } else {
            area.y1 = box.y1 + offset;
            area.y2 = area.y1 + element->thickness - 1;
        }
        lv_draw_rect(layer, &stripe, &area);
    }
}

// --- One widget per element -------------------------------------------------

static lv_obj_t *build_text(const face_element_t *element, face_widget_t *widget, lv_obj_t *parent)
{
    lv_obj_t *label = lv_label_create(parent);
    widget->font = face_fonts_create(element->font_family, element->font_size);
    if (widget->font != NULL) {
        lv_obj_set_style_text_font(label, widget->font, 0);
    }
    lv_obj_set_style_text_letter_space(label, element->letter_spacing, 0);
    lv_obj_set_style_text_opa(label, element->opacity, 0);
    lv_label_set_text(label, "");
    return label;
}

static lv_obj_t *build_shape(const face_element_t *element, lv_obj_t *parent)
{
    lv_obj_t *shape = add_blank(parent, element->width, element->height);
    const bool is_circle = element->type == FACE_ELEMENT_CIRCLE;
    lv_obj_set_style_radius(shape, is_circle ? LV_RADIUS_CIRCLE : element->radius, 0);
    if (element->type == FACE_ELEMENT_GROUP) {
        // A group only clips: what is inside it stops at its (maybe rounded) edge.
        lv_obj_set_style_clip_corner(shape, true, 0);
        return shape;
    }
    if (element->has_color) {
        lv_obj_set_style_bg_opa(shape, element->opacity, 0);
    }
    if (element->border_width > 0) {
        lv_obj_set_style_border_width(shape, element->border_width, 0);
        lv_obj_set_style_border_color(shape, element->border_color, 0);
        lv_obj_set_style_border_opa(shape, element->opacity, 0);
    }
    return shape;
}

static lv_obj_t *build_line(const face_element_t *element, lv_obj_t *parent)
{
    lv_obj_t *line = lv_line_create(parent);
    // lv_line keeps the pointer: the points live in the face, which outlives the widget.
    lv_line_set_points(line, element->points, element->point_count);
    lv_obj_set_style_line_width(line, element->line_width, 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    lv_obj_set_style_line_opa(line, element->opacity, 0);
    return line;
}

static lv_obj_t *build_arc(const face_element_t *element, lv_obj_t *parent)
{
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_remove_style_all(arc);
    lv_obj_set_size(arc, element->width, element->height);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    // LVGL counts angles from 3 o'clock; a face file counts from 12.
    lv_arc_set_rotation(arc, (element->start_angle + 270) % 360);
    lv_arc_set_bg_angles(arc, 0, element->sweep_angle);
    lv_arc_set_range(arc, 0, 1000);
    lv_obj_set_style_arc_width(arc, element->line_width, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, element->line_width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, element->has_track ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, element->track_color, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, element->opacity, LV_PART_INDICATOR);
    return arc;
}

static lv_obj_t *build_hand(const face_element_t *element, face_widget_t *widget, lv_obj_t *parent)
{
    lv_obj_t *hand = lv_line_create(parent);
    lv_line_set_points_mutable(hand, widget->hand_points, 2);
    lv_obj_set_style_line_width(hand, element->line_width, 0);
    lv_obj_set_style_line_rounded(hand, true, 0);
    lv_obj_set_style_line_opa(hand, element->opacity, 0);
    return hand;
}

// --- Showing values ---------------------------------------------------------

// The first state whose condition holds, or NULL for the element's normal look.
static const face_state_t *active_state(const face_element_t *element, const face_values_t *values)
{
    for (int i = 0; i < element->state_count; i++) {
        if (face_condition_holds(element->states[i].when, values)) {
            return &element->states[i];
        }
    }
    return NULL;
}

static void set_color(const face_element_t *element, lv_obj_t *obj, lv_color_t color)
{
    switch (element->type) {
    case FACE_ELEMENT_TEXT:
        lv_obj_set_style_text_color(obj, color, 0);
        break;
    case FACE_ELEMENT_RECT:
    case FACE_ELEMENT_CIRCLE:
        lv_obj_set_style_bg_color(obj, color, 0);
        break;
    case FACE_ELEMENT_LINE:
    case FACE_ELEMENT_HAND:
        lv_obj_set_style_line_color(obj, color, 0);
        break;
    case FACE_ELEMENT_ARC:
        lv_obj_set_style_arc_color(obj, color, LV_PART_INDICATOR);
        break;
    default:
        break;   // stripes read their color when they draw; a group has none
    }
}

// Point a hand at its value. The line's points are relative to the hand's
// widget, which is a square centred on the dial's centre.
static void aim_hand(const face_element_t *element, face_widget_t *widget, const face_values_t *values)
{
    const float angle = face_source_fraction(element->source, values) * 360.0f * DEGREES_TO_RADIANS;
    const float reach = (float)(element->length > element->tail ? element->length : element->tail);
    const float direction_x = sinf(angle);
    const float direction_y = -cosf(angle);   // the screen's y grows downward
    widget->hand_points[0].x = (lv_value_precise_t)(reach - direction_x * (float)element->tail);
    widget->hand_points[0].y = (lv_value_precise_t)(reach - direction_y * (float)element->tail);
    widget->hand_points[1].x = (lv_value_precise_t)(reach + direction_x * (float)element->length);
    widget->hand_points[1].y = (lv_value_precise_t)(reach + direction_y * (float)element->length);
    lv_line_set_points_mutable(widget->obj, widget->hand_points, 2);
    lv_obj_set_pos(widget->obj, element->x - (int32_t)reach, element->y - (int32_t)reach);
}

static void show_element(const face_element_t *element, face_widget_t *widget, const face_values_t *values)
{
    const face_state_t *state = active_state(element, values);
    const bool hidden = !face_condition_holds(element->show_when, values) || (state != NULL && state->hidden);
    if (hidden) {
        lv_obj_add_flag(widget->obj, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(widget->obj, LV_OBJ_FLAG_HIDDEN);

    // LVGL skips a style that is set to the value it already has, so setting
    // the color on every update costs no redraw.
    if (element->has_color || (state != NULL && state->has_color)) {
        set_color(element, widget->obj, (state != NULL && state->has_color) ? state->color : element->color);
    }

    switch (element->type) {
    case FACE_ELEMENT_TEXT: {
        char text[sizeof(widget->shown_text)];
        const char *template_text = (state != NULL && state->has_text) ? state->text : element->text;
        face_text_expand(template_text, values, element->uppercase, text, sizeof(text));
        if (strcmp(text, widget->shown_text) != 0) {
            strcpy(widget->shown_text, text);
            lv_label_set_text(widget->obj, text);
            place(widget->obj, element->anchor, element->x, element->y);   // its width changed
        }
        break;
    }
    case FACE_ELEMENT_ARC:
        lv_arc_set_value(widget->obj, (int32_t)(face_source_fraction(element->source, values) * 1000.0f));
        break;
    case FACE_ELEMENT_HAND:
        aim_hand(element, widget, values);
        break;
    default:
        break;
    }
}

void face_build(face_t *face, lv_obj_t *screen, const face_values_t *values)
{
    lv_obj_set_style_bg_color(screen, face->background, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < face->element_count; i++) {
        face_element_t *element = &face->elements[i];
        face_widget_t *widget = &face->widgets[i];
        memset(widget, 0, sizeof(*widget));
        // Elements are stored parents first, so a group's widget already exists.
        lv_obj_t *parent = (element->parent >= 0) ? face->widgets[element->parent].obj : screen;

        switch (element->type) {
        case FACE_ELEMENT_TEXT:
            widget->obj = build_text(element, widget, parent);
            break;
        case FACE_ELEMENT_RECT:
        case FACE_ELEMENT_CIRCLE:
        case FACE_ELEMENT_GROUP:
            widget->obj = build_shape(element, parent);
            break;
        case FACE_ELEMENT_STRIPES:
            widget->obj = add_blank(parent, element->width, element->height);
            lv_obj_add_event_cb(widget->obj, on_draw_stripes, LV_EVENT_DRAW_MAIN, element);
            break;
        case FACE_ELEMENT_LINE:
            widget->obj = build_line(element, parent);
            break;
        case FACE_ELEMENT_ARC:
            widget->obj = build_arc(element, parent);
            break;
        case FACE_ELEMENT_HAND:
            widget->obj = build_hand(element, widget, parent);
            break;
        }
        if (element->type != FACE_ELEMENT_HAND) {
            place(widget->obj, element->anchor, element->x, element->y);
        }
    }
    face->screen = screen;
    face->built = true;
    face_update(face, values);
}

void face_update(face_t *face, const face_values_t *values)
{
    if (!face->built) {
        return;
    }
    for (int i = 0; i < face->element_count; i++) {
        show_element(&face->elements[i], &face->widgets[i], values);
    }
}

void face_unbuild(face_t *face)
{
    if (!face->built) {
        return;
    }
    // The widgets go first: a label must never outlive the font it draws with.
    lv_obj_clean(face->screen);
    face->screen = NULL;
    for (int i = 0; i < face->element_count; i++) {
        if (face->widgets[i].font != NULL) {
            face_fonts_release(face->widgets[i].font);
        }
        memset(&face->widgets[i], 0, sizeof(face->widgets[i]));
    }
    face->built = false;
}
