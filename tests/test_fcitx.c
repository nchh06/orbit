#include "island_fcitx.h"

#include <gio/gio.h>

#define FCITX "org.fcitx.Fcitx5"
#define CONTROLLER "org.fcitx.Fcitx.Controller1"
#define WATCHER "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define ITEM "org.kde.StatusNotifierItem"
#define ITEM_PATH "/StatusNotifierItem"
#define TRAY_NAME "org.example.FcitxTray"

static const char xml[] =
    "<node>"
    "<interface name='" CONTROLLER "'>"
    "<method name='CurrentInputMethod'><arg type='s' direction='out'/></method>"
    "</interface>"
    "<interface name='" WATCHER "'>"
    "<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
    "</interface>"
    "<interface name='" ITEM "'>"
    "<property name='Id' type='s' access='read'/>"
    "</interface>"
    "</node>";

typedef struct {
    const char *id;
    guint calls;
    gboolean hold;
    GDBusMethodInvocation *held;
} Controller;

typedef struct {
    const char *items[3];
    guint reads;
} Watcher;

typedef struct {
    const char *id;
    guint reads;
} Item;

static void current_im(GDBusConnection *bus, const char *sender, const char *path,
                       const char *iface, const char *method, GVariant *params,
                       GDBusMethodInvocation *invocation, gpointer data)
{
    (void)bus;
    (void)sender;
    (void)path;
    (void)iface;
    (void)params;
    Controller *mock = data;
    g_assert_cmpstr(method, ==, "CurrentInputMethod");
    mock->calls++;
    if (mock->hold) {
        g_assert_null(mock->held);
        mock->held = invocation;
    } else {
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(s)", mock->id));
    }
}

static void answer(Controller *mock, const char *id)
{
    GDBusMethodInvocation *invocation = g_steal_pointer(&mock->held);
    g_assert_nonnull(invocation);
    mock->hold = FALSE;
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(s)", id));
}

static GVariant *get_property(GDBusConnection *bus, const char *sender, const char *path,
                              const char *iface, const char *property, GError **error,
                              gpointer data)
{
    (void)bus;
    (void)sender;
    (void)path;
    (void)error;
    if (g_str_equal(iface, WATCHER)) {
        Watcher *mock = data;
        g_assert_cmpstr(property, ==, "RegisteredStatusNotifierItems");
        mock->reads++;
        return g_variant_new_strv(mock->items, -1);
    }
    Item *mock = data;
    g_assert_cmpstr(iface, ==, ITEM);
    g_assert_cmpstr(property, ==, "Id"); /* No tray metadata or content is read. */
    mock->reads++;
    return g_variant_new_string(mock->id);
}

static GDBusConnection *connect_mock(GTestDBus *test_bus, GDBusNodeInfo *info,
                                     const char *path, const char *iface, gpointer data)
{
    static const GDBusInterfaceVTable vtable = { .method_call = current_im,
                                                 .get_property = get_property };
    g_autoptr(GError) error = NULL;
    GDBusConnection *bus = g_dbus_connection_new_for_address_sync(
        g_test_dbus_get_bus_address(test_bus),
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(bus);
    guint registration = g_dbus_connection_register_object(
        bus, path, g_dbus_node_info_lookup_interface(info, iface), &vtable, data, NULL,
        &error);
    g_assert_no_error(error);
    g_assert_cmpuint(registration, >, 0);
    return bus;
}

static void set_name(GDBusConnection *bus, const char *name, gboolean acquire)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        acquire ? "RequestName" : "ReleaseName",
        acquire ? g_variant_new("(su)", name, 4u) : g_variant_new("(s)", name),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &error);
    g_assert_no_error(error);
    guint result;
    g_variant_get(reply, "(u)", &result);
    g_assert_cmpuint(result, ==, 1);
}

static void emit(GDBusConnection *bus, const char *path, const char *iface,
                 const char *signal, GVariant *args)
{
    g_autoptr(GError) error = NULL;
    g_assert_true(g_dbus_connection_emit_signal(bus, NULL, path, iface, signal,
                                                args, &error));
    g_assert_no_error(error);
}

static void changed(const char *id, gpointer data)
{
    g_ptr_array_add(data, g_strdup(id));
}

static void spin(guint ms, const guint *counter, guint target)
{
    const gint64 deadline = g_get_monotonic_time() + ms * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        if (counter && *counter >= target)
            return;
        g_usleep(1000);
    }
    if (counter)
        g_assert_cmpuint(*counter, >=, target);
}

static void test_private_bus(void)
{
    g_autoptr(GTestDBus) bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(xml, NULL);
    Controller controller = {.id = "keyboard-us"};
    Watcher watcher = {0};
    Item decoy = {.id = "NotFcitx"}, tray = {.id = "Fcitx"};
    g_autoptr(GDBusConnection) ctrl_bus = connect_mock(bus, info, "/controller",
                                                      CONTROLLER, &controller);
    g_autoptr(GDBusConnection) watcher_bus = connect_mock(bus, info, WATCHER_PATH,
                                                         WATCHER, &watcher);
    g_autoptr(GDBusConnection) decoy_bus = connect_mock(bus, info, ITEM_PATH, ITEM,
                                                       &decoy);
    g_autoptr(GDBusConnection) tray_bus = connect_mock(bus, info, ITEM_PATH, ITEM, &tray);
    g_autofree char *decoy_item = g_strconcat(g_dbus_connection_get_unique_name(decoy_bus),
                                              ITEM_PATH, NULL);
    g_autofree char *tray_item = g_strconcat(g_dbus_connection_get_unique_name(tray_bus),
                                             ITEM_PATH, NULL);
    watcher.items[0] = decoy_item;
    watcher.items[1] = tray_item;
    set_name(ctrl_bus, FCITX, TRUE);
    set_name(watcher_bus, WATCHER, TRUE);
    g_autoptr(GPtrArray) ids = g_ptr_array_new_with_free_func(g_free);
    IslandFcitx *tracker = island_fcitx_new(changed, ids);

    /* Initial controller reading is silent. Identity is not inferred from title
     * or from a shared Unix PID (all these connections are in this test process). */
    spin(2000, &tray.reads, 1);
    spin(2000, &controller.calls, 2);
    g_assert_cmpuint(decoy.reads, ==, 1);
    g_assert_cmpuint(ids->len, ==, 0);
    guint calls = controller.calls;
    emit(tray_bus, ITEM_PATH, ITEM, "NewTitle", NULL); /* focus, no IM change */
    spin(300, &controller.calls, calls + 1);
    spin(20, NULL, 0);
    g_assert_cmpuint(ids->len, ==, 0);

    controller.id = "invalid IM with spaces";
    calls = controller.calls;
    emit(tray_bus, ITEM_PATH, ITEM, "NewToolTip", NULL);
    spin(300, &controller.calls, calls + 1);
    spin(20, NULL, 0);
    g_assert_cmpuint(ids->len, ==, 0);

    /* Bursts coalesce into one outstanding call and one follow-up. */
    controller.hold = TRUE;
    controller.id = "unikey";
    calls = controller.calls;
    emit(tray_bus, ITEM_PATH, ITEM, "NewIcon", NULL);
    spin(300, &controller.calls, calls + 1);
    controller.id = "keyboard-us";
    for (int i = 0; i < 12; i++)
        emit(tray_bus, ITEM_PATH, ITEM, "NewToolTip", NULL);
    spin(60, NULL, 0);
    g_assert_cmpuint(controller.calls, ==, calls + 1);
    answer(&controller, "unikey");
    spin(300, &ids->len, 2);
    g_assert_cmpuint(controller.calls, ==, calls + 2);
    g_assert_cmpstr(g_ptr_array_index(ids, 0), ==, "unikey");
    g_assert_cmpstr(g_ptr_array_index(ids, 1), ==, "keyboard-us");

    watcher.items[1] = NULL;
    calls = watcher.reads;
    emit(watcher_bus, WATCHER_PATH, WATCHER, "StatusNotifierItemUnregistered",
         g_variant_new("(s)", tray_item));
    spin(300, &watcher.reads, calls + 1);
    spin(30, NULL, 0);
    controller.id = "unikey";
    spin(1500, &ids->len, 3); /* No tray signal: periodic fallback. */
    g_assert_cmpstr(g_ptr_array_index(ids, 2), ==, "unikey");

    Item new_tray = {.id = "Fcitx"};
    g_autoptr(GDBusConnection) new_tray_bus = connect_mock(bus, info, ITEM_PATH, ITEM,
                                                          &new_tray);
    set_name(new_tray_bus, TRAY_NAME, TRUE);
    watcher.items[1] = TRAY_NAME; /* Watchers can also list name-only entries. */
    emit(watcher_bus, WATCHER_PATH, WATCHER, "StatusNotifierItemRegistered",
         g_variant_new("(s)", TRAY_NAME));
    calls = controller.calls;
    spin(300, &new_tray.reads, 1);
    spin(300, &controller.calls, calls + 1);
    spin(25, NULL, 0);
    calls = controller.calls;
    controller.id = "keyboard-us";
    emit(tray_bus, ITEM_PATH, ITEM, "NewIcon", NULL);
    emit(decoy_bus, ITEM_PATH, ITEM, "NewIcon", NULL);
    spin(900, NULL, 0);
    g_assert_cmpuint(controller.calls, ==, calls); /* no poll or old/decoy signals */
    g_assert_cmpuint(ids->len, ==, 3);
    emit(new_tray_bus, ITEM_PATH, ITEM, "NewIcon", NULL);
    spin(300, &ids->len, 4);
    g_assert_cmpstr(g_ptr_array_index(ids, 3), ==, "keyboard-us");

    controller.hold = TRUE;
    calls = controller.calls;
    emit(new_tray_bus, ITEM_PATH, ITEM, "NewIcon", NULL);
    spin(300, &controller.calls, calls + 1);
    set_name(ctrl_bus, FCITX, FALSE);
    Controller replacement = {.id = "unikey"};
    g_autoptr(GDBusConnection) new_ctrl_bus = connect_mock(bus, info, "/controller",
                                                          CONTROLLER, &replacement);
    set_name(new_ctrl_bus, FCITX, TRUE);
    spin(300, &replacement.calls, 2);
    answer(&controller, "stale-id");
    spin(30, NULL, 0);
    g_assert_cmpuint(ids->len, ==, 4); /* Restart establishes a silent baseline. */
    replacement.id = "keyboard-us";
    emit(new_tray_bus, ITEM_PATH, ITEM, "NewToolTip", NULL);
    spin(300, &ids->len, 5);
    g_assert_cmpstr(g_ptr_array_index(ids, 4), ==, "keyboard-us");

    replacement.hold = TRUE;
    calls = replacement.calls;
    emit(new_tray_bus, ITEM_PATH, ITEM, "NewIcon", NULL);
    spin(300, &replacement.calls, calls + 1);
    island_fcitx_free(tracker);
    answer(&replacement, "unikey");
    emit(new_tray_bus, ITEM_PATH, ITEM, "NewIcon", NULL);
    spin(800, NULL, 0);
    g_assert_cmpuint(ids->len, ==, 5);
    g_assert_cmpuint(replacement.calls, ==, calls + 1);
    g_test_dbus_down(bus);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/fcitx/private-bus", test_private_bus);
    return g_test_run();
}
