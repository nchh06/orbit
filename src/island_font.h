#ifndef ISLAND_FONT_H
#define ISLAND_FONT_H

#include <math.h>
#include <pango/pangocairo.h>

#define ISLAND_LABEL_FAMILY "Cantarell, Noto Sans, sans-serif"
#define ISLAND_NOTCH_CLOCK_FAMILY "Noto Sans"

typedef struct {
    const char *family, *clock_family, *weight;
    int scale;
} IslandFontOptions;

/* The scene attaches borrowed options for the duration of a draw. The panel
 * uses the same key and can also render on its own with the original defaults. */
extern const cairo_user_data_key_t island_font_key;

/* Bound Pango's cached sizes to nine per font scale during banner animation.
 * Only the app name steps by quarter pixels; position and opacity stay smooth. */
static inline double island_banner_name_size(double details)
{
    return 13.0 - round(details * 8.0) / 4.0;
}

static inline gboolean island_font_apply(PangoLayout *layout, cairo_t *cr,
                                         const char *fallback_family, gboolean clock,
                                         double size, PangoWeight weight)
{
    const IslandFontOptions *options = cairo_get_user_data(cr, &island_font_key);
    const char *family = options ? options->family : NULL;
    const PangoWeight original_weight = weight;
    const int scale = options && options->scale ? CLAMP(options->scale, 85, 120) : 100;
    if (options) {
        if (clock && options->clock_family && *options->clock_family)
            family = options->clock_family;
        if (g_strcmp0(options->weight, "normal") == 0)
            weight = PANGO_WEIGHT_NORMAL;
        else if (g_strcmp0(options->weight, "medium") == 0)
            weight = PANGO_WEIGHT_MEDIUM;
        else if (g_strcmp0(options->weight, "bold") == 0)
            weight = PANGO_WEIGHT_BOLD;
    }
    if (!family || !*family)
        family = fallback_family;
    if (scale != 100)
        size *= scale / 100.0;

    PangoFontDescription *font = pango_font_description_new();
    pango_font_description_set_family(font, family);
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_font_description_set_weight(font, weight);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    return scale != 100 || weight != original_weight || !g_str_equal(family, fallback_family);
}

#endif
