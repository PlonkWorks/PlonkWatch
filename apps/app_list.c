// THE list of apps. Adding an app = a folder in apps/, one line in
// apps/CMakeLists.txt, and the two lines marked below. See docs/adding-an-app.md.

#include "app_list.h"

// Each app defines exactly one watch_app_t, in its own folder.
extern const watch_app_t WATCHFACE_APP;
extern const watch_app_t SYSTEM_INFO_APP;
// (1) declare your app here

// The home screen.
const watch_app_t *const HOME_APP = &WATCHFACE_APP;

// The launcher shows these, in this order.
const watch_app_t *const WATCH_APPS[] = {
    &SYSTEM_INFO_APP,
    // (2) add your app here
};

const size_t WATCH_APP_COUNT = sizeof(WATCH_APPS) / sizeof(WATCH_APPS[0]);
