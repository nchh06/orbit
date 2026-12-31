#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "orbit_pin_store.h"
#include "orbit_display.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const tokens[] = {
    [ORBIT_DISPLAY_CLOCK] = "clock",
    [ORBIT_DISPLAY_MEDIA] = "media",
    [ORBIT_DISPLAY_TIMER] = "timer",
    [ORBIT_DISPLAY_NOTIFICATIONS] = "notifications",
    [ORBIT_DISPLAY_PERFORMANCE] = "performance",
};

static int
open_dir_at(int parent, const char *name, gboolean create)
{
    int flags = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    int fd = openat(parent, name, flags);
    if (fd < 0 && errno == ENOENT && create &&
        (mkdirat(parent, name, 0700) == 0 || errno == EEXIST))
        fd = openat(parent, name, flags);
    return fd;
}

static int
open_state_dir(const char *state_home, gboolean create)
{
    if (!state_home || !g_path_is_absolute(state_home)) {
        errno = EINVAL;
        return -1;
    }
    g_auto(GStrv) parts = g_strsplit(state_home + 1, "/", -1);
    for (gsize i = 0; parts[i]; i++) {
        if (!strcmp(parts[i], "..")) {
            errno = EINVAL;
            return -1;
        }
    }

    /* Walk from a held parent so no component in the state path follows links. */
    int fd = open_dir_at(AT_FDCWD, "/", FALSE);
    for (gsize i = 0; fd >= 0; i++) {
        if (parts[i] && (!*parts[i] || !strcmp(parts[i], ".")))
            continue;
        int child = open_dir_at(fd, parts[i] ? parts[i] : "orbit", create);
        int code = errno;
        close(fd);
        fd = child;
        if (!parts[i] || fd < 0) {
            errno = code;
            break;
        }
    }
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_uid == geteuid() &&
            (st.st_mode & 07777) == 0700)
            return fd;
        close(fd);
        errno = EACCES;
    }
    return -1;
}

static char *
pin_name(const char *display)
{
    g_autofree char *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, display, -1);
    return g_strconcat("compact-pin-", digest, NULL);
}

static gboolean
private_file(const struct stat *st)
{
    return S_ISREG(st->st_mode) && st->st_nlink == 1 && st->st_uid == geteuid() &&
           (st->st_mode & 07777) == 0600;
}

int
orbit_pin_load(const char *state_home, const char *display)
{
    if (!display || !*display)
        return 0;
    int dir = open_state_dir(state_home, FALSE);
    if (dir < 0)
        return 0;
    g_autofree char *name = pin_name(display);
    int ref = openat(dir, name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    close(dir);
    if (ref < 0)
        return 0;

    /* Inspect without activating a FIFO/device, then open the checked inode. */
    char bytes[sizeof "notifications"]; /* longest token plus one extra byte */
    struct stat st;
    int fd = -1;
    if (fstat(ref, &st) == 0 && private_file(&st) &&
        st.st_size > 0 && st.st_size < (off_t)sizeof bytes) {
        char fd_path[64];
        g_snprintf(fd_path, sizeof fd_path, "/proc/self/fd/%d", ref);
        fd = open(fd_path, O_RDONLY | O_CLOEXEC);
    }
    close(ref);
    if (fd < 0)
        return 0;

    gsize used = 0;
    while (used < sizeof bytes) {
        ssize_t n = read(fd, bytes + used, sizeof bytes - used);
        if (n == 0)
            break;
        if (n > 0)
            used += (gsize)n;
        else if (errno != EINTR) {
            used = 0;
            break;
        }
    }
    close(fd);
    for (guint i = 1; i < G_N_ELEMENTS(tokens); i++)
        if (tokens[i] && used == strlen(tokens[i]) && !memcmp(bytes, tokens[i], used))
            return (int)i;
    return 0;
}

static gboolean
write_pin(int dir, const char *name, const char *token)
{
    g_autofree char *tmp = NULL;
    int fd = -1;
    for (guint i = 0; i < 8; i++) {
        g_autofree char *id = g_uuid_string_random();
        g_free(tmp);
        tmp = g_strconcat(".orbit-pin-tmp-", id, NULL);
        fd = openat(dir, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0 || errno != EEXIST)
            break;
    }
    if (fd < 0)
        return FALSE;

    gboolean ok = fchmod(fd, 0600) == 0;
    gsize len = strlen(token);
    for (gsize used = 0; ok && used < len;) {
        ssize_t n = write(fd, token + used, len - used);
        if (n > 0)
            used += (gsize)n;
        else if (n == 0 || errno != EINTR)
            ok = FALSE;
    }
    if (ok) {
        int result;
        do {
            result = fsync(fd);
        } while (result < 0 && errno == EINTR);
        ok = result == 0;
    }
    if (close(fd) == 0 && ok && renameat(dir, tmp, dir, name) == 0)
        return TRUE;
    unlinkat(dir, tmp, 0);
    return FALSE;
}

gboolean
orbit_pin_save(const char *state_home, const char *display, int kind)
{
    if (!display || !*display || kind < 0 || kind >= (int)G_N_ELEMENTS(tokens) ||
        (kind && !tokens[kind]))
        return FALSE;
    int dir = open_state_dir(state_home, kind != 0);
    if (dir < 0)
        return kind == 0 && errno == ENOENT;

    g_autofree char *name = pin_name(display);
    struct stat st;
    int present = fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW);
    gboolean ok = FALSE;
    if (present == 0 && private_file(&st)) {
        if (kind)
            ok = write_pin(dir, name, tokens[kind]);
        else
            ok = unlinkat(dir, name, 0) == 0 || errno == ENOENT;
    } else if (present < 0 && errno == ENOENT) {
        ok = !kind || write_pin(dir, name, tokens[kind]);
    }
    close(dir);
    return ok;
}
