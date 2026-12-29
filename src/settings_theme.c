#define _POSIX_C_SOURCE 200809L
#include "settings_theme.h"
#include "orbit_settings_style.h"

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PORTAL "org.freedesktop.portal.Desktop"
#define OBJECT "/org/freedesktop/portal/desktop"
#define SETTINGS "org.freedesktop.portal.Settings"
#define APPEARANCE "org.freedesktop.appearance"
#define SCHEME "color-scheme"

enum { SYSTEM, LIGHT, DARK, N_MODES };
enum { OBSIDIAN, MIDNIGHT, GRAPHITE, AURORA, NORD, N_PALETTES };
static const char *const modes[] = {"system", "light", "dark"};
static const char *const palettes[] = {"obsidian", "midnight", "graphite", "aurora", "nord"};
static const char *const palette_labels[] = {"Obsidian", "Midnight", "Graphite", "Aurora", "Nord"};

typedef struct {
    const char *canvas, *toolbar, *panel, *input, *line, *text, *muted, *accent, *wash, *on_accent, *error;
} Colors;

static const Colors colors[N_PALETTES][2] = {
    [OBSIDIAN] = {
        { "#f7f7f8", "#fcfcfd", "#ffffff", "#ffffff", "#d7d7d8", "#111114", "#5b5b5d", "#222228", "#e1e1e2", "#ffffff", "#993d29" },
        { "#111113", "#1b1b1c", "#1f1f21", "#1e1e20", "#323234", "#fefefe", "#b2b2b3", "#ededef", "#28282a", "#0e1016", "#ffb3a3" },
    },
    [MIDNIGHT] = {
        { "#f4f7ff", "#fcfdff", "#ffffff", "#ffffff", "#d4d7e0", "#111522", "#5a5d69", "#3458cb", "#e0e6fa", "#ffffff", "#993d29" },
        { "#151926", "#10131c", "#1b202f", "#151926", "#303545", "#f5f6fc", "#b3bbcd", "#a5bcff", "#232b40", "#0e1016", "#ffb3a3" },
    },
    [GRAPHITE] = {
        { "#f8f6fc", "#fdfcff", "#ffffff", "#ffffff", "#d8d6dd", "#171421", "#5f5c67", "#7146b8", "#eae4f5", "#ffffff", "#993d29" },
        { "#18181b", "#212124", "#262629", "#252528", "#38373b", "#f9f7ff", "#b1b0b6", "#a78bfa", "#272432", "#0e1016", "#ffb3a3" },
    },
    [AURORA] = {
        { "#f2faf7", "#fbfefd", "#ffffff", "#ffffff", "#d2dad8", "#0f181a", "#586061", "#007566", "#d9ece8", "#ffffff", "#993d29" },
        { "#101817", "#1a2120", "#1e2625", "#1d2524", "#303837", "#f4fefc", "#abb4b3", "#5eead4", "#182e2b", "#0e1016", "#ffb3a3" },
    },
    [NORD] = {
        { "#ebf1f6", "#f8fbfd", "#ffffff", "#ffffff", "#cdd3d9", "#171e28", "#5b626a", "#2d627c", "#d7e2e9", "#ffffff", "#993d29" },
        { "#242933", "#2d323b", "#31363f", "#30353e", "#42464f", "#f7fbfc", "#b3b8bc", "#88c0d0", "#2e3943", "#0e1016", "#ffb3a3" },
    },
};

typedef struct {
    GtkWindow *window;
    GtkWidget *page, *intro, *mode_heading, *palette_heading, *warning;
    GtkWidget *mode_labels[N_MODES], *mode_choices[N_MODES];
    GtkWidget *palette_choices[N_PALETTES];
    GDBusConnection *bus;
    GCancellable *portal_read;
    GtkCssProvider *css;
    GdkDisplay *display;
    guint subscription, scheme;
    int mode, palette;
    gboolean received_signal, mode_failed, palette_failed;
} Theme;

static int load_choice(const char *file, const char *const *names, int count, int fallback)
{
    g_autofree char *dir = g_build_filename(g_get_user_state_dir(), "orbit", NULL);
    if (g_file_test(dir, G_FILE_TEST_IS_SYMLINK))
        return fallback;
    g_autofree char *path = g_build_filename(dir, file, NULL);
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return fallback;
    struct stat st;
    char value[16] = {0};
    ssize_t n = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? read(fd, value, sizeof value) : -1;
    close(fd);
    for (int i = 0; i < count; i++)
        if (n == (ssize_t)strlen(names[i]) && !memcmp(names[i], value, (size_t)n))
            return i;
    return fallback;
}

static gboolean store_choice(const char *file, const char *value)
{
    g_autofree char *dir = g_build_filename(g_get_user_state_dir(), "orbit", NULL);
    g_autofree char *path = g_build_filename(dir, file, NULL);
    return !g_file_test(dir, G_FILE_TEST_IS_SYMLINK) &&
           g_mkdir_with_parents(dir, 0700) == 0 &&
           !g_file_test(path, G_FILE_TEST_IS_SYMLINK) &&
           g_file_set_contents_full(path, value, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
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

static void style_page(Theme *theme, gboolean dark)
{
    const Colors *c = &colors[theme->palette][dark];
    g_autoptr(GString) css = g_string_new(NULL);
    for (const char *const *rule = css_rules; *rule; rule++)
        g_string_append(css, *rule);
    /* Substitute literal colors, not global GTK named colors or user input. */
    g_string_replace(css, "@orbit_app_canvas", c->canvas, 0);
    g_string_replace(css, "@orbit_app_toolbar", c->toolbar, 0);
    g_string_replace(css, "@orbit_app_panel", c->panel, 0);
    g_string_replace(css, "@orbit_app_input", c->input, 0);
    g_string_replace(css, "@orbit_app_line", c->line, 0);
    g_string_replace(css, "@orbit_app_text", c->text, 0);
    g_string_replace(css, "@orbit_app_muted", c->muted, 0);
    g_string_replace(css, "@orbit_app_accent", c->accent, 0);
    g_string_replace(css, "@orbit_app_wash", c->wash, 0);
    g_string_replace(css, "@orbit_app_on_accent", c->on_accent, 0);
    g_string_replace(css, "@orbit_app_error", c->error, 0);

    if (!theme->css) {
        theme->css = gtk_css_provider_new();
        theme->display = g_object_ref(gtk_widget_get_display(GTK_WIDGET(theme->window)));
        gtk_style_context_add_provider_for_display(theme->display, GTK_STYLE_PROVIDER(theme->css),
                                                   GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
    }
    gtk_css_provider_load_from_string(theme->css, css->str);
}

static void apply(Theme *theme)
{
    GtkWidget *window = GTK_WIDGET(theme->window);
    gboolean dark = theme->mode == DARK;
    if (theme->mode == SYSTEM)
        dark = theme->scheme == 1 || (theme->scheme != 2 && gtk_dark(gtk_widget_get_settings(window)));
    style_page(theme, dark);
    g_auto(GStrv) existing = gtk_widget_get_css_classes(window);
    g_autoptr(GPtrArray) classes = g_ptr_array_new();
    for (char **item = existing; item && *item; item++) {
        gboolean owned = g_str_equal(*item, "orbit-light") || g_str_equal(*item, "orbit-dark");
        for (int i = 0; !owned && i < N_PALETTES; i++)
            owned = g_str_has_prefix(*item, "orbit-") && g_str_equal(*item + 6, palettes[i]);
        if (!owned)
            g_ptr_array_add(classes, *item);
    }
    g_autofree char *palette = g_strconcat("orbit-", palettes[theme->palette], NULL);
    g_ptr_array_add(classes, dark ? "orbit-dark" : "orbit-light");
    g_ptr_array_add(classes, palette);
    g_ptr_array_add(classes, NULL);
    gtk_widget_set_css_classes(window, (const char **)classes->pdata);
}

static void gtk_changed(GObject *settings, GParamSpec *property, gpointer window)
{
    (void)settings; (void)property;
    Theme *theme = g_object_get_data(G_OBJECT(window), "orbit-theme");
    if (theme->mode == SYSTEM && theme->scheme == 0)
        apply(theme);
}

static void show_choice(GtkCheckButton *choice)
{
    GtkWidget *mark = g_object_get_data(G_OBJECT(choice), "orbit-mark");
    gtk_widget_set_opacity(mark, gtk_check_button_get_active(choice) ? 1 : 0);
}

static void selected(GtkCheckButton *choice, gpointer data)
{
    Theme *theme = data;
    show_choice(choice);
    if (!gtk_check_button_get_active(choice))
        return;
    int value = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(choice), "orbit-value"));
    if (gtk_widget_has_css_class(GTK_WIDGET(choice), "orbit-appearance-mode")) {
        theme->mode = value;
        theme->mode_failed = !store_choice("settings-theme", modes[value]);
    } else {
        theme->palette = value;
        theme->palette_failed = !store_choice("settings-palette", palettes[value]);
    }
    apply(theme);
    gtk_widget_set_visible(theme->warning, theme->mode_failed || theme->palette_failed);
#if GTK_CHECK_VERSION(4, 14, 0)
    if (gtk_widget_get_visible(theme->warning))
        gtk_accessible_announce(GTK_ACCESSIBLE(theme->warning),
            gtk_label_get_text(GTK_LABEL(theme->warning)), GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_HIGH);
#endif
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
    if (g_str_equal(group, APPEARANCE) && g_str_equal(key, SCHEME) &&
        g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32)) {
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
    if (theme->portal_read)
        g_cancellable_cancel(theme->portal_read);
    gtk_style_context_remove_provider_for_display(theme->display, GTK_STYLE_PROVIDER(theme->css));
    g_clear_object(&theme->css);
    g_clear_object(&theme->display);
    g_clear_object(&theme->portal_read);
    g_clear_object(&theme->bus);
    g_object_unref(theme->page);
    g_free(theme);
}

static GtkWidget *label(const char *text, const char *style)
{
    GtkWidget *widget = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    gtk_label_set_wrap(GTK_LABEL(widget), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(widget), PANGO_WRAP_WORD_CHAR);
    if (style)
        gtk_widget_add_css_class(widget, style);
    return widget;
}

static void swatches(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    (void)area; (void)width;
    int palette = GPOINTER_TO_INT(data);
    const char *chips[] = { colors[palette][1].canvas, colors[palette][1].accent, colors[palette][0].canvas };
    for (int i = 0; i < 3; i++) {
        GdkRGBA color;
        gdk_rgba_parse(&color, chips[i]);
        gdk_cairo_set_source_rgba(cr, &color);
        const double x = 3 + 15*i, y = (height - 13)/2.0;
        cairo_new_sub_path(cr);
        cairo_arc(cr,x+11,y+2,2,-G_PI_2,0);
        cairo_arc(cr,x+11,y+11,2,0,G_PI_2);
        cairo_arc(cr,x+2,y+11,2,G_PI_2,G_PI);
        cairo_arc(cr,x+2,y+2,2,G_PI,3*G_PI_2);
        cairo_close_path(cr);
        cairo_fill(cr);
    }
}

static void build_choices(Theme *theme, GtkWidget *card, gboolean is_mode)
{
    const char *const icons[] = {"video-display-symbolic", "weather-clear-symbolic", "weather-clear-night-symbolic"};
    const int count = is_mode ? N_MODES : N_PALETTES;
    GtkWidget **choices = is_mode ? theme->mode_choices : theme->palette_choices;
    static const int palette_order[] = {MIDNIGHT, OBSIDIAN, GRAPHITE, AURORA, NORD};
    for (int row = 0; row < count; row++) {
        int i = is_mode ? row : palette_order[row];
        GtkWidget *choice = gtk_check_button_new();
        choices[i] = choice;
        gtk_widget_add_css_class(choice, "orbit-theme-choice");
        gtk_widget_add_css_class(choice, is_mode ? "orbit-appearance-mode" : "orbit-appearance-palette");
        if (row)
            gtk_widget_add_css_class(choice, "orbit-theme-divider");
        if (row)
            gtk_check_button_set_group(GTK_CHECK_BUTTON(choice),
                GTK_CHECK_BUTTON(choices[is_mode ? 0 : palette_order[0]]));
        GtkWidget *face = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 11);
        gtk_widget_set_hexpand(face, TRUE);
        GtkWidget *art;
        if (is_mode) {
            art = gtk_image_new_from_icon_name(icons[i]);
        } else {
            art = gtk_drawing_area_new();
            gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(art), 51);
            gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(art), 20);
            gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(art), swatches, GINT_TO_POINTER(i), NULL);
            gtk_widget_add_css_class(art, "orbit-theme-swatches");
            gtk_widget_set_valign(art, GTK_ALIGN_CENTER);
        }
        gtk_accessible_update_state(GTK_ACCESSIBLE(art), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
        gtk_box_append(GTK_BOX(face), art);
        GtkWidget *name = label(is_mode ? NULL : palette_labels[i], NULL);
        if (is_mode)
            theme->mode_labels[i] = name;
        gtk_widget_set_hexpand(name, TRUE);
        gtk_box_append(GTK_BOX(face), name);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(choice), GTK_ACCESSIBLE_RELATION_LABELLED_BY, name, NULL, -1);
        GtkWidget *mark = gtk_image_new_from_icon_name("object-select-symbolic");
        gtk_widget_add_css_class(mark, "orbit-theme-mark");
        gtk_accessible_update_state(GTK_ACCESSIBLE(mark), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
        gtk_box_append(GTK_BOX(face), mark);
        gtk_check_button_set_child(GTK_CHECK_BUTTON(choice), face);
        g_object_set_data(G_OBJECT(choice), "orbit-value", GINT_TO_POINTER(i));
        g_object_set_data(G_OBJECT(choice), "orbit-mark", mark);
        gtk_box_append(GTK_BOX(card), choice);
    }
    gtk_check_button_set_active(GTK_CHECK_BUTTON(choices[is_mode ? theme->mode : theme->palette]), TRUE);
    for (int i = 0; i < count; i++) {
        show_choice(GTK_CHECK_BUTTON(choices[i]));
        g_signal_connect(choices[i], "toggled", G_CALLBACK(selected), theme);
    }
}

static GtkWidget *group(Theme *theme, gboolean is_mode)
{
    GtkWidget *section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *heading = label(NULL, "orbit-section-title");
    if (is_mode)
        theme->mode_heading = heading;
    else
        theme->palette_heading = heading;
    gtk_box_append(GTK_BOX(section), heading);
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(card, "orbit-card");
    gtk_accessible_update_relation(GTK_ACCESSIBLE(card), GTK_ACCESSIBLE_RELATION_LABELLED_BY, heading, NULL, -1);
    gtk_box_append(GTK_BOX(section), card);
    build_choices(theme, card, is_mode);
    return section;
}

void settings_theme_init(GtkWindow *window)
{
    Theme *theme = g_new0(Theme, 1);
    theme->window = window;
    g_object_set_data_full(G_OBJECT(window), "orbit-theme", theme, theme_free);
    theme->mode = load_choice("settings-theme", modes, N_MODES, SYSTEM);
    theme->palette = load_choice("settings-palette", palettes, N_PALETTES, MIDNIGHT);
    theme->page = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 20));
    GtkWidget *first = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    theme->intro = label(NULL, "orbit-theme-intro");
    gtk_box_append(GTK_BOX(first), theme->intro);
    gtk_box_append(GTK_BOX(first), group(theme, TRUE));
    gtk_box_append(GTK_BOX(theme->page), first);
    gtk_box_append(GTK_BOX(theme->page), group(theme, FALSE));
    theme->warning = label(NULL, "error");
    gtk_widget_add_css_class(theme->warning, "orbit-appearance-warning");
    gtk_widget_set_visible(theme->warning, FALSE);
    gtk_box_append(GTK_BOX(theme->page), theme->warning);
    settings_theme_translate(window, FALSE);
    GtkSettings *settings = gtk_widget_get_settings(GTK_WIDGET(window));
    g_signal_connect_object(settings, "notify::gtk-theme-name", G_CALLBACK(gtk_changed), window, 0);
    g_signal_connect_object(settings, "notify::gtk-application-prefer-dark-theme", G_CALLBACK(gtk_changed), window, 0);
#if GTK_CHECK_VERSION(4, 20, 0)
    g_signal_connect_object(settings, "notify::gtk-interface-color-scheme", G_CALLBACK(gtk_changed), window, 0);
#endif
    apply(theme);
    GtkApplication *app = gtk_window_get_application(window);
    GDBusConnection *bus = app ? g_application_get_dbus_connection(G_APPLICATION(app)) : NULL;
    if (!bus)
        return;
    theme->bus = g_object_ref(bus);
    theme->subscription = g_dbus_connection_signal_subscribe(bus, PORTAL, SETTINGS, "SettingChanged",
        OBJECT, APPEARANCE, G_DBUS_SIGNAL_FLAGS_NONE, changed, theme, NULL);
    GWeakRef *ref = g_new(GWeakRef, 1);
    g_weak_ref_init(ref, window);
    theme->portal_read = g_cancellable_new();
    g_dbus_connection_call(bus, PORTAL, OBJECT, SETTINGS, "Read", g_variant_new("(ss)", APPEARANCE, SCHEME),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, theme->portal_read, initial_scheme, ref);
}

GtkWidget *settings_theme_page(GtkWindow *window)
{
    Theme *theme = g_object_get_data(G_OBJECT(window), "orbit-theme");
    return theme->page;
}

void settings_theme_translate(GtkWindow *window, gboolean vi)
{
    Theme *theme = g_object_get_data(G_OBJECT(window), "orbit-theme");
    static const char *const labels[][N_MODES] = {
        {"System", "Light", "Dark"}, {"Theo hệ thống", "Sáng", "Tối"}
    };
    gtk_label_set_text(GTK_LABEL(theme->intro), vi
        ? "Chỉ thay đổi cửa sổ cài đặt. Thanh Orbit giữ nguyên."
        : "Applies only to Settings. The Orbit bar stays the same.");
    gtk_label_set_text(GTK_LABEL(theme->mode_heading), vi ? "Chế độ" : "Display mode");
    gtk_label_set_text(GTK_LABEL(theme->palette_heading), vi ? "Bảng màu" : "Color palette");
    for (int i = 0; i < N_MODES; i++)
        gtk_label_set_text(GTK_LABEL(theme->mode_labels[i]), labels[!!vi][i]);
    gtk_label_set_text(GTK_LABEL(theme->warning), vi
        ? "Không lưu được giao diện. Chỉ áp dụng trong phiên này."
        : "Could not save the appearance. It applies only to this session.");
}
