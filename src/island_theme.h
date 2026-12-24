#ifndef ISLAND_THEME_H
#define ISLAND_THEME_H

#include <glib.h>

#define ISLAND_DEFAULT_ACCENT 0x9addccu

typedef struct IslandTheme IslandTheme;
typedef void (*IslandThemeChanged)(guint32 accent, gpointer data);

/* Watches Noctalia's generated Hyprland palette; NULL selects the XDG path. */
IslandTheme *island_theme_new(const char *path, IslandThemeChanged changed, gpointer data);
guint32 island_theme_accent(const IslandTheme *theme);
void island_theme_free(IslandTheme *theme);

#endif
