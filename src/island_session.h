#ifndef ISLAND_SESSION_H
#define ISLAND_SESSION_H

#include <glib.h>

/* Returns a close-on-exec lock fd owned by the caller, or -1 with a G_FILE_ERROR.
 * runtime_dir must be absolute; a missing display_name defaults to wayland-0.
 * Close the fd to release the lock. Do not unlink the lock file. In managed
 * mode supervisor_fd must be the write end of the supervisor's stdout pipe. */
int island_session_lock(const char *runtime_dir, const char *display_name,
                        gboolean managed, int supervisor_fd, GError **error);

/* Checks for a reader on a write-only pipe without reading or writing data. */
gboolean island_session_supervisor_alive(int fd);

/* Managed auto-restart only. Call single-threaded, before CLI parsing or GTK,
 * with the write end of Noctalia's stdout pipe. Returns -1 only in the UI
 * child, which continues normal startup and takes the session lock. Otherwise
 * the caller must exit with the returned status. Only exit status 1 retries. */
int island_session_supervise(int fd);

#endif
