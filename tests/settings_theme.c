#include "settings_theme.h"
#include <glib/gstdio.h>

#define PORTAL "org.freedesktop.portal.Desktop"
#define PATH "/org/freedesktop/portal/desktop"
#define INTERFACE "org.freedesktop.portal.Settings"
#define GROUP "org.freedesktop.appearance"

static void read_scheme(GDBusConnection *bus, const char *sender, const char *path,
                        const char *interface, const char *method, GVariant *params,
                        GDBusMethodInvocation *call, gpointer data)
{
    (void)bus; (void)sender; (void)path; (void)interface; (void)data;
    const char *group, *key;
    g_variant_get(params, "(&s&s)", &group, &key);
    g_assert_cmpstr(method, ==, "Read");
    g_assert_cmpstr(group, ==, GROUP);
    g_assert_cmpstr(key, ==, "color-scheme");
    g_dbus_method_invocation_return_value(call,
        g_variant_new("(v)", g_variant_new_variant(g_variant_new_uint32(1))));
}

static void expect(GtkWidget *window, gboolean dark)
{
    gint64 deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (!gtk_widget_has_css_class(window, dark ? "orbit-dark" : "orbit-light")) {
        g_assert_true(g_get_monotonic_time() < deadline);
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_false(gtk_widget_has_css_class(window, dark ? "orbit-light" : "orbit-dark"));
}

static void emit(GDBusConnection *bus, guint scheme)
{
    g_assert_true(g_dbus_connection_emit_signal(bus, NULL, PATH, INTERFACE, "SettingChanged",
        g_variant_new("(ssv)", GROUP, "color-scheme", g_variant_new_uint32(scheme)), NULL));
}

static GtkWidget *make_window(GtkApplication *app, GtkWidget **choices)
{
    GtkWidget *window = gtk_application_window_new(app);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(GTK_WINDOW(window), box);
    settings_theme_init(GTK_WINDOW(window), GTK_BOX(box));
    settings_theme_translate(GTK_WINDOW(window), TRUE);
    GtkWidget *child = gtk_widget_get_first_child(box);
    for (int i = 0; i < 3; i++) {
        child = gtk_widget_get_next_sibling(child);
        choices[i] = child;
    }
    return window;
}

int main(void)
{
    g_assert_cmpstr(g_getenv("WAYLAND_DISPLAY"), ==, "orbit-test");
    g_assert_true(g_str_has_prefix(g_getenv("DBUS_SESSION_BUS_ADDRESS"), "unix:path=/tmp/"));
    g_autofree char *state = g_dir_make_tmp("theme-test-XXXXXX", NULL);
    g_assert_nonnull(state);
    g_setenv("XDG_STATE_HOME", state, TRUE);
    g_autoptr(GtkApplication) app = gtk_application_new("org.nchh06.Orbit.ThemeTest", G_APPLICATION_DEFAULT_FLAGS);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    GDBusConnection *bus = g_application_get_dbus_connection(G_APPLICATION(app));
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
        g_variant_new("(su)", PORTAL, 4u), NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
    guint result;
    g_variant_get(reply, "(u)", &result);
    g_assert_cmpuint(result, ==, 1);
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(
        "<node><interface name='" INTERFACE "'><method name='Read'>"
        "<arg type='s'/><arg type='s'/><arg type='v' direction='out'/>"
        "</method></interface></node>", NULL);
    const GDBusInterfaceVTable table = { .method_call = read_scheme };
    guint object = g_dbus_connection_register_object(bus, PATH, node->interfaces[0], &table, NULL, NULL, NULL);
    g_assert_cmpuint(object, !=, 0);
    GtkWidget *buttons[3];
    GtkWidget *window = make_window(app, buttons);
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(buttons[0])));
    expect(window, TRUE);
    emit(bus, 2);
    expect(window, FALSE);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[2]), TRUE);
    expect(window, TRUE);
    gtk_window_destroy(GTK_WINDOW(window));
    window = make_window(app, buttons);
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(buttons[2])));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[1]), TRUE);
    expect(window, FALSE);
    emit(bus, 1);
    /* Wait for a later reply on the same connection before checking the override. */
    g_autoptr(GVariant) barrier = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetId", NULL,
        NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
    g_assert_nonnull(barrier);
    while (g_main_context_iteration(NULL, FALSE)) {}
    g_assert_true(gtk_widget_has_css_class(window, "orbit-light"));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[0]), TRUE);
    expect(window, TRUE);
    g_autofree char *path = g_build_filename(state, "orbit", "settings-theme", NULL);
    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_cmpint(g_mkdir(path, 0700), ==, 0);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[1]), TRUE);
    expect(window, FALSE);
    g_assert_true(gtk_widget_get_visible(gtk_widget_get_next_sibling(buttons[2])));
    gtk_window_destroy(GTK_WINDOW(window));
    g_dbus_connection_unregister_object(bus, object);
    g_print("ok: Settings theme, private portal, persistence and write failure\n");
    return 0;
}
