#ifndef ISLAND_POINTER_H
#define ISLAND_POINTER_H

#include <glib.h>

typedef struct IslandPointer IslandPointer;

/* Use and free on the default main context's thread. Returns NULL without a
 * usable Hyprland environment; unavailable sockets are retried silently. */
IslandPointer *island_pointer_new(void (*position)(int x, int y, gpointer data),
                                  gpointer data);
void island_pointer_free(IslandPointer *pointer);

#endif
