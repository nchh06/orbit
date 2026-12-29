#define _POSIX_C_SOURCE 200809L
#include "settings_theme.h"
#include "settings_preview.h"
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
static const char *const modes[] = { "system", "light", "dark" };
static const char *const palettes[] = { "obsidian", "midnight", "graphite", "aurora", "nord" };
static const char *const palette_labels[] = { "Obsidian", "Midnight", "Graphite", "Aurora", "Nord" };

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
        { "#10131a", "#1a1c23", "#1e2128", "#1d2027", "#30333a", "#f7f9ff", "#adafb6", "#8ba4ff", "#1d2232", "#0e1016", "#ffb3a3" },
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
    GtkWidget *item, *page, *stack, *main, *header;
    GtkWidget *back, *done, *close, *brand, *crumb, *slash, *title, *intro;
    GtkWidget *columns, *mode_heading, *palette_heading;
    GtkWidget *mode_group, *palette_group, *warning;
    GtkWidget *mode_choices[N_MODES], *mode_labels[N_MODES], *mode_art[N_MODES];
    GtkWidget *palette_choices[N_PALETTES], *palette_art[N_PALETTES], *swatches[N_PALETTES];
    GtkWidget *in_use[N_PALETTES], *preview_box, *preview;
    GWeakRef restore_focus;
    GtkCssProvider *css;
    GdkDisplay *display;
    GDBusConnection *bus;
    GCancellable *portal_read;
    guint subscription;
    int mode, palette;
    guint scheme;
    gboolean received_signal, dark, vi, open, header_visible, mode_failed, palette_failed;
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

static const char *tr(Theme *theme, const char *en, const char *vi)
{
    return theme->vi ? vi : en;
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

static void style_page(Theme *theme);

static void apply(Theme *theme)
{
    GtkWidget *window = GTK_WIDGET(theme->window);
    gboolean dark = theme->mode == DARK;
    if (theme->mode == SYSTEM) {
        dark = theme->scheme == 1 || (theme->scheme != 2 && gtk_dark(gtk_widget_get_settings(window)));
    }
    theme->dark = dark;
    style_page(theme);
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
    if (!theme->page)
        return;
    for (int i = 0; i < N_MODES; i++)
        gtk_widget_queue_draw(theme->mode_art[i]);
    for (int i = 0; i < N_PALETTES; i++) {
        gtk_widget_set_visible(theme->in_use[i], i == theme->palette);
        gtk_widget_queue_draw(theme->palette_art[i]);
        gtk_widget_queue_draw(theme->swatches[i]);
    }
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
    if (theme->portal_read)
        g_cancellable_cancel(theme->portal_read);
    if (theme->css)
        gtk_style_context_remove_provider_for_display(theme->display, GTK_STYLE_PROVIDER(theme->css));
    g_clear_object(&theme->css);
    g_clear_object(&theme->display);
    g_clear_object(&theme->portal_read);
    g_clear_object(&theme->bus);
    g_weak_ref_clear(&theme->restore_focus);
    g_free(theme);
}

static void set_label(GtkWidget *widget, const char *text)
{
    gtk_label_set_text(GTK_LABEL(widget), text);
}

static void accessible_label(GtkWidget *widget, const char *text)
{
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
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

static void decorative(GtkWidget *widget)
{
    gtk_widget_set_can_target(widget, FALSE);
    gtk_accessible_update_state(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
}

static GtkWidget *box(GtkOrientation orientation, int spacing, const char *style)
{
    GtkWidget *widget = gtk_box_new(orientation, spacing);
    if (style)
        gtk_widget_add_css_class(widget, style);
    return widget;
}

static const char *const appearance_css[] = {
    ".orbit-appearance-page { background: @orbit_app_canvas; color: @orbit_app_text; }"
    ".orbit-appearance-page label { color: inherit; }"
    ".orbit-appearance-page .orbit-app-muted { color: mix(@orbit_app_text, @orbit_app_canvas, .33); }"
    ".orbit-appearance-chrome { background: @orbit_app_panel; padding: 7px 12px;"
        " border-bottom: 1px solid alpha(@orbit_app_text,.15); }"
    ".orbit-appearance-chrome button { min-height: 29px; min-width: 22px; padding: 2px 8px;"
        " border: 1px solid transparent; border-radius: 8px; box-shadow: none; color: @orbit_app_text; }"
    ".orbit-appearance-chrome .orbit-appearance-done { background: @orbit_app_accent;"
        " background-image: none; color: @orbit_app_canvas; min-width: 54px; font-weight: 700; }"
    ".orbit-appearance-chrome .orbit-appearance-done:hover { background: mix(@orbit_app_accent,@orbit_app_canvas,.12); }"
    ".orbit-appearance-body { padding: 26px 23px; }"
    ".orbit-appearance-body.orbit-appearance-narrow { padding: 16px 13px; }"
    ".orbit-appearance-body:not(.orbit-appearance-narrow) .orbit-appearance-controls {"
        " padding-left: 21px; border-left: 1px solid alpha(@orbit_app_text,.16); }"
    ".orbit-appearance-title { font-size: 2em; font-weight: 600; letter-spacing: -.02em; }"
    ".orbit-appearance-crumb { font-weight: 680; }"
    ".orbit-appearance-section { font-size: 1.07em; font-weight: 600; margin-top: 6px; }"
    ".orbit-appearance-status { font-size: .91em; }"
    ".orbit-appearance-name { font-weight: 550; }"
    ".orbit-appearance-page separator { background: alpha(@orbit_app_text,.17); }",
    ".orbit-appearance-page checkbutton.orbit-appearance-choice { color: @orbit_app_text; box-shadow: none;"
        " padding: 6px; border: 1px solid transparent; border-radius: 8px; }"
    ".orbit-appearance-page checkbutton.orbit-appearance-choice > radio { opacity: 0; min-height: 0; min-width: 0;"
        " margin: 0; padding: 0; border: 0; }"
    ".orbit-appearance-page checkbutton.orbit-appearance-mode { background: @orbit_app_panel;"
        " border-color: alpha(@orbit_app_text,.16); }"
    ".orbit-appearance-page checkbutton.orbit-appearance-choice:hover {"
        " background: mix(@orbit_app_canvas,@orbit_app_accent,.13); }"
    ".orbit-appearance-page checkbutton.orbit-appearance-choice:checked {"
        " background: mix(@orbit_app_canvas,@orbit_app_accent,.09); border-color: @orbit_app_accent; }"
    ".orbit-appearance-page checkbutton:focus-visible, .orbit-appearance-page button:focus-visible {"
        " outline: 2px solid @orbit_app_accent; outline-offset: 1px; }"
    ".orbit-appearance-page .orbit-appearance-mark { border-radius: 50%;"
        " min-width: 14px; min-height: 14px; border: 1px solid alpha(@orbit_app_text,.70);"
        " color: transparent; font-size: 12px; font-weight: 800; }"
    ".orbit-appearance-page checkbutton:checked .orbit-appearance-mark {"
        " background: @orbit_app_accent; border-color: @orbit_app_accent; color: @orbit_app_canvas; }"
    ".orbit-appearance-palette + separator { margin: 1px 0; }"
    ".orbit-appearance-page .orbit-appearance-warning { background: mix(@orbit_app_canvas,@orbit_app_accent,.13);"
        " padding: 7px; border-left: 2px solid @orbit_app_accent; }",
    NULL
};

static void style_page(Theme *theme)
{
    const Colors *c = &colors[theme->palette][theme->dark];
    g_autoptr(GString) css = g_string_new(NULL);
    for (const char *const *rule = css_rules; *rule; rule++)
        g_string_append(css, *rule);
    for (const char *const *rule = appearance_css; *rule; rule++)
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

static void miniature_rect(cairo_t *cr, const char *color, double opacity,
                           double x, double y, double w, double h, double radius)
{
    GdkRGBA rgba;
    gdk_rgba_parse(&rgba, color);
    cairo_set_source_rgba(cr, rgba.red, rgba.green, rgba.blue, opacity);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - radius, y + radius, radius, -G_PI_2, 0);
    cairo_arc(cr, x + w - radius, y + h - radius, radius, 0, G_PI_2);
    cairo_arc(cr, x + radius, y + h - radius, radius, G_PI_2, G_PI);
    cairo_arc(cr, x + radius, y + radius, radius, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
    cairo_fill(cr);
}

static void miniature(cairo_t *cr, const Colors *c)
{
    miniature_rect(cr, c->text, .28, 0, 0, 120, 59, 4);
    miniature_rect(cr, c->canvas, 1, 1, 1, 118, 57, 3);
    miniature_rect(cr, c->panel, 1, 2, 2, 116, 11, 2);
    miniature_rect(cr, c->accent, 1, 6, 6, 4, 4, 2);
    miniature_rect(cr, c->text, .65, 14, 7, 15, 2, 1);
    for (int i = 0; i < 3; i++)
        miniature_rect(cr, c->text, .35, 34 + i * 7, 7, 4, 2, 1);
    miniature_rect(cr, c->accent, 1, 96, 5, 17, 5, 2.5);
    miniature_rect(cr, c->panel, 1, 6, 19, 48, 32, 4);
    miniature_rect(cr, c->accent, .16, 9, 22, 42, 26, 3);
    GdkRGBA accent;
    gdk_rgba_parse(&accent, c->accent);
    cairo_set_source_rgba(cr, accent.red, accent.green, accent.blue, .58);
    cairo_arc(cr, 38, 31, 5, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_move_to(cr, 9, 43);
    cairo_line_to(cr, 23, 33);
    cairo_line_to(cr, 37, 43);
    cairo_line_to(cr, 51, 38);
    cairo_line_to(cr, 51, 48);
    cairo_line_to(cr, 9, 48);
    cairo_close_path(cr);
    cairo_fill(cr);
    miniature_rect(cr, c->text, 1, 65, 20, 22, 3, 1.5);
    for (int i = 0; i < 3; i++) {
        miniature_rect(cr, c->text, .45, 65, 29 + i * 8, 18 + (i % 2) * 8, 2, 1);
        miniature_rect(cr, i ? c->text : c->accent, i ? .38 : 1, 103, 28 + i * 8, 10, 3, 1.5);
    }
}

static void draw_art(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    Theme *theme = data;
    GtkWidget *widget = GTK_WIDGET(area);
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(area), "orbit-value"));
    if (gtk_widget_has_css_class(widget, "orbit-appearance-swatches")) {
        const Colors *c = &colors[index][theme->dark];
        const char *values[] = { c->canvas, c->panel, c->text, c->accent };
        for (guint i = 0; i < G_N_ELEMENTS(values); i++) {
            miniature_rect(cr, colors[theme->palette][theme->dark].text, .35, i * 16, (height - 13) / 2., 13, 13, 3);
            miniature_rect(cr, values[i], 1, i * 16 + 1, (height - 11) / 2., 11, 11, 2);
        }
        return;
    }
    double scale = MIN(width / 120., height / 59.);
    cairo_translate(cr, (width - 120 * scale) / 2, (height - 59 * scale) / 2);
    cairo_scale(cr, scale, scale);
    if (!gtk_widget_has_css_class(widget, "orbit-appearance-mode-art")) {
        miniature(cr, &colors[index][theme->dark]);
        return;
    }
    if (index != SYSTEM) {
        miniature(cr, &colors[theme->palette][index == DARK]);
        return;
    }
    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, 60, 59);
    cairo_clip(cr);
    miniature(cr, &colors[theme->palette][FALSE]);
    cairo_restore(cr);
    cairo_rectangle(cr, 60, 0, 60, 59);
    cairo_clip(cr);
    miniature(cr, &colors[theme->palette][TRUE]);
}

static GtkWidget *art(Theme *theme, const char *style, int index, int width, int height)
{
    GtkWidget *widget = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(widget), width);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(widget), height);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(widget), draw_art, theme, NULL);
    gtk_widget_add_css_class(widget, style);
    g_object_set_data(G_OBJECT(widget), "orbit-value", GINT_TO_POINTER(index));
    decorative(widget);
    return widget;
}

static GtkWidget *mark(void)
{
    GtkWidget *widget = gtk_label_new("✓");
    gtk_widget_add_css_class(widget, "orbit-appearance-mark");
    gtk_widget_set_valign(widget, GTK_ALIGN_CENTER);
    decorative(widget);
    return widget;
}

static void build_choices(Theme *theme, GtkWidget *group, gboolean is_mode)
{
    GtkWidget **choices = is_mode ? theme->mode_choices : theme->palette_choices;
    int count = is_mode ? N_MODES : N_PALETTES;
    for (int i = 0; i < count; i++) {
        GtkWidget *choice = choices[i] = gtk_check_button_new();
        gtk_widget_add_css_class(choice, "orbit-appearance-choice");
        gtk_widget_add_css_class(choice, is_mode ? "orbit-appearance-mode" : "orbit-appearance-palette");
        if (i)
            gtk_check_button_set_group(GTK_CHECK_BUTTON(choice), GTK_CHECK_BUTTON(choices[0]));
        g_object_set_data(G_OBJECT(choice), "orbit-value", GINT_TO_POINTER(i));
        GtkWidget *row = box(GTK_ORIENTATION_HORIZONTAL, 7, NULL);
        gtk_widget_set_hexpand(row, TRUE);
        if (is_mode) {
            GtkWidget *column = box(GTK_ORIENTATION_VERTICAL, 5, NULL);
            theme->mode_art[i] = art(theme, "orbit-appearance-mode-art", i, 0, 52);
            gtk_box_append(GTK_BOX(column), theme->mode_art[i]);
            gtk_box_append(GTK_BOX(column), row);
            gtk_box_append(GTK_BOX(row), mark());
            theme->mode_labels[i] = label(NULL, NULL);
            gtk_box_append(GTK_BOX(row), theme->mode_labels[i]);
            gtk_widget_set_hexpand(column, TRUE);
            gtk_check_button_set_child(GTK_CHECK_BUTTON(choice), column);
        } else {
            theme->palette_art[i] = art(theme, "orbit-appearance-palette-art", i, 60, 30);
            gtk_box_append(GTK_BOX(row), theme->palette_art[i]);
            GtkWidget *name = label(palette_labels[i], "orbit-appearance-name");
            gtk_widget_set_hexpand(name, TRUE);
            gtk_box_append(GTK_BOX(row), name);
            theme->in_use[i] = label(NULL, "orbit-app-muted");
            gtk_widget_add_css_class(theme->in_use[i], "orbit-appearance-status");
            gtk_widget_set_visible(theme->in_use[i], i == theme->palette);
            decorative(theme->in_use[i]);
            gtk_box_append(GTK_BOX(row), theme->in_use[i]);
            theme->swatches[i] = art(theme, "orbit-appearance-swatches", i, 62, 14);
            gtk_box_append(GTK_BOX(row), theme->swatches[i]);
            gtk_box_append(GTK_BOX(row), mark());
            accessible_label(choice, palette_labels[i]);
            gtk_check_button_set_child(GTK_CHECK_BUTTON(choice), row);
        }
        gtk_box_append(GTK_BOX(group), choice);
        if (!is_mode)
            gtk_box_append(GTK_BOX(group), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    }
    gtk_check_button_set_active(GTK_CHECK_BUTTON(choices[is_mode ? theme->mode : theme->palette]), TRUE);
    for (int i = 0; i < count; i++)
        g_signal_connect(choices[i], "toggled", G_CALLBACK(selected), theme);
}

static void layout_page(Theme *theme, int width)
{
    gboolean narrow = width < 740;
    gtk_box_set_homogeneous(GTK_BOX(theme->columns), !narrow);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(theme->columns),
        narrow ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
    if (narrow)
        gtk_widget_add_css_class(theme->columns, "orbit-appearance-narrow");
    else
        gtk_widget_remove_css_class(theme->columns, "orbit-appearance-narrow");
    gtk_widget_set_visible(theme->brand, !narrow);
    gtk_widget_set_visible(theme->slash, !narrow);
}

static void surface_layout(GdkSurface *surface, int width, int height, gpointer data)
{
    (void)surface;
    (void)height;
    Theme *theme = g_object_get_data(G_OBJECT(data), "orbit-theme");
    if (theme->open)
        layout_page(theme, width);
}

static void watch_surface(Theme *theme)
{
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(theme->window));
    if (surface)
        g_signal_connect_object(surface, "layout", G_CALLBACK(surface_layout), theme->window, 0);
}

static void back_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    Theme *theme = data;
    theme->open = FALSE;
    if (theme->header)
        gtk_widget_set_visible(theme->header, theme->header_visible);
    gtk_stack_set_visible_child(GTK_STACK(theme->stack), theme->main);
    g_autoptr(GtkWidget) focus = g_weak_ref_get(&theme->restore_focus);
    if (focus)
        gtk_widget_grab_focus(focus);
    g_weak_ref_set(&theme->restore_focus, NULL);
}

static void close_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    gtk_window_close(((Theme *)data)->window);
}

static gboolean page_key(GtkEventControllerKey *controller, guint keyval, guint keycode,
                         GdkModifierType modifiers, gpointer data)
{
    (void)controller;
    (void)keycode;
    (void)modifiers;
    if (keyval != GDK_KEY_Escape)
        return FALSE;
    back_clicked(NULL, data);
    return TRUE;
}

static GtkWidget *group_box(GtkOrientation orientation, int spacing)
{
    return g_object_new(GTK_TYPE_BOX, "accessible-role", GTK_ACCESSIBLE_ROLE_GROUP,
        "orientation", orientation, "spacing", spacing, NULL);
}

static void wrap_main(Theme *theme)
{
    theme->main = gtk_window_get_child(theme->window);
    theme->stack = gtk_stack_new();
    gtk_stack_set_hhomogeneous(GTK_STACK(theme->stack), FALSE);
    gtk_stack_set_vhomogeneous(GTK_STACK(theme->stack), FALSE);
    /* Keep the old child, including GtkAdjustments and editors. No model action is needed. */
    if (theme->main) {
        g_object_ref(theme->main);
        gtk_window_set_child(theme->window, NULL);
        gtk_stack_add_named(GTK_STACK(theme->stack), theme->main, "settings");
        g_object_unref(theme->main);
    } else {
        theme->main = box(GTK_ORIENTATION_VERTICAL, 0, NULL);
        gtk_stack_add_named(GTK_STACK(theme->stack), theme->main, "settings");
    }
    gtk_window_set_child(theme->window, theme->stack);
}

static void build_page(Theme *theme)
{
    theme->page = box(GTK_ORIENTATION_VERTICAL, 0, "orbit-appearance-page");
    gtk_stack_add_named(GTK_STACK(theme->stack), theme->page, "appearance");

    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(page_key), theme);
    gtk_widget_add_controller(theme->page, key);

    GtkWidget *handle = gtk_window_handle_new();
    GtkWidget *chrome = box(GTK_ORIENTATION_HORIZONTAL, 8, "orbit-appearance-chrome");
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), chrome);
    gtk_box_append(GTK_BOX(theme->page), handle);
    theme->back = gtk_button_new_from_icon_name("go-previous-symbolic");
    gtk_widget_add_css_class(theme->back, "flat");
    gtk_box_append(GTK_BOX(chrome), theme->back);
    g_signal_connect(theme->back, "clicked", G_CALLBACK(back_clicked), theme);
    theme->brand = label(NULL, "orbit-app-muted");
    theme->slash = label("/", "orbit-app-muted");
    decorative(theme->slash);
    theme->crumb = label(NULL, "orbit-appearance-crumb");
    gtk_label_set_wrap(GTK_LABEL(theme->crumb), FALSE);
    gtk_label_set_ellipsize(GTK_LABEL(theme->crumb), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(theme->crumb, TRUE);
    gtk_box_append(GTK_BOX(chrome), theme->brand);
    gtk_box_append(GTK_BOX(chrome), theme->slash);
    gtk_box_append(GTK_BOX(chrome), theme->crumb);
    theme->done = gtk_button_new();
    gtk_widget_add_css_class(theme->done, "orbit-appearance-done");
    gtk_box_append(GTK_BOX(chrome), theme->done);
    g_signal_connect(theme->done, "clicked", G_CALLBACK(back_clicked), theme);
    theme->close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(theme->close, "flat");
    gtk_box_append(GTK_BOX(chrome), theme->close);
    g_signal_connect(theme->close, "clicked", G_CALLBACK(close_clicked), theme);

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
    gtk_box_append(GTK_BOX(theme->page), scroll);
    theme->columns = box(GTK_ORIENTATION_HORIZONTAL, 23, "orbit-appearance-body");
    gtk_widget_set_valign(theme->columns, GTK_ALIGN_START);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), theme->columns);
    theme->preview_box = box(GTK_ORIENTATION_VERTICAL, 0, NULL);
    gtk_box_append(GTK_BOX(theme->columns), theme->preview_box);

    GtkWidget *controls = box(GTK_ORIENTATION_VERTICAL, 9, "orbit-appearance-controls");
    gtk_box_append(GTK_BOX(theme->columns), controls);
    theme->title = label(NULL, "orbit-appearance-title");
    gtk_box_append(GTK_BOX(controls), theme->title);
    theme->intro = label(NULL, "orbit-app-muted");
    gtk_box_append(GTK_BOX(controls), theme->intro);
    theme->warning = g_object_new(GTK_TYPE_LABEL, "accessible-role", GTK_ACCESSIBLE_ROLE_ALERT,
                                 "wrap", TRUE, "xalign", 0.f, NULL);
    gtk_widget_add_css_class(theme->warning, "orbit-appearance-warning");
    gtk_widget_set_visible(theme->warning, FALSE);
    gtk_box_append(GTK_BOX(controls), theme->warning);
    theme->mode_heading = label(NULL, "orbit-appearance-section");
    gtk_box_append(GTK_BOX(controls), theme->mode_heading);
    gtk_box_append(GTK_BOX(controls), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    theme->mode_group = group_box(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_set_homogeneous(GTK_BOX(theme->mode_group), TRUE);
    build_choices(theme, theme->mode_group, TRUE);
    gtk_box_append(GTK_BOX(controls), theme->mode_group);
    theme->palette_heading = label(NULL, "orbit-appearance-section");
    gtk_box_append(GTK_BOX(controls), theme->palette_heading);
    gtk_box_append(GTK_BOX(controls), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    theme->palette_group = group_box(GTK_ORIENTATION_VERTICAL, 0);
    build_choices(theme, theme->palette_group, FALSE);
    gtk_box_append(GTK_BOX(controls), theme->palette_group);
    settings_theme_translate(theme->window, theme->vi);
}

static void open_clicked(GtkButton *button, gpointer data)
{
    Theme *theme = data;
    GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
    GtkWidget *focus = gtk_window_get_focus(theme->window);
    if (popover) {
        GtkWidget *anchor = gtk_widget_get_ancestor(popover, GTK_TYPE_MENU_BUTTON);
        if (!focus || gtk_widget_is_ancestor(focus, popover))
            focus = anchor;
    }
    g_weak_ref_set(&theme->restore_focus, focus);
    if (popover)
        gtk_popover_popdown(GTK_POPOVER(popover));
    if (!theme->page)
        build_page(theme);
    theme->header = gtk_window_get_titlebar(theme->window);
    if (theme->header) {
        theme->header_visible = gtk_widget_get_visible(theme->header);
        gtk_widget_set_visible(theme->header, FALSE);
    }
    int width = gtk_widget_get_width(GTK_WIDGET(theme->window));
    if (width <= 0)
        gtk_window_get_default_size(theme->window, &width, NULL);
    layout_page(theme, width);
    theme->open = TRUE;
    gtk_stack_set_visible_child(GTK_STACK(theme->stack), theme->page);
    gtk_widget_grab_focus(theme->back);
}

void settings_theme_init(GtkWindow *window, GtkBox *menu)
{
    Theme *theme = g_new0(Theme, 1);
    theme->window = window;
    g_weak_ref_init(&theme->restore_focus, NULL);
    g_object_set_data_full(G_OBJECT(window), "orbit-theme", theme, theme_free);
    theme->mode = load_choice("settings-theme", modes, N_MODES, SYSTEM);
    theme->palette = load_choice("settings-palette", palettes, N_PALETTES, MIDNIGHT);
    wrap_main(theme);
    theme->item = gtk_button_new();
    gtk_widget_add_css_class(theme->item, "flat");
    gtk_box_append(menu, theme->item);
    g_signal_connect(theme->item, "clicked", G_CALLBACK(open_clicked), theme);
    g_signal_connect_swapped(window, "realize", G_CALLBACK(watch_surface), theme);
    watch_surface(theme);
    settings_theme_translate(window, FALSE);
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
    theme->portal_read = g_cancellable_new();
    g_dbus_connection_call(bus, PORTAL, OBJECT, SETTINGS, "Read", g_variant_new("(ss)", APPEARANCE, SCHEME),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, theme->portal_read, initial_scheme, ref);
}

void settings_theme_translate(GtkWindow *window, gboolean vi)
{
    Theme *theme = g_object_get_data(G_OBJECT(window), "orbit-theme");
    static const char *const labels[][N_MODES] = {
        { "System", "Light", "Dark" }, { "Theo hệ thống", "Sáng", "Tối" }
    };
    gboolean changed_language = theme->vi != vi;
    theme->vi = vi;
    const char *title = tr(theme, "Settings appearance", "Giao diện cài đặt");
    gtk_button_set_label(GTK_BUTTON(theme->item), title);
    if (!theme->page)
        return;
    set_label(theme->brand, tr(theme, "Orbit Settings", "Cài đặt Orbit"));
    set_label(theme->crumb, title);
    set_label(theme->title, title);
    set_label(theme->intro, tr(theme, "Applies only to Settings. The Orbit bar stays the same.",
                                    "Chỉ áp dụng cho cửa sổ cài đặt. Thanh Orbit không thay đổi."));
    const char *back = tr(theme, "Back", "Quay lại");
    accessible_label(theme->back, back);
    gtk_widget_set_tooltip_text(theme->back, back);
    const char *close = tr(theme, "Close window", "Đóng cửa sổ");
    accessible_label(theme->close, close);
    gtk_widget_set_tooltip_text(theme->close, close);
    gtk_button_set_label(GTK_BUTTON(theme->done), tr(theme, "Done", "Xong"));
    set_label(theme->mode_heading, tr(theme, "Display mode", "Chế độ hiển thị"));
    accessible_label(theme->mode_group, gtk_label_get_text(GTK_LABEL(theme->mode_heading)));
    set_label(theme->palette_heading, tr(theme, "Color palette", "Bảng màu"));
    accessible_label(theme->palette_group, gtk_label_get_text(GTK_LABEL(theme->palette_heading)));
    for (int i = 0; i < N_MODES; i++) {
        set_label(theme->mode_labels[i], labels[!!vi][i]);
        accessible_label(theme->mode_choices[i], labels[!!vi][i]);
    }
    for (int i = 0; i < N_PALETTES; i++)
        set_label(theme->in_use[i], tr(theme, "In use", "Đang dùng"));
    if (!theme->preview || changed_language) {
        if (theme->preview)
            gtk_box_remove(GTK_BOX(theme->preview_box), theme->preview);
        theme->preview = settings_preview_new(theme->window, 9, vi);
        gtk_widget_set_vexpand(theme->preview, TRUE);
        gtk_box_append(GTK_BOX(theme->preview_box), theme->preview);
    }
    set_label(theme->warning, tr(theme, "Could not save the appearance. It applies only to this session.",
                                       "Không lưu được giao diện. Chỉ áp dụng trong phiên này."));
}
