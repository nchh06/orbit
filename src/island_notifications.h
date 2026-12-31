#ifndef ISLAND_NOTIFICATIONS_H
#define ISLAND_NOTIFICATIONS_H

#include "island_inbox.h"
#include "island_native.h"

typedef struct IslandNotifications IslandNotifications;
typedef struct IslandNotificationsSettings IslandNotificationsSettings;

/* Explicit Mirror: read active notices via the optional GetNotifications extension. */
IslandNotifications *island_notifications_new(const char *allow, const char *block, gboolean hide);
/* Initial dnd hides content and disables Orbit's inbox. */
IslandNotifications *island_notifications_native(const char *allow, const char *block,
    gboolean hide, int seconds, gboolean silent, gboolean dnd, IslandNativePolicy policy);
void island_notifications_expire(IslandNotifications *n, guint id);
/* Enable the in-memory center before the first poll; otherwise no history is kept. */
void island_notifications_enable_center(IslandNotifications *n);
/* Opt in before polling. Only explicit banner/center clicks may open an app. */
void island_notifications_enable_fallback(IslandNotifications *n);
/* NULL means no policy change. Prepare before committing the reload batch. */
IslandNotificationsSettings *island_notifications_prepare_settings(const IslandNotifications *n,
    gboolean center, gboolean fallback, gboolean hide, const char *allow, const char *block);
void island_notifications_settings_free(IslandNotificationsSettings *settings);
/* Invalidates borrowed views. Does not contact or close notifications on the external daemon. */
void island_notifications_apply_settings(IslandNotifications *n, IslandNotificationsSettings *settings);
/* Look up the current visible head without polling or playing sound. */
const IslandMessage *island_notifications_peek(const IslandNotifications *n);
/* Called only for an explicit, verified native action. Returns owned text or NULL. */
void island_notifications_set_activation_provider(IslandNotifications *n, char *(*provider)(void));
/* Newest first. Message and optional timestamp are borrowed until a mutation. */
const IslandMessage *island_notifications_at(const IslandNotifications *n, guint index,
                                            const char **time, gboolean *unread);
guint island_notifications_unread(const IslandNotifications *n);
guint island_notifications_count(const IslandNotifications *n);
void island_notifications_read(IslandNotifications *n, guint id);
/* ID 0 clears history and all queued banners. */
void island_notifications_remove(IslandNotifications *n, guint id);
/* Native secondary labels, borrowed until the next mutation. The UI passes
 * the displayed revision back; -1 means the body, never the first button. */
guint island_notifications_actions(IslandNotifications *n, guint id, guint64 revision,
                                   const char **labels, guint capacity);
gboolean island_notifications_activate(IslandNotifications *n, guint id, guint64 revision, int index);
gboolean island_notifications_pending(const IslandNotifications *n, guint id);
gboolean island_notifications_focused(const IslandNotifications *n, guint id, guint64 revision);
/* GIO accepted a request; neither a window nor specific content is confirmed. */
gboolean island_notifications_launch_requested(const IslandNotifications *n, guint id, guint64 revision);
/* TRUE only for a dispatched action, not for a pending window lookup. */
gboolean island_notifications_open(IslandNotifications *n, guint id);
/* Update defaults without touching queued notices, actions, history or ownership. */
void island_notifications_set_banner_policy(IslandNotifications *n, int seconds, gboolean silent);
int island_notifications_banner_seconds(const IslandNotifications *n, guint id);
/* Consume banners without presenting them or playing sound; history remains enabled. */
void island_notifications_suppress_banners(IslandNotifications *n, gboolean suppress);
/* Borrowed until the next poll, removal, opening, dismissal or shutdown. */
const IslandMessage *island_notifications_poll(IslandNotifications *n, gint64 now);
void island_notifications_dismiss(IslandNotifications *n, guint id, gboolean invoke);
void island_notifications_free(IslandNotifications *n);

#endif
