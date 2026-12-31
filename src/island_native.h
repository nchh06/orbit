#pragma once

#include <gio/gio.h>

typedef struct IslandNative IslandNative;
typedef enum {
    ISLAND_NATIVE_FREE_ONLY,
    ISLAND_NATIVE_ALLOW_NOCTALIA_HANDOFF
} IslandNativePolicy;

/* Use from the thread that owns the thread-default GMainContext at creation. */
IslandNative *island_native_new(void);
/* Never queue. Replacement requires explicit consent and a verified owner. */
gboolean island_native_acquire(IslandNative *native, IslandNativePolicy policy);
gboolean island_native_owned(IslandNative *native);
/* Borrowed connection for resolving a notification's original sender. */
GDBusConnection *island_native_connection(IslandNative *native);
void island_native_free(IslandNative *native);

/* Full, nonfloating aa{sv} reference, ordered oldest first. */
GVariant *island_native_snapshot(IslandNative *native);
guint64 island_native_revision(IslandNative *native);
void island_native_close(IslandNative *native, guint id, guint reason);
/* Check whether this exact arrival still has an action, without IPC or mutation. */
gboolean island_native_actions_live(IslandNative *native, guint id, guint64 revision);
/* Invoke only a current key for this exact, nonzero arrival revision.
 * TRUE means the action signal was queued, not that the client acted on it. */
gboolean island_native_invoke_key(IslandNative *native, guint id, guint64 revision,
                                  const char *key, const char *token);
/* Invoke the current default action, if any. */
gboolean island_native_invoke(IslandNative *native, guint id, const char *token);
/* Restart an active default-timeout notice's deadline; zero stays persistent. */
void island_native_hold(IslandNative *native, guint id);
/* Legacy configuration: also changes the duration used when an existing notice is held or released. */
void island_native_configure(IslandNative *native, gboolean hide, int seconds);
/* Takes effect for new arrivals, including replacements; never retimes a notice. */
void island_native_set_banner_policy(IslandNative *native, int seconds, gboolean silent);
int island_native_banner_seconds(IslandNative *native, guint id);
/* Redact existing text/actions without modifying arrival identity or timeout policy. */
void island_native_set_hidden(IslandNative *native, gboolean hide);
/* Full reference to the safe fields of a redacted notification dictionary. */
GVariant *island_notification_redact_dict(GVariant *dict);
/* Enable bounded center arrivals and advertise the FDO persistence capability. */
void island_native_enable_arrivals(IslandNative *native);
void island_native_set_arrivals(IslandNative *native, gboolean enabled);
GVariant *island_native_take_arrivals(IslandNative *native);
guint64 island_native_arrival_revision(IslandNative *native, guint id);
/* Suspend default deadlines for queued banners and retained center notices,
 * even without actions. Callers must not retain transient notices in the
 * center. Explicit timeouts and revoked actions cannot be held. */
void island_native_sync_queue(IslandNative *native, const guint *ids, guint count);
