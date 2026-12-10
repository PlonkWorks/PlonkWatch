# power (epic #5): the screen's on/off state (screen.c), raise-to-wake
# (raise.c, with the pure-C rule in raise_detector.c, unit-tested on the PC in
# test/host), the PWR button (pwr_button.c), and automatic light sleep
# (light_sleep.c), and rest detection (rest.c: still for 30 min), and the battery diary in flash (power_log.c). The battery service moves in here later.
idf_component_register(
    SRCS
        "screen.c"
        "raise.c"
        "raise_detector.c"
        "pwr_button.c"
        "light_sleep.c"
        "rest.c"
        "power_log.c"
    INCLUDE_DIRS "include"
    REQUIRES
        watch_core
        settings
        board
        esp_driver_gpio
        esp_timer
        esp_pm
        esp_partition
        espcoredump
)
