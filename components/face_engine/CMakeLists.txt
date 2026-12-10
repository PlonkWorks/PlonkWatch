# face_engine: draws a watch face from a face file (JSON). See docs/making-a-face.md.
#
# Pure C on top of LVGL and cJSON, with no ESP-IDF calls, so the PC preview
# (tools/face_preview) compiles exactly these files and draws exactly what the
# watch draws.
idf_component_register(
    SRCS
        "face_file.c"
        "face_text.c"
        "face_fonts.c"
        "face_render.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES
        lvgl
    PRIV_REQUIRES
        cjson
)
