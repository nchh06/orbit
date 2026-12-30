#include "settings_font.h"
#include <pango/pangocairo.h>

int main(int argc, char **argv)
{
    g_assert_cmpint(argc, ==, 2);
    g_assert_cmpstr(g_getenv("WAYLAND_DISPLAY"), ==, "orbit-test");
    gtk_init();
    GtkWidget *window = gtk_window_new();
    GtkWidget *label = gtk_label_new("Giao diện cài đặt");
    gtk_window_set_child(GTK_WINDOW(window), label);
    PangoFontMap *original = pango_cairo_font_map_get_default();
    gboolean had_geist = pango_font_map_get_family(original, "Geist") != NULL;
    settings_font_init(GTK_WINDOW(window));
    g_assert_true(original == pango_cairo_font_map_get_default());
    g_assert_cmpint(pango_font_map_get_family(original, "Geist") != NULL, ==, had_geist);
    PangoContext *context = gtk_widget_get_pango_context(label);
#if PANGO_VERSION_CHECK(1, 56, 0)
    if (g_str_equal(argv[1], "bundled") && !pango_version_check(1, 56, 4)) {
        g_autoptr(PangoFontDescription) desc = pango_font_description_from_string("Geist 14");
        g_autoptr(PangoFont) font = pango_context_load_font(context, desc);
        g_assert_nonnull(font);
        g_autoptr(PangoFontDescription) actual = pango_font_describe(font);
        g_assert_cmpstr(pango_font_description_get_family(actual), ==, "Geist");
        g_assert_true(pango_font_has_char(font, 0x1eb7)); /* ặ */
    }
#endif
    g_assert_nonnull(pango_context_get_font_map(context));
    gtk_window_destroy(GTK_WINDOW(window));
    g_print("ok: Settings font (%s)\n", argv[1]);
    return 0;
}
