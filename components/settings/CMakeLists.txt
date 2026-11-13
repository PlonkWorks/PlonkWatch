# settings: user preferences, saved in NVS (epic #9, system apps).
# The Settings app (apps/settings/) is the UI for them.
idf_component_register(
    SRCS
        "settings.c"
    INCLUDE_DIRS "include"
    REQUIRES
        nvs_flash
        watch_core
)
