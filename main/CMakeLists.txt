idf_component_register(
    SRCS
        "main.c"
        "i2c_scan.c"
        "dev_console.c"
    INCLUDE_DIRS "."
)

# LVGL 9.5 + GCC 15 + CONFIG_LV_ATTRIBUTE_FAST_MEM_USE_IRAM: GCC warns that a few
# LVGL functions get two different IRAM section names and ignores the second one.
# That's harmless, but IDF builds with -Werror, so the build stops. Waveshare's own
# example does the same thing. This only applies to LVGL's code; ours stays strict.
idf_component_get_property(LVGL_LIB lvgl__lvgl COMPONENT_LIB)
target_compile_options(${LVGL_LIB} PRIVATE -Wno-error=attributes)
