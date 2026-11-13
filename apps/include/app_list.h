// The apps built into PlonkWatch (defined in apps/app_list.c).
#pragma once

#include <stddef.h>
#include "watch_app.h"

extern const watch_app_t *const HOME_APP;      // the watch face
extern const watch_app_t *const WATCH_APPS[];  // what the launcher lists
extern const size_t WATCH_APP_COUNT;
