#define _POSIX_C_SOURCE 200809L

#include "island_artwork.h"

#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    GMainContext *context;
    GMainLoop *loop;
    IslandArtwork *artwork;
    char *directory;
    guint calls;
} Fixture;

static void changed(gpointer data)
{
    Fixture *fixture = data;
    g_assert_true(g_main_context_is_owner(fixture->context));
    fixture->calls++;
    g_main_loop_quit(fixture->loop);
}

static void setup(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    fixture->directory = g_dir_make_tmp("island-artwork-XXXXXX", &error);
    g_assert_no_error(error);
    fixture->context = g_main_context_new();
    fixture->loop = g_main_loop_new(fixture->context, FALSE);
    g_main_context_push_thread_default(fixture->context);
    fixture->artwork = island_artwork_new(changed, fixture);
}

static void teardown(Fixture *fixture, gconstpointer data)
{
    (void)data;
    island_artwork_free(fixture->artwork);
    g_main_context_pop_thread_default(fixture->context);
    g_main_loop_unref(fixture->loop);
    g_main_context_unref(fixture->context);

    g_autoptr(GError) error = NULL;
    g_autoptr(GDir) dir = g_dir_open(fixture->directory, 0, &error);
    g_assert_no_error(error);
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        g_autofree char *path = g_build_filename(fixture->directory, name, NULL);
        g_assert_cmpint(g_unlink(path), ==, 0);
    }
    g_clear_pointer(&dir, g_dir_close);
    g_assert_cmpint(g_rmdir(fixture->directory), ==, 0);
    g_free(fixture->directory);
}

static char *file_uri(const char *path, const char *host)
{
    g_autoptr(GError) error = NULL;
    char *uri = g_filename_to_uri(path, host, &error);
    g_assert_no_error(error);
    return uri;
}

static void save_pixbuf(const char *path, const char *type, GdkPixbuf *pixbuf)
{
    g_autoptr(GError) error = NULL;
    g_autofree char *bytes = NULL;
    gsize size;
    g_assert_true(gdk_pixbuf_save_to_buffer(pixbuf, &bytes, &size, type, &error, NULL));
    g_assert_no_error(error);
    g_assert_true(g_file_set_contents(path, bytes, (gssize)size, &error));
    g_assert_no_error(error);
}

static void write_image(const char *path, const char *type, int width, int height,
                        guint32 color, gboolean alpha)
{
    g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, alpha, 8, width, height);
    g_assert_nonnull(pixbuf);
    gdk_pixbuf_fill(pixbuf, color);
    save_pixbuf(path, type, pixbuf);
}

static gboolean quit_loop(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_REMOVE;
}

static void iterate(Fixture *fixture, guint max_ms)
{
    GSource *timeout = g_timeout_source_new(max_ms);
    g_source_set_callback(timeout, quit_loop, fixture->loop, NULL);
    g_source_attach(timeout, fixture->context);
    g_main_loop_run(fixture->loop);
    g_source_destroy(timeout);
    g_source_unref(timeout);
}

static guint32 first_pixel(cairo_surface_t *surface)
{
    g_assert_nonnull(surface);
    g_assert_cmpint(cairo_image_surface_get_format(surface), ==, CAIRO_FORMAT_ARGB32);
    cairo_surface_flush(surface);
    return *(const guint32 *)cairo_image_surface_get_data(surface);
}

static void test_png_cache(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *path = g_build_filename(fixture->directory, "cover with space", NULL);
    g_autofree char *uri = file_uri(path, NULL);
    g_autofree char *other = file_uri(path, "localhost");
    write_image(path, "png", 320, 80, 0xc8643280, TRUE);

    island_artwork_update(fixture->artwork, uri);
    g_assert_null(island_artwork_get(fixture->artwork, uri));
    iterate(fixture, 2000);

    cairo_surface_t *surface = island_artwork_get(fixture->artwork, uri);
    g_assert_cmphex(first_pixel(surface), ==, 0x80643219);
    g_assert_cmpint(cairo_image_surface_get_width(surface), ==, 160);
    g_assert_cmpint(cairo_image_surface_get_height(surface), ==, 40);
    g_assert_cmpuint(fixture->calls, ==, 1);
    g_assert_null(island_artwork_get(fixture->artwork, other));
    g_assert_null(island_artwork_get(fixture->artwork, NULL));

    g_assert_cmpint(g_unlink(path), ==, 0);
    g_autofree char *same_uri = g_strdup(uri);
    island_artwork_update(fixture->artwork, same_uri);
    iterate(fixture, 80);
    g_assert_true(island_artwork_get(fixture->artwork, uri) == surface);
    g_assert_cmpuint(fixture->calls, ==, 1);

    island_artwork_update(fixture->artwork, other);
    g_assert_null(island_artwork_get(fixture->artwork, uri));
    g_assert_null(island_artwork_get(fixture->artwork, other));
    g_assert_cmpuint(fixture->calls, ==, 2);
    iterate(fixture, 80);
    g_assert_cmpuint(fixture->calls, ==, 2);
}

static void expect_rejected(Fixture *fixture, const char *uri)
{
    guint calls = fixture->calls;
    island_artwork_update(fixture->artwork, uri);
    iterate(fixture, 100);
    g_assert_null(island_artwork_get(fixture->artwork, uri));
    g_assert_cmpuint(fixture->calls, ==, calls);
}

static void test_reject(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    g_autofree char *png = g_build_filename(fixture->directory, "valid", NULL);
    g_autofree char *remote = file_uri(png, "not-local.invalid");
    g_autofree char *valid = file_uri(png, NULL);
    g_autofree char *invalid = g_build_filename(fixture->directory, "invalid.png", NULL);
    g_autofree char *invalid_uri = file_uri(invalid, NULL);
    g_autofree char *wide = g_build_filename(fixture->directory, "wide", NULL);
    g_autofree char *wide_uri = file_uri(wide, NULL);
    g_autofree char *wide_jpeg = g_build_filename(fixture->directory, "wide-jpeg", NULL);
    g_autofree char *wide_jpeg_uri = file_uri(wide_jpeg, NULL);
    g_autofree char *broken_jpeg = g_build_filename(fixture->directory, "broken-jpeg", NULL);
    g_autofree char *broken_jpeg_uri = file_uri(broken_jpeg, NULL);
    g_autofree char *large = g_build_filename(fixture->directory, "large", NULL);
    g_autofree char *large_uri = file_uri(large, NULL);
    g_autofree char *fifo = g_build_filename(fixture->directory, "fifo", NULL);
    g_autofree char *fifo_uri = file_uri(fifo, NULL);
    g_autofree char *directory_uri = file_uri(fixture->directory, NULL);

    write_image(png, "png", 8, 8, 0xff0000ff, FALSE);
    write_image(wide, "png", 8193, 1, 0xff0000ff, FALSE);
    write_image(wide_jpeg, "jpeg", 1, 8193, 0xff0000ff, FALSE);
    g_assert_true(g_file_set_contents(broken_jpeg, "\xff\xd8\xff\xe0", 4, &error));
    g_assert_no_error(error);
    g_assert_true(g_file_set_contents(invalid, "<svg xmlns=\"http://www.w3.org/2000/svg\"/>",
                                      -1, &error));
    g_assert_no_error(error);
    int fd = g_open(large, O_CREAT | O_EXCL | O_WRONLY, 0600);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, 8 * 1024 * 1024 + 1), ==, 0);
    g_assert_cmpint(close(fd), ==, 0);
    g_assert_cmpint(mkfifo(fifo, 0600), ==, 0);

    expect_rejected(fixture, remote);
    expect_rejected(fixture, "https://127.0.0.1:1/cover.png");
    expect_rejected(fixture, "data:image/png;base64,iVBORw0KGgo=");
    expect_rejected(fixture, png);
    expect_rejected(fixture, invalid_uri);
    expect_rejected(fixture, wide_uri);
    expect_rejected(fixture, wide_jpeg_uri);
    expect_rejected(fixture, broken_jpeg_uri);
    expect_rejected(fixture, large_uri);
    expect_rejected(fixture, fifo_uri);
    expect_rejected(fixture, directory_uri);

    island_artwork_update(fixture->artwork, valid);
    iterate(fixture, 2000);
    g_assert_cmphex(first_pixel(island_artwork_get(fixture->artwork, valid)), ==, 0xffff0000);
    g_assert_cmpuint(fixture->calls, ==, 1);
}

static void test_latest(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *red = g_build_filename(fixture->directory, "looks-like.jpeg", NULL);
    g_autofree char *green = g_build_filename(fixture->directory, "looks-like.png", NULL);
    g_autofree char *red_uri = file_uri(red, NULL);
    g_autofree char *green_uri = file_uri(green, NULL);
    write_image(red, "png", 16, 8, 0xff0000ff, FALSE);
    write_image(green, "jpeg", 8, 16, 0x00ff00ff, FALSE);

    island_artwork_update(fixture->artwork, red_uri);
    for (guint i = 0; i < 50; i++) {
        island_artwork_update(fixture->artwork, green_uri);
        island_artwork_update(fixture->artwork, red_uri);
    }
    island_artwork_update(fixture->artwork, green_uri);
    iterate(fixture, 2000);

    g_assert_null(island_artwork_get(fixture->artwork, red_uri));
    cairo_surface_t *surface = island_artwork_get(fixture->artwork, green_uri);
    guint32 color = first_pixel(surface);
    g_assert_cmphex(color >> 24, ==, 255);
    g_assert_cmphex((color >> 16) & 255, <=, 8);
    g_assert_cmphex((color >> 8) & 255, >=, 247);
    g_assert_cmphex(color & 255, <=, 8);
    g_assert_cmpint(cairo_image_surface_get_width(surface), ==, 8);
    g_assert_cmpint(cairo_image_surface_get_height(surface), ==, 16);
    g_assert_cmpuint(fixture->calls, ==, 1);
}

static void test_free_pending(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *path = g_build_filename(fixture->directory, "pending.png", NULL);
    g_autofree char *uri = file_uri(path, NULL);
    g_autofree char *next = file_uri(path, "localhost");
    write_image(path, "png", 64, 64, 0x0000ffff, FALSE);
    island_artwork_update(fixture->artwork, uri);
    island_artwork_update(fixture->artwork, next);
    island_artwork_free(fixture->artwork);
    fixture->artwork = NULL;
    iterate(fixture, 200);
    g_assert_cmpuint(fixture->calls, ==, 0);
    island_artwork_update(NULL, next);
    g_assert_null(island_artwork_get(NULL, next));
    island_artwork_free(NULL);
}

static void test_thumbnail(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_autofree char *path = g_build_filename(fixture->directory, "shelf.png", NULL);
    g_autofree char *link = g_build_filename(fixture->directory, "link.png", NULL);
    write_image(path, "png", 512, 256, 0xffcc22ff, FALSE);
    cairo_surface_t *image = island_artwork_thumbnail(path, cancel);
    g_assert_nonnull(image);
    g_assert_cmpint(cairo_image_surface_get_width(image), <=, 160);
    cairo_surface_destroy(image);
    g_assert_cmpint(symlink(path, link), ==, 0);
    g_assert_null(island_artwork_thumbnail(link, cancel));
    g_assert_null(island_artwork_thumbnail("relative.png", cancel));
    g_cancellable_cancel(cancel);
    g_assert_null(island_artwork_thumbnail(path, cancel));
}

static void test_image_colors_png(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *path = g_build_filename(fixture->directory, "palette", NULL);
    g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 32, 10);
    gdk_pixbuf_fill(pixbuf, 0x00ff0080);
    g_autoptr(GdkPixbuf) base = gdk_pixbuf_new_subpixbuf(pixbuf, 0, 0, 10, 10);
    gdk_pixbuf_fill(base, 0x142e78ff);
    g_autoptr(GdkPixbuf) accent = gdk_pixbuf_new_subpixbuf(pixbuf, 10, 0, 4, 10);
    gdk_pixbuf_fill(accent, 0xf09131ff);
    save_pixbuf(path, "png", pixbuf);

    IslandImageColors colors;
    for (guint i = 0; i < 2; i++) {
        g_assert_true(island_artwork_image_colors(path, NULL, &colors));
        g_assert_cmphex(colors.background, ==, 0x142e78);
        g_assert_cmphex(colors.accent, ==, 0xf09131);
    }
}

static void test_image_colors_jpeg(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *path = g_build_filename(fixture->directory, "palette.jpg", NULL);
    write_image(path, "jpeg", 256, 128, 0x00ff00ff, FALSE);

    IslandImageColors colors;
    g_assert_true(island_artwork_image_colors(path, NULL, &colors));
    g_assert_cmphex(colors.background >> 24, ==, 0);
    g_assert_cmpuint((colors.background >> 16) & 255, <=, 8);
    g_assert_cmpuint((colors.background >> 8) & 255, >=, 247);
    g_assert_cmpuint(colors.background & 255, <=, 8);
    g_assert_cmphex(colors.accent >> 24, ==, 0);
    g_assert_cmphex(colors.accent, !=, colors.background);
}

static void test_image_colors_fallback(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *path = g_build_filename(fixture->directory, "fallback.png", NULL);
    const struct { guint32 pixel, background, accent; } cases[] = {
        { 0xff000000, 0x20242c, 0xc9d3e4 }, /* Invisible RGB has no influence. */
        { 0x00ff0000, 0x20242c, 0xc9d3e4 },
        { 0x000000ff, 0x000000, 0x7f7f7f }, /* Zero is a valid raw background. */
        { 0xffffffff, 0xffffff, 0x9f9f9f },
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        IslandImageColors colors;
        write_image(path, "png", 8, 8, cases[i].pixel, TRUE);
        g_assert_true(island_artwork_image_colors(path, NULL, &colors));
        g_assert_cmphex(colors.background, ==, cases[i].background);
        g_assert_cmphex(colors.accent, ==, cases[i].accent);
    }
}

static void expect_image_colors_rejected(const char *path, GCancellable *cancel)
{
    IslandImageColors colors = { 0xaabbccdd, 0x11223344 };
    g_assert_false(island_artwork_image_colors(path, cancel, &colors));
    g_assert_cmphex(colors.background, ==, 0xaabbccdd);
    g_assert_cmphex(colors.accent, ==, 0x11223344);
}

static void test_image_colors_reject(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_autofree char *path = g_build_filename(fixture->directory, "local.png", NULL);
    g_autofree char *remote = file_uri(path, "not-local.invalid");
    g_autofree char *bad = g_build_filename(fixture->directory, "bad.png", NULL);
    g_autofree char *broken = g_build_filename(fixture->directory, "broken.jpg", NULL);
    g_autofree char *link = g_build_filename(fixture->directory, "link", NULL);
    g_autofree char *fifo = g_build_filename(fixture->directory, "fifo", NULL);
    write_image(path, "png", 8, 8, 0xff0000ff, FALSE);
    g_assert_true(g_file_set_contents(bad, "<svg/>", -1, NULL));
    g_assert_true(g_file_set_contents(broken, "\xff\xd8\xff\xe0", 4, NULL));
    g_assert_cmpint(symlink(path, link), ==, 0);
    g_assert_cmpint(mkfifo(fifo, 0600), ==, 0);

    expect_image_colors_rejected(NULL, NULL);
    expect_image_colors_rejected("https://127.0.0.1:1/image.png", NULL);
    expect_image_colors_rejected(remote, NULL);
    expect_image_colors_rejected("relative.png", NULL);
    expect_image_colors_rejected(bad, NULL);
    expect_image_colors_rejected(broken, NULL);
    expect_image_colors_rejected(link, NULL);
    expect_image_colors_rejected(fifo, NULL);
    expect_image_colors_rejected(fixture->directory, NULL);
    g_assert_false(island_artwork_image_colors(path, NULL, NULL));
    g_cancellable_cancel(cancel);
    expect_image_colors_rejected(path, cancel);
}

static void test_image_colors_limits(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *wide = g_build_filename(fixture->directory, "wide.png", NULL);
    g_autofree char *tall = g_build_filename(fixture->directory, "tall.jpg", NULL);
    g_autofree char *area = g_build_filename(fixture->directory, "area.png", NULL);
    g_autofree char *large = g_build_filename(fixture->directory, "large.jpg", NULL);
    write_image(wide, "png", 8193, 1, 0xff0000ff, FALSE);
    write_image(tall, "jpeg", 1, 8193, 0xff0000ff, FALSE);
    write_image(area, "png", 4096, 4097, 0xff0000ff, FALSE);
    write_image(large, "jpeg", 8, 8, 0xff0000ff, FALSE);
    int fd = g_open(large, O_WRONLY, 0600);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, 8 * 1024 * 1024 + 1), ==, 0);
    g_assert_cmpint(close(fd), ==, 0);

    expect_image_colors_rejected(wide, NULL);
    expect_image_colors_rejected(tall, NULL);
    expect_image_colors_rejected(area, NULL);
    expect_image_colors_rejected(large, NULL);
}

static void test_blur(void)
{
    g_assert_null(island_artwork_blur(NULL));
    cairo_surface_t *cover = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 32, 16);
    cairo_t *cr = cairo_create(cover);
    cairo_set_source_rgb(cr, 1, 0, 0);
    cairo_rectangle(cr, 0, 0, 16, 16);
    cairo_fill(cr);
    cairo_destroy(cr);
    cairo_surface_t *blur = island_artwork_blur(cover);
    cairo_surface_destroy(cover);
    g_assert_nonnull(blur);
    g_assert_cmpint(cairo_image_surface_get_width(blur), ==, 16);
    cairo_surface_flush(blur);
    const guint32 *row = (const guint32 *)cairo_image_surface_get_data(blur);
    g_assert_cmphex(row[0], ==, 0xffff0000u);
    g_assert_cmphex(row[8], ==, 0x66660000u);
    g_assert_cmphex(row[15], ==, 0);
    cairo_surface_destroy(blur);
}

static void test_accent(void)
{
    g_assert_cmphex(island_artwork_accent(NULL), ==, 0);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 6, 1);
    guint32 pixels[] = {0xffffffff, 0xff111111, 0x44004400, 0xff00ff00,
                        0xffff2233, 0xfffd2233};
    memcpy(cairo_image_surface_get_data(surface), pixels, sizeof pixels);
    cairo_surface_mark_dirty(surface);
    g_assert_cmphex(island_artwork_accent(surface), ==, 0xfe2233);
    cairo_surface_destroy(surface);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/artwork/accent", test_accent);
    g_test_add_func("/artwork/blur", test_blur);
    g_test_add("/artwork/thumbnail", Fixture, NULL, setup, test_thumbnail, teardown);
    g_test_add("/artwork/image-colors/png", Fixture, NULL, setup, test_image_colors_png, teardown);
    g_test_add("/artwork/image-colors/jpeg", Fixture, NULL, setup, test_image_colors_jpeg, teardown);
    g_test_add("/artwork/image-colors/fallback", Fixture, NULL, setup, test_image_colors_fallback, teardown);
    g_test_add("/artwork/image-colors/reject", Fixture, NULL, setup, test_image_colors_reject, teardown);
    g_test_add("/artwork/image-colors/limits", Fixture, NULL, setup, test_image_colors_limits, teardown);
    g_test_add("/artwork/png-cache", Fixture, NULL, setup, test_png_cache, teardown);
    g_test_add("/artwork/reject", Fixture, NULL, setup, test_reject, teardown);
    g_test_add("/artwork/latest", Fixture, NULL, setup, test_latest, teardown);
    g_test_add("/artwork/free-pending", Fixture, NULL, setup, test_free_pending, teardown);
    return g_test_run();
}
