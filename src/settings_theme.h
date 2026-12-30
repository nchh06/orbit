#pragma once

#include <gtk/gtk.h>

typedef enum { AUTO_LANG, VI_LANG, EN_LANG, N_LANGUAGES } SettingsLanguage;
SettingsLanguage settings_language_load(void);
gboolean settings_language_store(SettingsLanguage language);

/* Initialize the window palette and construct its Settings-only appearance page. */
void settings_theme_init(GtkWindow *window);
GtkWidget *settings_theme_banner(GtkWindow *window);
GtkWidget *settings_theme_page(GtkWindow *window);
void settings_theme_translate(GtkWindow *window, gboolean vi);
