# power (epic #5): the screen's on/off state today (screen.c). Sleep modes and
# the battery service move in here later (they live in main/ for now).
idf_component_register(
    SRCS
        "screen.c"
    INCLUDE_DIRS "include"
    REQUIRES
        watch_core
        settings
)
