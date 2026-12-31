#ifndef ISLAND_AGENDA_H
#define ISLAND_AGENDA_H

#include "island_view.h"

typedef struct IslandAgenda IslandAgenda;
/* NULL path: offline holidays only, never launch the EDS helper. */
IslandAgenda *island_agenda_new(const char *path, guint groups, GSourceFunc changed, gpointer data);
/* One explicit day, independent of the Home agenda. NULL when EDS is off. */
IslandAgenda *island_agenda_for_day(const IslandAgenda *home, GDateTime *date);
/* Reformat the cached Home agenda without restarting its personal query. */
void island_agenda_set_groups(IslandAgenda *agenda, guint groups);
void island_agenda_refresh(IslandAgenda *agenda);
void island_agenda_snapshot(const IslandAgenda *agenda, IslandScene *scene);
void island_agenda_free(IslandAgenda *agenda);

#endif
