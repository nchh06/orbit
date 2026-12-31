#ifndef ISLAND_VISIBILITY_H
#define ISLAND_VISIBILITY_H

#include <glib.h>

typedef struct IslandVisibility IslandVisibility;

/* Use from one thread. Sources run on the thread-default main context at
 * construction. The callback borrows both strings for its duration, or gets
 * NULL, NULL when visibility data is unavailable. It may free the watcher. */
IslandVisibility *island_visibility_new(
    void (*update)(const char *monitors_json, const char *clients_json, gpointer data),
    gpointer data);
/* Coalesce a policy change with any pending compositor updates. */
void island_visibility_refresh(IslandVisibility *visibility);
void island_visibility_free(IslandVisibility *visibility);

#endif
