#include "notification_store.h"

#include <string.h>

// A UTF-8 continuation byte looks like 10xxxxxx: it's the middle of a character.
static bool is_continuation_byte(char byte)
{
    return ((unsigned char)byte & 0xC0) == 0x80;
}

void notification_copy_text(char *dest, size_t dest_size, const char *source)
{
    if (dest_size == 0) {
        return;
    }
    if (source == NULL) {
        source = "";
    }

    size_t length = strlen(source);
    if (length >= dest_size) {
        // Too long: cut, then step back so we don't keep half a character.
        length = dest_size - 1;
        while (length > 0 && is_continuation_byte(source[length])) {
            length--;
        }
    }
    memcpy(dest, source, length);
    dest[length] = '\0';
}

// Index of the notification with this ID, or -1.
static int find(const notification_store_t *store, int32_t id)
{
    for (size_t i = 0; i < store->count; i++) {
        if (store->items[i].id == id) {
            return (int)i;
        }
    }
    return -1;
}

// Close the gap at `index` by moving the older ones up one slot.
static void remove_at(notification_store_t *store, size_t index)
{
    const size_t older = store->count - index - 1;
    memmove(&store->items[index], &store->items[index + 1], older * sizeof(notification_t));
    store->count--;
}

void notification_store_init(notification_store_t *store)
{
    memset(store, 0, sizeof(*store));
}

notification_store_result_t notification_store_put(notification_store_t *store, int32_t id, int64_t received,
                                                   const char *app, const char *title, const char *body)
{
    notification_store_result_t result = NOTIFICATION_STORE_ADDED;

    const int existing = find(store, id);
    if (existing >= 0) {
        remove_at(store, (size_t)existing);   // it comes back at the top below
        result = NOTIFICATION_STORE_UPDATED;
    } else if (store->count == NOTIFICATION_STORE_CAPACITY) {
        store->count--;                       // full: forget the oldest (the last one)
    }

    // Move everything down one slot, then write the new one at the top.
    memmove(&store->items[1], &store->items[0], store->count * sizeof(notification_t));
    store->count++;

    notification_t *newest = &store->items[0];
    newest->id = id;
    newest->received = received;
    newest->unread = true;
    notification_copy_text(newest->app, sizeof(newest->app), app);
    notification_copy_text(newest->title, sizeof(newest->title), title);
    notification_copy_text(newest->body, sizeof(newest->body), body);
    return result;
}

bool notification_store_remove(notification_store_t *store, int32_t id)
{
    const int index = find(store, id);
    if (index < 0) {
        return false;
    }
    remove_at(store, (size_t)index);
    return true;
}

const notification_t *notification_store_at(const notification_store_t *store, size_t index)
{
    return (index < store->count) ? &store->items[index] : NULL;
}

size_t notification_store_count(const notification_store_t *store)
{
    return store->count;
}

size_t notification_store_unread_count(const notification_store_t *store)
{
    size_t unread = 0;
    for (size_t i = 0; i < store->count; i++) {
        if (store->items[i].unread) {
            unread++;
        }
    }
    return unread;
}

void notification_store_mark_all_read(notification_store_t *store)
{
    for (size_t i = 0; i < store->count; i++) {
        store->items[i].unread = false;
    }
}
