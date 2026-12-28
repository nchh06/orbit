#include "orbit_control.h"
#include "island_session.h"
#include <gio/gio.h>

#define INTERFACE "io.github.nchh06.Orbit.Control1"
#define OBJECT_PATH "/io/github/nchh06/Orbit"

static const char *const commands[] = {
    [ORBIT_TOGGLE] = "toggle", [ORBIT_EXPAND] = "expand",
    [ORBIT_COLLAPSE] = "collapse", [ORBIT_STATUS] = "status", [ORBIT_QUIT] = "quit",
    [ORBIT_RELOAD] = "reload"
};

static gboolean parse_command(const char *name, OrbitCommand *out)
{
    for (guint i = 0; i < G_N_ELEMENTS(commands); ++i) {
        if (g_str_equal(commands[i], name)) {
            *out = (OrbitCommand)i;
            return TRUE;
        }
    }
    return FALSE;
}

static char *bus_name(const char *display, GError **error)
{
    g_autofree char *key = island_session_key(g_getenv("XDG_RUNTIME_DIR"), display, error);
    return key ? g_strconcat(INTERFACE ".d", key, NULL) : NULL;
}

int orbit_control_send(int argc, char **argv)
{
    OrbitCommand command;
    if (argc != 2 || !parse_command(argv[1], &command)) {
        g_printerr("Usage: orbit toggle|expand|collapse|status|quit|reload\n");
        return 2;
    }
    g_autoptr(GError) error = NULL;
    g_autofree char *name = bus_name(g_getenv("WAYLAND_DISPLAY"), &error);
    g_autoptr(GDBusConnection) bus = name ? g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error) : NULL;
    g_autoptr(GVariant) reply = bus ? g_dbus_connection_call_sync(bus, name, OBJECT_PATH,
        INTERFACE, "Command", g_variant_new("(s)", argv[1]), G_VARIANT_TYPE("(b)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, &error) : NULL;
    if (!reply) {
        if (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
            g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER))
            g_printerr("Orbit is not running on this display. Start Orbit first.\n");
        else {
            g_dbus_error_strip_remote_error(error);
            g_printerr("Orbit: %s\n", error->message);
        }
        return 1;
    }
    if (command == ORBIT_STATUS) {
        gboolean expanded;
        g_variant_get(reply, "(b)", &expanded);
        g_print("%s\n", expanded ? "expanded" : "collapsed");
    } else if (command == ORBIT_RELOAD) {
        g_print("Orbit configuration reloaded.\n");
    }
    return 0;
}

struct OrbitControl {
    GDBusConnection *bus;
    guint object, owner;
    OrbitDispatch dispatch;
    gpointer data;
};

static void handle_command(GDBusConnection *bus, const char *sender, const char *path,
                           const char *interface, const char *method, GVariant *args,
                           GDBusMethodInvocation *call, gpointer data)
{
    (void)bus; (void)sender; (void)path; (void)interface; (void)method;
    OrbitControl *control = data;
    const char *name;
    OrbitCommand command;
    g_variant_get(args, "(&s)", &name);
    if (!parse_command(name, &command)) {
        g_dbus_method_invocation_return_error_literal(call, G_DBUS_ERROR,
            G_DBUS_ERROR_INVALID_ARGS, "Unknown Orbit command");
        return;
    }
    gboolean expanded = FALSE;
    const char *error = control->dispatch(command, &expanded, control->data);
    if (error)
        g_dbus_method_invocation_return_error_literal(call, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, error);
    else
        g_dbus_method_invocation_return_value(call, g_variant_new("(b)", expanded));
}

static void name_lost(GDBusConnection *bus, const char *name, gpointer data)
{
    (void)bus; (void)name; (void)data;
    g_printerr("Orbit controls unavailable: could not keep the session bus name for this display.\n");
}

OrbitControl *orbit_control_start(const char *display, OrbitDispatch dispatch, gpointer data)
{
    static const GDBusInterfaceVTable vtable = { .method_call = handle_command };
    g_autoptr(GError) error = NULL;
    g_autofree char *name = bus_name(display, &error);
    g_autoptr(GDBusConnection) bus = name ? g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error) : NULL;
    g_autoptr(GDBusNodeInfo) info = bus ? g_dbus_node_info_new_for_xml(
        "<node><interface name='" INTERFACE "'><method name='Command'>"
        "<arg type='s' direction='in'/><arg type='b' direction='out'/>"
        "</method></interface></node>", &error) : NULL;
    g_autofree OrbitControl *control = g_new0(OrbitControl, 1);
    if (info)
        control->object = g_dbus_connection_register_object(bus, OBJECT_PATH, info->interfaces[0],
                                                            &vtable, control, NULL, &error);
    if (!control->object) {
        g_printerr("Orbit controls unavailable: %s\n", error->message);
        return NULL;
    }
    control->dispatch = dispatch;
    control->data = data;
    control->bus = g_steal_pointer(&bus);
    control->owner = g_bus_own_name_on_connection(control->bus, name,
        G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, NULL, name_lost, NULL, NULL);
    return g_steal_pointer(&control);
}

void orbit_control_stop(OrbitControl *control)
{
    if (!control)
        return;
    g_dbus_connection_unregister_object(control->bus, control->object);
    g_bus_unown_name(control->owner);
    /* The last reply can be the quit acknowledgement. */
    g_dbus_connection_flush_sync(control->bus, NULL, NULL);
    g_object_unref(control->bus);
    g_free(control);
}
