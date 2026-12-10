# watch_core: the app framework (epic #4): event bus, app interface, app
# manager, launcher, and the PlonkLab neon theme. See docs/architecture.md and docs/adding-an-app.md.
idf_component_register(
    SRCS
        "watch_events.c"
        "app_manager.c"
        "launcher.c"
        "theme.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_event
)
