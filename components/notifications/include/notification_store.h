// The list of notifications the watch is holding, newest first.
//
// Pure C, no ESP-IDF and no locking: it's unit-tested on the PC (test/host).
// The notifications service (notifications.c) owns the one real store, guards
// it with a mutex, and is the only thing that calls these functions.
//
// Kept as a plain array ordered newest-first (index 0 = newest). Adding moves
// the others down one slot. With a few dozen entries that's a trivial amount of
// copying, and much easier to read than a ring buffer.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// How many notifications the watch keeps. When it's full, the oldest goes.
#define NOTIFICATION_STORE_CAPACITY 20

// Room for each text field, in BYTES of UTF-8 (including the NUL). Matches what
// Gadgetbridge sends (it crops the title to 80 characters and the body to 400).
// Longer text is cut cleanly at a character boundary.
#define NOTIFICATION_APP_SIZE    64
#define NOTIFICATION_TITLE_SIZE  256
#define NOTIFICATION_BODY_SIZE   1216

typedef struct {
    int32_t id;          // the phone's ID for it (used to update or dismiss it)
    int64_t received;    // when it arrived: Unix seconds, or 0 if the clock wasn't set
    bool    unread;      // not looked at on the watch yet
    char    app[NOTIFICATION_APP_SIZE];      // e.g. "Signal"
    char    title[NOTIFICATION_TITLE_SIZE];  // usually the sender
    char    body[NOTIFICATION_BODY_SIZE];
} notification_t;

typedef struct {
    notification_t items[NOTIFICATION_STORE_CAPACITY];  // [0] = newest
    size_t count;
} notification_store_t;

typedef enum {
    NOTIFICATION_STORE_ADDED,     // a new ID
    NOTIFICATION_STORE_UPDATED,   // that ID was already here: replaced, and moved to the top
} notification_store_result_t;

// Empty the store.
void notification_store_init(notification_store_t *store);

// Add a notification as the newest, unread. Text is copied, and cut at a
// character boundary if it doesn't fit. An existing notification with the same
// ID is replaced: phones re-post a notification when, say, a second message
// arrives in the same chat. If the store is full, the oldest is dropped.
// NULL text fields are treated as "".
notification_store_result_t notification_store_put(notification_store_t *store, int32_t id, int64_t received,
                                                   const char *app, const char *title, const char *body);

// Remove the notification with this ID. Returns false if there wasn't one.
bool notification_store_remove(notification_store_t *store, int32_t id);

// The notification at `index` (0 = newest), or NULL if there isn't one.
const notification_t *notification_store_at(const notification_store_t *store, size_t index);

size_t notification_store_count(const notification_store_t *store);
size_t notification_store_unread_count(const notification_store_t *store);
void notification_store_mark_all_read(notification_store_t *store);

// Copy UTF-8 text into `dest` (of `dest_size` bytes, always NUL-terminated),
// cutting at a character boundary if it doesn't fit, never mid-character.
void notification_copy_text(char *dest, size_t dest_size, const char *source);
