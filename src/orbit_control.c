#include "orbit_control.h"
#include "island_session.h"
#include <gio/gio.h>

#define INTERFACE "io.github.nchh06.Orbit.Control1"
#define OBJECT_PATH "/io/github/nchh06/Orbit"
#define RELOAD_WITH_STATUS "ReloadWithStatus"

static const char *const commands[] = {
    [ORBIT_TOGGLE] = "toggle", [ORBIT_EXPAND] = "expand",
    [ORBIT_COLLAPSE] = "collapse", [ORBIT_STATUS] = "status", [ORBIT_QUIT] = "quit",
    [ORBIT_RELOAD] = "reload"
};

static const char *const apply_status[] = {
    [ORBIT_APPLY_CONFIRMED] = "applied", [ORBIT_APPLY_RESTART] = "restart",
    [ORBIT_APPLY_UNCONFIRMED] = "unconfirmed", [ORBIT_APPLY_OVERRIDDEN] = "overridden",
    [ORBIT_APPLY_MISMATCH] = "mismatch", [ORBIT_APPLY_BUSY] = "busy",
    [ORBIT_APPLY_BLOCKED] = "blocked", [ORBIT_APPLY_TIMER] = "timer",
    [ORBIT_APPLY_CAPACITY] = "capacity"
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

static gboolean no_owner(const GError *error)
{
    return g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER);
}

/* Match config_path in config.rs, including its fallback for relative XDG paths.
 * Never open a path supplied by a D-Bus caller. */
static char *config_file(void)
{
    const char *xdg = g_getenv("XDG_CONFIG_HOME");
    if (xdg && g_path_is_absolute(xdg))
        return g_build_filename(xdg, "orbit", "config.toml", NULL);
    const char *home = g_getenv("HOME");
    return home && g_path_is_absolute(home)
        ? g_build_filename(home, ".config", "orbit", "config.toml", NULL) : NULL;
}

gboolean orbit_control_reload_async(GDBusConnection *bus, const char *display,
                                    GAsyncReadyCallback callback, gpointer data)
{
    if (!bus || !display || !*display)
        return FALSE;
    g_autofree char *name = bus_name(display, NULL);
    g_autofree char *file = config_file();
    if (!name || !file || !g_utf8_validate(file, -1, NULL))
        return FALSE;
    /* The old method returns the expanded state, not an apply status. */
    g_dbus_connection_call(bus, name, OBJECT_PATH, INTERFACE, RELOAD_WITH_STATUS,
        g_variant_new("(s)", file), G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, callback, data);
    return TRUE;
}

OrbitApplyResult orbit_control_reload_finish(GDBusConnection *bus, GAsyncResult *result)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(bus, result, &error);
    if (reply) {
        const char *status;
        g_variant_get(reply, "(&s)", &status);
        for (guint i = 0; i < G_N_ELEMENTS(apply_status); ++i)
            if (g_strcmp0(status, apply_status[i]) == 0)
                return (OrbitApplyResult)i;
    }
    if (no_owner(error))
        return ORBIT_APPLY_NOT_RUNNING;
    return ORBIT_APPLY_UNCONFIRMED;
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
        if (no_owner(error))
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
    (void)bus; (void)sender; (void)path; (void)interface;
    OrbitControl *control = data;
    const char *name;
    OrbitCommand command;
    g_variant_get(args, "(&s)", &name);
    const gboolean with_status = g_str_equal(method, RELOAD_WITH_STATUS);
    if (with_status || g_str_equal(method, "ReloadIfCurrent")) {
        g_autofree char *file = config_file();
        if (g_strcmp0(name, file) != 0) {
            if (with_status)
                g_dbus_method_invocation_return_value(call,
                    g_variant_new("(s)", apply_status[ORBIT_APPLY_MISMATCH]));
            else
                g_dbus_method_invocation_return_error_literal(call, G_DBUS_ERROR,
                    G_DBUS_ERROR_FAILED, "Orbit is using a different configuration file.");
            return;
        }
        command = ORBIT_RELOAD;
    } else if (!parse_command(name, &command)) {
        g_dbus_method_invocation_return_error_literal(call, G_DBUS_ERROR,
            G_DBUS_ERROR_INVALID_ARGS, "Unknown Orbit command");
        return;
    }
    gboolean expanded = FALSE;
    OrbitApplyResult apply = ORBIT_APPLY_UNCONFIRMED;
    const char *error = control->dispatch(command, &expanded, with_status ? &apply : NULL,
                                          control->data);
    if (with_status)
        g_dbus_method_invocation_return_value(call, g_variant_new("(s)", apply_status[apply]));
    else if (error)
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
        "</method><method name='ReloadIfCurrent'>"
        "<arg type='s' direction='in'/><arg type='b' direction='out'/>"
        "</method><method name='" RELOAD_WITH_STATUS "'>"
        "<arg name='file' type='s' direction='in'/><arg name='status' type='s' direction='out'/>"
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
