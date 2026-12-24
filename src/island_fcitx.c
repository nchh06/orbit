#include "island_fcitx.h"

#include <gio/gio.h>
#include <string.h>

#define FCITX "org.fcitx.Fcitx5"
#define CONTROLLER "org.fcitx.Fcitx.Controller1"
#define WATCHER "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define ITEM "org.kde.StatusNotifierItem"
#define ITEM_PATH "/StatusNotifierItem"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define CALL_TIMEOUT_MS 2000
#define POLL_MS 750

typedef struct Scan Scan;

struct IslandFcitx {
    guint refs;
    gboolean stopped, querying, dirty;
    guint controller_watch, watcher_watch, watcher_signal, tray_watch, tray_signal;
    guint controller_epoch, watcher_revision;
    GMainContext *context;
    GSource *poll;
    GCancellable *cancel;
    GDBusConnection *bus;
    char *controller, *watcher, *tray_item, *tray_owner, *id;
    Scan *scan;
    void (*changed)(const char *, gpointer);
    gpointer data;
};

typedef struct {
    IslandFcitx *fcitx;
    guint epoch;
} Query;

struct Scan {
    IslandFcitx *fcitx;
    guint revision;
    GStrv items;
    guint index;
    char *name, *path, *owner;
};

static IslandFcitx *retain(IslandFcitx *f)
{
    f->refs++;
    return f;
}

static void release(gpointer data)
{
    IslandFcitx *f = data;
    if (--f->refs == 0) {
        g_main_context_unref(f->context);
        g_free(f);
    }
}

static void call(IslandFcitx *f, const char *name, const char *path, const char *iface,
                 const char *method, GVariant *args, const GVariantType *reply,
                 GAsyncReadyCallback done, gpointer data)
{
    g_dbus_connection_call(f->bus, name, path, iface, method, args, reply,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT_MS,
                           f->cancel, done, data);
}

static gboolean valid_id(const char *id)
{
    if (!g_ascii_isalnum(*id))
        return FALSE;
    for (const char *p = id + 1; *p; p++) {
        if (!g_ascii_isalnum(*p) && !strchr("-_.+", *p))
            return FALSE;
    }
    return TRUE;
}

static void query_im(IslandFcitx *f);

static void im_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Query *q = data;
    IslandFcitx *f = q->fcitx;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
                                                              result, NULL);
    if (!f->stopped && q->epoch == f->controller_epoch) {
        gboolean again = f->dirty;
        f->querying = f->dirty = FALSE;
        if (reply) {
            const char *id;
            g_variant_get(reply, "(&s)", &id);
            if (valid_id(id) && g_strcmp0(f->id, id) != 0) {
                gboolean notify = f->id != NULL;
                g_free(f->id);
                f->id = g_strdup(id);
                if (notify)
                    f->changed(id, f->data);
            }
        }
        if (again && q->epoch == f->controller_epoch)
            query_im(f);
    }
    release(f);
    g_free(q);
}

static void query_im(IslandFcitx *f)
{
    if (f->stopped || !f->controller)
        return;
    if (f->querying) {
        /* Preserve a trigger received after the in-flight query was sent. */
        f->dirty = TRUE;
        return;
    }
    f->querying = TRUE;
    Query *q = g_new(Query, 1);
    *q = (Query){retain(f), f->controller_epoch};
    call(f, f->controller, "/controller", CONTROLLER, "CurrentInputMethod",
         NULL, G_VARIANT_TYPE("(s)"), im_done, q);
}

static gboolean poll_im(gpointer data)
{
    query_im(data);
    return G_SOURCE_CONTINUE;
}

static void update_poll(IslandFcitx *f)
{
    if (!f->stopped && f->controller && !f->tray_owner) {
        if (!f->poll) {
            f->poll = g_timeout_source_new(POLL_MS);
            g_source_set_callback(f->poll, poll_im, retain(f), release);
            g_source_attach(f->poll, f->context);
        }
    } else if (f->poll) {
        g_source_destroy(f->poll);
        g_clear_pointer(&f->poll, g_source_unref);
    }
}

static void unsubscribe(IslandFcitx *f, guint *id)
{
    if (*id) {
        g_dbus_connection_signal_unsubscribe(f->bus, *id);
        *id = 0;
    }
}

static void clear_tray(IslandFcitx *f)
{
    g_clear_handle_id(&f->tray_watch, g_bus_unwatch_name);
    unsubscribe(f, &f->tray_signal);
    g_clear_pointer(&f->tray_item, g_free);
    g_clear_pointer(&f->tray_owner, g_free);
    update_poll(f);
}

static void scan_tray(IslandFcitx *f);

static void tray_lost(GDBusConnection *bus, const char *name, gpointer data)
{
    (void)bus;
    (void)name;
    IslandFcitx *f = data;
    clear_tray(f);
    f->watcher_revision++;
    scan_tray(f);
    query_im(f);
}

static void tray_name(GDBusConnection *bus, const char *name, const char *owner,
                      gpointer data)
{
    IslandFcitx *f = data;
    if (g_strcmp0(f->tray_owner, owner) != 0)
        tray_lost(bus, name, data);
}

static void tray_event(GDBusConnection *bus, const char *sender, const char *path,
                       const char *iface, const char *signal, GVariant *params,
                       gpointer data)
{
    (void)bus;
    (void)sender;
    (void)path;
    (void)iface;
    (void)params;
    static const char *const signals[] = {"NewIcon", "NewToolTip", "NewTitle",
                                          "NewStatus", "NewAttentionIcon",
                                          "NewOverlayIcon", NULL};
    if (g_strv_contains(signals, signal))
        query_im(data);
}

static void select_tray(Scan *s)
{
    IslandFcitx *f = s->fcitx;
    f->tray_item = g_strdup(s->items[s->index]);
    f->tray_owner = g_strdup(s->owner);
    f->tray_signal = g_dbus_connection_signal_subscribe(
        f->bus, s->owner, ITEM, NULL, s->path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        tray_event, retain(f), release);
    f->tray_watch = g_bus_watch_name_on_connection(
        f->bus, s->name, G_BUS_NAME_WATCHER_FLAGS_NONE, tray_name, tray_lost,
        retain(f), release);
    update_poll(f);
    query_im(f);
}

static gboolean scan_current(Scan *s)
{
    /* Registration changes invalidate a snapshot, including pending Id calls. */
    return s->fcitx->scan == s && s->fcitx->watcher_revision == s->revision;
}

static void finish_scan(Scan *s)
{
    IslandFcitx *f = s->fcitx;
    if (f->scan == s) {
        f->scan = NULL;
        if (s->revision != f->watcher_revision)
            scan_tray(f);
    }
    g_strfreev(s->items);
    g_free(s->name);
    g_free(s->path);
    g_free(s->owner);
    g_free(s);
    release(f);
}

static void next_candidate(Scan *s);

static void id_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Scan *s = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
                                                              result, NULL);
    if (!scan_current(s)) {
        finish_scan(s);
        return;
    }
    if (reply) {
        g_autoptr(GVariant) id = g_variant_get_child_value(reply, 0);
        g_autoptr(GVariant) inner = g_variant_get_variant(id);
        if (g_variant_is_of_type(inner, G_VARIANT_TYPE_STRING) &&
            g_ascii_strcasecmp(g_variant_get_string(inner, NULL), "Fcitx") == 0) {
            select_tray(s);
            finish_scan(s);
            return;
        }
    }
    s->index++;
    next_candidate(s);
}

static void check_identity(Scan *s)
{
    IslandFcitx *f = s->fcitx;
    if (g_str_equal(s->owner, f->controller)) {
        select_tray(s);
        finish_scan(s);
    } else {
        /* Fcitx can publish its tray on a separate connection. */
        call(f, s->owner, s->path, PROPERTIES, "Get", g_variant_new("(ss)", ITEM, "Id"),
             G_VARIANT_TYPE("(v)"), id_done, s);
    }
}

static void owner_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Scan *s = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
                                                              result, NULL);
    if (!scan_current(s)) {
        finish_scan(s);
    } else if (reply) {
        g_variant_get(reply, "(s)", &s->owner);
        check_identity(s);
    } else {
        s->index++;
        next_candidate(s);
    }
}

static void next_candidate(Scan *s)
{
    for (; s->items[s->index]; s->index++) {
        const char *item = s->items[s->index];
        const char *slash = strchr(item, '/');
        g_free(s->name);
        g_free(s->path);
        g_clear_pointer(&s->owner, g_free);
        s->name = slash ? g_strndup(item, slash - item) : g_strdup(item);
        s->path = g_strdup(slash ? slash : ITEM_PATH);
        if (!g_dbus_is_name(s->name) || !g_variant_is_object_path(s->path))
            continue;
        if (g_dbus_is_unique_name(s->name)) {
            s->owner = g_strdup(s->name);
            check_identity(s);
        } else {
            call(s->fcitx, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                 "org.freedesktop.DBus", "GetNameOwner", g_variant_new("(s)", s->name),
                 G_VARIANT_TYPE("(s)"), owner_done, s);
        }
        return;
    }
    finish_scan(s);
}

static void items_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Scan *s = data;
    IslandFcitx *f = s->fcitx;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
                                                              result, NULL);
    if (!scan_current(s)) {
        finish_scan(s);
        return;
    }
    if (reply) {
        g_autoptr(GVariant) value = g_variant_get_child_value(reply, 0);
        g_autoptr(GVariant) items = g_variant_get_variant(value);
        if (g_variant_is_of_type(items, G_VARIANT_TYPE_STRING_ARRAY))
            s->items = g_variant_dup_strv(items, NULL);
    }
    if (f->tray_item) {
        if (s->items && g_strv_contains((const char *const *)s->items, f->tray_item)) {
            finish_scan(s);
            return;
        }
        clear_tray(f);
        query_im(f);
    }
    if (s->items)
        next_candidate(s);
    else
        finish_scan(s);
}

static void scan_tray(IslandFcitx *f)
{
    if (!f->watcher || f->scan)
        return;
    Scan *s = g_new0(Scan, 1);
    s->fcitx = retain(f);
    s->revision = f->watcher_revision;
    f->scan = s;
    call(f, f->watcher, WATCHER_PATH, PROPERTIES, "Get",
         g_variant_new("(ss)", WATCHER, "RegisteredStatusNotifierItems"),
         G_VARIANT_TYPE("(v)"), items_done, s);
}

static void watcher_event(GDBusConnection *bus, const char *sender, const char *path,
                          const char *iface, const char *signal, GVariant *params,
                          gpointer data)
{
    (void)bus;
    (void)sender;
    (void)path;
    (void)iface;
    (void)params;
    IslandFcitx *f = data;
    if (g_str_equal(signal, "StatusNotifierItemRegistered") ||
        g_str_equal(signal, "StatusNotifierItemUnregistered")) {
        f->watcher_revision++;
        scan_tray(f);
    }
}

static void watcher_gone(GDBusConnection *bus, const char *name, gpointer data)
{
    (void)bus;
    (void)name;
    IslandFcitx *f = data;
    gboolean had_tray = f->tray_owner != NULL;
    f->scan = NULL;
    unsubscribe(f, &f->watcher_signal);
    g_clear_pointer(&f->watcher, g_free);
    clear_tray(f);
    if (had_tray)
        query_im(f);
}

static void watcher_name(GDBusConnection *bus, const char *name, const char *owner,
                         gpointer data)
{
    IslandFcitx *f = data;
    watcher_gone(bus, name, f);
    f->watcher = g_strdup(owner);
    f->watcher_signal = g_dbus_connection_signal_subscribe(
        f->bus, owner, WATCHER, NULL, WATCHER_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        watcher_event, retain(f), release);
    scan_tray(f);
}

static void controller_gone(GDBusConnection *bus, const char *name, gpointer data)
{
    IslandFcitx *f = data;
    f->controller_epoch++;
    f->querying = f->dirty = FALSE;
    g_clear_pointer(&f->controller, g_free);
    g_clear_pointer(&f->id, g_free);
    if (f->cancel)
        g_cancellable_cancel(f->cancel);
    g_clear_object(&f->cancel);
    g_clear_handle_id(&f->watcher_watch, g_bus_unwatch_name);
    watcher_gone(bus, name, f);
    g_clear_object(&f->bus);
}

static void controller_name(GDBusConnection *bus, const char *name, const char *owner,
                            gpointer data)
{
    IslandFcitx *f = data;
    controller_gone(bus, name, f);
    f->bus = g_object_ref(bus);
    f->cancel = g_cancellable_new();
    f->controller = g_strdup(owner);
    query_im(f);
    update_poll(f);
    f->watcher_watch = g_bus_watch_name_on_connection(
        bus, WATCHER, G_BUS_NAME_WATCHER_FLAGS_NONE, watcher_name, watcher_gone,
        retain(f), release);
}

IslandFcitx *island_fcitx_new(void (*changed)(const char *, gpointer), gpointer data)
{
    g_return_val_if_fail(changed != NULL, NULL);
    IslandFcitx *f = g_new0(IslandFcitx, 1);
    f->refs = 1;
    f->context = g_main_context_ref_thread_default();
    f->changed = changed;
    f->data = data;
    f->controller_watch = g_bus_watch_name(
        G_BUS_TYPE_SESSION, FCITX, G_BUS_NAME_WATCHER_FLAGS_NONE,
        controller_name, controller_gone, retain(f), release);
    return f;
}

void island_fcitx_free(IslandFcitx *f)
{
    if (!f)
        return;
    f->stopped = TRUE;
    g_clear_handle_id(&f->controller_watch, g_bus_unwatch_name);
    controller_gone(NULL, NULL, f);
    release(f);
}
