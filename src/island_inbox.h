#ifndef ISLAND_INBOX_H
#define ISLAND_INBOX_H

#include <glib.h>

typedef struct IslandInbox IslandInbox;

enum { ISLAND_NATIVE_CAPACITY = 64 };

typedef struct {
    guint id;
    guint64 revision; /* Native replacement generation; zero for mirror. */
    char *app, *title, *body, *desktop, *icon;
    gboolean action;
    gboolean transient, silent, default_timeout;
} IslandMessage;

IslandInbox *island_inbox_new(const char *allow, const char *block, gboolean hide);
IslandInbox *island_inbox_new_native(const char *allow, const char *block, gboolean hide);
void island_inbox_free(IslandInbox *inbox);

/* First valid snapshot seeds active IDs. Subsequent snapshots enqueue new IDs in
 * list order, keeping eight mirror messages or up to ISLAND_NATIVE_CAPACITY
 * native messages. Oldest drops on overflow. */
void island_inbox_update(IslandInbox *inbox, GVariant *list);

/* Borrowed until the next inbox mutation. Missing or hidden fields can be NULL. */
const IslandMessage *island_inbox_peek(IslandInbox *inbox);
const IslandMessage *island_inbox_at(const IslandInbox *inbox, guint index);
void island_inbox_remove(IslandInbox *inbox, guint id);
void island_inbox_pop(IslandInbox *inbox);
/* Discard pending messages without forgetting active IDs. */
void island_inbox_clear(IslandInbox *inbox);

/* Internal native/inbox bridge. Decode arrivals with the same privacy filter
 * as banners, and journal arrivals separately from live banner deadlines. */
IslandMessage *island_inbox_decode(const IslandInbox *inbox, GVariant *dict, guint id);
void island_inbox_message_free(gpointer data);

#endif
