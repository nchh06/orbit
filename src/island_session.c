#define _GNU_SOURCE

#include "island_session.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum { LOCK_WAIT_MS = 2000, LOCK_RETRY_MS = 50 };
enum { MAX_RETRIES = 3, FIRST_BACKOFF_MS = 250, STOP_GRACE_MS = 1000 };
enum { WATCH_WAKE = 0, WATCH_CLOSED = -1, WATCH_ERROR = -2 };

static gboolean
supervisor_poll_alive(int fd, int timeout_ms)
{
    struct pollfd watched = { .fd = fd, .events = 0 };

    /* Exceptional conditions are reported even with an empty events mask.
     * Treat EINTR as a wakeup during the timed wait so its deadline is rechecked. */
    int result;
    do {
        result = poll(&watched, 1, timeout_ms);
    } while (result < 0 && errno == EINTR && timeout_ms == 0);

    if (result < 0)
        return errno == EINTR;
    return !(watched.revents & (POLLERR | POLLHUP | POLLNVAL));
}

gboolean
island_session_supervisor_alive(int fd)
{
    struct stat info;
    if (fd < 0 || fstat(fd, &info) < 0 || !S_ISFIFO(info.st_mode))
        return FALSE;

    int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && (flags & O_ACCMODE) == O_WRONLY &&
           supervisor_poll_alive(fd, 0);
}

/* Block without periodic wakeups: a child exit, stop signal or reader closure
 * all wake poll, including when the child exits before we get here. */
static int
watch_event(int signal_fd, int pipe_fd, int timeout_ms)
{
    struct pollfd fds[] = {
        { .fd = signal_fd, .events = POLLIN },
        { .fd = pipe_fd, .events = 0 },
    };
    if (poll(fds, G_N_ELEMENTS(fds), timeout_ms) < 0)
        return errno == EINTR ? WATCH_WAKE : WATCH_ERROR;

    if (fds[0].revents & POLLIN) {
        struct signalfd_siginfo info;
        ssize_t n = read(signal_fd, &info, sizeof(info));
        if (n == sizeof(info)) {
            if (info.ssi_signo == SIGTERM || info.ssi_signo == SIGINT)
                return (int) info.ssi_signo;
        } else if (n >= 0 || (errno != EAGAIN && errno != EINTR)) {
            return WATCH_ERROR;
        }
    }
    if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
        return WATCH_ERROR;
    if (fds[1].revents & (POLLERR | POLLHUP | POLLNVAL))
        return WATCH_CLOSED;
    return WATCH_WAKE;
}

static int
ms_until(gint64 deadline)
{
    gint64 remaining = MAX(0, deadline - g_get_monotonic_time());
    return (int) ((remaining + G_TIME_SPAN_MILLISECOND - 1) / G_TIME_SPAN_MILLISECOND);
}

static pid_t
wait_child(pid_t child, int *status, int options)
{
    pid_t result;
    do {
        result = waitpid(child, status, options);
    } while (result < 0 && errno == EINTR);
    return result;
}

static void
stop_child(pid_t child, int signal_fd, int signum)
{
    kill(child, signum);

    gint64 deadline = g_get_monotonic_time() + STOP_GRACE_MS * G_TIME_SPAN_MILLISECOND;
    int status, timeout_ms;
    while (wait_child(child, &status, WNOHANG) == 0) {
        if ((timeout_ms = ms_until(deadline)) == 0 ||
            watch_event(signal_fd, -1, timeout_ms) == WATCH_ERROR) {
            kill(child, SIGKILL);
            wait_child(child, &status, 0);
            break;
        }
    }
}

static int
watch_exit_status(int event)
{
    return event == WATCH_CLOSED ? 0 : event == WATCH_ERROR ? 1 : 128 + event;
}

int
island_session_supervise(int fd)
{
    if (!island_session_supervisor_alive(fd))
        return 1;

    sigset_t signals, old_mask;
    sigemptyset(&signals);
    sigaddset(&signals, SIGCHLD);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGINT);
    if (sigprocmask(SIG_BLOCK, &signals, &old_mask) < 0)
        return 1;

    int signal_fd = signalfd(-1, &signals, SFD_CLOEXEC | SFD_NONBLOCK);
    int result = 1;
    if (signal_fd < 0)
        goto restore_mask;

    /* Keep children waitable even if SIGCHLD was inherited as SIG_IGN. */
    struct sigaction old_chld, chld = { .sa_handler = SIG_DFL };
    sigemptyset(&chld.sa_mask);
    if (sigaction(SIGCHLD, &chld, &old_chld) < 0)
        goto close_signal_fd;

    char original_name[16];
    gboolean can_rename = prctl(PR_GET_NAME, original_name, 0L, 0L, 0L) == 0;
    gboolean renamed = FALSE;
    const pid_t supervisor = getpid();
    gint64 retries[MAX_RETRIES];
    guint n_retries = 0;

    for (gboolean retrying = FALSE; ; retrying = TRUE) {
        int event = watch_event(signal_fd, fd, 0);
        if (event != WATCH_WAKE) {
            result = watch_exit_status(event);
            break;
        }

        pid_t child = fork();
        if (child < 0)
            break;
        if (child == 0) {
            /* SIGKILL still works if GTK has blocked or caught TERM. Check
             * getppid after arming it to cover death before prctl. */
            if (prctl(PR_SET_PDEATHSIG, (long) SIGKILL, 0L, 0L, 0L) < 0 ||
                getppid() != supervisor)
                _exit(2);
            close(signal_fd);
            if (renamed)
                prctl(PR_SET_NAME, original_name, 0L, 0L, 0L);
            if (sigaction(SIGCHLD, &old_chld, NULL) < 0 ||
                sigprocmask(SIG_SETMASK, &old_mask, NULL) < 0)
                _exit(2);
            return -1;
        }
        if (retrying)
            retries[n_retries++] = g_get_monotonic_time();
        if (can_rename && !renamed)
            renamed = prctl(PR_SET_NAME, "orbit-watch", 0L, 0L, 0L) == 0;

        int status;
        pid_t reaped;
        do {
            event = watch_event(signal_fd, fd, -1);
            if (event != WATCH_WAKE) {
                stop_child(child, signal_fd, event > 0 ? event : SIGTERM);
                result = watch_exit_status(event);
                goto restore_chld;
            }
            reaped = wait_child(child, &status, WNOHANG);
        } while (reaped == 0);
        if (reaped < 0)
            break;

        if (WIFSIGNALED(status)) {
            result = 128 + WTERMSIG(status);
            break;
        }
        if (!WIFEXITED(status))
            break;
        result = WEXITSTATUS(status);
        if (result != 1)
            break;

        /* Limit retry launches in a sliding window, not merely since the
         * initial launch. Exhaustion returns 1 instead of parking the app. */
        gint64 now = g_get_monotonic_time();
        guint kept = 0;
        for (guint i = 0; i < n_retries; i++) {
            if (now - retries[i] < 60 * G_TIME_SPAN_SECOND)
                retries[kept++] = retries[i];
        }
        n_retries = kept;
        if (n_retries == MAX_RETRIES)
            break;

        gint64 deadline = now + (FIRST_BACKOFF_MS << n_retries) * G_TIME_SPAN_MILLISECOND;
        int timeout_ms;
        while ((timeout_ms = ms_until(deadline)) > 0) {
            event = watch_event(signal_fd, fd, timeout_ms);
            if (event != WATCH_WAKE) {
                result = watch_exit_status(event);
                goto restore_chld;
            }
        }
    }

restore_chld:
    sigaction(SIGCHLD, &old_chld, NULL);
close_signal_fd:
    close(signal_fd);
restore_mask:
    sigprocmask(SIG_SETMASK, &old_mask, NULL);
    return result;
}

static void
set_errno_error(GError **error, int saved_errno, const char *operation)
{
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(saved_errno),
                "%s: %s", operation, g_strerror(saved_errno));
}

static void
set_supervisor_error(GError **error)
{
    g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_PIPE,
                        "Managed mode requires a stdout pipe with a live reader");
}

int
island_session_lock(const char *runtime_dir, const char *display_name,
                    gboolean managed, int supervisor_fd, GError **error)
{
    if (managed && !island_session_supervisor_alive(supervisor_fd)) {
        set_supervisor_error(error);
        return -1;
    }
    if (runtime_dir == NULL || !g_path_is_absolute(runtime_dir)) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                            "An absolute Wayland runtime directory is required");
        return -1;
    }

    if (display_name == NULL || *display_name == '\0')
        display_name = "wayland-0";
    g_autofree char *socket_path = g_path_is_absolute(display_name)
                                  ? g_strdup(display_name)
                                  : g_build_filename(runtime_dir, display_name, NULL);
    g_autofree char *key = g_compute_checksum_for_string(G_CHECKSUM_SHA256,
                                                        socket_path, -1);
    /* Share the lock with pre-Orbit installations during upgrades. */
    g_autofree char *name = g_strdup_printf("dynamic-island-%s.lock", key);
    g_autofree char *path = g_build_filename(runtime_dir, name, NULL);

    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) {
        set_errno_error(error, errno, "Cannot open the Orbit session lock");
        return -1;
    }

    struct stat info;
    if (fstat(fd, &info) < 0) {
        set_errno_error(error, errno, "Cannot inspect the Orbit session lock");
        goto fail;
    }
    if (!S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_nlink != 1) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_ACCES,
                            "The Orbit session lock must be an owned regular file with one link");
        goto fail;
    }

    const gint64 deadline = g_get_monotonic_time() + LOCK_WAIT_MS * G_TIME_SPAN_MILLISECOND;
    for (;;) {
        if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
            if (managed && !island_session_supervisor_alive(supervisor_fd)) {
                set_supervisor_error(error);
                goto fail;
            }
            return fd;
        }

        int saved_errno = errno;
        if (saved_errno != EWOULDBLOCK) {
            set_errno_error(error, saved_errno, "Cannot acquire the Orbit session lock");
            goto fail;
        }

        gint64 remaining = deadline - g_get_monotonic_time();
        if (!managed || remaining <= 0) {
            g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_AGAIN,
                                "Orbit is already running for this Wayland display");
            goto fail;
        }

        int wait_ms = (int) MIN(LOCK_RETRY_MS,
                                (remaining + G_TIME_SPAN_MILLISECOND - 1) /
                                G_TIME_SPAN_MILLISECOND);
        if (!supervisor_poll_alive(supervisor_fd, wait_ms)) {
            set_supervisor_error(error);
            goto fail;
        }
    }

fail:
    close(fd);
    return -1;
}
