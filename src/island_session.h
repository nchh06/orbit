#ifndef ISLAND_SESSION_H
#define ISLAND_SESSION_H

#include <glib.h>

/* Owned key shared by the session lock and the standalone control endpoint. */
char *island_session_key(const char *runtime_dir, const char *display_name, GError **error);

/* Returns a close-on-exec lock fd owned by the caller, or -1 with a G_FILE_ERROR.
 * runtime_dir must be absolute; a missing display_name defaults to wayland-0.
 * Lock contention fails immediately. Close the fd to release the lock.
 * Do not unlink the lock file. */
int island_session_lock(const char *runtime_dir, const char *display_name,
                        GError **error);

/* Opt-in standalone auto-restart. Call single-threaded, before GTK and before
 * taking the session lock. Returns -1 only in the UI
 * child, which continues normal startup and takes the session lock. Otherwise
 * the caller must exit with the returned status. Only exit status 1 retries. */
int island_session_supervise(void);

#endif
