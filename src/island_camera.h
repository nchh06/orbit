#ifndef ISLAND_CAMERA_H
#define ISLAND_CAMERA_H

#include <cairo.h>
#include <glib.h>

typedef struct IslandCamera IslandCamera;

/* These functions are for the main thread, with its GLib context running. */
IslandCamera *island_camera_new(void);
IslandCamera *island_camera_record(int height, gboolean mic, gboolean mirror,
                                   const char *directory);
gboolean island_camera_set_mic(IslandCamera *camera, gboolean enabled);
gboolean island_camera_mic_enabled(const IslandCamera *camera);
/* Consumes the recording; callback runs after the muxer has exited. */
void island_camera_finish(IslandCamera *camera, void (*done)(gboolean, gpointer), gpointer data);
void island_camera_free(IslandCamera *camera);

/* Borrowed latest frame, updated in place. NULL until ready or on failure. */
cairo_surface_t *island_camera_frame(IslandCamera *camera);
gboolean island_camera_failed(IslandCamera *camera);

/* Synchronous worker API; frame must be a private image copy. */
gboolean island_camera_save_png(cairo_surface_t *frame, gboolean mirror, const char *directory);

#endif
