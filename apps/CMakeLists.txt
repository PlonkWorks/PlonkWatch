# apps: every built-in app, one folder each, compiled as ONE component.
# Adding an app: add its .c file below, then register it in app_list.c.
# Full guide: docs/adding-an-app.md
idf_component_register(
    SRCS
        "app_list.c"
        "watchface/watchface_app.c"
        "watchface/face_store.c"
        "notifications/notifications_app.c"
        "settings/settings_app.c"
        "system_info/system_info_app.c"
    INCLUDE_DIRS "include"
    REQUIRES
        watch_core
        face_engine
        timekeeping
        phone_link
        notifications
        settings
        esp_app_format
        esp_timer
        heap
    # The built-in watch faces (docs/making-a-face.md), stored in the firmware
    # itself: a flash from flash.plonklab.com writes only the app. (The fonts
    # they draw with are embedded by watch_core, for the whole UI.)
    EMBED_TXTFILES
        "../faces/workshop.json"
        "../faces/dial.json"
        "../faces/neon.json"
)
