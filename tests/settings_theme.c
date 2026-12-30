#include "settings_theme.h"
#include <glib/gstdio.h>

#define PORTAL "org.freedesktop.portal.Desktop"
#define PATH "/org/freedesktop/portal/desktop"
#define INTERFACE "org.freedesktop.portal.Settings"
#define GROUP "org.freedesktop.appearance"

static GDBusMethodInvocation *pending_read;
static gboolean delay_read;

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
    if (delay_read) {
        g_assert_null(pending_read);
        pending_read = call;
        return;
    }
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

static GtkWidget *find_css(GtkWidget *widget, const char *class)
{
    if (gtk_widget_has_css_class(widget, class))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *match = find_css(child, class);
        if (match)
            return match;
    }
    return NULL;
}

static GtkWidget *test_window(GtkApplication *app, GtkWidget **modes, GtkWidget **palettes)
{
    GtkWidget *widget = gtk_application_window_new(app);
    GtkWindow *window = GTK_WINDOW(widget);
    gtk_widget_add_css_class(widget, "orbit-window");
    settings_theme_init(window);
    GtkWidget *page = settings_theme_page(window);
    gtk_window_set_child(window, page);
    gtk_window_set_default_size(window, 360, 600);
    gtk_window_present(window);
    GtkLabel *intro = GTK_LABEL(find_css(page, "orbit-theme-intro"));
    settings_theme_translate(window, TRUE);
    g_assert_nonnull(strstr(gtk_label_get_text(intro), "Thanh Orbit"));
    settings_theme_translate(window, FALSE);
    g_assert_nonnull(strstr(gtk_label_get_text(intro), "Orbit bar"));
    for (GtkWidget *child = find_css(page, "orbit-appearance-mode"); child;
         child = gtk_widget_get_next_sibling(child)) {
        int value = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(child), "orbit-value"));
        modes[value] = child;
    }
    g_assert_true(GTK_IS_DRAWING_AREA(settings_theme_banner(window)));
    GtkWidget *grid = find_css(page, "orbit-palettes");
    for (GtkWidget *tile = gtk_widget_get_first_child(grid); tile;
         tile = gtk_widget_get_next_sibling(tile)) {
        GtkWidget *child = find_css(tile, "orbit-appearance-palette");
        g_assert_true(GTK_IS_CHECK_BUTTON(child));
        g_assert_true(GTK_IS_DRAWING_AREA(find_css(child, "orbit-thumbnail")));
        int value = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(child), "orbit-value"));
        g_assert_cmpuint(value, <, 5);
        palettes[value] = child;
    }
    return widget;
}

static void expect_palette(GtkWidget *window, int index)
{
    const char *classes[] = { "orbit-obsidian", "orbit-midnight", "orbit-graphite", "orbit-aurora", "orbit-nord" };
    for (guint i = 0; i < G_N_ELEMENTS(classes); i++)
        g_assert_cmpint(gtk_widget_has_css_class(window, classes[i]), ==, (int)i == index);
}

static void contents(const char *path, const char *expected)
{
    g_autofree char *value = NULL;
    g_assert_true(g_file_get_contents(path, &value, NULL, NULL));
    g_assert_cmpstr(value, ==, expected);
}

static void barrier(GDBusConnection *bus)
{
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetId", NULL,
        NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
    g_assert_nonnull(reply);
    while (g_main_context_iteration(NULL, FALSE)) {}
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
    GtkWidget *buttons[3] = {0}, *palettes[5] = {0};
    GtkWidget *window = test_window(app, buttons, palettes);
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(buttons[0])));
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(palettes[1])));
    expect_palette(window, 1);
    expect(window, TRUE);
    /* Wrapping labels must stay inside their painted track, not overlap the
     * next section when the overlay measures them at minimum width. */
    GtkWidget *segments = gtk_widget_get_parent(buttons[0]);
    GtkWidget *track = gtk_overlay_get_child(GTK_OVERLAY(gtk_widget_get_parent(segments)));
    g_assert_false(gtk_widget_get_can_target(track));
    gint64 allocation_deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (!gtk_widget_get_height(track)) {
        g_assert_true(g_get_monotonic_time() < allocation_deadline);
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    for (guint i = 0; i < G_N_ELEMENTS(buttons); i++) {
        graphene_rect_t bounds;
        g_assert_true(gtk_widget_compute_bounds(buttons[i], track, &bounds));
        g_assert_cmpfloat(bounds.origin.y, >=, 0);
        g_assert_cmpfloat(bounds.origin.y + bounds.size.height, <=, gtk_widget_get_height(track) + 1);
    }
    emit(bus, 2);
    expect(window, FALSE);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[2]), TRUE);
    expect(window, TRUE);
    g_autofree char *path = g_build_filename(state, "orbit", "settings-theme", NULL);
    g_autofree char *palette_path = g_build_filename(state, "orbit", "settings-palette", NULL);
    g_autofree char *language_path = g_build_filename(state, "orbit", "settings-language", NULL);
    g_assert_cmpint(settings_language_load(), ==, AUTO_LANG);
    g_assert_false(g_file_test(language_path, G_FILE_TEST_EXISTS));
    const char *languages[] = {"system", "vi", "en"};
    for (int i = 0; i < N_LANGUAGES; i++) {
        g_assert_true(settings_language_store(i));
        contents(language_path, languages[i]);
        g_assert_cmpint(settings_language_load(), ==, i);
    }
    g_assert_true(g_file_set_contents(language_path, "invalid", -1, NULL));
    g_assert_cmpint(settings_language_load(), ==, AUTO_LANG);
    contents(language_path, "invalid");
    g_assert_cmpint(g_remove(language_path), ==, 0);
    g_assert_cmpint(g_mkdir(language_path, 0700), ==, 0);
    g_assert_false(settings_language_store(VI_LANG));
    g_assert_cmpint(g_rmdir(language_path), ==, 0);
    const char *palette_values[] = { "obsidian", "midnight", "graphite", "aurora", "nord" };
    for (guint p = 0; p < G_N_ELEMENTS(palette_values); p++) {
        gtk_check_button_set_active(GTK_CHECK_BUTTON(palettes[p]), TRUE);
        expect_palette(window, p);
        g_assert_true(gtk_widget_get_state_flags(palettes[p]) & GTK_STATE_FLAG_CHECKED);
        expect(window, TRUE);
        contents(palette_path, palette_values[p]);
        g_autofree char *image = g_strdup_printf("/tmp/settings/%s.jpg", palette_values[p]);
        g_autoptr(GFile) file = g_file_new_for_path(image);
        g_autoptr(GdkTexture) texture = gdk_texture_new_from_file(file, NULL);
        g_assert_nonnull(texture);
        g_assert_cmpint(gdk_texture_get_width(texture), ==, 2000);
        g_assert_cmpint(gdk_texture_get_height(texture), ==, 400);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[1]), TRUE);
        expect(window, FALSE);
        expect_palette(window, p);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[0]), TRUE);
        expect(window, FALSE);
        emit(bus, 1);
        expect(window, TRUE);
        expect_palette(window, p);
        emit(bus, 2);
        expect(window, FALSE);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[2]), TRUE);
        expect(window, TRUE);
        contents(palette_path, palette_values[p]);
    }
    contents(path, "dark");
    gtk_window_destroy(GTK_WINDOW(window));
    delay_read = TRUE;
    window = test_window(app, buttons, palettes);
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(buttons[2])));
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(palettes[4])));
    expect_palette(window, 4);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[1]), TRUE);
    expect(window, FALSE);
    emit(bus, 1);
    barrier(bus);
    g_assert_true(gtk_widget_has_css_class(window, "orbit-light"));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[0]), TRUE);
    expect(window, TRUE);
    g_assert_nonnull(pending_read);
    g_dbus_method_invocation_return_value(pending_read,
        g_variant_new("(v)", g_variant_new_variant(g_variant_new_uint32(2))));
    pending_read = NULL;
    delay_read = FALSE;
    barrier(bus);
    g_assert_true(gtk_widget_has_css_class(window, "orbit-dark"));

    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_cmpint(g_mkdir(path, 0700), ==, 0);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[1]), TRUE);
    expect(window, FALSE);
    GtkWidget *warning = find_css(window, "orbit-appearance-warning");
    g_assert_true(gtk_widget_get_visible(warning));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(palettes[0]), TRUE);
    expect_palette(window, 0);
    contents(palette_path, "obsidian");
    g_assert_true(gtk_widget_get_visible(warning));

    g_assert_cmpint(g_remove(palette_path), ==, 0);
    g_assert_cmpint(g_mkdir(palette_path, 0700), ==, 0);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(palettes[1]), TRUE);
    g_assert_true(gtk_widget_get_visible(warning));
    expect_palette(window, 1);
    g_assert_cmpint(g_rmdir(path), ==, 0);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(buttons[2]), TRUE);
    contents(path, "dark");
    g_assert_true(gtk_widget_get_visible(warning));
    g_assert_cmpint(g_rmdir(palette_path), ==, 0);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(palettes[3]), TRUE);
    contents(palette_path, "aurora");
    g_assert_false(gtk_widget_get_visible(warning));
    gtk_window_destroy(GTK_WINDOW(window));

    /* An old mode file stays valid; malformed values are ignored without being rewritten. */
    g_assert_true(g_file_set_contents(path, "light", -1, NULL));
    g_assert_true(g_file_set_contents(palette_path, "Aurora", -1, NULL));
    window = test_window(app, buttons, palettes);
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(buttons[1])));
    expect(window, FALSE);
    expect_palette(window, 1);
    contents(palette_path, "Aurora");
    gtk_window_destroy(GTK_WINDOW(window));
    g_assert_true(g_file_set_contents(path, "dark\n", -1, NULL));
    window = test_window(app, buttons, palettes);
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(buttons[0])));
    expect_palette(window, 1);
    contents(path, "dark\n");
    gtk_window_destroy(GTK_WINDOW(window));
    barrier(bus);
    g_dbus_connection_unregister_object(bus, object);
    g_print("ok: Settings appearance, translation, private portal, palette and mode persistence, write failures\n");
    return 0;
}
