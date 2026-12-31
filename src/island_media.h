#ifndef ISLAND_MEDIA_H
#define ISLAND_MEDIA_H

#include <glib.h>

typedef struct IslandMedia IslandMedia;

typedef struct {
    gboolean has_player, playing;
    gboolean has_volume;
    double volume;
    gboolean can_toggle, can_previous, can_next, can_seek;
    const char *title, *artist, *art_url;
    const char *desktop_entry; /* NULL if unavailable or still loading. */
    gint64 position_us, length_us;
    guint64 track_revision; /* Changes when the selected player or its track changes. */
    int player_count;
    int loop_mode; /* 0 = None, 1 = Track, 2 = Playlist. */
    gboolean manual_player, can_raise, can_shuffle, shuffle, can_loop;
    const char *player_name, *track_url;
    const char *player_id; /* Unique bus owner, not a display name. */
    guint32 player_pid;
} IslandMediaSnapshot;

IslandMedia *island_media_new(void);
void island_media_free(IslandMedia *media);

/* Reports changes from one known volume to another on a nonselected player.
 * Pass NULL as changed to stop watching. No initial value is reported. */
void island_media_watch_background_volume(IslandMedia *media,
    void (*changed)(double volume, gpointer data), gpointer data);

/* Strings are borrowed; use or copy them before returning to the main loop. */
IslandMediaSnapshot island_media_snapshot(const IslandMedia *media);

void island_media_toggle(IslandMedia *media);
void island_media_previous(IslandMedia *media);
void island_media_next(IslandMedia *media);
void island_media_seek(IslandMedia *media, double fraction);
void island_media_cycle(IslandMedia *media);
void island_media_enable_tab_pids(IslandMedia *media);
void island_media_set_tab_pids(IslandMedia *media, gboolean enabled);
typedef void (*IslandPlayerFunc)(const IslandMediaSnapshot *player, gpointer data);
void island_media_foreach(const IslandMedia *media, IslandPlayerFunc visit, gpointer data);
gboolean island_media_select(IslandMedia *media, const char *owner); /* NULL = auto */
void island_media_focus_pid(IslandMedia *media, guint32 pid);
/* Optional local Hyprland helper; NULL keeps native MPRIS Raise only. */
void island_media_set_hyprctl(IslandMedia *media, const char *path);
void island_media_raise(IslandMedia *media);
void island_media_shuffle(IslandMedia *media);
void island_media_loop(IslandMedia *media);

#endif
