#include "settings_font.h"

#if defined(__linux__) && defined(__GNUC__) && PANGO_VERSION_CHECK(1, 56, 0)
#include <pango/pangocairo.h>

#pragma weak pango_font_map_add_font_file

void settings_font_init(GtkWindow *window) {
    /* Earlier 1.56 releases add the font to the shared Fontconfig config. */
    if (!pango_font_map_add_font_file || pango_version() < PANGO_VERSION_ENCODE(1, 56, 4))
        return;

    g_autofree char *executable = g_file_read_link("/proc/self/exe", NULL);
    if (!executable)
        return;

    g_autofree char *directory = g_path_get_dirname(executable);
    g_autofree char *filename = g_build_filename(directory, "Geist.ttf", NULL);
    if (!g_file_test(filename, G_FILE_TEST_IS_REGULAR))
        return;

    g_autoptr(PangoFontMap) font_map = pango_cairo_font_map_new();
    if (font_map && pango_font_map_add_font_file(font_map, filename, NULL))
        gtk_widget_set_font_map(GTK_WIDGET(window), font_map);
}
#else
void settings_font_init(GtkWindow *window) {
    (void)window;
}
#endif
