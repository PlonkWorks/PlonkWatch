#include "launcher.h"

#include "app_manager.h"
#include "theme.h"

// Look: PlonkLab neon. Big friendly glow tiles, one per app (only a handful,
// so the glow is affordable; see theme.h).
#define ROW_HEIGHT        72
#define SIDE_MARGIN       24
#define TITLE_TOP         24
#define LIST_TOP          80

static void on_app_clicked(lv_event_t *event)
{
    const watch_app_t *app = lv_event_get_user_data(event);
    app_manager_open(app);
}

void launcher_build(lv_obj_t *screen, const watch_app_t *const apps[], size_t app_count)
{
    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "Apps");
    theme_text_font(title, THEME_FONT_BODY);
    theme_text_role(title, THEME_ROLE_BRAND);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, TITLE_TOP);

    lv_obj_t *list = lv_list_create(screen);
    lv_obj_set_size(list, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_top(list, LIST_TOP, 0);
    lv_obj_set_style_pad_hor(list, SIDE_MARGIN, 0);
    lv_obj_set_style_pad_row(list, THEME_SPACE_M, 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list, 0, 0);

    for (size_t i = 0; i < app_count; i++) {
        lv_obj_t *row = lv_list_add_button(list, apps[i]->icon, apps[i]->name);
        lv_obj_set_height(row, ROW_HEIGHT);
        lv_obj_add_style(row, theme_style_tile(THEME_ROLE_DATA), 0);
        lv_obj_add_style(row, theme_style_wash(THEME_ROLE_DATA), LV_STATE_PRESSED);
        theme_text_font(row, THEME_FONT_BODY);
        // The app pointer is static (it lives in apps/), so it's safe as user data.
        lv_obj_add_event_cb(row, on_app_clicked, LV_EVENT_CLICKED, (void *)apps[i]);
    }

    if (app_count == 0) {
        lv_obj_t *empty = lv_label_create(screen);
        lv_label_set_text(empty, "No apps yet");
        theme_text_role(empty, THEME_ROLE_MUTED);
        lv_obj_center(empty);
    }
}
