// face_store: the watch faces this watch has, by id.
//
// A face is a JSON file (docs/making-a-face.md) drawn by components/face_engine.
// The ones listed here are built into the firmware.
#pragma once

#include <stddef.h>

#include "face_engine.h"

// Make sure the fonts faces draw with are registered (the theme does it).
// face_store_load() calls it, so forgetting is harmless.
void face_store_init(void);

// How many faces there are, and each one's id (saved in Settings: never rename
// one) and the name shown to the wearer.
size_t face_store_count(void);
const char *face_store_id(size_t index);
const char *face_store_name(size_t index);

// Where `face_id` is in the list. An unknown or empty id gives 0, the first
// face: a saved choice that no longer exists must still show a watch face.
size_t face_store_index_of(const char *face_id);

// Read face number `index`. NULL if the file is broken, with the reason in
// `error`. face_free() it when done.
face_t *face_store_load(size_t index, char *error, size_t error_size);
