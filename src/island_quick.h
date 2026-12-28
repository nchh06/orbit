#ifndef ISLAND_QUICK_H
#define ISLAND_QUICK_H

#include <cairo.h>
#include <glib.h>
#include "island_controls.h"

enum {
    QUICK_MIRROR = 16, QUICK_SHUTTER, QUICK_DELAY, QUICK_ENLARGE,
    QUICK_MODE, QUICK_VIDEO_MIC, QUICK_QUALITY, QUICK_COUNT
};

typedef struct {
    /* Wi-Fi, Bluetooth, mic, do not disturb, camera, capture, clear,
     * history entries 1–3, favorites 1–3, remove entries 1–3. */
    gboolean enabled[16];
    int state[4]; /* -1 unknown, 0 off, 1 on (mic on means unmuted). */
    gboolean camera_on, gpu_probe;
    gboolean camera_mirror, camera_large, camera_capture, photo_busy;
    int camera_delay, countdown;
    gboolean video_enabled, video_mode, video_mic, recording, finalizing;
    int video_height, video_seconds;
    guint metrics;
    cairo_surface_t *frame; /* Optional borrowed Cairo image surface. */
    const char *history[3], *favorite[3], *status; /* Borrowed UTF-8. */
    double values[METRIC_COUNT];
    gint64 gpu_sample_us;
    cairo_surface_t *icons[3];
    double previous[METRIC_COUNT], progress;
    gboolean animating, camera_zoom;
} IslandQuick;

static inline guint island_metric_count(const IslandQuick *q)
{
    guint count = 0;
    for (int i = 0; i < METRIC_COUNT; i++)
        count += !!(q->metrics & METRIC_BIT(i));
    return count;
}

#endif
