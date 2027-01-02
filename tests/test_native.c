#include "island_native.h"

#include <string.h>

#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
#define BUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"

static GTestDBus *bus;

static GDBusConnection *client_new(void)
{
    g_autoptr(GError) error = NULL;
    GDBusConnection *client = g_dbus_connection_new_for_address_sync(
        g_test_dbus_get_bus_address(bus), G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    return client;
}

static GVariant *bus_call(GDBusConnection *client, const char *method, GVariant *args,
                          GError **error)
{
    return g_dbus_connection_call_sync(client, BUS, BUS_PATH, BUS, method, args, NULL,
        G_DBUS_CALL_FLAGS_NONE, 2000, NULL, error);
}

typedef struct {
    GMainLoop *loop;
    GVariant *result;
    GError **error;
} Call;

static void call_done(GObject *object, GAsyncResult *result, gpointer data)
{
    Call *call = data;
    call->result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, call->error);
    g_main_loop_quit(call->loop);
}

static GVariant *call(GDBusConnection *client, const char *method, GVariant *args, GError **error)
{
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    Call pending = { .loop = loop, .error = error };
    g_dbus_connection_call(client, NAME, PATH, NAME, method, args, NULL,
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, call_done, &pending);
    g_main_loop_run(loop);
    return pending.result;
}

static GVariant *hints(gboolean resident)
{
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&builder, "{sv}", "desktop-entry", g_variant_new_string("org.orbit.Mock"));
    g_variant_builder_add(&builder, "{sv}", "resident", g_variant_new_boolean(resident));
    g_variant_builder_add(&builder, "{sv}", "transient", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&builder, "{sv}", "suppress-sound", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&builder, "{sv}", "urgency", g_variant_new_byte(2));
    g_variant_builder_add(&builder, "{sv}", "image-path", g_variant_new_string("/mock/image"));
    g_variant_builder_add(&builder, "{sv}", "x-private", g_variant_new_string("ignore"));
    return g_variant_builder_end(&builder);
}

static guint notify_actions(GDBusConnection *client, guint replaces, const char *icon, const char *title,
                            const char *body, const char *const *actions, GVariant *options, gint timeout)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) result = call(client, "Notify",
        g_variant_new("(susss^as@a{sv}i)", "Mock", replaces, icon, title, body,
                       actions,
                      options ? options : g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0),
                      timeout), &error);
    g_assert_no_error(error);
    guint id = 0;
    g_variant_get(result, "(u)", &id);
    g_assert_cmpuint(id, >, 0);
    return id;
}

static guint notify(GDBusConnection *client, guint replaces, const char *icon, const char *title,
                    const char *body, gboolean action, GVariant *options, gint timeout)
{
    const char *const actions[] = { "extra", "Ignore", "default", "Default label", NULL };
    const char *const no_default[] = { "extra", "Ignore", "default", NULL };
    return notify_actions(client, replaces, icon, title, body,
                          action ? actions : no_default, options, timeout);
}

static void expect_capabilities(GDBusConnection *client, gboolean persistence)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) caps = call(client, "GetCapabilities", NULL, &error);
    g_assert_no_error(error);
    g_auto(GStrv) capabilities = NULL;
    g_variant_get(caps, "(^as)", &capabilities);
    const char *const *list = (const char *const *)capabilities;
    g_assert_true(g_strv_contains(list, "actions"));
    g_assert_true(g_strv_contains(list, "body"));
    g_assert_cmpint(g_strv_contains(list, "persistence"), ==, persistence);
}

static void test_ownership(void)
{
    g_autoptr(GDBusConnection) client = client_new();
    g_autoptr(GError) error = NULL;
    IslandNative *native = island_native_new();
    g_assert_nonnull(native);
    g_assert_false(island_native_owned(native));
    g_autoptr(GVariant) absent = bus_call(client, "GetNameOwner", g_variant_new("(s)", NAME), &error);
    g_assert_null(absent);
    g_assert_error(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER);
    g_clear_error(&error);

    /* Even an owner that allows replacement must not be displaced. */
    g_autoptr(GVariant) requested = bus_call(client, "RequestName", g_variant_new("(su)", NAME, 1u), &error);
    g_assert_no_error(error);
    guint response;
    g_variant_get(requested, "(u)", &response);
    g_assert_cmpuint(response, ==, 1);
    g_assert_false(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    g_assert_false(island_native_acquire(native, ISLAND_NATIVE_ALLOW_NOCTALIA_HANDOFF));
    g_assert_false(island_native_owned(native));
    g_autoptr(GVariant) current = bus_call(client, "GetNameOwner", g_variant_new("(s)", NAME), &error);
    g_assert_no_error(error);
    const char *owner;
    g_variant_get(current, "(&s)", &owner);
    g_assert_cmpstr(owner, ==, g_dbus_connection_get_unique_name(client));
    g_autoptr(GVariant) released = bus_call(client, "ReleaseName", g_variant_new("(s)", NAME), &error);
    g_assert_no_error(error);
    g_variant_get(released, "(u)", &response);
    g_assert_cmpuint(response, ==, 1);
    absent = bus_call(client, "GetNameOwner", g_variant_new("(s)", NAME), &error);
    g_assert_null(absent); /* Failed acquisition was not queued. */
    g_assert_error(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER);
    g_clear_error(&error);

    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    g_assert_true(island_native_owned(native));
    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    expect_capabilities(client, FALSE);
    island_native_enable_arrivals(native);
    expect_capabilities(client, TRUE);
    g_autoptr(GVariant) info = call(client, "GetServerInformation", NULL, &error);
    g_assert_no_error(error);
    const char *name, *vendor, *version, *spec;
    g_variant_get(info, "(&s&s&s&s)", &name, &vendor, &version, &spec);
    g_assert_cmpstr(name, ==, "Orbit");
    g_assert_cmpstr(version, ==, "0.3.0");
    g_assert_cmpstr(spec, ==, "1.2");
    g_autoptr(GVariant) list = call(client, "GetNotifications", NULL, &error);
    g_assert_null(list);
    g_assert_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD);
    g_clear_error(&error);

    island_native_free(native);
    absent = bus_call(client, "GetNameOwner", g_variant_new("(s)", NAME), &error);
    g_assert_null(absent);
    g_assert_error(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER);
}

static void test_snapshot(void)
{
    g_autoptr(GDBusConnection) client = client_new();
    g_autoptr(GDBusConnection) other = client_new();
    IslandNative *native = island_native_new();
    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_ALLOW_NOCTALIA_HANDOFF));
    guint64 revision = island_native_revision(native);
    guint original = notify(client, 0, "mail-new", "Original", "Body", TRUE, hints(FALSE), 0);
    g_assert_cmpuint(island_native_revision(native), >, revision);
    revision = island_native_revision(native);
    GString *long_string = g_string_new("a\n");
    for (guint i = 0; i < 400; i++)
        g_string_append(long_string, "界");
    guint id = notify(client, original, "mail-new", long_string->str, long_string->str,
                      TRUE, hints(FALSE), 0);
    g_string_free(long_string, TRUE);
    g_assert_cmpuint(id, ==, original);
    guint foreign = notify(other, original, "file:///mock/icon", "Foreign", "Foreign", FALSE, NULL, 0);
    g_assert_cmpuint(foreign, !=, original);

    g_autoptr(GVariant) snapshot = island_native_snapshot(native);
    g_assert_false(g_variant_is_floating(snapshot));
    g_assert_true(g_variant_is_of_type(snapshot, G_VARIANT_TYPE("aa{sv}")));
    g_assert_cmpuint(g_variant_n_children(snapshot), ==, 2);
    g_assert_cmpuint(island_native_revision(native), >, revision);
    g_autoptr(GVariant) first = g_variant_get_child_value(snapshot, 0);
    g_autoptr(GVariant) second = g_variant_get_child_value(snapshot, 1);
    const char *text = NULL;
    g_assert_true(g_variant_lookup(first, "summary", "&s", &text));
    g_assert_true(g_utf8_validate(text, -1, NULL));
    g_assert_true(g_str_has_prefix(text, "a 界"));
    g_assert_cmpuint(strlen(text), <=, 256);
    g_assert_true(g_variant_lookup(first, "body", "&s", &text));
    g_assert_true(g_utf8_validate(text, -1, NULL));
    g_assert_cmpuint(strlen(text), <=, 512);
    g_assert_true(g_variant_lookup(first, "icon", "&s", &text));
    g_assert_cmpstr(text, ==, "mail-new");
    g_assert_true(g_variant_lookup(first, "desktop_entry", "&s", &text));
    g_assert_cmpstr(text, ==, "org.orbit.Mock");
    g_assert_false(g_variant_lookup(second, "icon", "&s", &text));
    g_assert_false(g_variant_lookup(first, "image-path", "&s", &text));
    g_assert_false(g_variant_lookup(first, "x-private", "&s", &text));
    const char *const expected_actions[] = { "extra", "Ignore", "default", "Default label", NULL };
    g_autoptr(GVariant) actions = g_variant_lookup_value(first, "actions", G_VARIANT_TYPE_STRING_ARRAY);
    g_autoptr(GVariant) expected = g_variant_ref_sink(g_variant_new_strv(expected_actions, -1));
    g_assert_true(g_variant_equal(actions, expected));
    gboolean flag;
    guchar urgency;
    g_assert_true(g_variant_lookup(first, "transient", "b", &flag));
    g_assert_true(flag);
    g_assert_true(g_variant_lookup(first, "suppress_sound", "b", &flag));
    g_assert_true(flag);
    g_assert_true(g_variant_lookup(first, "default_timeout", "b", &flag));
    g_assert_false(flag);
    g_assert_true(g_variant_lookup(first, "urgency", "y", &urgency));
    g_assert_cmpuint(urgency, ==, 2);
    g_assert_false(island_native_invoke(native, foreign, NULL));

    revision = island_native_revision(native);
    island_native_enable_arrivals(native);
    island_native_configure(native, TRUE, 1);
    g_assert_cmpuint(island_native_revision(native), >, revision);
    notify(client, original, "/mock/icon", "Must not retain", "Must not retain", FALSE, NULL, -1);
    island_native_configure(native, FALSE, 0);
    g_autoptr(GVariant) hidden = island_native_snapshot(native);
    for (gsize i = 0; i < g_variant_n_children(hidden); i++) {
        g_autoptr(GVariant) item = g_variant_get_child_value(hidden, i);
        g_assert_false(g_variant_lookup(item, "summary", "&s", &text));
        g_assert_false(g_variant_lookup(item, "body", "&s", &text));
        g_assert_false(g_variant_lookup(item, "icon", "&s", &text));
        g_assert_true(g_variant_lookup(item, "default_timeout", "b", &flag));
        g_assert_cmpint(flag, ==, i == 0);
    }
    island_native_sync_queue(native, &original, 1);
    for (guint i = 0; i < 63; i++)
        notify(client, 0, "", "", "", FALSE, NULL, 0);
    g_autoptr(GVariant) full = island_native_snapshot(native);
    g_assert_cmpuint(g_variant_n_children(full), ==, 64);
    g_autoptr(GVariant) oldest = g_variant_get_child_value(full, 0);
    g_assert_true(g_variant_lookup(oldest, "id", "u", &id));
    g_assert_cmpuint(id, ==, foreign);
    g_assert_cmpuint(island_native_arrival_revision(native, original), ==, 0);
    island_native_free(native);
}

typedef struct {
    GMainLoop *loop;
    const char *expected_key;
    guint id[10], reason[10], count, expected;
} Signals;

static void signal_cb(GDBusConnection *connection, const char *sender, const char *path,
                      const char *interface, const char *signal, GVariant *parameters, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    Signals *signals = data;
    guint i = signals->count++;
    g_assert_cmpuint(i, <, G_N_ELEMENTS(signals->id));
    if (!strcmp(signal, "ActivationToken")) {
        const char *token;
        g_variant_get(parameters, "(u&s)", &signals->id[i], &token);
        g_assert_cmpstr(token, ==, "synthetic-focus");
        signals->reason[i] = 5;
    } else if (!strcmp(signal, "ActionInvoked")) {
        const char *action;
        g_variant_get(parameters, "(u&s)", &signals->id[i], &action);
        g_assert_cmpstr(action, ==, signals->expected_key ? signals->expected_key : "default");
        signals->reason[i] = 0;
    } else {
        g_assert_cmpstr(signal, ==, "NotificationClosed");
        g_variant_get(parameters, "(uu)", &signals->id[i], &signals->reason[i]);
    }
    if (signals->count == signals->expected)
        g_main_loop_quit(signals->loop);
}

static gboolean signal_timeout(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_CONTINUE;
}

static void expect_signal(Signals *signals, guint index, guint id, guint reason)
{
    signals->expected = index + 1;
    if (signals->count < signals->expected) {
        guint timeout = g_timeout_add(2500, signal_timeout, signals->loop);
        g_main_loop_run(signals->loop);
        g_source_remove(timeout);
    }
    g_assert_cmpuint(signals->count, >=, signals->expected);
    g_assert_cmpuint(signals->id[index], ==, id);
    g_assert_cmpuint(signals->reason[index], ==, reason);
}

static void test_signals_and_expiry(void)
{
    g_autoptr(GDBusConnection) client = client_new();
    g_autoptr(GDBusConnection) other = client_new();
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    Signals signals = { .loop = loop };
    IslandNative *native = island_native_new();
    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NAME, NULL,
        PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE, signal_cb, &signals, NULL);

    guint resident = notify(client, 0, "", "", "", TRUE, hints(TRUE), 0);
    guint64 revision = island_native_revision(native);
    g_assert_true(island_native_invoke(native, resident, NULL));
    expect_signal(&signals, 0, resident, 0);
    g_assert_cmpuint(island_native_revision(native), ==, revision);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) denied = call(other, "CloseNotification", g_variant_new("(u)", resident), &error);
    g_assert_null(denied);
    g_assert_error(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS);
    g_clear_error(&error);
    g_autoptr(GVariant) closed = call(client, "CloseNotification", g_variant_new("(u)", resident), &error);
    g_assert_no_error(error);
    expect_signal(&signals, 1, resident, 3);

    guint ordinary = notify(client, 0, "", "", "", TRUE, NULL, 0);
    g_assert_true(island_native_invoke(native, ordinary, NULL));
    expect_signal(&signals, 2, ordinary, 0);
    expect_signal(&signals, 3, ordinary, 2);
    g_assert_false(island_native_invoke(native, ordinary, "synthetic-focus"));

    island_native_configure(native, FALSE, 1);
    guint persistent = notify(client, 0, "", "", "", FALSE, NULL, 0);
    guint expires = notify(client, 0, "", "", "", FALSE, NULL, -1);
    revision = island_native_revision(native);
    expect_signal(&signals, 4, expires, 1); /* Timer emits without a snapshot read. */
    g_assert_cmpuint(island_native_revision(native), >, revision);
    guint short_lived = notify(client, 0, "", "", "", TRUE, NULL, 150);
    guint64 short_revision = island_native_arrival_revision(native, short_lived);
    g_assert_true(island_native_actions_live(native, short_lived, short_revision));
    island_native_hold(native, short_lived); /* Explicit timeout cannot be renewed. */
    g_usleep(200 * 1000); /* No main-context iteration; revision must prune itself. */
    g_assert_false(island_native_actions_live(native, short_lived, short_revision));
    g_assert_cmpuint(island_native_arrival_revision(native, short_lived), ==, short_revision);
    revision = island_native_revision(native);
    expect_signal(&signals, 5, short_lived, 1);
    g_autoptr(GVariant) snapshot = island_native_snapshot(native);
    g_assert_cmpuint(g_variant_n_children(snapshot), ==, 1);
    g_assert_cmpuint(island_native_revision(native), ==, revision);
    island_native_close(native, persistent, 2);
    expect_signal(&signals, 6, persistent, 2);
    guint focused = notify(client, 0, "", "", "", TRUE, NULL, 0);
    g_assert_true(island_native_invoke(native, focused, "synthetic-focus"));
    expect_signal(&signals, 7, focused, 5);
    expect_signal(&signals, 8, focused, 0);
    expect_signal(&signals, 9, focused, 2);
    guint held = notify(client, 0, "", "", "", FALSE, NULL, -1);
    island_native_configure(native, FALSE, 0);
    revision = island_native_revision(native);
    island_native_hold(native, 0);
    island_native_hold(native, held);
    g_assert_cmpuint(island_native_revision(native), ==, revision);
    g_usleep(1100 * 1000);
    g_assert_cmpuint(island_native_revision(native), ==, revision);
    g_dbus_connection_signal_unsubscribe(client, subscription);
    island_native_free(native);
}

static guint64 expect_actions(GVariant *rows, const char *const *expected)
{
    g_assert_cmpuint(g_variant_n_children(rows), ==, 1);
    g_autoptr(GVariant) row = g_variant_get_child_value(rows, 0);
    g_autoptr(GVariant) actions = g_variant_lookup_value(row, "actions", G_VARIANT_TYPE_STRING_ARRAY);
    g_autoptr(GVariant) wanted = g_variant_ref_sink(g_variant_new_strv(expected, -1));
    g_assert_nonnull(actions);
    g_assert_true(g_variant_equal(actions, wanted));
    guint64 revision = 0;
    g_assert_true(g_variant_lookup(row, "arrival_revision", "t", &revision));
    g_assert_cmpuint(revision, >, 0);
    return revision;
}

static void test_action_pairs_and_privacy(void)
{
    g_autoptr(GDBusConnection) client = client_new();
    IslandNative *native = island_native_new();
    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    island_native_enable_arrivals(native);
    g_autofree char *long_key = g_strnfill(129, 'a');
    g_autofree char *long_label = g_strnfill(257, 'b');
    const char *const input[] = {
        "dup", "Ambiguous", "", "Empty key", "blank", "", "ctl", "A\nB",
        long_key, "Long key", "long-label", long_label, "dup2", "Unpaired duplicate",
        "a", "Tiếng Việt", "b", "B", "c", "C", "d", "D", "e", "E", "f", "F",
        "g", "G", "h", "H", "i", "Over limit", "default", "",
        "dup", "", "dup2", NULL,
    };
    const char *const valid[] = {
        "a", "Tiếng Việt", "b", "B", "c", "C", "d", "D", "e", "E", "f", "F",
        "g", "G", "h", "H", "default", "", NULL,
    };
    const char *const private[] = { "default", "", NULL };
    guint id = notify_actions(client, 0, "", "", "", input, NULL, 0);
    g_autoptr(GVariant) snapshot = island_native_snapshot(native);
    g_autoptr(GVariant) arrivals = island_native_take_arrivals(native);
    guint64 revision = expect_actions(snapshot, valid);
    g_assert_cmpuint(expect_actions(arrivals, valid), ==, revision);
    g_assert_false(island_native_invoke_key(native, id, revision, "dup", NULL));
    g_assert_false(island_native_invoke_key(native, id, revision, "dup2", NULL));
    g_assert_false(island_native_invoke_key(native, id, revision, "i", NULL));

    const char *const updated[] = { "a", "Nhạy cảm", "default", "Nhãn riêng", NULL };
    g_assert_cmpuint(notify_actions(client, id, "", "", "", updated, NULL, 0), ==, id);
    guint64 updated_revision = island_native_arrival_revision(native, id);
    g_assert_cmpuint(updated_revision, >, revision);
    island_native_configure(native, TRUE, 0);
    g_clear_pointer(&snapshot, g_variant_unref);
    snapshot = island_native_snapshot(native);
    guint64 hidden_revision = expect_actions(snapshot, private);
    g_assert_cmpuint(hidden_revision, >, updated_revision);
    g_assert_false(island_native_invoke_key(native, id, updated_revision, "default", NULL));
    g_assert_false(island_native_invoke_key(native, id, hidden_revision, "a", NULL));
    g_clear_pointer(&arrivals, g_variant_unref);
    arrivals = island_native_take_arrivals(native);
    g_assert_cmpuint(g_variant_n_children(arrivals), ==, 0);

    g_assert_cmpuint(notify_actions(client, id, "", "", "", updated, NULL, 0), ==, id);
    island_native_configure(native, FALSE, 0);
    g_clear_pointer(&snapshot, g_variant_unref);
    snapshot = island_native_snapshot(native);
    g_clear_pointer(&arrivals, g_variant_unref);
    arrivals = island_native_take_arrivals(native);
    g_assert_cmpuint(expect_actions(snapshot, private), ==, expect_actions(arrivals, private));

    const char *const ambiguous[] = { "default", "Open", "default", "", NULL };
    g_assert_cmpuint(notify_actions(client, id, "", "", "", ambiguous, NULL, 0), ==, id);
    g_assert_false(island_native_invoke(native, id, NULL));
    const char *oversized[514] = { "default", "" };
    for (guint i = 2; i < G_N_ELEMENTS(oversized) - 1; i++)
        oversized[i] = "x";
    g_assert_cmpuint(notify_actions(client, id, "", "", "", oversized, NULL, 0), ==, id);
    g_assert_false(island_native_actions_live(native, id, island_native_arrival_revision(native, id)));
    g_assert_false(island_native_invoke(native, id, NULL));
    island_native_free(native);
}

static void test_invoke_key(void)
{
    g_autoptr(GDBusConnection) client = client_new();
    g_autoptr(GDBusConnection) other = client_new();
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    Signals signals = { .loop = loop, .expected_key = "extra" };
    Signals observer = { .loop = loop, .expected_key = "extra" };
    IslandNative *native = island_native_new();
    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    island_native_enable_arrivals(native);
    island_native_configure(native, FALSE, 1);
    guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NAME, NULL,
        PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE, signal_cb, &signals, NULL);
    guint observation = g_dbus_connection_signal_subscribe(other, NULL, NAME, NULL,
        PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE, signal_cb, &observer, NULL);

    guint id = notify(client, 0, "", "", "", TRUE, hints(TRUE), 0);
    guint64 revision = island_native_arrival_revision(native, id);
    const char *const updated[] = { "extra", "Only the label changed", "default", "Default label", NULL };
    g_assert_cmpuint(notify_actions(client, id, "", "", "", updated, hints(TRUE), -1), ==, id);
    island_native_sync_queue(native, &id, 1);
    guint64 current = island_native_arrival_revision(native, id);
    g_assert_cmpuint(current, >, revision);
    g_assert_true(island_native_actions_live(native, id, current));
    g_assert_false(island_native_actions_live(native, id, revision));
    g_assert_false(island_native_actions_live(native, id, 0));
    g_assert_false(island_native_invoke_key(native, id, 0, "extra", NULL));
    g_assert_false(island_native_invoke_key(native, id, revision, "extra", NULL));
    g_assert_false(island_native_invoke_key(native, id, current, "Only the label changed", NULL));
    g_assert_false(island_native_invoke_key(native, id, current, NULL, NULL));
    g_assert_true(island_native_invoke_key(native, id, current, "extra", "synthetic-focus"));
    expect_signal(&signals, 0, id, 5);
    expect_signal(&signals, 1, id, 0);
    g_assert_cmpuint(island_native_arrival_revision(native, id), ==, current);

    guint ordinary = notify(client, 0, "", "", "", TRUE, NULL, 0);
    guint64 ordinary_revision = island_native_arrival_revision(native, ordinary);
    g_assert_true(island_native_invoke_key(native, ordinary, ordinary_revision, "extra", "\xff"));
    expect_signal(&signals, 2, ordinary, 0);
    expect_signal(&signals, 3, ordinary, 2);
    g_assert_false(island_native_invoke_key(native, ordinary, ordinary_revision, "extra", NULL));

    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) caps = call(other, "GetCapabilities", NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(caps);
    g_assert_cmpuint(observer.count, ==, 0);
    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_dbus_connection_signal_unsubscribe(other, observation);
    guint64 before_disconnect = island_native_revision(native);
    g_assert_true(g_dbus_connection_close_sync(client, NULL, &error));
    g_assert_no_error(error);
    const char *sender = g_dbus_connection_get_unique_name(client);
    g_autoptr(GVariant) absent = bus_call(other, "GetNameOwner", g_variant_new("(s)", sender), &error);
    g_assert_null(absent);
    g_assert_error(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER);
    g_clear_error(&error);
    /* The daemon queued NameOwnerChanged on Native's connection before this reply. */
    GDBusConnection *connection = island_native_connection(native);
    g_autoptr(GVariant) barrier = bus_call(connection, "GetId", NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(barrier);
    while (g_main_context_iteration(NULL, FALSE)) {}
    g_assert_false(island_native_actions_live(native, id, current));
    g_assert_false(island_native_invoke_key(native, id, current, "extra", NULL));
    g_assert_cmpuint(island_native_revision(native), >, before_disconnect);
    g_autoptr(GVariant) snapshot = island_native_snapshot(native);
    static const char *const empty[] = { NULL };
    g_assert_cmpuint(expect_actions(snapshot, empty), ==, current);
    g_autoptr(GVariant) arrivals = island_native_take_arrivals(native);
    g_assert_cmpuint(g_variant_n_children(arrivals), ==, 2);
    g_autoptr(GVariant) arrival = g_variant_get_child_value(arrivals, 1);
    g_autoptr(GVariant) actions = g_variant_lookup_value(arrival, "actions", G_VARIANT_TYPE_STRING_ARRAY);
    g_assert_nonnull(actions);
    g_assert_cmpuint(g_variant_n_children(actions), ==, 0);
    /* A stale banner/history hold must not make the dead sender's notice permanent. */
    guint owner_test = notify(other, 0, "", "", "", TRUE, NULL, -1);
    guint64 owner_revision = island_native_arrival_revision(native, owner_test);
    const guint held[] = { id, owner_test };
    island_native_sync_queue(native, held, G_N_ELEMENTS(held));
    g_usleep(1100 * 1000);
    g_assert_true(island_native_actions_live(native, owner_test, owner_revision));
    g_clear_pointer(&snapshot, g_variant_unref);
    snapshot = island_native_snapshot(native);
    g_assert_cmpuint(g_variant_n_children(snapshot), ==, 1);
    g_assert_cmpuint(island_native_arrival_revision(native, id), ==, 0);

    g_autoptr(GVariant) released = bus_call(connection, "ReleaseName", g_variant_new("(s)", NAME), &error);
    g_assert_no_error(error);
    g_assert_nonnull(released);
    while (g_main_context_iteration(NULL, FALSE)) {}
    g_assert_false(island_native_owned(native));
    g_assert_false(island_native_actions_live(native, owner_test, owner_revision));
    g_assert_false(island_native_invoke_key(native, owner_test, owner_revision, "extra", NULL));
    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    g_assert_false(island_native_actions_live(native, owner_test, owner_revision));
    g_assert_false(island_native_invoke_key(native, owner_test, owner_revision, "extra", NULL));
    island_native_free(native);
}

static void test_actionless_queue_after_disconnect(void)
{
    g_autoptr(GDBusConnection) client = client_new();
    g_autoptr(GDBusConnection) observer = client_new();
    IslandNative *native = island_native_new();
    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    island_native_enable_arrivals(native);
    island_native_configure(native, FALSE, 1);

    static const char *const empty[] = { NULL };
    guint id = notify_actions(client, 0, "", "", "", empty, NULL, -1);
    island_native_sync_queue(native, &id, 1);
    g_assert_cmpuint(notify_actions(client, id, "", "Replacement", "", empty, NULL, -1), ==, id);
    guint64 revision = island_native_arrival_revision(native, id);

    g_autoptr(GError) error = NULL;
    g_assert_true(g_dbus_connection_close_sync(client, NULL, &error));
    g_assert_no_error(error);
    g_autoptr(GVariant) absent = bus_call(observer, "GetNameOwner",
        g_variant_new("(s)", g_dbus_connection_get_unique_name(client)), &error);
    g_assert_null(absent);
    g_assert_error(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER);
    g_clear_error(&error);
    /* Wait for Native's connection to receive the queued NameOwnerChanged. */
    g_autoptr(GVariant) barrier = bus_call(island_native_connection(native), "GetId", NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(barrier);
    while (g_main_context_iteration(NULL, FALSE)) {}

    g_usleep(1100 * 1000);
    g_autoptr(GVariant) snapshot = island_native_snapshot(native);
    g_assert_cmpuint(expect_actions(snapshot, empty), ==, revision);

    island_native_sync_queue(native, NULL, 0);
    g_assert_cmpuint(island_native_arrival_revision(native, id), ==, revision);
    g_usleep(1100 * 1000);
    g_clear_pointer(&snapshot, g_variant_unref);
    snapshot = island_native_snapshot(native);
    g_assert_cmpuint(g_variant_n_children(snapshot), ==, 0);
    island_native_free(native);
}

static void test_queue_deadlines(void)
{
    g_autoptr(GDBusConnection) client = client_new();
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    Signals signals = { .loop = loop };
    IslandNative *native = island_native_new();
    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    island_native_enable_arrivals(native);
    island_native_configure(native, FALSE, 1);
    guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NAME, NULL,
        PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE, signal_cb, &signals, NULL);

    static const char *const empty[] = { NULL };
    guint timed = notify_actions(client, 0, "", "", "", empty, NULL, -1);
    guint indefinite = notify_actions(client, 0, "", "", "", empty, NULL, -1);
    const guint held[] = { timed, indefinite };
    island_native_sync_queue(native, held, G_N_ELEMENTS(held));

    g_assert_cmpuint(notify_actions(client, timed, "", "", "", empty, NULL, 200), ==, timed);
    g_assert_cmpuint(notify_actions(client, indefinite, "", "", "", empty, NULL, 0), ==, indefinite);
    island_native_sync_queue(native, held, G_N_ELEMENTS(held));
    expect_signal(&signals, 0, timed, 1);

    island_native_sync_queue(native, NULL, 0);
    guint unqueued = notify_actions(client, 0, "", "", "", empty, NULL, -1);
    expect_signal(&signals, 1, unqueued, 1);
    g_autoptr(GVariant) snapshot = island_native_snapshot(native);
    g_assert_cmpuint(expect_actions(snapshot, empty), ==,
                     island_native_arrival_revision(native, indefinite));
    g_dbus_connection_signal_unsubscribe(client, subscription);
    island_native_free(native);
}

static void test_hot_banner_policy(void)
{
    g_autoptr(GDBusConnection) client = client_new();
    IslandNative *native = island_native_new();
    g_assert_nonnull(native);
    g_assert_true(island_native_acquire(native, ISLAND_NATIVE_FREE_ONLY));
    island_native_configure(native, FALSE, 0);
    const guint old = notify(client, 0, "", "Old title", "Old body", TRUE, NULL, -1);
    island_native_sync_queue(native, &old, 1);
    const guint64 revision = island_native_revision(native);

    island_native_set_banner_policy(native, 1, TRUE);
    g_assert_cmpuint(island_native_revision(native), ==, revision);
    const guint recent = notify(client, 0, "", "New title", "New body", TRUE, NULL, -1);
    g_assert_cmpint(island_native_banner_seconds(native, old), ==, 0);
    g_assert_cmpint(island_native_banner_seconds(native, recent), ==, 1);
    g_autoptr(GVariant) snapshot = island_native_snapshot(native);
    g_autoptr(GVariant) old_row = g_variant_get_child_value(snapshot, 0);
    g_autoptr(GVariant) new_row = g_variant_get_child_value(snapshot, 1);
    gboolean silent = TRUE;
    g_assert_true(g_variant_lookup(old_row, "suppress_sound", "b", &silent));
    g_assert_false(silent);
    g_assert_true(g_variant_lookup(new_row, "suppress_sound", "b", &silent));
    g_assert_true(silent);

    island_native_set_hidden(native, TRUE);
    g_assert_cmpint(island_native_banner_seconds(native, old), ==, 0);
    g_assert_cmpint(island_native_banner_seconds(native, recent), ==, 1);
    island_native_sync_queue(native, NULL, 0);
    g_usleep(1100 * 1000);
    g_autoptr(GVariant) remaining = island_native_snapshot(native);
    g_assert_cmpuint(g_variant_n_children(remaining), ==, 1);
    g_autoptr(GVariant) row = g_variant_get_child_value(remaining, 0);
    guint id = 0;
    g_assert_true(g_variant_lookup(row, "id", "u", &id));
    g_assert_cmpuint(id, ==, old);
    const char *summary;
    g_assert_false(g_variant_lookup(row, "summary", "&s", &summary));
    island_native_free(native);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    g_test_add_func("/native/ownership", test_ownership);
    g_test_add_func("/native/snapshot", test_snapshot);
    g_test_add_func("/native/signals-and-expiry", test_signals_and_expiry);
    g_test_add_func("/native/action-pairs-and-privacy", test_action_pairs_and_privacy);
    g_test_add_func("/native/invoke-key", test_invoke_key);
    g_test_add_func("/native/actionless-queue-after-disconnect", test_actionless_queue_after_disconnect);
    g_test_add_func("/native/queue-deadlines", test_queue_deadlines);
    g_test_add_func("/native/hot-banner-policy", test_hot_banner_policy);
    int result = g_test_run();
    g_test_dbus_down(bus);
    g_clear_object(&bus);
    return result;
}
