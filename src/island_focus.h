#pragma once

#include <glib.h>

typedef enum {
    ISLAND_FOCUS_NORMAL, ISLAND_FOCUS_FULLSCREEN, ISLAND_FOCUS_GAME
} IslandFocus;

/* Owned connector -> IslandFocus table. Missing entries remain interactive. */
GHashTable *island_focus_outputs(const char *monitors_json, const char *clients_json,
    gboolean fullscreen, gboolean games, const char *game_apps, const char *exceptions);

/* Owned address, or owned "" if no window matches. NULL means do not focus or launch.
 * Pass the installed desktop entry's StartupWMClass and a verified sender PID, if known.
 */
char *island_focus_target(const char *clients_json, const char *desktop_id,
    const char *wm_class, guint32 sender_pid);
