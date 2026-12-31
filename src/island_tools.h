#ifndef ISLAND_TOOLS_H
#define ISLAND_TOOLS_H

#include <gtk/gtk.h>
#include "island_quick.h"
#include "island_camera.h"
#include "island_controls.h"
#include "island_history.h"

enum { ISLAND_FAVORITES = 3, ISLAND_DESKTOP_ID_BYTES = 256 };

typedef struct {
    char values[ISLAND_FAVORITES][ISLAND_DESKTOP_ID_BYTES];
} IslandFavoriteIds;

typedef struct {
    GAppInfo *apps[ISLAND_FAVORITES];
    cairo_surface_t *icons[ISLAND_FAVORITES];
} IslandFavorites;

typedef struct {
    gboolean enabled, mirror, large, capture, video, video_mic;
    int video_height, delay;
} IslandCameraSettings;

typedef struct {
    IslandQuick view;
    IslandHistory history;
    IslandCamera *camera;
    IslandControls *controls;
    GtkWidget *area;
    IslandFavorites favorites;
    guint refresh, video, initial;
    guint tick;
    gboolean motion, bounce;
    gint64 started;
    gint64 camera_deadline;
    gint64 shutter_deadline;
    gint64 recording_start;
    IslandCameraSettings camera_settings;
    struct IslandPhoto *photo;
    GSList *pending_photos;
} IslandTools;

void island_tools_init(IslandTools *tools, GtkWidget *area, gboolean history);
const IslandQuick *island_tools_view(const IslandTools *tools);
void island_tools_set_sampling(IslandTools *tools, guint mask, guint metrics,
                               gboolean gpu_probe, gboolean open);
void island_tools_set_history(IslandTools *tools, gboolean enabled, gboolean open);
/* Changes defaults without starting a device; call while the camera is idle. */
void island_tools_set_camera_settings(IslandTools *tools, const IslandCameraSettings *settings);
gboolean island_tools_photo_pending(const IslandTools *tools);
IslandFavoriteIds island_tools_parse_favorites(const char *csv);
IslandFavorites island_tools_prepare_favorites(GtkWidget *area, const IslandFavoriteIds *ids,
    cairo_surface_t *(*icon)(GtkWidget *, GIcon *, const char *));
void island_tools_replace_favorites(IslandTools *tools, IslandFavorites *prepared);
void island_favorites_clear(IslandFavorites *favorites);
G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(IslandFavorites, island_favorites_clear)
void island_tools_open(IslandTools *tools);
void island_tools_close(IslandTools *tools);
void island_tools_action(IslandTools *tools, int action);
void island_tools_clear(IslandTools *tools);

#endif
