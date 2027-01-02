#define _POSIX_C_SOURCE 200809L

#include "island_artwork.h"

#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    MAX_ENCODED = 8 * 1024 * 1024,
    MAX_SOURCE_DIMENSION = 8192,
    MAX_SOURCE_PIXELS = 16 * 1024 * 1024,
    COVER_DIMENSION = 160,
    CHUNK_SIZE = 4096,
};

struct IslandArtwork {
    gatomicrefcount refs;
    GMainContext *context;
    IslandArtworkChanged changed;
    gpointer changed_data;
    char *uri;
    guint64 generation;
    GCancellable *active;
    cairo_surface_t *surface;
    gboolean closed;
};

typedef struct {
    IslandArtwork *owner;
    char *path;
    guint64 generation;
} Request;

typedef struct {
    gboolean prepared;
    gboolean rejected;
} DecodeSize;

static void artwork_unref(IslandArtwork *artwork)
{
    if (!g_atomic_ref_count_dec(&artwork->refs))
        return;
    g_main_context_unref(artwork->context);
    g_free(artwork);
}

static void request_free(gpointer data)
{
    Request *request = data;
    artwork_unref(request->owner);
    g_free(request->path);
    g_free(request);
}

static char *local_path(const char *uri)
{
    if (!uri || !g_str_has_prefix(uri, "file:") || strpbrk(uri, "?#"))
        return NULL;

    g_autofree char *host = NULL;
    g_autofree char *path = g_filename_from_uri(uri, &host, NULL);
    if (!path || !g_path_is_absolute(path) ||
        (host && *host && g_ascii_strcasecmp(host, "localhost") != 0))
        return NULL;
    return g_steal_pointer(&path);
}

static ssize_t read_retry(int fd, void *data, size_t size)
{
    ssize_t count;
    do {
        count = read(fd, data, size);
    } while (count < 0 && errno == EINTR);
    return count;
}

static guint8 *read_encoded(const char *path, GCancellable *cancellable, gsize *size, int flags)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY | flags);
    if (fd < 0)
        return NULL;

    g_autofree guint8 *bytes = NULL;
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
        st.st_size > 0 && st.st_size <= MAX_ENCODED) {
        *size = (gsize)st.st_size;
        bytes = g_malloc(*size);
        for (gsize offset = 0; offset < *size;) {
            if (g_cancellable_is_cancelled(cancellable))
                break;
            ssize_t count = read_retry(fd, bytes + offset, MIN(CHUNK_SIZE, *size - offset));
            if (count <= 0)
                break;
            offset += (gsize)count;
            if (offset == *size && !g_cancellable_is_cancelled(cancellable)) {
                guint8 extra;
                if (read_retry(fd, &extra, 1) == 0) {
                    close(fd);
                    return g_steal_pointer(&bytes);
                }
            }
        }
    }
    close(fd);
    return NULL;
}

static guint32 read_be32(const guint8 *bytes)
{
    return ((guint32)bytes[0] << 24) | ((guint32)bytes[1] << 16) |
           ((guint32)bytes[2] << 8) | bytes[3];
}

static gboolean source_size_allowed(guint32 width, guint32 height)
{
    return width > 0 && height > 0 &&
           width <= MAX_SOURCE_DIMENSION && height <= MAX_SOURCE_DIMENSION &&
           width * height <= MAX_SOURCE_PIXELS;
}

static gboolean png_is_static(const guint8 *bytes, gsize size)
{
    /* PNG decoders may scale after decoding, so preflight the IHDR dimensions. */
    if (size < 33 || read_be32(bytes + 8) != 13 || memcmp(bytes + 12, "IHDR", 4) != 0 ||
        !source_size_allowed(read_be32(bytes + 16), read_be32(bytes + 20)))
        return FALSE;

    /* Skip each bounded chunk without interpreting its payload. Do not accept APNG. */
    for (gsize offset = 8; size - offset >= 12;) {
        const guint8 *chunk = bytes + offset;
        guint32 length = read_be32(chunk);
        if (length > size - offset - 12 ||
            memcmp(chunk + 4, "acTL", 4) == 0 ||
            memcmp(chunk + 4, "fcTL", 4) == 0 ||
            memcmp(chunk + 4, "fdAT", 4) == 0)
            return FALSE;
        offset += (gsize)length + 12;
        if (memcmp(chunk + 4, "IEND", 4) == 0)
            return length == 0 && offset == size;
    }
    return FALSE;
}

static const char *encoded_type(const guint8 *bytes, gsize size)
{
    static const guint8 png_signature[] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
    if (size >= sizeof(png_signature) &&
        memcmp(bytes, png_signature, sizeof(png_signature)) == 0)
        return png_is_static(bytes, size) ? "png" : NULL;
    if (size >= 3 && bytes[0] == 0xff && bytes[1] == 0xd8 && bytes[2] == 0xff)
        return "jpeg";
    return NULL;
}

static void size_prepared(GdkPixbufLoader *loader, gint width, gint height, gpointer data)
{
    DecodeSize *size = data;
    size->prepared = TRUE;
    if (width <= 0 || height <= 0 || !source_size_allowed(width, height)) {
        size->rejected = TRUE;
        /* The decoder can continue consuming this write after the signal returns. */
        gdk_pixbuf_loader_set_size(loader, 1, 1);
        return;
    }

    int longest = MAX(width, height);
    if (longest > COVER_DIMENSION)
        gdk_pixbuf_loader_set_size(loader, MAX(1, width * COVER_DIMENSION / longest),
                                  MAX(1, height * COVER_DIMENSION / longest));
}

static cairo_surface_t *pixbuf_surface(GdkPixbuf *pixbuf)
{
    int width = gdk_pixbuf_get_width(pixbuf);
    int height = gdk_pixbuf_get_height(pixbuf);
    if (width < 1 || height < 1 || width > COVER_DIMENSION || height > COVER_DIMENSION)
        return NULL;

    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return NULL;
    }
    cairo_surface_flush(surface);
    unsigned char *pixels = cairo_image_surface_get_data(surface);
    int stride = cairo_image_surface_get_stride(surface);
    const guint8 *src = gdk_pixbuf_read_pixels(pixbuf);
    int src_stride = gdk_pixbuf_get_rowstride(pixbuf);
    int channels = gdk_pixbuf_get_n_channels(pixbuf);

    for (int y = 0; y < height; y++) {
        guint32 *dest = (guint32 *)(pixels + y * stride);
        const guint8 *p = src + y * src_stride;
        for (int x = 0; x < width; x++, p += channels) {
            guint32 a = channels == 4 ? p[3] : 255;
            guint32 r = (p[0] * a + 127) / 255;
            guint32 g = (p[1] * a + 127) / 255;
            guint32 b = (p[2] * a + 127) / 255;
            dest[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    cairo_surface_mark_dirty(surface);
    return surface;
}

cairo_surface_t *island_artwork_blur(cairo_surface_t *cover)
{
    if (!cover || cairo_surface_get_type(cover) != CAIRO_SURFACE_TYPE_IMAGE)
        return NULL;
    const int w = cairo_image_surface_get_width(cover), h = cairo_image_surface_get_height(cover);
    if (!w || !h)
        return NULL;
    /* Center-crop and reduce once per decoded cover, never per frame. */
    enum { N = 16 };
    cairo_surface_t *small = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, N, N);
    if (cairo_surface_status(small) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(small);
        return NULL;
    }
    cairo_t *cr = cairo_create(small);
    double scale = (double)N / MIN(w, h);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, cover, (MIN(w, h) - w) / 2., (MIN(w, h) - h) / 2.);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(small);
    unsigned char *pixels = cairo_image_surface_get_data(small);
    int stride = cairo_image_surface_get_stride(small);
    /* Separable box filter over premultiplied channels, including alpha. */
    unsigned char tmp[N][N * 4];
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N * 4; x++) {
            int sum = 0;
            for (int i = -2; i <= 2; i++)
                sum += pixels[y * stride + CLAMP(x / 4 + i, 0, N - 1) * 4 + x % 4];
            tmp[y][x] = (sum + 2) / 5;
        }
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N * 4; x++) {
            int sum = 0;
            for (int i = -2; i <= 2; i++)
                sum += tmp[CLAMP(y + i, 0, N - 1)][x];
            pixels[y * stride + x] = (sum + 2) / 5;
        }
    cairo_surface_mark_dirty(small);
    return small;
}

guint32 island_artwork_accent(cairo_surface_t *surface)
{
    if (!surface || cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE ||
        cairo_image_surface_get_format(surface) != CAIRO_FORMAT_ARGB32)
        return 0;
    /* Group nearby hues instead of averaging complementary colours to grey. */
    typedef struct { guint64 score, count, red, green, blue; } Bucket;
    Bucket bins[64] = {0};
    Bucket *best = &bins[0];
    cairo_surface_flush(surface);
    const guint8 *pixels = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    for (int y = 0; y < cairo_image_surface_get_height(surface); ++y) {
        const guint32 *row = (const guint32 *)(pixels + y * stride);
        for (int x = 0; x < cairo_image_surface_get_width(surface); ++x) {
            const guint32 pixel = row[x], a = pixel >> 24;
            if (a < 192)
                continue;
            const guint r = ((pixel >> 16) & 255) * 255 / a;
            const guint g = ((pixel >> 8) & 255) * 255 / a;
            const guint b = (pixel & 255) * 255 / a;
            const guint chroma = MAX(r, MAX(g, b)) - MIN(r, MIN(g, b));
            if (chroma < 26)
                continue;
            Bucket *bin = &bins[((r >> 6) << 4) | ((g >> 6) << 2) | (b >> 6)];
            bin->score += chroma;
            bin->count++;
            bin->red += r;
            bin->green += g;
            bin->blue += b;
            if (bin->score > best->score)
                best = bin;
        }
    }
    if (!best->count)
        return 0;
    return (best->red / best->count << 16) | (best->green / best->count << 8) |
           (best->blue / best->count);
}

static cairo_surface_t *decode(const char *path, GCancellable *cancellable, int flags)
{
    gsize length;
    g_autofree guint8 *bytes = read_encoded(path, cancellable, &length, flags);
    if (!bytes || g_cancellable_is_cancelled(cancellable))
        return NULL;

    const char *type = encoded_type(bytes, length);
    if (!type)
        return NULL;

    DecodeSize size = { 0 };
    g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new_with_type(type, NULL);
    if (!loader)
        return NULL;
    g_signal_connect(loader, "size-prepared", G_CALLBACK(size_prepared), &size);

    gboolean complete = TRUE;
    for (gsize offset = 0; offset < length;) {
        gsize count = MIN(CHUNK_SIZE, length - offset);
        if (g_cancellable_is_cancelled(cancellable) ||
            !gdk_pixbuf_loader_write(loader, bytes + offset, count, NULL) || size.rejected) {
            complete = FALSE;
            break;
        }
        offset += count;
    }
    /* The loader consumed the input; don't keep the encoded file alive
     * while finalizing, orienting and allocating the Cairo surface. */
    g_clear_pointer(&bytes, g_free);
    gboolean closed = gdk_pixbuf_loader_close(loader, NULL);
    if (!closed || !complete || !size.prepared || size.rejected ||
        g_cancellable_is_cancelled(cancellable))
        return NULL;

    GdkPixbuf *pixbuf = gdk_pixbuf_loader_get_pixbuf(loader);
    if (!pixbuf)
        return NULL;
    g_autoptr(GdkPixbuf) oriented = gdk_pixbuf_apply_embedded_orientation(pixbuf);
    return oriented ? pixbuf_surface(oriented) : NULL;
}

cairo_surface_t *island_artwork_thumbnail(const char *path, GCancellable *cancellable)
{
    if (!path || !g_path_is_absolute(path) || g_cancellable_is_cancelled(cancellable))
        return NULL;
    return decode(path, cancellable, O_NOFOLLOW);
}

typedef struct {
    guint count, red, green, blue;
} ImageColorBin;

static guint32 image_rgb(guint r, guint g, guint b)
{
    return (r << 16) | (g << 8) | b;
}

static guint32 image_fallback_accent(guint r, guint g, guint b)
{
    /* For a single tone, keep its hue and move away from its brightness. */
    const guint target = 2 * r + 7 * g + b >= 1920 ? 64 : 255;
    return image_rgb((r + target) / 2, (g + target) / 2, (b + target) / 2);
}

static IslandImageColors image_sample(cairo_surface_t *surface)
{
    /* Keep the most common cluster rather than averaging unrelated colours. */
    ImageColorBin bins[512] = {0};
    guint opaque = 0;
    cairo_surface_flush(surface);
    const guint8 *pixels = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    const int width = cairo_image_surface_get_width(surface);
    const int height = cairo_image_surface_get_height(surface);
    for (int y = 0; y < height; y++) {
        const guint32 *row = (const guint32 *)(pixels + y * stride);
        for (int x = 0; x < width; x++) {
            const guint32 pixel = row[x];
            const guint a = pixel >> 24;
            if (a < 224)
                continue;
            const guint r = (((pixel >> 16) & 255) * 255 + a / 2) / a;
            const guint g = (((pixel >> 8) & 255) * 255 + a / 2) / a;
            const guint b = ((pixel & 255) * 255 + a / 2) / a;
            ImageColorBin *bin = &bins[((r >> 5) << 6) | ((g >> 5) << 3) | (b >> 5)];
            bin->count++;
            bin->red += r;
            bin->green += g;
            bin->blue += b;
            opaque++;
        }
    }
    if (!opaque)
        return (IslandImageColors){ 0x20242c, 0xc9d3e4 };

    /* Fixed bin order makes ties independent of the pixel traversal order. */
    const ImageColorBin *dominant = &bins[0];
    for (guint i = 1; i < G_N_ELEMENTS(bins); i++)
        if (bins[i].count > dominant->count)
            dominant = &bins[i];

    const int r = dominant->red / dominant->count;
    const int g = dominant->green / dominant->count;
    const int b = dominant->blue / dominant->count;
    IslandImageColors result = { image_rgb(r, g, b), image_fallback_accent(r, g, b) };
    guint best = 0;
    for (guint i = 0; i < G_N_ELEMENTS(bins); i++) {
        const ImageColorBin *bin = &bins[i];
        /* Ignore specks covering less than 1/64 of the visible content. */
        if (bin->count < (opaque + 63) / 64)
            continue;
        const int red = bin->red / bin->count;
        const int green = bin->green / bin->count;
        const int blue = bin->blue / bin->count;
        const int chroma = MAX(red, MAX(green, blue)) - MIN(red, MIN(green, blue));
        const int distance = MAX(ABS(red - r), MAX(ABS(green - g), ABS(blue - b)));
        if (chroma < 26 || distance < 48)
            continue;
        const guint score = bin->count * chroma;
        if (score > best) {
            best = score;
            result.accent = image_rgb(red, green, blue);
        }
    }
    return result;
}

gboolean island_artwork_image_colors(const char *path, GCancellable *cancellable,
                                     IslandImageColors *colors)
{
    if (!colors)
        return FALSE;
    cairo_surface_t *surface = island_artwork_thumbnail(path, cancellable);
    if (!surface)
        return FALSE;
    const IslandImageColors sampled = image_sample(surface);
    cairo_surface_destroy(surface);
    if (g_cancellable_is_cancelled(cancellable))
        return FALSE;
    *colors = sampled;
    return TRUE;
}

static void destroy_surface(gpointer surface)
{
    cairo_surface_destroy(surface);
}

static void load_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
    (void)source;
    const Request *request = data;
    cairo_surface_t *surface = NULL;
    if (!g_cancellable_is_cancelled(cancellable))
        surface = decode(request->path, cancellable, 0);
    g_task_return_pointer(task, surface, destroy_surface);
}

static void start_latest(IslandArtwork *artwork);

static void load_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    (void)data;
    GTask *task = G_TASK(result);
    const Request *request = g_task_get_task_data(task);
    IslandArtwork *artwork = request->owner;
    cairo_surface_t *surface = g_task_propagate_pointer(task, NULL);
    g_clear_object(&artwork->active);

    if (artwork->closed || request->generation != artwork->generation) {
        if (surface)
            cairo_surface_destroy(surface);
        if (!artwork->closed)
            start_latest(artwork);
        return;
    }

    artwork->surface = surface;
    if (surface && artwork->changed)
        artwork->changed(artwork->changed_data);
}

static void start_latest(IslandArtwork *artwork)
{
    char *path = local_path(artwork->uri);
    if (!path)
        return;

    Request *request = g_new(Request, 1);
    g_atomic_ref_count_inc(&artwork->refs);
    *request = (Request){ artwork, path, artwork->generation };
    artwork->active = g_cancellable_new();
    g_main_context_push_thread_default(artwork->context);
    g_autoptr(GTask) task = g_task_new(NULL, artwork->active, load_done, NULL);
    g_main_context_pop_thread_default(artwork->context);
    g_task_set_task_data(task, request, request_free);
    /* Leave return-on-cancel off: the replacement starts only after this worker exits. */
    g_task_run_in_thread(task, load_worker);
}

IslandArtwork *island_artwork_new(IslandArtworkChanged changed, gpointer data)
{
    IslandArtwork *artwork = g_new0(IslandArtwork, 1);
    g_atomic_ref_count_init(&artwork->refs);
    artwork->context = g_main_context_ref_thread_default();
    artwork->changed = changed;
    artwork->changed_data = data;
    return artwork;
}

void island_artwork_free(IslandArtwork *artwork)
{
    if (!artwork)
        return;
    artwork->closed = TRUE;
    if (artwork->active)
        g_cancellable_cancel(artwork->active);
    g_clear_pointer(&artwork->surface, cairo_surface_destroy);
    g_clear_pointer(&artwork->uri, g_free);
    artwork_unref(artwork);
}

void island_artwork_update(IslandArtwork *artwork, const char *uri)
{
    if (!artwork || artwork->closed)
        return;
    if (uri && !*uri)
        uri = NULL;
    if (g_strcmp0(uri, artwork->uri) == 0)
        return;

    char *copy = g_strdup(uri);
    g_free(artwork->uri);
    artwork->uri = copy;
    artwork->generation++;
    gboolean had_surface = artwork->surface != NULL;
    g_clear_pointer(&artwork->surface, cairo_surface_destroy);
    if (artwork->active)
        g_cancellable_cancel(artwork->active);
    else
        start_latest(artwork);
    if (had_surface && artwork->changed)
        artwork->changed(artwork->changed_data);
}

cairo_surface_t *island_artwork_get(const IslandArtwork *artwork, const char *uri)
{
    return artwork && g_strcmp0(uri, artwork->uri) == 0 ? artwork->surface : NULL;
}
