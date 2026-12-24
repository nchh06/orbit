#include "island_holidays.h"
#include "island_panel.h"

static void shelf_add_and_release(void)
{
    IslandPanel panel = {0};
    g_autoptr(GFile) remote = g_file_new_for_uri("https://example.invalid/photo.png");
    g_autoptr(GFile) duplicate = g_file_new_for_path("/tmp/island-fixture-0");
    gpointer held = NULL;

    g_assert_false(island_panel_add(&panel, NULL));
    g_assert_false(island_panel_add(&panel, remote));
    for (guint i = 0; i < ISLAND_PANEL_FILE_LIMIT; ++i) {
        g_autofree char *path = g_strdup_printf("/tmp/island-fixture-%u", i);
        g_autoptr(GFile) file = g_file_new_for_path(path);
        g_assert_true(island_panel_add(&panel, file));
        if (i == 0) {
            held = file;
            g_object_add_weak_pointer(G_OBJECT(file), &held);
            g_assert_false(island_panel_add(&panel, duplicate));
        }
    }
    g_assert_nonnull(held);
    g_assert_cmpuint(panel.count, ==, 4);
    g_autoptr(GFile) extra = g_file_new_for_path("/tmp/island-fixture-extra");
    g_assert_false(island_panel_add(&panel, extra));
    g_assert_true(island_panel_file_at(&panel, 100, 100) == held);
    g_assert_null(island_panel_file_at(&panel, 34, 101));
    g_assert_null(island_panel_file_at(&panel, 299, 101));
    g_assert_null(island_panel_file_at(&panel, 34, 120));
    g_assert_null(island_panel_file_at(&panel, 34, 30));
    g_assert_null(island_panel_file_at(&panel, 17, 101));
    GFile *next = island_panel_file_at(&panel, 110, 142);
    g_assert_nonnull(next);

    island_panel_click(&panel, TRUE, 299, 101);
    island_panel_click(&panel, FALSE, 100, 100);
    g_assert_cmpuint(panel.count, ==, 4);
    g_assert_false(panel.selected[0]);
    island_panel_click(&panel, FALSE, 299, 101);
    g_assert_null(held);
    g_assert_cmpuint(panel.count, ==, 3);
    g_assert_true(island_panel_file_at(&panel, 110, 101) == next);
    g_assert_null(island_panel_file_at(&panel, 110, 224));
    g_assert_true(island_panel_add(&panel, extra));

    island_panel_clear(&panel);
    g_assert_cmpuint(panel.count, ==, 0);
    g_assert_null(island_panel_file_at(&panel, 110, 101));
    island_panel_clear(&panel);
}

static void assert_month(const IslandPanel *panel, guint year, guint month)
{
    g_assert_cmpuint(panel->year, ==, year);
    g_assert_cmpuint(panel->month, ==, month);
}

static void calendar_navigation(void)
{
    IslandPanel panel = {.year = 2024, .month = 1};
    island_panel_click(&panel, TRUE, 270, 64);
    assert_month(&panel, 2023, 12);
    island_panel_click(&panel, TRUE, 302, 64);
    assert_month(&panel, 2024, 1);
    island_panel_click(&panel, TRUE, 302, 30);
    island_panel_click(&panel, TRUE, 302, 95);
    island_panel_click(&panel, FALSE, 302, 64);
    assert_month(&panel, 2024, 1);
    island_panel_click(&panel, TRUE, 302, 64);
    assert_month(&panel, 2024, 2);
    island_panel_click(&panel, TRUE, 210, 64);
    assert_month(&panel, 0, 0);

    panel = (IslandPanel){.year = 1, .month = 1};
    island_panel_click(&panel, TRUE, 270, 64);
    assert_month(&panel, 1, 1);
    panel = (IslandPanel){.year = 9999, .month = 12};
    island_panel_click(&panel, TRUE, 302, 64);
    assert_month(&panel, 9999, 12);
    island_panel_clear(&panel);
    assert_month(&panel, 0, 0);
}

static guint32 pixel(cairo_surface_t *surface, int x, int y)
{
    cairo_surface_flush(surface);
    const guint8 *row = cairo_image_surface_get_data(surface) +
                        y * cairo_image_surface_get_stride(surface);
    return ((const guint32 *)row)[x];
}

static void erase(cairo_t *cr)
{
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_restore(cr);
}

static void body_render(void)
{
    IslandPanel panel = {0};
    const guint32 accent = 0x9addcc;
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 344, ISLAND_CALENDAR_HEIGHT);
    cairo_t *cr = cairo_create(surface);
    const double width = 344;

    island_panel_draw(cr, &panel, FALSE, width, accent);
    g_assert_cmphex(pixel(surface, 26, 100), !=, 0); /* Empty drop area after centering. */
    g_assert_cmphex(pixel(surface, 20, 100), ==, 0);
    g_assert_cmphex(pixel(surface, 170, 39), ==, 0);

    erase(cr);
    g_autoptr(GFile) file = g_file_new_for_path(
        "/tmp/Tệp có tên dài – bản nháp nội dung dành cho giao diện lịch và khay tạm.pdf");
    for (guint i = 0; i < ISLAND_PANEL_FILE_LIMIT - 1; ++i) {
        g_autofree char *path = g_strdup_printf("/tmp/island-render-%u", i);
        g_autoptr(GFile) other = g_file_new_for_path(path);
        g_assert_true(island_panel_add(&panel, other));
    }
    g_assert_true(island_panel_add(&panel, file));
    island_panel_draw(cr, &panel, FALSE, width, accent);
    g_assert_cmphex(pixel(surface, 302, 224), !=, 0); /* Last row ×. */
    g_assert_cmphex(pixel(surface, 170, 258), ==, 0);

    erase(cr);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autoptr(GDateTime) first = g_date_time_add_days(now, 1 - g_date_time_get_day_of_month(now));
    int cell = g_date_time_get_day_of_week(first) - 1 + g_date_time_get_day_of_month(now) - 1;
    int x = 4 + (int)(18 + (300.0 / 7) * (cell % 7 + .5));
    int y = 102 + 32 * (cell / 7) + 16;
    island_panel_draw(cr, &panel, TRUE, width, accent);
    guint filled = 0;
    for (int py = y - 7; py <= y + 7; ++py)
        for (int px = x - 7; px <= x + 7; ++px)
            filled += pixel(surface, px, py) == 0xff9addcc;
    g_assert_cmpuint(filled, >, 25); /* Default today is a filled accent circle. */

    erase(cr);
    panel.year = 2021;
    panel.month = 8; /* Six rows: 30 and 31 fall in the last row. */
    island_panel_draw(cr, &panel, TRUE, width, accent);
    guint visible = 0;
    for (int py = 262; py < 294; ++py)
        for (int px = 22; px < 100; ++px)
            visible += pixel(surface, px, py) != 0;
    g_assert_cmpuint(visible, >, 0);
    g_assert_cmphex(pixel(surface, 170, 303), !=, 0); /* Footer rule below the sixth row. */
    g_assert_cmpint(cairo_status(cr), ==, CAIRO_STATUS_SUCCESS);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    island_panel_clear(&panel);
}

static void local_coordinates(void)
{
    g_assert_cmpfloat(island_panel_local_x(302, 336), ==, 302);
    g_assert_cmpfloat(island_panel_local_x(230, 192), ==, 302);
    g_assert_cmpfloat(island_panel_local_x(314, 360), ==, 302);
    g_assert_cmpfloat(island_panel_local_x(0, 520), <, 18);
    g_assert_cmpfloat(island_panel_local_x(520, 520), >, 318);

    /* The right gutter stays outside all hit targets throughout the wide range. */
    const double widths[] = {361, 420, 520, 538};
    for (guint i = 0; i < G_N_ELEMENTS(widths); ++i) {
        IslandPanel panel = {.year = 2024, .month = 1};
        const double w = widths[i];
        island_panel_click(&panel, TRUE, island_panel_local_x(w - 40, w), 64);
        assert_month(&panel, 2024, 2);
        island_panel_click(&panel, TRUE, island_panel_local_x(w - 20, w), 64);
        assert_month(&panel, 2024, 2);
    }
}

static void wide_body_and_hits(void)
{
    IslandPanel panel = {.year = 2024, .month = 1};
    const guint32 accent = 0x9addcc;
    const double width = 520;
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 520, ISLAND_CALENDAR_HEIGHT);
    cairo_t *cr = cairo_create(surface);

    island_panel_draw(cr, &panel, FALSE, width, accent);
    g_assert_cmphex(pixel(surface, 35, 101), !=, 0); /* Empty well fills the wide body. */
    g_assert_cmphex(pixel(surface, 485, 101), !=, 0);
    g_assert_cmphex(pixel(surface, 260, 39), ==, 0);

    erase(cr);
    g_autoptr(GFile) file = g_file_new_for_path("/tmp/wide-panel-fixture.pdf");
    g_assert_true(island_panel_add(&panel, file));
    island_panel_draw(cr, &panel, FALSE, width, accent);
    g_assert_cmphex(pixel(surface, 29, 101), ==, 0);
    g_assert_cmphex(pixel(surface, 491, 101), ==, 0);
    g_assert_cmphex(pixel(surface, 420, 101), !=, 0); /* Extended file surface. */
    g_assert_cmpuint(pixel(surface, 469, 101) >> 24, >, 170); /* Visible ×. */
    g_assert_true(island_panel_file_at(&panel, island_panel_local_x(180, width), 100) == file);
    g_assert_true(island_panel_file_at(&panel, island_panel_local_x(367, width), 101) == file);
    g_assert_null(island_panel_file_at(&panel, island_panel_local_x(368, width), 101));
    g_assert_null(island_panel_file_at(&panel, island_panel_local_x(469, width), 101));
    g_assert_null(island_panel_file_at(&panel, island_panel_local_x(420, width), 39));
    island_panel_click(&panel, FALSE, island_panel_local_x(449, width), 101);
    island_panel_click(&panel, FALSE, island_panel_local_x(488, width), 101);
    g_assert_cmpuint(panel.count, ==, 1);
    island_panel_click(&panel, FALSE, island_panel_local_x(469, width), 101);
    g_assert_cmpuint(panel.count, ==, 0);

    erase(cr);
    island_panel_draw(cr, &panel, TRUE, width, accent);
    g_assert_cmpuint(pixel(surface, 438, 63) >> 24, >, 100); /* Previous chevron. */
    g_assert_cmpuint(pixel(surface, 473, 63) >> 24, >, 100); /* Next chevron. */
    g_assert_cmphex(pixel(surface, 355, 64), !=, 0); /* Today pill. */
    g_assert_cmphex(pixel(surface, 418, 64), ==, 0); /* Between Today and Previous. */
    g_assert_cmphex(pixel(surface, 130, 100), !=, 0); /* Grid rule on the left. */
    g_assert_cmphex(pixel(surface, 450, 315), !=, 0); /* Detail card extends to the final row. */
    island_panel_click(&panel, TRUE, island_panel_local_x(438, width), 63);
    assert_month(&panel, 2023, 12);
    island_panel_click(&panel, TRUE, island_panel_local_x(473, width), 63);
    assert_month(&panel, 2024, 1);
    island_panel_click(&panel, TRUE, island_panel_local_x(418, width), 64);
    island_panel_click(&panel, TRUE, island_panel_local_x(355, width), 39);
    assert_month(&panel, 2024, 1);
    island_panel_click(&panel, TRUE, island_panel_local_x(355, width), 64);
    assert_month(&panel, 0, 0);

    erase(cr);
    panel.year = 2021;
    panel.month = 8;
    island_panel_draw(cr, &panel, TRUE, width, accent);
    guint visible = 0;
    for (int py = 287; py < 324; ++py)
        for (int px = 32; px < 110; ++px)
            visible += pixel(surface, px, py) != 0;
    g_assert_cmpuint(visible, >, 0);

    g_assert_cmpint(cairo_status(cr), ==, CAIRO_STATUS_SUCCESS);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    island_panel_clear(&panel);
}

static void shelf_actions(void)
{
    IslandPanel panel = {.capacity = ISLAND_SHELF_MAX, .year = 2024, .month = 4};
    for (guint i = 0; i < ISLAND_SHELF_MAX; ++i) {
        g_autofree char *path = g_strdup_printf("/tmp/orbit-shelf-%u", i);
        g_autoptr(GFile) file = g_file_new_for_path(path);
        g_assert_true(island_panel_add(&panel, file));
    }
    g_autoptr(GFile) extra = g_file_new_for_path("/tmp/orbit-shelf-extra");
    g_assert_false(island_panel_add(&panel, extra));
    guint index;
    g_assert_cmpint(island_panel_shelf_hit(&panel, 282, 62, &index), ==, SHELF_NONE);
    g_assert_cmpint(island_panel_shelf_hit(&panel, 306, 62, &index), ==, SHELF_NEXT);
    g_assert_cmpuint(index, ==, G_MAXUINT);
    for (guint i = 0; i < ISLAND_SHELF_MAX; ++i)
        island_panel_click(&panel, FALSE, 306, 62);
    g_assert_cmpuint(panel.offset, ==, ISLAND_SHELF_MAX - ISLAND_SHELF_ROWS);
    g_assert_cmpint(island_panel_shelf_hit(&panel, 306, 62, NULL), ==, SHELF_NONE);
    g_assert_cmpint(island_panel_shelf_hit(&panel, 33, 224, &index), ==, SHELF_SELECT);
    g_assert_cmpuint(index, ==, 15);
    g_assert_true(island_panel_file_at(&panel, 110, 224) == panel.files[index]);
    GFile *moved = panel.files[index];
    gpointer held = moved;
    g_object_add_weak_pointer(G_OBJECT(moved), &held);
    panel.details[index] = g_strdup("PNG · 9 kB");
    cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 9);
    cairo_surface_reference(image);
    panel.thumbnails[index] = image;
    island_panel_shelf_action(&panel, SHELF_SELECT, index);
    island_panel_shelf_action(&panel, SHELF_PIN, index);
    g_assert_true(panel.files[0] == moved);
    g_assert_true(panel.pinned[0]);
    g_assert_true(panel.selected[0]);
    g_assert_cmpstr(panel.details[0], ==, "PNG · 9 kB");
    g_assert_true(panel.thumbnails[0] == image);
    g_assert_cmpuint(panel.offset, ==, 0);
    GFile *before = panel.files[1], *next = panel.files[2];
    island_panel_shelf_action(&panel, SHELF_PIN, 2);
    g_assert_true(panel.files[0] == moved);
    g_assert_true(panel.files[1] == next);
    g_assert_true(panel.files[2] == before);
    island_panel_shelf_action(&panel, SHELF_PIN, 0);
    g_assert_true(panel.files[0] == next);
    g_assert_true(panel.files[1] == moved);
    g_assert_false(panel.pinned[1]);
    island_panel_shelf_action(&panel, SHELF_REMOVE, 1);
    g_assert_null(held);
    g_assert_cmpuint(cairo_surface_get_reference_count(image), ==, 1);
    cairo_surface_destroy(image);
    g_assert_true(panel.files[1] == before);
    g_assert_false(panel.selected[1]);
    g_assert_true(island_panel_add(&panel, extra));
    g_assert_true(panel.files[ISLAND_SHELF_MAX - 1] == extra);
    island_panel_shelf_action(&panel, SHELF_CLEAR, G_MAXUINT);
    for (guint i = 0; i < ISLAND_SHELF_MAX; ++i) {
        g_assert_null(panel.files[i]);
        g_assert_null(panel.details[i]);
        g_assert_null(panel.thumbnails[i]);
        g_assert_false(panel.pinned[i]);
        g_assert_false(panel.selected[i]);
    }
    g_assert_cmpuint(panel.count, ==, 0);
    g_assert_cmpuint(panel.offset, ==, 0);
    g_assert_cmpuint(panel.capacity, ==, ISLAND_SHELF_MAX);
    assert_month(&panel, 2024, 4);
    panel.capacity = 1;
    g_assert_true(island_panel_add(&panel, extra));
    g_autoptr(GFile) other = g_file_new_for_path("/tmp/orbit-shelf-other");
    g_assert_false(island_panel_add(&panel, other));
    island_panel_clear(&panel);
}

static void shelf_button_geometry(void)
{
    IslandPanel panel = {.capacity = 7};
    for (guint i = 0; i + 1 < panel.capacity; ++i) {
        g_autofree char *path = g_strdup_printf("/tmp/orbit-layout-%u.png", i);
        g_autoptr(GFile) file = g_file_new_for_path(path);
        g_assert_true(island_panel_add(&panel, file));
    }
    island_panel_shelf_action(&panel, SHELF_NEXT, G_MAXUINT);
    const int widths[] = {336, 520, 680};
    for (guint w = 0; w < G_N_ELEMENTS(widths); ++w) {
        double width = widths[w];
        guint toolbar = 0, row_buttons = 0;
        for (int y = 62; y <= 100; y += 38) {
            cairo_rectangle_t last = {0};
            IslandShelfAction previous = SHELF_NONE;
            for (int x = 0; x < width; ++x) {
                guint index;
                double local = island_panel_local_x(x, width);
                IslandShelfAction action = island_panel_shelf_hit(&panel, local, y, &index);
                cairo_rectangle_t b;
                g_assert_cmpint(island_panel_button_at(&panel, FALSE, x, y, width, &b),
                                ==, action != SHELF_NONE);
                if (action != SHELF_NONE) {
                    g_assert_null(island_panel_file_at(&panel, local, y));
                    g_assert_cmpuint(index, ==, y == 62 ? G_MAXUINT : 1);
                    if (action != previous) {
                        g_assert_cmpfloat(b.x, >, last.x + last.width);
                        g_assert_cmpfloat(b.x + b.width, <, width);
                        last = b;
                        if (y == 62)
                            toolbar |= 1u << action;
                        else
                            row_buttons |= 1u << action;
                    }
                }
                previous = action;
            }
        }
        g_assert_cmphex(toolbar, ==, (1u << SHELF_ADD) | (1u << SHELF_PASTE) |
                        (1u << SHELF_CLEAR) | (1u << SHELF_PREV) | (1u << SHELF_NEXT));
        g_assert_cmphex(row_buttons, ==, (1u << SHELF_SELECT) | (1u << SHELF_PIN) |
                        (1u << SHELF_OPEN) | (1u << SHELF_FOLDER) | (1u << SHELF_REMOVE));
    }
    island_panel_clear(&panel);
}

static void shelf_input_toolbar(void)
{
    const int widths[] = {336, 520, 680};
    const int gutters[] = {0, 14, 16};
    g_autoptr(GFile) file = g_file_new_for_path("/tmp/orbit-shelf-input-fixture.png");
    for (guint i = 0; i < G_N_ELEMENTS(widths); ++i) {
        const int w = widths[i];
        const int ax = 125 + w - 336 - gutters[i], px = ax + 32;
        IslandPanel panel = {.capacity = 1};
        cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, 256);
        cairo_t *cr = cairo_create(surface);
        cairo_rectangle_t bounds;

        g_assert_cmpint(island_panel_shelf_hit(&panel, island_panel_local_x(ax, w), 62, NULL),
                        ==, SHELF_ADD);
        g_assert_cmpint(island_panel_shelf_hit(&panel, island_panel_local_x(px, w), 62, NULL),
                        ==, SHELF_PASTE);
        g_assert_true(island_panel_button_at(&panel, FALSE, ax, 62, w, &bounds));
        g_assert_cmpfloat(bounds.width, ==, 24);
        g_assert_true(island_panel_button_at(&panel, FALSE, px, 62, w, &bounds));
        g_assert_cmpfloat(bounds.width, ==, 26);
        island_panel_draw(cr, &panel, FALSE, w, 0x9addcc);
        g_assert_cmpuint(pixel(surface, ax, 62) >> 24, >, 128);
        g_assert_cmphex(pixel(surface, px, 53), !=, 0);
        guint hint_pixels = 0;
        for (int x = w / 2 - 65; x < w / 2 + 65; ++x)
            for (int y = 205; y < 223; ++y)
                hint_pixels += (pixel(surface, x, y) >> 24) > 128;
        g_assert_cmpuint(hint_pixels, >, 10);

        panel.no_shelf_paste = TRUE;
        erase(cr);
        island_panel_draw(cr, &panel, FALSE, w, 0x9addcc);
        g_assert_true(island_panel_button_at(&panel, FALSE, ax, 62, w, &bounds));
        g_assert_false(island_panel_button_at(&panel, FALSE, px, 62, w, &bounds));
        g_assert_cmphex(pixel(surface, px, 53), ==, 0);
        for (int x = w / 2 - 65; x < w / 2 + 65; ++x)
            for (int y = 205; y < 223; ++y)
                g_assert_cmpuint(pixel(surface, x, y) >> 24, <, 128);

        panel.no_shelf_paste = FALSE;
        panel.no_shelf_add = TRUE;
        erase(cr);
        island_panel_draw(cr, &panel, FALSE, w, 0x9addcc);
        g_assert_cmphex(pixel(surface, ax, 62), ==, 0);
        g_assert_false(island_panel_button_at(&panel, FALSE, ax, 62, w, &bounds));
        g_assert_true(island_panel_button_at(&panel, FALSE, px, 62, w, &bounds));

        panel.no_shelf_add = FALSE;
        panel.drop_active = TRUE;
        g_assert_false(island_panel_button_at(&panel, FALSE, ax, 62, w, &bounds));
        g_assert_false(island_panel_button_at(&panel, FALSE, px, 62, w, &bounds));

        panel.drop_active = FALSE;
        g_assert_true(island_panel_add(&panel, file));
        g_assert_false(island_panel_button_at(&panel, FALSE, ax, 62, w, &bounds));
        g_assert_false(island_panel_button_at(&panel, FALSE, px, 62, w, &bounds));
        g_assert_true(island_panel_button_at(&panel, FALSE, w - 100, 62, w, &bounds));
        cairo_destroy(cr);
        cairo_surface_destroy(surface);
        island_panel_clear(&panel);
    }
}

static void shelf_active_drop(void)
{
    const int widths[] = {336, 520, 680};
    const guint32 accent = 0x9addcc;
    g_autoptr(GFile) file = g_file_new_for_path("/tmp/orbit-drop-first.png");
    g_autoptr(GFile) other = g_file_new_for_path("/tmp/orbit-drop-second.pdf");
    for (guint i = 0; i < G_N_ELEMENTS(widths); ++i) {
        const int w = widths[i], cx = w / 2;
        const int stride = w * 4;
        IslandPanel panel = {.capacity = 2, .drop_active = TRUE, .year = 2024, .month = 1};
        cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                              w, ISLAND_CALENDAR_HEIGHT);
        cairo_t *cr = cairo_create(surface);
        island_panel_draw(cr, &panel, FALSE, w, accent);
        g_assert_cmphex(pixel(surface, cx, 120), ==, 0xff9addcc); /* Drop badge. */
        g_assert_cmphex(pixel(surface, cx, 39), ==, 0); /* Outer header. */
        g_assert_cmphex(pixel(surface, cx, 80), ==, 0); /* Gap below shelf title. */
        g_assert_cmphex(pixel(surface, cx, 245), ==, 0);
        g_assert_cmphex(pixel(surface, 40, 150), !=, 0); /* Drop well spans the shelf. */
        g_assert_cmphex(pixel(surface, w - 41, 150), !=, 0);
        const int body_start = 82 * stride, body_size = (244 - 82) * stride;
        g_autofree guint8 *empty_body = g_memdup2(cairo_image_surface_get_data(surface) + body_start,
                                               body_size);

        g_assert_true(island_panel_add(&panel, file));
        panel.selected[0] = TRUE;
        panel.pinned[0] = TRUE;
        erase(cr);
        island_panel_draw(cr, &panel, FALSE, w, accent);
        cairo_surface_flush(surface);
        g_assert_cmpmem(cairo_image_surface_get_data(surface) + body_start, body_size,
                        empty_body, body_size); /* Hidden rows don't paint through the well. */
        guint index;
        g_assert_cmpint(island_panel_shelf_hit(&panel, 300, 101, &index), ==, SHELF_NONE);
        g_assert_cmpuint(index, ==, G_MAXUINT);
        g_assert_null(island_panel_file_at(&panel, 100, 101));
        cairo_rectangle_t bounds;
        g_assert_false(island_panel_button_at(&panel, FALSE, w - 100, 62, w, &bounds));
        g_assert_true(island_panel_button_at(&panel, TRUE, w - 50, 62, w, &bounds));

        g_assert_true(island_panel_add(&panel, other));
        erase(cr);
        island_panel_draw(cr, &panel, FALSE, w, accent);
        g_assert_cmphex(pixel(surface, cx, 120), ==, 0xffffab9d); /* Full warning. */
        g_assert_cmpuint(panel.count, ==, 2);
        g_assert_true(panel.selected[0]);
        g_assert_true(panel.pinned[0]);

        panel.drop_active = FALSE;
        erase(cr);
        island_panel_draw(cr, &panel, FALSE, w, accent);
        g_assert_cmphex(pixel(surface, cx, 120), ==, 0); /* Row gap returns after drag. */
        g_assert_true(island_panel_button_at(&panel, FALSE, w - 100, 62, w, &bounds));
        g_assert_true(island_panel_file_at(&panel, 100, 101) == file);
        g_assert_cmpint(island_panel_shelf_hit(&panel, 300, 101, &index), ==, SHELF_REMOVE);
        g_assert_cmpuint(index, ==, 0);
        g_assert_cmpint(cairo_status(cr), ==, CAIRO_STATUS_SUCCESS);
        cairo_destroy(cr);
        cairo_surface_destroy(surface);
        island_panel_clear(&panel);
    }
}

static void button_bounds(void)
{
    IslandPanel panel = {.year = 2021, .month = 8};
    cairo_rectangle_t b;
    g_assert_true(island_panel_button_at(&panel, TRUE, 118, 310, 680, &b));
    g_assert_cmpfloat_with_epsilon(b.x + b.width / 2, 118, 1);
    g_assert_false(island_panel_button_at(&panel, TRUE, 480, 310, 680, &b));
    g_assert_true(island_panel_button_at(&panel, TRUE, 300, 64, 336, &b));
    g_assert_cmpfloat(b.x + b.width / 2, ==, 302);
    g_assert_true(island_panel_button_at(&panel, TRUE, 626, 64, 680, &b));
    g_assert_cmpfloat(b.x + b.width / 2, ==, 630);
    g_assert_false(island_panel_button_at(&panel, FALSE, 625, 98, 680, &b));
    g_autoptr(GFile) file = g_file_new_for_path("/tmp/example");
    g_assert_true(island_panel_add(&panel, file));
    g_assert_true(island_panel_button_at(&panel, FALSE, 625, 98, 680, &b));
    g_assert_false(island_panel_button_at(&panel, FALSE, 250, 98, 680, &b));
    island_panel_clear(&panel);
}

static void calendar_day_hits(void)
{
    IslandPanel panel = {.year = 2021, .month = 8};
    /* August starts Sunday; August 30 and 31 use the sixth row. */
    g_assert_cmpuint(island_panel_day_at(&panel, 296, 110, 336), ==, 1);
    g_assert_cmpuint(island_panel_day_at(&panel, 39, 110, 336), ==, 0);
    g_assert_cmpuint(island_panel_day_at(&panel, 39, 262, 336), ==, 30);
    g_assert_cmpuint(island_panel_day_at(&panel, 82, 293, 336), ==, 31);
    g_assert_cmpuint(island_panel_day_at(&panel, 125, 280, 336), ==, 0);
    g_assert_cmpuint(island_panel_day_at(&panel, 39, 294, 336), ==, 0);
    g_assert_cmpuint(island_panel_day_at(&panel, 39, 320, 336), ==, 0);
    g_assert_cmpuint(island_panel_day_at(&panel, 296, 95, 336), ==, 0);
    g_assert_cmpuint(island_panel_day_at(&panel, 296, 64, 336), ==, 0);
    g_assert_cmpuint(island_panel_day_at(&panel, 53, 310, 520), ==, 30);
    g_assert_cmpuint(island_panel_day_at(&panel, 62, 287, 680), ==, 30);
    g_assert_cmpuint(island_panel_day_at(&panel, 118, 323, 680), ==, 31);
    g_assert_cmpuint(island_panel_day_at(&panel, 118, 324, 680), ==, 0);
    g_assert_cmpuint(island_panel_day_at(&panel, 480, 310, 680), ==, 0);

    panel = (IslandPanel){
        .year = 2024, .month = 1, .previous_year = 2023, .previous_month = 12,
        .slide_direction = 1, .slide_progress = .5,
    };
    g_assert_cmpuint(island_panel_day_at(&panel, 39, 110, 336), ==, 0);
    g_assert_cmpuint(island_panel_day_at(&panel, 189, 110, 336), ==, 1);
    g_assert_cmpuint(island_panel_day_at(&panel, 318, 110, 336), ==, 0);
    panel.slide_direction = -1;
    g_assert_cmpuint(island_panel_day_at(&panel, 39, 110, 336), ==, 4);
    g_assert_cmpuint(island_panel_day_at(&panel, 189, 110, 336), ==, 0);
    panel.slide_progress = 1;
    g_assert_cmpuint(island_panel_day_at(&panel, 39, 110, 336), ==, 1);
}

static void assert_today_number(cairo_surface_t *surface, int x, int y)
{
    guint dark_pixels = 0;
    for (int py = y - 5; py <= y + 5; ++py)
        for (int px = x - 9; px <= x + 9; ++px) {
            const guint32 color = pixel(surface, px, py);
            /* Include antialiased strokes of narrow 7px lunar digits. The
             * background's green channel is 221; require visible contrast. */
            dark_pixels += (color >> 24) == 255 && ((color >> 8) & 255) < 160;
        }
    g_assert_cmpuint(dark_pixels, >, 2);
    g_assert_cmphex(pixel(surface, x + 10, y), ==, 0xff9addcc);
}

static void calendar_today_background(void)
{
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    const int day = g_date_time_get_day_of_month(now);
    const int month = g_date_time_get_month(now);
    const int year = g_date_time_get_year(now);
    if (!island_lunar_date(year, month, day, NULL, NULL, NULL)) {
        g_test_skip("Lunar conversion does not cover today's year");
        return;
    }
    g_autoptr(GDateTime) first = g_date_time_add_days(now, 1 - day);
    const int slot = g_date_time_get_day_of_week(first) - 1 + day - 1;
    for (int wide = 0; wide <= 1; ++wide) {
        const int width = wide ? 680 : 336, row = wide ? 37 : 32;
        const double cell = (wide ? 394.16 : 300) / 7;
        const int x = (wide ? 34 : 18) + cell * (slot % 7 + .5);
        const int y = 102 + row * (slot / 7) + row / 2;
        cairo_surface_t *automatic = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                               width, ISLAND_CALENDAR_HEIGHT);
        cairo_surface_t *explicit = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                              width, ISLAND_CALENDAR_HEIGHT);
        cairo_t *cr = cairo_create(automatic);
        IslandPanel panel = {.year = year, .month = month, .lunar_dates = TRUE};
        island_panel_draw(cr, &panel, TRUE, width, 0x9addcc);
        assert_today_number(automatic, x, y - 7);
        assert_today_number(automatic, x, y + 7);
        /* Stay inside the rounded corners even at fractional column positions. */
        for (int py = y - 11; py <= y + 11; ++py)
            g_assert_cmphex(pixel(automatic, x + 10, py), ==, 0xff9addcc);
        panel.selected_day = day;
        cairo_t *chosen = cairo_create(explicit);
        island_panel_draw(chosen, &panel, TRUE, width, 0x9addcc);
        cairo_destroy(chosen);
        cairo_surface_flush(automatic);
        cairo_surface_flush(explicit);
        g_assert_cmpmem(cairo_image_surface_get_data(automatic), width * ISLAND_CALENDAR_HEIGHT * 4,
                        cairo_image_surface_get_data(explicit), width * ISLAND_CALENDAR_HEIGHT * 4);

        erase(cr);
        panel.lunar_dates = FALSE;
        island_panel_draw(cr, &panel, TRUE, width, 0x9addcc);
        assert_today_number(automatic, x, y);
        g_assert_cmphex(pixel(automatic, x, y + 13), !=, 0xff9addcc);
        cairo_destroy(cr);
        cairo_surface_destroy(explicit);
        cairo_surface_destroy(automatic);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/panel/shelf/add-release", shelf_add_and_release);
    g_test_add_func("/panel/shelf/actions", shelf_actions);
    g_test_add_func("/panel/shelf/button-geometry", shelf_button_geometry);
    g_test_add_func("/panel/shelf/input-toolbar", shelf_input_toolbar);
    g_test_add_func("/panel/shelf/active-drop", shelf_active_drop);
    g_test_add_func("/panel/calendar/navigation", calendar_navigation);
    g_test_add_func("/panel/calendar/day-hits", calendar_day_hits);
    g_test_add_func("/panel/button-bounds", button_bounds);
    g_test_add_func("/panel/calendar/today-background", calendar_today_background);
    g_test_add_func("/panel/body-render", body_render);
    g_test_add_func("/panel/local-coordinates", local_coordinates);
    g_test_add_func("/panel/wide-body-and-hits", wide_body_and_hits);
    return g_test_run();
}
