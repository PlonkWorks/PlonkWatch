// THE list of apps. Adding an app = a folder in apps/, one line in
// apps/CMakeLists.txt, and the two lines marked below. See docs/adding-an-app.md.

#include "app_list.h"

// Each app defines exactly one watch_app_t, in its own folder.
extern const watch_app_t WATCHFACE_APP;
extern const watch_app_t NOTIFICATIONS_APP;
extern const watch_app_t SETTINGS_APP;
extern const watch_app_t SYSTEM_INFO_APP;
// (1) declare your app here

// The launcher shows these, in this order.
const watch_app_t *const WATCH_APPS[] = {
    &NOTIFICATIONS_APP,
    &SETTINGS_APP,
    &SYSTEM_INFO_APP,
    // (2) add your app here
};

// How they fit together (see app_manager.h for the navigation map).
const app_manager_config_t WATCH_APP_CONFIG = {
    .home      = &WATCHFACE_APP,
    .swipe_up  = &NOTIFICATIONS_APP,
    .apps      = WATCH_APPS,
    .app_count = sizeof(WATCH_APPS) / sizeof(WATCH_APPS[0]),
};
