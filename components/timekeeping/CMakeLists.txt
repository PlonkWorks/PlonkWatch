# timekeeping: the watch's clock and timezone (epic #6).
# Builds on the PCF85063 RTC driver in components/board.
idf_component_register(
    SRCS
        "timekeeping.c"
    INCLUDE_DIRS "include"
    REQUIRES
        board
        nvs_flash
)
