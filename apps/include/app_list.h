// The apps built into PlonkWatch (defined in apps/app_list.c).
#pragma once

#include "app_manager.h"

// Home (the watch face), the swipe-up app (notifications) and the launcher's
// list: hand this to app_manager_start().
extern const app_manager_config_t WATCH_APP_CONFIG;
