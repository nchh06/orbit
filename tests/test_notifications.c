#include "island_notifications.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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
    gboolean replacement, body_replacement, no_default, unsupported;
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
        mock->list_calls++;
        if (mock->unsupported) {
            g_dbus_method_invocation_return_error_literal(invocation, G_DBUS_ERROR,
                G_DBUS_ERROR_UNKNOWN_METHOD, "This daemon has no active-list extension");
            return;
        }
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
            g_variant_builder_add(&entry, "{sv}", "body",
                                  g_variant_new_string(i == 1 && mock->body_replacement ?
                                                       "Replacement body" : "Mock body"));
            g_variant_builder_add(&entry, "{sv}", "icon",
                                  g_variant_new_string(mock->desktop ? "org.orbit.Test" : "mock-icon"));
            if (mock->desktop)
                g_variant_builder_add(&entry, "{sv}", "desktop_entry", g_variant_new_string(mock->desktop));
            g_variant_builder_add(&entry, "{sv}", "actions",
                                  g_variant_new_strv((const char *[]) {
                                       replaced || mock->no_default ? "alternate" : "default", "Open" }, 2));
            g_variant_builder_add_value(&list, g_variant_builder_end(&entry));
        }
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

static void expect_invocations(const MockNotifications *mock, guint count)
{
    const gint64 deadline = g_get_monotonic_time() + WAIT_LIMIT;
    while (mock->invoke_calls < count && g_get_monotonic_time() < deadline) {
        dispatch();
        if (mock->invoke_calls < count)
            g_usleep(1000);
    }
    g_assert_cmpuint(mock->invoke_calls, ==, count);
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

static void change_inbox_settings(IslandNotifications *n, gboolean center, gboolean fallback,
                                  gboolean hide, const char *allow, const char *block);

static void test_fallback(MockNotifications *mock, const char *launch_log)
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
    guint cancelled = mock->visible_count++;
    expect_banner(n, cancelled);
    island_notifications_dismiss(n, message_id(cancelled), TRUE);
    g_assert_true(island_notifications_pending(n, message_id(cancelled)));
    change_inbox_settings(n, FALSE, FALSE, FALSE, NULL, NULL);
    g_assert_false(island_notifications_pending(n, message_id(cancelled)));
    expect_silence(n, mock);
    expect_launches(launch_log, 1);
    change_inbox_settings(n, FALSE, TRUE, FALSE, NULL, NULL);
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
    island_notifications_suppress_banners(n, TRUE);
    island_notifications_dismiss(n, message_id(index), TRUE);
    expect_silence(n, mock);
    expect_launches(launch_log, 1);
    island_notifications_free(n);

    mock->visible_count = 1;
    n = island_notifications_new(NULL, NULL, TRUE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    island_notifications_enable_fallback(n);
    expect_silence(n, mock);
    mock->visible_count++;
    expect_banner(n, 1);
    g_assert_false(island_notifications_open(n, message_id(1)));
    g_assert_true(island_notifications_pending(n, message_id(1)));
    expect_launches(launch_log, 2); /* Active center row without an action. */
    g_assert_false(island_notifications_pending(n, message_id(1)));
    mock->no_default = FALSE;
    mock->visible_count++;
    const IslandMessage *banner = expect_banner(n, 2);
    g_assert_true(banner->action);
    g_assert_null(banner->title);
    g_assert_null(banner->body);
    mock->visible_count--;
    pump_snapshots(n, mock, FALSE);
    g_assert_null(poll_notifications(n));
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
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 4, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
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

static gint chromium_timeout(GDBusConnection *client, gboolean expected_persistence)
{
    NativeReply call = {0};
    g_dbus_connection_call(client, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS,
        "GetCapabilities", NULL, G_VARIANT_TYPE("(as)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, native_reply, &call);
    native_wait(&call, 1);
    g_auto(GStrv) caps = NULL;
    g_variant_get(call.reply, "(^as)", &caps);
    g_variant_unref(call.reply);
    const gboolean persistence = g_strv_contains((const char *const *)caps, "persistence");
    g_assert_cmpint(persistence, ==, expected_persistence);
    /* Chromium leaves the timeout up to a daemon that advertises persistence. */
    return persistence ? -1 : 25000;
}

static void dispatch_until(gint64 deadline)
{
    for (;;) {
        dispatch();
        const gint64 remaining = deadline - g_get_monotonic_time();
        if (remaining <= 0)
            return;
        g_usleep(MIN(remaining, 20 * G_TIME_SPAN_MILLISECOND));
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
    const char *view;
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
    if (action->view && g_str_equal(action->key, "default"))
        g_assert_true(g_file_set_contents(action->view, "B", 1, NULL));
}

static guint native_notify_actions(GDBusConnection *client, const char *app, guint replaces,
                                   const char *const *actions, gboolean desktop,
                                   gboolean transient, gint timeout)
{
    NativeReply call = {0};
    g_dbus_connection_call(client, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS, "Notify",
        g_variant_new("(susss@as@a{sv}i)", app, replaces, "", "Title", "Body",
            g_variant_new_strv(actions, actions ? -1 : 0),
            g_variant_new_parsed(desktop ?
                "{'transient': <%b>, 'desktop-entry': <'org.orbit.Test'>}" :
                "{'transient': <%b>}", transient), timeout),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, native_reply, &call);
    native_wait(&call, 1);
    return native_id(&call);
}

static guint native_notify_fixture(GDBusConnection *client, gboolean action,
                                   gboolean transient, gint timeout)
{
    return native_notify_actions(client, "Mock App", 0,
        action ? (const char *[]){"default", "Open", NULL} : NULL, TRUE, transient, timeout);
}

static void expect_native_action(const NativeAction *action, guint count, guint id, const char *key)
{
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    while (action->count < count && g_get_monotonic_time() < end) {
        dispatch();
        if (action->count < count)
            g_usleep(1000);
    }
    g_assert_cmpuint(action->count, ==, count);
    g_assert_cmpuint(action->id, ==, id);
    g_assert_cmpstr(action->key, ==, key);
}

static void test_native_history_action(GDBusConnection *client, const char *launch_log)
{
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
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

    g_test_message("Native history: an actionless default-timeout row survives banner auto-hide");
    const guint actionless_default = native_notify_fixture(client, FALSE, FALSE, -1);
    const IslandMessage *message = poll_notifications(n);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, actionless_default);
    g_assert_true(message->default_timeout);
    g_assert_false(message->action);
    island_notifications_expire(n, actionless_default);
    g_assert_null(poll_notifications(n));

    g_test_message("Native history: auto-hiding a default-timeout banner preserves its action");
    const guint retained = native_notify_fixture(client, TRUE, FALSE, -1);
    message = poll_notifications(n);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, retained);
    g_assert_true(message->action && message->default_timeout && !message->transient);
    island_notifications_expire(n, retained);
    g_assert_null(poll_notifications(n));
    g_usleep(1100 * 1000); /* Exceed the original deadline even from banner expiry. */
    g_assert_null(poll_notifications(n));
    g_assert_true(expect_history(n, 0, retained, TRUE)->action);
    const IslandMessage *actionless_row = expect_history(n, 1, actionless_default, TRUE);
    g_assert_false(actionless_row->action);
    g_assert_cmpstr(actionless_row->title, ==, "Title");
    g_assert_cmpstr(actionless_row->body, ==, "Body");
    /* A cached history row alone isn't persistence: the sender must still
     * be able to withdraw this exact ID after the banner deadline. */
    NativeReply withdraw = {0};
    g_dbus_connection_call(client, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS,
        "CloseNotification", g_variant_new("(u)", actionless_default), G_VARIANT_TYPE("()"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, native_reply, &withdraw);
    native_wait(&withdraw, 1);
    g_variant_unref(withdraw.reply);
    g_assert_cmpuint(action.count, ==, 0);
    g_assert_true(island_notifications_open(n, retained));
    expect_native_action(&action, 1, retained, "default");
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
    g_assert_cmpuint(island_notifications_count(n), ==, 5);
    island_notifications_open(n, transient);
    dispatch();
    g_assert_cmpuint(action.count, ==, 1);
    expect_launches(launch_log, 1);

    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_free(action.key);
    island_notifications_free(n);
}

static void test_default_navigation(IslandNotifications *n, GDBusConnection *client,
                                    const char *dir, const char *focus_log,
                                    const char *launch_log)
{
    g_test_message("Native persistence: a Chromium-like sender moves from A to B on default");
    const gint timeout = chromium_timeout(client, TRUE);
    g_autofree char *view = g_build_filename(dir, "sender-view", NULL);
    g_autofree char *queries = g_build_filename(dir, "focus-queries", NULL);
    g_assert_true(g_file_set_contents(queries, "", 0, NULL));
    g_setenv("ORBIT_TEST_SENDER_VIEW", view, TRUE);
    g_setenv("ORBIT_TEST_FOCUS_QUERIES", queries, TRUE);

    NativeAction action = { .view = view };
    guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NOTIFICATIONS,
        "ActionInvoked", NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        native_action, &action, NULL);
    for (guint history = 0; history < 2; history++) {
        g_test_message("Click the %s", history ? "history body after banner auto-hide" : "banner body");
        g_assert_true(g_file_set_contents(view, "A", 1, NULL));
        const guint id = native_notify_fixture(client, TRUE, FALSE, timeout);
        const IslandMessage *banner = poll_notifications(n);
        g_assert_nonnull(banner);
        g_assert_cmpuint(banner->id, ==, id);
        g_assert_true(banner->default_timeout && banner->action);
        const guint64 revision = banner->revision;
        if (history) {
            /* Use the same expiry callback as the UI after its display interval. */
            dispatch_until(g_get_monotonic_time() + G_TIME_SPAN_SECOND);
            island_notifications_expire(n, id);
            g_assert_null(poll_notifications(n));
            const IslandMessage *row = expect_history(n, 0, id, TRUE);
            g_assert_cmpuint(row->revision, ==, revision);
            g_assert_true(row->action);
        }
        g_autofree char *contents = NULL;
        g_assert_true(g_file_get_contents(view, &contents, NULL, NULL));
        g_assert_cmpstr(contents, ==, "A");
        g_clear_pointer(&contents, g_free);
        g_assert_cmpuint(action.count, ==, history);
        if (history)
            g_assert_true(island_notifications_activate(n, id, revision, -1));
        else
            island_notifications_dismiss(n, id, TRUE);
        g_assert_false(island_notifications_pending(n, id));
        expect_native_action(&action, history + 1, id, "default");

        /* Let a competing sender lookup and clients query run before any second click
         * could cancel them. The production timeouts are 500 ms and 1 s. */
        dispatch_until(g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND);
        g_assert_cmpuint(action.count, ==, history + 1);
        g_assert_false(island_notifications_pending(n, id));
        g_assert_false(island_notifications_focused(n, id, revision));
        g_assert_false(island_notifications_launch_requested(n, id, revision));
        g_assert_true(g_file_get_contents(queries, &contents, NULL, NULL));
        g_assert_cmpstr(contents, ==, "");
        expect_launches(focus_log, 0);
        expect_launches(launch_log, 0);
        g_clear_pointer(&contents, g_free);
        g_assert_true(g_file_get_contents(view, &contents, NULL, NULL));
        g_assert_cmpstr(contents, ==, "B");
        g_assert_null(poll_notifications(n));
    }

    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_free(action.key);
    g_unsetenv("ORBIT_TEST_SENDER_VIEW");
    g_unsetenv("ORBIT_TEST_FOCUS_QUERIES");
    g_assert_cmpint(g_remove(view), ==, 0);
    g_assert_cmpint(g_remove(queries), ==, 0);
}

static void wait_for_focus_check(IslandNotifications *n, guint id, const char *log, guint count)
{
    g_assert_true(island_notifications_pending(n, id));
    expect_launches(log, count);
    const gint64 end = g_get_monotonic_time() + WAIT_LIMIT;
    while (island_notifications_pending(n, id) && g_get_monotonic_time() < end) {
        dispatch();
        g_usleep(1000);
    }
    g_assert_false(island_notifications_pending(n, id));
}

static void expect_focus(IslandNotifications *n, guint id, const char *log, guint count,
                         gboolean focused)
{
    g_assert_false(island_notifications_open(n, id));
    g_assert_true(island_notifications_pending(n, id));
    g_assert_false(island_notifications_open(n, id)); /* Double click while waiting. */
    wait_for_focus_check(n, id, log, count);
    const IslandMessage *row = island_notifications_at(n, 0, NULL, NULL);
    g_assert_nonnull(row);
    g_assert_cmpuint(row->id, ==, id);
    g_assert_cmpint(island_notifications_focused(n, id, row->revision), ==, focused);
}

static void test_history_focus(GDBusConnection *client, const char *dir, const char *launch_log)
{
    g_autofree char *helper = g_build_filename(dir, "hyprctl", NULL);
    g_autofree char *log = g_build_filename(dir, "focus-log", NULL);
    g_autofree char *binary = g_file_read_link("/proc/self/exe", NULL);
    g_autoptr(GFile) link = g_file_new_for_path(helper);
    g_assert_true(g_file_make_symbolic_link(link, binary, NULL, NULL));
    g_assert_true(g_file_set_contents(log, "", 0, NULL));
    g_setenv("HYPRLAND_INSTANCE_SIGNATURE", "synthetic", TRUE);
    g_setenv("ORBIT_TEST_FOCUS_LOG", log, TRUE);
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE,
        FALSE, ISLAND_NATIVE_FREE_ONLY);
    island_notifications_enable_center(n);
    island_notifications_enable_fallback(n);
    test_default_navigation(n, client, dir, log, launch_log);

    g_test_message("Native center: resolve the bus sender without a desktop hint");
    guint id = native_notify_actions(client, "Unrelated display name", 0, NULL, FALSE, FALSE, 0);
    const IslandMessage *banner = poll_notifications(n);
    g_assert_nonnull(banner);
    g_assert_false(island_notifications_activate(n, id, banner->revision, 0));
    g_assert_false(island_notifications_pending(n, id)); /* A missing secondary never falls back. */
    expect_focus(n, id, log, 1, TRUE);
    g_test_message("Native center: expired action focuses an existing window without replay");
    id = native_notify_fixture(client, TRUE, FALSE, 10);
    g_usleep(50000);
    poll_notifications(n);
    g_assert_false(expect_history(n, 0, id, TRUE)->action);
    expect_focus(n, id, log, 2, TRUE);
    g_test_message("Native center: focus an actionless notification instead of launching twice");
    id = native_notify_fixture(client, FALSE, FALSE, 0);
    poll_notifications(n);
    expect_focus(n, id, log, 3, TRUE);
    expect_launches(launch_log, 0);
    g_assert_false(island_notifications_open(n, id));
    g_assert_true(island_notifications_pending(n, id));
    island_notifications_remove(n, id);
    g_assert_false(island_notifications_pending(n, id));

    g_test_message("Native center: an accepted dispatch is not focus if activewindow differs");
    g_autofree char *probes = g_build_filename(dir, "focus-probes", NULL);
    g_assert_true(g_file_set_contents(probes, "", 0, NULL));
    g_assert_true(g_setenv("ORBIT_TEST_FOCUS_QUERIES", probes, TRUE));
    g_assert_true(g_setenv("ORBIT_TEST_OTHER_ACTIVE_WINDOW", "1", TRUE));
    id = native_notify_fixture(client, FALSE, FALSE, 0);
    g_assert_nonnull(poll_notifications(n));
    expect_focus(n, id, log, 4, FALSE);
    /* Keep pumping past the fallback timeout to catch a retry or app launch. */
    const gint64 end = g_get_monotonic_time() + 1100 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < end) {
        dispatch();
        g_assert_false(island_notifications_pending(n, id));
        g_usleep(1000);
    }
    g_autofree char *probe_log = NULL;
    g_assert_true(g_file_get_contents(probes, &probe_log, NULL, NULL));
    g_assert_cmpstr(probe_log, ==, "?v");
    expect_launches(log, 4);
    expect_launches(launch_log, 0);
    g_unsetenv("ORBIT_TEST_OTHER_ACTIVE_WINDOW");
    g_unsetenv("ORBIT_TEST_FOCUS_QUERIES");
    g_assert_cmpint(g_remove(probes), ==, 0);
    island_notifications_free(n);

    g_test_message("Native center: disabling app fallback still permits a live default");
    n = island_notifications_native(NULL, NULL, FALSE, 4, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n); /* Same policy as --no-app-fallback. */
    NativeAction action = {0};
    guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NOTIFICATIONS,
        "ActionInvoked", NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        native_action, &action, NULL);
    id = native_notify_fixture(client, FALSE, FALSE, 0);
    g_assert_nonnull(poll_notifications(n));
    g_assert_false(island_notifications_open(n, id));
    g_assert_false(island_notifications_pending(n, id));
    id = native_notify_fixture(client, TRUE, FALSE, 0);
    g_assert_nonnull(poll_notifications(n));
    g_assert_true(island_notifications_open(n, id));
    g_assert_false(island_notifications_pending(n, id));
    expect_native_action(&action, 1, id, "default");
    expect_launches(log, 4);
    expect_launches(launch_log, 0);
    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_free(action.key);
    island_notifications_free(n);

    g_test_message("Native banner: app fallback can verify focus with the center disabled");
    n = island_notifications_native(NULL, NULL, FALSE, 4, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_fallback(n);
    g_test_message("Without the center, the sender chooses a 25-second explicit timeout");
    id = native_notify_fixture(client, FALSE, FALSE, chromium_timeout(client, FALSE));
    banner = poll_notifications(n);
    g_assert_nonnull(banner);
    g_assert_cmpuint(banner->id, ==, id);
    g_assert_false(banner->action);
    g_assert_false(banner->default_timeout);
    const guint64 revision = banner->revision;
    g_assert_cmpuint(island_notifications_count(n), ==, 0);
    island_notifications_dismiss(n, id, TRUE);
    wait_for_focus_check(n, id, log, 5);
    g_assert_true(island_notifications_focused(n, id, revision));
    expect_launches(log, 5);
    expect_launches(launch_log, 0);
    g_assert_null(poll_notifications(n));
    g_assert_cmpuint(island_notifications_count(n), ==, 0);
    island_notifications_free(n);

    g_test_message("Native center: no window for a safe actionless entry requests exactly one launch");
    g_assert_true(g_file_set_contents(probes, "", 0, NULL));
    g_assert_true(g_setenv("ORBIT_TEST_FOCUS_QUERIES", probes, TRUE));
    g_assert_true(g_setenv("ORBIT_TEST_NO_CLIENTS", "1", TRUE));
    n = island_notifications_native(NULL, NULL, FALSE, 4, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    island_notifications_enable_fallback(n);
    id = native_notify_fixture(client, FALSE, FALSE, 0);
    g_assert_nonnull(poll_notifications(n));
    const IslandMessage *row = expect_history(n, 0, id, TRUE);
    g_assert_false(row->action);
    const guint64 launch_revision = row->revision;
    g_assert_false(island_notifications_activate(n, id, launch_revision, -1));
    g_assert_true(island_notifications_pending(n, id));
    g_assert_false(island_notifications_launch_requested(n, id, launch_revision));
    g_assert_false(island_notifications_activate(n, id, launch_revision, -1)); /* Double click. */
    wait_for_focus_check(n, id, launch_log, 1);
    g_assert_true(island_notifications_launch_requested(n, id, launch_revision));
    g_assert_false(island_notifications_focused(n, id, launch_revision));
    dispatch_until(g_get_monotonic_time() + 1100 * G_TIME_SPAN_MILLISECOND);
    expect_launches(launch_log, 1);
    expect_launches(log, 5);
    g_clear_pointer(&probe_log, g_free);
    g_assert_true(g_file_get_contents(probes, &probe_log, NULL, NULL));
    g_assert_cmpstr(probe_log, ==, "?");
    island_notifications_free(n);
    g_unsetenv("ORBIT_TEST_NO_CLIENTS");
    g_unsetenv("ORBIT_TEST_FOCUS_QUERIES");
    g_assert_cmpint(g_remove(probes), ==, 0);
    g_assert_true(g_file_set_contents(launch_log, "", 0, NULL));

    g_unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    g_unsetenv("ORBIT_TEST_FOCUS_LOG");
    g_assert_cmpint(g_remove(helper), ==, 0);
    g_assert_cmpint(g_remove(log), ==, 0);
}

static void test_native_remove_replaced_history(GDBusConnection *client)
{
    g_test_message("Native history: removing a stale row leaves its unpolled replacement actionable");
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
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
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);

    NativeReply version = {0};
    g_dbus_connection_call(client, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS,
        "GetServerInformation", NULL, G_VARIANT_TYPE("(ssss)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, NULL, native_reply, &version);
    native_wait(&version, 1);
    const char *server_version;
    g_variant_get_child(version.reply, 2, "&s", &server_version);
    g_assert_cmpstr(server_version, ==, "0.3.0");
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

static void test_native_short_and_private(GDBusConnection *client)
{
    IslandNotifications *n = island_notifications_native(NULL, "Blocked", TRUE, 4, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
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
    const IslandMessage *message = poll_notifications(n);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, head_id);
    g_assert_null(message->title);
    g_assert_null(message->body);
    g_assert_cmpuint(island_notifications_count(n), ==, 2);
    const IslandMessage *short_row = expect_history(n, 1, short_id, TRUE);
    g_assert_false(short_row->action);
    g_assert_null(short_row->title);
    g_assert_null(short_row->body);
    island_notifications_dismiss(n, head_id, FALSE);
    g_assert_null(poll_notifications(n));
    g_assert_true(expect_history(n, 0, head_id, TRUE)->action);
    island_notifications_free(n);
}

static void test_native_initial_hard_pause(GDBusConnection *client)
{
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 4, TRUE, TRUE, ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    NativeReply call = {0};
    native_notify(client, "Paused", 0, FALSE, 0, &call);
    native_wait(&call, 1);
    g_assert_cmpuint(native_id(&call), >, 0);
    g_assert_null(poll_notifications(n));
    island_notifications_suppress_banners(n, TRUE);
    island_notifications_suppress_banners(n, FALSE);
    g_assert_null(poll_notifications(n));
    g_assert_cmpuint(island_notifications_count(n), ==, 0);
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

static void test_native_persistence_300s(void)
{
    if (g_strcmp0(g_getenv("ORBIT_TEST_PERSISTENCE_SECONDS"), "300") != 0) {
        g_test_skip("Set ORBIT_TEST_PERSISTENCE_SECONDS=300 to exercise five minutes of retention");
        return;
    }

    g_autoptr(GTestDBus) bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) client = g_dbus_connection_new_for_address_sync(
        g_test_dbus_get_bus_address(bus), G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(client);
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE, FALSE,
        ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    const gint timeout = chromium_timeout(client, TRUE);

    NativeAction action = {0};
    const guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NOTIFICATIONS,
        "ActionInvoked", NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        native_action, &action, NULL);
    const guint seconds[] = {5, 30, 300};
    NativeReply calls[G_N_ELEMENTS(seconds)] = {0};
    guint ids[G_N_ELEMENTS(seconds)];
    guint64 revisions[G_N_ELEMENTS(seconds)];
    /* Send all three together; each age is relative to that same batch. */
    for (guint i = 0; i < G_N_ELEMENTS(calls); i++)
        native_notify(client, "Synthetic browser", 0, FALSE, timeout, &calls[i]);
    native_wait(calls, G_N_ELEMENTS(calls));
    const gint64 start = g_get_monotonic_time();
    for (guint i = 0; i < G_N_ELEMENTS(ids); i++)
        ids[i] = native_id(&calls[i]);
    for (guint i = 0; i < G_N_ELEMENTS(ids); i++) {
        const IslandMessage *banner = wait_native_banner(n, ids[i]);
        g_assert_true(banner->default_timeout && banner->action);
        revisions[i] = banner->revision;
        dispatch_until(g_get_monotonic_time() + G_TIME_SPAN_SECOND);
        island_notifications_expire(n, ids[i]);
    }
    g_assert_null(poll_notifications(n));
    g_assert_cmpuint(island_notifications_count(n), ==, G_N_ELEMENTS(ids));

    for (guint i = 0; i < G_N_ELEMENTS(ids); i++) {
        g_test_message("Activate the notification at %u seconds", seconds[i]);
        dispatch_until(start + seconds[i] * G_TIME_SPAN_SECOND);
        g_assert_null(poll_notifications(n));
        const guint index = G_N_ELEMENTS(ids) - 1 - i;
        const IslandMessage *row = expect_history(n, index, ids[i], TRUE);
        g_assert_cmpuint(row->revision, ==, revisions[i]);
        g_assert_true(row->action);
        g_assert_cmpuint(action.count, ==, i);
        g_assert_true(island_notifications_activate(n, ids[i], revisions[i], -1));
        g_assert_false(island_notifications_pending(n, ids[i]));
        g_assert_false(island_notifications_activate(n, ids[i], revisions[i], -1));
        expect_native_action(&action, i + 1, ids[i], "default");
        g_assert_null(poll_notifications(n));
        g_assert_false(expect_history(n, index, ids[i], FALSE)->action);
    }
    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_free(action.key);
    island_notifications_free(n);
    g_assert_true(g_dbus_connection_close_sync(client, NULL, &error));
    g_assert_no_error(error);
    g_test_dbus_down(bus);
}

static void test_native_secondary_actions(GDBusConnection *client)
{
    g_test_message("Native secondary actions keep their sender labels and dispatch the selected key");
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE, FALSE,
        ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    NativeAction action = {0};
    guint subscription = g_dbus_connection_signal_subscribe(client, NULL, NOTIFICATIONS,
        "ActionInvoked", NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        native_action, &action, NULL);
    const char *original[] = { "remember", "Nhắc lại", "default", "Open", "reply", "Trả lời", NULL };
    const char *replacement[] = { "archive", "Lưu trữ", "snooze", "Để sau", NULL };
    const char *labels[8] = {0};
    const guint id = native_notify_actions(client, "Original", 0, original, TRUE, FALSE, -1);
    guint64 old = wait_native_banner(n, id)->revision;
    g_assert_cmpuint(island_notifications_actions(n, id, old, labels, G_N_ELEMENTS(labels)), ==, 2);
    g_assert_cmpstr(labels[0], ==, "Nhắc lại");
    g_assert_cmpstr(labels[1], ==, "Trả lời");

    g_assert_cmpuint(native_notify_actions(client, "Replacement", id, replacement, TRUE, FALSE, -1), ==, id);
    g_assert_cmpuint(island_notifications_actions(n, id, old, labels, G_N_ELEMENTS(labels)), ==, 0);
    g_assert_false(island_notifications_activate(n, id, old, 1));
    g_assert_false(island_notifications_activate(n, id, old, -1));
    const guint64 revision = wait_native_banner(n, id)->revision;
    g_assert_cmpuint(revision, !=, old);
    g_assert_cmpuint(island_notifications_actions(n, id, old, labels, G_N_ELEMENTS(labels)), ==, 0);
    g_assert_false(island_notifications_activate(n, id, old, 1));
    g_assert_cmpuint(island_notifications_actions(n, id, revision, labels, G_N_ELEMENTS(labels)), ==, 2);
    g_assert_cmpstr(labels[0], ==, "Lưu trữ");
    g_assert_cmpstr(labels[1], ==, "Để sau");
    g_assert_false(island_notifications_activate(n, id, revision, 8));
    g_assert_false(island_notifications_activate(n, id, revision, 2));
    island_notifications_expire(n, id); /* Hide the default-timeout banner, not its actions. */
    g_usleep(1100 * 1000);
    g_assert_null(poll_notifications(n));
    g_assert_cmpuint(expect_history(n, 0, id, TRUE)->revision, ==, revision);
    g_assert_false(island_notifications_activate(n, id, revision, -1)); /* No implicit first button. */
    g_assert_false(island_notifications_pending(n, id));
    g_assert_cmpuint(island_notifications_actions(n, id, revision, labels, G_N_ELEMENTS(labels)), ==, 2);
    g_assert_cmpstr(labels[1], ==, "Để sau");
    g_assert_true(island_notifications_activate(n, id, revision, 1));
    g_assert_false(island_notifications_pending(n, id));
    g_assert_false(island_notifications_activate(n, id, revision, 1)); /* Consumed non-resident action. */
    expect_native_action(&action, 1, id, "snooze");
    g_assert_null(poll_notifications(n));
    g_assert_cmpuint(island_notifications_actions(n, id, revision, labels, G_N_ELEMENTS(labels)), ==, 0);

    const guint expired = native_notify_actions(client, "Short", 0, replacement, TRUE, FALSE, 10);
    g_usleep(50 * 1000);
    g_assert_null(poll_notifications(n));
    const guint64 expired_revision = expect_history(n, 0, expired, TRUE)->revision;
    g_assert_cmpuint(island_notifications_actions(n, expired, expired_revision, labels,
                                                 G_N_ELEMENTS(labels)), ==, 0);
    g_assert_false(island_notifications_activate(n, expired, expired_revision, 0));
    g_assert_false(island_notifications_pending(n, expired));
    dispatch();
    g_assert_cmpuint(action.count, ==, 1);
    island_notifications_free(n);

    n = island_notifications_native(NULL, NULL, TRUE, 1, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    const guint hidden = native_notify_actions(client, "Private", 0, original, TRUE, FALSE, -1);
    const IslandMessage *banner = wait_native_banner(n, hidden);
    g_assert_null(banner->title);
    g_assert_null(banner->body);
    const guint64 hidden_revision = banner->revision;
    g_assert_cmpuint(island_notifications_actions(n, hidden, hidden_revision, labels,
                                                 G_N_ELEMENTS(labels)), ==, 0);
    g_assert_false(island_notifications_activate(n, hidden, hidden_revision, 0));
    g_assert_true(island_notifications_activate(n, hidden, hidden_revision, -1));
    expect_native_action(&action, 2, hidden, "default");
    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_free(action.key);
    island_notifications_free(n);
}

static void test_hidden_replacement(GDBusConnection *client)
{
    g_test_message("Native: keep a hidden replacement actionable across DND");
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    NativeReply call = {0};
    native_notify(client, "Original", 0, FALSE, -1, &call);
    native_wait(&call, 1);
    const guint id = native_id(&call);
    wait_native_banner(n, id);
    island_notifications_dismiss(n, id, FALSE);
    island_notifications_suppress_banners(n, TRUE);
    call = (NativeReply){0};
    native_notify(client, "Other", 0, FALSE, -1, &call);
    native_wait(&call, 1);
    native_id(&call);
    g_assert_null(poll_notifications(n));
    call = (NativeReply){0};
    native_notify(client, "Updated", id, FALSE, -1, &call);
    native_wait(&call, 1);
    g_assert_cmpuint(native_id(&call), ==, id);
    g_assert_null(poll_notifications(n));
    const IslandMessage *row = expect_history(n, 1, id, TRUE);
    g_assert_cmpstr(row->app, ==, "Updated");
    g_assert_true(row->action);
    island_notifications_suppress_banners(n, FALSE);
    g_assert_null(poll_notifications(n));
    g_assert_true(island_notifications_open(n, id));
    island_notifications_free(n);
}

static void test_native_suppress_banners(GDBusConnection *client, const char *sound_log)
{
    g_test_message("Native: suppression consumes banners and sound, not history");
    island_notifications_suppress_banners(NULL, TRUE);
    IslandNotifications *n = island_notifications_native(NULL, "Blocked", FALSE, 1, FALSE, FALSE, ISLAND_NATIVE_FREE_ONLY);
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

    /* Resume before polling any of the hidden arrivals. */
    island_notifications_suppress_banners(n, FALSE);
    g_assert_null(poll_notifications(n));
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
    g_assert_false(island_notifications_open(n, message_id(2))); /* Still verifying the daemon's snapshot. */
    g_assert_true(island_notifications_pending(n, message_id(2)));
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

static void change_inbox_settings(IslandNotifications *n, gboolean center, gboolean fallback,
                                  gboolean hide, const char *allow, const char *block)
{
    IslandNotificationsSettings *settings = island_notifications_prepare_settings(
        n, center, fallback, hide, allow, block);
    g_assert_nonnull(settings);
    island_notifications_apply_settings(n, settings);
    island_notifications_settings_free(settings);
}

static void test_native_hot_inbox(GDBusConnection *client)
{
    g_test_message("Native hot inbox: redact without replacing held arrivals or replaying blocked notices");
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE, FALSE,
                                                          ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    const char *const buttons[] = {"default", "Open", "secondary", "Private label", NULL};
    const guint old = native_notify_actions(client, "Retained", 0, buttons, TRUE, FALSE, -1);
    const IslandMessage *banner = wait_native_banner(n, old);
    const guint64 revision = banner->revision;
    island_notifications_read(n, old);
    const char *label = NULL;
    g_assert_cmpuint(island_notifications_actions(n, old, revision, &label, 1), ==, 1);
    g_assert_cmpstr(label, ==, "Private label");

    change_inbox_settings(n, FALSE, FALSE, TRUE, "Retained,New", "Blocked");
    banner = island_notifications_peek(n);
    g_assert_nonnull(banner);
    g_assert_cmpuint(banner->id, ==, old);
    g_assert_cmpuint(banner->revision, ==, revision);
    g_assert_null(banner->title);
    g_assert_null(banner->body);
    g_assert_null(island_notifications_at(n, 0, NULL, NULL));
    g_assert_cmpuint(island_notifications_unread(n), ==, 0);
    g_assert_false(island_notifications_activate(n, old, revision, -1));
    island_notifications_dismiss(n, old, FALSE);
    native_notify_actions(client, "Blocked", 0, buttons, FALSE, FALSE, 0);
    native_notify_actions(client, "Absent while center off", 0, buttons, FALSE, FALSE, 0);
    g_assert_null(poll_notifications(n));

    change_inbox_settings(n, TRUE, FALSE, FALSE, NULL, NULL);
    g_assert_null(poll_notifications(n));
    g_assert_cmpuint(island_notifications_count(n), ==, 1);
    const IslandMessage *row = expect_history(n, 0, old, FALSE);
    g_assert_cmpuint(row->revision, ==, revision);
    g_assert_null(row->title);
    g_assert_null(row->body);
    g_assert_cmpuint(island_notifications_actions(n, old, revision, &label, 1), ==, 0);
    g_usleep(1100 * 1000); /* The retained default action is still held across the reload. */
    g_assert_true(island_notifications_activate(n, old, revision, -1));
    const guint fresh = native_notify_actions(client, "New", 0, buttons, FALSE, FALSE, -1);
    g_assert_cmpstr(wait_native_banner(n, fresh)->title, ==, "Title");
    g_assert_cmpuint(island_notifications_count(n), ==, 2);
    island_notifications_free(n);
}

static void test_mirror_hot_inbox(MockNotifications *mock)
{
    g_test_message("Mirror hot inbox: abandon old fetches and never redisplay redacted active IDs");
    mock->visible_count = 1;
    IslandNotifications *n = island_notifications_new(NULL, "Filtered App", FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    expect_silence(n, mock);
    mock->visible_count = 2;
    expect_message(n, 1);

    /* Request another snapshot without dispatching its reply before reload. */
    island_notifications_poll(n, g_get_monotonic_time() + G_TIME_SPAN_SECOND);
    change_inbox_settings(n, FALSE, TRUE, TRUE, NULL, "Filtered App");
    g_assert_cmpuint(island_notifications_count(n), ==, 0);
    const IslandMessage *banner = island_notifications_peek(n);
    g_assert_nonnull(banner);
    g_assert_null(banner->title);
    pump_snapshots(n, mock, FALSE);
    g_assert_null(expect_banner(n, 1)->body);

    mock->visible_count = 5;
    change_inbox_settings(n, TRUE, FALSE, FALSE, NULL, NULL);
    pump_snapshots(n, mock, FALSE);
    g_assert_null(expect_banner(n, 1)->title);
    const IslandMessage *row = expect_history(n, 0, message_id(1), TRUE);
    g_assert_null(row->title);
    g_assert_null(row->body);
    g_assert_cmpuint(island_notifications_count(n), ==, 1);
    island_notifications_dismiss(n, message_id(1), FALSE);
    expect_silence(n, mock);
    mock->visible_count = 6;
    expect_message(n, 5);
    g_assert_cmpuint(island_notifications_count(n), ==, 2);
    island_notifications_free(n);
}

static void test_mirror_hidden_replacement(MockNotifications *mock)
{
    g_test_message("Mirror: a redacted same-ID body replacement must not receive an old click");
    mock->visible_count = 1;
    mock->desktop = "org.orbit.Test";
    IslandNotifications *n = island_notifications_new(NULL, NULL, TRUE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    expect_silence(n, mock);
    mock->visible_count = 2;
    const guint id = message_id(1);
    const IslandMessage *banner = expect_banner(n, 1);
    g_assert_null(banner->body);
    const IslandMessage *row = expect_history(n, 0, id, TRUE);
    g_assert_true(row->action);
    g_assert_null(row->body);
    const guint64 old = row->revision;
    const guint invokes = mock->invoke_calls;

    /* Do not poll or dispatch after the replacement: verify against a fresh
     * dictionary, not against an already-redacted snapshot that looks equal. */
    mock->body_replacement = TRUE;
    g_assert_false(island_notifications_activate(n, id, old, -1));
    g_assert_true(island_notifications_pending(n, id));
    pump_snapshots(n, mock, FALSE);
    g_assert_false(island_notifications_pending(n, id));
    g_assert_cmpuint(mock->invoke_calls, ==, invokes);

    row = expect_history(n, 0, id, FALSE);
    g_assert_cmpuint(row->revision, >, old);
    g_assert_null(row->title);
    g_assert_null(row->body);
    g_assert_true(row->action);
    const guint64 current = row->revision;
    g_assert_false(island_notifications_activate(n, id, old, -1));
    g_assert_false(island_notifications_pending(n, id));
    g_assert_false(island_notifications_activate(n, id, current, -1));
    g_assert_true(island_notifications_pending(n, id));
    expect_invocations(mock, invokes + 1);
    g_assert_cmpuint(mock->invoked_id, ==, id);
    g_assert_cmpstr(mock->invoked_key, ==, "default");
    island_notifications_free(n);
    mock->body_replacement = FALSE;
    mock->desktop = NULL;
}

static void request_name(GDBusConnection *connection)
{
    g_autoptr(GError) error = NULL;
    /* Deliberately allow replacement; Orbit must not request it. */
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(connection,
        "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "RequestName", g_variant_new("(su)", NOTIFICATIONS, 1u), G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(reply);
    guint result;
    g_variant_get(reply, "(u)", &result);
    g_assert_cmpuint(result, ==, 1);
}

static void test_mirror_unsupported(const char *address, GDBusConnection *supported,
                                    GDBusInterfaceInfo *interface, MockNotifications *mock)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) standard = g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    static const GDBusInterfaceVTable vtable = { .method_call = method_call };
    MockNotifications unsupported = { .unsupported = TRUE };
    const guint registration = g_dbus_connection_register_object(standard, NOTIFICATIONS_PATH,
        interface, &vtable, &unsupported, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpuint(registration, !=, 0);
    request_name(standard);

    g_assert_null(island_notifications_native(NULL, NULL, FALSE, 4, TRUE, FALSE, ISLAND_NATIVE_FREE_ONLY));
    g_autoptr(GVariant) name = g_dbus_connection_call_sync(supported,
        "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "GetNameOwner", g_variant_new("(s)", NOTIFICATIONS), G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &error);
    g_assert_no_error(error);
    const char *owner;
    g_variant_get(name, "(&s)", &owner);
    g_assert_cmpstr(owner, ==, g_dbus_connection_get_unique_name(standard));
    g_assert_cmpuint(unsupported.list_calls, ==, 0); /* Native never falls back to Mirror. */

    IslandNotifications *n = island_notifications_new(NULL, NULL, FALSE);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    /* Skip over the transient retry interval without spending time wall-clock waiting for it. */
    const gint64 retry = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    for (guint i = 0; i < 100; i++) {
        dispatch();
        g_assert_null(island_notifications_poll(n, retry + i * G_TIME_SPAN_SECOND));
        g_usleep(5000);
    }
    g_assert_cmpuint(unsupported.list_calls, ==, 1);
    g_assert_cmpuint(unsupported.invoke_calls, ==, 0);
    g_assert_cmpuint(island_notifications_count(n), ==, 0);

    g_assert_true(g_dbus_connection_unregister_object(standard, registration));
    g_assert_true(g_dbus_connection_close_sync(standard, NULL, &error));
    g_assert_no_error(error);
    request_name(supported);
    expect_silence(n, mock); /* The successor gets a fresh, non-replayed baseline. */
    mock->visible_count = 2;
    expect_message(n, 1);
    island_notifications_free(n);
    mock->visible_count = 1;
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
    g_autofree char *sound = g_build_filename(dir, "canberra-gtk-play", NULL);
    g_autofree char *sound_log = g_build_filename(dir, "sound-log", NULL);
    g_autofree char *executable = g_file_read_link("/proc/self/exe", &error);
    g_assert_no_error(error);
    g_assert_nonnull(executable);
    /* Re-enter this binary as a recorder; no shell, desktop, or audio helper runs. */
    const char *helpers[] = { launcher, sound, xterm, xdg_terminal };
    for (guint i = 0; i < G_N_ELEMENTS(helpers); i++) {
        g_autoptr(GFile) link = g_file_new_for_path(helpers[i]);
        g_assert_true(g_file_make_symbolic_link(link, executable, NULL, &error));
        g_assert_no_error(error);
    }
    g_assert_true(g_setenv("ORBIT_TEST_LAUNCH_LOG", launch_log, TRUE));
    g_assert_true(g_file_set_contents(launch_log, "", 0, &error));
    g_assert_no_error(error);
    for (guint i = 0; i < G_N_ELEMENTS(desktop_files); i++) {
        g_autofree char *file = g_build_filename(applications, desktop_files[i].id, NULL);
        g_autofree char *contents = g_strdup_printf("[Desktop Entry]\nType=Application\n"
            "Name=Mock App\nExec=%s%s\n%s", launcher, desktop_files[i].args, desktop_files[i].flags);
        g_assert_true(g_file_set_contents(file, contents, -1, &error));
        g_assert_no_error(error);
    }
    g_assert_true(g_setenv("ORBIT_TEST_SOUND_LOG", sound_log, TRUE));
    g_assert_true(g_file_set_contents(sound_log, "", 0, &error));
    g_assert_no_error(error);
    g_autoptr(GTestDBus) test_bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(test_bus);
    const char *address = g_test_dbus_get_bus_address(test_bus);
    g_assert_cmpstr(g_getenv("DBUS_SESSION_BUS_ADDRESS"), ==, address);
    g_assert_true(g_setenv("DBUS_SYSTEM_BUS_ADDRESS", address, TRUE));
    /* After the private bus starts, only our recorders are available on PATH. */
    g_autofree char *path = g_strdup(g_getenv("PATH"));
    g_assert_true(g_setenv("PATH", dir, TRUE));
    g_autoptr(GDBusConnection) service = g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(service);
    test_hidden_replacement(service);
    test_history_focus(service, dir, launch_log);
    test_native_history_action(service, launch_log);
    g_assert_true(g_file_set_contents(launch_log, "", 0, &error));
    g_assert_no_error(error);
    test_native_inbox(service);
    test_native_remove_replaced_history(service);
    test_native_initial_hard_pause(service);
    test_native_burst(service);
    test_native_short_and_private(service);
    test_native_secondary_actions(service);
    test_native_suppress_banners(service, sound_log);
    test_native_hot_inbox(service);
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(xml, &error);
    g_assert_no_error(error);
    static const GDBusInterfaceVTable vtable = { .method_call = method_call };
    MockNotifications mock = { .visible_count = 1 };
    guint registration = g_dbus_connection_register_object(service, NOTIFICATIONS_PATH,
        node->interfaces[0], &vtable, &mock, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpuint(registration, !=, 0);
    test_mirror_unsupported(address, service, node->interfaces[0], &mock);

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

    island_notifications_suppress_banners(notifications, TRUE);
    mock.visible_count = 3;
    expect_silence(notifications, &mock);
    expect_history(notifications, 0, message_id(2), TRUE);
    island_notifications_suppress_banners(notifications, FALSE);
    expect_silence(notifications, &mock); /* The suppressed item stays in the list. */
    island_notifications_remove(notifications, message_id(2));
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
    expect_invocations(&mock, 2);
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
    const char *labels[8];
    g_assert_cmpuint(island_notifications_actions(notifications, entry->id, entry->revision,
                                                 labels, G_N_ELEMENTS(labels)), ==, 0);
    g_assert_false(island_notifications_activate(notifications, entry->id, entry->revision, 0));
    g_assert_cmpuint(mock.invoke_calls, ==, 2);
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
    test_mirror_hot_inbox(&mock);
    test_mirror_hidden_replacement(&mock);
    test_fallback(&mock, launch_log);
    dispatch();
    g_free(mock.invoked_key);
    g_assert_true(g_dbus_connection_unregister_object(service, registration));
    g_assert_true(g_dbus_connection_close_sync(service, NULL, &error));
    g_assert_no_error(error);
    if (path)
        g_assert_true(g_setenv("PATH", path, TRUE));
    else
        g_unsetenv("PATH");
    g_test_dbus_down(test_bus);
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
    g_autofree char *helper = g_path_get_basename(argv[0]);
    if (g_str_equal(helper, "hyprctl")) {
        const gboolean query = argc == 3 && !strcmp(argv[1], "-j");
        const gboolean clients = query && !strcmp(argv[2], "clients");
        const gboolean active = query && !strcmp(argv[2], "activewindow");
        if (clients || active) {
            const char *queries = g_getenv("ORBIT_TEST_FOCUS_QUERIES");
            if (queries) {
                FILE *file = g_fopen(queries, "a");
                if (!file)
                    return 1;
                fputc(clients ? '?' : 'v', file);
                if (fclose(file))
                    return 1;
            }
            if (active) {
                printf("{\"address\":\"%s\"}\n",
                       g_getenv("ORBIT_TEST_OTHER_ACTIVE_WINDOW") ? "0xdef" : "0xabc");
                return 0;
            }
            if (g_getenv("ORBIT_TEST_NO_CLIENTS")) {
                puts("[]");
                return 0;
            }
            printf("[{\"address\":\"0xabc\",\"pid\":%d,\"class\":\"Synthetic\","
                   "\"mapped\":true,\"hidden\":false,\"workspace\":{\"id\":7}}]", (int)getppid());
            return 0;
        }
        FILE *file = g_fopen(g_getenv("ORBIT_TEST_FOCUS_LOG"), "a");
        if (!file)
            return 1;
        const gboolean ok = argc == 3 && !strcmp(argv[1], "dispatch") &&
            !strcmp(argv[2], "hl.dsp.focus({window=\"address:0xabc\"})");
        const char *view = g_getenv("ORBIT_TEST_SENDER_VIEW");
        if (ok && view && !g_file_set_contents(view, "A", 1, NULL)) {
            fclose(file);
            return 1;
        }
        fputc(ok ? '+' : 'x', file);
        return fclose(file) != 0;
    }
    const gboolean sound = g_str_equal(helper, "canberra-gtk-play");
    if (sound || g_str_equal(helper, "synthetic-launch") ||
        g_str_equal(helper, "xterm") || g_str_equal(helper, "xdg-terminal-exec")) {
        const char *log = g_getenv(sound ? "ORBIT_TEST_SOUND_LOG" : "ORBIT_TEST_LAUNCH_LOG");
        if (!log)
            return 1;
        FILE *file = g_fopen(log, "a");
        if (!file)
            return 1;
        const gboolean ok = sound ? argc == 3 && !strcmp(argv[1], "-i") &&
                                    !strcmp(argv[2], "message-new-instant")
                                  : g_str_equal(helper, "synthetic-launch") && argc == 1;
        fputc(ok ? '+' : 'x', file);
        return fclose(file) != 0;
    }
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/notifications/private-bus", test_notifications);
    g_test_add_func("/notifications/persistence-300s", test_native_persistence_300s);
    return g_test_run();
}
