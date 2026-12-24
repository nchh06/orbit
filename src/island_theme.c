#include "island_theme.h"

#include <string.h>

gboolean island_theme_parse_color(const char *value, guint32 *rgb)
{
    if (!value || !*value) {
        *rgb = 0;
        return TRUE;
    }
    if (*value == '#')
        value++;
    if (strlen(value) != 6 || strspn(value, "0123456789abcdefABCDEF") != 6)
        return FALSE;
    *rgb = 0x01000000u | (guint32)g_ascii_strtoull(value, NULL, 16);
    return TRUE;
}
