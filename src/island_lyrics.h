#ifndef ISLAND_LYRICS_H
#define ISLAND_LYRICS_H

#include <glib.h>

typedef struct IslandLyrics IslandLyrics;

/* Use from the thread whose thread-default main context is captured at creation. */
IslandLyrics *island_lyrics_new(void);
void island_lyrics_free(IslandLyrics *lyrics);
void island_lyrics_update(IslandLyrics *lyrics, const char *track_url);

/* Borrowed until the track changes or lyrics is freed. NULL also denotes a blank cue. */
const char *island_lyrics_line(const IslandLyrics *lyrics, gint64 position_us);

#endif
