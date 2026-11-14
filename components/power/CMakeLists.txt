# power (epic #5): the screen's on/off state (screen.c) and raise-to-wake
# (raise.c, with the pure-C rule in raise_detector.c, unit-tested on the PC in
# test/host). Sleep modes and the battery service move in here later.
idf_component_register(
    SRCS
        "screen.c"
        "raise.c"
        "raise_detector.c"
    INCLUDE_DIRS "include"
    REQUIRES
        watch_core
        settings
        board
        esp_driver_gpio
        esp_timer
)
