#pragma once

#include <gtk/gtk.h>

/* Initialize the window palette and construct its Settings-only appearance page. */
void settings_theme_init(GtkWindow *window);
GtkWidget *settings_theme_page(GtkWindow *window);
void settings_theme_translate(GtkWindow *window, gboolean vi);
