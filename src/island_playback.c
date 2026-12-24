#include "island_playback.h"

enum {
    PAUSE_US = 600000,
    STOP_US = 2 * G_USEC_PER_SEC,
    DEDUPE_US = 3 * G_USEC_PER_SEC,
};

static void remember(IslandPlayback *s, IslandMediaSnapshot m)
{
    g_set_str(&s->player_id, m.has_player ? m.player_id : NULL);
    s->track_revision = m.has_player ? m.track_revision : 0;
    s->has_player = !!m.has_player;
    s->playing = m.has_player && m.playing;
    s->pending = s->holding = FALSE;
}

static IslandPlaybackEvent publish(IslandPlayback *s, IslandPlaybackEvent event,
    const char *player_id, gint64 now, gboolean direct, gboolean resumed)
{
    if (direct)
        return event;
    if (!resumed && s->external[event].sent && now - s->external[event].at < DEDUPE_US &&
        g_strcmp0(s->external[event].player_id, player_id) == 0)
        return PLAYBACK_NONE;
    s->external[event].sent = TRUE;
    s->external[event].at = now;
    g_set_str(&s->external[event].player_id, player_id);
    return event;
}

IslandPlaybackEvent island_playback_update(IslandPlayback *s, IslandMediaSnapshot m,
    gint64 now, gboolean direct)
{
    const gboolean was_observed_paused = s->observed_paused;
    s->observed_paused = m.has_player && !m.playing;
    if (!s->initialized) {
        s->initialized = TRUE;
        remember(s, m);
        return PLAYBACK_NONE;
    }

    if (m.has_player && m.playing) {
        const gboolean held = s->holding;
        const gboolean was_playing = s->playing;
        const gboolean same_owner = s->has_player && g_strcmp0(s->player_id, m.player_id) == 0;
        const gboolean track_changed = s->track_revision != m.track_revision;
        remember(s, m);
        if (held)
            return PLAYBACK_NONE;
        if (!was_playing)
            return publish(s, PLAYBACK_PLAY, m.player_id, now, direct, same_owner);
        if (direct && same_owner && track_changed)
            return PLAYBACK_TRACK;
        return PLAYBACK_NONE;
    }

    if (m.has_player && !s->playing) {
        const gboolean direct_track = direct && s->has_player && !s->pending &&
            g_strcmp0(s->player_id, m.player_id) == 0 && s->track_revision != m.track_revision;
        remember(s, m);
        return direct_track ? PLAYBACK_TRACK : PLAYBACK_NONE;
    }
    if (!s->has_player)
        return PLAYBACK_NONE;

    /* Switching between paused and missing must not refresh an active hold. */
    if (!s->pending) {
        s->pending = TRUE;
        s->pending_since = now;
    }
    s->holding = s->playing;
    const gboolean direct_pause = direct && m.has_player && !was_observed_paused;
    const gint64 delay = m.has_player ? PAUSE_US : STOP_US;
    if (!direct_pause && now - s->pending_since < delay)
        return PLAYBACK_NONE;
    if (m.has_player) {
        remember(s, m);
        return publish(s, PLAYBACK_PAUSE, m.player_id, now, direct_pause, FALSE);
    }

    IslandPlaybackEvent event = publish(s, PLAYBACK_STOP, s->player_id, now, FALSE, FALSE);
    remember(s, m);
    return event;
}

void island_playback_clear(IslandPlayback *s)
{
    g_free(s->player_id);
    for (guint i = 0; i < G_N_ELEMENTS(s->external); ++i)
        g_free(s->external[i].player_id);
    *s = (IslandPlayback){0};
}
