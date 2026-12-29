#ifndef ORBIT_SETTINGS_PREVIEW_H
#define ORBIT_SETTINGS_PREVIEW_H

#include <gtk/gtk.h>

/* Group 9 illustrates only the Settings window, never the Orbit bar. */
GtkWidget *settings_preview_new(GtkWindow *window, int group, gboolean vi);

#endif
