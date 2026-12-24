#include "island_notifications.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

#define NOTIFICATIONS "org.freedesktop.Notifications"
#define NOTIFICATIONS_PATH "/org/freedesktop/Notifications"
#define WAIT_LIMIT (5 * G_TIME_SPAN_SECOND)

static const char xml[] =
    "<node><interface name='" NOTIFICATIONS "'>"
    "<method name='GetNotifications'><arg type='aa{sv}' direction='out'/></method>"
    "<method name='InvokeAction'><arg type='u' direction='in'/>"
    "<arg type='s' direction='in'/></method>"
    "</interface></node>";

static const struct {
    guint id;
    const char *summary;
} messages[] = {
    { 801, "Already present" },
    { 923, "New message" },
    { 1047, "Received during DND" },
    { 1181, "Received after DND" },
    { 1301, "Filtered" },
    { 1440, "Batch first" },
    { 1550, "Batch second" },
};

typedef struct {
    guint visible_count, list_calls, invoke_calls, invoked_id;
    char *invoked_key;
    const char *desktop;
    gboolean replacement, no_default;
} MockNotifications;

static guint message_id(guint index)
{
    return index < G_N_ELEMENTS(messages) ? messages[index].id : 2000 + index;
}

static void method_call(GDBusConnection *connection, const char *sender,
                        const char *path, const char *interface, const char *method,
                        GVariant *parameters, GDBusMethodInvocation *invocation,
                        gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    MockNotifications *mock = data;
    if (g_str_equal(method, "GetNotifications")) {
        GVariantBuilder list;
        g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
        for (guint i = 0; i < mock->visible_count; i++) {
            GVariantBuilder entry;
            g_variant_builder_init(&entry, G_VARIANT_TYPE_VARDICT);
            gboolean replaced = i == 6 && mock->replacement;
            const char *summary = replaced ? "Replacement" :
                i < G_N_ELEMENTS(messages) ? messages[i].summary : "Bulk message";
            g_variant_builder_add(&entry, "{sv}", "id", g_variant_new_uint32(message_id(i)));
            g_variant_builder_add(&entry, "{sv}", "app_name",
                                  g_variant_new_string(i == 4 ? "Filtered App" : "Mock App"));
            g_variant_builder_add(&entry, "{sv}", "summary",
                                  g_variant_new_string(summary));
            g_variant_builder_add(&entry, "{sv}", "body", g_variant_new_string("Mock body"));
            g_variant_builder_add(&entry, "{sv}", "icon",
                                  g_variant_new_string(mock->desktop ? "org.orbit.Test" : "mock-icon"));
            if (mock->desktop)
                g_variant_builder_add(&entry, "{sv}", "desktop_entry", g_variant_new_string(mock->desktop));
            g_variant_builder_add(&entry, "{sv}", "actions",
                                  g_variant_new_strv((const char *[]) {
                                       replaced || mock->no_default ? "alternate" : "default", "Open" }, 2));
            g_variant_builder_add_value(&list, g_variant_builder_end(&entry));
        }
        mock->list_calls++;
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(aa{sv})", &list));
    } else {
        g_assert_cmpstr(method, ==, "InvokeAction");
        mock->invoke_calls++;
        g_free(mock->invoked_key);
        g_variant_get(parameters, "(us)", &mock->invoked_id, &mock->invoked_key);
        g_dbus_method_invocation_return_value(invocation, g_variant_new("()"));
    }
}

static void dispatch(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static const IslandMessage *poll_notifications(IslandNotifications *notifications)
{
    dispatch();
    return island_notifications_poll(notifications, g_get_monotonic_time());
}

static void pump_snapshots(IslandNotifications *notifications,
                           const MockNotifications *mock, gboolean silent)
{
    /* Keep pumping past one reply so silence cannot pass merely because a
     * snapshot has not been consumed yet. */
    const guint target = mock->list_calls + 3;
    const gint64 deadline = g_get_monotonic_time() + WAIT_LIMIT;
    do {
        const IslandMessage *message = poll_notifications(notifications);
        if (silent && message)
            g_error("Unexpected banner %u (%u entries in mock snapshot)", message->id,
                    mock->visible_count);
        if (mock->list_calls >= target)
            return;
        g_usleep(5000);
    } while (g_get_monotonic_time() < deadline);
    g_assert_cmpuint(mock->list_calls, >=, target);
}

static void expect_silence(IslandNotifications *notifications, const MockNotifications *mock)
{
    pump_snapshots(notifications, mock, TRUE);
}

static const IslandMessage *expect_banner(IslandNotifications *notifications, guint index)
{
    const gint64 deadline = g_get_monotonic_time() + WAIT_LIMIT;
    const IslandMessage *message;
    do {
        message = poll_notifications(notifications);
        if (message && message->id == message_id(index))
            break;
        g_usleep(5000);
    } while (g_get_monotonic_time() < deadline);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, message_id(index));
    g_assert_cmpstr(message->app, ==, index == 4 ? "Filtered App" : "Mock App");
    return message;
}

static void expect_message(IslandNotifications *notifications, guint index)
{
    const IslandMessage *message = expect_banner(notifications, index);
    g_assert_cmpstr(message->title, ==, messages[index].summary);
    g_assert_cmpstr(message->body, ==, "Mock body");
    g_assert_true(message->action);
}

static const IslandMessage *expect_history(IslandNotifications *notifications, guint index,
                                          guint id, gboolean expected_unread)
{
    const char *time = NULL;
    gboolean unread = FALSE;
    const IslandMessage *message = island_notifications_at(notifications, index, &time, &unread);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, id);
    g_assert_cmpint(unread, ==, expected_unread);
    g_assert_nonnull(time);
    g_assert_true(g_regex_match_simple("^(0[0-9]|1[0-9]|2[0-3]):[0-5][0-9]$", time, 0, 0));
    return message;
}

static void set_dnd(const char *status_path, gboolean enabled)
{
    g_autoptr(GError) error = NULL;
    g_assert_true(g_file_set_contents(status_path, enabled ? "on\n" : "off\n", -1, &error));
    g_assert_no_error(error);
}

static const struct {
    const char *id, *args, *flags;
} desktop_files[] = {
    { "org.orbit.Test.desktop", " %U", "" },
    { "org.orbit.Hidden.desktop", "", "Hidden=true\n" },
    { "org.orbit.NoDisplay.desktop", "", "NoDisplay=true\n" },
    { "org.orbit.OtherDesktop.desktop", "", "OnlyShowIn=NotOrbitTest;\n" },
    { "org.orbit.Terminal.desktop", "", "Terminal=true\n" },
    { "org.orbit.Arguments.desktop", " --unexpected", "" },
};

static void expect_launches(const char *launch_log, guint count)
{
    g_autoptr(GError) error = NULL;
    g_autofree char *expected = g_strnfill(count, '+');
    const gint64 deadline = g_get_monotonic_time() + WAIT_LIMIT;
    do {
        g_autofree char *contents = NULL;
        g_assert_true(g_file_get_contents(launch_log, &contents, NULL, &error));
        if (g_str_equal(contents, expected))
            return;
        g_assert_true(g_str_has_prefix(expected, contents));
        dispatch();
        g_usleep(5000);
    } while (g_get_monotonic_time() < deadline);
    g_error("Expected %u synthetic desktop launches", count);
}

static void test_fallback(MockNotifications *mock, const char *status_path, const char *launch_log)
{
    mock->visible_count = 1;
    mock->desktop = "org.orbit.Test";
    mock->no_default = TRUE;
    IslandNotifications *n = island_notifications_new(NULL, NULL, FALSE);
    g_assert_nonnull(n);
    expect_silence(n, mock);
    mock->visible_count++;
    expect_banner(n, 1);
    island_notifications_dismiss(n, message_id(1), TRUE);
    expect_silence(n, mock);
    expect_launches(launch_log, 0); /* Opt-in is required. */
    island_notifications_free(n);

    mock->visible_count = 1;
    n = island_notifications_new(NULL, NULL, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_fallback(n);
    expect_silence(n, mock);
    mock->visible_count++;
    expect_banner(n, 1);
    expect_launches(launch_log, 0);
    island_notifications_dismiss(n, message_id(1), TRUE);
    expect_launches(launch_log, 1); /* Valid banner, no center and no default action. */
    for (guint i = 1; i < G_N_ELEMENTS(desktop_files); i++) {
        mock->desktop = desktop_files[i].id;
        const guint index = mock->visible_count++;
        expect_banner(n, index);
        island_notifications_dismiss(n, message_id(index), TRUE);
    }
    const char *rejected[] = { "../org.orbit.Test", " org.orbit.Test ", "file:///org.orbit.Test",
                              "org.orbit.Missing", NULL };
    for (guint i = 0; i < G_N_ELEMENTS(rejected); i++) {
        mock->desktop = rejected[i];
        const guint index = mock->visible_count++;
        expect_banner(n, index);
        island_notifications_dismiss(n, message_id(index), TRUE);
    }
    mock->desktop = "org.orbit.Test.desktop";
    mock->no_default = FALSE;
    guint index = mock->visible_count++;
    expect_banner(n, index);
    const guint invokes = mock->invoke_calls;
    island_notifications_dismiss(n, message_id(index), TRUE);
    expect_silence(n, mock);
    g_assert_cmpuint(mock->invoke_calls, ==, invokes + 1);
    mock->no_default = TRUE;
    index = mock->visible_count++;
    expect_banner(n, index);
    island_notifications_dismiss(n, message_id(index), FALSE);
    expect_silence(n, mock);
    index = mock->visible_count++;
    expect_banner(n, index);
    island_notifications_dismiss(n, message_id(index), TRUE);
    mock->visible_count--; /* Close after the click, before fresh verification. */
    expect_silence(n, mock);
    index = mock->visible_count++;
    expect_banner(n, index);
    island_notifications_dismiss(n, message_id(index), TRUE);
    mock->desktop = "org.orbit.Test"; /* Same resulting app ID, changed notification identity. */
    expect_silence(n, mock);
    index = mock->visible_count++;
    expect_banner(n, index);
    island_notifications_dismiss(n, message_id(index), TRUE);
    island_notifications_remove(n, message_id(index));
    expect_silence(n, mock);
    index = mock->visible_count++;
    expect_banner(n, index);
    set_dnd(status_path, TRUE);
    island_notifications_dismiss(n, message_id(index), TRUE);
    expect_silence(n, mock);
    expect_launches(launch_log, 1);
    island_notifications_free(n);

    set_dnd(status_path, FALSE);
    mock->visible_count = 1;
    n = island_notifications_new(NULL, NULL, TRUE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    island_notifications_enable_fallback(n);
    expect_silence(n, mock);
    mock->visible_count++;
    expect_banner(n, 1);
    island_notifications_open(n, message_id(1));
    expect_launches(launch_log, 2); /* Active center row without an action. */
    mock->no_default = FALSE;
    mock->visible_count++;
    const IslandMessage *banner = expect_banner(n, 2);
    g_assert_true(banner->action);
    g_assert_null(banner->title);
    g_assert_null(banner->body);
    mock->visible_count--;
    pump_snapshots(n, mock, FALSE);
    g_assert_null(poll_notifications(n));
    set_dnd(status_path, TRUE);
    island_notifications_open(n, message_id(2));
    expect_silence(n, mock);
    expect_launches(launch_log, 2);
    set_dnd(status_path, FALSE);
    island_notifications_open(n, message_id(2));
    expect_silence(n, mock);
    expect_launches(launch_log, 2); /* Expiry cannot turn a default action into an app launch. */
    island_notifications_remove(n, message_id(2));
    island_notifications_open(n, message_id(2));
    expect_silence(n, mock);
    expect_launches(launch_log, 2);
    g_assert_cmpuint(mock->invoke_calls, ==, invokes + 1);
    island_notifications_free(n);
}

static void test_native_inbox(GDBusConnection *client)
{
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 4, FALSE, TRUE, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    for (int i = 0; i < 2; i++) {
        g_dbus_connection_call(client, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS, "Notify",
            g_variant_new("(susss@as@a{sv}i)", "Fixture", 0u, "", "Title", "Body",
                g_variant_new_strv((const char *[]){"default", "Open"}, 2),
                g_variant_new_parsed(i ? "{'transient': <true>}" : "{'suppress-sound': <true>}"),
                -1), G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, NULL, NULL, NULL);
        const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
        const IslandMessage *m;
        while (!(m = poll_notifications(n)) && g_get_monotonic_time() < end)
            g_usleep(5000);
        g_assert_nonnull(m);
        g_assert_true(m->action && m->default_timeout);
        g_assert_cmpstr(m->title, ==, "Title");
        g_assert_cmpint(m->transient, ==, i);
        g_assert_cmpuint(island_notifications_count(n), ==, 1);
        if (i)
            island_notifications_expire(n, m->id);
        else {
            g_assert_true(m->silent);
            island_notifications_dismiss(n, m->id, TRUE);
        }
        g_assert_null(poll_notifications(n));
    }
    island_notifications_free(n);
}

typedef struct {
    GVariant *reply;
    gboolean done;
} NativeReply;

static void native_reply(GObject *object, GAsyncResult *result, gpointer data)
{
    NativeReply *call = data;
    g_autoptr(GError) error = NULL;
    call->reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, &error);
    g_assert_no_error(error);
    call->done = TRUE;
}

static void native_wait(NativeReply *calls, guint count)
{
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    for (guint i = 0; i < count; i++) {
        while (!calls[i].done && g_get_monotonic_time() < end) {
            dispatch(); /* Process the private bus, not the notification refresh. */
            if (!calls[i].done)
                g_usleep(1000);
        }
        g_assert_true(calls[i].done);
    }
}

static void native_notify(GDBusConnection *client, const char *app, guint replaces,
                          gboolean transient, gint timeout, NativeReply *call)
{
    g_dbus_connection_call(client, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS, "Notify",
        g_variant_new("(susss@as@a{sv}i)", app, replaces, "", "Burst title", "Burst body",
            g_variant_new_strv((const char *[]){"default", "Open"}, 2),
            g_variant_new_parsed("{'transient': <%b>}", transient), timeout),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, native_reply, call);
}

static guint native_id(NativeReply *call)
{
    guint id;
    g_variant_get(call->reply, "(u)", &id);
    g_clear_pointer(&call->reply, g_variant_unref);
    return id;
}

typedef struct {
    guint count, id;
    char *key;
} NativeAction;

static void native_action(GDBusConnection *connection, const char *sender,
                          const char *path, const char *interface, const char *signal,
                          GVariant *parameters, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    NativeAction *action = data;
    action->count++;
    g_free(action->key);
    g_variant_get(parameters, "(us)", &action->id, &action->key);
}

static guint native_notify_fixture(GDBusConnection *client, gboolean action,
                                   gboolean transient, gint timeout)
{
    NativeReply call = {0};
    g_dbus_connection_call(client, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS, "Notify",
        g_variant_new("(susss@as@a{sv}i)", "Mock App", 0u, "", "Title", "Body",
            g_variant_new_strv((const char *[]){"default", "Open"}, action ? 2 : 0),
            g_variant_new_parsed("{'transient': <%b>, 'desktop-entry': <'org.orbit.Test'>}",
                                 transient), timeout),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, native_reply, &call);
    native_wait(&call, 1);
    return native_id(&call);
}

static void test_native_history_action(GDBusConnection *client, const char *launch_log)
{
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, FALSE, TRUE, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    island_notifications_enable_fallback(n);
    NativeAction action = {0};
    guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NOTIFICATIONS,
        "ActionInvoked", NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        native_action, &action, NULL);

    g_test_message("Native history: expired actionless rows still launch their verified app");
    const guint actionless = native_notify_fixture(client, FALSE, FALSE, 10);
    g_usleep(50 * 1000);
    g_assert_null(poll_notifications(n));
    g_assert_false(expect_history(n, 0, actionless, TRUE)->action);
    island_notifications_open(n, actionless);
    expect_launches(launch_log, 1);

    g_test_message("Native history: auto-hiding a default-timeout banner preserves its action");
    const guint retained = native_notify_fixture(client, TRUE, FALSE, -1);
    const IslandMessage *message = poll_notifications(n);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, retained);
    g_assert_true(message->action && message->default_timeout && !message->transient);
    island_notifications_expire(n, retained);
    g_assert_null(poll_notifications(n));
    g_usleep(1100 * 1000); /* Exceed the original deadline even from banner expiry. */
    g_assert_null(poll_notifications(n));
    g_assert_true(expect_history(n, 0, retained, TRUE)->action);
    g_assert_cmpuint(action.count, ==, 0);
    g_assert_true(island_notifications_open(n, retained));
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    while (!action.count && g_get_monotonic_time() < end) {
        dispatch();
        if (!action.count)
            g_usleep(1000);
    }
    g_assert_cmpuint(action.count, ==, 1);
    g_assert_cmpuint(action.id, ==, retained);
    g_assert_cmpstr(action.key, ==, "default");
    g_assert_null(poll_notifications(n));
    g_assert_false(expect_history(n, 0, retained, FALSE)->action);
    g_assert_false(island_notifications_open(n, retained)); /* Consumed action. */

    g_test_message("Native history: the sender can revoke a retained action");
    const guint revoked = native_notify_fixture(client, TRUE, FALSE, -1);
    message = poll_notifications(n);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, revoked);
    island_notifications_dismiss(n, revoked, FALSE); /* Hover into center or banner ×. */
    g_assert_null(poll_notifications(n));
    g_assert_true(expect_history(n, 0, revoked, TRUE)->action);
    NativeReply close = {0};
    g_dbus_connection_call(client, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS,
        "CloseNotification", g_variant_new("(u)", revoked), G_VARIANT_TYPE("()"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, native_reply, &close);
    native_wait(&close, 1);
    g_variant_unref(close.reply);
    g_assert_null(poll_notifications(n));
    g_assert_false(expect_history(n, 0, revoked, TRUE)->action);
    island_notifications_open(n, revoked);

    g_test_message("Native history: an explicitly timed-out action cannot invoke or fall back");
    const guint explicit = native_notify_fixture(client, TRUE, FALSE, 10);
    g_usleep(50 * 1000);
    g_assert_null(poll_notifications(n));
    g_assert_false(expect_history(n, 0, explicit, TRUE)->action);
    island_notifications_open(n, explicit);

    g_test_message("Native history: transient default-timeout banners leave no history action");
    const guint transient = native_notify_fixture(client, TRUE, TRUE, -1);
    message = poll_notifications(n);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, transient);
    g_assert_true(message->action && message->default_timeout && message->transient);
    island_notifications_expire(n, transient);
    g_assert_null(poll_notifications(n));
    g_assert_cmpuint(island_notifications_count(n), ==, 4);
    island_notifications_open(n, transient);
    dispatch();
    g_assert_cmpuint(action.count, ==, 1);
    expect_launches(launch_log, 1);

    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_free(action.key);
    island_notifications_free(n);
}

static void test_native_remove_replaced_history(GDBusConnection *client)
{
    g_test_message("Native history: removing a stale row leaves its unpolled replacement actionable");
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, FALSE, TRUE, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    NativeAction action = {0};
    guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NOTIFICATIONS,
        "ActionInvoked", NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        native_action, &action, NULL);

    NativeReply original = {0};
    native_notify(client, "Original", 0, FALSE, 0, &original);
    native_wait(&original, 1);
    const guint id = native_id(&original);
    const IslandMessage *message = poll_notifications(n);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, id);
    island_notifications_dismiss(n, id, FALSE);
    g_assert_null(poll_notifications(n));
    g_assert_cmpstr(expect_history(n, 0, id, TRUE)->app, ==, "Original");

    NativeReply replacement = {0};
    native_notify(client, "Replacement", id, FALSE, 0, &replacement);
    native_wait(&replacement, 1);
    g_assert_cmpuint(native_id(&replacement), ==, id);
    g_assert_false(island_notifications_open(n, id));
    island_notifications_remove(n, id); /* The UI still shows the original row. */

    poll_notifications(n);
    g_assert_cmpuint(island_notifications_count(n), ==, 1);
    const IslandMessage *row = expect_history(n, 0, id, TRUE);
    g_assert_cmpstr(row->app, ==, "Replacement");
    g_assert_true(row->action);
    island_notifications_open(n, id);
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    while (!action.count && g_get_monotonic_time() < end) {
        dispatch();
        if (!action.count)
            g_usleep(1000);
    }
    g_assert_cmpuint(action.count, ==, 1);
    g_assert_cmpuint(action.id, ==, id);
    g_assert_cmpstr(action.key, ==, "default");
    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_free(action.key);
    island_notifications_free(n);
}

static void test_native_burst(GDBusConnection *client)
{
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, FALSE, TRUE, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);

    NativeReply version = {0};
    g_dbus_connection_call(client, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS,
        "GetServerInformation", NULL, G_VARIANT_TYPE("(ssss)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, NULL, native_reply, &version);
    native_wait(&version, 1);
    const char *server_version;
    g_variant_get_child(version.reply, 2, "&s", &server_version);
    g_assert_cmpstr(server_version, ==, "1.0.0");
    g_variant_unref(version.reply);

    NativeReply calls[64] = {0};
    guint ids[G_N_ELEMENTS(calls)];
    for (guint i = 0; i < G_N_ELEMENTS(calls); i++)
        native_notify(client, "Burst", 0, i == 63, -1, &calls[i]);
    native_wait(calls, G_N_ELEMENTS(calls));
    for (guint i = 0; i < G_N_ELEMENTS(ids); i++)
        ids[i] = native_id(&calls[i]);
    const IslandMessage *message = poll_notifications(n);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, ids[0]);
    g_assert_cmpuint(island_notifications_count(n), ==, 32);
    expect_history(n, 0, ids[62], TRUE);
    expect_history(n, 31, ids[31], TRUE);

    /* Hold queued defaults even while the UI is not refreshing. */
    g_usleep(1100 * 1000);
    for (guint i = 0; i < G_N_ELEMENTS(ids); i++) {
        message = poll_notifications(n);
        g_assert_nonnull(message);
        g_assert_cmpuint(message->id, ==, ids[i]);
        if (i == G_N_ELEMENTS(ids) - 1) {
            NativeReply replacement = {0};
            native_notify(client, "Replacement", ids[i], TRUE, 0, &replacement);
            native_wait(&replacement, 1);
            g_assert_cmpuint(native_id(&replacement), ==, ids[i]);
            island_notifications_expire(n, ids[i]); /* Stale UI timer. */
            message = poll_notifications(n);
            g_assert_nonnull(message);
            g_assert_cmpuint(message->id, ==, ids[i]);
            g_assert_cmpstr(message->app, ==, "Replacement");
            g_assert_false(message->default_timeout);
        }
        island_notifications_expire(n, ids[i]);
    }
    g_assert_null(poll_notifications(n));
    g_assert_true(expect_history(n, 0, ids[62], TRUE)->action);
    island_notifications_free(n);
}

static void test_native_short_and_managed(GDBusConnection *client)
{
    IslandNotifications *n = island_notifications_native(NULL, "Blocked", TRUE, 4, TRUE, TRUE, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    NativeReply calls[4] = {0};
    native_notify(client, "Short", 0, FALSE, 10, &calls[0]);
    native_notify(client, "Transient", 0, TRUE, 10, &calls[1]);
    native_notify(client, "Blocked", 0, FALSE, 10, &calls[2]);
    native_notify(client, "Head", 0, FALSE, 0, &calls[3]);
    native_wait(calls, G_N_ELEMENTS(calls));
    const guint short_id = native_id(&calls[0]);
    native_id(&calls[1]);
    native_id(&calls[2]);
    const guint head_id = native_id(&calls[3]);
    g_usleep(50 * 1000); /* Explicit deadlines pass before the first refresh. */
    g_assert_null(island_notifications_poll(n, g_get_monotonic_time())); /* DND check starts. */
    g_assert_cmpuint(island_notifications_count(n), ==, 0);

    NativeReply tail = {0};
    native_notify(client, "Tail", 0, FALSE, 0, &tail);
    native_wait(&tail, 1); /* New arrival after the DND check started. */
    const guint tail_id = native_id(&tail);
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    const IslandMessage *message;
    do {
        message = poll_notifications(n);
        if (!message)
            g_usleep(1000);
    } while (!message && g_get_monotonic_time() < end);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, head_id);
    g_assert_cmpuint(island_notifications_count(n), ==, 2);
    const IslandMessage *short_row = expect_history(n, 1, short_id, TRUE);
    g_assert_false(short_row->action);
    g_assert_null(short_row->title);
    g_assert_null(short_row->body);
    island_notifications_dismiss(n, head_id, FALSE);
    do {
        message = poll_notifications(n);
        if (!message)
            g_usleep(1000);
    } while (!message && g_get_monotonic_time() < end);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, tail_id);
    g_assert_cmpuint(island_notifications_count(n), ==, 3);
    g_assert_true(expect_history(n, 1, head_id, TRUE)->action);
    island_notifications_free(n);
}

static void test_native_managed_dnd_new_arrival(GDBusConnection *client, const char *status_path)
{
    g_test_message("Managed native: DND rejection does not discard a newer arrival");
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 4, TRUE, TRUE, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    g_autoptr(GError) error = NULL;
    g_assert_true(g_file_set_contents(status_path, "on-once\n", -1, &error));
    g_assert_no_error(error);

    NativeReply original = {0};
    native_notify(client, "Suppressed", 0, FALSE, 0, &original);
    native_wait(&original, 1);
    const guint original_id = native_id(&original);
    g_assert_null(poll_notifications(n)); /* Start the check with only A on the server. */
    g_assert_cmpuint(island_notifications_count(n), ==, 0);

    /* The fixture prints "on" before resetting itself to "off". Dispatch without polling,
     * so the first result cannot consume pending arrivals before B reaches the server. */
    const gint64 fixture_end = g_get_monotonic_time() + WAIT_LIMIT;
    gboolean reset = FALSE;
    do {
        dispatch();
        g_autofree char *status = NULL;
        g_assert_true(g_file_get_contents(status_path, &status, NULL, &error));
        g_assert_no_error(error);
        reset = g_str_equal(status, "off\n");
        if (!reset)
            g_usleep(1000);
    } while (!reset && g_get_monotonic_time() < fixture_end);
    g_assert_true(reset);

    NativeReply newer = {0};
    native_notify(client, "Allowed", 0, FALSE, 0, &newer);
    native_wait(&newer, 1);
    const guint newer_id = native_id(&newer);
    g_assert_cmpuint(newer_id, !=, original_id);
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    const IslandMessage *message;
    do {
        message = poll_notifications(n);
        if (!message) {
            g_assert_cmpuint(island_notifications_count(n), ==, 0);
            g_usleep(1000);
        }
    } while (!message && g_get_monotonic_time() < end);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, newer_id);
    g_assert_cmpstr(message->app, ==, "Allowed");
    g_assert_cmpuint(island_notifications_count(n), ==, 1);
    g_assert_cmpstr(expect_history(n, 0, newer_id, TRUE)->app, ==, "Allowed");
    island_notifications_dismiss(n, newer_id, FALSE);
    g_assert_null(poll_notifications(n));
    g_assert_cmpuint(island_notifications_count(n), ==, 1);
    island_notifications_free(n);
}

static const IslandMessage *wait_native_banner(IslandNotifications *n, guint id)
{
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    const IslandMessage *message;
    while (!(message = poll_notifications(n)) && g_get_monotonic_time() < end)
        g_usleep(1000);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, id);
    return message;
}

static void test_hidden_replacement(GDBusConnection *client, const char *status_path)
{
    g_test_message("Native: keep a hidden replacement actionable across two DND checks");
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE, TRUE, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    NativeReply call = {0};
    native_notify(client, "Original", 0, FALSE, -1, &call);
    native_wait(&call, 1);
    const guint id = native_id(&call);
    wait_native_banner(n, id);
    island_notifications_dismiss(n, id, FALSE);
    island_notifications_suppress_banners(n, TRUE);
    g_assert_true(g_file_set_contents(status_path, "slow-off\n", -1, NULL));
    call = (NativeReply){0};
    native_notify(client, "Other", 0, FALSE, -1, &call);
    native_wait(&call, 1);
    native_id(&call);
    g_assert_null(poll_notifications(n));
    call = (NativeReply){0};
    native_notify(client, "Updated", id, FALSE, -1, &call);
    native_wait(&call, 1);
    g_assert_cmpuint(native_id(&call), ==, id);
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    const IslandMessage *row = NULL;
    do {
        g_assert_null(poll_notifications(n));
        row = island_notifications_at(n, 1, NULL, NULL);
        if (row && g_str_equal(row->app, "Updated"))
            break;
        g_usleep(1000);
    } while (g_get_monotonic_time() < end);
    set_dnd(status_path, FALSE);
    g_assert_nonnull(row);
    g_assert_cmpstr(row->app, ==, "Updated");
    g_assert_true(row->action);
    island_notifications_suppress_banners(n, FALSE);
    g_assert_null(poll_notifications(n));
    g_assert_true(island_notifications_open(n, id));
    island_notifications_free(n);
}

static void test_native_suppress_banners(GDBusConnection *client, const char *sound_log)
{
    g_test_message("Managed native: suppression consumes banners and sound, not verified history");
    island_notifications_suppress_banners(NULL, TRUE);
    IslandNotifications *n = island_notifications_native(NULL, "Blocked", FALSE, 1, TRUE, FALSE, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    NativeAction action = {0};
    guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NOTIFICATIONS,
        "ActionInvoked", NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        native_action, &action, NULL);

    NativeReply initial[2] = {0};
    native_notify(client, "Visible", 0, FALSE, -1, &initial[0]);
    native_notify(client, "Pending", 0, FALSE, -1, &initial[1]);
    native_wait(initial, G_N_ELEMENTS(initial));
    const guint visible_id = native_id(&initial[0]);
    const guint pending_id = native_id(&initial[1]);
    wait_native_banner(n, visible_id);
    expect_launches(sound_log, 1);

    island_notifications_suppress_banners(n, TRUE);
    g_assert_null(poll_notifications(n));
    NativeReply hidden[4] = {0};
    native_notify(client, "Hidden", 0, FALSE, -1, &hidden[0]);
    native_notify(client, "Explicit", 0, FALSE, 25, &hidden[1]);
    native_notify(client, "Transient", 0, TRUE, -1, &hidden[2]);
    native_notify(client, "Blocked", 0, FALSE, -1, &hidden[3]);
    native_wait(hidden, G_N_ELEMENTS(hidden));
    const guint hidden_id = native_id(&hidden[0]);
    const guint explicit_id = native_id(&hidden[1]);
    native_id(&hidden[2]);
    native_id(&hidden[3]);

    /* Start the new batch's DND check, but resume before dispatching its reply. */
    g_assert_null(island_notifications_poll(n, g_get_monotonic_time()));
    island_notifications_suppress_banners(n, FALSE);
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    while (island_notifications_count(n) < 4 && g_get_monotonic_time() < end) {
        g_assert_null(poll_notifications(n));
        g_usleep(1000);
    }
    g_assert_cmpuint(island_notifications_count(n), ==, 4);
    g_usleep(1100 * 1000); /* Past the native default and explicit deadlines. */
    g_assert_null(poll_notifications(n));
    expect_launches(sound_log, 1);
    g_assert_false(expect_history(n, 0, explicit_id, TRUE)->action);
    g_assert_true(expect_history(n, 1, hidden_id, TRUE)->action);
    g_assert_true(island_notifications_open(n, hidden_id));
    const gint64 action_end = g_get_monotonic_time() + WAIT_LIMIT;
    while (!action.count && g_get_monotonic_time() < action_end) {
        dispatch();
        if (!action.count)
            g_usleep(1000);
    }
    g_assert_cmpuint(action.count, ==, 1);
    g_assert_cmpuint(action.id, ==, hidden_id);
    g_assert_cmpstr(action.key, ==, "default");

    NativeReply fresh[2] = {0};
    native_notify(client, "Replacement after resume", pending_id, FALSE, -1, &fresh[0]);
    native_notify(client, "New after resume", 0, FALSE, -1, &fresh[1]);
    native_wait(fresh, G_N_ELEMENTS(fresh));
    g_assert_cmpuint(native_id(&fresh[0]), ==, pending_id);
    const guint fresh_id = native_id(&fresh[1]);
    g_assert_cmpstr(wait_native_banner(n, pending_id)->app, ==, "Replacement after resume");
    expect_launches(sound_log, 2);
    island_notifications_dismiss(n, pending_id, FALSE);
    g_assert_cmpstr(wait_native_banner(n, fresh_id)->app, ==, "New after resume");
    island_notifications_dismiss(n, fresh_id, FALSE);
    g_assert_null(poll_notifications(n));
    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_free(action.key);
    island_notifications_free(n);
}

static void test_mirror_suppress_banners(MockNotifications *mock)
{
    g_test_message("Mirror: suppression preserves verified rows and does not replay a boundary snapshot");
    mock->visible_count = 1;
    IslandNotifications *n = island_notifications_new(NULL, "Filtered App", FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    expect_silence(n, mock);
    mock->visible_count = 2;
    expect_message(n, 1);
    island_notifications_suppress_banners(n, TRUE);
    mock->visible_count = 3;
    expect_silence(n, mock);
    g_assert_true(expect_history(n, 0, message_id(2), TRUE)->action);
    mock->visible_count = 7; /* These arrive between the last suppressed poll and resume. */
    island_notifications_suppress_banners(n, FALSE);
    expect_silence(n, mock);
    g_assert_cmpuint(island_notifications_count(n), ==, 5);
    const guint invokes = mock->invoke_calls;
    g_assert_true(island_notifications_open(n, message_id(2)));
    expect_silence(n, mock);
    g_assert_cmpuint(mock->invoke_calls, ==, invokes + 1);
    g_assert_cmpuint(mock->invoked_id, ==, message_id(2));

    mock->replacement = TRUE;
    g_assert_cmpstr(expect_banner(n, 6)->title, ==, "Replacement");
    island_notifications_dismiss(n, message_id(6), FALSE);
    mock->visible_count = 8;
    expect_banner(n, 7);
    island_notifications_dismiss(n, message_id(7), FALSE);
    g_assert_null(poll_notifications(n));
    island_notifications_free(n);
    mock->replacement = FALSE;
}

static void test_notifications(void)
{
    g_autoptr(GError) error = NULL;
    g_autofree char *dir = g_dir_make_tmp("orbit-notifications-XXXXXX", &error);
    g_assert_no_error(error);
    g_assert_nonnull(dir);
    g_assert_true(g_setenv("XDG_DATA_HOME", dir, TRUE));
    g_assert_true(g_setenv("XDG_DATA_DIRS", dir, TRUE));
    g_assert_true(g_setenv("XDG_CONFIG_HOME", dir, TRUE));
    g_assert_true(g_setenv("XDG_CONFIG_DIRS", dir, TRUE));
    g_assert_true(g_setenv("XDG_CURRENT_DESKTOP", "OrbitTest", TRUE));
    g_autofree char *applications = g_build_filename(dir, "applications", NULL);
    g_assert_cmpint(g_mkdir(applications, 0700), ==, 0);
    g_autofree char *launcher = g_build_filename(dir, "synthetic-launch", NULL);
    g_autofree char *launch_log = g_build_filename(dir, "launch-log", NULL);
    g_autofree char *xterm = g_build_filename(dir, "xterm", NULL);
    g_autofree char *xdg_terminal = g_build_filename(dir, "xdg-terminal-exec", NULL);
    g_assert_true(g_setenv("ORBIT_TEST_LAUNCH_LOG", launch_log, TRUE));
    g_assert_true(g_file_set_contents(launch_log, "", 0, &error));
    g_assert_no_error(error);
    g_assert_true(g_file_set_contents(launcher,
        "#!/bin/sh\n[ \"$#\" -eq 0 ] && mark=+ || mark=x\n"
        "printf '%s' \"$mark\" >> \"$ORBIT_TEST_LAUNCH_LOG\"\n", -1, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_chmod(launcher, 0700), ==, 0);
    const char terminal_script[] = "#!/bin/sh\nprintf x >> \"$ORBIT_TEST_LAUNCH_LOG\"\n";
    g_assert_true(g_file_set_contents(xterm, terminal_script, -1, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_chmod(xterm, 0700), ==, 0);
    g_assert_true(g_file_set_contents(xdg_terminal, terminal_script, -1, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_chmod(xdg_terminal, 0700), ==, 0);
    for (guint i = 0; i < G_N_ELEMENTS(desktop_files); i++) {
        g_autofree char *file = g_build_filename(applications, desktop_files[i].id, NULL);
        g_autofree char *contents = g_strdup_printf("[Desktop Entry]\nType=Application\n"
            "Name=Mock App\nExec=%s%s\n%s", launcher, desktop_files[i].args, desktop_files[i].flags);
        g_assert_true(g_file_set_contents(file, contents, -1, &error));
        g_assert_no_error(error);
    }
    g_autofree char *noctalia = g_build_filename(dir, "noctalia", NULL);
    g_autofree char *status_path = g_build_filename(dir, "dnd-status", NULL);
    g_autofree char *sound = g_build_filename(dir, "canberra-gtk-play", NULL);
    g_autofree char *sound_log = g_build_filename(dir, "sound-log", NULL);
    g_assert_true(g_setenv("ORBIT_TEST_SOUND_LOG", sound_log, TRUE));
    g_assert_true(g_file_set_contents(sound_log, "", 0, &error));
    g_assert_no_error(error);
    g_assert_true(g_file_set_contents(sound,
        "#!/bin/sh\nprintf + >> \"$ORBIT_TEST_SOUND_LOG\"\n", -1, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_chmod(sound, 0700), ==, 0);
    const char script[] =
        "#!/bin/sh\n"
        "[ \"$#\" -eq 2 ] && [ \"$1\" = msg ] && [ \"$2\" = notification-dnd-status ] || exit 2\n"
        "IFS= read -r status < \"$ORBIT_TEST_DND_STATUS\" || exit 3\n"
        "if [ \"$status\" = slow-off ]; then sleep 0.65; status=off; fi\n"
        "if [ \"$status\" = on-once ]; then\n"
        "  printf 'on\\n'\n"
        "  printf 'off\\n' > \"$ORBIT_TEST_DND_STATUS\"\n"
        "  exit\n"
        "fi\n"
        "printf '%s\\n' \"$status\"\n";
    g_assert_true(g_file_set_contents(noctalia, script, -1, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_chmod(noctalia, 0700), ==, 0);
    set_dnd(status_path, FALSE);
    g_autofree char *path = g_strconcat(dir, G_SEARCHPATH_SEPARATOR_S, g_getenv("PATH"), NULL);
    g_assert_true(g_setenv("PATH", path, TRUE));
    g_assert_true(g_setenv("ORBIT_TEST_DND_STATUS", status_path, TRUE));

    g_autoptr(GTestDBus) test_bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(test_bus);
    const char *address = g_test_dbus_get_bus_address(test_bus);
    g_assert_cmpstr(g_getenv("DBUS_SESSION_BUS_ADDRESS"), ==, address);
    g_assert_true(g_setenv("DBUS_SYSTEM_BUS_ADDRESS", address, TRUE));
    g_autoptr(GDBusConnection) service = g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(service);
    test_hidden_replacement(service, status_path);
    test_native_history_action(service, launch_log);
    g_assert_true(g_file_set_contents(launch_log, "", 0, &error));
    g_assert_no_error(error);
    test_native_inbox(service);
    test_native_remove_replaced_history(service);
    test_native_managed_dnd_new_arrival(service, status_path);
    test_native_burst(service);
    test_native_short_and_managed(service);
    test_native_suppress_banners(service, sound_log);
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(xml, &error);
    g_assert_no_error(error);
    static const GDBusInterfaceVTable vtable = { .method_call = method_call };
    MockNotifications mock = { .visible_count = 1 };
    guint registration = g_dbus_connection_register_object(service, NOTIFICATIONS_PATH,
        node->interfaces[0], &vtable, &mock, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpuint(registration, !=, 0);
    g_autoptr(GVariant) name_reply = g_dbus_connection_call_sync(service,
        "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "RequestName", g_variant_new("(su)", NOTIFICATIONS, 0u), G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(name_reply);
    guint name_result;
    g_variant_get(name_reply, "(u)", &name_result);
    g_assert_cmpuint(name_result, ==, 1); /* Primary owner. */

    IslandNotifications *notifications = island_notifications_new(NULL, "Filtered App", FALSE);
    g_assert_nonnull(notifications);
    island_notifications_enable_center(notifications);
    expect_silence(notifications, &mock); /* Existing snapshot is not replayed. */
    g_assert_cmpuint(island_notifications_count(notifications), ==, 0);

    mock.visible_count = 2;
    expect_message(notifications, 1);
    expect_history(notifications, 0, message_id(1), TRUE);
    g_assert_cmpuint(island_notifications_unread(notifications), ==, 1);
    island_notifications_dismiss(notifications, messages[1].id, TRUE);
    expect_history(notifications, 0, message_id(1), FALSE);
    g_assert_cmpuint(island_notifications_unread(notifications), ==, 0);
    expect_silence(notifications, &mock);
    g_assert_cmpuint(mock.invoke_calls, ==, 1);
    g_assert_cmpuint(mock.invoked_id, ==, messages[1].id);
    g_assert_cmpstr(mock.invoked_key, ==, "default");

    set_dnd(status_path, TRUE);
    mock.visible_count = 3;
    expect_silence(notifications, &mock);
    g_assert_cmpuint(island_notifications_count(notifications), ==, 1);
    set_dnd(status_path, FALSE);
    expect_silence(notifications, &mock); /* The suppressed item stays in the list. */
    mock.visible_count = 4;
    expect_message(notifications, 3);
    island_notifications_dismiss(notifications, message_id(3), FALSE);
    expect_history(notifications, 0, message_id(3), TRUE); /* Timeout is not a read. */
    island_notifications_read(notifications, message_id(3));
    g_assert_cmpuint(island_notifications_unread(notifications), ==, 0);

    mock.visible_count = 7;
    expect_message(notifications, 5);
    g_assert_cmpuint(island_notifications_count(notifications), ==, 4);
    expect_history(notifications, 0, message_id(6), TRUE);
    expect_history(notifications, 1, message_id(5), TRUE); /* Behind the first banner. */
    island_notifications_read(notifications, message_id(6));
    expect_history(notifications, 0, message_id(6), FALSE);
    mock.replacement = TRUE;
    pump_snapshots(notifications, &mock, FALSE);
    g_assert_cmpuint(island_notifications_count(notifications), ==, 4);
    const IslandMessage *entry = expect_history(notifications, 0, message_id(6), FALSE);
    g_assert_cmpstr(entry->title, ==, "Replacement");
    g_assert_false(entry->action);
    g_assert_cmpuint(mock.invoke_calls, ==, 1);
    island_notifications_open(notifications, message_id(6)); /* No default action. */
    island_notifications_remove(notifications, message_id(5));
    expect_silence(notifications, &mock); /* Neither removed nor opened banners reappear. */
    g_assert_cmpuint(island_notifications_count(notifications), ==, 3);

    mock.visible_count = 4;
    expect_silence(notifications, &mock);
    entry = expect_history(notifications, 0, message_id(6), FALSE);
    g_assert_false(entry->action);
    island_notifications_open(notifications, message_id(6));
    mock.replacement = FALSE;
    mock.visible_count = 7;
    expect_message(notifications, 5);
    entry = expect_history(notifications, 0, message_id(6), TRUE); /* Reused closed ID. */
    g_assert_cmpstr(entry->title, ==, messages[6].summary);
    g_assert_true(entry->action);
    g_assert_cmpuint(mock.invoke_calls, ==, 1);
    island_notifications_open(notifications, message_id(5));
    expect_message(notifications, 6); /* Opening the banner head advances the queue. */
    expect_history(notifications, 1, message_id(5), FALSE);
    g_assert_cmpuint(mock.invoke_calls, ==, 2);
    g_assert_cmpuint(mock.invoked_id, ==, message_id(5));
    g_assert_cmpstr(mock.invoked_key, ==, "default");

    mock.visible_count = 4;
    pump_snapshots(notifications, &mock, FALSE);
    g_assert_null(poll_notifications(notifications));
    g_assert_false(expect_history(notifications, 0, message_id(6), TRUE)->action);
    island_notifications_open(notifications, message_id(6));
    dispatch();
    g_assert_cmpuint(mock.invoke_calls, ==, 2); /* Expired actionable item cannot invoke. */
    expect_history(notifications, 0, message_id(6), FALSE);

    mock.visible_count = 7;
    expect_message(notifications, 5);
    for (guint batch = 0; batch < 5; batch++) {
        guint first = mock.visible_count;
        mock.visible_count += 8;
        expect_banner(notifications, first);
    }
    g_assert_cmpuint(island_notifications_count(notifications), ==, 32);
    g_assert_cmpuint(island_notifications_unread(notifications), ==, 32);
    expect_history(notifications, 0, message_id(mock.visible_count - 1), TRUE);
    expect_history(notifications, 31, message_id(mock.visible_count - 32), TRUE);
    g_assert_null(island_notifications_at(notifications, 32, NULL, NULL));
    island_notifications_remove(notifications, 0);
    g_assert_cmpuint(island_notifications_count(notifications), ==, 0);
    expect_silence(notifications, &mock);
    island_notifications_free(notifications);

    mock.visible_count = 1;
    notifications = island_notifications_new(NULL, NULL, TRUE);
    g_assert_nonnull(notifications);
    island_notifications_enable_center(notifications);
    expect_silence(notifications, &mock);
    mock.visible_count = 2;
    const IslandMessage *banner = expect_banner(notifications, 1);
    entry = expect_history(notifications, 0, message_id(1), TRUE);
    g_assert_cmpstr(entry->app, ==, "Mock App");
    g_assert_cmpstr(entry->icon, ==, "mock-icon");
    g_assert_null(entry->title);
    g_assert_null(entry->body);
    g_assert_null(banner->title);
    g_assert_null(banner->body);
    island_notifications_free(notifications);

    mock.visible_count = 1;
    notifications = island_notifications_new(NULL, NULL, FALSE);
    g_assert_nonnull(notifications);
    expect_silence(notifications, &mock);
    mock.visible_count = 2;
    expect_message(notifications, 1);
    g_assert_cmpuint(island_notifications_count(notifications), ==, 0);
    island_notifications_free(notifications);
    test_mirror_suppress_banners(&mock);
    /* Even a regression selecting a terminal must not reach real executables. */
    g_assert_true(g_setenv("PATH", dir, TRUE));
    test_fallback(&mock, status_path, launch_log);
    dispatch();
    g_free(mock.invoked_key);
    g_assert_true(g_dbus_connection_unregister_object(service, registration));
    g_assert_true(g_dbus_connection_close_sync(service, NULL, &error));
    g_assert_no_error(error);
    g_test_dbus_down(test_bus);
    g_assert_cmpint(g_remove(status_path), ==, 0);
    g_assert_cmpint(g_remove(noctalia), ==, 0);
    g_assert_cmpint(g_remove(sound), ==, 0);
    g_assert_cmpint(g_remove(sound_log), ==, 0);
    for (guint i = 0; i < G_N_ELEMENTS(desktop_files); i++) {
        g_autofree char *file = g_build_filename(applications, desktop_files[i].id, NULL);
        g_assert_cmpint(g_remove(file), ==, 0);
    }
    g_assert_cmpint(g_remove(launch_log), ==, 0);
    g_assert_cmpint(g_remove(launcher), ==, 0);
    g_assert_cmpint(g_remove(xterm), ==, 0);
    g_assert_cmpint(g_remove(xdg_terminal), ==, 0);
    g_assert_cmpint(g_rmdir(applications), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/notifications/private-bus", test_notifications);
    return g_test_run();
}
