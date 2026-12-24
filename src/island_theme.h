#ifndef ISLAND_THEME_H
#define ISLAND_THEME_H

#include <glib.h>

#define ISLAND_DEFAULT_ACCENT 0x9addccu

/* Zero selects the default. The high byte distinguishes explicit black. */
gboolean island_theme_parse_color(const char *value, guint32 *rgb);

#endif
