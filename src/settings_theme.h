#pragma once

#include <gtk/gtk.h>

/* Add the appearance action and preserve the installed content as the main page. */
void settings_theme_init(GtkWindow *window, GtkBox *menu);
void settings_theme_translate(GtkWindow *window, gboolean vi);
