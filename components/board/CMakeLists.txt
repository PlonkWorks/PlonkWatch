# board: our drivers for the chips the Waveshare BSP doesn't cover.
# The chips attach to the BSP's shared I2C bus (see docs/architecture.md, rule 5);
# the vibration motor is a plain GPIO.
idf_component_register(
    SRCS
        "axp2101.c"
        "pcf85063.c"
        "qmi8658.c"
        "motor.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_driver_i2c
        esp_driver_gpio
)
