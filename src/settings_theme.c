#define _POSIX_C_SOURCE 200809L
#include "settings_theme.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define PORTAL "org.freedesktop.portal.Desktop"
#define OBJECT "/org/freedesktop/portal/desktop"
#define SETTINGS "org.freedesktop.portal.Settings"
#define APPEARANCE "org.freedesktop.appearance"
#define SCHEME "color-scheme"

enum { SYSTEM, LIGHT, DARK, N_MODES };
static const char *const names[] = { "system", "light", "dark" };

typedef struct {
    GtkWindow *window;
    GtkWidget *title, *choices[N_MODES], *warning;
    GDBusConnection *bus;
    guint subscription;
    int mode;
    guint scheme;
    gboolean received_signal;
} Theme;

static int load_mode(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return SYSTEM;
    struct stat st;
    char value[16] = {0};
    ssize_t n = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? read(fd, value, sizeof value) : -1;
    close(fd);
    for (int i = LIGHT; i < N_MODES; i++)
        if (n == (ssize_t)strlen(names[i]) && !memcmp(names[i], value, (size_t)n))
            return i;
    return SYSTEM;
}

static char *state_path(void)
{
    return g_build_filename(g_get_user_state_dir(), "orbit", "settings-theme", NULL);
}

static gboolean store_mode(int mode)
{
    g_autofree char *path = state_path();
    g_autofree char *dir = g_path_get_dirname(path);
    return !g_file_test(dir, G_FILE_TEST_IS_SYMLINK) &&
           g_mkdir_with_parents(dir, 0700) == 0 &&
           g_file_set_contents_full(path, names[mode], -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
}

static gboolean gtk_dark(GtkSettings *settings)
{
#if GTK_CHECK_VERSION(4, 20, 0)
    GtkInterfaceColorScheme scheme;
    g_object_get(settings, "gtk-interface-color-scheme", &scheme, NULL);
    if (scheme == GTK_INTERFACE_COLOR_SCHEME_DARK || scheme == GTK_INTERFACE_COLOR_SCHEME_LIGHT)
        return scheme == GTK_INTERFACE_COLOR_SCHEME_DARK;
#endif
    gboolean dark;
    g_autofree char *name = NULL;
    g_object_get(settings, "gtk-theme-name", &name, "gtk-application-prefer-dark-theme", &dark, NULL);
    g_autofree char *lower = g_ascii_strdown(name ? name : "", -1);
    return dark || strstr(lower, "dark") != NULL;
}

static void apply(Theme *theme)
{
    GtkWidget *window = GTK_WIDGET(theme->window);
    gboolean dark = theme->mode == DARK;
    if (theme->mode == SYSTEM) {
        dark = theme->scheme == 1 || (theme->scheme != 2 && gtk_dark(gtk_widget_get_settings(window)));
    }
    gtk_widget_remove_css_class(window, dark ? "orbit-light" : "orbit-dark");
    gtk_widget_add_css_class(window, dark ? "orbit-dark" : "orbit-light");
}

static void gtk_changed(GObject *settings, GParamSpec *property, gpointer window)
{
    (void)settings; (void)property;
    Theme *theme = g_object_get_data(G_OBJECT(window), "orbit-theme");
    if (theme->mode == SYSTEM && theme->scheme == 0)
        apply(theme);
}

static void selected(GtkCheckButton *choice, gpointer data)
{
    Theme *theme = data;
    if (!gtk_check_button_get_active(choice))
        return;
    theme->mode = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(choice), "mode"));
    apply(theme);
    gtk_widget_set_visible(theme->warning, !store_mode(theme->mode));
}

static void update_scheme(Theme *theme, GVariant *value)
{
    if (!g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32))
        return;
    guint scheme = g_variant_get_uint32(value);
    theme->scheme = scheme <= 2 ? scheme : 0;
    if (theme->mode == SYSTEM)
        apply(theme);
}

static void changed(GDBusConnection *bus, const char *sender, const char *path,
                    const char *interface, const char *signal, GVariant *params, gpointer data)
{
    (void)bus; (void)sender; (void)path; (void)interface; (void)signal;
    Theme *theme = data;
    if (!g_variant_is_of_type(params, G_VARIANT_TYPE("(ssv)")))
        return;
    const char *group, *key;
    g_autoptr(GVariant) value = NULL;
    g_variant_get(params, "(&s&sv)", &group, &key, &value);
    if (g_str_equal(group, APPEARANCE) && g_str_equal(key, SCHEME)) {
        theme->received_signal = TRUE;
        update_scheme(theme, value);
    }
}

static void initial_scheme(GObject *source, GAsyncResult *result, gpointer data)
{
    GWeakRef *ref = data;
    g_autoptr(GtkWindow) window = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);
    if (!window || !reply)
        return;
    Theme *theme = g_object_get_data(G_OBJECT(window), "orbit-theme");
    if (theme->received_signal)
        return;
    /* Read predates ReadOne and returns a variant inside the result variant. */
    g_autoptr(GVariant) value = NULL;
    g_variant_get(reply, "(v)", &value);
    g_autoptr(GVariant) inner = g_variant_is_of_type(value, G_VARIANT_TYPE_VARIANT)
        ? g_variant_get_variant(value) : NULL;
    update_scheme(theme, inner ? inner : value);
}

static void theme_free(gpointer data)
{
    Theme *theme = data;
    if (theme->subscription)
        g_dbus_connection_signal_unsubscribe(theme->bus, theme->subscription);
    g_clear_object(&theme->bus);
    g_free(theme);
}

void settings_theme_init(GtkWindow *window, GtkBox *menu)
{
    Theme *theme = g_new0(Theme, 1);
    theme->window = window;
    g_object_set_data_full(G_OBJECT(window), "orbit-theme", theme, theme_free);
    g_autofree char *path = state_path();
    g_autofree char *dir = g_path_get_dirname(path);
    theme->mode = g_file_test(dir, G_FILE_TEST_IS_SYMLINK) ? SYSTEM : load_mode(path);
    theme->title = gtk_label_new(NULL);
    gtk_widget_add_css_class(theme->title, "orbit-row-title");
    gtk_box_append(menu, theme->title);
    for (int i = 0; i < N_MODES; i++) {
        GtkWidget *choice = theme->choices[i] = gtk_check_button_new();
        if (i)
            gtk_check_button_set_group(GTK_CHECK_BUTTON(choice), GTK_CHECK_BUTTON(theme->choices[0]));
        gtk_check_button_set_active(GTK_CHECK_BUTTON(choice), i == theme->mode);
        g_object_set_data(G_OBJECT(choice), "mode", GINT_TO_POINTER(i));
        g_signal_connect(choice, "toggled", G_CALLBACK(selected), theme);
        gtk_box_append(menu, choice);
    }
    theme->warning = gtk_label_new(NULL);
    gtk_label_set_wrap(GTK_LABEL(theme->warning), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(theme->warning), 26);
    gtk_widget_set_visible(theme->warning, FALSE);
    gtk_box_append(menu, theme->warning);
    gtk_box_append(menu, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    GtkSettings *settings = gtk_widget_get_settings(GTK_WIDGET(window));
    g_signal_connect_object(settings, "notify::gtk-theme-name", G_CALLBACK(gtk_changed), window, 0);
    g_signal_connect_object(settings, "notify::gtk-application-prefer-dark-theme", G_CALLBACK(gtk_changed), window, 0);
#if GTK_CHECK_VERSION(4, 20, 0)
    g_signal_connect_object(settings, "notify::gtk-interface-color-scheme", G_CALLBACK(gtk_changed), window, 0);
#endif
    apply(theme);
    GApplication *app = G_APPLICATION(gtk_window_get_application(window));
    GDBusConnection *bus = app ? g_application_get_dbus_connection(app) : NULL;
    if (!bus)
        return;
    theme->bus = g_object_ref(bus);
    theme->subscription = g_dbus_connection_signal_subscribe(bus, PORTAL, SETTINGS, "SettingChanged",
        OBJECT, APPEARANCE, G_DBUS_SIGNAL_FLAGS_NONE, changed, theme, NULL);
    GWeakRef *ref = g_new(GWeakRef, 1);
    g_weak_ref_init(ref, window);
    g_dbus_connection_call(bus, PORTAL, OBJECT, SETTINGS, "Read", g_variant_new("(ss)", APPEARANCE, SCHEME),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, initial_scheme, ref);
}

void settings_theme_translate(GtkWindow *window, gboolean vi)
{
    Theme *theme = g_object_get_data(G_OBJECT(window), "orbit-theme");
    static const char *const labels[][N_MODES] = {
        { "System", "Light", "Dark" }, { "Theo hệ thống", "Sáng", "Tối" }
    };
    gtk_label_set_text(GTK_LABEL(theme->title), vi ? "Chủ đề cửa sổ" : "Window theme");
    for (int i = 0; i < N_MODES; i++)
        gtk_check_button_set_label(GTK_CHECK_BUTTON(theme->choices[i]), labels[!!vi][i]);
    gtk_label_set_text(GTK_LABEL(theme->warning), vi ?
        "Không lưu được chủ đề. Lựa chọn chỉ áp dụng cho phiên này." :
        "Could not save the theme. It applies only to this session.");
}
