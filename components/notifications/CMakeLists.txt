# notifications: the notification store and alerts (epic #8).
# notification_store.c and display_text.c are pure C and unit-tested on the PC
# (test/host); notifications.c is the thread-safe service around them.
idf_component_register(
    SRCS
        "notification_store.c"
        "display_text.c"
        "notifications.c"
    INCLUDE_DIRS "include"
    REQUIRES
        watch_core
        board
        timekeeping
        heap
)
