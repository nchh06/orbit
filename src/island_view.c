#include "island_view.h"
#include "island_font.h"
#include "island_theme.h"

#include <math.h>
#include <string.h>

static double ease(double start, double end, double value)
{
    double t = fmax(0.0, fmin(1.0, (value - start) / (end - start)));
    return t * t * (3.0 - 2.0 * t);
}

static void ink(cairo_t *cr, unsigned rgb, double alpha)
{
    cairo_set_source_rgba(cr, ((rgb >> 16) & 255) / 255.0,
                         ((rgb >> 8) & 255) / 255.0,
                         (rgb & 255) / 255.0, alpha);
}

static double linear_channel(unsigned value)
{
    double s = value / 255.0;
    return s <= .04045 ? s / 12.92 : pow((s + .055) / 1.055, 2.4);
}

static double luminance(unsigned rgb)
{
    return .2126 * linear_channel((rgb >> 16) & 255) +
           .7152 * linear_channel((rgb >> 8) & 255) +
           .0722 * linear_channel(rgb & 255);
}

enum { RGB_PRESENT = 0x01000000, RGB_MASK = 0x00ffffff };

static unsigned mix_neutral(unsigned rgb, unsigned neutral, double amount)
{
    unsigned result = 0;
    for (unsigned shift = 0; shift <= 16; shift += 8) {
        double channel = (rgb >> shift) & 255;
        result |= (unsigned)lround(channel + (neutral - channel) * amount) << shift;
    }
    return result;
}

static unsigned visible_accent(const IslandScene *s)
{
    const unsigned legacy = s->accent & RGB_MASK;
    const unsigned rgb = (s->accent_rgb & RGB_PRESENT) ? s->accent_rgb & RGB_MASK
                                                      : legacy ? legacy : ISLAND_DEFAULT_ACCENT;
    /* Leave bright roles alone; lift dark roles enough for the dim seek fill. */
    const double minimum = .36;
    if (luminance(rgb) >= minimum)
        return rgb;
    double lo = 0, hi = 1;
    for (unsigned i = 0; i < 9; ++i) {
        double middle = (lo + hi) / 2;
        if (luminance(mix_neutral(rgb, 255, middle)) < minimum)
            lo = middle;
        else
            hi = middle;
    }
    return mix_neutral(rgb, 255, hi);
}

static unsigned dark_background(guint32 requested)
{
    const unsigned rgb = requested & RGB_MASK;
    /* Keep 4.5:1 contrast with the minimum full-strength accent on the
     * opaque surface, without changing choices that are already dark. */
    const double maximum = .04;
    if (luminance(rgb) <= maximum)
        return rgb;
    double lo = 0, hi = 1;
    for (unsigned i = 0; i < 9; ++i) {
        const double middle = (lo + hi) / 2;
        if (luminance(mix_neutral(rgb, 0, middle)) > maximum)
            lo = middle;
        else
            hi = middle;
    }
    return mix_neutral(rgb, 0, hi);
}

static void rounded(cairo_t *cr, double x, double y, double w, double h,
                    double r)
{
    const double angle = G_PI / 2.0;
    r = fmax(0.0, fmin(r, fmin(w, h) / 2.0));
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -angle, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, angle);
    cairo_arc(cr, x + r, y + h - r, r, angle, 2 * angle);
    cairo_arc(cr, x + r, y + r, r, 2 * angle, 3 * angle);
    cairo_close_path(cr);
}

static double capsule_radius(const IslandScene *s)
{
    double vertical_limit = s->round_top ? s->height / 2 : s->height;
    return fmax(0.0, fmin(s->radius, fmin(s->width / 2, vertical_limit)));
}

static double notch_shoulder(const IslandScene *s)
{
    /* Width includes the shoulders, so the drawing and compositor region
     * never need to extend outside the animated geometry. */
    return s->notch && !s->round_top
        ? fmin(12.0, fmin(capsule_radius(s) * .46, s->height / 3.0)) : 0;
}

static double capsule_bottom_radius(const IslandScene *s, double shoulder)
{
    return fmin(capsule_radius(s),
                fmin(s->width / 2 - shoulder, s->height - shoulder));
}

static void capsule(cairo_t *cr, const IslandScene *s)
{
    const double w = s->width, h = s->height;
    const double shoulder = notch_shoulder(s);
    const double r = capsule_bottom_radius(s, shoulder);
    if (r == 0) {
        cairo_rectangle(cr, 0, 0, w, h);
        return;
    }
    if (s->round_top) {
        rounded(cr, 0, 0, w, h, r);
        return;
    }
    cairo_move_to(cr, 0, 0);
    cairo_line_to(cr, w, 0);
    if (shoulder > 0)
        cairo_arc_negative(cr, w, shoulder, shoulder, -G_PI / 2.0, -G_PI);
    cairo_arc(cr, w - shoulder - r, h - r, r, 0, G_PI / 2.0);
    cairo_arc(cr, shoulder + r, h - r, r, G_PI / 2.0, G_PI);
    if (shoulder > 0)
        cairo_arc_negative(cr, 0, shoulder, shoulder, 0, -G_PI / 2.0);
    cairo_close_path(cr);
}

double island_view_side_inset(const IslandScene *s, double y)
{
    y -= s->y;
    if (y < 0 || y >= s->height)
        return fmax(0, s->width / 2); /* No drawable span outside these rows. */

    const double shoulder = notch_shoulder(s);
    if (y < shoulder) {
        double rise = shoulder - y;
        return sqrt(fmax(0, shoulder * shoulder - rise * rise));
    }
    const double r = capsule_bottom_radius(s, shoulder);
    double edge = s->height - y;
    if (s->round_top)
        edge = fmin(edge, y);
    if (edge >= r)
        return shoulder;

    double rise = r - edge;
    return shoulder + r - sqrt(fmax(0, r * r - rise * rise));
}

gboolean island_view_contains(const IslandScene *s, double x, double y)
{
    x -= s->x;
    if (!(x >= 0 && x < s->width && y >= s->y && y - s->y < s->height))
        return FALSE;
    double inset = island_view_side_inset(s, y);
    return x >= inset && (s->notch ? x < s->width - inset : x <= s->width - inset);
}

static void dot(cairo_t *cr, double x, double y, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x, y, r, 0, 2 * G_PI);
    cairo_fill(cr);
}

static gboolean plain_layout(PangoLayout *layout, cairo_t *cr, const char *value,
                             double width, double size, PangoWeight weight,
                             PangoAlignment alignment, const char *clock_fallback)
{
    const gboolean customized = island_font_apply(layout, cr,
        clock_fallback ? clock_fallback : ISLAND_LABEL_FAMILY, clock_fallback != NULL, size, weight);
    pango_layout_set_text(layout, value, -1);
    pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
    pango_layout_set_alignment(layout, alignment);
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    return customized;
}

static void show_text_at(PangoLayout *layout, cairo_t *cr, double x, double y,
                         double width, gboolean customized)
{
    if (customized) {
        PangoRectangle ink_box;
        pango_layout_get_pixel_extents(layout, &ink_box, NULL);
        if (ink_box.x < 0 || ink_box.x + ink_box.width > width) {
            cairo_save(cr);
            cairo_new_path(cr);
            cairo_rectangle(cr, x, y + ink_box.y, width, ink_box.height);
            cairo_clip(cr);
            cairo_move_to(cr, x, y);
            pango_cairo_show_layout(cr, layout);
            cairo_restore(cr);
            return;
        }
    }
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);
}

static void positioned_text(PangoLayout *layout, cairo_t *cr, const char *value,
                            double x, double cy, double width, double size,
                            PangoWeight weight, PangoAlignment alignment,
                            unsigned rgb, double alpha, double slide_from_center,
                            const char *clock_fallback)
{
    if (width < 1 || alpha <= 0)
        return;
    const gboolean customized = plain_layout(layout, cr, value, width, size,
                                              weight, alignment, clock_fallback);
    PangoRectangle logical;
    pango_layout_get_pixel_extents(layout, NULL, &logical);
    if (slide_from_center > 0) {
        PangoRectangle line;
        pango_layout_line_get_extents(pango_layout_get_line_readonly(layout, 0),
                                      NULL, &line);
        x += fmax(0, width - (double)line.width / PANGO_SCALE) * .5 * slide_from_center;
    }
    ink(cr, rgb, alpha);
    show_text_at(layout, cr, x, cy - logical.y - logical.height / 2.0, width, customized);
}

static void text(PangoLayout *layout, cairo_t *cr, const char *value,
                 double x, double cy, double width, double size,
                 PangoWeight weight, PangoAlignment alignment,
                 unsigned rgb, double alpha)
{
    positioned_text(layout, cr, value, x, cy, width, size, weight, alignment,
                    rgb, alpha, 0, NULL);
}

static void artwork(cairo_t *cr, double x, double y, double size, double alpha)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, size / 48.0, size / 48.0);
    rounded(cr, 0, 0, 48, 48, 10);
    cairo_clip(cr);
    cairo_pattern_t *sky = cairo_pattern_create_linear(0, 4, 48, 48);
    cairo_pattern_add_color_stop_rgba(sky, 0, .14, .24, .34, alpha);
    cairo_pattern_add_color_stop_rgba(sky, .64, .31, .43, .48, alpha);
    cairo_pattern_add_color_stop_rgba(sky, 1, .48, .36, .33, alpha);
    cairo_set_source(cr, sky);
    cairo_paint(cr);
    cairo_pattern_destroy(sky);
    ink(cr, 0xedc7a2, alpha);
    dot(cr, 30, 17, 8);
    ink(cr, 0x17252c, alpha);
    const double skyline[][2] = {{0, 33}, {8, 33}, {8, 27}, {13, 27},
        {13, 35}, {20, 35}, {20, 25}, {27, 25}, {27, 32}, {33, 32},
        {33, 29}, {38, 29}, {38, 36}, {48, 36}, {48, 48}, {0, 48}};
    cairo_move_to(cr, 0, 33);
    for (unsigned i = 1; i < G_N_ELEMENTS(skyline); ++i)
        cairo_line_to(cr, skyline[i][0], skyline[i][1]);
    cairo_close_path(cr);
    cairo_fill(cr);
    ink(cr, 0x92cbbd, alpha * .75);
    cairo_set_line_width(cr, 1.3);
    cairo_move_to(cr, 2, 40);
    cairo_line_to(cr, 26, 40);
    cairo_move_to(cr, 21, 44);
    cairo_line_to(cr, 44, 44);
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void demo_spectrum(cairo_t *cr, double x, double cy, double width,
                          double height, unsigned count, double time,
                          unsigned accent, double alpha)
{
    double step = width / count;
    double bar = fmin(step * .62, 5.0);
    for (unsigned i = 0; i < count; ++i) {
        double band = (double)i / (count - 1);
        double envelope = .36 + .64 * sin(G_PI * (.14 + .78 * band));
        double signal = .53 + .22 * sin(4.8 * time - 8.5 * band)
                            + .12 * cos(7.3 * time - 17.0 * band)
                            + .09 * sin(2.1 * time + 27.0 * band);
        double tall = 2 + (height - 2) * envelope * signal;
        ink(cr, accent, alpha * (.52 + .46 * envelope));
        rounded(cr, x + step * (i + .5) - bar / 2, cy - tall / 2,
                bar, tall, bar / 2);
        cairo_fill(cr);
    }
}

static double band_level(float band)
{
    return fmax(0.0, fmin(1.0, isfinite(band) ? band : 0.0));
}

static gboolean has_live_spectrum(const IslandScene *s)
{
    if (s->demo_media || !s->media.has_player || !s->media.playing ||
        !s->audio.spectrum_available)
        return FALSE;
    for (unsigned i = 0; i < ISLAND_SPECTRUM_BANDS; ++i) {
        if (band_level(s->audio.spectrum[i]) > .01)
            return TRUE;
    }
    return FALSE;
}

static void live_spectrum(cairo_t *cr, const float *levels, double x, double cy,
                          double width, double height, unsigned count,
                          unsigned accent, double alpha)
{
    double step = width / count;
    double bar = fmin(step * .60, 7);
    for (unsigned i = 0; i < count; ++i) {
        unsigned start = i * ISLAND_SPECTRUM_BANDS / count;
        unsigned end = (i + 1) * ISLAND_SPECTRUM_BANDS / count;
        double level = 0;
        for (unsigned j = start; j < end; ++j)
            level = fmax(level, band_level(levels[j]));
        double tall = 2 + (height - 2) * level;
        ink(cr, accent, alpha * (.32 + .68 * level));
        rounded(cr, x + step * (i + .5) - bar / 2, cy - tall / 2,
                bar, tall, bar / 2);
        cairo_fill(cr);
    }
}

static void pause_mark(cairo_t *cr, double x, double y, double alpha)
{
    ink(cr, 0xf4efe6, alpha);
    rounded(cr, x - 4.5, y - 5.5, 3, 11, 1.25);
    rounded(cr, x + 1.5, y - 5.5, 3, 11, 1.25);
    cairo_fill(cr);
}

static void play_mark(cairo_t *cr, double x, double y, double alpha)
{
    ink(cr, 0xf4efe6, alpha);
    cairo_move_to(cr, x - 3.5, y - 5.5);
    cairo_line_to(cr, x + 5.5, y);
    cairo_line_to(cr, x - 3.5, y + 5.5);
    cairo_close_path(cr);
    cairo_fill(cr);
}

static void music_tile(cairo_t *cr, double x, double y, double size, double radius,
                       unsigned accent, double alpha)
{
    ink(cr, accent, .10 * alpha);
    rounded(cr, x, y, size, size, radius);
    cairo_fill(cr);

    /* Center the full silhouette (including the heads), not just the stems.
     * One fill keeps the joins at the same opacity throughout a fade. */
    cairo_save(cr);
    cairo_translate(cr, x + size / 2, y + size / 2);
    cairo_scale(cr, size / 24, size / 24);
    ink(cr, accent, .90 * alpha);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
    cairo_move_to(cr, -2.5, 3.7);
    cairo_line_to(cr, -2.5, -4.2);
    cairo_line_to(cr, 5.1, -5.8);
    cairo_line_to(cr, 5.1, 2.1);
    cairo_line_to(cr, 3.5, 2.1);
    cairo_line_to(cr, 3.5, -3.8);
    cairo_line_to(cr, -.9, -2.85);
    cairo_line_to(cr, -.9, 3.7);
    cairo_close_path(cr);
    cairo_new_sub_path(cr);
    cairo_arc(cr, -3, 3.7, 2.1, 0, 2 * G_PI);
    cairo_new_sub_path(cr);
    cairo_arc(cr, 3, 2.1, 2.1, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_restore(cr);
}

typedef struct {
    double x, y, size, radius, alpha;
} CoverSlot;

static gboolean cover_image(cairo_surface_t *image)
{
    return image && cairo_surface_status(image) == CAIRO_STATUS_SUCCESS &&
        cairo_surface_get_type(image) == CAIRO_SURFACE_TYPE_IMAGE &&
        cairo_image_surface_get_data(image) &&
        cairo_image_surface_get_width(image) > 0 && cairo_image_surface_get_height(image) > 0;
}

static double cover_progress(const IslandScene *s)
{
    return s->previous_cover && isfinite(s->cover_progress)
        ? CLAMP(s->cover_progress, 0.0, 1.0) : 1;
}

static double cover_art_weight(const IslandScene *s)
{
    const double p = cover_progress(s);
    return (cover_image(s->cover) ? p : 0) + (cover_image(s->previous_cover) ? 1 - p : 0);
}

static gboolean custom_cover_shape(const IslandScene *s)
{
    return !g_strcmp0(s->cover_shape, "square") || !g_strcmp0(s->cover_shape, "rounded") ||
           !g_strcmp0(s->cover_shape, "circle");
}

static gboolean custom_cover_frame(const IslandScene *s)
{
    return !s->demo_media && (s->cover_vinyl || custom_cover_shape(s) ||
                              (s->cover_scale && s->cover_scale < 100));
}

static CoverSlot cover_frame(const IslandScene *s, CoverSlot slot)
{
    const double scale = s->cover_scale ? CLAMP(s->cover_scale, 70, 100) / 100.0 : 1;
    const double inset = slot.size * (1 - scale) / 2;
    slot.x += inset;
    slot.y += inset;
    slot.size *= scale;
    slot.radius *= scale;
    if (s->cover_vinyl || !g_strcmp0(s->cover_shape, "circle"))
        slot.radius = slot.size / 2;
    else if (!g_strcmp0(s->cover_shape, "square"))
        slot.radius = 0;
    else if (!g_strcmp0(s->cover_shape, "rounded"))
        slot.radius = slot.size * CLAMP(s->cover_radius, 0, 50) / 100.0;
    return slot;
}

static CoverSlot cover_badge_frame(const IslandScene *s, CoverSlot slot)
{
    CoverSlot frame = cover_frame(s, slot);
    /* Follow the diagonal edge on deep corners, not the spinning artwork. */
    const double inset = fmax(0, frame.radius - slot.radius * (frame.size / slot.size)) * .293;
    frame.y += inset;
    frame.size -= 2 * inset;
    frame.x += inset;
    return frame;
}

static void cover_sampling(cairo_pattern_t *pattern)
{
    cairo_pattern_set_extend(pattern, CAIRO_EXTEND_PAD);
    cairo_pattern_set_filter(pattern, CAIRO_FILTER_BILINEAR);
}

static void cover_layer(cairo_t *cr, cairo_surface_t *cover, CoverSlot frame,
                        double zoom, double angle, double fallback_radius,
                        unsigned accent, double alpha)
{
    const double x = frame.x, y = frame.y, size = frame.size;
    if (!cover_image(cover)) {
        music_tile(cr, x, y, size, fallback_radius, accent, alpha);
        return;
    }
    const int width = cairo_image_surface_get_width(cover);
    const int height = cairo_image_surface_get_height(cover);
    const double scale = size * zoom / MIN(width, height);
    cairo_save(cr);
    cairo_new_path(cr);
    rounded(cr, x, y, size, size, frame.radius);
    cairo_clip(cr);
    if (angle != 0) {
        cairo_translate(cr, x + size / 2, y + size / 2);
        cairo_rotate(cr, angle);
        cairo_translate(cr, -width * scale / 2, -height * scale / 2);
    } else {
        cairo_translate(cr, x + (size - width * scale) / 2,
                        y + (size - height * scale) / 2);
    }
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, cover, 0, 0);
    cover_sampling(cairo_get_source(cr));
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
}

static void vinyl_finish(cairo_t *cr, CoverSlot frame, double alpha)
{
    const double size = frame.size, cx = frame.x + size / 2, cy = frame.y + size / 2;
    cairo_set_line_width(cr, fmax(.6, size * .013));
    for (int i = 0; i < 3; i++) {
        ink(cr, i == 1 ? 0xffffff : 0x10121c, (i == 1 ? .21 : .42) * alpha);
        cairo_new_sub_path(cr);
        cairo_arc(cr, cx, cy, size * (.482 - .022 * i), 0, 2 * G_PI);
        cairo_stroke(cr);
    }
    const double spindle = fmax(1.3, size * .039);
    ink(cr, 0x16161d, .94 * alpha);
    dot(cr, cx, cy, spindle * 1.65);
    ink(cr, 0xe1dfd7, .93 * alpha);
    dot(cr, cx, cy, spindle);
    ink(cr, 0x22212b, alpha);
    dot(cr, cx, cy, spindle * .47);
}

static void live_cover_rounded(cairo_t *cr, const IslandScene *s, double x, double y,
                               double size, double radius, unsigned accent, double alpha)
{
    const double finish = s->cover_vinyl ? cover_art_weight(s) : 0;
    const gboolean vinyl = finish > 0;
    const CoverSlot frame = cover_frame(s, (CoverSlot){x, y, size, radius, alpha});
    const double fallback_radius = s->cover_vinyl || custom_cover_shape(s) ?
        frame.radius : frame.size * .24;
    const double p = cover_progress(s);
    const double hover = isfinite(s->cover_hover) ? CLAMP(s->cover_hover, 0.0, 1.0) : 0;
    const double zoom = 1 + .065 * hover;
    const double angle = vinyl && isfinite(s->cover_angle) ?
        remainder(s->cover_angle, 2 * G_PI) : 0;
    const double layer_alpha = vinyl ? 1 : alpha;
    if ((p > 0 && p < 1) || vinyl) {
        cairo_save(cr);
        cairo_new_path(cr);
        cairo_rectangle(cr, floor(frame.x), floor(frame.y),
                        ceil(frame.x + frame.size) - floor(frame.x),
                        ceil(frame.y + frame.size) - floor(frame.y));
        cairo_clip(cr);
    }
    if (vinyl)
        cairo_push_group(cr);
    if (p >= 1) {
        cover_layer(cr, s->cover, frame, zoom, angle, fallback_radius, accent, layer_alpha);
    } else if (p <= 0) {
        cover_layer(cr, s->previous_cover, frame, zoom, angle, fallback_radius, accent, layer_alpha);
    } else {
        /* Interpolate premultiplied pixels offscreen, then apply the opening fade
         * once. Painting two translucent covers over Home would dim the midpoint. */
        cairo_push_group(cr);
        cover_layer(cr, s->previous_cover, frame, zoom, angle, fallback_radius, accent, 1 - p);
        cairo_push_group(cr);
        cover_layer(cr, s->cover, frame, zoom, angle, fallback_radius, accent, p);
        cairo_pop_group_to_source(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
        cairo_paint(cr);
        cairo_pop_group_to_source(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        cairo_paint_with_alpha(cr, layer_alpha);
    }
    if (vinyl) {
        vinyl_finish(cr, frame, finish);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, alpha);
    }
    if ((p > 0 && p < 1) || vinyl)
        cairo_restore(cr);
}

static void live_cover(cairo_t *cr, const IslandScene *s, double x, double y,
                       double size, unsigned accent, double alpha)
{
    live_cover_rounded(cr, s, x, y, size, size * .24, accent, alpha);
}

static void skip_mark(cairo_t *cr, double x, double y, int dir, double alpha)
{
    ink(cr, 0xe0e4df, alpha);
    cairo_move_to(cr, x - dir * 5, y - 5);
    cairo_line_to(cr, x + dir * 2.5, y);
    cairo_line_to(cr, x - dir * 5, y + 5);
    cairo_close_path(cr);
    rounded(cr, x + dir * 5 - .8, y - 5, 1.6, 10, .8);
    cairo_fill(cr);
}

static void audio_mark(cairo_t *cr, double x, double y, gboolean mic,
                       gboolean muted, unsigned color, double alpha)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    ink(cr, color, alpha);
    cairo_set_line_width(cr, 1.35);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    if (mic) {
        rounded(cr, -2.25, -6, 4.5, 8, 2.25);
        cairo_stroke(cr);
        cairo_move_to(cr, -4.5, 0);
        cairo_curve_to(cr, -4.5, 6, 4.5, 6, 4.5, 0);
        cairo_move_to(cr, 0, 4.5);
        cairo_line_to(cr, 0, 7);
        cairo_stroke(cr);
    } else {
        cairo_move_to(cr, -6, -2.5);
        cairo_line_to(cr, -3, -2.5);
        cairo_line_to(cr, 1.5, -6);
        cairo_line_to(cr, 1.5, 6);
        cairo_line_to(cr, -3, 2.5);
        cairo_line_to(cr, -6, 2.5);
        cairo_close_path(cr);
        cairo_fill(cr);
        if (!muted) {
            cairo_arc(cr, 0, 0, 7, -.63, .63);
            cairo_stroke(cr);
        }
    }
    if (muted) {
        cairo_move_to(cr, -6, 6);
        cairo_line_to(cr, 6, -6);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

enum {
    AUDIO_MIN_WIDTH = 280,
    OUTPUT_X = 18,
    OUTPUT_WIDTH = 93,
    VOLUME_START = 119,
    VOLUME_END_INSET = 146,
    MIC_INSET = 101,
    AUDIO_CONTROL_HALF = 14,
    AUDIO_SPLIT_MIN_WIDTH = 306, AUDIO_ICON_WIDTH = 30,
    BRIGHTNESS_WIDTH = 114, BRIGHTNESS_MIN_WIDTH = 86,
    BRIGHTNESS_TRACK_INSET = 27, BRIGHTNESS_LABEL_WIDTH = 29
};

typedef struct {
    double left, right, y;
} BrightnessControl;

static double brightness_start(BrightnessControl b)
{
    return b.left + BRIGHTNESS_TRACK_INSET;
}

static double brightness_end(BrightnessControl b)
{
    return b.right - BRIGHTNESS_LABEL_WIDTH - 4;
}

static void draw_brightness(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                            BrightnessControl b, unsigned accent, double alpha);
static void draw_auto_sliders(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                              unsigned accent, double alpha);

static double audio_y(const IslandScene *s)
{
    return s->demo_media || s->media.has_player ? 234 : 76;
}

static double audio_alpha(const IslandScene *s, double opened)
{
    double y = audio_y(s);
    return opened * ease(y + 16, y + 22, s->height);
}

static gboolean audio_split(const IslandScene *s)
{
    return s->has_brightness && s->width >= AUDIO_SPLIT_MIN_WIDTH;
}

static BrightnessControl legacy_brightness(const IslandScene *s)
{
    return (BrightnessControl){s->width - OUTPUT_X - BRIGHTNESS_WIDTH,
                               s->width - OUTPUT_X, audio_y(s)};
}

static double mic_start(const IslandScene *s)
{
    return audio_split(s) ? legacy_brightness(s).left - 12 - AUDIO_ICON_WIDTH :
                            s->width - MIC_INSET;
}

static double volume_start(const IslandScene *s)
{
    return audio_split(s) ? OUTPUT_X + AUDIO_ICON_WIDTH + 10 : VOLUME_START;
}

static double volume_end(const IslandScene *s)
{
    return audio_split(s) ? mic_start(s) - 43 : s->width - VOLUME_END_INSET;
}

static double volume_value(const IslandAudioSnapshot *a)
{
    return isfinite(a->output_volume) ? fmax(0.0, a->output_volume) : 0;
}

static void audio_row(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                      const IslandAudioSnapshot *a, unsigned accent, double opened)
{
    double cy = audio_y(s);
    double alpha = audio_alpha(s, opened);
    if (alpha <= 0)
        return;
    ink(cr, 0xffffff, .085 * alpha);
    cairo_rectangle(cr, OUTPUT_X, cy - 20, s->width - 2 * OUTPUT_X, 1);
    cairo_fill(cr);

    if (s->auto_sliders) {
        draw_auto_sliders(layout, cr, s, accent, alpha);
        if (s->width >= AUDIO_MIN_WIDTH && a->has_input) {
            const double mic = s->width - OUTPUT_X - AUDIO_ICON_WIDTH / 2;
            ink(cr, 0xffffff, .075 * alpha);
            rounded(cr, mic - AUDIO_ICON_WIDTH / 2, cy - 13, AUDIO_ICON_WIDTH, 26, 13);
            cairo_fill(cr);
            audio_mark(cr, mic, cy, TRUE, a->input_muted, 0xe0e4df, alpha);
        } else if (!a->has_output && !a->has_input && !s->has_brightness) {
            text(layout, cr, "Không có thiết bị âm thanh", OUTPUT_X, cy,
                 s->width - 2 * OUTPUT_X, 12, PANGO_WEIGHT_MEDIUM,
                 PANGO_ALIGN_CENTER, 0xb5bfba, alpha);
        }
        return;
    }

    const gboolean split = audio_split(s);
    const BrightnessControl brightness = legacy_brightness(s);
    if (split)
        draw_brightness(layout, cr, s, brightness, accent, alpha);

    if ((!a->has_output && !a->has_input) || s->width < AUDIO_MIN_WIDTH) {
        text(layout, cr, a->has_output || a->has_input ? "Âm thanh" :
             "Không có thiết bị âm thanh", OUTPUT_X, cy,
             split ? brightness.left - OUTPUT_X - 10 : s->width - 2 * OUTPUT_X,
             split ? 10 : 12, PANGO_WEIGHT_MEDIUM,
             PANGO_ALIGN_CENTER, 0xb5bfba, alpha);
        return;
    }

    const double mic = mic_start(s);
    const double speaker_width = split ? AUDIO_ICON_WIDTH : OUTPUT_WIDTH;
    const double mic_width = split ? AUDIO_ICON_WIDTH : MIC_INSET - OUTPUT_X;
    const double start = volume_start(s);
    const double end = volume_end(s);
    const char *speaker = !a->has_output ? "Không có loa" :
                          a->output_muted ? "Loa đã tắt" : "Loa";
    const char *input = !a->has_input ? "Không có mic" :
                        a->input_muted ? "Mic đã tắt" : "Mic bật";
    unsigned speaker_ink = a->has_output ? 0xe0e4df : 0x9da8a3;
    unsigned mic_ink = a->has_input ? 0xe0e4df : 0x9da8a3;
    ink(cr, 0xffffff, (a->has_output ? .075 : .035) * alpha);
    rounded(cr, OUTPUT_X, cy - 13, speaker_width, 26, 13);
    cairo_fill(cr);
    audio_mark(cr, OUTPUT_X + (split ? speaker_width / 2 : 14), cy,
                FALSE, !a->has_output || a->output_muted,
                speaker_ink, alpha);
    if (!split)
        text(layout, cr, speaker, OUTPUT_X + 26, cy, OUTPUT_WIDTH - 31, 10,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, speaker_ink, alpha);

    ink(cr, 0xffffff, (a->has_output ? .17 : .065) * alpha);
    rounded(cr, start, cy - 2, end - start, 4, 2);
    cairo_fill(cr);
    if (a->has_output) {
        double level = volume_value(a);
        double fill = (end - start) * fmin(1.0, level);
        ink(cr, a->output_muted ? 0x9da8a3 : accent, alpha);
        if (fill > 0) {
            rounded(cr, start, cy - 2, fill, 4, 2);
            cairo_fill(cr);
        }
        dot(cr, start + fill, cy, 3.5);
        char percent[32];
        g_snprintf(percent, sizeof percent, "%.0f%%", level * 100);
        text(layout, cr, percent, end + 6, cy, mic - end - 11, 11,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, 0xc8d2cd, alpha);
    }

    ink(cr, 0xffffff, (a->has_input ? .075 : .035) * alpha);
    rounded(cr, mic, cy - 13, mic_width, 26, 13);
    cairo_fill(cr);
    audio_mark(cr, mic + (split ? mic_width / 2 : 12), cy,
                TRUE, !a->has_input || a->input_muted,
                mic_ink, alpha);
    if (!split)
        text(layout, cr, input, mic + 22, cy, MIC_INSET - OUTPUT_X - 26, 10,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, mic_ink, alpha);
}

static void expanded_demo(PangoLayout *layout, cairo_t *cr,
                          const IslandScene *s, unsigned accent, double alpha,
                          gboolean shared_track)
{
    const double w = s->width, h = s->height;
    double title_alpha = alpha * ease(101, 114, h);
    if (title_alpha > 0) {
        if (!shared_track) {
            artwork(cr, 16, 44, 48, title_alpha);
            text(layout, cr, "Midnight City", 76, 60, w - 92, 18,
                 PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xf4efe6, title_alpha);
        }
        text(layout, cr, "M83", 76, 81, w - 92, 12, PANGO_WEIGHT_MEDIUM,
             PANGO_ALIGN_LEFT, 0xb5bfba, title_alpha);
    }
    demo_spectrum(cr, 17, 122, w - 34, 38, 24, s->elapsed, accent,
                  alpha * ease(148, 162, h));

    double seek_alpha = alpha * ease(175, 186, h);
    ink(cr, 0xffffff, .13 * seek_alpha);
    rounded(cr, 49, 158, w - 98, 3, 1.5);
    cairo_fill(cr);
    ink(cr, accent, seek_alpha);
    rounded(cr, 49, 158, (w - 98) * .42, 3, 1.5);
    cairo_fill(cr);
    dot(cr, 49 + (w - 98) * .42, 159.5, 3);
    text(layout, cr, "1:42", 16, 159, 30, 10, PANGO_WEIGHT_MEDIUM,
         PANGO_ALIGN_LEFT, 0xb5bfba, seek_alpha);
    text(layout, cr, "4:03", w - 46, 159, 30, 10, PANGO_WEIGHT_MEDIUM,
         PANGO_ALIGN_RIGHT, 0xb5bfba, seek_alpha);

    double buttons = alpha * ease(213, 224, h);
    ink(cr, 0xffffff, .085 * buttons);
    dot(cr, w / 2, 193, 15);
    pause_mark(cr, w / 2, 193, buttons);
    skip_mark(cr, w / 2 - 43, 193, -1, buttons);
    skip_mark(cr, w / 2 + 43, 193, 1, buttons);

    const IslandAudioSnapshot example = {
        .has_output = TRUE, .has_input = TRUE, .input_muted = TRUE,
        .output_volume = .65,
    };
    audio_row(layout, cr, s, &example, accent, alpha);
}

enum {
    LIVE_PAD = 18,
    COMPACT_BUTTON_INSET = 25,
    COMPACT_BUTTON_Y = 22,
    SEEK_Y = 144,
    SEEK_LABEL_Y = 160,
    BUTTON_Y = 188,
    BUTTON_STEP = 52,
    BUTTON_HALF = 20
};

static double compact_alpha(const IslandScene *s)
{
    return 1 - ease(.15, .44, s->expansion);
}

static double expanded_alpha(const IslandScene *s)
{
    return ease(.44, .76, s->expansion);
}

static gboolean audio_notice(const IslandScene *s)
{
    return !s->demo_media && s->audio_feedback != ISLAND_AUDIO_FEEDBACK_NONE;
}

static gboolean compact_timer_visible(const IslandScene *s)
{
    return s->page == PAGE_HOME && s->time_tools &&
           (s->timer_active || s->timer_running || s->timer_done) &&
           !audio_notice(s) && !s->system_notice;
}

static gboolean shared_media_track(const IslandScene *s)
{
    return s->elastic_motion && !audio_notice(s) &&
           (s->demo_media || (s->media.has_player && s->media.playing));
}

static double dynamic_music_alpha(const IslandScene *s)
{
    if (s->demo_media)
        return 1;
    return s->media.has_player ? ease(.08, .90, s->music_progress) : 0;
}

static double dynamic_notice_alpha(const IslandScene *s)
{
    return audio_notice(s) ? 1 - ease(.06, .36, s->expansion) : 0;
}

static double compact_button_y(const IslandScene *s)
{
    if (s->dynamic_motion)
        return COMPACT_BUTTON_Y + fmin(4 * (1 - dynamic_music_alpha(s)),
                                       fmax(0, s->height - 36));
    return COMPACT_BUTTON_Y;
}

static double compact_controls_alpha(const IslandScene *s)
{
    if (s->dynamic_motion)
        return dynamic_music_alpha(s) * (1 - dynamic_notice_alpha(s)) *
               (1 - ease(.05, .27, s->expansion));
    if (shared_media_track(s))
        return 1 - ease(.05, .27, s->expansion);
    return compact_alpha(s);
}

static double header_alpha(const IslandScene *s, double opened, gboolean shared_track)
{
    return opened * ease(43, 50, s->height) *
           (shared_track ? ease(.48, .63, s->expansion) : 1);
}

static void draw_audio_notice(PangoLayout *layout, cairo_t *cr,
                              const IslandScene *s, unsigned accent, double alpha)
{
    const IslandAudioSnapshot *a = &s->audio;
    gboolean mic = s->audio_feedback == ISLAND_AUDIO_FEEDBACK_INPUT;
    gboolean available = mic ? a->has_input : a->has_output;
    gboolean muted = mic ? a->input_muted : a->output_muted;
    char volume[48];
    const char *label;
    if (mic && available && !muted && a->has_input_volume) {
        g_snprintf(volume, sizeof volume, "Mic %.0f%%", a->input_volume * 100);
        label = volume;
    } else if (mic)
        label = !available ? "Không có mic" : muted ? "Mic đã tắt" : "Mic bật";
    else if (!available || muted)
        label = !available ? "Không có loa" : "Loa đã tắt";
    else {
        g_snprintf(volume, sizeof volume, "Âm lượng %.0f%%", volume_value(a) * 100);
        label = volume;
    }
    double group = mic || muted || !available ? 112 : 146;
    double x = (s->width - group) / 2;
    double y = s->notch ? fmin(s->height, 48) / 2
                        : s->media.has_player && s->media.playing ? 22 : 20;
    unsigned color = available && !muted ? accent : 0xc8d2cd;
    ink(cr, color, .12 * alpha);
    dot(cr, x + 12, y, 11);
    audio_mark(cr, x + 12, y, mic, muted || !available, color, alpha);
    text(layout, cr, label, x + 30, y, group - 30, 13, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_LEFT, 0xf4efe6, alpha);
}

static void draw_compact_volume(PangoLayout *layout, cairo_t *cr,
                                const IslandScene *s, unsigned accent, double alpha)
{
    const IslandAudioSnapshot *a = &s->audio;
    const gboolean audible = a->has_output && !a->output_muted;
    const unsigned speaker = audible ? accent : 0x9da8a3;
    const double cy = fmin(s->height, s->notch ? 48 : 46) / 2;
    const double track_x = 44;
    const double label_width = 38;
    const double label_x = s->width - 14 - label_width;
    const double track_width = label_x - 8 - track_x;

    ink(cr, speaker, (audible ? .13 : .09) * alpha);
    dot(cr, 24, cy, 11);
    audio_mark(cr, 24, cy, FALSE, !audible, speaker, alpha);
    if (!a->has_output) {
        text(layout, cr, "Không có loa", track_x, cy, s->width - track_x - 14,
             12, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xc8d2cd, alpha);
        return;
    }

    const double level = a->output_volume;
    const gboolean has_level = isfinite(level) && level >= 0;
    if (track_width > 0) {
        ink(cr, 0xffffff, (has_level ? .16 : .08) * alpha);
        rounded(cr, track_x, cy - 2, track_width, 4, 2);
        cairo_fill(cr);
        if (has_level && level > 0) {
            /* Keep a muted device's stored level visible, but subdued. */
            ink(cr, speaker, (audible ? 1 : .62) * alpha);
            rounded(cr, track_x, cy - 2, track_width * fmin(1, level), 4, 2);
            cairo_fill(cr);
        }
    }

    char percent[16] = "—";
    if (has_level && level > 9.99)
        g_strlcpy(percent, ">999%", sizeof percent);
    else if (has_level)
        g_snprintf(percent, sizeof percent, "%.0f%%", level > 0 ? level * 100 : 0.0);
    text(layout, cr, percent, label_x, cy, label_width, 12, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_RIGHT, audible ? 0xf4efe6 : 0xc8d2cd, alpha);
}

static void sun_mark(cairo_t *cr, double x, double y, unsigned accent, double alpha)
{
    ink(cr, accent, .13 * alpha);
    dot(cr, x, y, 11);

    cairo_save(cr);
    ink(cr, accent, alpha);
    cairo_set_line_width(cr, 1.5);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x, y, 3.6, 0, 2 * G_PI);
    cairo_close_path(cr);
    for (int i = 0; i < 8; ++i) {
        const double angle = i * G_PI / 4;
        const double dx = cos(angle), dy = sin(angle);
        cairo_move_to(cr, x + 6 * dx, y + 6 * dy);
        cairo_line_to(cr, x + 7.8 * dx, y + 7.8 * dy);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void draw_brightness(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                            BrightnessControl b, unsigned accent, double alpha)
{
    if (alpha <= 0)
        return;
    const double start = brightness_start(b), end = brightness_end(b);
    const int level = CLAMP(s->screen_percent, 0, 100);
    const double fill = (end - start) * level / 100;
    char percent[8];
    g_snprintf(percent, sizeof percent, "%d%%", level);

    sun_mark(cr, b.left + 11, b.y, accent, alpha);
    ink(cr, 0xffffff, .19 * alpha);
    rounded(cr, start, b.y - 1.5, end - start, 3, 1.5);
    cairo_fill(cr);
    ink(cr, accent, alpha);
    if (fill > 0) {
        rounded(cr, start, b.y - 1.5, fill, 3, 1.5);
        cairo_fill(cr);
    }
    dot(cr, start + fill, b.y, 3.5);
    text(layout, cr, percent, b.right - BRIGHTNESS_LABEL_WIDTH, b.y,
         BRIGHTNESS_LABEL_WIDTH, 11, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_RIGHT,
         0xe8ebe9, alpha);
}

static void draw_system_notice(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                               double cy, double pad, unsigned accent, double alpha)
{
    if (!s->brightness_notice) {
        text(layout, cr, s->system_notice, pad, cy, s->width - 2 * pad,
             13, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, accent, alpha);
        return;
    }

    const double group_width = fmin(s->width - 48, 200);
    const double left = (s->width - group_width) / 2;
    const double track_x = left + 32;
    const double label_width = 36;
    const double label_x = left + group_width - label_width;
    const double track_width = label_x - 10 - track_x;
    const int level = CLAMP(s->brightness_percent, 0, 100);
    char percent[8];
    g_snprintf(percent, sizeof percent, "%d%%", level);
    if (track_width <= 0) {
        text(layout, cr, percent, pad, cy, s->width - 2 * pad, 12,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, 0xf4efe6, alpha);
        return;
    }

    sun_mark(cr, left + 11, cy, accent, alpha);
    ink(cr, 0xffffff, .19 * alpha);
    rounded(cr, track_x, cy - 2, track_width, 4, 2);
    cairo_fill(cr);
    if (level > 0) {
        ink(cr, accent, alpha);
        rounded(cr, track_x, cy - 2, track_width * level / 100, 4, 2);
        cairo_fill(cr);
    }
    text(layout, cr, percent, label_x, cy, label_width, 12, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_RIGHT, 0xf4efe6, alpha);
}

static double seek_alpha(const IslandScene *s)
{
    return expanded_alpha(s) * ease(171, 183, s->height);
}

static double buttons_alpha(const IslandScene *s)
{
    return expanded_alpha(s) * ease(208, 218, s->height);
}

static gboolean can_seek(const IslandMediaSnapshot *media)
{
    return media->can_seek && media->length_us > 0;
}

static const char *track_title(const IslandMediaSnapshot *media)
{
    return media->title && *media->title ? media->title : "Bài hát không tên";
}

enum {
    PLAYER_CHIP_WIDTH = 98, PLAYER_CHIP_HALF = 11, PLAYER_CHIP_MIN_SPAN = 196,
    IDLE_SOURCE_WIDTH = 74, IDLE_SOURCE_Y = 48, NOTCH_IDLE_SOURCE_Y = 83,
    OPTION_HALF = 14, LYRIC_TIME_SPACE = 53
};

static gboolean player_chip_visible(const IslandScene *s, double span)
{
    return !s->demo_media && (s->media.player_count > 1 ||
           (s->tab_sources && s->media.has_player)) && span >= PLAYER_CHIP_MIN_SPAN;
}

static double idle_source_alpha(const IslandScene *s)
{
    return s->tab_sources && !s->demo_media && !s->media.has_player ?
        expanded_alpha(s) * ease(66, 86, s->height) : 0;
}

static void arrow_tip(cairo_t *cr, double x, double y, int direction, double size)
{
    cairo_move_to(cr, x - direction * size, y - size);
    cairo_line_to(cr, x, y);
    cairo_line_to(cr, x - direction * size, y + size);
}

static void source_chip(PangoLayout *layout, cairo_t *cr, const char *label,
                        double width, double end, double y, unsigned accent, double alpha)
{
    if (alpha <= 0)
        return;
    const double x = end - width;
    cairo_save(cr);
    ink(cr, accent, .12 * alpha);
    rounded(cr, x, y - PLAYER_CHIP_HALF, width,
            2 * PLAYER_CHIP_HALF, PLAYER_CHIP_HALF);
    cairo_fill_preserve(cr);
    ink(cr, accent, .24 * alpha);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    text(layout, cr, label, x + 10, y, width - 30, 11,
          PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xe0e8e3, alpha);

    cairo_translate(cr, end - 13, y);
    ink(cr, accent, alpha);
    cairo_set_line_width(cr, 1.3);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, -4, -2);
    cairo_line_to(cr, 0, 2);
    cairo_line_to(cr, 4, -2);
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void player_chip(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                        double end, double y, unsigned accent, double alpha)
{
    const char *label = s->media.manual_player && s->media.player_name &&
        *s->media.player_name ? s->media.player_name : "Nguồn phát";
    source_chip(layout, cr, label, PLAYER_CHIP_WIDTH, end, y, accent, alpha);
}

static void media_option(cairo_t *cr, double x, double y, gboolean loop,
                         int state, unsigned accent, double alpha)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    ink(cr, state ? accent : 0xffffff, (state ? .15 : .065) * alpha);
    dot(cr, 0, 0, 12);
    ink(cr, state ? accent : 0xa5b0aa, alpha);
    cairo_set_line_width(cr, 1.35);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    if (loop) {
        cairo_move_to(cr, -7, 0);
        cairo_curve_to(cr, -7, -3, -5.5, -4.5, -3, -4.5);
        cairo_line_to(cr, 7, -4.5);
        arrow_tip(cr, 7, -4.5, 1, 2.3);
        cairo_move_to(cr, 7, 0);
        cairo_curve_to(cr, 7, 3, 5.5, 4.5, 3, 4.5);
        cairo_line_to(cr, -7, 4.5);
        arrow_tip(cr, -7, 4.5, -1, 2.3);
        if (state == 1) {
            cairo_move_to(cr, -.9, -.8);
            cairo_line_to(cr, .6, -1.7);
            cairo_line_to(cr, .6, 1.8);
        }
    } else {
        cairo_move_to(cr, -7, -4);
        cairo_line_to(cr, -4.5, -4);
        cairo_line_to(cr, -2.5, -2);
        cairo_move_to(cr, 1, 1);
        cairo_line_to(cr, 4, 4);
        cairo_line_to(cr, 7, 4);
        arrow_tip(cr, 7, 4, 1, 2.3);
        cairo_move_to(cr, -7, 4);
        cairo_line_to(cr, -4.5, 4);
        cairo_line_to(cr, 4, -4);
        cairo_line_to(cr, 7, -4);
        arrow_tip(cr, 7, -4, 1, 2.3);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

static gboolean has_lyric(const IslandScene *s)
{
    return !s->demo_media && s->lyric && *s->lyric;
}

static void lyric_line(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                        double start, double end, double y, unsigned accent, double alpha)
{
    if (has_lyric(s))
        text(layout, cr, s->lyric, start + LYRIC_TIME_SPACE, y,
             end - start - 2 * LYRIC_TIME_SPACE,
             11, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_CENTER, accent, .9 * alpha);
}

static double time_width(const IslandScene *s, double span)
{
    return has_lyric(s) ? fmin(LYRIC_TIME_SPACE - 4, span / 2) : span / 2;
}

static double raise_alpha(const IslandScene *s)
{
    return !s->demo_media && s->media.can_raise ? ease(.78, .88, s->expansion) : 0;
}

static void raise_mark(cairo_t *cr, double x, double y, double alpha)
{
    if (alpha <= 0)
        return;
    cairo_save(cr);
    ink(cr, 0x090d0c, .84 * alpha);
    dot(cr, x, y, 8.5);
    ink(cr, 0xf4efe6, alpha);
    cairo_set_line_width(cr, 1.25);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, x - 2.8, y + 2.8);
    cairo_line_to(cr, x + 2.8, y - 2.8);
    cairo_move_to(cr, x - 1.2, y - 2.8);
    cairo_line_to(cr, x + 2.8, y - 2.8);
    cairo_line_to(cr, x + 2.8, y + 1.2);
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void cover_app_badge(cairo_t *cr, cairo_surface_t *icon, double x, double y,
                            double size, double alpha)
{
    if (alpha <= 0 || !icon || cairo_surface_status(icon) != CAIRO_STATUS_SUCCESS ||
        cairo_surface_get_type(icon) != CAIRO_SURFACE_TYPE_IMAGE)
        return;
    const int iw = cairo_image_surface_get_width(icon), ih = cairo_image_surface_get_height(icon);
    if (iw <= 0 || ih <= 0)
        return;
    ink(cr, 0x000000, .84 * alpha);
    rounded(cr, x - 2, y - 2, size + 4, size + 4, size * .32);
    cairo_fill(cr);
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, size / iw, size / ih);
    cairo_set_source_surface(cr, icon, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
}

static double between(double from, double to, double t)
{
    return from + (to - from) * t;
}

static void bell_mark(cairo_t *cr, unsigned color, double alpha)
{
    ink(cr, color, alpha);
    cairo_set_line_width(cr, 1.6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, -8, 5);
    cairo_curve_to(cr, -6, 3, -6, 1, -6, -2.5);
    cairo_curve_to(cr, -6, -10, 6, -10, 6, -2.5);
    cairo_curve_to(cr, 6, 1, 6, 3, 8, 5);
    cairo_close_path(cr);
    cairo_move_to(cr, -2.4, 8.5);
    cairo_curve_to(cr, -1.5, 10.2, 1.5, 10.2, 2.4, 8.5);
    cairo_stroke(cr);
}

static void app_banner_icon(cairo_t *cr, cairo_surface_t *icon, double x,
                            double cy, double size, unsigned accent)
{
    cairo_save(cr);
    cairo_translate(cr, x + size / 2, cy);
    cairo_scale(cr, size / 40, size / 40);
    ink(cr, accent, .095);
    rounded(cr, -20, -20, 40, 40, 11);
    cairo_fill(cr);

    if (icon && cairo_surface_status(icon) == CAIRO_STATUS_SUCCESS &&
        cairo_surface_get_type(icon) == CAIRO_SURFACE_TYPE_IMAGE) {
        double sx, sy;
        cairo_surface_get_device_scale(icon, &sx, &sy);
        const double iw = cairo_image_surface_get_width(icon) / sx;
        const double ih = cairo_image_surface_get_height(icon) / sy;
        if (iw > 0 && ih > 0) {
            const double scale = 28 / fmax(iw, ih);
            cairo_scale(cr, scale, scale);
            cairo_rectangle(cr, -iw / 2, -ih / 2, iw, ih);
            cairo_clip(cr);
            cairo_set_source_surface(cr, icon, -iw / 2, -ih / 2);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
            cairo_paint(cr);
            cairo_restore(cr);
            return;
        }
    }

    bell_mark(cr, accent, .96);
    cairo_restore(cr);
}

static gboolean banner_close_visible(const IslandScene *s)
{
    return s->app_name && s->banner_close && s->height >= 64 && s->width >= 260;
}

gboolean island_view_banner_close_hit(const IslandScene *s, double x, double y)
{
    return banner_close_visible(s) && island_view_contains(s, x, y) &&
           fabs(x - s->x - s->width + (s->notch ? 38 : 28)) <= 16 &&
           fabs(y - s->y - s->height / 2) <= 16;
}

static void draw_app_banner(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                            unsigned accent)
{
    const gboolean has_title = s->app_title && *s->app_title;
    const gboolean has_body = s->app_body && *s->app_body;
    const double w = s->width, h = s->height, cy = h / 2;
    const double pad = s->notch ? 28 : 20;
    const double target_w = s->notch ? 416 : 336;
    /* The banner animates on the compact track: expansion can stay at zero.
     * Wait for room on both axes before introducing detail. */
    const double room = ease(s->notch ? 248 : 208, target_w - 20, w);
    const double grow = ease(40, 84, h);
    const double size = fmin(between(24, 40, grow), fmin(h * .72, w * .38));
    const double gap = between(9, 12, grow);
    pango_layout_set_auto_dir(layout, FALSE);

    const gboolean close = banner_close_visible(s);
    if (close) {
        const double cx = w - (s->notch ? 38 : 28);
        cairo_save(cr);
        ink(cr, 0xffffff, .11);
        dot(cr, cx, cy, 12);
        ink(cr, 0xffffff, .85);
        cairo_set_line_width(cr, 1.6);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        for (int sign = -1; sign <= 1; sign += 2) {
            cairo_move_to(cr, cx - 4, cy - sign * 4);
            cairo_line_to(cr, cx + 4, cy + sign * 4);
        }
        cairo_stroke(cr);
        cairo_restore(cr);
    }
    if (!has_title && !has_body) {
        /* Redacted notifications have no action hint or empty detail rows. */
        const double span = w - 2 * pad - size - gap - (close ? 60 : 0);
        if (span < 1) {
            app_banner_icon(cr, s->app_icon, (w - size) / 2, cy, size, accent);
            return;
        }
        const gboolean customized = plain_layout(layout, cr, s->app_name, span, 13,
                                                 PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, NULL);
        PangoRectangle logical;
        pango_layout_get_pixel_extents(layout, NULL, &logical);
        const double left = (w - size - gap - logical.width) / 2;
        app_banner_icon(cr, s->app_icon, left, cy, size, accent);
        ink(cr, accent, 1);
        show_text_at(layout, cr, left + size + gap, cy - logical.y - logical.height / 2.0,
                     span, customized);
        return;
    }

    const double x = pad + size + gap;
    const double details = room * ease(44, 76, h);
    const double title = room * ease(49, 70, h);
    const double body = room * ease(has_title ? 62 : 49, has_title ? 82 : 70, h);
    const double action = s->app_action && !close ? room * ease(56, 78, h) : 0;
    const double span = w - pad - x - (close ? 32 : s->app_action ? 24 : 0);
    app_banner_icon(cr, s->app_icon, fmin(pad, (w - size) / 2), cy, size, accent);
    text(layout, cr, s->app_name, x, cy - (has_title && has_body ? 19 : 10) * details,
         span, between(13, 11, details), PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, accent, 1);
    if (has_title)
        text(layout, cr, s->app_title, x, cy + (has_body ? -1 : 8) + 4 * (1 - title),
             span, 16, PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xf4efe6, title);
    if (has_body)
        text(layout, cr, s->app_body, x, cy + (has_title ? 18 : 8) + 4 * (1 - body),
             span, 13, PANGO_WEIGHT_NORMAL, PANGO_ALIGN_LEFT, 0xb5bfba, body);
    if (action > 0) {
        /* A quiet directional hint, not a separate button. */
        cairo_save(cr);
        ink(cr, accent, .72 * action);
        cairo_set_line_width(cr, 1.45);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        arrow_tip(cr, w - pad - 2, cy, 1, 3.5);
        cairo_stroke(cr);
        cairo_restore(cr);
    }
}

static double island_chip_reserve(const IslandScene *s)
{
    return player_chip_visible(s, s->width - 97) ? PLAYER_CHIP_WIDTH + 8 : 0;
}

static double island_track_alpha(const IslandScene *s)
{
    return expanded_alpha(s) * ease(104, 117, s->height);
}

static double island_option_x(const IslandScene *s, int side)
{
    return s->width / 2 + side * 2 * BUTTON_STEP;
}

static const IslandPage default_pages[] = {
    PAGE_HOME, PAGE_SHELF, PAGE_CALENDAR, PAGE_NOTIFICATIONS, PAGE_QUICK
};

IslandPage island_view_page_at(const IslandScene *s, guint position)
{
    if (position >= G_N_ELEMENTS(default_pages))
        return PAGE_HOME;
    return s->page_order[1] != s->page_order[0] ? s->page_order[position] :
                                                  default_pages[position];
}

gboolean island_view_page_enabled(const IslandScene *s, IslandPage page)
{
    switch (page) {
    case PAGE_HOME: return TRUE;
    case PAGE_SHELF: return s->panel && !s->no_file_shelf;
    case PAGE_CALENDAR: return s->panel && !s->no_calendar;
    case PAGE_NOTIFICATIONS: return s->notification_center;
    case PAGE_QUICK: return s->quick != NULL;
    }
    return FALSE;
}

typedef enum {
    HEADER_HOME, HEADER_TIME, HEADER_SHELF, HEADER_BELL, HEADER_CONTROL, HEADER_QUICK, HEADER_COUNT
} HeaderSlot;

enum {
    NOTCH_HOME_X = 40, NOTCH_HEADER_Y = 21, NOTCH_HEADER_HIT = 14,
    ISLAND_HEADER_Y = 22, NOTCH_HEADER_STEP = 26, ISLAND_HEADER_STEP = 37
};

typedef struct {
    double x[HEADER_COUNT];
    double first, last;
} HomeHeader;

static HomeHeader home_header(const IslandScene *s)
{
    const gboolean home = s->page == PAGE_HOME;
    const gboolean enabled[] = {
        s->notch, home && (s->time_tools || s->agenda_enabled),
        (s->notch || home) && island_view_page_enabled(s, PAGE_SHELF),
        home && island_view_page_enabled(s, PAGE_NOTIFICATIONS),
        home && s->control_center, home && island_view_page_enabled(s, PAGE_QUICK)
    };
    /* Anchor Island at the first enabled button's usual offset: the time and
     * shelf stay put when later features are turned off. */
    const double step = s->notch ? NOTCH_HEADER_STEP : ISLAND_HEADER_STEP;
    HomeHeader row = {0};
    for (int i = 0; i < HEADER_COUNT; ++i) {
        if (!enabled[i])
            continue;
        if (!row.first)
            row.first = row.last = s->notch ? NOTCH_HOME_X :
                       s->width - 165 + (i - HEADER_TIME) * step;
        else
            row.last += step;
        if (i == HEADER_QUICK && !s->notch) {
            row.first = fmin(row.first, s->width - 20);
            row.last = fmin(row.last, s->width - 20);
        }
        row.x[i] = row.last;
    }

    /* Reuse the occupied page slots without moving Home, time or controls. */
    const HeaderSlot shortcuts[] = {HEADER_SHELF, HEADER_BELL, HEADER_QUICK};
    double positions[G_N_ELEMENTS(shortcuts)];
    guint count = 0;
    for (guint i = 0; i < G_N_ELEMENTS(shortcuts); ++i)
        if (enabled[shortcuts[i]])
            positions[count++] = row.x[shortcuts[i]];
    if (count > 1) {
        guint next = 0;
        for (guint i = 0; i < G_N_ELEMENTS(default_pages); ++i) {
            HeaderSlot slot;
            switch (island_view_page_at(s, i)) {
            case PAGE_SHELF: slot = HEADER_SHELF; break;
            case PAGE_NOTIFICATIONS: slot = HEADER_BELL; break;
            case PAGE_QUICK: slot = HEADER_QUICK; break;
            default: continue;
            }
            if (enabled[slot])
                row.x[slot] = positions[next++];
        }
    }
    return row;
}

static double header_slot_half(const IslandScene *s)
{
    return s->notch ? NOTCH_HEADER_STEP / 2.0 : 14;
}

static double home_header_y(const IslandScene *s)
{
    return s->notch ? NOTCH_HEADER_Y : ISLAND_HEADER_Y;
}

static double island_header_text_end(const IslandScene *s)
{
    const HomeHeader row = home_header(s);
    return row.first ? row.first - header_slot_half(s) - 8 : s->width;
}

static double island_moving_title_width(const IslandScene *s, double x, double y, double width)
{
    if (!home_header(s).first || y >= 47)
        return width;
    const double reserved = fmin(width, island_header_text_end(s) - x);
    return between(width, reserved, ease(.40, .52, s->expansion));
}

static void draw_shared_date(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                             const char *date, double header_width, gboolean clock)
{
    double t = ease(0, .88, s->expansion);
    double room = ease(0, .44, s->expansion);
    positioned_text(layout, cr, date, between(12, LIVE_PAD, t), between(17.5, 22, t),
                    between(s->width - 24, header_width, room), 13,
                    PANGO_WEIGHT_SEMIBOLD, t == 0 ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT,
                    0xf4efe6, 1, t == 0 ? 0 : 1 - t, clock ? ISLAND_LABEL_FAMILY : NULL);
}

static CoverSlot island_moving_cover(const IslandScene *s, gboolean dynamic, double *travel)
{
    const gboolean demo = s->demo_media;
    const double end_y = demo ? 44 : 45, end_size = demo ? 48 : 49;
    const double cy = dynamic ? compact_button_y(s) : 22;
    double t = ease(0, .88, s->expansion), alpha = 1;
    if (dynamic) {
        /* Height can lag expansion or lead it on reversal. Keep the shared
         * cover inside the silhouette even while the two axes catch up. */
        t = fmin(t, CLAMP((s->height - 4 - cy - 12) /
                          (end_y + end_size - cy - 12), 0.0, 1.0));
        alpha = (1 - dynamic_notice_alpha(s)) *
            between(dynamic_music_alpha(s), 1, ease(.56, .90, t));
    }
    if (travel)
        *travel = t;
    const double size = between(24, end_size, t);
    return (CoverSlot){between(13, demo ? 16 : LIVE_PAD, t),
                       between(cy - 12, end_y, t), size, size * .24, alpha};
}

static void draw_shared_track(PangoLayout *layout, cairo_t *cr,
                              const IslandScene *s, unsigned accent, gboolean wave)
{
    const gboolean demo = s->demo_media;
    const gboolean artist = s->media.artist && *s->media.artist;
    double t;
    const CoverSlot slot = island_moving_cover(s, FALSE, &t);
    /* Release the compact title's right-hand space only as its controls leave. */
    double room = ease(.22, .76, s->expansion);
    if (demo)
        artwork(cr, slot.x, slot.y, slot.size, 1);
    else
        live_cover(cr, s, slot.x, slot.y, slot.size, accent, 1);

    const double tx = between(46, demo ? 76 : 79, t);
    const double ty = between(22, demo || artist ? 60 : 70, t);
    const double span = s->width - between(demo ? 145 : wave ? 138 : 98,
                                           demo ? 92 : 97 + island_chip_reserve(s), room);
    text(layout, cr, demo ? "Midnight City" : track_title(&s->media), tx, ty,
         island_moving_title_width(s, tx, ty, span),
         between(13, demo ? 18 : 19, t),
         (PangoWeight)lround(between(PANGO_WEIGHT_SEMIBOLD, PANGO_WEIGHT_BOLD, t)),
          PANGO_ALIGN_LEFT, 0xf4efe6, 1);
}

static void playback_button(cairo_t *cr, double x, double y, gboolean playing,
                            gboolean enabled, double radius, unsigned accent,
                            double alpha);

static void draw_dynamic_content(PangoLayout *layout, cairo_t *cr,
                                 const IslandScene *s, const char *date,
                                 double date_width, unsigned accent, gboolean wave,
                                 double opened, gboolean clock)
{
    const gboolean demo = s->demo_media;
    const double music = dynamic_music_alpha(s);
    const double notice = dynamic_notice_alpha(s);
    const double content = 1 - notice;
    const double t = ease(0, .88, s->expansion);
    const double header = header_alpha(s, opened, TRUE);
    const double date_room = home_header(s).first ?
        fmax(header, ease(.28, .52, s->expansion)) : header;

    /* The same date moves from the center into the header; when music owns
     * the compact capsule, reveal the date only once it has its own row. */
    positioned_text(layout, cr, date, between(12, LIVE_PAD, t),
                    between(17.5 - 12 * music, 22, t),
                    between(s->width - 24, date_width, date_room),
                    13, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xf4efe6,
                    content * between(1, header, ease(0, .75, music)), 1 - t,
                    clock ? ISLAND_LABEL_FAMILY : NULL);

    if (demo || s->media.has_player) {
        const double cy = compact_button_y(s);
        double travel;
        const CoverSlot slot = island_moving_cover(s, TRUE, &travel);
        const double alpha = slot.alpha;
        if (alpha > 0) {
            if (demo)
                artwork(cr, slot.x, slot.y, slot.size, alpha);
            else
                live_cover(cr, s, slot.x, slot.y, slot.size, accent, alpha);
            const gboolean artist = s->media.artist && *s->media.artist;
            const double tx = between(46, demo ? 76 : 79, travel);
            const double ty = between(cy, demo || artist ? 60 : 70, travel);
            const double span = s->width - between(demo ? 145 : wave ? 138 : 98,
                demo ? 92 : 97 + island_chip_reserve(s), ease(.22, .76, s->expansion));
            text(layout, cr, demo ? "Midnight City" : track_title(&s->media), tx, ty,
                 island_moving_title_width(s, tx, ty, span),
                 between(13, demo ? 18 : 19, travel),
                 (PangoWeight)lround(between(PANGO_WEIGHT_SEMIBOLD, PANGO_WEIGHT_BOLD,
                                              travel)),
                 PANGO_ALIGN_LEFT, 0xf4efe6, alpha);
        }
        const double controls = compact_controls_alpha(s);
        if (controls > 0) {
            if (demo) {
                demo_spectrum(cr, s->width - 88, cy, 42, 16, 7, s->elapsed,
                              accent, controls);
                pause_mark(cr, s->width - COMPACT_BUTTON_INSET, cy, controls);
            } else if (s->media.playing) {
                if (wave)
                    live_spectrum(cr, s->audio.spectrum, s->width - 84, cy, 40, 15, 7,
                                  accent, controls);
                playback_button(cr, s->width - COMPACT_BUTTON_INSET, cy, TRUE,
                                s->media.can_toggle, 13, accent, controls);
            }
        }
    }
    if (notice > 0) {
        if (s->audio_feedback == ISLAND_AUDIO_FEEDBACK_OUTPUT)
            draw_compact_volume(layout, cr, s, accent, notice);
        else
            draw_audio_notice(layout, cr, s, accent, notice);
    }
}

static void time_label(char *out, gsize size, gint64 duration)
{
    gint64 seconds = MAX(duration, 0) / G_USEC_PER_SEC;
    if (seconds >= 3600)
        g_snprintf(out, size, "%" G_GINT64_FORMAT ":%02d:%02d",
                   seconds / 3600, (int)(seconds / 60 % 60), (int)(seconds % 60));
    else
        g_snprintf(out, size, "%d:%02d", (int)(seconds / 60),
                   (int)(seconds % 60));
}

static void playback_button(cairo_t *cr, double x, double y, gboolean playing,
                            gboolean enabled, double radius, unsigned accent,
                            double alpha)
{
    ink(cr, enabled ? accent : 0xffffff, (enabled ? .13 : .055) * alpha);
    dot(cr, x, y, radius);
    if (playing)
        pause_mark(cr, x, y, alpha * (enabled ? 1 : .38));
    else
        play_mark(cr, x, y, alpha * (enabled ? 1 : .38));
}

static void expanded_live(PangoLayout *layout, cairo_t *cr,
                          const IslandScene *s, unsigned accent, double alpha,
                          gboolean shared_track)
{
    const IslandMediaSnapshot *m = &s->media;
    const double w = s->width, h = s->height;
    if (!m->has_player) {
        if (!s->notification_center && !s->control_center)
            text(layout, cr, "Chưa có nhạc", w - LIVE_PAD - 90, 22, 90, 11,
                 PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_RIGHT, 0xb5bfba, header_alpha(s, alpha, shared_track));
        source_chip(layout, cr, "Nguồn", IDLE_SOURCE_WIDTH, w - LIVE_PAD,
                    IDLE_SOURCE_Y, accent, idle_source_alpha(s));
        return;
    }
    if (!s->notification_center && !s->control_center) {
        const double badge = header_alpha(s, alpha, shared_track);
        ink(cr, m->playing ? accent : 0xffffff, .10 * badge);
        rounded(cr, w - LIVE_PAD - 90, 12, 90, 20, 10);
        cairo_fill(cr);
        text(layout, cr, m->playing ? "Đang phát" : "Không phát",
             w - LIVE_PAD - 90, 22, 90, 11, PANGO_WEIGHT_SEMIBOLD,
             PANGO_ALIGN_CENTER, m->playing ? accent : 0xc8d2cd, badge);
    }

    double title = island_track_alpha(s);
    if (title > 0) {
        const gboolean has_artist = m->artist && *m->artist;
        const double reserve = island_chip_reserve(s);
        const double span = w - 97 - reserve;
        if (!shared_track) {
            live_cover(cr, s, LIVE_PAD, 45, 49, accent, title);
            text(layout, cr, track_title(m), 79, has_artist ? 60 : 70, span, 19,
                 PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xf4efe6, title);
        }
        if (has_artist)
            text(layout, cr, m->artist, 79, 81, span, 13, PANGO_WEIGHT_MEDIUM,
                 PANGO_ALIGN_LEFT, 0xb5bfba, title);
        if (reserve > 0)
            player_chip(layout, cr, s, w - LIVE_PAD, 70, accent, title);
        const double raise = title * raise_alpha(s);
        const CoverSlot frame = cover_badge_frame(s, (CoverSlot){LIVE_PAD, 45, 49, 49 * .24, title});
        raise_mark(cr, frame.x + frame.size - 10, frame.y + 10, raise);
        cover_app_badge(cr, s->player_icon, frame.x + frame.size - 17,
                        frame.y + frame.size - 17, 15, raise);
    }
    double wave = alpha * ease(136, 151, h);
    if (wave > 0 && has_live_spectrum(s))
        live_spectrum(cr, s->audio.spectrum, LIVE_PAD, 117, w - 2 * LIVE_PAD,
                      26, ISLAND_SPECTRUM_BANDS, accent, wave);

    double seek = seek_alpha(s);
    if (seek > 0 && w > LIVE_PAD * 2) {
        double span = w - LIVE_PAD * 2;
        gint64 position = MAX(m->position_us, 0);
        if (m->length_us > 0)
            position = MIN(position, m->length_us);
        ink(cr, 0xffffff, (m->length_us > 0 ? .17 : .075) * seek);
        rounded(cr, LIVE_PAD, SEEK_Y - 2, span, 4, 2);
        cairo_fill(cr);
        if (m->length_us > 0) {
            double fill = span * ((double)position / m->length_us);
            ink(cr, accent, (can_seek(m) ? 1 : .58) * seek);
            if (fill > 0) {
                rounded(cr, LIVE_PAD, SEEK_Y - 2, fill, 4, 2);
                cairo_fill(cr);
            }
            if (can_seek(m))
                dot(cr, LIVE_PAD + fill, SEEK_Y, 3.5);
        }
        char elapsed[32] = "--:--", total[32] = "--:--";
        if (m->position_us >= 0)
            time_label(elapsed, sizeof elapsed, position);
        if (m->length_us > 0)
            time_label(total, sizeof total, m->length_us);
        const double time_span = time_width(s, span);
        text(layout, cr, elapsed, LIVE_PAD, SEEK_LABEL_Y, time_span, 11,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, 0xb5bfba, seek);
        text(layout, cr, total, w - LIVE_PAD - time_span, SEEK_LABEL_Y, time_span, 11,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_RIGHT, 0xb5bfba, seek);
        lyric_line(layout, cr, s, LIVE_PAD, w - LIVE_PAD, SEEK_LABEL_Y, accent, seek);
    }

    double buttons = buttons_alpha(s);
    playback_button(cr, w / 2, BUTTON_Y, m->playing, m->can_toggle, 19,
                    accent, buttons);
    skip_mark(cr, w / 2 - BUTTON_STEP, BUTTON_Y, -1,
              buttons * (m->can_previous ? 1 : .32));
    skip_mark(cr, w / 2 + BUTTON_STEP, BUTTON_Y, 1,
              buttons * (m->can_next ? 1 : .32));
    if (w >= AUDIO_MIN_WIDTH && buttons > 0) {
        if (m->can_shuffle)
            media_option(cr, island_option_x(s, -1), BUTTON_Y, FALSE, m->shuffle, accent, buttons);
        if (m->can_loop)
            media_option(cr, island_option_x(s, 1), BUTTON_Y, TRUE, m->loop_mode, accent, buttons);
    }
}

static void panel_header(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                         unsigned accent)
{
    const gboolean calendar = s->page == PAGE_CALENDAR;
    text(layout, cr, "‹  Quay lại", 18, 22, 82, 12, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_LEFT, accent, 1);
    text(layout, cr, calendar ? "Lịch" : "Khay tệp", 100, 22, s->width - 200,
         14, PANGO_WEIGHT_BOLD, PANGO_ALIGN_CENTER, 0xf4efe6, 1);
    if (calendar ? !s->no_file_shelf : !s->no_calendar)
        text(layout, cr, calendar ? "Khay tệp ›" : "Lịch ›", s->width - 100, 22, 82,
             12, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_RIGHT, accent, 1);
}

enum {
    NOTCH_PAD = 20, NOTCH_HEADER = 40,
    NOTCH_COVER_X = 28, NOTCH_COVER_Y = 58, NOTCH_COVER_SIZE = 128,
    NOTCH_DETAILS_X = 176, NOTCH_DETAILS_END = 402, NOTCH_CALENDAR_X = 422,
    NOTCH_SEEK_Y = 119, NOTCH_SEEK_LABEL_Y = 138, NOTCH_VOLUME_Y = 140,
    NOTCH_BRIGHTNESS_Y = 173,
    NOTCH_TRANSPORT_Y = 168, NOTCH_TRANSPORT_STEP = 60,
    NOTCH_COMPACT_BUTTON_INSET = 30
};

static double notch_page_progress(const IslandScene *s)
{
    if (!s->notch || s->previous_page == s->page || !isfinite(s->page_progress))
        return 1;
    return ease(0, 1, s->page_progress);
}

static guint page_position(const IslandScene *s, IslandPage page)
{
    for (guint i = 0; i < G_N_ELEMENTS(default_pages); ++i)
        if (island_view_page_at(s, i) == page)
            return i;
    return 0;
}

static double notch_page_direction(const IslandScene *s)
{
    return page_position(s, s->page) > page_position(s, s->previous_page) ? 1 : -1;
}

double island_view_page_offset(const IslandScene *s)
{
    return s->notch ? notch_page_direction(s) * 18 * (1 - notch_page_progress(s)) : 0;
}

static double notch_header_alpha(const IslandScene *s)
{
    return expanded_alpha(s) * ease(40, 56, s->height) * ease(275, 375, s->width);
}

static gboolean notch_battery_visible(const IslandScene *s)
{
    return s->show_battery && s->battery_percent >= 0 && s->battery_percent <= 100;
}

static double notch_gear_x(const IslandScene *s)
{
    return s->width - (notch_battery_visible(s) ? 106 : 36);
}

static double notch_mic_x(const IslandScene *s)
{
    return notch_gear_x(s) - 34;
}

static double notch_speaker_x(const IslandScene *s)
{
    return notch_gear_x(s) - ((s->demo_media || s->audio.has_input) ? 68 : 34);
}

static double notch_home_header_edge(const IslandScene *s)
{
    return home_header(s).last + header_slot_half(s);
}

static double notch_nav_alpha(const IslandScene *s)
{
    double right = notch_gear_x(s);
    if (s->page == PAGE_HOME) {
        if (s->demo_media || s->audio.has_output)
            right = notch_speaker_x(s);
        else if (s->audio.has_input)
            right = notch_mic_x(s);
    }
    const double space = right - NOTCH_HEADER_HIT - notch_home_header_edge(s);
    return notch_header_alpha(s) * ease(0, 12, space);
}

static double home_shortcut_alpha(const IslandScene *s)
{
    if (s->app_name || s->sources_open || s->time_open)
        return 0;
    if (s->notch)
        return notch_nav_alpha(s);
    if (s->system_notice && !audio_notice(s))
        return 0;
    return expanded_alpha(s) * ease(238, 290, s->width) * ease(44, 58, s->height);
}

static gboolean notch_slider_covers_slot(const IslandScene *s, double center);

static gboolean home_slot_hit(const IslandScene *s, HeaderSlot slot, double x, double y)
{
    const double center = home_header(s).x[slot];
    const double dx = x - s->x - center;
    const double half = header_slot_half(s);
    return center && !notch_slider_covers_slot(s, center) &&
        home_shortcut_alpha(s) >= .5 && island_view_contains(s, x, y) &&
        dx >= -half && dx < half && fabs(y - s->y - home_header_y(s)) <= 14;
}

static double notch_header_volume_end(const IslandScene *s)
{
    return notch_speaker_x(s) - 23;
}

static gboolean notch_media_home(const IslandScene *s)
{
    return s->demo_media || s->media.has_player;
}

static gboolean notch_header_has_volume(const IslandScene *s)
{
    return s->demo_media || (s->media.has_player && s->audio.has_output);
}

enum {
    NOTCH_SLIDER_GAP = 8, NOTCH_MIN_VOLUME_WIDTH = 38, NOTCH_SLIDER_MIN_LEFT = 108
};

static double notch_slider_left(const IslandScene *s)
{
    return fmax(NOTCH_SLIDER_MIN_LEFT, notch_home_header_edge(s) + NOTCH_SLIDER_GAP);
}

static gboolean notch_header_brightness(const IslandScene *s, BrightnessControl *b)
{
    if (!s->has_brightness || !notch_media_home(s))
        return FALSE;
    const double left = notch_slider_left(s);
    const double min_right = left + BRIGHTNESS_MIN_WIDTH;
    double right;
    if (notch_header_has_volume(s)) {
        const double volume_end = notch_header_volume_end(s);
        if (min_right + NOTCH_SLIDER_GAP + NOTCH_MIN_VOLUME_WIDTH > volume_end)
            return FALSE;
        right = fmax(min_right, volume_end - 80 - NOTCH_SLIDER_GAP);
    } else {
        right = notch_gear_x(s) - (s->audio.has_input ? 53 : 19);
        if (right < min_right)
            return FALSE;
    }
    *b = (BrightnessControl){fmax(left, right - BRIGHTNESS_WIDTH),
                              right, NOTCH_HEADER_Y};
    return TRUE;
}

static double notch_header_volume_start(const IslandScene *s)
{
    BrightnessControl b;
    if (notch_header_has_volume(s) && notch_header_brightness(s, &b))
        return b.right + NOTCH_SLIDER_GAP;
    return fmax(notch_speaker_x(s) - 103, notch_slider_left(s));
}

static gboolean notch_header_volume_visible(const IslandScene *s)
{
    const double start = notch_header_volume_start(s);
    return notch_header_has_volume(s) && notch_header_volume_end(s) - start >= NOTCH_MIN_VOLUME_WIDTH;
}

static double notch_details_end(const IslandScene *s)
{
    return fmin(NOTCH_DETAILS_END, s->width - 28);
}

static double notch_idle_source_alpha(const IslandScene *s)
{
    return idle_source_alpha(s) * ease(165, 190, notch_details_end(s) - NOTCH_DETAILS_X);
}

static BrightnessControl notch_idle_brightness(const IslandScene *s)
{
    return (BrightnessControl){NOTCH_DETAILS_X, notch_details_end(s), NOTCH_BRIGHTNESS_Y};
}

static gboolean notch_media_brightness_below(const IslandScene *s, BrightnessControl *b)
{
    if (!s->has_brightness || !notch_media_home(s) ||
        notch_header_brightness(s, b) || notch_details_end(s) - NOTCH_DETAILS_X < BRIGHTNESS_MIN_WIDTH)
        return FALSE;
    *b = (BrightnessControl){NOTCH_DETAILS_X, notch_details_end(s), 193};
    return TRUE;
}

static double notch_calendar_end(const IslandScene *s)
{
    return s->width - 28;
}

static double notch_calendar_alpha(const IslandScene *s)
{
    return island_view_page_enabled(s, PAGE_CALENDAR) * expanded_alpha(s) *
        ease(550, 640, s->width);
}

static gboolean notch_header_hit(const IslandScene *s, double x, double y, double cx)
{
    return s->notch && notch_header_alpha(s) >= .5 && island_view_contains(s, x, y) &&
        fabs(x - s->x - cx) <= NOTCH_HEADER_HIT &&
        fabs(y - s->y - NOTCH_HEADER_Y) <= NOTCH_HEADER_HIT;
}

gboolean island_view_settings_hit(const IslandScene *s, double x, double y)
{
    return !s->app_name && !s->sources_open && !s->time_open &&
           notch_header_hit(s, x, y, notch_gear_x(s));
}

gboolean island_view_control_hit(const IslandScene *s, double x, double y)
{
    return s->expansion >= .85 && home_slot_hit(s, HEADER_CONTROL, x, y);
}

gboolean island_view_shelf_hit(const IslandScene *s, double x, double y)
{
    return s->expansion >= .85 && s->page == PAGE_HOME && home_slot_hit(s, HEADER_SHELF, x, y);
}

gboolean island_view_quick_hit(const IslandScene *s, double x, double y)
{
    return s->expansion >= .85 && home_slot_hit(s, HEADER_QUICK, x, y);
}

static const cairo_rectangle_t quick_back = {18, 8, 82, 28};

static gboolean rect_hit(cairo_rectangle_t r, double x, double y)
{
    return r.width > 0 && r.height > 0 && x >= r.x && x < r.x + r.width &&
           y >= r.y && y < r.y + r.height;
}

gboolean island_view_nav_hit(const IslandScene *s, double x, double y, IslandPage *page)
{
    if (s->app_name || s->sources_open || s->time_open)
        return FALSE;
    IslandPage target;
    if ((s->notch && home_slot_hit(s, HEADER_HOME, x, y)) ||
        (!s->notch && expanded_alpha(s) >= .5 && island_view_contains(s, x, y) &&
         ((s->notification_center && s->page == PAGE_NOTIFICATIONS &&
           x - s->x < 100 && y - s->y < 40) ||
          (s->page == PAGE_QUICK && rect_hit(quick_back, x - s->x, y - s->y)))))
        target = PAGE_HOME;
    else if (s->notch && home_slot_hit(s, HEADER_SHELF, x, y))
        target = PAGE_SHELF;
    else if (s->notch && s->page == PAGE_HOME && notch_calendar_alpha(s) >= .5 &&
             notch_page_progress(s) >= .12 && island_view_contains(s, x, y) &&
             x - s->x - island_view_page_offset(s) >= NOTCH_CALENDAR_X &&
             x - s->x - island_view_page_offset(s) <= notch_calendar_end(s) &&
             y - s->y >= NOTCH_COVER_Y && y - s->y <= 188)
        target = PAGE_CALENDAR;
    else
        return FALSE;
    if (page)
        *page = target;
    return TRUE;
}

static void notch_nav_mark(cairo_t *cr, IslandPage page, double x, double y,
                           unsigned color, double alpha)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    ink(cr, color, alpha);
    cairo_set_line_width(cr, 1.45);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    if (page == PAGE_HOME) {
        cairo_move_to(cr, -7, -.8);
        cairo_line_to(cr, 0, -6.8);
        cairo_line_to(cr, 7, -.8);
        cairo_move_to(cr, -5.2, -2.3);
        cairo_line_to(cr, -5.2, 6);
        cairo_line_to(cr, -1.7, 6);
        cairo_line_to(cr, -1.7, 1.5);
        cairo_line_to(cr, 1.7, 1.5);
        cairo_line_to(cr, 1.7, 6);
        cairo_line_to(cr, 5.2, 6);
        cairo_line_to(cr, 5.2, -2.3);
    } else if (page == PAGE_SHELF) {
        cairo_move_to(cr, -7, -5);
        cairo_line_to(cr, -1.5, -5);
        cairo_line_to(cr, .5, -3);
        cairo_line_to(cr, 7, -3);
        cairo_line_to(cr, 7, 5.5);
        cairo_line_to(cr, -7, 5.5);
        cairo_close_path(cr);
    } else {
        rounded(cr, -7, -5.3, 14, 11.8, 2);
        cairo_move_to(cr, -7, -1.5);
        cairo_line_to(cr, 7, -1.5);
        for (int side = -1; side <= 1; side += 2) {
            cairo_move_to(cr, side * 3.5, -7);
            cairo_line_to(cr, side * 3.5, -3.7);
        }
    }
    cairo_stroke(cr);
    if (page == PAGE_CALENDAR)
        dot(cr, 2.5, 2.5, 1.1);
    cairo_restore(cr);
}

static void notch_battery(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                          double alpha)
{
    const double x = s->width - 49, cy = NOTCH_HEADER_Y;
    const unsigned color = s->on_ac ? 0x69df85 : s->battery_percent <= 15 ? 0xff8a80 : 0xc0c4c2;
    char level[8];
    g_snprintf(level, sizeof level, "%d%%", s->battery_percent);
    text(layout, cr, level, x - 35, cy, 30, 11, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_RIGHT, 0xe8ebe8, alpha);
    ink(cr, color, alpha * .8);
    cairo_set_line_width(cr, 1.2);
    rounded(cr, x, cy - 5, 20, 10, 2.4);
    cairo_stroke(cr);
    rounded(cr, x + 21, cy - 1.8, 1.4, 3.6, .7);
    cairo_fill(cr);
    ink(cr, color, alpha);
    if (s->battery_percent > 0) {
        rounded(cr, x + 2, cy - 3, 16 * (s->on_ac ? 1 : s->battery_percent / 100.0), 6, 1);
        cairo_fill(cr);
    }
    if (s->on_ac) {
        ink(cr, s->battery_percent > 0 ? 0x14261a : color, alpha);
        cairo_move_to(cr, x + 11, cy - 4);
        cairo_line_to(cr, x + 7.1, cy + .6);
        cairo_line_to(cr, x + 9.5, cy + .6);
        cairo_line_to(cr, x + 9, cy + 4);
        cairo_line_to(cr, x + 12.9, cy - .6);
        cairo_line_to(cr, x + 10.5, cy - .6);
        cairo_close_path(cr);
        cairo_fill(cr);
    }
}

static void notch_gear(cairo_t *cr, double x, double y, double alpha)
{
    ink(cr, 0xe8ebe9, alpha);
    cairo_set_line_width(cr, 1.4);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    for (int i = 0; i < 24; ++i) {
        const double a = (i + .5) * G_PI / 12;
        const double r = i % 3 == 0 ? 5.3 : 7.1;
        if (i == 0)
            cairo_move_to(cr, x + cos(a) * r, y + sin(a) * r);
        else
            cairo_line_to(cr, x + cos(a) * r, y + sin(a) * r);
    }
    cairo_close_path(cr);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x, y, 2.55, 0, 2 * G_PI);
    cairo_stroke(cr);
}

static void notch_volume_track(cairo_t *cr, double start, double end, double cy,
                               double level, unsigned color, double alpha)
{
    const double span = end - start;
    ink(cr, 0xffffff, .19 * alpha);
    rounded(cr, start, cy - 1.5, span, 3, 1.5);
    cairo_fill(cr);
    if (!isfinite(level) || level < 0)
        return;
    const double fill = span * fmin(level, 1);
    ink(cr, color, alpha);
    if (fill > 0) {
        rounded(cr, start, cy - 1.5, fill, 3, 1.5);
        cairo_fill(cr);
    }
    dot(cr, start + fill, cy, 3);
}

enum {
    SLIDER_VOLUME = 1, SLIDER_BRIGHTNESS = 2,
    SLIDER_ICON_HALF = 14, SLIDER_LABEL_WIDTH = 34, SLIDER_PREFIX = 46,
    SLIDER_MIN_TRACK = 22, NOTCH_INLINE_TRACK = 64, NOTCH_INLINE_INSET = 19
};

typedef struct {
    double volume, sun, y; /* Local icon centers; 0 means no icon. */
    double start, end, left, right, half;
} AutoSliders;

static AutoSliders auto_sliders(const IslandScene *s)
{
    AutoSliders a = {0};
    if (!s->auto_sliders || s->page != PAGE_HOME || s->app_name || s->sources_open ||
        s->time_open || (!s->notch && s->system_notice && !audio_notice(s)))
        return a;

    const gboolean output = s->demo_media || s->audio.has_output;
    const gboolean input = s->demo_media || s->audio.has_input;
    double left, right;
    if (s->notch) {
        const double first = notch_slider_left(s) + SLIDER_ICON_HALF;
        const double speaker = notch_speaker_x(s);
        const double sun = speaker - (output ? 34 : 0);
        a.y = NOTCH_HEADER_Y;
        if (output && speaker >= first)
            a.volume = speaker;
        if (s->has_brightness && sun >= first)
            a.sun = sun;
        return a;
    } else {
        if (s->width < AUDIO_MIN_WIDTH)
            return a;
        left = OUTPUT_X;
        right = s->width - OUTPUT_X - AUDIO_ICON_WIDTH / 2 - (input ? 34 : 0);
        a.y = audio_y(s);
    }
    if (output)
        a.volume = right;
    if (s->has_brightness) {
        /* Leave a separate pill to the left of each stationary icon. */
        a.sun = output ? floor((left + right - 19) / 2) : right;
    }
    return a;
}

static double auto_slider_x(AutoSliders a, int kind)
{
    return kind == SLIDER_VOLUME ? a.volume : kind == SLIDER_BRIGHTNESS ? a.sun : 0;
}

static AutoSliders auto_slider_rail(const IslandScene *s, AutoSliders a, int kind)
{
    const double anchor = auto_slider_x(a, kind);
    if (!anchor)
        return a;
    if (s->notch) {
        a.end = anchor - NOTCH_INLINE_INSET;
        a.right = anchor + SLIDER_ICON_HALF;
        const double clock_right = s->width / 2 + 30;
        a.left = fmax(clock_right, a.end - SLIDER_PREFIX - 96);
        a.half = 11;
        if (a.end - a.left - SLIDER_PREFIX < SLIDER_MIN_TRACK) {
            /* At 440 the whole row cannot fit to the right of the clock.
             * Stay on the icon row, above the clock ink, and give up only
             * the shortcut slots that the pill actually reaches. */
            a.left = fmax(NOTCH_SLIDER_MIN_LEFT, a.end - SLIDER_PREFIX - NOTCH_INLINE_TRACK);
            a.half = 8;
        }
        a.start = a.left + SLIDER_PREFIX;
    } else {
        double left = kind == SLIDER_VOLUME && a.sun ? a.sun + 19 : OUTPUT_X;
        a.end = anchor - 28;
        a.start = fmax(left + SLIDER_PREFIX, a.end - 96);
        a.left = a.start - SLIDER_PREFIX;
        a.right = a.end + 9;
        a.half = 13;
    }
    return a;
}

static double auto_slider_progress(const IslandScene *s)
{
    return isfinite(s->slider_progress) ? CLAMP(s->slider_progress, 0.0, 1.0) : 0;
}

static double slider_reveal_left(const IslandScene *s, AutoSliders a, double p)
{
    const double collapsed = s->notch ? a.right - 2 * SLIDER_ICON_HALF : a.right;
    return between(collapsed, a.left, p);
}

static gboolean auto_slider_has_rail(AutoSliders a)
{
    return a.end - a.start >= SLIDER_MIN_TRACK;
}

static gboolean notch_slider_covers_slot(const IslandScene *s, double center)
{
    if (!s->notch || !s->auto_sliders || !s->slider_kind || !center)
        return FALSE;
    const double p = auto_slider_progress(s);
    const AutoSliders a = auto_slider_rail(s, auto_sliders(s), s->slider_kind);
    const double half = header_slot_half(s);
    return p > 0 && auto_slider_has_rail(a) &&
        center + half > slider_reveal_left(s, a, p) && center - half < a.right;
}

static gboolean notch_slider_displaces_sun(const IslandScene *s, AutoSliders a)
{
    if (!s->notch || s->slider_kind != SLIDER_VOLUME || !a.sun)
        return FALSE;
    const AutoSliders rail = auto_slider_rail(s, a, SLIDER_VOLUME);
    return auto_slider_has_rail(rail) && a.sun + SLIDER_ICON_HALF > rail.left;
}

static void draw_auto_slider_pill(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                                  AutoSliders a, unsigned accent, gboolean muted,
                                  double alpha, double progress)
{
    if (!auto_slider_has_rail(a) || progress <= 0)
        return;
    const gboolean brightness = s->slider_kind == SLIDER_BRIGHTNESS;
    const double level = brightness ? CLAMP(s->screen_percent, 0, 100) / 100.0 :
                         s->demo_media ? .65 : s->audio.output_volume;
    const double left = slider_reveal_left(s, a, progress);
    const unsigned color = !brightness && muted ? 0x969c98 : accent;
    cairo_save(cr);
    rounded(cr, left, a.y - a.half, a.right - left, 2 * a.half, a.half);
    ink(cr, 0x25282c, alpha * progress);
    cairo_fill_preserve(cr);
    cairo_clip(cr);
    ink(cr, color, .085 * alpha * progress);
    cairo_paint(cr);
    notch_volume_track(cr, a.start, a.end, a.y, level, color, alpha * ease(0, .5, progress));

    char percent[24] = "—";
    if (isfinite(level) && level >= 0)
        g_snprintf(percent, sizeof percent, "%.0f%%", level * 100);
    text(layout, cr, percent, a.left + 4, a.y,
         SLIDER_LABEL_WIDTH, 10.5, PANGO_WEIGHT_BOLD, PANGO_ALIGN_CENTER,
         0xf4f7f8, alpha * ease(.7, 1, progress));
    cairo_restore(cr);
}

static void draw_auto_sliders(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                              unsigned accent, double alpha)
{
    const AutoSliders a = auto_sliders(s);
    const gboolean muted = !s->demo_media && s->audio.output_muted;
    const double progress = auto_slider_progress(s);
    const AutoSliders rail = auto_slider_rail(s, a, s->slider_kind);
    /* Notch joins the pill to the icon without covering its ink. Island
     * keeps its existing separate pill and icon buttons. */
    if (s->notch)
        draw_auto_slider_pill(layout, cr, s, rail, accent, muted, alpha, progress);
    if (a.volume) {
        if (!s->notch) {
            ink(cr, 0xffffff, .075 * alpha);
            rounded(cr, a.volume - AUDIO_ICON_WIDTH / 2, a.y - 13, AUDIO_ICON_WIDTH, 26, 13);
            cairo_fill(cr);
        }
        audio_mark(cr, a.volume, a.y, FALSE, muted, muted ? 0x858785 : 0xbec2bf, alpha);
    }
    if (a.sun) {
        if (!s->notch) {
            ink(cr, accent, .075 * alpha);
            rounded(cr, a.sun - AUDIO_ICON_WIDTH / 2, a.y - 13, AUDIO_ICON_WIDTH, 26, 13);
            cairo_fill(cr);
        }
        const double sun_alpha = notch_slider_displaces_sun(s, a) ? 1 - ease(0, .09, progress) : 1;
        if (sun_alpha > 0)
            sun_mark(cr, a.sun, a.y, accent, alpha * sun_alpha);
    }
    if (!s->notch)
        draw_auto_slider_pill(layout, cr, s, rail, accent, muted, alpha, progress);
}

static void time_clock_mark(cairo_t *cr, double x, double y, double radius,
                            unsigned accent, double alpha)
{
    ink(cr, accent, alpha);
    cairo_set_line_width(cr, 1.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x, y, radius, 0, 2 * G_PI);
    cairo_move_to(cr, x, y - radius * .58);
    cairo_line_to(cr, x, y);
    cairo_line_to(cr, x + radius * .53, y + radius * .23);
    cairo_stroke(cr);
}

static void draw_home_shortcuts(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                                HomeHeader row, unsigned accent)
{
    const double alpha = home_shortcut_alpha(s);
    if (alpha <= 0)
        return;
    for (int i = HEADER_TIME; i < HEADER_COUNT; ++i)
        if (notch_slider_covers_slot(s, row.x[i]))
            row.x[i] = 0;
    const double y = home_header_y(s);
    if (row.x[HEADER_TIME])
        time_clock_mark(cr, row.x[HEADER_TIME], y, 6.5, accent, alpha);
    if (row.x[HEADER_SHELF]) {
        const double x = row.x[HEADER_SHELF];
        notch_nav_mark(cr, PAGE_SHELF, x, y, s->notch ? 0xc8d0cb : accent, alpha);
        if (s->panel->count) {
            ink(cr, accent, alpha);
            dot(cr, x + 10, y - 6, 2);
        }
    }
    if (row.x[HEADER_BELL]) {
        const double x = row.x[HEADER_BELL];
        cairo_save(cr);
        cairo_translate(cr, x, y);
        cairo_scale(cr, .8, .8);
        bell_mark(cr, 0xc8d0cb, alpha);
        cairo_restore(cr);
        if (s->notice_unread > 0) {
            char count[3];
            const int unread = MIN(s->notice_unread, 32);
            g_snprintf(count, sizeof count, "%d", unread);
            const double width = unread > 9 ? 13 : 10;
            const double left = x + 12.5 - width;
            ink(cr, accent, alpha);
            rounded(cr, left, y - 12.5, width, 10, 5);
            cairo_fill(cr);
            text(layout, cr, count, left, y - 7.5, width, 8, PANGO_WEIGHT_BOLD,
                 PANGO_ALIGN_CENTER, 0x111a18, alpha);
        }
    }
    if (row.x[HEADER_QUICK]) {
        ink(cr, accent, alpha);
        for (int i = 0; i < 4; i++) {
            rounded(cr, row.x[HEADER_QUICK] - 7 + 8 * (i % 2), y - 7 + 8 * (i / 2), 6, 6, 2);
            cairo_fill(cr);
        }
    }
    if (row.x[HEADER_CONTROL]) {
        const double x = row.x[HEADER_CONTROL];
        cairo_save(cr);
        cairo_set_line_width(cr, 1.4);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        ink(cr, 0xc8d0cb, alpha);
        for (int i = -1; i <= 1; ++i) {
            const double rail = y + i * 5;
            const double knob = x + (i == 0 ? 3 : -3);
            cairo_move_to(cr, x - 7, rail);
            cairo_line_to(cr, knob - 1.8, rail);
            cairo_move_to(cr, knob + 1.8, rail);
            cairo_line_to(cr, x + 7, rail);
            cairo_move_to(cr, knob, rail - 1.55);
            cairo_line_to(cr, knob, rail + 1.55);
        }
        cairo_stroke(cr);
        cairo_restore(cr);
    }
}

static void notch_header(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                         unsigned accent)
{
    const double alpha = notch_header_alpha(s);
    if (alpha <= 0)
        return;
    const HomeHeader row = home_header(s);
    const double nav = notch_nav_alpha(s);
    if (nav > 0) {
        notch_nav_mark(cr, PAGE_HOME, row.x[HEADER_HOME], NOTCH_HEADER_Y,
                       s->page == PAGE_HOME ? 0xffffff : 0x858785, nav);
        if (s->page != PAGE_HOME && row.x[HEADER_SHELF]) {
            const double x = row.x[HEADER_SHELF];
            notch_nav_mark(cr, PAGE_SHELF, x, NOTCH_HEADER_Y,
                           s->page == PAGE_SHELF ? 0xffffff : 0x858785, nav);
            if (s->panel->count) {
                ink(cr, accent, nav);
                dot(cr, x + 10, NOTCH_HEADER_Y - 6, 2);
            }
        }
    }
    if (s->page == PAGE_HOME) {
        draw_home_shortcuts(layout, cr, s, row, accent);
        if (s->auto_sliders) {
            draw_auto_sliders(layout, cr, s, accent, alpha);
        } else {
            BrightnessControl b;
            if (notch_header_brightness(s, &b))
                draw_brightness(layout, cr, s, b, accent, alpha);
            if (notch_header_volume_visible(s))
                notch_volume_track(cr, notch_header_volume_start(s), notch_header_volume_end(s),
                                   NOTCH_HEADER_Y, s->demo_media ? .65 : s->audio.output_volume,
                                   s->audio.output_muted ? 0x858785 : 0xbec2bf, alpha);
            if (s->demo_media || s->audio.has_output)
                audio_mark(cr, notch_speaker_x(s), NOTCH_HEADER_Y, FALSE, s->audio.output_muted,
                           s->audio.output_muted ? 0x858785 : 0xbec2bf, alpha);
        }
        if (s->demo_media || s->audio.has_input)
            audio_mark(cr, notch_mic_x(s), NOTCH_HEADER_Y, TRUE,
                       s->demo_media || s->audio.input_muted,
                       s->demo_media || s->audio.input_muted ? 0x858785 : 0xbec2bf, alpha);
    }
    notch_gear(cr, notch_gear_x(s), NOTCH_HEADER_Y, alpha);
    if (notch_battery_visible(s))
        notch_battery(layout, cr, s, alpha);
}

enum {
    NOTICE_CLEAR_Y = 56, NOTICE_CLEAR_WIDTH = 65, NOTICE_CLEAR_HALF = 13,
    NOTICE_ROW_TOP = 86, NOTICE_ROW_HEIGHT = 44, NOTICE_ROW_STEP = 47,
    NOTICE_FOOT_Y = 238, NOTICE_FOOT_HALF = 11, NOTICE_PAGE_BUTTON = 32,
    NOTICE_DELETE_WIDTH = 30
};

typedef struct {
    double left, right;
    int count, offset, shown;
    gboolean previous, next;
} NoticeList;

static NoticeList notice_list(const IslandScene *s)
{
    NoticeList list = {
        .left = s->notch ? 28 : LIVE_PAD,
        .right = s->width - (s->notch ? 28 : LIVE_PAD),
        .count = MAX(0, s->notice_count),
    };
    list.offset = MAX(0, s->notice_offset);
    if (list.count && list.offset < list.count) {
        list.shown = s->notices ? MIN(ISLAND_NOTICE_ROWS, list.count - list.offset) : 0;
        list.previous = list.offset > 0;
        list.next = list.count - list.offset > ISLAND_NOTICE_ROWS;
    }
    return list;
}

static double notice_page_alpha(const IslandScene *s)
{
    return expanded_alpha(s) * ease(55, 76, s->height) * ease(220, 300, s->width);
}

static double notice_row_alpha(const IslandScene *s, double top)
{
    return ease(top + NOTICE_ROW_HEIGHT, top + NOTICE_ROW_HEIGHT + 10, s->height);
}

int island_view_notice_hit(const IslandScene *s, double x, double y)
{
    if (!s->notification_center || s->app_name || !island_view_contains(s, x, y))
        return 0;
    if (s->page == PAGE_HOME)
        return home_slot_hit(s, HEADER_BELL, x, y) ? 1 : 0;
    x -= s->x;
    y -= s->y;
    const double alpha = notice_page_alpha(s) * notch_page_progress(s);
    if (s->page != PAGE_NOTIFICATIONS || alpha < .12)
        return 0;
    const NoticeList list = notice_list(s);
    x -= island_view_page_offset(s);
    if (x < list.left || x > list.right)
        return 0;
    if (list.count && x >= list.right - NOTICE_CLEAR_WIDTH &&
        fabs(y - NOTICE_CLEAR_Y) <= NOTICE_CLEAR_HALF)
        return 2;
    if (s->height >= NOTICE_FOOT_Y + NOTICE_FOOT_HALF && fabs(y - NOTICE_FOOT_Y) <= NOTICE_FOOT_HALF) {
        if (list.previous && x <= list.left + NOTICE_PAGE_BUTTON)
            return 3;
        if (list.next && x >= list.right - NOTICE_PAGE_BUTTON)
            return 4;
    }
    for (int i = 0; i < list.shown; ++i) {
        const double top = NOTICE_ROW_TOP + i * NOTICE_ROW_STEP;
        if (y >= top && y < top + NOTICE_ROW_HEIGHT && alpha * notice_row_alpha(s, top) >= .12)
            return (x >= list.right - NOTICE_DELETE_WIDTH ? 20 : 10) + i;
    }
    return 0;
}

static void notice_key(cairo_t *cr, double x, double y, double width, double height,
                       unsigned color, double alpha)
{
    ink(cr, color, alpha);
    rounded(cr, x, y, width, height, 8);
    cairo_fill(cr);
}

static void notice_row(PangoLayout *layout, cairo_t *cr, const IslandNoticeRow *row,
                       NoticeList g, double top, unsigned accent, double alpha)
{
    const double cy = top + NOTICE_ROW_HEIGHT / 2;
    ink(cr, row->unread ? accent : 0xffffff, (row->unread ? .11 : .055) * alpha);
    rounded(cr, g.left, top, g.right - g.left, NOTICE_ROW_HEIGHT, 9);
    cairo_fill_preserve(cr);
    ink(cr, row->unread ? accent : 0xffffff, (row->unread ? .34 : .075) * alpha);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    cairo_push_group(cr);
    app_banner_icon(cr, row->icon, g.left + 9, cy, 28, accent);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, alpha);
    if (row->unread) {
        ink(cr, accent, alpha);
        dot(cr, g.left + 35, cy - 13, 3);
    }

    const double content = g.left + 47;
    const double content_end = g.right - (row->action ? 79 : 37);
    const double span = content_end - content;
    const gboolean timed = row->time && *row->time;
    const double time_width = timed ? fmin(96, span * .36) : 0;
    text(layout, cr, row->app && *row->app ? row->app : "Ứng dụng", content, top + 8,
         span - (timed ? time_width + 6 : 0), 10, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT,
         row->unread ? accent : 0xc2ccc6, alpha);
    if (timed)
        text(layout, cr, row->time, content_end - time_width, top + 8, time_width, 10,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_RIGHT, 0xaeb9b4, alpha);
    const gboolean has_title = row->title && *row->title;
    const gboolean has_body = row->body && *row->body;
    if (has_title)
        text(layout, cr, row->title, content, top + (has_body ? 22 : 27), span, 12,
             PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xf4efe6, alpha);
    if (has_body || (!row->title && !row->body))
        text(layout, cr, has_body ? row->body : "Nội dung đã ẩn", content,
             top + (has_title ? 35 : 27), span, 11, PANGO_WEIGHT_NORMAL, PANGO_ALIGN_LEFT,
             0xc3cdc8, alpha);

    if (row->action) {
        const double x = g.right - 72;
        notice_key(cr, x, cy - 10, 36, 20, accent, .13 * alpha);
        text(layout, cr, "Mở", x, cy, 36, 11, PANGO_WEIGHT_SEMIBOLD,
             PANGO_ALIGN_CENTER, accent, alpha);
    }
    const double cross = g.right - NOTICE_DELETE_WIDTH / 2;
    notice_key(cr, cross - 11, cy - 11, 22, 22, 0xffffff, .06 * alpha);
    cairo_save(cr);
    ink(cr, 0xc3cdc8, alpha);
    cairo_set_line_width(cr, 1.3);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, cross - 3.5, cy - 3.5);
    cairo_line_to(cr, cross + 3.5, cy + 3.5);
    cairo_move_to(cr, cross + 3.5, cy - 3.5);
    cairo_line_to(cr, cross - 3.5, cy + 3.5);
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void notice_page(PangoLayout *layout, cairo_t *cr, const IslandScene *s, unsigned accent)
{
    const double alpha = notice_page_alpha(s);
    if (alpha <= 0)
        return;
    const NoticeList g = notice_list(s);
    const double span = g.right - g.left;
    const double heading_y = NOTICE_CLEAR_Y - 1;
    char count[80], range[48];
    if (!s->notch)
        text(layout, cr, "‹  Quay lại", 18, 22, 82, 12, PANGO_WEIGHT_SEMIBOLD,
             PANGO_ALIGN_LEFT, accent, alpha);
    text(layout, cr, "Thông báo", g.left, heading_y, span - (g.count ? 90 : 0), 18,
         PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xf4efe6, alpha);
    if (g.count) {
        g_snprintf(count, sizeof count, "%d thông báo  ·  %d chưa đọc", g.count,
                   CLAMP(s->notice_unread, 0, g.count));
        text(layout, cr, count, g.left, 73, span - 84, 10, PANGO_WEIGHT_MEDIUM,
             PANGO_ALIGN_LEFT, 0xafbcb6, alpha);
        notice_key(cr, g.right - NOTICE_CLEAR_WIDTH, NOTICE_CLEAR_Y - NOTICE_CLEAR_HALF,
                   NOTICE_CLEAR_WIDTH, 2 * NOTICE_CLEAR_HALF, 0xffffff, .095 * alpha);
        text(layout, cr, "Xóa hết", g.right - NOTICE_CLEAR_WIDTH, NOTICE_CLEAR_Y,
             NOTICE_CLEAR_WIDTH, 11, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, 0xf4efe6, alpha);
    } else {
        const double detail = alpha * ease(155, 185, s->height);
        cairo_push_group(cr);
        app_banner_icon(cr, NULL, s->width / 2 - 19, 126, 38, accent);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, detail);
        text(layout, cr, "Chưa có thông báo", g.left, 164, span, 13, PANGO_WEIGHT_SEMIBOLD,
             PANGO_ALIGN_CENTER, 0xf4efe6, detail);
        text(layout, cr, "Thông báo mới sẽ xuất hiện ở đây.", g.left, 184, span, 11,
             PANGO_WEIGHT_NORMAL, PANGO_ALIGN_CENTER, 0xafbcb6, detail);
    }
    for (int i = 0; i < g.shown; ++i) {
        const double top = NOTICE_ROW_TOP + i * NOTICE_ROW_STEP;
        const double opacity = alpha * notice_row_alpha(s, top);
        if (opacity > 0)
            notice_row(layout, cr, &s->notices[i], g, top, accent, opacity);
    }
    if (g.shown && s->height >= NOTICE_FOOT_Y + NOTICE_FOOT_HALF) {
        g_snprintf(range, sizeof range, "%d–%d / %d", g.offset + 1, g.offset + g.shown, g.count);
        text(layout, cr, range, g.left + NOTICE_PAGE_BUTTON, NOTICE_FOOT_Y,
             span - 2 * NOTICE_PAGE_BUTTON, 11, PANGO_WEIGHT_MEDIUM,
             PANGO_ALIGN_CENTER, 0xafbcb6, alpha);
        for (int direction = -1; direction <= 1; direction += 2) {
            if (!(direction < 0 ? g.previous : g.next))
                continue;
            const double left = direction < 0 ? g.left : g.right - NOTICE_PAGE_BUTTON;
            notice_key(cr, left, NOTICE_FOOT_Y - NOTICE_FOOT_HALF,
                       NOTICE_PAGE_BUTTON, 2 * NOTICE_FOOT_HALF, accent, .12 * alpha);
            cairo_save(cr);
            ink(cr, accent, alpha);
            cairo_set_line_width(cr, 1.5);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            arrow_tip(cr, left + NOTICE_PAGE_BUTTON / 2 + direction * 2, NOTICE_FOOT_Y, direction, 4);
            cairo_stroke(cr);
            cairo_restore(cr);
        }
    }
}

enum { SOURCE_BUTTON_WIDTH = 30, SOURCE_BUTTON_GAP = 5, SOURCE_BUTTON_HALF = 14 };

typedef struct {
    double left, right, title_y, row_top, row_height, row_step;
    double label_lift, detail_drop;
    int count, offset, shown;
    gboolean previous, next;
} SourceList;

static SourceList source_list(const IslandScene *s)
{
    SourceList g = {
        .left = s->notch ? 28 : LIVE_PAD,
        .right = s->width - (s->notch ? 28 : LIVE_PAD),
        .title_y = s->notch ? 59 : 64,
        .row_top = s->notch ? 80 : 88,
        .row_height = s->notch ? 35 : 42,
        .row_step = s->notch ? 39 : 50,
        .label_lift = s->notch ? 8 : 7,
        .detail_drop = s->notch ? 6 : 8,
        .count = !s->sources_loading && s->sources ? MAX(s->source_count, 0) : 0,
    };
    if (g.count) {
        g.offset = s->source_offset >= g.count ?
            ((g.count - 1) / ISLAND_SOURCE_ROWS) * ISLAND_SOURCE_ROWS :
            MAX(0, s->source_offset);
        g.shown = MIN(ISLAND_SOURCE_ROWS, g.count - g.offset);
        g.previous = g.offset > 0;
        g.next = g.count - g.offset > ISLAND_SOURCE_ROWS;
    }
    return g;
}

static double source_button_x(SourceList g, int slot)
{
    return g.right - SOURCE_BUTTON_WIDTH / 2 - slot * (SOURCE_BUTTON_WIDTH + SOURCE_BUTTON_GAP);
}

static double source_row_alpha(const IslandScene *s, SourceList g, int slot, double alpha)
{
    const double bottom = g.row_top + slot * g.row_step + g.row_height;
    return alpha * ease(bottom, bottom + 12, s->height);
}

static double source_list_alpha(const IslandScene *s)
{
    return expanded_alpha(s) * ease(74, 86, s->height) * ease(186, 236, s->width);
}

int island_view_source_hit(const IslandScene *s, double x, double y)
{
    if (s->app_name || !s->sources_open || s->time_open || s->page != PAGE_HOME ||
        !island_view_contains(s, x, y))
        return -1;
    const double alpha = source_list_alpha(s);
    if (alpha < .12)
        return -1;

    const SourceList g = source_list(s);
    x -= s->x;
    y -= s->y;
    if (fabs(y - g.title_y) <= SOURCE_BUTTON_HALF) {
        if (fabs(x - source_button_x(g, 0)) <= SOURCE_BUTTON_WIDTH / 2)
            return -2;
        if (g.previous && fabs(x - source_button_x(g, 2)) <= SOURCE_BUTTON_WIDTH / 2)
            return -3;
        if (g.next && fabs(x - source_button_x(g, 1)) <= SOURCE_BUTTON_WIDTH / 2)
            return -4;
    }
    if (x >= g.left && x <= g.right) {
        for (int i = 0; i < g.shown; ++i) {
            const double top = g.row_top + i * g.row_step;
            if (y >= top && y < top + g.row_height && source_row_alpha(s, g, i, alpha) >= .12)
                return g.offset + i;
        }
    }
    return -1;
}

static void source_list_button(cairo_t *cr, SourceList g, int slot, unsigned accent, double alpha)
{
    const double x = source_button_x(g, slot), y = g.title_y;
    ink(cr, slot ? accent : 0xffffff, (slot ? .13 : .095) * alpha);
    rounded(cr, x - SOURCE_BUTTON_WIDTH / 2, y - SOURCE_BUTTON_HALF,
            SOURCE_BUTTON_WIDTH, 2 * SOURCE_BUTTON_HALF, 8);
    cairo_fill(cr);
    cairo_save(cr);
    ink(cr, slot ? accent : 0xf4efe6, alpha);
    cairo_set_line_width(cr, 1.5);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    if (slot) {
        const int direction = slot == 1 ? 1 : -1;
        arrow_tip(cr, x + direction * 2, y, direction, 4);
    } else {
        cairo_move_to(cr, x - 4, y - 4);
        cairo_line_to(cr, x + 4, y + 4);
        cairo_move_to(cr, x + 4, y - 4);
        cairo_line_to(cr, x - 4, y + 4);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void source_list_row(PangoLayout *layout, cairo_t *cr, const IslandSourceRow *row,
                            SourceList g, double top, unsigned accent, double alpha)
{
    const double cy = top + g.row_height / 2;
    ink(cr, row->active ? accent : 0xffffff, (row->active ? .14 : .055) * alpha);
    rounded(cr, g.left, top, g.right - g.left, g.row_height, 9);
    cairo_fill_preserve(cr);
    ink(cr, row->active ? accent : 0xffffff, (row->active ? .42 : .075) * alpha);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    const double marker = g.left + 18;
    ink(cr, row->active ? accent : 0x939f9a, alpha * (row->active ? 1 : .6));
    if (row->active) {
        dot(cr, marker, cy, 7);
        cairo_save(cr);
        ink(cr, 0x101817, alpha);
        cairo_set_line_width(cr, 1.4);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_move_to(cr, marker - 3, cy);
        cairo_line_to(cr, marker - 1, cy + 2);
        cairo_line_to(cr, marker + 3, cy - 2);
        cairo_stroke(cr);
        cairo_restore(cr);
    } else {
        cairo_arc(cr, marker, cy, 5.5, 0, 2 * G_PI);
        cairo_stroke(cr);
    }
    const gboolean detail = row->detail && *row->detail;
    const double label_x = g.left + 34;
    const double label_width = g.right - label_x - (row->playing ? 100 : 12);
    text(layout, cr, row->label && *row->label ? row->label : "Nguồn không tên",
         label_x, cy - (detail ? g.label_lift : 0), label_width, 13, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_LEFT, 0xf4efe6, alpha);
    if (detail)
        text(layout, cr, row->detail, label_x, cy + g.detail_drop, label_width, 10,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, 0xb5bfba, alpha);
    if (row->playing) {
        const double x = g.right - 85;
        ink(cr, accent, .13 * alpha);
        rounded(cr, x, cy - 9, 75, 18, 9);
        cairo_fill(cr);
        text(layout, cr, "Đang phát", x + 4, cy, 67, 10, PANGO_WEIGHT_SEMIBOLD,
             PANGO_ALIGN_CENTER, accent, alpha);
    }
}

static void draw_source_notch_header(cairo_t *cr, const IslandScene *s,
                                     unsigned accent, double alpha)
{
    /* Keep the faded header's clip, pattern and text layout off the list body. */
    cairo_save(cr);
    cairo_new_path(cr);
    cairo_rectangle(cr, 0, 0, s->width, NOTCH_HEADER);
    cairo_clip(cr);
    cairo_push_group(cr);
    PangoLayout *header_layout = pango_cairo_create_layout(cr);
    notch_header(header_layout, cr, s, accent);
    g_object_unref(header_layout);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, .42 * alpha);
    cairo_restore(cr);
}

static void draw_source_list(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                             const char *date, unsigned accent)
{
    const double alpha = source_list_alpha(s);
    if (alpha <= 0)
        return;
    const SourceList g = source_list(s);
    if (s->notch)
        draw_source_notch_header(cr, s, accent, alpha);
    else
        text(layout, cr, date, LIVE_PAD, 22, s->width - 2 * LIVE_PAD, 13,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xb5bfba, .65 * alpha);
    const int leftmost_button = g.previous ? 2 : g.next ? 1 : 0;
    const double title_width = source_button_x(g, leftmost_button) -
        SOURCE_BUTTON_WIDTH / 2 - 10 - g.left;
    text(layout, cr, "Nguồn phát", g.left, g.title_y, title_width, 16,
         PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xf4efe6, alpha);
    source_list_button(cr, g, 0, accent, alpha);
    if (g.previous)
        source_list_button(cr, g, 2, accent, alpha);
    if (g.next)
        source_list_button(cr, g, 1, accent, alpha);

    if (!g.shown) {
        const double width = g.right - g.left;
        ink(cr, 0xffffff, .055 * alpha);
        rounded(cr, g.left, g.row_top, width, 72, 10);
        cairo_fill(cr);
        text(layout, cr, s->sources_loading ? "Đang tìm nguồn phát…" : "Chưa có nguồn phát",
             g.left + 10, g.row_top + 36, width - 20, 13,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_CENTER, 0xc0c9c4, alpha);
        return;
    }
    for (int i = 0; i < g.shown; ++i) {
        const double row_alpha = source_row_alpha(s, g, i, alpha);
        if (row_alpha > 0)
            source_list_row(layout, cr, &s->sources[g.offset + i], g,
                            g.row_top + i * g.row_step, accent, row_alpha);
    }
}

static const char *const time_modes[] = {"Đếm ngược", "Bấm giờ", "Pomodoro", "Lịch hẹn"};

typedef struct {
    double left, width, tab_top, card_top, card_height, actions_top;
    int mode, first, count;
} TimePanel;

static TimePanel time_panel(const IslandScene *s)
{
    const double width = MIN(s->width - 2 * (s->notch ? 28 : LIVE_PAD), 488);
    const int first = s->time_tools ? 0 : 3;
    const int last = s->agenda_enabled ? 3 : 2;
    return (TimePanel){
        .left = (s->width - width) / 2, .width = width,
        .tab_top = s->notch ? 77 : 87,
        .card_top = s->notch ? 108 : 124,
        .card_height = s->notch ? 54 : 75,
        .actions_top = s->notch ? 169 : 209,
        .mode = CLAMP(s->time_mode, first, last),
        .first = first, .count = last - first + 1,
    };
}

static gboolean timer_adjustable(const IslandScene *s, int mode)
{
    return mode != 1 && !s->timer_active && !s->timer_running && !s->timer_done;
}

static double time_control_alpha(const IslandScene *s, double alpha, double bottom)
{
    return alpha * ease(bottom, bottom + 10, s->height);
}

static gboolean time_rect(double x, double y, double left, double top, double w, double h)
{
    return x >= left && x < left + w && y >= top && y < top + h;
}

int island_view_time_hit(const IslandScene *s, double x, double y)
{
    if (s->app_name || s->sources_open || s->page != PAGE_HOME ||
        (!s->time_tools && !s->agenda_enabled) ||
        !island_view_contains(s, x, y))
        return -1;
    if (!s->time_open)
        return home_slot_hit(s, HEADER_TIME, x, y) ? 0 : -1;
    x -= s->x;
    y -= s->y;
    const double alpha = source_list_alpha(s);
    if (alpha < .12)
        return -1;
    const SourceList header = source_list(s);
    if (fabs(x - source_button_x(header, 0)) <= SOURCE_BUTTON_WIDTH / 2 &&
        fabs(y - header.title_y) <= SOURCE_BUTTON_HALF)
        return 1;
    const TimePanel g = time_panel(s);
    if (g.count > 1 && time_control_alpha(s, alpha, g.tab_top + 25) >= .12) {
        const double step = g.width / g.count;
        for (int i = 0; i < g.count; ++i)
            if (time_rect(x, y, g.left + step * i, g.tab_top, step - 4, 25))
                return 2 + g.first + i;
    }
    if (g.mode != 3) {
        const double cx = s->width / 2, cy = g.card_top + g.card_height / 2;
        if (time_control_alpha(s, alpha, g.actions_top + 28) >= .12) {
            if (time_rect(x, y, cx - 101, g.actions_top, 118, 28))
                return 6;
            if (time_rect(x, y, cx + 25, g.actions_top, 76, 28))
                return 7;
        }
        if (timer_adjustable(s, g.mode) &&
            time_control_alpha(s, alpha, g.card_top + g.card_height) >= .12) {
            if (time_rect(x, y, cx - 119, cy - 16, 50, 28))
                return 8;
            if (time_rect(x, y, cx + 69, cy - 16, 50, 28))
                return 9;
        }
    }
    return -1;
}

static void time_button(PangoLayout *layout, cairo_t *cr, const char *label, double x,
                        double y, double w, double h, gboolean active,
                        unsigned accent, double alpha)
{
    ink(cr, active ? accent : 0xffffff, alpha * (active ? .19 : .08));
    rounded(cr, x, y, w, h, 8);
    cairo_fill(cr);
    text(layout, cr, label, x + 3, y + h / 2, w - 6, 11, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_CENTER, active ? accent : 0xd4ddd7, alpha);
}

static void timer_progress_track(cairo_t *cr, const IslandScene *s, double x, double y,
                                 double w, unsigned accent, double alpha)
{
    ink(cr, 0xffffff, .16 * alpha);
    rounded(cr, x, y, w, 3, 1.5);
    cairo_fill(cr);
    if (isfinite(s->timer_progress) && s->timer_progress > 0) {
        ink(cr, accent, (s->timer_running || s->timer_done ? 1 : .65) * alpha);
        rounded(cr, x, y, w * MIN(1, s->timer_progress), 3, 1.5);
        cairo_fill(cr);
    }
}

static void timer_digits(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                         double x, double y, double w, double size, double alpha)
{
    char label[24];
    const int seconds = MAX(s->timer_seconds, 0);
    if (seconds >= 3600)
        g_snprintf(label, sizeof label, "%d:%02d:%02d", seconds / 3600,
                   seconds / 60 % 60, seconds % 60);
    else
        g_snprintf(label, sizeof label, "%02d:%02d", seconds / 60, seconds % 60);
    PangoAttrList *attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_font_features_new("tnum"));
    pango_layout_set_attributes(layout, attrs);
    text(layout, cr, label, x, y, w, size, PANGO_WEIGHT_BOLD,
         PANGO_ALIGN_CENTER, 0xf4f6f5, alpha);
    pango_layout_set_attributes(layout, NULL);
    pango_attr_list_unref(attrs);
}

static const char *timer_status(const IslandScene *s)
{
    if (s->timer_done)
        return "Đã xong";
    if (s->timer_active && !s->timer_running)
        return "Tạm dừng";
    if (s->timer_mode == 2)
        return s->timer_break ? "Nghỉ" : "Tập trung";
    return time_modes[CLAMP(s->timer_mode, 0, 2)];
}

static void draw_compact_timer(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                               double cy, unsigned accent, double alpha)
{
    if (alpha <= 0)
        return;
    const double w = MIN(s->width - 40, 200), left = (s->width - w) / 2;
    const double digit_width = s->timer_seconds < 3600 ? 44 : 60;
    time_clock_mark(cr, left + 7, cy - 4, 6, accent, alpha);
    timer_digits(layout, cr, s, left + 15, cy - 4, digit_width,
                 s->timer_seconds < 3600 ? 14 : 12, alpha);
    text(layout, cr, timer_status(s), left + 20 + digit_width, cy - 4,
         w - 20 - digit_width, 10, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_RIGHT, 0xc3ccc6, alpha);
    timer_progress_track(cr, s, left, cy + 7, w, accent, alpha);
}

static const char *agenda_heading(const IslandScene *s)
{
    if (s->agenda_heading && *s->agenda_heading)
        return s->agenda_heading;
    return s->agenda_holidays ? "Ngày lễ" : "Hôm nay";
}

static void agenda_details(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                           double x, double y, double w, double step,
                           unsigned accent, double alpha)
{
    const gboolean has_status = s->agenda_status && *s->agenda_status;
    const gboolean has_next = s->agenda_next && *s->agenda_next;
    guint shown = 0;
    if (s->agenda_holidays && has_status) {
        text(layout, cr, s->agenda_status, x, y, w, 11, PANGO_WEIGHT_MEDIUM,
             PANGO_ALIGN_LEFT, 0xb5bfba, alpha);
        ++shown;
    }
    for (guint i = 0; i < G_N_ELEMENTS(s->agenda_lines) &&
                      shown < G_N_ELEMENTS(s->agenda_lines); ++i) {
        if (!s->agenda_lines[i] || !*s->agenda_lines[i])
            continue;
        ink(cr, accent, .85 * alpha);
        dot(cr, x + 3, y + shown * step, 2);
        text(layout, cr, s->agenda_lines[i], x + 11, y + shown * step, w - 11,
             11, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, 0xd4ddd7, alpha);
        ++shown;
    }
    if (!shown && !(s->agenda_holidays && has_next))
        text(layout, cr, has_status ? s->agenda_status :
             s->agenda_holidays ? "Không có ngày lễ" : "Không có sự kiện",
             x, y, w, 11, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, 0xb5bfba, alpha);
    if (has_next || (shown && !s->agenda_holidays))
        text(layout, cr, has_next ? s->agenda_next : "Không còn sự kiện sắp tới",
             x, y + (s->agenda_holidays ? shown : 3) * step, w, 11, PANGO_WEIGHT_SEMIBOLD,
             PANGO_ALIGN_LEFT, has_next ? accent : 0xb5bfba, alpha);
}

static void draw_time_panel(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                            const char *date, unsigned accent)
{
    const double alpha = source_list_alpha(s);
    if (alpha <= 0)
        return;
    const SourceList header = source_list(s);
    if (s->notch)
        draw_source_notch_header(cr, s, accent, alpha);
    else
        text(layout, cr, date, LIVE_PAD, 22, s->width - 2 * LIVE_PAD, 13,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xb5bfba, .65 * alpha);
    time_clock_mark(cr, header.left + 8, header.title_y, 7.5, accent, alpha);
    text(layout, cr, "Thời gian", header.left + 24, header.title_y,
         header.right - header.left - SOURCE_BUTTON_WIDTH - 34, 16,
         PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xf4efe6, alpha);
    source_list_button(cr, header, 0, accent, alpha);

    const TimePanel g = time_panel(s);
    if (g.count > 1) {
        const double step = g.width / g.count;
        const double a = time_control_alpha(s, alpha, g.tab_top + 25);
        for (int i = 0; i < g.count; ++i) {
            const int mode = i + g.first;
            time_button(layout, cr, time_modes[mode], g.left + i * step, g.tab_top,
                        step - 4, 25, mode == g.mode, accent, a);
        }
    }
    if (g.mode == 3) {
        const double top = g.count == 1 ? g.tab_top : g.card_top;
        const double step = s->notch ? 15 : 19;
        const double height = 45 + 3 * step;
        const double a = time_control_alpha(s, alpha, top + height);
        ink(cr, 0xffffff, .055 * a);
        rounded(cr, g.left, top, g.width, height, 11);
        cairo_fill(cr);
        text(layout, cr, agenda_heading(s), g.left + 12, top + 14, g.width - 24, 11,
             PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xf4f6f5, a);
        agenda_details(layout, cr, s, g.left + 12, top + 33, g.width - 24, step, accent, a);
        return;
    }
    const double cx = s->width / 2, cy = g.card_top + g.card_height / 2;
    const double a = time_control_alpha(s, alpha, g.card_top + g.card_height);
    ink(cr, accent, .055 * a);
    rounded(cr, g.left, g.card_top, g.width, g.card_height, 11);
    cairo_fill(cr);
    timer_digits(layout, cr, s, cx - 68, cy - 5, 136, s->notch ? 24 : 31, a);
    if (timer_adjustable(s, g.mode)) {
        time_button(layout, cr, "−1 phút", cx - 119, cy - 16, 50, 28, FALSE, accent, a);
        time_button(layout, cr, "+1 phút", cx + 69, cy - 16, 50, 28, FALSE, accent, a);
    } else {
        text(layout, cr, timer_status(s), cx + 69, cy - 5, g.width / 2 - 79, 10,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, 0xb5bfba, a);
    }
    timer_progress_track(cr, s, cx - 58, g.card_top + g.card_height - 10, 116, accent, a);
    const double controls = time_control_alpha(s, alpha, g.actions_top + 28);
    time_button(layout, cr, s->timer_running ? "Tạm dừng" :
                s->timer_active && !s->timer_done ? "Tiếp tục" : "Bắt đầu",
                cx - 101, g.actions_top, 118, 28, TRUE, accent, controls);
    time_button(layout, cr, "Đặt lại", cx + 25, g.actions_top, 76, 28, FALSE, accent, controls);
}

static double notch_compact_y(const IslandScene *s)
{
    return fmin(s->height, 48) / 2;
}

static double notch_compact_music_alpha(const IslandScene *s)
{
    if (s->demo_media)
        return 1;
    if (!s->media.has_player)
        return 0;
    return s->dynamic_motion ? dynamic_music_alpha(s) : !!s->media.playing;
}

static double notch_controls_alpha(const IslandScene *s)
{
    return !audio_notice(s) && !s->system_notice && !compact_timer_visible(s) &&
           (s->demo_media || s->media.playing)
        ? notch_compact_music_alpha(s) * (1 - ease(.05, .30, s->expansion)) : 0;
}

static double notch_home_alpha(const IslandScene *s)
{
    return expanded_alpha(s) * ease(275, 375, s->width);
}

static double notch_idle_brightness_alpha(const IslandScene *s)
{
    return notch_home_alpha(s) * ease(184, 198, s->height);
}

static double notch_transport_x(const IslandScene *s)
{
    return (NOTCH_DETAILS_X + notch_details_end(s)) / 2;
}

static double notch_option_x(const IslandScene *s, int side)
{
    return side < 0 ? NOTCH_DETAILS_X + OPTION_HALF : notch_details_end(s) - OPTION_HALF;
}

static gboolean notch_options_fit(const IslandScene *s)
{
    /* Leave room for the unchanged 18px-wide skip hit radii. */
    return notch_transport_x(s) - NOTCH_TRANSPORT_STEP - notch_option_x(s, -1)
        > OPTION_HALF + 18;
}

static double notch_seek_alpha(const IslandScene *s)
{
    return notch_home_alpha(s) * ease(126, 150, s->height);
}

static double notch_track_alpha(const IslandScene *s)
{
    return notch_home_alpha(s) * ease(88, 110, s->height);
}

static double notch_transport_alpha(const IslandScene *s)
{
    return notch_home_alpha(s) * ease(178, 196, s->height);
}

static void notch_clock(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                        const char *date, double alpha)
{
    const double width = fmax(1, floor(s->width) - 24);
    const gboolean customized = plain_layout(layout, cr, date, width, 14,
        PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, ISLAND_NOTCH_CLOCK_FAMILY);
    PangoRectangle logical;
    pango_layout_get_pixel_extents(layout, NULL, &logical);
    ink(cr, 0xf7f7f7, alpha);
    show_text_at(layout, cr, 12, round(notch_compact_y(s) - logical.y - logical.height / 2.0),
                 width, customized);
}

static double notch_cover_travel(const IslandScene *s)
{
    const double top = notch_compact_y(s) - 12;
    return fmin(ease(.04, .88, s->expansion),
        CLAMP((s->height - top - 28) /
              (NOTCH_COVER_Y + NOTCH_COVER_SIZE - top - 24), 0.0, 1.0));
}

static CoverSlot notch_cover_slot(const IslandScene *s, double music, gboolean notice)
{
    const double travel = notch_cover_travel(s);
    return (CoverSlot){between(NOTCH_PAD + 2, NOTCH_COVER_X, travel),
                       between(notch_compact_y(s) - 12, NOTCH_COVER_Y, travel),
                       between(24, NOTCH_COVER_SIZE, travel), between(6, 16, travel),
                       between(notice ? 0 : music, 1, ease(.14, .74, travel))};
}

static void notch_cover(cairo_t *cr, const IslandScene *s, unsigned accent,
                        double music, gboolean notice)
{
    if (!s->demo_media && !s->media.has_player)
        return;
    const CoverSlot slot = notch_cover_slot(s, music, notice);
    if (slot.alpha <= 0)
        return;

    if (s->demo_media)
        artwork(cr, slot.x, slot.y, slot.size, slot.alpha);
    else
        live_cover_rounded(cr, s, slot.x, slot.y, slot.size, slot.radius, accent, slot.alpha);

    const CoverSlot frame = s->demo_media ? slot : cover_badge_frame(s, slot);
    const double badge_alpha = slot.alpha * ease(.62, .96, notch_cover_travel(s));
    cover_app_badge(cr, s->player_icon, frame.x + frame.size - 25,
                    frame.y + frame.size - 25, 25, badge_alpha);
    raise_mark(cr, frame.x + frame.size - 12, frame.y + 12, badge_alpha * raise_alpha(s));
}

static void notch_calendar(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                           unsigned accent)
{
    const double alpha = notch_calendar_alpha(s);
    if (alpha <= 0)
        return;
    static const char *const weekdays[] = {"T2", "T3", "T4", "T5", "T6", "T7", "CN"};
    static const char *const full_days[] = {
        "Thứ Hai", "Thứ Ba", "Thứ Tư", "Thứ Năm", "Thứ Sáu", "Thứ Bảy", "Chủ Nhật"
    };
    GDateTime *now = g_date_time_new_now_local();
    const int month = g_date_time_get_month(now), year = g_date_time_get_year(now);
    const double start = NOTCH_CALENDAR_X, end = notch_calendar_end(s);
    const double span = end - start, day_start = start + 56;
    const double step = (end - day_start) / 6;
    char label[64];
    g_snprintf(label, sizeof label, "Tháng %d", month);
    text(layout, cr, label, start, 72, 56, 12, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_LEFT, 0xf2f3f2, alpha);
    g_snprintf(label, sizeof label, "%d", year);
    text(layout, cr, label, start, 92, 56, 11, PANGO_WEIGHT_MEDIUM,
         PANGO_ALIGN_LEFT, 0x9b9f9c, alpha);
    for (int i = 0; i < 6; ++i) {
        const double x = day_start + step * i, cx = x + step / 2;
        const gboolean today = i == 2;
        GDateTime *date = g_date_time_add_days(now, i - 2);
        const int weekday = g_date_time_get_day_of_week(date) - 1;
        if (today) {
            ink(cr, 0x4285ff, .27 * alpha);
            rounded(cr, cx - 12, 59, 24, 53, 12);
            cairo_fill(cr);
            ink(cr, 0x367af1, alpha);
            dot(cr, cx, 96, 10.5);
        }
        text(layout, cr, weekdays[weekday], x, 72, step, 10, PANGO_WEIGHT_SEMIBOLD,
             PANGO_ALIGN_CENTER, today ? 0xd8e6ff : 0x939895, alpha);
        g_snprintf(label, sizeof label, "%d", g_date_time_get_day_of_month(date));
        text(layout, cr, label, x, 96, step, 11, PANGO_WEIGHT_SEMIBOLD,
             PANGO_ALIGN_CENTER, today ? 0xffffff : 0x9da29e, alpha);
        g_date_time_unref(date);
    }
    if (s->agenda_enabled) {
        ink(cr, 0xffffff, .12 * alpha);
        cairo_rectangle(cr, start, 117, span, 1);
        cairo_fill(cr);
        const double link_width = s->agenda_holidays ? fmin(88, span / 2) : span / 2;
        text(layout, cr, agenda_heading(s), start, 128, span - link_width, 11, PANGO_WEIGHT_BOLD,
             PANGO_ALIGN_LEFT, 0xf4f6f5, alpha);
        text(layout, cr, "Mở lịch tháng ›", end - link_width, 128, link_width, 10,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_RIGHT, 0xa4bfff, alpha);
        agenda_details(layout, cr, s, start, 144, span, 14, accent, alpha);
        g_date_time_unref(now);
        return;
    }
    notch_nav_mark(cr, PAGE_CALENDAR, start + span / 2, 132, 0xa4bfff, alpha);
    g_snprintf(label, sizeof label, "%s, %d tháng %d, %d",
               full_days[g_date_time_get_day_of_week(now) - 1],
               g_date_time_get_day_of_month(now), month, year);
    text(layout, cr, label, start, 155, span, 13, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_CENTER, 0xe9ecea, alpha);
    text(layout, cr, "Mở lịch tháng", start, 176, span, 11, PANGO_WEIGHT_MEDIUM,
         PANGO_ALIGN_CENTER, 0x9b9f9c, alpha);
    g_date_time_unref(now);
}

static void notch_transport(cairo_t *cr, double x, double y, int direction,
                            gboolean playing, double alpha)
{
    ink(cr, 0xffffff, alpha);
    if (!direction && playing) {
        rounded(cr, x - 8.5, y - 11, 5.5, 22, 1.9);
        rounded(cr, x + 3, y - 11, 5.5, 22, 1.9);
    } else if (!direction) {
        cairo_move_to(cr, x - 7, y - 11);
        cairo_line_to(cr, x + 11, y);
        cairo_line_to(cr, x - 7, y + 11);
        cairo_close_path(cr);
    } else {
        for (int i = -1; i <= 1; i += 2) {
            const double cx = x + i * 6;
            cairo_move_to(cr, cx - direction * 6, y - 8);
            cairo_line_to(cr, cx + direction * 6, y);
            cairo_line_to(cr, cx - direction * 6, y + 8);
            cairo_close_path(cr);
        }
    }
    cairo_fill(cr);
}

static void notch_home(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                       unsigned accent)
{
    const IslandMediaSnapshot *m = &s->media;
    const gboolean demo = s->demo_media;
    const double alpha = notch_home_alpha(s);
    if (alpha <= 0)
        return;
    const double start = NOTCH_DETAILS_X, end = notch_details_end(s);
    const double span = end - start;
    if (demo || m->has_player) {
        const double title_alpha = notch_track_alpha(s);
        const gboolean sources = player_chip_visible(s, span);
        const double title_span = sources ? span - PLAYER_CHIP_WIDTH - 8 : span;
        const char *artist = demo ? "M83" : m->artist;
        text(layout, cr, demo ? "Midnight City" : track_title(m), start,
             71, title_span, 15, PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xffffff, title_alpha);
        if (artist && *artist)
            text(layout, cr, artist, start, 91, span, 13,
                 PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, accent, title_alpha);
        if (sources)
            player_chip(layout, cr, s, end, 71, accent, title_alpha);

        const double seek = notch_seek_alpha(s);
        const gint64 length = demo ? 243 * G_USEC_PER_SEC : m->length_us;
        const gint64 position = demo ? 102 * G_USEC_PER_SEC : m->position_us;
        const gboolean seekable = demo || can_seek(m);
        ink(cr, 0xffffff, (length > 0 ? .19 : .085) * seek);
        rounded(cr, start, NOTCH_SEEK_Y - 1.5, span, 3, 1.5);
        cairo_fill(cr);
        if (length > 0 && position >= 0) {
            const double fill = span * fmin(1.0, (double)position / length);
            ink(cr, accent, seek * (seekable ? 1 : .58));
            if (fill > 0) {
                rounded(cr, start, NOTCH_SEEK_Y - 1.5, fill, 3, 1.5);
                cairo_fill(cr);
            }
            if (seekable)
                dot(cr, start + fill, NOTCH_SEEK_Y, 3);
        }
        char elapsed[32] = "—", total[32] = "—";
        if (position >= 0)
            time_label(elapsed, sizeof elapsed, length > 0 ? MIN(position, length) : position);
        if (length > 0)
            time_label(total, sizeof total, length);
        const double time_span = time_width(s, span);
        text(layout, cr, elapsed, start, NOTCH_SEEK_LABEL_Y, time_span, 10,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, 0xb4bbb7, seek);
        text(layout, cr, total, end - time_span, NOTCH_SEEK_LABEL_Y, time_span, 10,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_RIGHT, 0xb4bbb7, seek);
        lyric_line(layout, cr, s, start, end, NOTCH_SEEK_LABEL_Y, accent, seek);

        const double transport = notch_transport_alpha(s);
        const double cx = notch_transport_x(s);
        notch_transport(cr, cx, NOTCH_TRANSPORT_Y, 0, demo || m->playing,
                        transport * (demo || m->can_toggle ? 1 : .32));
        notch_transport(cr, cx - NOTCH_TRANSPORT_STEP, NOTCH_TRANSPORT_Y, -1, FALSE,
                        transport * (demo || m->can_previous ? 1 : .32));
        notch_transport(cr, cx + NOTCH_TRANSPORT_STEP, NOTCH_TRANSPORT_Y, 1, FALSE,
                        transport * (demo || m->can_next ? 1 : .32));
        if (!demo && notch_options_fit(s) && transport > 0) {
            if (m->can_shuffle)
                media_option(cr, notch_option_x(s, -1), NOTCH_TRANSPORT_Y,
                             FALSE, m->shuffle, accent, transport);
            if (m->can_loop)
                media_option(cr, notch_option_x(s, 1), NOTCH_TRANSPORT_Y,
                             TRUE, m->loop_mode, accent, transport);
        }
    } else {
        music_tile(cr, NOTCH_COVER_X, NOTCH_COVER_Y, NOTCH_COVER_SIZE,
                   NOTCH_COVER_SIZE * .24, accent, alpha);
        const double source = notch_idle_source_alpha(s);
        text(layout, cr, "Chưa có nhạc", start, 83, span - (source > 0 ? IDLE_SOURCE_WIDTH + 8 : 0),
             15, PANGO_WEIGHT_BOLD,
             PANGO_ALIGN_LEFT, 0xe8ebe9, alpha);
        source_chip(layout, cr, "Nguồn", IDLE_SOURCE_WIDTH, end,
                    NOTCH_IDLE_SOURCE_Y, accent, source);
        if (!s->auto_sliders && s->audio.has_output) {
            const gboolean known = isfinite(s->audio.output_volume) && s->audio.output_volume >= 0;
            const double level = known ? s->audio.output_volume : 0;
            char percent[24] = "—";
            if (known)
                g_snprintf(percent, sizeof percent, "%.0f%%", level * 100);
            text(layout, cr, s->audio.output_muted ? "Loa đã tắt" : "Âm lượng", start, 117,
                 span / 2, 11, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, 0xb4bbb7, alpha);
            text(layout, cr, percent, start + span / 2, 117, span / 2,
                 11, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_RIGHT, 0xb4bbb7, alpha);
            notch_volume_track(cr, start, end, NOTCH_VOLUME_Y, s->audio.output_volume,
                               s->audio.output_muted ? 0x969c98 : accent, alpha);
        }
        if (!s->auto_sliders && s->has_brightness)
            draw_brightness(layout, cr, s, notch_idle_brightness(s),
                            accent, notch_idle_brightness_alpha(s));
    }
    BrightnessControl below;
    if (!s->auto_sliders && notch_media_brightness_below(s, &below))
        draw_brightness(layout, cr, s, below, accent, notch_idle_brightness_alpha(s));
    notch_calendar(layout, cr, s, accent);
}

typedef struct {
    cairo_rectangle_t button[QUICK_COUNT], meters, preview, camera_mode;
    double left, span;
    gboolean paired;
} QuickLayout;

static double quick_header_alpha(const IslandScene *s)
{
    if (!s->quick || !s->quick->enabled[4] || s->page != PAGE_QUICK ||
        s->width < 260 || s->app_name || s->sources_open || s->time_open)
        return 0;
    return s->notch ? notch_header_alpha(s) * notch_page_progress(s) : expanded_alpha(s);
}

static gboolean quick_camera_is_video(const IslandQuick *q)
{
    return q->video_enabled && (q->video_mode || !q->camera_capture);
}

static void quick_camera_layout(const IslandScene *s, QuickLayout *g)
{
    const IslandQuick *q = s->quick;
    const gboolean video = quick_camera_is_video(q);
    /* Follow the animated shell so the preview and its dock move together. */
    const double height = CLAMP(s->height, 256, 344);
    const double span = s->notch ? MIN(g->span, 322 + 1.5 * (height - 256)) : g->span;
    const double cx = s->width / 2, left = cx - span / 2, right = cx + span / 2;
    const double dock = height - 55;
    const double side = MIN(40, (span / 2 - 33) / 2);
    g->preview = (cairo_rectangle_t){left, 67, span, dock - 74};
    if (q->video_enabled) {
        const double mode_w = 58;
        g->camera_mode = (cairo_rectangle_t){left, 41, q->camera_capture ? 2 * mode_w : 82, 23};
        if (q->camera_capture)
            g->button[QUICK_MODE] = (cairo_rectangle_t){left + (video ? 0 : mode_w), 41, mode_w, 23};
    }
    if (!q->camera_capture && !video) {
        g->button[QUICK_MIRROR] = (cairo_rectangle_t){cx - 82, dock + 4, 78, 36};
        g->button[QUICK_ENLARGE] = (cairo_rectangle_t){cx + 4, dock + 4, 78, 36};
        return;
    }
    g->button[QUICK_SHUTTER] = (cairo_rectangle_t){cx - 23, dock, 46, 44};
    if (video) {
        const double gap = 5, half = span / 2 - 29;
        const double mic = MIN(42, (half - gap) / 2);
        const double mirror = MIN(72, half - mic - gap);
        const double cell = MIN(42, (half - 2 * gap - 6) / 3);
        g->button[QUICK_MIRROR] = (cairo_rectangle_t){left, dock + 4, mirror, 36};
        g->button[QUICK_VIDEO_MIC] = (cairo_rectangle_t){left + mirror + gap, dock + 4, mic, 36};
        g->button[QUICK_QUALITY] = (cairo_rectangle_t){right - 3 * cell - 2 * gap - 6,
                                                     dock + 4, cell + 6, 36};
        g->button[QUICK_DELAY] = (cairo_rectangle_t){right - 2 * cell - gap, dock + 4, cell, 36};
        g->button[QUICK_ENLARGE] = (cairo_rectangle_t){right - cell, dock + 4, cell, 36};
    } else {
        g->button[QUICK_MIRROR] = (cairo_rectangle_t){left, dock + 4, MIN(78, span / 2 - 27), 36};
        g->button[QUICK_DELAY] = (cairo_rectangle_t){right - 2 * side - 6, dock + 4, side, 36};
        g->button[QUICK_ENLARGE] = (cairo_rectangle_t){right - side, dock + 4, side, 36};
    }
}

static void quick_row(QuickLayout *g, const IslandQuick *q, int first, int end,
                      double *y, double height)
{
    int count = 0;
    for (int i = first; i < end; i++)
        count += !!q->enabled[i];
    if (!count)
        return;
    double step = (g->span + 6) / count;
    int column = 0;
    for (int i = first; i < end; i++)
        if (q->enabled[i])
            g->button[i] = (cairo_rectangle_t){g->left + step * column++, *y, step - 6, height};
    *y += height + 7;
}

static QuickLayout quick_layout(const IslandScene *s)
{
    const IslandQuick *q = s->quick;
    double left = s->notch ? 32 : 18;
    QuickLayout g = {.left = left, .span = s->width - 2 * left};
    if (q->enabled[4]) {
        const double cx = s->notch ? 110 : s->width - 42;
        g.button[4] = (cairo_rectangle_t){cx - 18, home_header_y(s) - 15, 36, 30};
    }
    if (q->camera_on) {
        quick_camera_layout(s, &g);
        return g;
    }
    const gboolean wide = s->notch && s->width >= 570;
    const gboolean extras = q->enabled[5] || q->enabled[10] ||
                            q->enabled[11] || q->enabled[12];
    const gboolean controls = q->enabled[0] || q->enabled[1] || q->enabled[2] || q->enabled[3];
    const gboolean two_rows = island_metric_count(q) > 3;
    const gboolean split = wide && extras && (controls || q->metrics);
    const gboolean dense = !wide && (q->enabled[5] || (extras && !two_rows));
    const double full = g.span;
    if (split)
        g.span = (full - 22) / 2;
    double y = dense ? 68 : !wide && !extras && !two_rows ? 81 : 73;
    g.paired = wide && !extras && controls && q->metrics;
    if (g.paired) {
        g.span = (full - 18) / 2;
        quick_row(&g, q, 0, 2, &y, 72);
        quick_row(&g, q, 2, 4, &y, 72);
        g.meters = (cairo_rectangle_t){left + g.span + 18, 73, g.span, 151};
    } else {
        gboolean spacious = !extras || split;
        quick_row(&g, q, 0, 4, &y, spacious ? 72 : dense ? 48 : 51);
        if (q->metrics) {
            double height = two_rows ? (dense ? 66 : split ? 84 : extras ? 124 : 146)
                                     : (spacious ? 72 : q->enabled[5] ? 66 : 54);
            g.meters = (cairo_rectangle_t){left, y, g.span, height};
            y += g.meters.height + 7;
        }
    }
    if (split) {
        g.left += g.span + 22;
        y = 73;
    }
    quick_row(&g, q, 10, 13, &y, split ? 38 : dense ? 24 : 31);
    quick_row(&g, q, 5, 7, &y, split ? 32 : dense ? 25 : 28);
    if (q->enabled[5]) {
        double h = dense ? 22 : 25;
        for (int i = 0; i < 3; i++, y += dense ? 24 : wide ? 29 : 28) {
            g.button[7 + i] = (cairo_rectangle_t){g.left, y, g.span - 30, h};
            g.button[13 + i] = (cairo_rectangle_t){g.left + g.span - 28, y, 28, h};
        }
    }
    g.left = left;
    g.span = full;
    return g;
}

static gboolean quick_camera_enabled(const IslandQuick *q, int action)
{
    const gboolean video = quick_camera_is_video(q);
    const gboolean capture = q->camera_capture || video;
    const gboolean locked = q->recording || q->countdown > 0 || q->finalizing || q->photo_busy;
    switch (action) {
    case QUICK_ENLARGE:
        return TRUE;
    case QUICK_MIRROR:
        return !locked;
    case QUICK_MODE:
        return q->video_enabled && q->camera_capture && !locked;
    case QUICK_VIDEO_MIC:
        return video && (q->recording || !locked);
    case QUICK_QUALITY:
        return video && !locked;
    case QUICK_SHUTTER:
        return capture && !q->finalizing && !q->photo_busy &&
               (q->recording || q->countdown > 0 || q->frame);
    case QUICK_DELAY:
        return capture && q->frame && !locked;
    default:
        return FALSE;
    }
}

int island_view_quick_action(const IslandScene *s, double x, double y)
{
    if (!s->quick || s->page != PAGE_QUICK || s->expansion < .85 || s->width < 260 ||
        s->app_name || s->sources_open || s->time_open ||
        !island_view_contains(s, x, y) || notch_page_progress(s) < .85)
        return -1;
    const IslandQuick *q = s->quick;
    const QuickLayout g = quick_layout(s);
    x -= s->x;
    y -= s->y;
    if (quick_header_alpha(s) >= .5 && rect_hit(g.button[4], x, y))
        return 4;
    if (s->notch && y < NOTCH_HEADER)
        return -1;
    x -= island_view_page_offset(s);
    if (q->camera_on) {
        for (int i = QUICK_MIRROR; i < QUICK_COUNT; i++)
            if (g.button[i].width > 0 && g.button[i].y + g.button[i].height <= s->height &&
                rect_hit(g.button[i], x, y) && quick_camera_enabled(q, i))
                return i;
        return -1;
    }
    for (int i = 0; i < (int)G_N_ELEMENTS(q->enabled); i++)
        if (i != 4 && rect_hit(g.button[i], x, y) &&
            (i < 13 || q->history[i - 13]) &&
            (i < 7 || i >= 10 || q->history[i - 7]))
            return i;
    return -1;
}

static void quick_symbol(cairo_t *cr, int id, double x, double y, unsigned color)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_set_line_width(cr, 1.65);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    ink(cr, color, 1);
    switch (id) {
    case 0:
        for (int r = 5; r <= 13; r += 4) {
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0, 6, r, -2.34, -.80);
        }
        cairo_stroke(cr);
        dot(cr, 0, 6, 1.6);
        break;
    case 1:
        cairo_move_to(cr, -6, -5);
        cairo_line_to(cr, 5, 5);
        cairo_line_to(cr, 0, 9);
        cairo_line_to(cr, 0, -9);
        cairo_line_to(cr, 5, -5);
        cairo_line_to(cr, -6, 5);
        break;
    case 2:
        cairo_scale(cr, 1.25, 1.25);
        audio_mark(cr, 0, 0, TRUE, FALSE, color, 1);
        break;
    case 3:
        cairo_move_to(cr, -1, -8);
        cairo_curve_to(cr, -11, -6, -9, 8, 0, 8);
        cairo_curve_to(cr, 4, 8, 7, 6, 8, 2);
        cairo_curve_to(cr, 1, 4, -4, -3, -1, -8);
        cairo_close_path(cr);
        break;
    case 4:
        rounded(cr, -7, -5, 14, 10, 2);
        cairo_new_sub_path(cr);
        cairo_arc(cr, 0, 0, 2.5, 0, 2 * G_PI);
        cairo_move_to(cr, -3, -6.5);
        cairo_line_to(cr, 3, -6.5);
        break;
    case 5:
        cairo_move_to(cr, -5, 0);
        cairo_line_to(cr, 5, 0);
        cairo_move_to(cr, 0, -5);
        cairo_line_to(cr, 0, 5);
        break;
    case 6:
        cairo_move_to(cr, -5, -3);
        cairo_line_to(cr, 5, -3);
        cairo_move_to(cr, -2, -5);
        cairo_line_to(cr, 2, -5);
        cairo_move_to(cr, -4, -1);
        cairo_line_to(cr, -3, 5);
        cairo_line_to(cr, 3, 5);
        cairo_line_to(cr, 4, -1);
        break;
    case 7:
        rounded(cr, -5, -5, 8, 8, 2);
        cairo_move_to(cr, 0, 6);
        cairo_line_to(cr, 6, 6);
        cairo_line_to(cr, 6, 0);
        break;
    default:
        cairo_move_to(cr, -3, -3);
        cairo_line_to(cr, 3, 3);
        cairo_move_to(cr, 3, -3);
        cairo_line_to(cr, -3, 3);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void quick_meters(PangoLayout *layout, cairo_t *cr, const IslandQuick *q,
                         cairo_rectangle_t b, unsigned accent)
{
    const char *names[] = {"CPU", "RAM", "GPU", "Nhiệt CPU", "Nhiệt GPU", "VRAM"};
    const unsigned colors[] = {accent, 0x95b6ff, 0xc6a6ff, 0xffb67d, 0xf6a3be, 0x73d4ef};
    guint count = island_metric_count(q);
    guint columns = b.height < 110 ? count : count == 4 ? 2 : MIN(count, 3u);
    if (!columns)
        return;
    double h = b.height / (count > columns ? 2 : 1);
    ink(cr, 0xffffff, .065);
    rounded(cr, b.x, b.y, b.width, b.height, 18);
    cairo_fill(cr);
    cairo_save(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    guint slot = 0;
    for (int i = 0; i < METRIC_COUNT; i++) {
        if (!(q->metrics & METRIC_BIT(i)))
            continue;
        guint row = slot / columns;
        double w = b.width / MIN(columns, count - row * columns), x = b.x + (slot % columns) * w;
        slot++;
        double r = MIN(36., MIN((w - 10) / 2, (h - 26) / 2));
        double cx = x + w / 2, cy = b.y + (row + .5) * h - 7;
        double v = q->values[i];
        gboolean thermal = i == METRIC_CPU_TEMP || i == METRIC_GPU_TEMP;
        unsigned color = thermal && v >= 90 ? 0xff6464 : thermal && v >= 80 ? 0xffce59 : colors[i];
        if (q->animating && !q->camera_zoom && v >= 0)
            v = between(MAX(0, q->previous[i]), v, q->progress);
        cairo_set_line_width(cr, r > 30 ? 5 : r > 22 ? 4 : 3);
        ink(cr, color, .075);
        dot(cr, cx, cy, r);
        ink(cr, color, .20);
        cairo_new_sub_path(cr);
        cairo_arc(cr, cx, cy, r, 0, 2 * G_PI);
        cairo_stroke(cr);
        if (v > 0) {
            ink(cr, color, 1);
            cairo_arc(cr, cx, cy, r, -G_PI_2, -G_PI_2 + 2 * G_PI * MIN(1., v / 100));
            cairo_stroke(cr);
        }
        char value[32] = "—";
        if (q->values[i] >= 0)
            g_snprintf(value, sizeof value, "%.0f%s", q->values[i], thermal ? "°C" : "%");
        const char *name = thermal && w < 65 ? (i == METRIC_CPU_TEMP ? "CPU °C" : "GPU °C") : names[i];
        text(layout, cr, name, x, cy + r + 10, w, w < 65 ? 9 : 10.5,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, 0xcbd2da, 1);
        double size = CLAMP(r * .52, 8., 16.);
        if (strlen(value) > 4)
            size = MIN(size, r * .48);
        text(layout, cr, value, cx - r, cy, r * 2, size, PANGO_WEIGHT_BOLD,
             PANGO_ALIGN_CENTER, thermal && q->values[i] >= 80 ? color : 0xf7f8fb, 1);
    }
    cairo_restore(cr);
}

static void quick_camera_header(cairo_t *cr, const IslandScene *s, unsigned accent)
{
    const double alpha = quick_header_alpha(s);
    if (alpha <= 0)
        return;
    const gboolean active = s->quick->camera_on;
    const cairo_rectangle_t b = quick_layout(s).button[4];
    const double cx = b.x + b.width / 2, cy = b.y + b.height / 2;
    const unsigned color = active ? 0xffaaa8 : accent;
    cairo_push_group(cr);
    ink(cr, color, active ? .20 : .12);
    rounded(cr, b.x, b.y, b.width, b.height, 10);
    cairo_fill(cr);
    if (active) {
        ink(cr, color, 1);
        rounded(cr, cx - 4.5, cy - 4.5, 9, 9, 2);
        cairo_fill(cr);
    } else
        quick_symbol(cr, 4, cx, cy, color);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, alpha);
}

static void quick_camera_frame(cairo_t *cr, const IslandQuick *q, cairo_rectangle_t b)
{
    if (!q->frame || cairo_surface_get_type(q->frame) != CAIRO_SURFACE_TYPE_IMAGE)
        return;
    const int w = cairo_image_surface_get_width(q->frame);
    const int h = cairo_image_surface_get_height(q->frame);
    if (w <= 0 || h <= 0)
        return;
    const double scale = MIN(b.width / w, b.height / h) *
        (q->camera_zoom ? between(.78, 1, CLAMP(q->progress, 0, 1)) : 1);
    cairo_save(cr);
    cairo_translate(cr, b.x + b.width / 2, b.y + b.height / 2);
    cairo_scale(cr, q->camera_mirror ? -scale : scale, scale);
    cairo_set_source_surface(cr, q->frame, -w / 2., -h / 2.);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_rectangle(cr, -w / 2., -h / 2., w, h);
    cairo_fill(cr);
    cairo_restore(cr);
}

/* Center the visible glyphs, not the line box. Keep a margin for fonts with
 * overhangs and avoid clipping fractional glyphs at non-integer UI scales. */
static void camera_label(PangoLayout *layout, cairo_t *cr, const char *label,
                         double x, double cy, double width, unsigned color)
{
    plain_layout(layout, cr, label, width, 11, PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, NULL);
    pango_layout_set_width(layout, -1);
    PangoRectangle box;
    pango_layout_get_extents(layout, &box, NULL);
    if (box.width <= 0 || box.height <= 0 || width <= 4)
        return;
    const double fit = MIN(1., MIN((width - 4) * PANGO_SCALE / box.width,
                                   20. * PANGO_SCALE / box.height));
    cairo_save(cr);
    cairo_translate(cr, x + width / 2, cy);
    cairo_scale(cr, fit, fit);
    cairo_move_to(cr, -(box.x + box.width / 2.) / PANGO_SCALE,
                  -(box.y + box.height / 2.) / PANGO_SCALE);
    ink(cr, color, 1);
    pango_cairo_layout_path(cr, layout);
    cairo_fill(cr);
    cairo_restore(cr);
}

static void quick_camera_control(PangoLayout *layout, cairo_t *cr, const IslandQuick *q,
                                 int action, cairo_rectangle_t b, unsigned accent)
{
    const double cx = b.x + b.width / 2, cy = b.y + b.height / 2;
    const gboolean enabled = quick_camera_enabled(q, action);
    const gboolean active = (action == QUICK_MIRROR && q->camera_mirror) ||
                            (action == QUICK_VIDEO_MIC && q->video_mic) ||
                            (action == QUICK_ENLARGE && q->camera_large) ||
                            (action == QUICK_DELAY && q->camera_delay > 0);
    const unsigned color = !enabled ? 0x8e9ba6 : active ? accent : 0xe2e9ee;
    if (action == QUICK_SHUTTER) {
        const unsigned fill = q->countdown ? 0xffaaa8 : quick_camera_is_video(q) ? 0xff515d : 0xf5f8fb;
        ink(cr, 0xffffff, enabled ? .44 : .13);
        cairo_new_sub_path(cr);
        cairo_arc(cr, cx, cy, 20, 0, 2 * G_PI);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);
        ink(cr, fill, enabled ? 1 : .24);
        if (q->recording) {
            rounded(cr, cx - 10, cy - 10, 20, 20, 5);
            cairo_fill(cr);
        } else
            dot(cr, cx, cy, 15.5);
        if (q->countdown > 0 && enabled) {
            ink(cr, 0x251e25, 1);
            rounded(cr, cx - 4.5, cy - 4.5, 9, 9, 2);
            cairo_fill(cr);
        }
        return;
    }
    ink(cr, active && enabled ? accent : 0xffffff, !enabled ? .05 : active ? .18 : .09);
    rounded(cr, b.x, b.y, b.width, b.height, 11);
    cairo_fill(cr);
    if (action == QUICK_QUALITY) {
        const char *label = q->video_height == 1080 ? "1080p" : q->video_height == 480 ? "480p" : "720p";
        camera_label(layout, cr, label, b.x, cy, b.width, color);
        return;
    }
    if (action == QUICK_VIDEO_MIC) {
        quick_symbol(cr, 2, cx, cy, q->video_mic ? accent : color);
        if (!q->video_mic) {
            ink(cr, 0xff9191, 1);
            cairo_set_line_width(cr, 2);
            cairo_move_to(cr, cx - 8, cy - 8);
            cairo_line_to(cr, cx + 8, cy + 8);
            cairo_stroke(cr);
        }
        return;
    }
    cairo_save(cr);
    const double mark = b.width >= 64 ? b.x + 14 :
                        action == QUICK_DELAY ? b.x + 10 : cx;
    cairo_translate(cr, mark, cy);
    ink(cr, color, 1);
    cairo_set_line_width(cr, 1.35);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    if (action == QUICK_MIRROR) {
        cairo_move_to(cr, 0, -6);
        cairo_line_to(cr, 0, 6);
        for (int sign = -1; sign <= 1; sign += 2) {
            cairo_move_to(cr, 2.7 * sign, -3.5);
            cairo_line_to(cr, 6 * sign, 4);
            cairo_line_to(cr, 2.7 * sign, 4);
        }
    } else if (action == QUICK_DELAY) {
        cairo_new_sub_path(cr);
        cairo_arc(cr, 0, 1, 4.1, 0, 2 * G_PI);
        cairo_move_to(cr, -1.4, -5.5);
        cairo_line_to(cr, 1.4, -5.5);
        cairo_move_to(cr, 0, -.8);
        cairo_line_to(cr, 0, 1.4);
    } else {
        const double corner = active ? 3 : 6, end = active ? 7 : 2;
        for (int dx = -1; dx <= 1; dx += 2)
            for (int dy = -1; dy <= 1; dy += 2) {
                cairo_move_to(cr, dx * end, dy * corner);
                cairo_line_to(cr, dx * corner, dy * corner);
                cairo_line_to(cr, dx * corner, dy * end);
            }
    }
    cairo_stroke(cr);
    cairo_restore(cr);
    if (action == QUICK_MIRROR)
        text(layout, cr, "Lật ảnh", b.x + 25, cy, b.width - 29, 10,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, color, 1);
    if (action == QUICK_ENLARGE && !q->camera_capture && !q->video_enabled)
        text(layout, cr, q->camera_large ? "Thu nhỏ" : "Mở rộng", b.x + 25, cy, b.width - 29, 10,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, color, 1);
    if (action == QUICK_DELAY) {
        char delay[16];
        g_snprintf(delay, sizeof delay, "%ds", q->camera_delay);
        camera_label(layout, cr, delay, b.x + 15, cy, b.width - 15, color);
    }
}

static void quick_camera_page(PangoLayout *layout, cairo_t *cr, const IslandQuick *q,
                              const QuickLayout *g, unsigned accent)
{
    const cairo_rectangle_t b = g->preview;
    const double cx = b.x + b.width / 2, cy = b.y + b.height / 2;
    const gboolean video = quick_camera_is_video(q);
    char elapsed[48];
    g_snprintf(elapsed, sizeof elapsed, "REC  %02d:%02d  ·  %s", q->video_seconds / 60,
               q->video_seconds % 60, q->status ? q->status : q->video_mic ? "Mic bật" : "Mic tắt");
    const char *status = q->recording ? elapsed : q->status ? q->status : !q->frame ? "Đang mở camera…" :
                         video ? (q->video_mic ? "Mic bật" : "Mic tắt") :
                         !q->camera_capture ? "Chỉ xem trước" :
                         q->photo_busy ? "Đang lưu ảnh…" : "Sẵn sàng";
    const double space = q->video_enabled ? g->camera_mode.width + 6 : 80;
    if (q->video_enabled) {
        const cairo_rectangle_t m = g->camera_mode;
        ink(cr, 0xffffff, .10);
        rounded(cr, m.x, m.y, m.width, m.height, 11);
        cairo_fill(cr);
        for (int i = !q->camera_capture; i <= 1; i++) {
            double w = q->camera_capture ? m.width / 2 : m.width;
            double x = m.x + (q->camera_capture ? i * w : 0);
            if (video == i) {
                ink(cr, i ? 0xff515d : accent, .26);
                rounded(cr, x, m.y, w, m.height, 11);
                cairo_fill(cr);
            }
            text(layout, cr, i ? "Video" : "Ảnh", x, 53, w, 11, PANGO_WEIGHT_BOLD,
                 PANGO_ALIGN_CENTER, video == i ? 0xffffff : 0xb0bdc9, 1);
        }
    } else
        text(layout, cr, "Camera", b.x, 53, 76, 15, PANGO_WEIGHT_BOLD,
             PANGO_ALIGN_LEFT, 0xf4f7fb, 1);
    text(layout, cr, status, b.x + space, 53, b.width - space, 11.5, PANGO_WEIGHT_MEDIUM,
         PANGO_ALIGN_RIGHT, q->recording ? 0xff717b : 0xc2d1dc, 1);

    cairo_save(cr);
    rounded(cr, b.x, b.y, b.width, b.height, 15);
    cairo_clip(cr);
    ink(cr, 0x101820, 1);
    cairo_paint(cr);
    quick_camera_frame(cr, q, b);
    if (q->frame) {
        ink(cr, 0x0b1118, .88);
        rounded(cr, b.x + 9, b.y + 8, 69, 21, 10.5);
        cairo_fill(cr);
        ink(cr, 0x72edab, 1);
        dot(cr, b.x + 20, b.y + 18.5, 3);
        text(layout, cr, "Trực tiếp", b.x + 27, b.y + 18.5, 47, 9,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xe9fff2, 1);
    } else {
        ink(cr, accent, .13);
        dot(cr, cx, cy - 11, 16);
        quick_symbol(cr, 4, cx, cy - 11, accent);
        text(layout, cr, q->finalizing ? "Đang lưu video…" : "Đang chờ hình ảnh", b.x, cy + 16, b.width, 11,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_CENTER, 0xb8c8d5, 1);
    }
    if ((q->camera_capture || video) && q->countdown > 0) {
        char seconds[16];
        g_snprintf(seconds, sizeof seconds, "%d", q->countdown);
        ink(cr, 0x080e15, .79);
        rounded(cr, cx - 69, cy - 39, 138, 78, 18);
        cairo_fill(cr);
        text(layout, cr, seconds, cx - 60, cy - 8, 120, 32, PANGO_WEIGHT_BOLD,
             PANGO_ALIGN_CENTER, 0xffffff, 1);
        text(layout, cr, "Bấm lại để hủy", cx - 66, cy + 21, 132, 10,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_CENTER, 0xe5ecf2, 1);
    }
    cairo_restore(cr);
    ink(cr, 0xd8ecff, .22);
    cairo_set_line_width(cr, 1);
    rounded(cr, b.x + .5, b.y + .5, b.width - 1, b.height - 1, 14.5);
    cairo_stroke(cr);
    for (int i = QUICK_MIRROR; i < QUICK_COUNT; i++)
        if (i != QUICK_MODE && g->button[i].width > 0)
            quick_camera_control(layout, cr, q, i, g->button[i], accent);
}

static void quick_page(PangoLayout *layout, cairo_t *cr, const IslandScene *s, unsigned accent)
{
    const IslandQuick *q = s->quick;
    if (!q || s->width < 260)
        return;
    const QuickLayout g = quick_layout(s);
    if (!s->notch)
        text(layout, cr, "‹  Quay lại", 18, 22, 82, 12, PANGO_WEIGHT_SEMIBOLD,
             PANGO_ALIGN_LEFT, accent, 1);
    if (q->camera_on) {
        quick_camera_page(layout, cr, q, &g, accent);
        return;
    }
    text(layout, cr, q->status ? q->status : "Tiện ích nhanh", g.left, 55, g.span,
         q->status ? 12 : 16, PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT,
         q->status ? accent : 0xf4efe6, 1);
    if (g.meters.width)
        quick_meters(layout, cr, q, g.meters, accent);
    const char *labels[] = {"Wi-Fi", "Bluetooth", "Mic", g.button[3].width < 100 ? "DND" : "Đừng làm phiền",
                            NULL, "Lưu", "Xóa hết"};
    const unsigned colors[] = {0x79baff, 0x9bafff, accent, 0xc6a6ff};
    for (int i = 0; i < 13; i++) {
        const cairo_rectangle_t b = g.button[i];
        if (i == 4 || !b.width)
            continue;
        double cx = b.x + b.width / 2, cy = b.y + b.height / 2;
        if (i < 4) {
            gboolean active = q->state[i] == 1;
            unsigned color = colors[i];
            double r = b.height > 60 ? 21 : 16;
            if (g.paired) {
                ink(cr, active ? color : 0xffffff, active ? .14 : .08);
                rounded(cr, b.x, b.y, b.width, b.height, 22);
                cairo_fill(cr);
                cx = b.x + 33;
            } else
                cy -= 9;
            ink(cr, active ? color : 0xffffff, active ? 1 : .12);
            dot(cr, cx, cy, r);
            quick_symbol(cr, i, cx, cy, active ? 0x102237 : q->state[i] < 0 ? 0x818888 : 0xe6ecef);
            if (g.paired) {
                text(layout, cr, labels[i], b.x + 60, cy - 8, b.width - 64, i == 3 ? 10 : 11,
                     PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, 0xf2f5f8, 1);
                text(layout, cr, q->state[i] < 0 ? "—" : active ? "Bật" : "Tắt",
                     b.x + 63, cy + 10, b.width - 67, 11, PANGO_WEIGHT_MEDIUM,
                     PANGO_ALIGN_LEFT, active ? color : 0xaab4bf, 1);
            } else
                text(layout, cr, labels[i], b.x, b.y + b.height - 8, b.width, 11,
                     PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, active ? color : 0xc0c6ce,
                     q->state[i] < 0 ? .55 : 1);
        } else if (i < 7) {
            unsigned color = i == 6 ? 0xffaaa8 : accent;
            ink(cr, color, .13);
            rounded(cr, b.x, b.y, b.width, b.height, b.height / 2);
            cairo_fill(cr);
            quick_symbol(cr, i, cx - (i == 5 ? 18 : 28), cy, color);
            text(layout, cr, labels[i], b.x + 18, cy, b.width - 21, 11,
                 PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, color, 1);
        } else if (i < 10) {
            const char *item = q->history[i - 7];
            if (!item) {
                if (i == 7)
                    text(layout, cr, "Bấm Lưu để giữ văn bản trong RAM", b.x, cy + 3,
                         b.width + 30, 11, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_CENTER, 0xa9b4bf, 1);
                continue;
            }
            ink(cr, 0xffffff, .08);
            rounded(cr, b.x, b.y, b.width + 30, b.height, 9);
            cairo_fill(cr);
            quick_symbol(cr, 7, b.x + 15, cy, accent);
            text(layout, cr, item, b.x + 30, cy, b.width - 35, 11, PANGO_WEIGHT_MEDIUM,
                 PANGO_ALIGN_LEFT, 0xebeff4, 1);
            quick_symbol(cr, 8, b.x + b.width + 16, cy, 0xffaaa8);
        } else {
            ink(cr, 0xffffff, .07);
            rounded(cr, b.x, b.y, b.width, b.height, 12);
            cairo_fill(cr);
            if (q->icons[i - 10])
                app_banner_icon(cr, q->icons[i - 10], b.x + 3, cy, 28, accent);
            else if (q->favorite[i - 10] && *q->favorite[i - 10]) {
                const char *name = q->favorite[i - 10];
                g_autofree char *letter = g_utf8_substring(name, 0, 1);
                ink(cr, colors[i - 10], .2);
                dot(cr, b.x + 17, cy, 11);
                text(layout, cr, letter, b.x + 6, cy, 22, 12, PANGO_WEIGHT_BOLD,
                     PANGO_ALIGN_CENTER, colors[i - 10], 1);
            }
            text(layout, cr, q->favorite[i - 10] ? q->favorite[i - 10] : "Ứng dụng",
                 b.x + 34, cy, b.width - 39, 11, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xf3f5fc, 1);
        }
    }
}

static IslandScene outgoing_page(const IslandScene *s, IslandQuick *quick)
{
    IslandScene outgoing = *s;
    outgoing.page = outgoing.previous_page;
    outgoing.hover_button = (cairo_rectangle_t){0};
    /* Camera belongs only to the active Quick Tools page. Use live state,
     * never a copy of a frame from before the tools were closed. */
    if (outgoing.page == PAGE_QUICK && outgoing.quick && outgoing.quick->camera_on) {
        *quick = *outgoing.quick;
        quick->camera_on = FALSE;
        quick->frame = NULL;
        outgoing.quick = quick;
    }
    return outgoing;
}

static void notch_page_body(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                            unsigned accent, double offset, double alpha,
                            gboolean include_cover, double music, gboolean notice)
{
    if (alpha <= 0)
        return;
    cairo_save(cr);
    cairo_translate(cr, offset, 0);
    if (alpha < 1)
        cairo_push_group(cr);
    if (s->page == PAGE_HOME) {
        if (include_cover)
            notch_cover(cr, s, accent, music, notice);
        notch_home(layout, cr, s, accent);
    } else if (s->page == PAGE_QUICK) {
        quick_page(layout, cr, s, accent);
    } else if (s->page == PAGE_NOTIFICATIONS) {
        notice_page(layout, cr, s, accent);
    } else if (s->panel) {
        island_panel_draw(cr, s->panel, s->page == PAGE_CALENDAR, s->width, accent);
    }
    if (alpha < 1) {
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, alpha);
    }
    cairo_restore(cr);
}

static void notch_content(PangoLayout *layout, cairo_t *cr, const IslandScene *s,
                          const char *date, unsigned accent)
{
    const double compact = 1 - ease(.10, .52, s->expansion);
    const gboolean audio_hud = audio_notice(s);
    const gboolean notice = audio_hud || s->system_notice;
    const gboolean timer = compact_timer_visible(s);
    const double music = notch_compact_music_alpha(s);
    const double progress = notch_page_progress(s);

    if (s->page == PAGE_HOME) {
        if (notice && compact > 0) {
            if (audio_hud && s->audio_feedback == ISLAND_AUDIO_FEEDBACK_OUTPUT)
                draw_compact_volume(layout, cr, s, accent, compact);
            else if (audio_hud)
                draw_audio_notice(layout, cr, s, accent, compact);
            else
                draw_system_notice(layout, cr, s, notch_compact_y(s), NOTCH_PAD, accent, compact);
        } else if (timer) {
            draw_compact_timer(layout, cr, s, notch_compact_y(s), accent, compact);
        } else if (compact * (1 - music) > 0) {
            notch_clock(layout, cr, s, date, compact * (1 - music));
        }
        const double controls = notch_controls_alpha(s);
        const double cy = notch_compact_y(s);
        if (controls > 0) {
            if (s->demo_media)
                demo_spectrum(cr, s->width - 96, cy, 42, 19, 7, s->elapsed, accent, controls);
            else if (has_live_spectrum(s))
                live_spectrum(cr, s->audio.spectrum, s->width - 96, cy,
                              42, 19, 7, accent, controls);
            playback_button(cr, s->width - NOTCH_COMPACT_BUTTON_INSET, cy, TRUE,
                            s->demo_media || s->media.can_toggle, 13, accent, controls);
        }
        /* Follow the opening capsule across the header until the cover
         * becomes part of a page transition, when it belongs to that body. */
        if (progress == 1)
            notch_cover(cr, s, accent, music, notice || timer);
    }

    if (s->height > NOTCH_HEADER) {
        cairo_save(cr);
        cairo_rectangle(cr, 0, NOTCH_HEADER, s->width, s->height - NOTCH_HEADER);
        cairo_clip(cr);
        if (progress < 1 && island_view_page_enabled(s, s->previous_page)) {
            IslandQuick quick;
            const IslandScene outgoing = outgoing_page(s, &quick);
            notch_page_body(layout, cr, &outgoing, accent,
                            -notch_page_direction(s) * 18 * progress, 1 - progress,
                            TRUE, music, notice || timer);
        }
        notch_page_body(layout, cr, s, accent, island_view_page_offset(s), progress,
                        progress < 1, music, notice || timer);
        cairo_restore(cr);
    }
    notch_header(layout, cr, s, accent);
    quick_camera_header(cr, s, accent);
}

static void draw_scene_content(cairo_t *cr, const IslandScene *scene, unsigned accent);

static gboolean island_uses_moving_cover(const IslandScene *s)
{
    return !compact_timer_visible(s) && (s->dynamic_motion || shared_media_track(s));
}

static CoverSlot island_open_cover(const IslandScene *s)
{
    return island_uses_moving_cover(s) ? island_moving_cover(s, s->dynamic_motion, NULL) :
        (CoverSlot){LIVE_PAD, 45, 49, 49 * .24, island_track_alpha(s)};
}

static CoverSlot cover_raise_frame(const IslandScene *s)
{
    CoverSlot frame = cover_frame(s, s->notch ? notch_cover_slot(s, 1, FALSE) : island_open_cover(s));
    frame.x += island_view_page_offset(s);
    return frame;
}

static double hover_button_radius(const IslandScene *s, cairo_rectangle_t b)
{
    if (custom_cover_frame(s) && s->page == PAGE_HOME && s->media.has_player) {
        const CoverSlot frame = cover_raise_frame(s);
        if (b.x == frame.x && b.y == frame.y && b.width == frame.size && b.height == frame.size)
            return frame.radius;
    }
    return fmin(9, fmin(b.width, b.height) / 2);
}

static void draw_button_highlight(cairo_t *cr, const IslandScene *s, unsigned accent)
{
    const cairo_rectangle_t b = s->hover_button;
    const double press = isfinite(s->button_press) ? CLAMP(s->button_press, 0.0, 1.0) : 0;
    const double radius = hover_button_radius(s, b);
    cairo_save(cr);
    cairo_push_group(cr);
    draw_scene_content(cr, s, accent);
    cairo_pattern_t *content = cairo_pop_group(cr);
    cairo_new_path(cr);

    if (press > 0) {
        /* Paint the rest of the scene at normal size. Only the opted-in
         * button and its ink contract, never the capsule or its neighbors. */
        cairo_save(cr);
        cairo_new_path(cr);
        cairo_rectangle(cr, 0, 0, s->width, s->height);
        cairo_rectangle(cr, b.x, b.y, b.width, b.height);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_clip(cr);
        cairo_set_source(cr, content);
        cairo_paint(cr);
        cairo_restore(cr);

        const double cx = b.x + b.width / 2, cy = b.y + b.height / 2;
        const double scale = 1 - .075 * press;
        cairo_translate(cr, cx, cy);
        cairo_scale(cr, scale, scale);
        cairo_translate(cr, -cx, -cy);
        cairo_rectangle(cr, b.x, b.y, b.width, b.height);
        cairo_clip(cr);
    }
    const gboolean large = b.width * b.height > 5500;
    ink(cr, accent, (large ? .085 : .125) + .055 * press);
    rounded(cr, b.x, b.y, b.width, b.height, radius);
    cairo_fill(cr);

    cairo_set_source(cr, content);
    cairo_paint(cr);
    rounded(cr, b.x, b.y, b.width, b.height, radius);
    cairo_clip(cr);
    /* Tint the actual foreground ink, without flattening white glyphs or text. */
    ink(cr, accent, (large ? .16 : .26) + .10 * press);
    cairo_mask(cr, content);

    cairo_pattern_destroy(content);
    cairo_restore(cr);
}

static void draw_expanded_clock(cairo_t *cr, const IslandScene *s, unsigned accent)
{
    if (!s->expanded_clock || s->width < 1 || s->app_name ||
        (!s->notch && s->system_notice && !audio_notice(s)))
        return;

    /* Use the lower edge of the header: its main row can be filled by
     * shortcuts, legacy sliders or page titles, even at the full width. */
    const double alpha = expanded_alpha(s) * ease(.62, .82, s->expansion) *
        ease(56, 86, s->height);
    if (alpha <= 0)
        return;
    g_autoptr(PangoLayout) layout = pango_cairo_create_layout(cr);
    const double cy = s->notch ? 34 : 40;
    plain_layout(layout, cr, s->expanded_clock, s->width,
        14, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_CENTER, ISLAND_NOTCH_CLOCK_FAMILY);
    g_autoptr(PangoAttrList) attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_font_features_new("tnum=1,lnum=1"));
    pango_layout_set_attributes(layout, attrs);
    ink(cr, mix_neutral(accent, 247, .81), alpha);

    /* Fit actual ink into the center slot, clear of the shortcut/slider row
     * and the first body row, even with a taller or wider clock face. */
    PangoRectangle glyphs, logical;
    pango_layout_get_extents(layout, &glyphs, &logical);
    if (glyphs.width <= 0 || glyphs.height <= 0)
        return;
    const double slot_height = s->notch ? 10 : 16;
    const double scale = fmin(1, fmin(fmin(60, s->width) * PANGO_SCALE / glyphs.width,
                                     slot_height * PANGO_SCALE / glyphs.height));
    cairo_save(cr);
    cairo_translate(cr, s->width / 2, cy);
    cairo_scale(cr, scale, scale);
    /* Center the advance box so changing digits don't move the colon. */
    cairo_move_to(cr, -(logical.x + logical.width / 2.0) / PANGO_SCALE,
                      -(glyphs.y + glyphs.height / 2.0) / PANGO_SCALE);
    pango_cairo_show_layout(cr, layout);
    cairo_restore(cr);
}

static void draw_expanded_notice(cairo_t *cr, const IslandScene *s, unsigned accent)
{
    if (!s->expanded_notice || !*s->expanded_notice || !(s->expansion >= 1) ||
        s->height < 86 || s->app_name || notch_page_progress(s) < 1 ||
        (!s->notch && s->system_notice && !audio_notice(s)))
        return;

    /* The lower edge of the header has a quiet lane to the left of the clock.
     * Quick Tools uses the upper middle instead: the camera can use the lower
     * lane for its mode switch, and the main row only has side controls. */
    const double cx = s->width / 2;
    const gboolean quick = s->page == PAGE_QUICK && s->quick;
    const double cy = quick ? home_header_y(s) : s->notch ? 40 : 39;
    const double height = quick ? 13 : 10;
    const double inset = island_view_side_inset(s, s->y + cy - height / 2);
    double left = fmax(s->notch ? 28 : LIVE_PAD, inset + 6), right = cx - 34;
    if (quick) {
        const double nav_end = s->notch ? notch_home_header_edge(s) : quick_back.x + quick_back.width;
        left = fmax(left, nav_end + 6);
        right = s->notch ? notch_gear_x(s) - NOTCH_HEADER_HIT - 6 : s->width - inset - 6;
        if (quick_header_alpha(s) > 0) {
            const cairo_rectangle_t camera = quick_layout(s).button[4];
            if (s->notch)
                left = fmax(left, camera.x + camera.width + 6);
            else
                right = fmin(right, camera.x - 6);
        }
        const double half = fmin(104, fmin(cx - left, right - cx));
        left = cx - half;
        right = cx + half;
    }
    const double width = right - left;
    if (width < 60)
        return;

    /* Fit the ink, not the font's line box, so diacritics and configurable
     * fonts stay clear of the adjacent rows. Ellipsize unusually long labels. */
    g_autoptr(PangoLayout) layout = pango_cairo_create_layout(cr);
    plain_layout(layout, cr, s->expanded_notice, (width - 2) / .88, 11,
                 PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, NULL);
    PangoRectangle glyphs;
    pango_layout_get_extents(layout, &glyphs, NULL);
    if (glyphs.width <= 0 || glyphs.height <= 0)
        return;
    const double scale = fmin(1, fmin(width * PANGO_SCALE / glyphs.width,
                                     (height - 1) * PANGO_SCALE / glyphs.height));
    cairo_save(cr);
    cairo_rectangle(cr, left, cy - height / 2, width, height);
    cairo_clip(cr);
    cairo_translate(cr, quick ? cx - scale * glyphs.width / (2.0 * PANGO_SCALE) : left, cy);
    cairo_scale(cr, scale, scale);
    cairo_move_to(cr, -glyphs.x / (double)PANGO_SCALE,
                      -(glyphs.y + glyphs.height / 2.0) / PANGO_SCALE);
    ink(cr, accent, 1);
    pango_cairo_show_layout(cr, layout);
    cairo_restore(cr);
}

static gboolean cover_home_visible(const IslandScene *s)
{
    return s->page == PAGE_HOME && !s->app_name && !s->sources_open &&
        !(s->time_open && (s->time_tools || s->agenda_enabled)) &&
        (s->notch || !s->system_notice || audio_notice(s)) &&
        !s->demo_media && s->media.has_player;
}

static void draw_cover_backdrop(cairo_t *cr, const IslandScene *s, double opacity)
{
    if (!cover_home_visible(s) || !cover_image(s->cover_blur))
        return;
    const double alpha = opacity * (s->notch ?
        notch_track_alpha(s) * notch_page_progress(s) : island_track_alpha(s));
    if (alpha <= 0)
        return;

    /* Lay the color wash inside the existing capsule clip. The dark base
     * stays dominant, particularly behind the lower controls and their labels. */
    const int w = cairo_image_surface_get_width(s->cover_blur);
    const int h = cairo_image_surface_get_height(s->cover_blur);
    const double scale = fmax(s->width / w, s->height / h);
    cairo_matrix_t matrix;
    cairo_matrix_init(&matrix, 1 / scale, 0, 0, 1 / scale,
                      (w - s->width / scale) / 2, (h - s->height / scale) / 2);
    cairo_pattern_t *image = cairo_pattern_create_for_surface(s->cover_blur);
    cairo_pattern_set_matrix(image, &matrix);
    cover_sampling(image);
    cairo_pattern_t *scrim = cairo_pattern_create_linear(0, 0, 0, s->height);
    cairo_pattern_add_color_stop_rgba(scrim, 0, 0, 0, 0, .18 * alpha);
    cairo_pattern_add_color_stop_rgba(scrim, .32, 0, 0, 0, .25 * alpha);
    cairo_pattern_add_color_stop_rgba(scrim, 1, 0, 0, 0, .11 * alpha);
    cairo_save(cr);
    cairo_set_source(cr, image);
    cairo_mask(cr, scrim);
    cairo_restore(cr);
    cairo_pattern_destroy(scrim);
    cairo_pattern_destroy(image);
}

static void draw_interactive_content(cairo_t *cr, const IslandScene *s, unsigned accent)
{
    const cairo_rectangle_t b = s->hover_button;
    if (b.width > 0 && b.height > 0 && isfinite(b.width) && isfinite(b.height) &&
        isfinite(b.x) && isfinite(b.y))
        draw_button_highlight(cr, s, accent);
    else
        draw_scene_content(cr, s, accent);
}

static void draw_page_layer(cairo_t *cr, const IslandScene *s, unsigned accent,
                            double weight, gboolean page_notice)
{
    cairo_save(cr);
    cairo_push_group(cr);
    draw_interactive_content(cr, s, accent);
    if (page_notice)
        draw_expanded_notice(cr, s, accent);
    cairo_pop_group_to_source(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
    cairo_paint_with_alpha(cr, weight);
    cairo_restore(cr);
}

static void draw_page_crossfade(cairo_t *cr, const IslandScene *outgoing, const IslandScene *incoming,
                                unsigned accent, double progress, gboolean page_notice)
{
    /* Mix premultiplied ink in a transparent group. Painting the two fades
     * over one another would dim common ink and depend on drawing order. */
    cairo_save(cr);
    cairo_push_group(cr);
    draw_page_layer(cr, outgoing, accent, 1 - progress, page_notice);
    draw_page_layer(cr, incoming, accent, progress, page_notice);
    cairo_pop_group_to_source(cr);
    cairo_paint(cr);
    cairo_restore(cr);
}

void island_view_draw(cairo_t *cr, const IslandScene *scene)
{
    IslandScene fallback;
    if (scene->page_transition && !island_view_page_enabled(scene, scene->page)) {
        fallback = *scene;
        fallback.page = fallback.previous_page = PAGE_HOME;
        fallback.hover_button = (cairo_rectangle_t){0};
        scene = &fallback;
    } else if (!scene->notification_center && (scene->page == PAGE_NOTIFICATIONS ||
                                               scene->previous_page == PAGE_NOTIFICATIONS)) {
        fallback = *scene;
        if (fallback.page == PAGE_NOTIFICATIONS)
            fallback.page = PAGE_HOME;
        if (fallback.previous_page == PAGE_NOTIFICATIONS)
            fallback.previous_page = fallback.page;
        scene = &fallback;
    }
    const double w = scene->width, h = scene->height;
    if (w <= 0 || h <= 0)
        return;
    const gboolean fade = !scene->notch && scene->page_transition &&
        scene->page != scene->previous_page && scene->expansion >= .85 && !scene->app_name &&
        (!scene->system_notice || audio_notice(scene)) &&
        isfinite(scene->page_progress) && scene->page_progress < 1 &&
        island_view_page_enabled(scene, scene->previous_page);
    const double progress = fade ? ease(0, 1, scene->page_progress) : 1;
    IslandQuick quick;
    IslandScene outgoing;
    if (progress < 1)
        outgoing = outgoing_page(scene, &quick);
    const unsigned accent = visible_accent(scene);
    IslandFontOptions font = {scene->font_family, scene->clock_font,
                              scene->font_weight, scene->font_scale};
    void *previous_font = cairo_get_user_data(cr, &island_font_key);
    const cairo_status_t font_status = cairo_set_user_data(cr, &island_font_key, &font, NULL);

    cairo_save(cr);
    cairo_translate(cr, scene->x, scene->y);
    if (scene->shadow) {
        cairo_save(cr);
        cairo_translate(cr, 0, 2);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        for (int i = 9; i > 0; --i) {
            capsule(cr, scene);
            cairo_set_line_width(cr, 2 * i);
            cairo_set_source_rgba(cr, 0, 0, 0, .006 * (10 - i));
            cairo_stroke(cr);
        }
        cairo_restore(cr);
    }
    cairo_new_path(cr);
    capsule(cr, scene);
    if (scene->hide_border)
        cairo_clip(cr);
    else
        cairo_clip_preserve(cr);

    double opacity = scene->surface_opacity;
    if (!isfinite(opacity) || opacity == 0)
        opacity = 1;
    opacity = fmax(.60, fmin(1.0, opacity));
    if (scene->background_rgb & RGB_PRESENT) {
        ink(cr, dark_background(scene->background_rgb), opacity);
        cairo_paint(cr);
    } else if (scene->notch) {
        ink(cr, 0x000000, opacity);
        cairo_paint(cr);
    } else {
        cairo_pattern_t *surface = cairo_pattern_create_linear(0, 0, 0, h);
        cairo_pattern_add_color_stop_rgba(surface, 0, .083, .094, .102, opacity);
        cairo_pattern_add_color_stop_rgba(surface, 1, .043, .054, .060, opacity);
        cairo_set_source(cr, surface);
        cairo_paint(cr);
        cairo_pattern_destroy(surface);
    }
    if (progress < 1 && outgoing.page == PAGE_HOME)
        draw_cover_backdrop(cr, &outgoing, opacity * (1 - progress));
    else if (progress > 0)
        draw_cover_backdrop(cr, scene, opacity * progress);
    if (!scene->hide_border) {
        ink(cr, scene->notch ? 0xffffff : 0xc5e8dd, .19);
        cairo_set_line_width(cr, 2);
        cairo_stroke(cr);
    }

    const gboolean page_notice = progress > 0 && progress < 1 && scene->expanded_notice &&
        ((scene->page == PAGE_QUICK) != (outgoing.page == PAGE_QUICK));
    if (progress > 0 && progress < 1)
        draw_page_crossfade(cr, &outgoing, scene, accent, progress, page_notice);
    else
        draw_interactive_content(cr, progress == 0 ? &outgoing : scene, accent);
    draw_expanded_clock(cr, scene, accent);
    if (!page_notice)
        draw_expanded_notice(cr, progress == 0 ? &outgoing : scene, accent);
    cairo_restore(cr);
    if (font_status == CAIRO_STATUS_SUCCESS)
        cairo_set_user_data(cr, &island_font_key, previous_font, NULL);
}

static char *date_without_clock(const char *date, const char *clock)
{
    const char *separator = g_strrstr(date, " · ");
    if (separator && g_str_equal(separator + sizeof " · " - 1, clock))
        return g_strndup(date, separator - date);
    return g_strdup(g_str_equal(date, clock) ? "" : date);
}

static void draw_scene_content(cairo_t *cr, const IslandScene *scene, unsigned accent)
{
    const double w = scene->width, h = scene->height;
    const char *date = scene->date_time ? scene->date_time : "";
    g_autofree char *date_only = NULL;
    const char *header_date = date;
    /* Leave the full date intact until the compact clock has faded out. */
    if (!scene->notch && scene->expanded_clock && scene->expansion >= .52) {
        date_only = date_without_clock(date, scene->expanded_clock);
        header_date = date_only;
    }
    PangoLayout *layout = pango_cairo_create_layout(cr);
    if (scene->app_name) {
        draw_app_banner(layout, cr, scene, accent);
        g_object_unref(layout);
        return;
    }
    if (scene->time_open && scene->page == PAGE_HOME &&
        (scene->time_tools || scene->agenda_enabled)) {
        draw_time_panel(layout, cr, scene, header_date, accent);
        g_object_unref(layout);
        return;
    }
    if (scene->sources_open && scene->page == PAGE_HOME) {
        draw_source_list(layout, cr, scene, header_date, accent);
        g_object_unref(layout);
        return;
    }
    if (scene->notch) {
        notch_content(layout, cr, scene, date, accent);
        g_object_unref(layout);
        return;
    }
    if (scene->page == PAGE_QUICK) {
        quick_page(layout, cr, scene, accent);
        quick_camera_header(cr, scene, accent);
        g_object_unref(layout);
        return;
    }
    if (scene->page == PAGE_NOTIFICATIONS) {
        notice_page(layout, cr, scene, accent);
        g_object_unref(layout);
        return;
    }
    if (scene->page != PAGE_HOME && scene->panel) {
        panel_header(layout, cr, scene, accent);
        island_panel_draw(cr, scene->panel, scene->page == PAGE_CALENDAR, w, accent);
        g_object_unref(layout);
        return;
    }
    if (scene->system_notice && !audio_notice(scene)) {
        draw_system_notice(layout, cr, scene, h / 2, 10, accent, 1);
        g_object_unref(layout);
        return;
    }
    const double compact = compact_alpha(scene);
    const double controls = compact_controls_alpha(scene);
    const gboolean timer = compact_timer_visible(scene);
    const gboolean dynamic = scene->dynamic_motion && !timer;
    const gboolean shared_track = !timer && (dynamic || shared_media_track(scene));
    const gboolean shared_date = !timer && (dynamic ||
        (scene->elastic_motion && !shared_track && !audio_notice(scene)));
    const gboolean wave = has_live_spectrum(scene);
    const double opened = expanded_alpha(scene);
    double date_width = w - 2 * LIVE_PAD;
    if (!scene->demo_media)
        date_width -= 102;
    if (home_header(scene).first)
        date_width = fmin(date_width, island_header_text_end(scene) - LIVE_PAD);
    if (!dynamic && shared_track)
        draw_shared_track(layout, cr, scene, accent, wave);
    const gboolean compact_clock = !date_only && scene->expansion < .52;
    if (!dynamic && shared_date)
        draw_shared_date(layout, cr, scene, header_date, date_width, compact_clock);
    if (timer) {
        draw_compact_timer(layout, cr, scene, fmin(h, 48) / 2, accent, compact);
    } else if (dynamic) {
        draw_dynamic_content(layout, cr, scene, header_date, date_width, accent, wave,
                             opened, compact_clock);
    } else if (compact > 0 && audio_notice(scene)) {
        draw_audio_notice(layout, cr, scene, accent, compact);
    } else if (compact > 0 && scene->demo_media) {
        if (!shared_track) {
            artwork(cr, 13, 10, 24, compact);
            text(layout, cr, "Midnight City", 46, 22, w - 145, 13,
                 PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xf4efe6, compact);
        }
        if (controls > 0) {
            demo_spectrum(cr, w - 88, 22, 42, 16, 7, scene->elapsed, accent, controls);
            pause_mark(cr, w - COMPACT_BUTTON_INSET, COMPACT_BUTTON_Y, controls);
        }
    } else if (compact > 0 && scene->media.has_player && scene->media.playing) {
        if (!shared_track) {
            live_cover(cr, scene, 13, 10, 24, accent, compact);
            text(layout, cr, track_title(&scene->media), 46, 22, w - (wave ? 138 : 98), 13,
                 PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xf4efe6, compact);
        }
        if (wave && controls > 0)
            live_spectrum(cr, scene->audio.spectrum, w - 84, 22, 40, 15, 7,
                          accent, controls);
        if (controls > 0)
            playback_button(cr, w - COMPACT_BUTTON_INSET, COMPACT_BUTTON_Y,
                            TRUE, scene->media.can_toggle, 13, accent, controls);
    } else if (compact > 0 && !shared_date) {
        positioned_text(layout, cr, date, 12, 17.5, w - 24, 13, PANGO_WEIGHT_SEMIBOLD,
                        PANGO_ALIGN_CENTER, 0xf4efe6, compact, 0, ISLAND_LABEL_FAMILY);
    }
    if (opened > 0) {
        draw_home_shortcuts(layout, cr, scene, home_header(scene), accent);
        if (!shared_date)
            text(layout, cr, header_date, LIVE_PAD, 22, date_width, 13,
                 PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, 0xf4efe6,
                 header_alpha(scene, opened, shared_track));
        if (scene->demo_media)
            expanded_demo(layout, cr, scene, accent, opened, shared_track);
        else {
            expanded_live(layout, cr, scene, accent, opened, shared_track);
            audio_row(layout, cr, scene, &scene->audio, accent, opened);
        }
    }
    g_object_unref(layout);
}

static gboolean auto_slider_interactive(const IslandScene *s)
{
    return s->notch ? notch_header_alpha(s) >= .5 :
                      audio_alpha(s, expanded_alpha(s)) >= .12;
}

static AutoSliders auto_slider_icons(const IslandScene *s, AutoSliders a)
{
    /* Once Volume claims the row, its future footprint belongs to the
     * reveal, even if the old Sun ink is still fading out. */
    if (notch_slider_displaces_sun(s, a))
        a.sun = 0;
    return a;
}

gboolean island_view_slider_icon(const IslandScene *s, int kind, double *cx, double *cy)
{
    const AutoSliders a = auto_slider_icons(s, auto_sliders(s));
    const double x = auto_slider_x(a, kind);
    if (!x || !auto_slider_interactive(s))
        return FALSE;
    if (cx)
        *cx = x;
    if (cy)
        *cy = a.y;
    return TRUE;
}

static int auto_slider_icon_hit(AutoSliders a, double x, double y)
{
    if (fabs(y - a.y) <= SLIDER_ICON_HALF) {
        if (a.volume && fabs(x - a.volume) <= SLIDER_ICON_HALF)
            return SLIDER_VOLUME;
        if (a.sun && fabs(x - a.sun) <= SLIDER_ICON_HALF)
            return SLIDER_BRIGHTNESS;
    }
    return 0;
}

static gboolean slider_pill_contains(AutoSliders a, double left, double x, double y)
{
    if (x < left || x > a.right || fabs(y - a.y) > a.half)
        return FALSE;
    const double endcap = CLAMP(x, left + a.half, a.right - a.half);
    return hypot(x - endcap, y - a.y) <= a.half;
}

int island_view_slider_hover(const IslandScene *s, double x, double y)
{
    if (!s->auto_sliders || !isfinite(x) || !isfinite(y) ||
        !auto_slider_interactive(s) || !island_view_contains(s, x, y))
        return 0;
    x -= s->x;
    y -= s->y;
    const AutoSliders a = auto_sliders(s);
    const int kind = s->slider_kind;
    const int icon = auto_slider_icon_hit(auto_slider_icons(s, a), x, y);
    if (icon)
        return icon;

    const AutoSliders rail = auto_slider_rail(s, a, kind);
    if (!auto_slider_has_rail(rail))
        return 0;
    if (s->notch) {
        /* Reserve the full route for fast horizontal travel, not for clicks.
         * Shortcuts still outside the painted pill keep their own targets. */
        if (!slider_pill_contains(rail, rail.left, x, y))
            return 0;
        const HomeHeader row = home_header(s);
        for (int i = HEADER_TIME; i < HEADER_COUNT; ++i)
            if (row.x[i] && fabs(x - row.x[i]) <= header_slot_half(s) &&
                !notch_slider_covers_slot(s, row.x[i]))
                return 0;
        return kind;
    }
    if (fabs(y - rail.y) <= SLIDER_ICON_HALF &&
        x >= rail.left && x <= fmax(rail.right, auto_slider_x(a, kind)))
        return kind;
    return 0;
}

static double auto_slider_fraction(const IslandScene *s, int kind, double x)
{
    const AutoSliders a = auto_slider_rail(s, auto_sliders(s), kind);
    return auto_slider_has_rail(a) && isfinite(x) &&
        (!s->notch || (s->slider_kind == kind && auto_slider_progress(s) > 0 &&
                       auto_slider_interactive(s))) ?
        CLAMP((x - s->x - a.start) / (a.end - a.start), 0.0, 1.0) : NAN;
}

static IslandHit auto_slider_hit(const IslandScene *s, double x, double y, double *fraction)
{
    if (!auto_slider_interactive(s))
        return ISLAND_HIT_BODY;
    AutoSliders a = auto_sliders(s);
    const double local_x = x - s->x, local_y = y - s->y;
    const int icon = auto_slider_icon_hit(auto_slider_icons(s, a), local_x, local_y);
    if (icon == SLIDER_VOLUME)
        return ISLAND_HIT_OUTPUT_MUTE;
    if (icon == SLIDER_BRIGHTNESS) {
        if (fraction)
            *fraction = NAN;
        return ISLAND_HIT_BRIGHTNESS;
    }
    const int kind = s->slider_kind;
    const double progress = auto_slider_progress(s);
    a = auto_slider_rail(s, a, kind);
    if (progress <= 0 || !auto_slider_has_rail(a))
        return ISLAND_HIT_BODY;

    const double left = slider_reveal_left(s, a, progress);
    if (s->notch && !slider_pill_contains(a, left, local_x, local_y))
        return ISLAND_HIT_BODY;
    if (fabs(local_y - a.y) <= 7 && local_x >= fmax(left, a.start - 4) && local_x <= a.end + 4) {
        if (fraction)
            *fraction = auto_slider_fraction(s, kind, x);
        return kind == SLIDER_VOLUME ? ISLAND_HIT_VOLUME : ISLAND_HIT_BRIGHTNESS;
    }
    const double label = a.left + 4;
    if (kind == SLIDER_BRIGHTNESS && progress > .7 && fabs(local_y - a.y) <= 6 &&
        local_x >= MAX(left, label) && local_x <= label + SLIDER_LABEL_WIDTH) {
        if (fraction)
            *fraction = NAN;
        return ISLAND_HIT_BRIGHTNESS;
    }
    return ISLAND_HIT_BODY;
}

double island_view_volume_fraction(const IslandScene *scene, double x)
{
    if (scene->auto_sliders) {
        const double fraction = auto_slider_fraction(scene, SLIDER_VOLUME, x);
        return scene->notch || isfinite(fraction) ? fraction : 0;
    }
    if (scene->notch && (scene->demo_media || scene->media.has_player)) {
        const double start = notch_header_volume_start(scene);
        const double span = notch_header_volume_end(scene) - start;
        return span > 0 ? CLAMP((x - scene->x - start) / span, 0.0, 1.0) : 0;
    }
    const double start = scene->notch ? NOTCH_DETAILS_X : volume_start(scene);
    const double end = scene->notch ? notch_details_end(scene) : volume_end(scene);
    const double span = end - start;
    if (span <= 0)
        return 0;
    return fmax(0.0, fmin(1.0, (x - scene->x - island_view_page_offset(scene) - start) / span));
}

double island_view_brightness_fraction(const IslandScene *s, double x)
{
    if (!s->has_brightness || s->page != PAGE_HOME || !isfinite(x))
        return NAN;
    if (s->auto_sliders)
        return auto_slider_fraction(s, SLIDER_BRIGHTNESS, x);
    BrightnessControl b;
    double local_x = x - s->x;
    if (!s->notch) {
        if (!audio_split(s))
            return NAN;
        b = legacy_brightness(s);
    } else if (notch_media_home(s)) {
        if (!notch_header_brightness(s, &b)) {
            if (!notch_media_brightness_below(s, &b))
                return NAN;
            local_x -= island_view_page_offset(s);
        }
    } else {
        b = notch_idle_brightness(s);
        local_x -= island_view_page_offset(s);
    }
    const double start = brightness_start(b), span = brightness_end(b) - start;
    return span > 0 ? CLAMP((local_x - start) / span, 0.0, 1.0) : NAN;
}

static gboolean brightness_hit(const IslandScene *s, BrightnessControl b,
                                double x, double y, double local_x, double half_height,
                                double *fraction)
{
    if (fabs(y - b.y) > half_height || local_x < b.left || local_x > b.right)
        return FALSE;
    if (fraction)
        *fraction = local_x >= brightness_start(b) - 3 && local_x <= brightness_end(b) + 3 ?
            island_view_brightness_fraction(s, x) : NAN;
    return TRUE;
}

static double seek_padding(const IslandScene *scene)
{
    return scene->demo_media ? 49 : LIVE_PAD;
}

double island_view_seek_fraction(const IslandScene *scene, double x)
{
    const double start = scene->notch ? NOTCH_DETAILS_X : seek_padding(scene);
    const double end = scene->notch ? notch_details_end(scene) : scene->width - start;
    const double span = end - start;
    return span > 0 ? CLAMP((x - scene->x - island_view_page_offset(scene) - start) /
                            span, 0.0, 1.0) : 0;
}

static gboolean source_chip_hit(double width, double end, double cy,
                                double x, double y, double alpha)
{
    return alpha >= .12 && x >= end - width && x <= end && fabs(y - cy) <= PLAYER_CHIP_HALF;
}

static gboolean artwork_hit(double x, double y, double left, double top, double size)
{
    return x >= left && x <= left + size && y >= top && y <= top + size;
}

static gboolean cover_frame_hit(CoverSlot frame, double x, double y)
{
    if (!artwork_hit(x, y, frame.x, frame.y, frame.size))
        return FALSE;
    const double r = frame.radius;
    const double cx = CLAMP(x, frame.x + r, frame.x + frame.size - r);
    const double cy = CLAMP(y, frame.y + r, frame.y + frame.size - r);
    return hypot(x - cx, y - cy) <= r;
}

gboolean island_view_cover_hit(const IslandScene *s, double x, double y)
{
    if (!cover_home_visible(s) || !isfinite(x) || !isfinite(y) ||
        cover_art_weight(s) <= 0 || !island_view_contains(s, x, y))
        return FALSE;
    x -= s->x;
    y -= s->y;
    CoverSlot slot;
    if (s->notch) {
        const double p = notch_page_progress(s);
        if (p < 1 && y < NOTCH_HEADER)
            return FALSE;
        slot = notch_cover_slot(s, notch_compact_music_alpha(s),
            audio_notice(s) || s->system_notice || compact_timer_visible(s));
        slot.alpha *= p;
        x -= island_view_page_offset(s);
    } else {
        if (!island_uses_moving_cover(s) && !compact_timer_visible(s) && !audio_notice(s) &&
            s->media.playing) {
            const CoverSlot compact = {13, 10, 24, 24 * .24, compact_alpha(s)};
            if (compact.alpha >= .12 &&
                cover_frame_hit(cover_frame(s, compact), x, y))
                return TRUE;
        }
        slot = island_open_cover(s);
    }
    return slot.alpha >= .12 && cover_frame_hit(cover_frame(s, slot), x, y);
}

static gboolean cover_raise_hit(const IslandScene *s, double x, double y, CoverSlot slot,
                                double left, double top, double size)
{
    if (custom_cover_frame(s))
        return cover_frame_hit(cover_frame(s, slot), x, y);
    /* Preserve the original generous raise target for the default cover. */
    return artwork_hit(x, y, left, top, size);
}

static IslandHit option_hit(const IslandMediaSnapshot *m, double x, double y,
                            double shuffle_x, double loop_x, double cy)
{
    if (fabs(y - cy) <= OPTION_HALF) {
        if (m->can_shuffle && fabs(x - shuffle_x) <= OPTION_HALF)
            return ISLAND_HIT_SHUFFLE;
        if (m->can_loop && fabs(x - loop_x) <= OPTION_HALF)
            return ISLAND_HIT_LOOP;
    }
    return ISLAND_HIT_BODY;
}

static IslandHit notch_hit(const IslandScene *s, double surface_x, double surface_y,
                           double *fraction)
{
    const IslandMediaSnapshot *m = &s->media;
    const gboolean demo = s->demo_media;
    const double y = surface_y - s->y;
    const double local_x = surface_x - s->x;
    const double x = local_x - island_view_page_offset(s);
    const double end = notch_details_end(s);

    if ((demo || (m->playing && m->can_toggle)) && notch_controls_alpha(s) >= .12 &&
        hypot(local_x - (s->width - NOTCH_COMPACT_BUTTON_INSET),
              y - notch_compact_y(s)) <= 15)
        return ISLAND_HIT_TOGGLE;

    if (!s->auto_sliders && (demo || s->audio.has_output) &&
        notch_header_hit(s, surface_x, surface_y, notch_speaker_x(s)))
        return ISLAND_HIT_OUTPUT_MUTE;
    if ((demo || s->audio.has_input) && notch_header_hit(s, surface_x, surface_y, notch_mic_x(s)))
        return ISLAND_HIT_INPUT_MUTE;
    BrightnessControl b;
    if (!s->auto_sliders && notch_header_alpha(s) >= .5 && notch_header_brightness(s, &b) &&
        brightness_hit(s, b, surface_x, y, local_x, 11, fraction))
        return ISLAND_HIT_BRIGHTNESS;
    if (!s->auto_sliders && notch_header_volume_visible(s) && notch_header_alpha(s) >= .5 &&
        fabs(y - NOTCH_HEADER_Y) <= 9 && local_x >= notch_header_volume_start(s) - 5 &&
        local_x <= notch_header_volume_end(s) + 5) {
        if (fraction)
            *fraction = island_view_volume_fraction(s, surface_x);
        return ISLAND_HIT_VOLUME;
    }
    if (y < NOTCH_HEADER || notch_page_progress(s) < .12)
        return ISLAND_HIT_BODY;

    if (!s->auto_sliders && notch_media_brightness_below(s, &b) && notch_idle_brightness_alpha(s) >= .12 &&
        brightness_hit(s, b, surface_x, y, x, 7, fraction))
        return ISLAND_HIT_BRIGHTNESS;

    if (!demo && !m->has_player) {
        if (source_chip_hit(IDLE_SOURCE_WIDTH, end, NOTCH_IDLE_SOURCE_Y,
                            x, y, notch_idle_source_alpha(s)))
            return ISLAND_HIT_PLAYER;
        if (!s->auto_sliders && s->has_brightness && notch_idle_brightness_alpha(s) >= .12 &&
            brightness_hit(s, notch_idle_brightness(s), surface_x, y, x, 12, fraction))
            return ISLAND_HIT_BRIGHTNESS;
        if (!s->auto_sliders && s->audio.has_output && notch_home_alpha(s) >= .12 &&
            fabs(y - NOTCH_VOLUME_Y) <= 12 && x >= NOTCH_DETAILS_X - 5 && x <= end + 5) {
            if (fraction)
                *fraction = island_view_volume_fraction(s, surface_x);
            return ISLAND_HIT_VOLUME;
        }
        return ISLAND_HIT_BODY;
    }
    if (player_chip_visible(s, end - NOTCH_DETAILS_X) &&
        source_chip_hit(PLAYER_CHIP_WIDTH, end, 71, x, y, notch_track_alpha(s)))
        return ISLAND_HIT_PLAYER;
    if (raise_alpha(s) >= .5 && notch_cover_travel(s) >= .98 &&
        cover_raise_hit(s, x, y, notch_cover_slot(s, 1, FALSE),
                        NOTCH_COVER_X, NOTCH_COVER_Y, NOTCH_COVER_SIZE))
        return ISLAND_HIT_RAISE;
    if (!demo && notch_options_fit(s) && notch_transport_alpha(s) >= .12) {
        const IslandHit hit = option_hit(m, x, y, notch_option_x(s, -1),
                                         notch_option_x(s, 1), NOTCH_TRANSPORT_Y);
        if (hit != ISLAND_HIT_BODY)
            return hit;
    }
    if ((demo || can_seek(m)) && notch_seek_alpha(s) >= .12 &&
        fabs(y - NOTCH_SEEK_Y) <= 9 &&
        x >= NOTCH_DETAILS_X - 5 && x <= end + 5) {
        if (fraction)
            *fraction = island_view_seek_fraction(s, surface_x);
        return ISLAND_HIT_SEEK;
    }
    if (notch_transport_alpha(s) >= .12 && fabs(y - NOTCH_TRANSPORT_Y) <= 17) {
        const double cx = notch_transport_x(s);
        if ((demo || m->can_previous) && fabs(x - cx + NOTCH_TRANSPORT_STEP) <= 18)
            return ISLAND_HIT_PREVIOUS;
        if ((demo || m->can_toggle) && fabs(x - cx) <= 18)
            return ISLAND_HIT_TOGGLE;
        if ((demo || m->can_next) && fabs(x - cx - NOTCH_TRANSPORT_STEP) <= 18)
            return ISLAND_HIT_NEXT;
    }
    return ISLAND_HIT_BODY;
}

IslandHit island_view_hit(const IslandScene *scene, double x, double y,
                          double *fraction)
{
    if (scene->app_name || scene->sources_open || scene->time_open ||
        !island_view_contains(scene, x, y) || scene->page != PAGE_HOME)
        return ISLAND_HIT_BODY;
    if (scene->auto_sliders) {
        const IslandHit hit = auto_slider_hit(scene, x, y, fraction);
        if (hit != ISLAND_HIT_BODY)
            return hit;
    }
    if (scene->notch)
        return notch_hit(scene, x, y, fraction);
    if (scene->system_notice && !audio_notice(scene))
        return ISLAND_HIT_BODY;

    const IslandMediaSnapshot *m = &scene->media;
    const gboolean demo = scene->demo_media;
    x -= scene->x;
    y -= scene->y;
    const double w = scene->width, h = scene->height;

    const double cy = audio_y(scene);
    const gboolean split = audio_split(scene);
    const double audio_opacity = audio_alpha(scene, expanded_alpha(scene));
    if (scene->auto_sliders) {
        const double mic = w - OUTPUT_X - AUDIO_ICON_WIDTH / 2;
        if ((demo || scene->audio.has_input) && w >= AUDIO_MIN_WIDTH && audio_opacity >= .12 &&
            fabs(y - cy) <= AUDIO_CONTROL_HALF && fabs(x - mic) <= AUDIO_ICON_WIDTH / 2)
            return ISLAND_HIT_INPUT_MUTE;
    }
    if (!scene->auto_sliders && split && audio_opacity >= .12 &&
        brightness_hit(scene, legacy_brightness(scene), x + scene->x,
                       y, x, AUDIO_CONTROL_HALF, fraction))
        return ISLAND_HIT_BRIGHTNESS;
    if (!scene->auto_sliders && (demo || scene->audio.has_output || scene->audio.has_input) &&
        w >= AUDIO_MIN_WIDTH && audio_opacity > 0 &&
        fabs(y - cy) <= AUDIO_CONTROL_HALF) {
        if (x >= OUTPUT_X && x <= OUTPUT_X + (split ? AUDIO_ICON_WIDTH : OUTPUT_WIDTH))
            return ISLAND_HIT_OUTPUT_MUTE;
        const double mic = mic_start(scene);
        if (x >= mic && x <= (split ? mic + AUDIO_ICON_WIDTH : w - OUTPUT_X))
            return ISLAND_HIT_INPUT_MUTE;
        if (x >= volume_start(scene) - 5 && x <= volume_end(scene) + 5) {
            if (fraction)
                *fraction = island_view_volume_fraction(scene, x + scene->x);
            return ISLAND_HIT_VOLUME;
        }
    }
    if (!demo && !m->has_player)
        return source_chip_hit(IDLE_SOURCE_WIDTH, w - LIVE_PAD, IDLE_SOURCE_Y,
                               x, y, idle_source_alpha(scene)) ? ISLAND_HIT_PLAYER : ISLAND_HIT_BODY;

    if (!audio_notice(scene) && !compact_timer_visible(scene) && (demo || m->playing) &&
        compact_controls_alpha(scene) > 0 &&
        fabs(x - (w - COMPACT_BUTTON_INSET)) <= BUTTON_HALF &&
        fabs(y - compact_button_y(scene)) <= BUTTON_HALF)
        return ISLAND_HIT_TOGGLE;

    const double title = island_track_alpha(scene);
    if (player_chip_visible(scene, w - 97) &&
        source_chip_hit(PLAYER_CHIP_WIDTH, w - LIVE_PAD, 70, x, y, title))
        return ISLAND_HIT_PLAYER;
    if (title * raise_alpha(scene) >= .5 &&
        cover_raise_hit(scene, x, y, island_open_cover(scene), LIVE_PAD, 45, 49))
        return ISLAND_HIT_RAISE;
    if (!demo && w >= AUDIO_MIN_WIDTH && buttons_alpha(scene) >= .12) {
        const IslandHit hit = option_hit(m, x, y, island_option_x(scene, -1),
                                         island_option_x(scene, 1), BUTTON_Y);
        if (hit != ISLAND_HIT_BODY)
            return hit;
    }

    double seek_opacity = demo ? expanded_alpha(scene) * ease(175, 186, h)
                               : seek_alpha(scene);
    const double seek_pad = seek_padding(scene);
    const double seek_y = demo ? 159.5 : SEEK_Y;
    if (seek_opacity > 0 && w > seek_pad * 2 &&
        x >= seek_pad - 5 && x <= w - seek_pad + 5 && fabs(y - seek_y) <= 11) {
        if (fraction)
            *fraction = island_view_seek_fraction(scene, x + scene->x);
        return ISLAND_HIT_SEEK;
    }

    double button_opacity = demo ? expanded_alpha(scene) * ease(213, 224, h)
                                 : buttons_alpha(scene);
    const double button_y = demo ? 193 : BUTTON_Y;
    const double button_step = demo ? 43 : BUTTON_STEP;
    if (button_opacity > 0 && fabs(y - button_y) <= BUTTON_HALF) {
        if (fabs(x - (w / 2 - button_step)) <= BUTTON_HALF)
            return ISLAND_HIT_PREVIOUS;
        if (fabs(x - w / 2) <= BUTTON_HALF)
            return ISLAND_HIT_TOGGLE;
        if (fabs(x - (w / 2 + button_step)) <= BUTTON_HALF)
            return ISLAND_HIT_NEXT;
    }
    return ISLAND_HIT_BODY;
}

static gboolean button_bounds(cairo_rectangle_t *out, double x, double y, double w, double h)
{
    if (out)
        *out = (cairo_rectangle_t){x, y, w, h};
    return TRUE;
}

static gboolean button_center(cairo_rectangle_t *out, double x, double y, double w, double h)
{
    return button_bounds(out, x - w / 2, y - h / 2, w, h);
}

static gboolean home_slot_bounds(const IslandScene *s, HeaderSlot slot, cairo_rectangle_t *out)
{
    return button_center(out, home_header(s).x[slot], home_header_y(s),
                         2 * header_slot_half(s), 28);
}

static gboolean notice_button_at(const IslandScene *s, int hit, cairo_rectangle_t *out)
{
    if (hit == 1)
        return home_slot_bounds(s, HEADER_BELL, out);
    const NoticeList g = notice_list(s);
    const double offset = island_view_page_offset(s);
    const double left = g.left + offset, right = g.right + offset;
    if (hit == 2)
        return button_center(out, right - NOTICE_CLEAR_WIDTH / 2.0, NOTICE_CLEAR_Y,
                             NOTICE_CLEAR_WIDTH, 2 * NOTICE_CLEAR_HALF);
    if (hit == 3 || hit == 4)
        return button_bounds(out, hit == 3 ? left : right - NOTICE_PAGE_BUTTON,
                             NOTICE_FOOT_Y - NOTICE_FOOT_HALF, NOTICE_PAGE_BUTTON,
                             2 * NOTICE_FOOT_HALF);
    if (hit >= 20 && hit < 20 + g.shown)
        return button_center(out, right - NOTICE_DELETE_WIDTH / 2.0,
                             NOTICE_ROW_TOP + (hit - 20) * NOTICE_ROW_STEP + NOTICE_ROW_HEIGHT / 2,
                             24, 24);
    if (hit >= 10 && hit < 10 + g.shown) {
        const int i = hit - 10;
        if (s->notices[i].action || s->notices[i].unread)
            return button_bounds(out, left, NOTICE_ROW_TOP + i * NOTICE_ROW_STEP,
                                 right - left - NOTICE_DELETE_WIDTH, NOTICE_ROW_HEIGHT);
    }
    return FALSE;
}

static gboolean source_button_at(const IslandScene *s, int hit, cairo_rectangle_t *out)
{
    const SourceList g = source_list(s);
    if (hit <= -2 && hit >= -4) {
        const int slot = hit == -2 ? 0 : hit == -3 ? 2 : 1;
        return button_center(out, source_button_x(g, slot), g.title_y,
                             SOURCE_BUTTON_WIDTH, 2 * SOURCE_BUTTON_HALF);
    }
    if (hit >= g.offset && hit < g.offset + g.shown)
        return button_bounds(out, g.left, g.row_top + (hit - g.offset) * g.row_step,
                             g.right - g.left, g.row_height);
    return FALSE;
}

static gboolean time_button_at(const IslandScene *s, int hit, cairo_rectangle_t *out)
{
    if (hit == 0)
        return home_slot_bounds(s, HEADER_TIME, out);
    if (hit == 1) {
        const SourceList g = source_list(s);
        return button_center(out, source_button_x(g, 0), g.title_y,
                             SOURCE_BUTTON_WIDTH, 2 * SOURCE_BUTTON_HALF);
    }
    if (hit < 2)
        return FALSE;
    const TimePanel g = time_panel(s);
    if (hit <= 5) {
        const int mode = hit - 2;
        const double step = g.width / g.count;
        return mode != g.mode &&
            button_bounds(out, g.left + (mode - g.first) * step, g.tab_top, step - 4, 25);
    }
    const double cx = s->width / 2;
    if (hit <= 7)
        return button_bounds(out, cx + (hit == 6 ? -101 : 25), g.actions_top,
                             hit == 6 ? 118 : 76, 28);
    return button_bounds(out, cx + (hit == 8 ? -119 : 69), g.card_top + g.card_height / 2 - 16,
                         50, 28);
}

static gboolean panel_button_at(const IslandScene *s, double x, double y, cairo_rectangle_t *out)
{
    if (!s->panel || !island_view_page_enabled(s, s->page) ||
        (s->page != PAGE_CALENDAR && s->page != PAGE_SHELF))
        return FALSE;
    const double offset = island_view_page_offset(s);
    const gboolean calendar = s->page == PAGE_CALENDAR;
    cairo_rectangle_t b;
    x -= offset;
    if (!island_panel_button_at(s->panel, calendar, x, y, s->width, &b))
        return FALSE;
    if (calendar) {
        const guint day = island_panel_day_at(s->panel, x, y, s->width);
        if (day && day == s->panel->selected_day)
            return FALSE;
        if (!day) {
            /* Today (when already current), and arrows at the calendar's
             * limits, may be drawn but their dispatch is a no-op. */
            IslandPanel next = *s->panel;
            island_panel_click(&next, TRUE, island_panel_local_x(x, s->width), y);
            if (next.year == s->panel->year && next.month == s->panel->month)
                return FALSE;
        }
    }
    return button_bounds(out, b.x + offset, b.y, b.width, b.height);
}

static gboolean home_button_at(const IslandScene *s, double x, double y, cairo_rectangle_t *out)
{
    const IslandHit hit = island_view_hit(s, x, y, NULL);
    const IslandMediaSnapshot *m = &s->media;
    const double offset = island_view_page_offset(s);
    const double cy = s->notch ? NOTCH_TRANSPORT_Y : BUTTON_Y;
    const double cx = s->notch ? notch_transport_x(s) + offset : s->width / 2;
    const gboolean live = !s->demo_media && m->has_player;
    switch (hit) {
    case ISLAND_HIT_OUTPUT_MUTE:
    case ISLAND_HIT_INPUT_MUTE: {
        const gboolean output = hit == ISLAND_HIT_OUTPUT_MUTE;
        if (s->demo_media || !(output ? s->audio.has_output : s->audio.has_input))
            return FALSE;
        if (s->notch)
            return button_center(out, output ? notch_speaker_x(s) : notch_mic_x(s),
                                 NOTCH_HEADER_Y, 28, 26);
        if (s->auto_sliders) {
            const double center = output ? auto_sliders(s).volume : s->width - OUTPUT_X -
                                  AUDIO_ICON_WIDTH / 2;
            return button_center(out, center, audio_y(s), AUDIO_ICON_WIDTH, 26);
        }
        const gboolean split = audio_split(s);
        return button_bounds(out, output ? OUTPUT_X : mic_start(s), audio_y(s) - 13,
                             split ? AUDIO_ICON_WIDTH : output ? OUTPUT_WIDTH :
                             MIC_INSET - OUTPUT_X, 26);
    }
    case ISLAND_HIT_TOGGLE:
        return live && m->can_toggle &&
            button_center(out, cx, cy, s->notch ? 34 : 38, s->notch ? 34 : 38);
    case ISLAND_HIT_PREVIOUS:
    case ISLAND_HIT_NEXT: {
        const gboolean next = hit == ISLAND_HIT_NEXT;
        const double step = s->notch ? NOTCH_TRANSPORT_STEP : BUTTON_STEP;
        return live && (next ? m->can_next : m->can_previous) &&
            button_center(out, cx + (next ? step : -step), cy, 34, 32);
    }
    case ISLAND_HIT_SHUFFLE:
    case ISLAND_HIT_LOOP: {
        const int side = hit == ISLAND_HIT_LOOP ? 1 : -1;
        return live && button_center(out, s->notch ? notch_option_x(s, side) + offset :
                                     island_option_x(s, side), cy, 24, 24);
    }
    case ISLAND_HIT_PLAYER: {
        const double right = s->notch ? notch_details_end(s) + offset : s->width - LIVE_PAD;
        const double width = live ? PLAYER_CHIP_WIDTH : IDLE_SOURCE_WIDTH;
        const double center = live ? (s->notch ? 71 : 70) :
                              s->notch ? NOTCH_IDLE_SOURCE_Y : IDLE_SOURCE_Y;
        return !s->demo_media && button_center(out, right - width / 2, center,
                                               width, 2 * PLAYER_CHIP_HALF);
    }
    case ISLAND_HIT_RAISE: {
        if (live && custom_cover_frame(s)) {
            const CoverSlot frame = cover_raise_frame(s);
            return button_bounds(out, frame.x, frame.y, frame.size, frame.size);
        }
        return live && (s->notch ?
            button_bounds(out, NOTCH_COVER_X + offset, NOTCH_COVER_Y, NOTCH_COVER_SIZE, NOTCH_COVER_SIZE) :
            button_bounds(out, LIVE_PAD, 45, 49, 49));
    }
    default: /* Scroll-only icons and tracks must not look like click targets. */
        return FALSE;
    }
}

gboolean island_view_button_at(const IslandScene *s, double x, double y, cairo_rectangle_t *bounds)
{
    if (!(s->expansion >= .85) || s->app_name || !isfinite(x) || !isfinite(y) ||
        !island_view_contains(s, x, y))
        return FALSE;
    if (island_view_quick_hit(s, x, y))
        return home_slot_bounds(s, HEADER_QUICK, bounds);
    if (s->page == PAGE_QUICK) {
        int action = island_view_quick_action(s, x, y);
        if (action >= 0) {
            cairo_rectangle_t b = quick_layout(s).button[action];
            const double offset = action == 4 ? 0 : island_view_page_offset(s);
            return button_bounds(bounds, b.x + offset, b.y, b.width, b.height);
        }
        if (!s->notch && island_view_nav_hit(s, x, y, NULL))
            return button_bounds(bounds, quick_back.x, quick_back.y, quick_back.width, quick_back.height);
    }
    if (island_view_control_hit(s, x, y))
        return home_slot_bounds(s, HEADER_CONTROL, bounds);
    const int notice = island_view_notice_hit(s, x, y);
    if (notice)
        return notice_button_at(s, notice, bounds);
    const int time = island_view_time_hit(s, x, y);
    if (time >= 0 || (s->time_open && (s->time_tools || s->agenda_enabled)))
        return time_button_at(s, time, bounds);
    if (s->sources_open)
        return source_button_at(s, island_view_source_hit(s, x, y), bounds);

    if (island_view_settings_hit(s, x, y))
        return button_center(bounds, notch_gear_x(s), NOTCH_HEADER_Y, 28, 26);
    IslandPage page;
    if (s->notch && island_view_nav_hit(s, x, y, &page)) {
        if (page == s->page)
            return FALSE;
        if (page == PAGE_CALENDAR) {
            const double left = NOTCH_CALENDAR_X + island_view_page_offset(s);
            return button_bounds(bounds, left, NOTCH_COVER_Y,
                                 notch_calendar_end(s) - NOTCH_CALENDAR_X, 130);
        }
        return home_slot_bounds(s, page == PAGE_HOME ? HEADER_HOME : HEADER_SHELF, bounds);
    }
    if (s->page == PAGE_QUICK)
        return FALSE;
    const double local_x = x - s->x, local_y = y - s->y;
    if (s->page != PAGE_HOME) {
        if (!s->notch && local_y < NOTCH_HEADER) {
            if (local_x < 100 && (s->panel || s->page == PAGE_NOTIFICATIONS))
                return button_bounds(bounds, 18, 10, 82, 24);
            const gboolean switch_page = s->page == PAGE_CALENDAR ? !s->no_file_shelf :
                                         s->page == PAGE_SHELF && !s->no_calendar;
            return s->panel && switch_page && local_x > s->width - 100 &&
                button_bounds(bounds, s->width - 100, 10, 82, 24);
        }
        if (local_y < NOTCH_HEADER ||
            (s->notch && s->previous_page != s->page && s->page_progress < .25))
            return FALSE;
        return panel_button_at(s, local_x, local_y, bounds);
    }
    if (!s->notch && local_y < NOTCH_HEADER)
        return island_view_shelf_hit(s, x, y) && home_slot_bounds(s, HEADER_SHELF, bounds);
    return home_button_at(s, x, y, bounds);
}
