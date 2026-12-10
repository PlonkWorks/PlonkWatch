# watch_core: the app framework (epic #4): event bus, app interface, app
# manager, launcher, and the PlonkWorks theme. See docs/architecture.md and docs/adding-an-app.md.
idf_component_register(
    SRCS
        "watch_events.c"
        "app_manager.c"
        "launcher.c"
        "theme.c"
        "theme_fonts.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_event
        face_engine
    # The fonts the UI and the watch faces draw with (SIL Open Font License:
    # assets/fonts/README.md).
    EMBED_FILES
        "../../assets/fonts/Jost-700-Bold.ttf"
        "../../assets/fonts/Jost-600-Semi.ttf"
        "../../assets/fonts/IBMPlexMono-Medium.ttf"
)
