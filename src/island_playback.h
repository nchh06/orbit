#ifndef ISLAND_PLAYBACK_H
#define ISLAND_PLAYBACK_H

#include "island_media.h"

typedef enum {
    PLAYBACK_NONE,
    PLAYBACK_PLAY,
    PLAYBACK_PAUSE,
    PLAYBACK_STOP,
    PLAYBACK_TRACK,
} IslandPlaybackEvent;

/* Zero-initialize before use; clear before discarding or reusing the state. */
typedef struct {
    gboolean holding;
    gboolean playing, has_player;

    gboolean initialized;
    gboolean pending;
    gint64 pending_since;
    gboolean observed_paused;
    guint64 track_revision;
    char *player_id;
    struct {
        gboolean sent;
        gint64 at;
        char *player_id;
    } external[PLAYBACK_STOP + 1];
} IslandPlayback;

/* now is monotonic microseconds. Mark observed results of local commands direct. */
IslandPlaybackEvent island_playback_update(IslandPlayback *state, IslandMediaSnapshot m,
    gint64 now, gboolean direct);
void island_playback_clear(IslandPlayback *state);

#endif
