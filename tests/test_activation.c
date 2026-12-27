#include "island_notifications.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

#define APP "org.orbit.TestActivation"
#define APP_PATH "/org/orbit/TestActivation"
#define APPLICATION "org.freedesktop.Application"
#define NOTIFICATIONS "org.freedesktop.Notifications"
#define NOTIFY_PATH "/org/freedesktop/Notifications"
#define BUS_NAME "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define RELAY_ACTION "open-item"
#define RELAY_TARGET "synthetic-item-42"
#define TIMEOUT_MS 5000

static const char app_xml[] =
    "<node><interface name='" APPLICATION "'>"
    "<method name='Activate'><arg type='a{sv}' direction='in'/></method>"
    "<method name='ActivateAction'><arg type='s' direction='in'/>"
    "<arg type='av' direction='in'/><arg type='a{sv}' direction='in'/></method>"
    "<method name='Open'><arg type='as' direction='in'/>"
    "<arg type='a{sv}' direction='in'/></method>"
    "<method name='GetCalls'><arg type='u' direction='out'/>"
    "<arg type='u' direction='out'/></method>"
    "<method name='Quit'/>"
    "</interface></node>";

static GVariant *bus_call(GDBusConnection *bus, const char *method, GVariant *args,
                          const GVariantType *type)
{
    g_autoptr(GError) error = NULL;
    GVariant *reply = g_dbus_connection_call_sync(bus, BUS_NAME, BUS_PATH, BUS_NAME, method,
        args, type, G_DBUS_CALL_FLAGS_NONE, TIMEOUT_MS, NULL, &error);
    g_assert_no_error(error);
    return reply;
}

typedef struct {
    guint activates, actions;
    GMainLoop *loop;
} FakeApp;

static void app_call(GDBusConnection *connection, const char *sender,
                     const char *path, const char *interface, const char *method,
                     GVariant *parameters, GDBusMethodInvocation *invocation,
                     gpointer data)
{
    (void)sender;
    (void)path;
    (void)interface;
    FakeApp *app = data;
    if (g_str_equal(method, "GetCalls")) {
        g_dbus_method_invocation_return_value(invocation,
            g_variant_new("(uu)", app->activates, app->actions));
        return;
    }
    if (g_str_equal(method, "Quit")) {
        /* Release the name before replying so the next click must cold-start the app. */
        g_autoptr(GVariant) reply = bus_call(connection, "ReleaseName",
            g_variant_new("(s)", APP), G_VARIANT_TYPE("(u)"));
        guint result;
        g_variant_get(reply, "(u)", &result);
        g_assert_cmpuint(result, ==, 1);
        g_dbus_method_invocation_return_value(invocation, g_variant_new("()"));
        g_main_loop_quit(app->loop);
        return;
    }
    if (g_str_equal(method, "Activate")) {
        g_autoptr(GVariant) platform = g_variant_get_child_value(parameters, 0);
        g_assert_cmpuint(g_variant_n_children(platform), ==, 0);
        app->activates++;
    } else {
        g_assert_cmpstr(method, ==, "ActivateAction"); /* No Open or invented URI. */
        const char *action;
        g_autoptr(GVariant) args = NULL;
        g_variant_get(parameters, "(&s@av@a{sv})", &action, &args, NULL);
        g_assert_cmpstr(action, ==, RELAY_ACTION);
        g_assert_cmpuint(g_variant_n_children(args), ==, 1);
        g_autoptr(GVariant) target = NULL;
        g_variant_get_child(args, 0, "v", &target);
        g_assert_true(g_variant_is_of_type(target, G_VARIANT_TYPE_STRING));
        g_assert_cmpstr(g_variant_get_string(target, NULL), ==, RELAY_TARGET);
        app->actions++;
    }
    g_dbus_method_invocation_return_value(invocation, g_variant_new("()"));
}

static int fake_app(void)
{
    static const GDBusInterfaceVTable vtable = { .method_call = app_call };
    g_autoptr(GError) error = NULL;
    const char *address = g_getenv("DBUS_STARTER_ADDRESS");
    g_assert_nonnull(address);
    g_autoptr(GDBusConnection) bus = g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(app_xml, &error);
    g_assert_no_error(error);
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    FakeApp app = { .loop = loop };
    guint registration = g_dbus_connection_register_object(bus, APP_PATH,
        info->interfaces[0], &vtable, &app, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpuint(registration, >, 0);
    g_autoptr(GVariant) reply = bus_call(bus, "RequestName", g_variant_new("(su)", APP, 4u),
        G_VARIANT_TYPE("(u)"));
    guint result;
    g_variant_get(reply, "(u)", &result);
    g_assert_cmpuint(result, ==, 1);
    g_main_loop_run(loop);
    g_assert_true(g_dbus_connection_flush_sync(bus, NULL, &error));
    g_assert_no_error(error);
    return 0;
}

typedef struct {
    GMainLoop *loop;
    guint id;
} NotifyReply;

static void notified(GObject *object, GAsyncResult *result, gpointer data)
{
    NotifyReply *notify = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(
        G_DBUS_CONNECTION(object), result, &error);
    g_assert_no_error(error);
    g_variant_get(reply, "(u)", &notify->id);
    g_main_loop_quit(notify->loop);
}

static guint notify(GDBusConnection *sender, gboolean default_action)
{
    const char *actions[] = { "default", "Open", NULL };
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    NotifyReply reply = { .loop = loop };
    g_dbus_connection_call(sender, NOTIFICATIONS, NOTIFY_PATH, NOTIFICATIONS, "Notify",
        g_variant_new("(susss@as@a{sv}i)", "Test sender", 0u, "", "Test notification", "Test body",
            g_variant_new_strv(actions, default_action ? 2 : 0),
            g_variant_new_parsed("{'desktop-entry': <'" APP "'>}"), default_action ? -1 : 0),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, TIMEOUT_MS, NULL, notified, &reply);
    g_main_loop_run(loop);
    g_assert_cmpuint(reply.id, >, 0);
    return reply.id;
}

typedef struct {
    guint id, invocations;
} Relay;

static void relay_action(GDBusConnection *sender, const char *origin,
                         const char *path, const char *interface, const char *signal,
                         GVariant *parameters, gpointer data)
{
    (void)origin;
    (void)path;
    (void)interface;
    (void)signal;
    Relay *relay = data;
    guint id;
    const char *key;
    g_variant_get(parameters, "(u&s)", &id, &key);
    g_assert_cmpuint(id, ==, relay->id);
    g_assert_cmpstr(key, ==, "default");
    g_assert_cmpuint(++relay->invocations, ==, 1);

    /* Only the sender knows the mapping from (notification ID, key) to target. */
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(sender, APP, APP_PATH, APPLICATION,
        "ActivateAction", g_variant_new_parsed("(%s, [<%s>], @a{sv} {})",
            RELAY_ACTION, RELAY_TARGET), G_VARIANT_TYPE("()"), G_DBUS_CALL_FLAGS_NONE,
        TIMEOUT_MS, NULL, &error);
    g_assert_no_error(error);
}

static void expect_calls(GDBusConnection *bus, guint activates, guint actions)
{
    const gint64 deadline = g_get_monotonic_time() + TIMEOUT_MS * G_TIME_SPAN_MILLISECOND;
    do {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_autoptr(GError) error = NULL;
        g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus, APP, APP_PATH, APPLICATION,
            "GetCalls", NULL, G_VARIANT_TYPE("(uu)"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
            TIMEOUT_MS, NULL, &error);
        if (reply) {
            guint activate_count, action_count;
            g_variant_get(reply, "(uu)", &activate_count, &action_count);
            g_assert_cmpuint(activate_count, <=, activates);
            g_assert_cmpuint(action_count, <=, actions);
            if (activate_count == activates && action_count == actions)
                return;
        } else if (!g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER) &&
                   !g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)) {
            g_assert_no_error(error);
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);
    g_error("Expected %u Activate and %u ActivateAction calls", activates, actions);
}

static void assert_stopped(GDBusConnection *bus)
{
    g_autoptr(GVariant) reply = bus_call(bus, "NameHasOwner", g_variant_new("(s)", APP),
        G_VARIANT_TYPE("(b)"));
    gboolean running;
    g_variant_get(reply, "(b)", &running);
    g_assert_false(running);
}

static void stop_fake_app(GDBusConnection *bus)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus, APP, APP_PATH, APPLICATION,
        "Quit", NULL, G_VARIANT_TYPE("()"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
        TIMEOUT_MS, NULL, &error);
    g_assert_no_error(error);
    assert_stopped(bus);
}

static void test_routes(const char *address)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) sender = g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    /* Query the fake app through GIO's launch connection to observe queued calls. */
    g_autoptr(GDBusConnection) launcher = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    g_assert_no_error(error);
    IslandNotifications *n = island_notifications_native(NULL, NULL, FALSE, 1, TRUE,
        FALSE, ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(n);
    island_notifications_enable_center(n);
    island_notifications_enable_fallback(n);
    Relay relay = {0};
    guint subscription = g_dbus_connection_signal_subscribe(sender, NOTIFICATIONS,
        NOTIFICATIONS, "ActionInvoked", NOTIFY_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        relay_action, &relay, NULL);

    g_test_message("Actionless click starts the desktop app through Activate");
    guint id = notify(sender, FALSE);
    const IslandMessage *banner = island_notifications_poll(n, g_get_monotonic_time());
    g_assert_nonnull(banner);
    g_assert_cmpuint(banner->id, ==, id);
    g_assert_false(banner->action);
    const guint64 fallback_revision = banner->revision;
    assert_stopped(sender);
    g_assert_false(island_notifications_launch_requested(n, id, fallback_revision));
    island_notifications_dismiss(n, id, TRUE);
    expect_calls(launcher, 1, 0);
    g_assert_true(island_notifications_launch_requested(n, id, fallback_revision));
    g_assert_cmpuint(relay.invocations, ==, 0);
    stop_fake_app(launcher);

    g_test_message("Hidden default action cold-starts the app with only the sender's mapped target");
    relay.id = notify(sender, TRUE);
    banner = island_notifications_poll(n, g_get_monotonic_time());
    g_assert_nonnull(banner);
    g_assert_cmpuint(banner->id, ==, relay.id);
    g_assert_true(banner->action && banner->default_timeout);
    const guint64 relay_revision = banner->revision;
    island_notifications_expire(n, relay.id);
    g_assert_null(island_notifications_poll(n, g_get_monotonic_time()));
    assert_stopped(sender);
    g_assert_true(island_notifications_activate(n, relay.id, relay_revision, -1));
    expect_calls(launcher, 0, 1);
    g_assert_cmpuint(relay.invocations, ==, 1);
    g_assert_false(island_notifications_launch_requested(n, relay.id, relay_revision));

    stop_fake_app(launcher);
    g_dbus_connection_signal_unsubscribe(sender, subscription);
    island_notifications_free(n);
}

static void test_activation(void)
{
    g_autoptr(GError) error = NULL;
    g_autofree char *dir = g_dir_make_tmp("orbit-activation-XXXXXX", &error);
    g_assert_no_error(error);
    g_assert_true(g_setenv("XDG_DATA_HOME", dir, TRUE));
    g_assert_true(g_setenv("XDG_DATA_DIRS", dir, TRUE));
    g_assert_true(g_setenv("XDG_CONFIG_HOME", dir, TRUE));
    g_assert_true(g_setenv("XDG_CONFIG_DIRS", dir, TRUE));
    g_unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    g_autofree char *applications = g_build_filename(dir, "applications", NULL);
    g_assert_cmpint(g_mkdir(applications, 0700), ==, 0);
    g_autofree char *desktop = g_build_filename(applications, APP ".desktop", NULL);
    g_autofree char *service = g_build_filename(dir, APP ".service", NULL);
    g_autofree char *helper = g_build_filename(dir, "orbit-activation-helper", NULL);
    g_autofree char *executable = g_file_read_link("/proc/self/exe", &error);
    g_assert_no_error(error);
    g_autoptr(GFile) link = g_file_new_for_path(helper);
    g_assert_true(g_file_make_symbolic_link(link, executable, NULL, &error));
    g_assert_no_error(error);
    g_autofree char *desktop_entry = g_strdup_printf("[Desktop Entry]\nType=Application\n"
        "Name=Test Activation\nDBusActivatable=true\nExec=%s\n", helper);
    g_assert_true(g_file_set_contents(desktop, desktop_entry, -1, &error));
    g_assert_no_error(error);
    g_autofree char *service_entry = g_strdup_printf("[D-BUS Service]\nName=" APP
        "\nExec=%s --fake-app\n", helper);
    g_assert_true(g_file_set_contents(service, service_entry, -1, &error));
    g_assert_no_error(error);

    g_autoptr(GTestDBus) bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_add_service_dir(bus, dir);
    g_test_dbus_up(bus);
    test_routes(g_test_dbus_get_bus_address(bus));
    g_test_dbus_down(bus);

    g_assert_cmpint(g_remove(service), ==, 0);
    g_assert_cmpint(g_remove(desktop), ==, 0);
    g_assert_cmpint(g_remove(helper), ==, 0);
    g_assert_cmpint(g_rmdir(applications), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
    if (argc == 2 && g_str_equal(argv[1], "--fake-app"))
        return fake_app();
    /* The desktop Exec must exist for GIO validation but must not run directly. */
    if (g_str_has_suffix(argv[0], "/orbit-activation-helper"))
        g_error("The desktop Exec bypassed D-Bus activation");
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/activation/private-bus", test_activation);
    return g_test_run();
}
