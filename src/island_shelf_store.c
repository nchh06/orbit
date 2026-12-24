#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "island_shelf_store.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SHELF_COUNT_MAX 16u
#define SHELF_PATH_MAX 4095u
#define SHELF_STATE_MAX (96u * 1024u)
#define SHELF_HEADER "orbit-shelf-1\n"

static gboolean
io_error(GError **error, int code, const char *operation)
{
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(code),
                "%s: %s", operation, g_strerror(code));
    return FALSE;
}

/* The directory fd fixes the parent used by all subsequent operations, even
 * if the path to that directory changes. The final directory cannot be a link. */
static gboolean
open_state_dir(const char *path, gboolean create, int *fd, GError **error)
{
    if (!path || !g_path_is_absolute(path))
        return io_error(error, EINVAL, "Invalid shelf state path");
    const char *name = strrchr(path, '/') + 1;
    if (!*name || !strcmp(name, ".") || !strcmp(name, ".."))
        return io_error(error, EINVAL, "Invalid shelf state filename");

    g_autofree char *dir = g_path_get_dirname(path);
    g_autofree char *base = g_path_get_basename(dir);
    if (!strcmp(base, ".") || !strcmp(base, ".."))
        return io_error(error, EINVAL, "Invalid shelf state directory");
    int dir_fd = open(dir, O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
    if (dir_fd < 0 && errno == ENOENT && create) {
        if (g_mkdir_with_parents(dir, 0700) < 0)
            return io_error(error, errno, "Create shelf state directory");
        dir_fd = open(dir, O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
    }
    if (dir_fd < 0) {
        if (errno == ENOENT && !create) {
            *fd = -1;
            return TRUE;
        }
        return io_error(error, errno, "Open shelf state directory");
    }

    struct stat st;
    if (fstat(dir_fd, &st) < 0) {
        int code = errno;
        close(dir_fd);
        return io_error(error, code, "Inspect shelf state directory");
    }
    if (st.st_uid != geteuid() || (st.st_mode & 07777) != 0700) {
        close(dir_fd);
        return io_error(error, EACCES, "Shelf state directory must be private (0700)");
    }
    *fd = dir_fd;
    return TRUE;
}

static gboolean
check_state(const struct stat *st, GError **error)
{
    if (!S_ISREG(st->st_mode) || st->st_nlink != 1)
        return io_error(error, EINVAL, "Shelf state must be a regular, unshared file");
    if (st->st_uid != geteuid() || (st->st_mode & 07777) != 0600)
        return io_error(error, EACCES, "Shelf state file must be private (0600)");
    return TRUE;
}

static gboolean
write_state(int dir_fd, const char *name, const GString *data, GError **error)
{
    struct stat st;
    if (fstatat(dir_fd, name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!check_state(&st, error))
            return FALSE;
    } else if (errno != ENOENT) {
        return io_error(error, errno, "Inspect shelf state");
    }

    g_autofree char *id = NULL;
    g_autofree char *tmp = NULL;
    int fd;
    do {
        g_free(id);
        g_free(tmp);
        id = g_uuid_string_random();
        tmp = g_strconcat(".orbit-shelf-tmp-", id, NULL);
        if (!strcmp(tmp, name)) {
            fd = -1;
            errno = EEXIST;
        } else {
            fd = openat(dir_fd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        }
    } while (fd < 0 && errno == EEXIST);
    if (fd < 0)
        return io_error(error, errno, "Create temporary shelf state");

    int code = 0;
    if (fchmod(fd, 0600) < 0)
        code = errno;
    for (gsize offset = 0; !code && offset < data->len;) {
        ssize_t n = write(fd, data->str + offset, data->len - offset);
        if (n > 0)
            offset += (gsize)n;
        else if (n == 0 || errno != EINTR)
            code = n == 0 ? EIO : errno;
    }
    if (!code && fsync(fd) < 0)
        code = errno;
    if (close(fd) < 0 && !code)
        code = errno;
    if (!code && renameat(dir_fd, tmp, dir_fd, name) < 0)
        code = errno;
    if (code) {
        unlinkat(dir_fd, tmp, 0);
        return io_error(error, code, "Save shelf state");
    }
    return TRUE;
}

gboolean
island_shelf_save(const char *path, GFile *const *files,
                  const gboolean *pinned, guint count, GError **error)
{
    g_return_val_if_fail(count == 0 || (files && pinned), FALSE);
    int dir_fd;
    if (!open_state_dir(path, TRUE, &dir_fd, error))
        return FALSE;

    /* Base64 keeps the format line-oriented even for arbitrary path bytes. */
    g_autoptr(GString) data = g_string_new(SHELF_HEADER);
    g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                       g_free, NULL);
    for (guint i = 0; i < count && g_hash_table_size(seen) < SHELF_COUNT_MAX; i++) {
        if (!files[i] || !g_file_is_native(files[i]))
            continue;
        g_autofree char *local = g_file_get_path(files[i]);
        if (!local || !g_path_is_absolute(local) || strlen(local) > SHELF_PATH_MAX ||
            g_hash_table_contains(seen, local))
            continue;
        g_autofree char *encoded = g_base64_encode((const guchar *)local, strlen(local));
        g_string_append_printf(data, "%d %s\n", !!pinned[i], encoded);
        g_hash_table_add(seen, g_steal_pointer(&local));
    }
    gboolean ok = write_state(dir_fd, strrchr(path, '/') + 1, data, error);
    close(dir_fd);
    return ok;
}

static char *
read_state(int dir_fd, const char *name, GError **error)
{
    /* Inspect the pinned inode before opening it for I/O. Unlike a normal
     * open, O_PATH does not activate FIFOs or devices. O_NOFOLLOW means a
     * link gets inspected as a link, and check_state rejects it. */
    int ref = openat(dir_fd, name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (ref < 0) {
        if (errno != ENOENT)
            io_error(error, errno, "Locate shelf state");
        return NULL;
    }
    struct stat st;
    if (fstat(ref, &st) < 0) {
        int code = errno;
        close(ref);
        io_error(error, code, "Inspect shelf state");
        return NULL;
    }
    if (!check_state(&st, error)) {
        close(ref);
        return NULL;
    }
    if (st.st_size > SHELF_STATE_MAX) {
        close(ref);
        io_error(error, EFBIG, "Shelf state exceeds size limit");
        return NULL;
    }

    char fd_path[64];
    g_snprintf(fd_path, sizeof fd_path, "/proc/self/fd/%d", ref);
    int fd = open(fd_path, O_RDONLY | O_CLOEXEC);
    int code = errno;
    close(ref);
    if (fd < 0) {
        io_error(error, code, "Open shelf state");
        return NULL;
    }

    g_autofree char *data = g_malloc(SHELF_STATE_MAX + 1);
    gsize used = 0;
    while (used <= SHELF_STATE_MAX) {
        ssize_t n = read(fd, data + used, SHELF_STATE_MAX + 1 - used);
        if (!n)
            break;
        if (n > 0) {
            used += (gsize)n;
        } else if (errno != EINTR) {
            code = errno;
            close(fd);
            io_error(error, code, "Read shelf state");
            return NULL;
        }
    }
    close(fd);
    if (used > SHELF_STATE_MAX) {
        io_error(error, EFBIG, "Shelf state exceeds size limit");
        return NULL;
    }
    data[used] = '\0';
    if (memchr(data, '\0', used) || !g_str_has_prefix(data, SHELF_HEADER)) {
        io_error(error, EINVAL, "Invalid shelf state format");
        return NULL;
    }
    return g_steal_pointer(&data);
}

static char *
decode_path(const char *entry)
{
    gsize len = strlen(entry);
    if (len < 3 || len > 2 + ((SHELF_PATH_MAX + 2) / 3) * 4 ||
        (entry[0] != '0' && entry[0] != '1') || entry[1] != ' ')
        return NULL;
    gsize bytes;
    g_autofree guchar *raw = g_base64_decode(entry + 2, &bytes);
    if (!bytes || bytes > SHELF_PATH_MAX || raw[0] != '/' || memchr(raw, '\0', bytes))
        return NULL;
    /* GLib's decoder ignores non-alphabet characters; require exact syntax. */
    g_autofree char *canonical = g_base64_encode(raw, bytes);
    if (strcmp(canonical, entry + 2))
        return NULL;
    return g_strndup((const char *)raw, bytes);
}

guint
island_shelf_load(const char *path, GFile **files, gboolean *pinned,
                  guint capacity, GError **error)
{
    g_return_val_if_fail(capacity == 0 || (files && pinned), 0);
    int dir_fd;
    if (!open_state_dir(path, FALSE, &dir_fd, error) || dir_fd < 0)
        return 0;
    g_autofree char *data = read_state(dir_fd, strrchr(path, '/') + 1, error);
    close(dir_fd);
    if (!data)
        return 0;

    g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                       g_free, NULL);
    guint count = 0;
    for (char *entry = data + sizeof SHELF_HEADER - 1;
         *entry && count < MIN(capacity, SHELF_COUNT_MAX);) {
        char *end = strchr(entry, '\n');
        if (end)
            *end = '\0';
        g_autofree char *local = decode_path(entry);
        if (local) {
            g_autoptr(GFile) file = g_file_new_for_path(local);
            g_autofree char *normalized = g_file_get_path(file);
            struct stat st;
            /* Metadata only: no source file (regular or otherwise) is opened.
             * Check the path we will actually return after GFile normalizes it. */
            if (normalized && !g_hash_table_contains(seen, normalized) &&
                stat(normalized, &st) == 0 && (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode))) {
                g_hash_table_add(seen, g_steal_pointer(&normalized));
                files[count] = g_steal_pointer(&file);
                pinned[count++] = entry[0] == '1';
            }
        }
        if (!end)
            break;
        entry = end + 1;
    }
    return count;
}

gboolean
island_shelf_forget(const char *path, GError **error)
{
    int dir_fd;
    if (!open_state_dir(path, FALSE, &dir_fd, error))
        return FALSE;
    if (dir_fd < 0)
        return TRUE;

    /* Never traverse a state link or remove a directory, even for bad state. */
    int result = unlinkat(dir_fd, strrchr(path, '/') + 1, 0);
    int code = errno;
    close(dir_fd);
    return result == 0 || code == ENOENT ||
           io_error(error, code, "Forget shelf state");
}
