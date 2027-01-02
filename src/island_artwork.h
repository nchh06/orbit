#ifndef ISLAND_ARTWORK_H
#define ISLAND_ARTWORK_H

#include <cairo.h>
#include <gio/gio.h>

typedef struct IslandArtwork IslandArtwork;
typedef void (*IslandArtworkChanged)(gpointer data);

IslandArtwork *island_artwork_new(IslandArtworkChanged changed, gpointer data);
void island_artwork_free(IslandArtwork *artwork);

/* A local file URI only. Changed URLs invalidate the prior cover immediately. */
void island_artwork_update(IslandArtwork *artwork, const char *uri);
/* Borrowed on the main context, only for the requested URI; NULL until ready. */
cairo_surface_t *island_artwork_get(const IslandArtwork *artwork, const char *uri);
/* Sample a decoded ARGB32 cover once. Zero means keep the theme accent. */
guint32 island_artwork_accent(cairo_surface_t *surface);
/* Small, prefiltered background. Caller owns the returned surface. */
cairo_surface_t *island_artwork_blur(cairo_surface_t *cover);

/* Worker only: bounded local PNG/JPEG, no symlink following for shelf files.
 * Caller owns the returned surface. */
cairo_surface_t *island_artwork_thumbnail(const char *path, GCancellable *cancellable);

typedef struct {
    guint32 background;
    guint32 accent;
} IslandImageColors;

/* Worker only: same file limits as the thumbnail. Writes raw RRGGBB on success;
 * the renderer remains responsible for contrast. */
gboolean island_artwork_image_colors(const char *path, GCancellable *cancellable,
                                     IslandImageColors *colors);

#endif
