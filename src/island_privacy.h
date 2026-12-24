#ifndef ISLAND_PRIVACY_H
#define ISLAND_PRIVACY_H

#include <glib.h>

typedef struct IslandPrivacy IslandPrivacy;

enum {
    ISLAND_PRIVACY_CAMERA = 1,
    ISLAND_PRIVACY_MIC = 2,
    ISLAND_PRIVACY_SCREEN = 4,
};

/* Default GLib context. Each connection publishes a fresh baseline, even
 * zero. Loss of a verified connection is not a device stop event. */
IslandPrivacy *island_privacy_new(void (*changed)(guint mask, gpointer data),
                                  void (*lost)(gpointer data), gpointer data);
void island_privacy_free(IslandPrivacy *privacy);

/* The last published mask, or zero before the baseline is ready. */
guint island_privacy_active(IslandPrivacy *privacy);

#endif
