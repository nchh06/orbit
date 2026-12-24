#ifndef ISLAND_FCITX_H
#define ISLAND_FCITX_H

#include <glib.h>

typedef struct IslandFcitx IslandFcitx;

/* Use and free on the same main context. The ID is borrowed for the callback. */
IslandFcitx *island_fcitx_new(void (*changed)(const char *id, gpointer data),
                             gpointer data);
void island_fcitx_free(IslandFcitx *fcitx);

#endif
