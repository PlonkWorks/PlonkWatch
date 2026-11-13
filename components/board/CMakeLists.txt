# board: our drivers for the chips the Waveshare BSP doesn't cover.
# They all attach to the BSP's shared I2C bus (see docs/architecture.md, rule 5).
idf_component_register(
    SRCS
        "axp2101.c"
        "pcf85063.c"
        "qmi8658.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_driver_i2c
)
