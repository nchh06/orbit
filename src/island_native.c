#include "island_native.h"
#include "island_inbox.h"

#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NOTIFY_NAME "org.freedesktop.Notifications"
#define NOTIFY_PATH "/org/freedesktop/Notifications"
#define BUS_NAME "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"

enum {
    DEFAULT_SECONDS = 5,
    REPLACE_EXISTING = 2,
    DO_NOT_QUEUE = 4,
    PRIMARY_OWNER = 1,
    ALREADY_OWNER = 4,
    EXPIRED = 1,
    DISMISSED = 2,
    CLOSED_BY_CALL = 3,
    UNDEFINED_REASON = 4,
};

typedef struct {
    guint id;
    char *sender, *app, *summary, *body, *icon, *desktop;
    gboolean action, resident, transient, suppress_sound, default_timeout;
    gboolean held;
    guchar urgency;
    gint64 expires_at;
    guint64 arrival_revision;
} Notice;

struct IslandNative {
    GDBusConnection *connection;
    GMainContext *context;
    GSource *timer;
    GQueue notices, arrivals;
    guint registration, last_id;
    guint64 revision;
    int seconds;
    gboolean owned, hide, track_arrivals;
};

static const char introspection[] =
    "<node><interface name='" NOTIFY_NAME "'>"
    "<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
    "<method name='GetServerInformation'>"
    "<arg type='s' direction='out'/><arg type='s' direction='out'/>"
    "<arg type='s' direction='out'/><arg type='s' direction='out'/></method>"
    "<method name='Notify'>"
    "<arg type='s' direction='in'/><arg type='u' direction='in'/>"
    "<arg type='s' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='s' direction='in'/><arg type='as' direction='in'/>"
    "<arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
    "<arg type='u' direction='out'/></method>"
    "<method name='CloseNotification'><arg type='u' direction='in'/></method>"
    "<signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
    "<signal name='ActivationToken'><arg type='u'/><arg type='s'/></signal>"
    "<signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
    "</interface></node>";

static void notice_free(gpointer data)
{
    Notice *notice = data;
    g_free(notice->sender);
    g_free(notice->app);
    g_free(notice->summary);
    g_free(notice->body);
    g_free(notice->icon);
    g_free(notice->desktop);
    g_free(notice);
}

static char *bounded_text(const char *value, gsize limit)
{
    GString *text = g_string_sized_new(MIN(limit, 64));
    const char *end = value;
    while ((gsize)(end - value) < 4 * limit && *end)
        end++;
    gboolean space = FALSE;
    while (value < end && text->len < limit) {
        gunichar ch = g_utf8_get_char_validated(value, end - value);
        if (ch == (gunichar)-1 || ch == (gunichar)-2)
            break;
        const char *next = g_utf8_next_char(value);
        if (g_unichar_isspace(ch) || g_unichar_iscntrl(ch)) {
            space = text->len > 0;
        } else {
            gsize bytes = (gsize)(next - value);
            if (bytes + space > limit - text->len)
                break;
            if (space)
                g_string_append_c(text, ' ');
            g_string_append_len(text, value, bytes);
            space = FALSE;
        }
        value = next;
    }
    return g_string_free(text, FALSE);
}

/* A theme icon or desktop entry identifier, never an image, path or URI. */
static char *identifier(const char *value)
{
    if (!value || !*value || !strcmp(value, ".") || !strcmp(value, ".."))
        return NULL;
    for (gsize i = 0; value[i]; i++) {
        char ch = value[i];
        if (i == 256 || !(g_ascii_isalnum(ch) || ch == '_' || ch == '-' || ch == '.'))
            return NULL;
    }
    return g_strdup(value);
}

static GList *find_notice(IslandNative *native, guint id)
{
    for (GList *link = native->notices.head; link; link = link->next) {
        const Notice *notice = link->data;
        if (notice->id == id)
            return link;
    }
    return NULL;
}

static void close_notice(IslandNative *native, GList *link, guint reason)
{
    Notice *notice = link->data;
    g_dbus_connection_emit_signal(native->connection, notice->sender, NOTIFY_PATH,
                                  NOTIFY_NAME, "NotificationClosed",
                                  g_variant_new("(uu)", notice->id, reason), NULL);
    g_queue_delete_link(&native->notices, link);
    notice_free(notice);
    native->revision++;
}

static void schedule_expiry(IslandNative *native);

static void prune_expired(IslandNative *native)
{
    gint64 now = g_get_monotonic_time();
    gboolean changed = FALSE;
    for (GList *link = native->notices.head; link;) {
        GList *next = link->next;
        const Notice *notice = link->data;
        if (notice->expires_at && notice->expires_at <= now) {
            close_notice(native, link, EXPIRED);
            changed = TRUE;
        }
        link = next;
    }
    if (changed)
        schedule_expiry(native);
}

static gboolean expiry_cb(gpointer data)
{
    IslandNative *native = data;
    guint64 revision = native->revision;
    g_clear_pointer(&native->timer, g_source_unref);
    prune_expired(native);
    if (revision == native->revision)
        schedule_expiry(native);
    return G_SOURCE_REMOVE;
}

static void stop_expiry(IslandNative *native)
{
    if (native->timer) {
        g_source_destroy(native->timer);
        g_clear_pointer(&native->timer, g_source_unref);
    }
}

static void schedule_expiry(IslandNative *native)
{
    gint64 first = G_MAXINT64;
    stop_expiry(native);
    for (GList *link = native->notices.head; link; link = link->next) {
        const Notice *notice = link->data;
        if (notice->expires_at)
            first = MIN(first, notice->expires_at);
    }
    if (first == G_MAXINT64)
        return;
    native->timer = g_timeout_source_new(0);
    g_source_set_callback(native->timer, expiry_cb, native, NULL);
    g_source_set_ready_time(native->timer, first);
    g_source_attach(native->timer, native->context);
}

static gboolean default_action(GVariant *actions)
{
    gsize count = g_variant_n_children(actions);
    for (gsize i = 0; i + 1 < count; i += 2) {
        const char *key;
        g_variant_get_child(actions, i, "&s", &key);
        if (!strcmp(key, "default"))
            return TRUE;
    }
    return FALSE;
}

static GVariant *notice_dict(const Notice *notice, gboolean history);

static void record_arrival(IslandNative *native, const Notice *notice)
{
    for (GList *link = native->arrivals.head; link; link = link->next) {
        guint id;
        if (g_variant_lookup(link->data, "id", "u", &id) && id == notice->id) {
            g_variant_unref(link->data);
            g_queue_delete_link(&native->arrivals, link);
            break;
        }
    }
    if (native->arrivals.length == ISLAND_NATIVE_CAPACITY)
        g_variant_unref(g_queue_pop_head(&native->arrivals));
    g_queue_push_tail(&native->arrivals, g_variant_ref_sink(notice_dict(notice, TRUE)));
}

static guint notify(IslandNative *native, const char *sender, GVariant *parameters)
{
    const char *app, *icon, *summary, *body, *desktop = NULL;
    guint replaces;
    gint timeout;
    g_autoptr(GVariant) actions = NULL;
    g_autoptr(GVariant) hints = NULL;
    g_variant_get(parameters, "(&su&s&s&s@as@a{sv}i)", &app, &replaces,
                  &icon, &summary, &body, &actions, &hints, &timeout);

    prune_expired(native);
    GList *link = replaces ? find_notice(native, replaces) : NULL;
    const Notice *old = link ? link->data : NULL;
    if (old && strcmp(old->sender, sender))
        link = NULL;

    Notice *notice = g_new0(Notice, 1);
    notice->sender = g_strdup(sender);
    notice->app = bounded_text(app, 128);
    notice->icon = identifier(icon);
    g_variant_lookup(hints, "desktop-entry", "&s", &desktop);
    notice->desktop = identifier(desktop);
    if (!native->hide) {
        notice->summary = bounded_text(summary, 256);
        notice->body = bounded_text(body, 512);
    }
    notice->action = default_action(actions);
    g_variant_lookup(hints, "resident", "b", &notice->resident);
    g_variant_lookup(hints, "transient", "b", &notice->transient);
    g_variant_lookup(hints, "suppress-sound", "b", &notice->suppress_sound);
    if (!g_variant_lookup(hints, "urgency", "y", &notice->urgency) || notice->urgency > 2)
        notice->urgency = 1;
    notice->default_timeout = timeout < 0;
    gint64 usec = notice->default_timeout ? (gint64)native->seconds * G_USEC_PER_SEC
                                          : (gint64)timeout * G_TIME_SPAN_MILLISECOND;
    if (usec > 0)
        notice->expires_at = g_get_monotonic_time() + usec;

    if (link) {
        notice->id = old->id;
        if (notice->default_timeout && old->held) {
            notice->held = TRUE;
            notice->expires_at = 0;
        }
        notice_free(link->data);
        link->data = notice;
    } else {
        if (native->notices.length == ISLAND_NATIVE_CAPACITY)
            close_notice(native, native->notices.head, UNDEFINED_REASON);
        do {
            if (++native->last_id == 0)
                native->last_id++;
        } while (find_notice(native, native->last_id));
        notice->id = native->last_id;
        g_queue_push_tail(&native->notices, notice);
    }
    notice->arrival_revision = ++native->revision;
    if (native->track_arrivals)
        record_arrival(native, notice);
    schedule_expiry(native);
    return notice->id;
}

static void method_call(GDBusConnection *connection, const char *sender, const char *path,
                        const char *interface, const char *method, GVariant *parameters,
                        GDBusMethodInvocation *invocation, gpointer data)
{
    (void)connection;
    (void)path;
    (void)interface;
    IslandNative *native = data;
    if (!island_native_owned(native)) {
        g_dbus_method_invocation_return_error_literal(invocation, G_DBUS_ERROR,
            G_DBUS_ERROR_ACCESS_DENIED, "Notification service has not acquired its name");
    } else if (!strcmp(method, "GetCapabilities")) {
        static const char *const capabilities[] = { "actions", "body", NULL };
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(^as)", capabilities));
    } else if (!strcmp(method, "GetServerInformation")) {
        g_dbus_method_invocation_return_value(invocation,
            g_variant_new("(ssss)", "Orbit", "Orbit", "0.1.1", "1.2"));
    } else if (!strcmp(method, "Notify")) {
        guint id = notify(native, sender, parameters);
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(u)", id));
    } else if (!strcmp(method, "CloseNotification")) {
        guint id;
        g_variant_get(parameters, "(u)", &id);
        prune_expired(native);
        GList *link = find_notice(native, id);
        const Notice *notice = link ? link->data : NULL;
        if (!notice || strcmp(notice->sender, sender)) {
            g_dbus_method_invocation_return_error_literal(invocation, G_DBUS_ERROR,
                G_DBUS_ERROR_INVALID_ARGS, "No matching notification");
            return;
        }
        close_notice(native, link, CLOSED_BY_CALL);
        schedule_expiry(native);
        g_dbus_method_invocation_return_value(invocation, NULL);
    } else {
        g_dbus_method_invocation_return_error_literal(invocation, G_DBUS_ERROR,
            G_DBUS_ERROR_UNKNOWN_METHOD, "Unknown notification method");
    }
}

IslandNative *island_native_new(void)
{
    static const GDBusInterfaceVTable vtable = { .method_call = method_call };
    g_autofree char *address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!address)
        return NULL;
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(introspection, NULL);
    if (!info)
        return NULL;
    GDBusConnection *connection = g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, NULL);
    if (!connection)
        return NULL;
    IslandNative *native = g_new0(IslandNative, 1);
    native->connection = connection;
    native->context = g_main_context_ref_thread_default();
    native->seconds = DEFAULT_SECONDS;
    native->registration = g_dbus_connection_register_object(connection, NOTIFY_PATH,
        info->interfaces[0], &vtable, native, NULL, NULL);
    if (!native->registration) {
        island_native_free(native);
        return NULL;
    }
    return native;
}

static GVariant *bus_call(IslandNative *native, const char *method, GVariant *args,
                          const GVariantType *reply_type, GError **error)
{
    return g_dbus_connection_call_sync(native->connection, BUS_NAME, BUS_PATH, BUS_NAME,
        method, args, reply_type, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, error);
}

static gboolean verified_noctalia_owner(IslandNative *native, const char *owner)
{
    if (!g_dbus_is_unique_name(owner))
        return FALSE;
    g_autoptr(GVariant) uid = bus_call(native, "GetConnectionUnixUser",
        g_variant_new("(s)", owner), G_VARIANT_TYPE("(u)"), NULL);
    guint32 user;
    if (!uid)
        return FALSE;
    g_variant_get(uid, "(u)", &user);
    if (user != geteuid())
        return FALSE;

    g_autoptr(GVariant) process = bus_call(native, "GetConnectionUnixProcessID",
        g_variant_new("(s)", owner), G_VARIANT_TYPE("(u)"), NULL);
    if (!process)
        return FALSE;
    guint32 pid;
    g_variant_get(process, "(u)", &pid);
    g_autofree char *path = g_strdup_printf("/proc/%u/exe", pid);
    struct stat running, installed;
    /* Never trust a process name, a self-reported server name or a PATH shim. */
    if (stat("/usr/bin/noctalia", &installed) || !S_ISREG(installed.st_mode) ||
        stat(path, &running) || running.st_dev != installed.st_dev ||
        running.st_ino != installed.st_ino)
        return FALSE;

    g_autoptr(GVariant) current = bus_call(native, "GetNameOwner",
        g_variant_new("(s)", NOTIFY_NAME), G_VARIANT_TYPE("(s)"), NULL);
    if (!current)
        return FALSE;
    const char *confirmed;
    g_variant_get(current, "(&s)", &confirmed);
    return g_str_equal(owner, confirmed);
}

gboolean island_native_acquire(IslandNative *native, IslandNativePolicy policy)
{
    if (island_native_owned(native))
        return TRUE;
    if (!native || g_dbus_connection_is_closed(native->connection))
        return FALSE;
    guint flags = DO_NOT_QUEUE;
    if (policy == ISLAND_NATIVE_ALLOW_NOCTALIA_HANDOFF) {
        g_autoptr(GError) error = NULL;
        g_autoptr(GVariant) reply = bus_call(native, "GetNameOwner",
            g_variant_new("(s)", NOTIFY_NAME), G_VARIANT_TYPE("(s)"), &error);
        if (reply) {
            const char *owner;
            g_variant_get(reply, "(&s)", &owner);
            if (!verified_noctalia_owner(native, owner))
                return FALSE;
            /* D-Bus cannot bind RequestName to an expected owner. Keep the
             * gap after the final name check as short as possible. */
            flags |= REPLACE_EXISTING;
        } else if (!g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER)) {
            return FALSE;
        }
    }
    g_autoptr(GVariant) result = bus_call(native, "RequestName",
        g_variant_new("(su)", NOTIFY_NAME, flags), G_VARIANT_TYPE("(u)"), NULL);
    if (!result) {
        /* If the reply was lost, close rather than keep possibly owning the name. */
        g_dbus_connection_close_sync(native->connection, NULL, NULL);
        return FALSE;
    }
    guint response = 0;
    g_variant_get(result, "(u)", &response);
    native->owned = response == PRIMARY_OWNER || response == ALREADY_OWNER;
    return island_native_owned(native);
}

gboolean island_native_owned(IslandNative *native)
{
    return native && native->owned && !g_dbus_connection_is_closed(native->connection);
}

void island_native_free(IslandNative *native)
{
    if (!native)
        return;
    stop_expiry(native);
    if (island_native_owned(native)) {
        g_autoptr(GVariant) result = bus_call(native, "ReleaseName", g_variant_new("(s)", NOTIFY_NAME),
                                             G_VARIANT_TYPE("(u)"), NULL);
    }
    if (native->registration)
        g_dbus_connection_unregister_object(native->connection, native->registration);
    if (!g_dbus_connection_is_closed(native->connection))
        g_dbus_connection_close_sync(native->connection, NULL, NULL);
    g_object_unref(native->connection);
    g_main_context_unref(native->context);
    g_queue_clear_full(&native->notices, notice_free);
    g_queue_clear_full(&native->arrivals, (GDestroyNotify)g_variant_unref);
    g_free(native);
}

static void add_text(GVariantBuilder *dict, const char *key, const char *value)
{
    if (value)
        g_variant_builder_add(dict, "{sv}", key, g_variant_new_string(value));
}

static GVariant *notice_dict(const Notice *notice, gboolean history)
{
    GVariantBuilder dict;
    g_variant_builder_init(&dict, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&dict, "{sv}", "id", g_variant_new_uint32(notice->id));
    g_variant_builder_add(&dict, "{sv}", "arrival_revision", g_variant_new_uint64(notice->arrival_revision));
    g_variant_builder_add(&dict, "{sv}", "transient", g_variant_new_boolean(notice->transient));
    /* Keep only a tombstone for a transient replacement of a history row. */
    if (history && notice->transient)
        return g_variant_builder_end(&dict);
    add_text(&dict, "app_name", notice->app);
    add_text(&dict, "summary", notice->summary);
    add_text(&dict, "body", notice->body);
    add_text(&dict, "icon", notice->icon);
    add_text(&dict, "desktop_entry", notice->desktop);
    /* The bus assigned this unique name; never use a PID from notification hints. */
    add_text(&dict, "sender", notice->sender);
    static const char *const action[] = { "default", "", NULL };
    g_variant_builder_add(&dict, "{sv}", "actions",
        g_variant_new_strv(notice->action ? action : NULL, notice->action ? 2 : 0));
    g_variant_builder_add(&dict, "{sv}", "suppress_sound", g_variant_new_boolean(notice->suppress_sound));
    g_variant_builder_add(&dict, "{sv}", "urgency", g_variant_new_byte(notice->urgency));
    g_variant_builder_add(&dict, "{sv}", "default_timeout",
                          g_variant_new_boolean(notice->default_timeout));
    return g_variant_builder_end(&dict);
}

GDBusConnection *island_native_connection(IslandNative *native)
{
    return native->connection;
}

GVariant *island_native_snapshot(IslandNative *native)
{
    prune_expired(native);
    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
    for (GList *link = native->notices.head; link; link = link->next)
        g_variant_builder_add_value(&list, notice_dict(link->data, FALSE));
    return g_variant_ref_sink(g_variant_builder_end(&list));
}

void island_native_enable_arrivals(IslandNative *native)
{
    native->track_arrivals = TRUE;
}

GVariant *island_native_take_arrivals(IslandNative *native)
{
    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
    GVariant *dict;
    while ((dict = g_queue_pop_head(&native->arrivals))) {
        g_variant_builder_add_value(&list, dict);
        g_variant_unref(dict);
    }
    return g_variant_ref_sink(g_variant_builder_end(&list));
}

guint64 island_native_arrival_revision(IslandNative *native, guint id)
{
    GList *link = find_notice(native, id);
    return link ? ((const Notice *)link->data)->arrival_revision : 0;
}

guint64 island_native_revision(IslandNative *native)
{
    prune_expired(native);
    return native->revision;
}

void island_native_close(IslandNative *native, guint id, guint reason)
{
    prune_expired(native);
    GList *link = find_notice(native, id);
    if (link) {
        close_notice(native, link, reason >= EXPIRED && reason <= UNDEFINED_REASON ?
                                   reason : UNDEFINED_REASON);
        schedule_expiry(native);
    }
}

gboolean island_native_invoke(IslandNative *native, guint id, const char *token)
{
    prune_expired(native);
    GList *link = find_notice(native, id);
    const Notice *notice = link ? link->data : NULL;
    if (!island_native_owned(native) || !notice || !notice->action)
        return FALSE;
    /* The optional focus hint goes only to the original client, before its
     * action. A missing or rejected hint must not suppress the click. */
    if (token && *token && g_utf8_validate(token, -1, NULL))
        g_dbus_connection_emit_signal(native->connection, notice->sender, NOTIFY_PATH,
            NOTIFY_NAME, "ActivationToken", g_variant_new("(us)", id, token), NULL);
    if (!g_dbus_connection_emit_signal(native->connection, notice->sender, NOTIFY_PATH,
            NOTIFY_NAME, "ActionInvoked", g_variant_new("(us)", id, "default"), NULL))
        return FALSE;
    if (!notice->resident) {
        close_notice(native, link, DISMISSED);
        schedule_expiry(native);
    }
    return TRUE;
}

void island_native_hold(IslandNative *native, guint id)
{
    prune_expired(native);
    GList *link = find_notice(native, id);
    Notice *notice = link ? link->data : NULL;
    if (!notice || !notice->default_timeout || notice->held)
        return;
    notice->expires_at = native->seconds ?
        g_get_monotonic_time() + (gint64)native->seconds * G_USEC_PER_SEC : 0;
    schedule_expiry(native);
}

void island_native_sync_queue(IslandNative *native, const guint *ids, guint count)
{
    gboolean changed = FALSE;
    const gint64 deadline = native->seconds ?
        g_get_monotonic_time() + (gint64)native->seconds * G_USEC_PER_SEC : 0;
    prune_expired(native);
    for (GList *link = native->notices.head; link; link = link->next) {
        Notice *notice = link->data;
        if (!notice->default_timeout)
            continue;
        gboolean queued = FALSE;
        for (guint i = 0; i < count && !queued; i++)
            queued = notice->id == ids[i];
        if (notice->held != queued) {
            notice->held = queued;
            notice->expires_at = queued ? 0 : deadline;
            changed = TRUE;
        }
    }
    if (changed)
        schedule_expiry(native);
}

void island_native_configure(IslandNative *native, gboolean hide, int seconds)
{
    native->seconds = MAX(0, seconds);
    native->hide = hide;
    if (!hide)
        return;
    g_queue_clear_full(&native->arrivals, (GDestroyNotify)g_variant_unref);
    for (GList *link = native->notices.head; link; link = link->next) {
        Notice *notice = link->data;
        if (notice->summary || notice->body) {
            g_clear_pointer(&notice->summary, g_free);
            g_clear_pointer(&notice->body, g_free);
            native->revision++;
        }
    }
}
