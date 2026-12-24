#ifndef ISLAND_SOURCES_H
#define ISLAND_SOURCES_H

#include "island_view.h"

typedef struct IslandSources IslandSources;

IslandSources *island_sources_new(IslandMedia *media, IslandAudio *audio,
                                  const char *helper, GSourceFunc changed, gpointer data);
void island_sources_free(IslandSources *sources);
void island_sources_open(IslandSources *sources);
void island_sources_close(IslandSources *sources);
void island_sources_snapshot(const IslandSources *sources, IslandScene *scene);
gboolean island_sources_choose(IslandSources *sources, int index);
void island_sources_raise(IslandSources *sources, IslandMediaSnapshot media);

#endif
