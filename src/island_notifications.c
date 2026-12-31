#include "island_notifications.h"
#include "island_native.h"
#include "island_focus.h"
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <string.h>

#define NOTIFICATIONS "org.freedesktop.Notifications"
#define OBJECT_PATH "/org/freedesktop/Notifications"
#define HISTORY_CAPACITY 32

typedef struct {
    IslandMessage message;
    char time[6];
    gboolean unread, active;
    GVariant *identity;
    GVariant *buttons;
    gboolean consumed;
} HistoryEntry;

typedef struct {
    IslandMessage *message;
    GVariant *identity;
    GVariant *buttons;
    guint64 revision;
} NativeArrival;

typedef struct FallbackClick FallbackClick;

struct IslandNotifications {
    GDBusProxy *proxy;
    IslandNative *native;
    char *(*activation_provider)(void);
    gboolean dnd, banners_suppressed;
    int banner_seconds, fetch_banner_seconds;
    guint64 native_revision, presented_revision, suppressed_revision;
    guint sounded;
    gint64 sound_after;
    GCancellable *cancel, *fetch;
    IslandInbox *inbox;
    char *owner, *allow, *block;
    gboolean hide, center, fallback;
    gboolean mirror_boundary, fetch_suppressed, snapshot_suppressed;
    gboolean mirror_rebase, snapshot_rebase, mirror_private_boundary;
    gboolean mirror_ready, mirror_unsupported, mirror_can_invoke, mirror_probed;
    GHashTable *mirror_banners; /* ID -> seconds; negative means suppressed. */
    GHashTable *mirror_private; /* With no generation, keep the ID redacted until absent. */
    GHashTable *snapshot_fingerprints; /* Raw Mirror digests for the pending sanitized snapshot. */
    GVariant *snapshot, *active, *presented;
    GVariant *mirror_dispatched;
    guint mirror_dispatched_id;
    FallbackClick *click;
    GQueue history, arrivals;
    guint64 pending_revision;
    gint64 next_poll;
    guint presented_id;
    guint result_id;
    guint64 result_revision;
    gboolean launch_requested;
};

struct IslandNotificationsSettings {
    gboolean center, fallback, hide;
    char *allow, *block;
    IslandInboxFilter *filter;
};

struct FallbackClick {
    IslandNotifications *n;
    GVariant *identity;
    GCancellable *cancel;
    char *owner;
    gboolean expired, from_history, mirror_invoke;
    guint id;
    guint64 revision;
    guint32 pid;
    char *hyprctl;
    char *address;
    GSubprocess *query;
    guint timeout;
};

static void message_clear(IslandMessage *message)
{
    g_free(message->app);
    g_free(message->title);
    g_free(message->body);
    g_free(message->desktop);
    g_free(message->icon);
    g_free(message->filter_app);
    g_free(message->filter_desktop);
}

static void history_free(gpointer data)
{
    HistoryEntry *entry = data;
    message_clear(&entry->message);
    g_clear_pointer(&entry->identity, g_variant_unref);
    g_clear_pointer(&entry->buttons, g_variant_unref);
    g_free(entry);
}

static void arrival_free(gpointer data)
{
    NativeArrival *arrival = data;
    island_inbox_message_free(arrival->message);
    g_clear_pointer(&arrival->identity, g_variant_unref);
    g_clear_pointer(&arrival->buttons, g_variant_unref);
    g_free(arrival);
}

static GList *history_find(IslandNotifications *n, guint id)
{
    for (GList *link = n->history.head; link; link = link->next) {
        const HistoryEntry *entry = link->data;
        if (entry->message.id == id)
            return link;
    }
    return NULL;
}

static GVariant *snapshot_find(GVariant *snapshot, guint id)
{
    if (!snapshot)
        return NULL;
    GVariantIter iter;
    g_variant_iter_init(&iter, snapshot);
    GVariant *dict;
    while ((dict = g_variant_iter_next_value(&iter))) {
        guint candidate;
        if (g_variant_lookup(dict, "id", "u", &candidate) && candidate == id)
            return dict;
        g_variant_unref(dict);
    }
    return NULL;
}

static gboolean has_default(GVariant *dict)
{
    if (!dict)
        return FALSE;
    g_autoptr(GVariant) actions = g_variant_lookup_value(dict, "actions", G_VARIANT_TYPE_STRING_ARRAY);
    if (!actions)
        return FALSE;
    for (gsize i = 0; i + 1 < g_variant_n_children(actions); i += 2) {
        const char *key;
        g_variant_get_child(actions, i, "&s", &key);
        if (g_str_equal(key, "default"))
            return TRUE;
    }
    return FALSE;
}

static char *desktop_id(GVariant *dict)
{
    const char *raw;
    if (!g_variant_lookup(dict, "desktop_entry", "&s", &raw) ||
        !g_ascii_isalnum(*raw) || strstr(raw, ".."))
        return NULL;
    for (const char *p = raw; *p; p++)
        if (!(g_ascii_isalnum(*p) || *p == '_' || *p == '-' || *p == '.'))
            return NULL;
    const gboolean has_suffix = g_str_has_suffix(raw, ".desktop");
    if (strlen(raw) > (has_suffix ? 255 : 247))
        return NULL;
    return has_suffix ? g_strdup(raw) : g_strconcat(raw, ".desktop", NULL);
}

static char *notification_fingerprint(GVariant *dict)
{
    g_autoptr(GBytes) bytes = g_variant_get_data_as_bytes(dict);
    return g_compute_checksum_for_bytes(G_CHECKSUM_SHA256, bytes);
}

/* The last two fields are used only on explicit fallback-enabled clicks. */
static GVariant *active_metadata_with_fingerprint(GVariant *dict, gboolean fallback,
                                                  const char *fingerprint)
{
    g_autofree char *desktop = fallback ? desktop_id(dict) : NULL;
    const char *sender = NULL;
    if (fallback)
        g_variant_lookup(dict, "sender", "&s", &sender);
    return g_variant_new("(bsss)", has_default(dict), fingerprint, desktop ? desktop : "",
                         sender ? sender : "");
}

static GVariant *active_metadata(GVariant *dict, gboolean fallback)
{
    g_autofree char *fingerprint = notification_fingerprint(dict);
    return active_metadata_with_fingerprint(dict, fallback, fingerprint);
}

static gboolean pending_id(const IslandNotifications *n, guint id)
{
    const IslandMessage *message;
    for (guint i = 0; (message = island_inbox_at(n->inbox, i)); i++)
        if (message->id == id)
            return TRUE;
    return FALSE;
}

static gboolean same_identity(GVariant *a, GVariant *b)
{
    if (!a || !b)
        return FALSE;
    const char *first, *second;
    g_variant_get_child(a, 1, "&s", &first);
    g_variant_get_child(b, 1, "&s", &second);
    return *first && g_str_equal(first, second);
}

static GVariant *active_snapshot(IslandNotifications *n)
{
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("a{u(bsss)}"));
    GVariantIter iter;
    g_variant_iter_init(&iter, n->snapshot);
    GVariant *dict;
    while ((dict = g_variant_iter_next_value(&iter))) {
        g_autoptr(GVariant) entry = dict;
        guint id;
        if (!g_variant_lookup(entry, "id", "u", &id) || !id)
            continue;
        const gboolean fallback = pending_id(n, id);
        const char *digest = n->snapshot_fingerprints ?
            g_hash_table_lookup(n->snapshot_fingerprints, GUINT_TO_POINTER(id)) : NULL;
        GVariant *metadata = n->native ? active_metadata(entry, fallback) :
            active_metadata_with_fingerprint(entry, fallback, digest ? digest : "");
        g_variant_builder_add(&builder, "{u@(bsss)}", id, metadata);
    }
    return g_variant_ref_sink(g_variant_builder_end(&builder));
}

static GVariant *active_find(GVariant *active, guint id)
{
    if (!active)
        return NULL;
    GVariantIter iter;
    g_variant_iter_init(&iter, active);
    GVariant *metadata;
    guint candidate;
    while (g_variant_iter_next(&iter, "{u@(bsss)}", &candidate, &metadata)) {
        if (candidate == id)
            return metadata;
        g_variant_unref(metadata);
    }
    return NULL;
}

static void history_store(IslandNotifications *n, const IslandMessage *message,
                          GVariant *identity, GVariant *buttons, gboolean active, GDateTime *now)
{
    GList *link = history_find(n, message->id);
    HistoryEntry *entry = link ? link->data : NULL;
    if (entry && ((!n->native && !entry->active) || message->transient)) {
        g_queue_delete_link(&n->history, link);
        history_free(entry);
        entry = NULL;
    }
    if (message->transient)
        return;
    if (!entry) {
        entry = g_new0(HistoryEntry, 1);
        entry->unread = TRUE;
        if (now)
            g_snprintf(entry->time, sizeof entry->time, "%02d:%02d",
                       g_date_time_get_hour(now), g_date_time_get_minute(now));
        g_queue_push_head(&n->history, entry);
        if (n->history.length > HISTORY_CAPACITY)
            history_free(g_queue_pop_tail(&n->history));
    }
    message_clear(&entry->message);
    g_clear_pointer(&entry->identity, g_variant_unref);
    g_clear_pointer(&entry->buttons, g_variant_unref);
    entry->buttons = active && buttons ? g_variant_ref(buttons) : NULL;
    entry->consumed = FALSE;
    entry->identity = identity ? g_variant_ref(identity) : NULL;
    entry->active = active;
    entry->message = (IslandMessage) {
        .id = message->id, .revision = message->revision, .action = active && message->action,
        .app = g_strdup(message->app), .title = g_strdup(message->title),
        .body = g_strdup(message->body), .desktop = g_strdup(message->desktop),
        .icon = g_strdup(message->icon),
        .filter_app = g_strdup(message->filter_app),
        .filter_desktop = g_strdup(message->filter_desktop),
    };
}

static gboolean visible_entry(const IslandNotifications *n, const HistoryEntry *entry)
{
    return n->center && island_inbox_allows_message(n->inbox, &entry->message);
}

static void native_pending_remove(IslandNotifications *n, guint id)
{
    if (!id) {
        g_queue_clear_full(&n->arrivals, arrival_free);
        return;
    }
    for (GList *link = n->arrivals.head; link; link = link->next) {
        NativeArrival *arrival = link->data;
        if (arrival->message->id == id) {
            g_queue_delete_link(&n->arrivals, link);
            arrival_free(arrival);
            return;
        }
    }
}

/* Native validates and bounds the pairs at ingress. Keep opaque keys separate
 * from presentation labels. Mirror does not advertise this contract. */
static GVariant *secondary_buttons(GVariant *dict)
{
    g_autoptr(GVariant) actions = g_variant_lookup_value(dict, "actions", G_VARIANT_TYPE_STRING_ARRAY);
    if (!actions)
        return NULL;
    GVariantBuilder buttons;
    g_variant_builder_init(&buttons, G_VARIANT_TYPE("a(ss)"));
    for (gsize i = 0; i + 1 < g_variant_n_children(actions); i += 2) {
        const char *key, *label;
        g_variant_get_child(actions, i, "&s", &key);
        if (g_str_equal(key, "default"))
            continue;
        g_variant_get_child(actions, i + 1, "&s", &label);
        g_variant_builder_add(&buttons, "(ss)", key, label);
    }
    g_autoptr(GVariant) result = g_variant_ref_sink(g_variant_builder_end(&buttons));
    if (!g_variant_n_children(result))
        return NULL;
    /* Stabilize strings borrowed from child tuples for the parent's lifetime. */
    g_variant_get_data(result);
    return g_steal_pointer(&result);
}

static void native_stage_history(IslandNotifications *n)
{
    g_autoptr(GVariant) arrivals = island_native_take_arrivals(n->native);
    GVariantIter iter;
    g_variant_iter_init(&iter, arrivals);
    GVariant *dict;
    while ((dict = g_variant_iter_next_value(&iter))) {
        g_autoptr(GVariant) item = dict;
        guint id;
        guint64 revision;
        if (!g_variant_lookup(item, "id", "u", &id) ||
            !g_variant_lookup(item, "arrival_revision", "t", &revision))
            continue;
        native_pending_remove(n, id);
        gboolean transient = FALSE;
        g_variant_lookup(item, "transient", "b", &transient);
        IslandMessage *message = transient ? g_new0(IslandMessage, 1)
                                           : island_inbox_decode(n->inbox, item, id);
        if (!message)
            continue;
        if (transient) {
            message->id = id;
            message->transient = TRUE;
        }
        NativeArrival *arrival = g_new0(NativeArrival, 1);
        arrival->message = message;
        arrival->revision = revision;
        if (!n->hide && !message->transient)
            arrival->buttons = secondary_buttons(item);
        if (!message->transient)
            arrival->identity = g_variant_ref_sink(active_metadata(item, TRUE));
        if (n->arrivals.length == ISLAND_NATIVE_CAPACITY)
            arrival_free(g_queue_pop_head(&n->arrivals));
        g_queue_push_tail(&n->arrivals, arrival);
    }
}

static void native_capture_history(IslandNotifications *n)
{
    if (g_queue_is_empty(&n->arrivals))
        return;
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    NativeArrival *arrival;
    while ((arrival = g_queue_pop_head(&n->arrivals))) {
        gboolean active = island_native_arrival_revision(n->native, arrival->message->id) ==
                          arrival->revision;
        history_store(n, arrival->message, arrival->identity, arrival->buttons, active, now);
        arrival_free(arrival);
    }
}

static gboolean click_matches(const FallbackClick *click, GVariant *snapshot, GHashTable *fingerprints)
{
    g_autoptr(GVariant) latest = NULL;
    GVariantIter iter;
    if (snapshot) {
        g_variant_iter_init(&iter, snapshot);
        GVariant *dict;
        while ((dict = g_variant_iter_next_value(&iter))) {
            g_autoptr(GVariant) item = dict;
            guint id;
            if (!g_variant_lookup(item, "id", "u", &id) || id != click->id)
                continue;
            if (latest)
                return FALSE;
            latest = g_steal_pointer(&item);
        }
    }
    if (click->expired || !latest)
        return click->expired && !latest;
    const char *expected;
    g_variant_get_child(click->identity, 1, "&s", &expected);
    g_autofree char *raw = fingerprints ? NULL : notification_fingerprint(latest);
    const char *actual = fingerprints ?
        g_hash_table_lookup(fingerprints, GUINT_TO_POINTER(click->id)) : raw;
    return *expected && !g_strcmp0(expected, actual) && (!click->mirror_invoke || has_default(latest));
}

static void cancel_fallback(IslandNotifications *n, guint id)
{
    if (n->click && (!id || n->click->id == id)) {
        if (n->click->query)
            g_subprocess_force_exit(n->click->query);
        g_cancellable_cancel(n->click->cancel);
        n->click = NULL;
    }
}

static void cancel_mirror_fetch(IslandNotifications *n)
{
    if (n->fetch)
        g_cancellable_cancel(n->fetch);
    g_clear_object(&n->fetch);
}

static void update_inbox(IslandNotifications *n)
{
    if (!n->snapshot)
        return;
    if (n->click && !click_matches(n->click, n->snapshot, n->snapshot_fingerprints))
        cancel_fallback(n, 0);
    if (!n->native && n->snapshot_rebase)
        island_inbox_update_boundary(n->inbox, n->snapshot);
    else
        island_inbox_update(n->inbox, n->snapshot);
    GVariant *active = active_snapshot(n);
    g_clear_pointer(&n->snapshot, g_variant_unref);
    g_clear_pointer(&n->snapshot_fingerprints, g_hash_table_unref);
    for (GList *link = n->history.head; link; link = link->next) {
        HistoryEntry *entry = link->data;
        g_autoptr(GVariant) current = (entry->active || entry->identity)
            ? active_find(active, entry->message.id) : NULL;
        if (current && entry->identity &&
            (!entry->active || !same_identity(current, entry->identity)))
            g_clear_pointer(&entry->identity, g_variant_unref);
        if (entry->active) {
            entry->active = current != NULL;
            if (entry->message.action || entry->buttons) {
                g_autoptr(GVariant) previous = active_find(n->active, entry->message.id);
                /* Do not invoke a replacement through an older history entry. */
                if (!same_identity(previous, current)) {
                    entry->message.action = FALSE;
                    g_clear_pointer(&entry->buttons, g_variant_unref);
                }
            }
        }
    }
    if (!n->native) {
        GHashTable *banners = g_hash_table_new(g_direct_hash, g_direct_equal);
        g_autoptr(GDateTime) now = NULL;
        const IslandMessage *message;
        for (guint i = 0; (message = island_inbox_at(n->inbox, i)); i++) {
            gpointer key = GUINT_TO_POINTER(message->id);
            g_autoptr(GVariant) previous = active_find(n->active, message->id);
            g_autoptr(GVariant) current = active_find(active, message->id);
            const gboolean unchanged = same_identity(previous, current);
            const int existing_seconds = GPOINTER_TO_INT(g_hash_table_lookup(n->mirror_banners, key));
            if (!unchanged && !n->snapshot_rebase && n->center) {
                if (!now)
                    now = g_date_time_new_now_local();
                IslandMessage row = *message;
                row.revision = ++n->pending_revision;
                history_store(n, &row, current, NULL, TRUE, now);
            }
            int seconds = unchanged || n->snapshot_rebase ? existing_seconds : 0;
            if (!seconds)
                seconds = n->fetch_banner_seconds;
            if (n->banners_suppressed || n->snapshot_suppressed)
                seconds = -ABS(seconds);
            g_hash_table_insert(banners, key, GINT_TO_POINTER(seconds));
        }
        g_hash_table_unref(n->mirror_banners);
        n->mirror_banners = banners;
    }
    g_clear_pointer(&n->active, g_variant_unref);
    n->active = active;
}

static void destroy(gpointer data)
{
    IslandNotifications *n = data;
    g_object_unref(n->cancel);
}

void island_notifications_free(IslandNotifications *n)
{
    if (!n)
        return;
    cancel_fallback(n, 0);
    cancel_mirror_fetch(n);
    g_cancellable_cancel(n->cancel);
    g_clear_object(&n->proxy);
    g_clear_pointer(&n->native, island_native_free);
    g_clear_pointer(&n->snapshot, g_variant_unref);
    g_clear_pointer(&n->snapshot_fingerprints, g_hash_table_unref);
    g_clear_pointer(&n->active, g_variant_unref);
    g_clear_pointer(&n->presented, g_variant_unref);
    g_clear_pointer(&n->mirror_dispatched, g_variant_unref);
    g_clear_pointer(&n->mirror_banners, g_hash_table_unref);
    g_clear_pointer(&n->mirror_private, g_hash_table_unref);
    g_queue_clear_full(&n->history, history_free);
    native_pending_remove(n, 0);
    island_inbox_free(n->inbox);
    g_free(n->owner);
    g_free(n->allow);
    g_free(n->block);
    g_rc_box_release_full(n, destroy);
}

static IslandNotifications *new_inbox(const char *allow, const char *block, gboolean hide,
                                      IslandNative *native)
{
    IslandNotifications *n = g_rc_box_new0(IslandNotifications);
    n->cancel = g_cancellable_new();
    n->allow = g_strdup(allow);
    n->block = g_strdup(block);
    n->hide = hide;
    n->native = native;
    n->banner_seconds = 4;
    n->inbox = native ? island_inbox_new_native(allow, block, hide) : island_inbox_new(allow, block, hide);
    return n;
}

IslandNotifications *island_notifications_native(const char *allow, const char *block,
    gboolean hide, int seconds, gboolean silent, gboolean dnd, IslandNativePolicy policy)
{
    IslandNative *native = island_native_new();
    if (!native)
        return NULL;
    island_native_set_hidden(native, hide || dnd);
    IslandNotifications *n = new_inbox(allow, block, hide, native);
    island_notifications_set_banner_policy(n, seconds, silent);
    n->dnd = dnd;
    /* Prime the empty baseline before accepting the first Notify. */
    n->snapshot = island_native_snapshot(native);
    update_inbox(n);
    n->native_revision = island_native_revision(native);
    if (!island_native_acquire(native, policy)) {
        island_notifications_free(n);
        return NULL;
    }
    return n;
}

IslandNotifications *island_notifications_new(const char *allow, const char *block, gboolean hide)
{
    GDBusProxy *proxy = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SESSION,
        G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START | G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES |
        G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS, NULL, NOTIFICATIONS, OBJECT_PATH,
        NOTIFICATIONS, NULL, NULL);
    if (!proxy)
        return NULL;
    IslandNotifications *n = new_inbox(allow, block, hide, NULL);
    n->proxy = proxy;
    n->owner = g_dbus_proxy_get_name_owner(proxy);
    n->mirror_banners = g_hash_table_new(g_direct_hash, g_direct_equal);
    n->mirror_private = g_hash_table_new(g_direct_hash, g_direct_equal);
    return n;
}

void island_notifications_enable_center(IslandNotifications *n)
{
    if (n) {
        n->center = TRUE;
        if (n->native && !n->dnd)
            island_native_enable_arrivals(n->native);
    }
}

void island_notifications_set_activation_provider(IslandNotifications *n, char *(*provider)(void))
{
    if (n && n->native)
        n->activation_provider = provider;
}

void island_notifications_enable_fallback(IslandNotifications *n)
{
    if (n)
        n->fallback = TRUE;
}

const IslandMessage *island_notifications_at(const IslandNotifications *n, guint index,
                                            const char **time, gboolean *unread)
{
    const HistoryEntry *entry = NULL;
    for (GList *link = n && n->center ? n->history.head : NULL; link; link = link->next) {
        if (visible_entry(n, link->data) && !index--) {
            entry = link->data;
            break;
        }
    }
    if (time)
        *time = entry ? entry->time : NULL;
    if (unread)
        *unread = entry && entry->unread;
    return entry ? &entry->message : NULL;
}

guint island_notifications_unread(const IslandNotifications *n)
{
    guint count = 0;
    for (GList *link = n && n->center ? n->history.head : NULL; link; link = link->next) {
        const HistoryEntry *entry = link->data;
        count += visible_entry(n, entry) && entry->unread;
    }
    return count;
}

guint island_notifications_count(const IslandNotifications *n)
{
    guint count = 0;
    for (GList *link = n && n->center ? n->history.head : NULL; link; link = link->next)
        count += visible_entry(n, link->data);
    return count;
}

void island_notifications_read(IslandNotifications *n, guint id)
{
    GList *link = n ? history_find(n, id) : NULL;
    if (link && visible_entry(n, link->data))
        ((HistoryEntry *)link->data)->unread = FALSE;
}

static void poll_native(IslandNotifications *n);

/* A click on an old row must not remove or activate its replacement. */
static gboolean replaced_row(IslandNotifications *n, guint id)
{
    GList *link = n->native && id ? history_find(n, id) : NULL;
    if (!link)
        return FALSE;
    const HistoryEntry *entry = link->data;
    const guint64 current = island_native_arrival_revision(n->native, id);
    return current && current != entry->message.revision;
}

gboolean island_notifications_pending(const IslandNotifications *n, guint id)
{
    return n && n->click && n->click->id == id;
}

gboolean island_notifications_focused(const IslandNotifications *n, guint id, guint64 revision)
{
    return n && id && !n->launch_requested && n->result_id == id && n->result_revision == revision;
}

gboolean island_notifications_launch_requested(const IslandNotifications *n, guint id, guint64 revision)
{
    return n && id && n->launch_requested && n->result_id == id && n->result_revision == revision;
}

static guint visible_buttons(IslandNotifications *n, const HistoryEntry *entry)
{
    if (!entry->active || !entry->buttons || n->hide || n->dnd || !n->native ||
        !island_native_actions_live(n->native, entry->message.id, entry->message.revision))
        return 0;
    return g_variant_n_children(entry->buttons);
}

guint island_notifications_actions(IslandNotifications *n, guint id, guint64 revision,
                                   const char **labels, guint capacity)
{
    GList *link = n && labels ? history_find(n, id) : NULL;
    const HistoryEntry *entry = link ? link->data : NULL;
    if (!entry || !visible_entry(n, entry) || entry->message.revision != revision)
        return 0;
    guint count = visible_buttons(n, entry);
    count = MIN(count, capacity);
    for (guint i = 0; i < count; i++)
        g_variant_get_child(entry->buttons, i, "(&s&s)", NULL, &labels[i]);
    return count;
}

static gboolean banner_hidden(const IslandNotifications *n, const IslandMessage *message)
{
    if (n->banners_suppressed)
        return TRUE;
    if (n->native)
        return message->revision <= n->suppressed_revision;
    return GPOINTER_TO_INT(g_hash_table_lookup(n->mirror_banners, GUINT_TO_POINTER(message->id))) < 0;
}

static const IslandMessage *banner_head(const IslandNotifications *n)
{
    const IslandMessage *message;
    for (guint i = 0; (message = island_inbox_at(n->inbox, i)); i++)
        if (!banner_hidden(n, message) &&
            (!n->click || !n->click->mirror_invoke || n->click->id != message->id))
            return message;
    return NULL;
}

const IslandMessage *island_notifications_peek(const IslandNotifications *n)
{
    return n && !n->dnd && (n->native ? island_native_owned(n->native) : n->mirror_ready)
        ? banner_head(n) : NULL;
}

static void native_sync_queue(IslandNotifications *n)
{
    /* Persistence covers the notification, not just its buttons. Hold only
     * the exact revision still in the queue or retained by the center.
     * Native ignores holds for explicit application deadlines. */
    guint count = 0, ids[2 * ISLAND_NATIVE_CAPACITY + HISTORY_CAPACITY];
    const IslandMessage *message;
    for (guint i = 0; (message = island_inbox_at(n->inbox, i)); i++)
        if (message->default_timeout && !banner_hidden(n, message))
            ids[count++] = message->id;
    /* Pending history replacements may no longer have a queued banner. */
    for (GList *link = n->arrivals.head; link; link = link->next) {
        const NativeArrival *arrival = link->data;
        message = arrival->message;
        if (message->default_timeout && !message->transient &&
            island_native_arrival_revision(n->native, message->id) == arrival->revision)
            ids[count++] = message->id;
    }
    for (GList *link = n->history.head; link; link = link->next) {
        const HistoryEntry *entry = link->data;
        if (entry->active && island_native_arrival_revision(n->native, entry->message.id) ==
                             entry->message.revision)
            ids[count++] = entry->message.id;
    }
    island_native_sync_queue(n->native, ids, count);
}

void island_notifications_remove(IslandNotifications *n, guint id)
{
    if (!n)
        return;
    /* A banner click can still be awaiting verification with the center off. */
    cancel_fallback(n, id);
    if (!n->center || replaced_row(n, id))
        return;
    GList *selected = id ? history_find(n, id) : NULL;
    if (id && (!selected || !visible_entry(n, selected->data)))
        return;
    if (n->native) {
        poll_native(n);
        native_pending_remove(n, id);
        if (id)
            island_native_close(n->native, id, 2);
        else {
            for (GList *l = n->history.head; l; l = l->next) {
                const HistoryEntry *entry = l->data;
                if (visible_entry(n, entry) && !replaced_row(n, entry->message.id))
                    island_native_close(n->native, entry->message.id, 2);
            }
            const IslandMessage *m;
            for (guint i = 0; (m = island_inbox_at(n->inbox, i)); i++)
                island_native_close(n->native, m->id, 2);
        }
    } else
        update_inbox(n);
    if (!id) {
        for (GList *link = n->history.head; link;) {
            GList *next = link->next;
            if (visible_entry(n, link->data)) {
                history_free(link->data);
                g_queue_delete_link(&n->history, link);
            }
            link = next;
        }
        island_inbox_clear(n->inbox);
    } else {
        GList *link = history_find(n, id);
        if (link) {
            history_free(link->data);
            g_queue_delete_link(&n->history, link);
        }
        island_inbox_remove(n->inbox, id);
    }
    if (n->native)
        native_sync_queue(n);
}

static void mirror_click_received(GObject *source, GAsyncResult *result, gpointer data);

static void mirror_invoke(GDBusConnection *bus, const char *owner, guint id)
{
    /* A unique name prevents dispatch to a successor of the displayed daemon. */
    g_dbus_connection_call(bus, owner, OBJECT_PATH, NOTIFICATIONS, "InvokeAction",
        g_variant_new("(us)", id, "default"), NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START,
        1000, NULL, NULL, NULL);
}

static void verify_mirror_click(IslandNotifications *n, const FallbackClick *probe, char *owner)
{
    cancel_fallback(n, 0);
    FallbackClick *click = g_new(FallbackClick, 1);
    *click = *probe;
    click->identity = g_variant_ref(probe->identity);
    click->owner = owner;
    click->n = g_rc_box_acquire(n);
    click->cancel = g_cancellable_new();
    n->click = click;
    g_dbus_connection_call(g_dbus_proxy_get_connection(n->proxy), click->owner, OBJECT_PATH,
        NOTIFICATIONS, "GetNotifications", NULL, G_VARIANT_TYPE("(aa{sv})"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, click->cancel, mirror_click_received, click);
}

static gboolean invoke_action(IslandNotifications *n, guint id, guint64 revision, const char *key,
                               GVariant *identity)
{
    if (n->native) {
        g_autoptr(GVariant) snapshot = island_native_snapshot(n->native);
        g_autoptr(GVariant) latest = snapshot_find(snapshot, id);
        if (latest && !n->dnd) {
            g_autoptr(GVariant) previous = active_find(n->active, id);
            g_autoptr(GVariant) current = g_variant_ref_sink(active_metadata(latest, FALSE));
            if (same_identity(previous, current)) {
                g_autofree char *token = n->activation_provider ? n->activation_provider() : NULL;
                return island_native_invoke_key(n->native, id, revision, key, token);
            }
        }
        return FALSE;
    }
    if (!g_str_equal(key, "default") || !n->mirror_can_invoke)
        return FALSE;
    g_autofree char *owner = g_dbus_proxy_get_name_owner(n->proxy);
    if (!n->mirror_ready || !owner || g_strcmp0(owner, n->owner))
        return FALSE;
    g_autoptr(GVariant) current = active_find(n->active, id);
    if (!same_identity(identity ? identity : current, current))
        return FALSE;
    gboolean action = FALSE;
    g_variant_get_child(current, 0, "b", &action);
    FallbackClick probe = { .id = id, .identity = current, .mirror_invoke = TRUE };
    if (!action || (n->snapshot && !click_matches(&probe, n->snapshot, n->snapshot_fingerprints)))
        return FALSE;
    /* A replacement can arrive between polls and look identical when hidden.
     * Verify the exact raw dictionary before asking the original daemon to act. */
    verify_mirror_click(n, &probe, g_steal_pointer(&owner));
    return FALSE; /* Verification is pending; nothing was dispatched yet. */
}

static gboolean safe_exec(const char *exec)
{
    if (!exec || !*exec || *exec == '-')
        return FALSE;
    /* A plain executable, optionally followed by one standard, empty file/URI slot. */
    const char *p = exec;
    while (g_ascii_isalnum(*p) || (*p && strchr("/._+-", *p)))
        p++;
    if (p == exec)
        return FALSE;
    if (!*p)
        return TRUE;
    if (*p != ' ')
        return FALSE;
    while (*p == ' ')
        p++;
    return g_str_equal(p, "%f") || g_str_equal(p, "%F") ||
           g_str_equal(p, "%u") || g_str_equal(p, "%U");
}

static void launch_desktop(FallbackClick *click)
{
    const char *id;
    g_variant_get_child(click->identity, 2, "&s", &id);
    g_autoptr(GDesktopAppInfo) app = g_desktop_app_info_new(id);
    if (!app || g_strcmp0(g_app_info_get_id(G_APP_INFO(app)), id) ||
        g_desktop_app_info_get_is_hidden(app) || !g_app_info_should_show(G_APP_INFO(app)))
        return;
    g_autofree char *terminal = g_desktop_app_info_get_string(app, "Terminal");
    g_autofree char *exec = g_desktop_app_info_get_string(app, "Exec");
    if ((terminal && !g_str_equal(terminal, "false")) || !safe_exec(exec))
        return;
    /* GIO handles D-Bus activation for eligible desktop entries. Only the
     * original sender (including a portal) knows a notification target. */
    if (g_app_info_launch(G_APP_INFO(app), NULL, NULL, NULL)) {
        click->n->result_id = click->id;
        click->n->result_revision = click->revision;
        click->n->launch_requested = TRUE;
    }
}

static void fallback_free(FallbackClick *click)
{
    IslandNotifications *n = click->n;
    if (n->click == click)
        n->click = NULL;
    g_object_unref(click->cancel);
    g_variant_unref(click->identity);
    g_free(click->owner);
    g_clear_handle_id(&click->timeout, g_source_remove);
    g_clear_object(&click->query);
    g_free(click->hyprctl);
    g_free(click->address);
    g_free(click);
    g_rc_box_release_full(n, destroy);
}

static gboolean focus_timeout(gpointer data)
{
    FallbackClick *click = data;
    click->timeout = 0;
    if (click->n->click == click)
        cancel_fallback(click->n, click->id);
    return G_SOURCE_REMOVE;
}

static gboolean focus_still_current(FallbackClick *click)
{
    IslandNotifications *n = click->n;
    if (n->click != click || !island_native_owned(n->native))
        return FALSE;
    if (click->from_history) {
        GList *link = history_find(n, click->id);
        const HistoryEntry *entry = link ? link->data : NULL;
        if (!entry || entry->message.revision != click->revision)
            return FALSE;
    }
    g_autoptr(GVariant) latest = island_native_snapshot(n->native);
    return click_matches(click, latest, NULL);
}

static void focus_checked(GObject *source, GAsyncResult *result, gpointer data)
{
    FallbackClick *click = data;
    IslandNotifications *n = click->n;
    g_autofree char *json = NULL;
    if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &json, NULL, NULL) &&
        g_subprocess_get_successful(G_SUBPROCESS(source)) && focus_still_current(click)) {
        g_autoptr(JsonParser) parser = json_parser_new();
        if (json && json_parser_load_from_data(parser, json, -1, NULL)) {
            JsonNode *root = json_parser_get_root(parser);
            JsonNode *address = root && JSON_NODE_HOLDS_OBJECT(root) ?
                json_object_get_member(json_node_get_object(root), "address") : NULL;
            if (address && json_node_get_value_type(address) == G_TYPE_STRING &&
                !g_strcmp0(json_node_get_string(address), click->address)) {
                n->result_id = click->id;
                n->result_revision = click->revision;
                n->launch_requested = FALSE;
            }
        }
    }
    fallback_free(click);
}

static void focus_dispatched(GObject *source, GAsyncResult *result, gpointer data)
{
    FallbackClick *click = data;
    if (g_subprocess_wait_check_finish(G_SUBPROCESS(source), result, NULL) &&
        focus_still_current(click)) {
        g_clear_object(&click->query);
        click->query = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
            G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, click->hyprctl, "-j", "activewindow", NULL);
        if (click->query) {
            g_subprocess_communicate_utf8_async(click->query, NULL, click->cancel, focus_checked, click);
            return;
        }
    }
    fallback_free(click);
}

static void clients_received(GObject *source, GAsyncResult *result, gpointer data)
{
    FallbackClick *click = data;
    g_autofree char *json = NULL;
    if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &json, NULL, NULL) &&
        g_subprocess_get_successful(G_SUBPROCESS(source)) && focus_still_current(click)) {
        const char *desktop;
        gboolean action;
        g_variant_get(click->identity, "(b&s&s&s)", &action, NULL, &desktop, NULL);
        g_autoptr(GDesktopAppInfo) app = *desktop ? g_desktop_app_info_new(desktop) : NULL;
        const char *wm = app ? g_desktop_app_info_get_startup_wm_class(app) : NULL;
        g_autofree char *address = island_focus_target(json, desktop, wm, click->pid);
        if (address && *address) {
            g_autofree char *selector =
                g_strdup_printf("hl.dsp.focus({window=\"address:%s\"})", address);
            g_clear_object(&click->query);
            click->query = g_subprocess_new(
                G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                NULL, click->hyprctl, "dispatch", selector, NULL);
            if (click->query) {
                click->address = g_steal_pointer(&address);
                g_subprocess_wait_check_async(click->query, click->cancel, focus_dispatched, click);
                return;
            }
        } else if (address && !action && app) {
            /* Never launch a duplicate for ambiguous windows or replay a lost action. */
            launch_desktop(click);
        }
    }
    fallback_free(click);
}

static void sender_resolved(GObject *source, GAsyncResult *result, gpointer data)
{
    FallbackClick *click = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(
        G_DBUS_CONNECTION(source), result, NULL);
    if (reply)
        g_variant_get(reply, "(u)", &click->pid);
    if (focus_still_current(click))
        click->query = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
            G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, click->hyprctl, "-j", "clients", NULL);
    if (!click->query) {
        fallback_free(click);
        return;
    }
    click->timeout = g_timeout_add(1000, focus_timeout, click);
    g_subprocess_communicate_utf8_async(click->query, NULL, click->cancel, clients_received, click);
}

static gboolean focus_window(IslandNotifications *n, guint id, guint64 revision,
                             GVariant *identity, gboolean from_history)
{
    if (!n->native || !identity || n->dnd || !g_getenv("HYPRLAND_INSTANCE_SIGNATURE"))
        return FALSE;
    const guint64 live = island_native_arrival_revision(n->native, id);
    if (live != revision && (live || !from_history))
        return FALSE;
    const char *sender;
    g_variant_get_child(identity, 3, "&s", &sender);
    if (!g_dbus_is_unique_name(sender))
        return FALSE;
    g_autofree char *helper = g_find_program_in_path("hyprctl");
    if (!helper)
        return FALSE;
    FallbackClick *click = g_new0(FallbackClick, 1);
    click->n = g_rc_box_acquire(n);
    click->id = id;
    click->revision = revision;
    click->from_history = from_history;
    click->expired = !live;
    click->identity = g_variant_ref(identity);
    click->cancel = g_cancellable_new();
    click->hyprctl = g_steal_pointer(&helper);
    n->click = click;
    g_dbus_connection_call(island_native_connection(n->native), "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetConnectionUnixProcessID",
        g_variant_new("(s)", sender), G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
        500, click->cancel, sender_resolved, click);
    return TRUE;
}

static void mirror_click_received(GObject *object, GAsyncResult *result, gpointer data)
{
    FallbackClick *click = data;
    IslandNotifications *n = click->n;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, NULL);
    if (reply && n->click == click) {
        g_autofree char *owner = g_dbus_proxy_get_name_owner(n->proxy);
        g_autoptr(GVariant) latest = g_variant_get_child_value(reply, 0);
        if (!g_strcmp0(owner, click->owner) && click_matches(click, latest, NULL) &&
            (!n->snapshot || click_matches(click, n->snapshot, n->snapshot_fingerprints))) {
            if (click->mirror_invoke) {
                mirror_invoke(G_DBUS_CONNECTION(object), click->owner, click->id);
                /* Leave borrowed banner data valid until the next UI poll. */
                g_clear_pointer(&n->mirror_dispatched, g_variant_unref);
                n->mirror_dispatched = g_variant_ref(click->identity);
                n->mirror_dispatched_id = click->id;
            } else
                launch_desktop(click);
        }
    }
    fallback_free(click);
}

static void fallback_open(IslandNotifications *n, guint id, guint64 revision,
                          GVariant *identity, gboolean expired)
{
    if (!identity)
        return;
    gboolean action;
    const char *desktop;
    g_variant_get(identity, "(b&s&s&s)", &action, NULL, &desktop, NULL);
    /* A lost action is not permission to launch a new app window. */
    if (!*desktop || action)
        return;
    FallbackClick probe = { .n = n, .id = id, .revision = revision,
                            .identity = identity, .expired = expired };
    if (n->native) {
        g_autoptr(GVariant) latest = island_native_snapshot(n->native);
        if (!n->dnd && click_matches(&probe, latest, NULL))
            launch_desktop(&probe);
        return;
    }
    g_autofree char *owner = g_dbus_proxy_get_name_owner(n->proxy);
    if (!n->mirror_ready || !owner || g_strcmp0(owner, n->owner))
        return;
    g_autoptr(GVariant) current = active_find(n->active, id);
    if ((expired ? current != NULL : !same_identity(current, identity)) ||
        (n->snapshot && !click_matches(&probe, n->snapshot, n->snapshot_fingerprints)))
        return;
    verify_mirror_click(n, &probe, g_steal_pointer(&owner));
}

gboolean island_notifications_activate(IslandNotifications *n, guint id, guint64 revision, int index)
{
    GList *link = n ? history_find(n, id) : NULL;
    if (!link || !visible_entry(n, link->data) || n->dnd || replaced_row(n, id) ||
        (n->native && !island_native_owned(n->native)))
        return FALSE;
    HistoryEntry *entry = link->data;
    if (entry->message.revision != revision || entry->consumed ||
        (index == -1 && island_notifications_pending(n, id)))
        return FALSE;
    const gboolean button = index >= 0 && (guint)index < visible_buttons(n, entry);
    if (!button && index != -1)
        return FALSE;
    n->result_id = 0;
    entry->unread = FALSE;
    cancel_fallback(n, 0);
    gboolean dispatched = FALSE;
    /* Once a click selects an action, success or failure ends this route.
     * Only a body click without a default can use the application fallback. */
    const gboolean action = button || (entry->active && entry->message.action);
    if (action) {
        const char *key = "default";
        if (button)
            g_variant_get_child(entry->buttons, index, "(&s&s)", &key, NULL);
        dispatched = invoke_action(n, id, revision, key, entry->identity);
        if (dispatched && n->native && !island_native_arrival_revision(n->native, id))
            entry->consumed = TRUE;
    } else if (n->fallback && entry->identity) {
        if (!focus_window(n, id, revision, entry->identity, TRUE))
            fallback_open(n, id, revision, entry->identity, !entry->active);
    }
    /* A rejected stale Mirror click must not consume the replacement banner
     * before the next read can identify it. */
    if (!action || n->native)
        island_inbox_remove(n->inbox, id);
    if (n->native)
        native_sync_queue(n);
    return dispatched;
}

gboolean island_notifications_open(IslandNotifications *n, guint id)
{
    GList *link = n ? history_find(n, id) : NULL;
    if (!link)
        return FALSE;
    const HistoryEntry *entry = link->data;
    return island_notifications_activate(n, id, entry->message.revision, -1);
}

typedef struct {
    IslandNotifications *n;
    GCancellable *cancel;
    char *owner;
} MirrorFetch;

static GVariant *mirror_snapshot(IslandNotifications *n, GVariant *raw)
{
    GHashTable *private = g_hash_table_new(g_direct_hash, g_direct_equal);
    GHashTable *fingerprints = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("aa{sv}"));
    GVariantIter iter;
    g_variant_iter_init(&iter, raw);
    GVariant *dict;
    while ((dict = g_variant_iter_next_value(&iter))) {
        g_autoptr(GVariant) item = dict;
        guint id;
        if (!g_variant_lookup(item, "id", "u", &id) || !id)
            continue;
        gpointer key = GUINT_TO_POINTER(id);
        if (g_hash_table_contains(fingerprints, key))
            g_hash_table_insert(fingerprints, key, NULL); /* Ambiguous ID; fail closed. */
        else
            g_hash_table_insert(fingerprints, key, notification_fingerprint(item));
        if (n->hide || n->mirror_private_boundary || g_hash_table_contains(n->mirror_private, key)) {
            g_hash_table_add(private, key);
            g_autoptr(GVariant) redacted = island_notification_redact_dict(item);
            g_variant_builder_add_value(&builder, redacted);
        } else
            g_variant_builder_add_value(&builder, item);
    }
    g_hash_table_unref(n->mirror_private);
    n->mirror_private = private;
    g_clear_pointer(&n->snapshot_fingerprints, g_hash_table_unref);
    n->snapshot_fingerprints = fingerprints;
    n->mirror_private_boundary = FALSE;
    return g_variant_ref_sink(g_variant_builder_end(&builder));
}

static void received(GObject *object, GAsyncResult *result, gpointer data)
{
    MirrorFetch *fetch = data;
    IslandNotifications *n = fetch->n;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, &error);
    if (n->fetch == fetch->cancel) {
        g_clear_object(&n->fetch);
        g_autofree char *owner = g_dbus_proxy_get_name_owner(n->proxy);
        if (g_strcmp0(owner, fetch->owner)) {
            /* poll_mirror will establish the new owner's baseline. */
        } else if (reply) {
            g_autoptr(GVariant) raw = g_variant_get_child_value(reply, 0);
            n->snapshot = mirror_snapshot(n, raw);
            n->snapshot_suppressed = n->fetch_suppressed;
            n->snapshot_rebase = n->mirror_rebase;
            n->mirror_rebase = FALSE;
            n->mirror_ready = TRUE;
        } else {
            /* A standard daemon need not implement this extension. Do not
             * probe again until the bus name moves to a different owner. */
            n->mirror_unsupported =
                g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD) ||
                g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE) ||
                g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_OBJECT) ||
                g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS) ||
                g_error_matches(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
            /* Retry the boundary read before re-enabling mirror banners. */
            n->mirror_boundary |= n->fetch_suppressed;
            n->next_poll = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
            n->mirror_ready = FALSE;
            cancel_fallback(n, 0);
        }
    }
    g_object_unref(fetch->cancel);
    g_free(fetch->owner);
    g_free(fetch);
    g_rc_box_release_full(n, destroy);
}

typedef struct {
    IslandNotifications *n;
    char *owner;
} MirrorProbe;

static void mirror_methods(GObject *source, GAsyncResult *result, gpointer data)
{
    MirrorProbe *probe = data;
    IslandNotifications *n = probe->n;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);
    if (reply && g_variant_get_size(reply) <= 65536 &&
        !g_cancellable_is_cancelled(n->cancel) && !g_strcmp0(probe->owner, n->owner)) {
        const char *xml;
        g_variant_get(reply, "(&s)", &xml);
        g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(xml, NULL);
        GDBusInterfaceInfo *api = node ? g_dbus_node_info_lookup_interface(node, NOTIFICATIONS) : NULL;
        GDBusMethodInfo *method = api ? g_dbus_interface_info_lookup_method(api, "InvokeAction") : NULL;
        GDBusArgInfo **args = method ? method->in_args : NULL;
        n->mirror_can_invoke = args && args[0] && args[1] && !args[2] &&
            g_str_equal(args[0]->signature, "u") && g_str_equal(args[1]->signature, "s");
    }
    g_free(probe->owner);
    g_free(probe);
    g_rc_box_release_full(n, destroy);
}

static void poll_mirror(IslandNotifications *n, gint64 now)
{
    g_autofree char *owner = g_dbus_proxy_get_name_owner(n->proxy);
    if (g_strcmp0(owner, n->owner)) {
        cancel_fallback(n, 0);
        cancel_mirror_fetch(n);
        g_free(n->owner);
        n->owner = g_steal_pointer(&owner);
        island_inbox_free(n->inbox);
        n->inbox = island_inbox_new(n->allow, n->block, n->hide);
        g_hash_table_remove_all(n->mirror_banners);
        g_hash_table_remove_all(n->mirror_private);
        g_clear_pointer(&n->snapshot, g_variant_unref);
        g_clear_pointer(&n->snapshot_fingerprints, g_hash_table_unref);
        g_clear_pointer(&n->active, g_variant_unref);
        g_clear_pointer(&n->mirror_dispatched, g_variant_unref);
        for (GList *link = n->history.head; link; link = link->next) {
            HistoryEntry *entry = link->data;
            entry->active = entry->message.action = FALSE;
            g_clear_pointer(&entry->identity, g_variant_unref);
        }
        n->mirror_ready = n->mirror_unsupported = n->mirror_can_invoke = FALSE;
        n->mirror_probed = FALSE;
        n->next_poll = 0;
    }
    if (!n->owner || n->mirror_unsupported)
        return;
    if (!n->mirror_probed) {
        n->mirror_probed = TRUE;
        MirrorProbe *probe = g_new(MirrorProbe, 1);
        probe->n = g_rc_box_acquire(n);
        probe->owner = g_strdup(n->owner);
        g_dbus_connection_call(g_dbus_proxy_get_connection(n->proxy), probe->owner, OBJECT_PATH,
            "org.freedesktop.DBus.Introspectable", "Introspect", NULL, G_VARIANT_TYPE("(s)"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, n->cancel, mirror_methods, probe);
    }
    update_inbox(n);
    if (n->mirror_dispatched) {
        g_autoptr(GVariant) current = active_find(n->active, n->mirror_dispatched_id);
        if (same_identity(current, n->mirror_dispatched))
            island_inbox_remove(n->inbox, n->mirror_dispatched_id);
        g_clear_pointer(&n->mirror_dispatched, g_variant_unref);
    }
    /* The extension exposes the active list only. Do not fetch daemon history. */
    if (!n->fetch && now >= n->next_poll) {
        n->fetch = g_cancellable_new();
        MirrorFetch *fetch = g_new(MirrorFetch, 1);
        *fetch = (MirrorFetch){g_rc_box_acquire(n), g_object_ref(n->fetch), g_strdup(n->owner)};
        n->fetch_suppressed = n->banners_suppressed || n->mirror_boundary;
        n->fetch_banner_seconds = n->banner_seconds;
        n->mirror_boundary = FALSE;
        n->next_poll = now + 400000;
        g_dbus_connection_call(g_dbus_proxy_get_connection(n->proxy), n->owner, OBJECT_PATH,
            NOTIFICATIONS, "GetNotifications", NULL, G_VARIANT_TYPE("(aa{sv})"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, n->fetch, received, fetch);
    }
}

void island_notifications_set_banner_policy(IslandNotifications *n, int seconds, gboolean silent)
{
    if (!n)
        return;
    n->banner_seconds = seconds;
    if (n->native)
        island_native_set_banner_policy(n->native, seconds, silent);
}

int island_notifications_banner_seconds(const IslandNotifications *n, guint id)
{
    if (n->native)
        return island_native_banner_seconds(n->native, id);
    const int seconds = GPOINTER_TO_INT(g_hash_table_lookup(n->mirror_banners, GUINT_TO_POINTER(id)));
    return seconds ? ABS(seconds) : n->banner_seconds;
}

void island_notifications_suppress_banners(IslandNotifications *n, gboolean suppress)
{
    if (!n || n->banners_suppressed == !!suppress)
        return;
    g_clear_pointer(&n->presented, g_variant_unref);
    n->presented_id = n->presented_revision = 0;
    if (n->native) {
        /* Revisions identify arrivals even when a sender replaces an active ID. */
        if (!suppress)
            n->suppressed_revision = island_native_revision(n->native);
        n->banners_suppressed = suppress;
        if (suppress)
            n->sounded = 0;
    } else if (suppress) {
        n->banners_suppressed = TRUE;
        n->snapshot_suppressed = n->fetch_suppressed = TRUE;
        const IslandMessage *message;
        for (guint i = 0; (message = island_inbox_at(n->inbox, i)); i++)
            g_hash_table_insert(n->mirror_banners, GUINT_TO_POINTER(message->id),
                GINT_TO_POINTER(-island_notifications_banner_seconds(n, message->id)));
    } else {
        /* Mirror has no arrival signals; a boundary snapshot accounts for notices
         * received since the last poll, even if its reply arrives after resume. */
        n->mirror_boundary = TRUE;
        n->next_poll = 0;
        n->banners_suppressed = FALSE;
        poll_mirror(n, g_get_monotonic_time());
    }
}

static void poll_native(IslandNotifications *n)
{
    if (n->dnd)
        return;
    const guint64 revision = island_native_revision(n->native);
    if (revision != n->native_revision) {
        n->native_revision = revision;
        n->snapshot = island_native_snapshot(n->native);
        update_inbox(n);
        if (n->center)
            native_stage_history(n);
    }
}

IslandNotificationsSettings *island_notifications_prepare_settings(const IslandNotifications *n,
    gboolean center, gboolean fallback, gboolean hide, const char *allow, const char *block)
{
    if (!n)
        return NULL;
    const gboolean filter_changed = g_strcmp0(n->allow, allow) || g_strcmp0(n->block, block);
    if (!filter_changed && n->center == center && n->fallback == fallback && n->hide == hide)
        return NULL;
    IslandNotificationsSettings *settings = g_new0(IslandNotificationsSettings, 1);
    settings->center = center;
    settings->fallback = fallback;
    settings->hide = hide;
    if (filter_changed) {
        settings->allow = g_strdup(allow);
        settings->block = g_strdup(block);
        settings->filter = island_inbox_filter_new(allow, block);
    }
    return settings;
}

void island_notifications_settings_free(IslandNotificationsSettings *settings)
{
    if (!settings)
        return;
    island_inbox_filter_free(settings->filter);
    g_free(settings->allow);
    g_free(settings->block);
    g_free(settings);
}

static void redact_history(IslandNotifications *n)
{
    for (GList *link = n->history.head; link; link = link->next) {
        HistoryEntry *entry = link->data;
        g_clear_pointer(&entry->message.title, g_free);
        g_clear_pointer(&entry->message.body, g_free);
        g_clear_pointer(&entry->buttons, g_variant_unref);
        /* The prior fingerprint was computed over unredacted content. */
        g_clear_pointer(&entry->identity, g_variant_unref);
        if (!n->native)
            entry->message.action = FALSE;
    }
}

void island_notifications_apply_settings(IslandNotifications *n, IslandNotificationsSettings *settings)
{
    if (!settings)
        return;
    cancel_fallback(n, 0);
    g_clear_pointer(&n->presented, g_variant_unref);
    g_clear_pointer(&n->mirror_dispatched, g_variant_unref);
    n->presented_id = n->presented_revision = 0;
    n->result_id = 0;

    /* Process known arrivals against the old policy, so widening a filter or
     * reenabling the center never introduces a backlog. */
    if (n->native) {
        poll_native(n);
        native_capture_history(n);
    } else {
        g_autofree char *owner = g_dbus_proxy_get_name_owner(n->proxy);
        if (g_strcmp0(owner, n->owner)) {
            g_clear_pointer(&n->snapshot, g_variant_unref);
            g_clear_pointer(&n->snapshot_fingerprints, g_hash_table_unref);
        } else
            update_inbox(n);
        /* Mirror has no arrival signals or revision. Ignore a stale reply;
         * the first fresh snapshot after a visibility change seeds unknown IDs. */
        if (n->fetch && n->fetch_suppressed)
            n->mirror_boundary = TRUE;
        cancel_mirror_fetch(n);
        n->next_poll = 0;
        n->mirror_rebase |= settings->filter != NULL || n->hide != settings->hide ||
            (!n->center && settings->center);
        n->mirror_private_boundary |= n->hide && !settings->hide;
    }

    if (settings->filter) {
        g_free(n->allow);
        g_free(n->block);
        n->allow = g_steal_pointer(&settings->allow);
        n->block = g_steal_pointer(&settings->block);
        island_inbox_set_filter(n->inbox, g_steal_pointer(&settings->filter));
    }
    const gboolean privacy_changed = n->hide != settings->hide;
    const gboolean redact = settings->hide && privacy_changed;
    if (privacy_changed) {
        island_inbox_set_hidden(n->inbox, settings->hide);
        if (n->native)
            island_native_set_hidden(n->native, settings->hide || n->dnd);
    }
    n->hide = settings->hide;
    n->fallback = settings->fallback;
    n->center = settings->center;
    if (redact)
        redact_history(n);
    if (redact || (!n->native && privacy_changed)) {
        g_clear_pointer(&n->active, g_variant_unref);
    }
    if (n->native) {
        island_native_set_arrivals(n->native, n->center && !n->dnd);
        if (redact && !n->dnd) {
            n->snapshot = island_native_snapshot(n->native);
            n->native_revision = island_native_revision(n->native);
            update_inbox(n);
            /* Only the sanitized default action can survive, on the exact
             * same arrival. Do not treat redaction as a replacement. */
            for (GList *link = n->history.head; link; link = link->next) {
                HistoryEntry *entry = link->data;
                if (!entry->active ||
                    island_native_arrival_revision(n->native, entry->message.id) != entry->message.revision)
                    continue;
                g_autoptr(GVariant) current = active_find(n->active, entry->message.id);
                if (current)
                    g_variant_get_child(current, 0, "b", &entry->message.action);
            }
        }
        native_sync_queue(n);
    }

    const IslandMessage *head = island_notifications_peek(n);
    if (head) {
        n->presented_id = head->id;
        n->presented_revision = head->revision;
        if (n->fallback)
            n->presented = active_find(n->active, head->id);
    }
}

static void sound_once(IslandNotifications *n, const IslandMessage *head, gint64 now)
{
    if (head->silent || n->sounded == head->id)
        return;
    n->sounded = head->id;
    if (now < n->sound_after)
        return;
    n->sound_after = now + 500000;
    /* Only a fixed system sound, never filenames or commands from hints. */
    g_autoptr(GSubprocess) player = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
        NULL, "canberra-gtk-play", "-i", "message-new-instant", NULL);
}

static const IslandMessage *native_banner(IslandNotifications *n, gint64 now)
{
    if (!island_native_owned(n->native) || n->dnd)
        return NULL;
    poll_native(n);
    native_capture_history(n);
    native_sync_queue(n);
    const IslandMessage *head = banner_head(n);
    if (head)
        sound_once(n, head, now);
    return head;
}

const IslandMessage *island_notifications_poll(IslandNotifications *n, gint64 now)
{
    if (!n)
        return NULL;
    g_clear_pointer(&n->presented, g_variant_unref);
    if (n->native) {
        const IslandMessage *head = native_banner(n, now);
        n->presented_revision = head ? island_native_arrival_revision(n->native, head->id) : 0;
        if (head && n->fallback) {
            n->presented_id = head->id;
            n->presented = active_find(n->active, head->id);
        }
        return head;
    }
    poll_mirror(n, now);
    if (!n->mirror_ready)
        return NULL;
    const IslandMessage *banner = banner_head(n);
    if (banner && n->fallback) {
        n->presented_id = banner->id;
        n->presented = active_find(n->active, banner->id);
    }
    return banner;
}

static void finish_banner(IslandNotifications *n, guint id, gboolean invoke, gboolean expired)
{
    if (!n || (!n->native && !n->mirror_ready))
        return;
    const IslandMessage *head = banner_head(n);
    if (!head || head->id != id)
        return;
    if (n->native) {
        const guint64 revision = island_native_arrival_revision(n->native, id);
        /* A stale banner timer or click must not consume a replacement that
         * arrived since the last refresh, especially one with a new timeout. */
        if (revision && revision != n->presented_revision)
            return;
    }
    if (invoke) {
        GList *row = history_find(n, id);
        if (row && visible_entry(n, row->data) &&
            (!n->native || ((HistoryEntry *)row->data)->message.revision == head->revision)) {
            island_notifications_open(n, id);
            return;
        }
        island_notifications_read(n, id);
        cancel_fallback(n, 0);
        n->result_id = 0;
        if (head->action) {
            invoke_action(n, id, head->revision, "default", NULL);
            if (!n->native)
                return;
        } else if (n->fallback && n->presented_id == id &&
                 !focus_window(n, id, head->revision, n->presented, FALSE))
            fallback_open(n, id, head->revision, n->presented, FALSE);
    }
    if (n->native && !invoke && (!expired || head->default_timeout)) {
        /* Hover and the banner × hide the banner, not the notification.
         * Only removing a center row explicitly dismisses that notice. */
        GList *link = history_find(n, id);
        const HistoryEntry *entry = link ? link->data : NULL;
        if (!entry || !entry->active || entry->message.revision != head->revision)
            island_native_close(n->native, id, expired ? 1 : 2);
    }
    island_inbox_remove(n->inbox, id);
    if (n->native)
        native_sync_queue(n);
}

void island_notifications_dismiss(IslandNotifications *n, guint id, gboolean invoke)
{
    finish_banner(n, id, invoke, FALSE);
}

void island_notifications_expire(IslandNotifications *n, guint id)
{
    finish_banner(n, id, FALSE, TRUE);
}
