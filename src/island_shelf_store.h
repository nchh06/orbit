#ifndef ISLAND_SHELF_STORE_H
#define ISLAND_SHELF_STORE_H

#include <gio/gio.h>

/* path is an absolute state filename in an Orbit-owned private directory.
 * Loading a missing state is successful and returns zero. Each returned GFile
 * is owned by the caller; only the first return-value entries are written. */
gboolean island_shelf_save(const char *path, GFile *const *files,
                           const gboolean *pinned, guint count, GError **error);
guint island_shelf_load(const char *path, GFile **files, gboolean *pinned,
                        guint capacity, GError **error);
gboolean island_shelf_forget(const char *path, GError **error);

#endif
