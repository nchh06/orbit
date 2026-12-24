#ifndef ISLAND_TOOLS_H
#define ISLAND_TOOLS_H

#include <gtk/gtk.h>
#include "island_quick.h"
#include "island_camera.h"
#include "island_controls.h"
#include "island_history.h"

typedef struct {
    IslandQuick view;
    IslandHistory history;
    IslandCamera *camera;
    IslandControls *controls;
    GtkWidget *area;
    GAppInfo *apps[3];
    guint refresh, video, initial;
    guint tick;
    gboolean motion, bounce;
    gint64 started;
    gint64 camera_deadline;
    gint64 shutter_deadline;
    gint64 recording_start;
    gboolean default_video_mic;
    struct IslandPhoto *photo;
} IslandTools;

const IslandQuick *island_tools_init(IslandTools *tools, GtkWidget *area,
                                     const char *ids, gboolean history);
void island_tools_open(IslandTools *tools);
void island_tools_close(IslandTools *tools);
void island_tools_action(IslandTools *tools, int action);
void island_tools_clear(IslandTools *tools);

#endif
