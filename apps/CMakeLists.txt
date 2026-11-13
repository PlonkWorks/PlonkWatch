# apps: every built-in app, one folder each, compiled as ONE component.
# Adding an app: add its .c file below, then register it in app_list.c.
# Full guide: docs/adding-an-app.md
idf_component_register(
    SRCS
        "app_list.c"
        "watchface/watchface_app.c"
        "notifications/notifications_app.c"
        "settings/settings_app.c"
        "system_info/system_info_app.c"
    INCLUDE_DIRS "include"
    REQUIRES
        watch_core
        timekeeping
        phone_link
        notifications
        settings
        esp_app_format
        esp_timer
        heap
)
