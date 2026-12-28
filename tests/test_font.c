#include "island_font.h"
#include "island_view.h"

static cairo_surface_t *render(const IslandScene *scene)
{
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                          scene->width, scene->height);
    cairo_t *cr = cairo_create(surface);
    IslandFontOptions previous = {.family = "serif"};
    g_assert_cmpint(cairo_set_user_data(cr, &island_font_key, &previous, NULL), ==,
                    CAIRO_STATUS_SUCCESS);
    island_view_draw(cr, scene);
    g_assert_true(cairo_get_user_data(cr, &island_font_key) == &previous);
    g_assert_cmpint(cairo_status(cr), ==, CAIRO_STATUS_SUCCESS);
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    return surface;
}

static unsigned changes(cairo_surface_t *before, cairo_surface_t *after,
                        int left, int top, int right, int bottom)
{
    const unsigned char *a = cairo_image_surface_get_data(before);
    const unsigned char *b = cairo_image_surface_get_data(after);
    const int stride = cairo_image_surface_get_stride(before);
    unsigned pixels = 0;
    for (int y = top; y < bottom; ++y)
        for (int x = left; x < right; ++x)
            pixels += ((const guint32 *)(a + y * stride))[x] !=
                      ((const guint32 *)(b + y * stride))[x];
    return pixels;
}

static void check_banner_name_sizes(void)
{
    double previous = 13;
    unsigned sizes = 1;
    for (int i = 0; i <= 4096; ++i) {
        const double details = i / 4096.0;
        const double size = island_banner_name_size(details);
        g_assert_cmpfloat(size, <=, previous);
        g_assert_cmpfloat(fabs(size - (13 - 2 * details)), <=, 0.125);
        if (size != previous)
            sizes++;
        previous = size;
    }
    g_assert_cmpfloat(island_banner_name_size(0), ==, 13);
    g_assert_cmpfloat(island_banner_name_size(1), ==, 11);
    g_assert_cmpuint(sizes, ==, 9);
}

static void check_compact(void)
{
    for (int mode = 0; mode < 3; ++mode) {
        IslandScene s = {.width = 192, .height = 36, .radius = 18, .round_top = TRUE,
                         .elastic_motion = mode != 0,
                         .dynamic_motion = mode == 2, .date_time = "23/12 · 16:48"};
        cairo_surface_t *original = render(&s);
        s.font_weight = "default";
        s.font_scale = 100;
        cairo_surface_t *default_clock = render(&s);
        g_assert_cmpuint(changes(original, default_clock, 0, 0, s.width, s.height), ==, 0);
        s.font_family = "monospace";
        cairo_surface_t *inherited = render(&s);
        g_assert_cmpuint(changes(original, inherited, 24, 6, 168, 30), >, 40);
        s.font_family = "serif";
        s.clock_font = "monospace";
        cairo_surface_t *custom = render(&s);
        g_assert_cmpuint(changes(inherited, custom, 0, 0, s.width, s.height), ==, 0);
        cairo_surface_destroy(custom);
        cairo_surface_destroy(inherited);
        cairo_surface_destroy(default_clock);
        cairo_surface_destroy(original);
    }
}

static void check_panel_and_expanded(void)
{
    IslandPanel panel = {.year = 2026, .month = 12, .selected_day = 23, .lunar_dates = TRUE};
    IslandScene s = {.width = 680, .height = ISLAND_CALENDAR_HEIGHT,
                     .radius = 28,
                     .expansion = 1, .page = PAGE_CALENDAR, .page_progress = 1,
                     .panel = &panel, .date_time = "23/12", .expanded_clock = "16:48"};
    cairo_surface_t *original = render(&s);
    s.clock_font = "monospace";
    cairo_surface_t *clock_only = render(&s);
    g_assert_cmpuint(changes(original, clock_only, 0, 48, s.width, s.height), ==, 0);
    g_assert_cmpuint(changes(original, clock_only, 0, 26, s.width, 48), >, 20);
    s.font_family = "serif";
    s.font_weight = "bold";
    s.font_scale = 120;
    cairo_surface_t *custom = render(&s);
    g_assert_cmpuint(changes(original, custom, 0, 48, s.width, s.height), >, 150);
    s.expanded_clock = NULL;
    cairo_surface_t *no_clock = render(&s);
    const int x = s.width / 2, y = 34;
    const unsigned left = changes(custom, no_clock, x - 30, y - 8, x, y + 8);
    const unsigned right = changes(custom, no_clock, x, y - 8, x + 30, y + 8);
    g_assert_cmpuint(left, >, 40);
    g_assert_cmpuint(right, >, 40);
    g_assert_cmpuint(changes(custom, no_clock, 0, 0, s.width, s.height), ==, left + right);
    cairo_surface_destroy(no_clock);
    cairo_surface_destroy(custom);
    cairo_surface_destroy(clock_only);
    cairo_surface_destroy(original);
}

static void check_weight_and_scale(void)
{
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t *cr = cairo_create(surface);
    PangoLayout *layout = pango_cairo_create_layout(cr);
    IslandFontOptions options = {0};
    g_assert_cmpint(cairo_set_user_data(cr, &island_font_key, &options, NULL), ==,
                    CAIRO_STATUS_SUCCESS);
    const char *weights[] = {NULL, "default", "normal", "medium", "bold"};
    const PangoWeight expected[] = {PANGO_WEIGHT_SEMIBOLD, PANGO_WEIGHT_SEMIBOLD,
                                   PANGO_WEIGHT_NORMAL, PANGO_WEIGHT_MEDIUM, PANGO_WEIGHT_BOLD};
    const int scales[] = {0, 100, 85, 120, 120};
    const int sizes[] = {20, 20, 17, 24, 24};
    for (guint i = 0; i < G_N_ELEMENTS(weights); ++i) {
        options.weight = weights[i];
        options.scale = scales[i];
        g_assert_cmpint(island_font_apply(layout, cr, ISLAND_NOTCH_CLOCK_FAMILY, TRUE,
                                         20, PANGO_WEIGHT_SEMIBOLD), ==, i >= 2);
        const PangoFontDescription *font = pango_layout_get_font_description(layout);
        g_assert_cmpstr(pango_font_description_get_family(font), ==, ISLAND_NOTCH_CLOCK_FAMILY);
        g_assert_cmpint(pango_font_description_get_size(font), ==, sizes[i] * PANGO_SCALE);
        g_assert_cmpint(pango_font_description_get_weight(font), ==, expected[i]);
    }
    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
}

static void check_slider_clearance(void)
{
    IslandScene s = {.width = 440, .height = 208, .radius = 28,
                     .expansion = 1, .date_time = "23/12",
                     .font_family = "serif", .clock_font = "monospace",
                     .font_scale = 120, .font_weight = "bold",
                     .no_calendar = TRUE, .auto_sliders = TRUE,
                     .audio = {.has_output = TRUE, .output_volume = .68, .has_input = TRUE},
                     .has_brightness = TRUE, .screen_percent = 72, .slider_progress = 1,
                     .notification_center = TRUE, .quick = &(IslandQuick){.enabled = {TRUE}},
                     .time_tools = TRUE};
    for (int slider = 1; slider <= 2; ++slider) {
        s.slider_kind = slider;
        s.expanded_clock = NULL;
        cairo_surface_t *without = render(&s);
        s.expanded_clock = "16:48";
        cairo_surface_t *with = render(&s);
        const unsigned char *a = cairo_image_surface_get_data(without);
        const unsigned char *b = cairo_image_surface_get_data(with);
        const int stride = cairo_image_surface_get_stride(without);
        g_assert_cmpuint(changes(without, with, 190, 29, 250, 40), >, 80);
        for (int y = 29; y < 40; ++y) {
            for (int x = 190; x < 250; ++x) {
                const guint32 original = ((const guint32 *)(a + y * stride))[x];
                if (original != ((const guint32 *)(b + y * stride))[x])
                    g_assert_cmpuint((original >> 8) & 0xff, <, 100);
            }
        }
        cairo_surface_destroy(with);
        cairo_surface_destroy(without);
    }
}

static void check_clock_tint(void)
{
    IslandScene s = {.width = 440, .height = 208, .radius = 28,
                     .expansion = 1, .date_time = "23/12",
                     .expanded_clock = "23:51", .accent = 0xffb300};
    const int x = s.width / 2, y = 34;
    cairo_surface_t *warm = render(&s);
    s.accent = 0x54ccff;
    cairo_surface_t *cool = render(&s);
    g_assert_cmpuint(changes(warm, cool, x - 22, y - 6, x + 22, y + 6), >, 60);
    s.expanded_clock = "11:11";
    cairo_surface_t *other = render(&s);
    g_assert_cmpuint(changes(cool, other, x - 1, y - 5, x + 1, y + 5), ==, 0);
    cairo_surface_destroy(other);
    cairo_surface_destroy(cool);
    cairo_surface_destroy(warm);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/font/banner-name-sizes", check_banner_name_sizes);
    g_test_add_func("/font/compact", check_compact);
    g_test_add_func("/font/panel-and-expanded", check_panel_and_expanded);
    g_test_add_func("/font/weight-and-scale", check_weight_and_scale);
    g_test_add_func("/font/slider-clearance", check_slider_clearance);
    g_test_add_func("/font/clock-tint", check_clock_tint);
    return g_test_run();
}
