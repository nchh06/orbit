#pragma once

#include <gio/gio.h>

typedef struct IslandNative IslandNative;

/* Use from the thread that owns the thread-default GMainContext at creation. */
IslandNative *island_native_new(void);
gboolean island_native_acquire(IslandNative *native);
/* Explicit managed opt-in only. Never queues or asks to replace an unverified owner. */
gboolean island_native_handoff(IslandNative *native);
gboolean island_native_owned(IslandNative *native);
void island_native_free(IslandNative *native);

/* Full, nonfloating aa{sv} reference, ordered oldest first. */
GVariant *island_native_snapshot(IslandNative *native);
guint64 island_native_revision(IslandNative *native);
void island_native_close(IslandNative *native, guint id, guint reason);
gboolean island_native_invoke(IslandNative *native, guint id, const char *token);
/* Restart an active default-timeout notice's deadline; zero stays persistent. */
void island_native_hold(IslandNative *native, guint id);
void island_native_configure(IslandNative *native, gboolean hide, int seconds);
/* Separate bounded history arrivals from active banner deadlines. */
void island_native_enable_arrivals(IslandNative *native);
GVariant *island_native_take_arrivals(IslandNative *native);
guint64 island_native_arrival_revision(IslandNative *native, guint id);
void island_native_sync_queue(IslandNative *native, const guint *ids, guint count);
