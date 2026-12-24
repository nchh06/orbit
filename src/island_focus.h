#pragma once

#include <glib.h>

typedef enum {
    ISLAND_FOCUS_NORMAL, ISLAND_FOCUS_FULLSCREEN, ISLAND_FOCUS_GAME
} IslandFocus;

/* Owned connector -> IslandFocus table. Missing entries remain interactive. */
GHashTable *island_focus_outputs(const char *monitors_json, const char *clients_json,
    gboolean fullscreen, gboolean games, const char *game_apps, const char *exceptions);
