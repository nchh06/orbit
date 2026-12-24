#define _GNU_SOURCE

#include "island_session.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
    char *runtime_dir;
} Fixture;

static void
setup(Fixture *fixture, gconstpointer unused)
{
    (void) unused;
    g_autoptr(GError) error = NULL;
    fixture->runtime_dir = g_dir_make_tmp("dynamic-island-session-XXXXXX", &error);
    g_assert_no_error(error);
    g_assert_nonnull(fixture->runtime_dir);
}

static void
teardown(Fixture *fixture, gconstpointer unused)
{
    (void) unused;
    g_autoptr(GError) error = NULL;
    g_autoptr(GDir) dir = g_dir_open(fixture->runtime_dir, 0, &error);
    g_assert_no_error(error);
    g_assert_nonnull(dir);

    const char *name;
    while ((name = g_dir_read_name(dir)) != NULL) {
        g_autofree char *path = g_build_filename(fixture->runtime_dir, name, NULL);
        g_assert_cmpint(g_unlink(path), ==, 0);
    }
    g_assert_cmpint(g_rmdir(fixture->runtime_dir), ==, 0);
    g_free(fixture->runtime_dir);
}

static char *
only_lock_path(Fixture *fixture)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GDir) dir = g_dir_open(fixture->runtime_dir, 0, &error);
    g_assert_no_error(error);
    g_assert_nonnull(dir);
    const char *name = g_dir_read_name(dir);
    g_assert_nonnull(name);
    char *path = g_build_filename(fixture->runtime_dir, name, NULL);
    g_assert_null(g_dir_read_name(dir));
    return path;
}

static void
test_exclusive_lock(Fixture *fixture, gconstpointer unused)
{
    (void) unused;
    g_autoptr(GError) error = NULL;
    int fd = island_session_lock(fixture->runtime_dir, NULL, FALSE, -1, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(fcntl(fd, F_GETFD), ==, FD_CLOEXEC);

    g_autofree char *path = only_lock_path(fixture);
    int other = open(path, O_RDWR | O_CLOEXEC);
    g_assert_cmpint(other, >=, 0);
    g_assert_cmpint(flock(other, LOCK_EX | LOCK_NB), ==, -1);
    g_assert_cmpint(errno, ==, EWOULDBLOCK);

    g_autofree char *absolute = g_build_filename(fixture->runtime_dir, "wayland-0", NULL);
    g_assert_cmpint(island_session_lock(fixture->runtime_dir, absolute, FALSE, -1, &error), ==, -1);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_AGAIN);
    g_clear_error(&error);

    int distinct = island_session_lock(fixture->runtime_dir, "wayland-1", FALSE, -1, &error);
    g_assert_no_error(error);
    g_assert_cmpint(distinct, >=, 0);
    g_assert_cmpint(close(distinct), ==, 0);

    g_assert_cmpint(close(fd), ==, 0);
    g_assert_cmpint(flock(other, LOCK_EX | LOCK_NB), ==, 0);
    g_assert_cmpint(close(other), ==, 0);
}

static void
test_unsafe_lock_file(Fixture *fixture, gconstpointer unused)
{
    (void) unused;
    g_autoptr(GError) error = NULL;
    int fd = island_session_lock(fixture->runtime_dir, "wayland-0", FALSE, -1, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(close(fd), ==, 0);

    g_autofree char *path = only_lock_path(fixture);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(symlink("missing-target", path), ==, 0);
    g_assert_cmpint(island_session_lock(fixture->runtime_dir, "wayland-0", FALSE, -1, &error), ==, -1);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_LOOP);
    g_clear_error(&error);

    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(mkfifo(path, 0600), ==, 0);
    g_assert_cmpint(island_session_lock(fixture->runtime_dir, "wayland-0", FALSE, -1, &error), ==, -1);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES);
}

static void
test_supervisor_reader(void)
{
    int pipe_fds[2];
    g_assert_cmpint(pipe2(pipe_fds, O_CLOEXEC), ==, 0);
    g_assert_false(island_session_supervisor_alive(-1));
    g_assert_false(island_session_supervisor_alive(pipe_fds[0]));
    g_assert_true(island_session_supervisor_alive(pipe_fds[1]));

    int reader = dup(pipe_fds[0]);
    g_assert_cmpint(reader, >=, 0);
    g_assert_cmpint(close(pipe_fds[0]), ==, 0);
    g_assert_true(island_session_supervisor_alive(pipe_fds[1]));
    g_assert_cmpint(close(reader), ==, 0);
    g_assert_false(island_session_supervisor_alive(pipe_fds[1]));
    g_assert_cmpint(close(pipe_fds[1]), ==, 0);
    g_assert_false(island_session_supervisor_alive(pipe_fds[1]));
}

static void
test_managed_startup(Fixture *fixture, gconstpointer unused)
{
    (void) unused;
    g_autoptr(GError) error = NULL;
    int pipe_fds[2];
    g_assert_cmpint(pipe2(pipe_fds, O_CLOEXEC), ==, 0);

    g_assert_cmpint(island_session_lock(fixture->runtime_dir, NULL, TRUE, pipe_fds[0], &error), ==, -1);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_PIPE);
    g_clear_error(&error);

    int fd = island_session_lock(fixture->runtime_dir, NULL, TRUE, pipe_fds[1], &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);

    g_assert_cmpint(island_session_lock(fixture->runtime_dir, "wayland-1", TRUE, fd, &error), ==, -1);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_PIPE);
    g_clear_error(&error);

    g_assert_cmpint(close(pipe_fds[0]), ==, 0);
    g_assert_cmpint(island_session_lock(fixture->runtime_dir, NULL, TRUE, pipe_fds[1], &error), ==, -1);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_PIPE);
    g_assert_cmpint(close(pipe_fds[1]), ==, 0);
    g_assert_cmpint(close(fd), ==, 0);
}

static void
test_managed_timeout(Fixture *fixture, gconstpointer unused)
{
    (void) unused;
    g_autoptr(GError) error = NULL;
    int pipe_fds[2];
    g_assert_cmpint(pipe2(pipe_fds, O_CLOEXEC), ==, 0);
    int lock = island_session_lock(fixture->runtime_dir, NULL, FALSE, -1, &error);
    g_assert_no_error(error);
    g_assert_cmpint(lock, >=, 0);

    gint64 start = g_get_monotonic_time();
    g_assert_cmpint(island_session_lock(fixture->runtime_dir, NULL, TRUE, pipe_fds[1], &error), ==, -1);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_AGAIN);
    g_assert_cmpint(g_get_monotonic_time() - start, >=, 2 * G_TIME_SPAN_SECOND);
    g_assert_cmpint(close(lock), ==, 0);
    g_assert_cmpint(close(pipe_fds[0]), ==, 0);
    g_assert_cmpint(close(pipe_fds[1]), ==, 0);
}

enum { CHILD_HOLD = -1, CHILD_KILLED = -2, CHILD_IGNORE_TERM = -3 };

typedef struct {
    pid_t supervisor;
    int reader;
    int reports;
} WatchRun;

static volatile sig_atomic_t child_reports;

static void
report_stop_signal(int signum)
{
    unsigned char signal_byte = (unsigned char) signum;
    if (write(child_reports, &signal_byte, 1) != 1)
        _exit(3);
    _exit(1); /* The watcher must suppress retries even when shutdown exits 1. */
}

static WatchRun
spawn_watcher(int child_status)
{
    int output[2], reports[2];
    g_assert_cmpint(pipe2(output, O_CLOEXEC), ==, 0);
    g_assert_cmpint(pipe2(reports, O_CLOEXEC), ==, 0);
    pid_t supervisor = fork();
    g_assert_cmpint(supervisor, >=, 0);
    if (supervisor == 0) {
        close(output[0]);
        close(reports[0]);
        int result = island_session_supervise(output[1]);
        if (result != -1)
            _exit(result);

        if (child_status == CHILD_HOLD) {
            child_reports = reports[1];
            struct sigaction action = { .sa_handler = report_stop_signal };
            sigemptyset(&action.sa_mask);
            if (sigaction(SIGTERM, &action, NULL) < 0 ||
                sigaction(SIGINT, &action, NULL) < 0)
                _exit(3);
        } else if (child_status == CHILD_IGNORE_TERM && signal(SIGTERM, SIG_IGN) == SIG_ERR) {
            _exit(3);
        }
        pid_t child = getpid();
        if (write(reports[1], &child, sizeof(child)) != sizeof(child))
            _exit(3);
        if (child_status == CHILD_KILLED)
            raise(SIGKILL);
        if (child_status == CHILD_HOLD || child_status == CHILD_IGNORE_TERM)
            for (;;)
                pause();
        _exit(child_status);
    }
    close(output[1]);
    close(reports[1]);
    return (WatchRun) { .supervisor = supervisor, .reader = output[0], .reports = reports[0] };
}

static ssize_t
read_report(WatchRun run, void *buffer, size_t size)
{
    struct pollfd report = { .fd = run.reports, .events = POLLIN };
    g_assert_cmpint(poll(&report, 1, 5000), ==, 1);
    return read(run.reports, buffer, size);
}

static int
reap(pid_t pid)
{
    int status;
    g_assert_cmpint(waitpid(pid, &status, 0), ==, pid);
    return status;
}

static void
expect_watch_exit(WatchRun run, int expected)
{
    unsigned char extra;
    g_assert_cmpint(read_report(run, &extra, 1), ==, 0);
    int status = reap(run.supervisor);
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, expected);
    close(run.reports);
    if (run.reader >= 0)
        close(run.reader);
}

static void
test_watch_retries(void)
{
    gint64 start = g_get_monotonic_time();
    WatchRun run = spawn_watcher(1);
    for (int i = 0; i < 4; i++) {
        pid_t child;
        g_assert_cmpint(read_report(run, &child, sizeof(child)), ==, sizeof(child));
    }
    expect_watch_exit(run, 1);
    g_assert_cmpint(g_get_monotonic_time() - start, >=, 1750 * G_TIME_SPAN_MILLISECOND);
}

static void
test_watch_terminal_status(gconstpointer data)
{
    int requested = GPOINTER_TO_INT(data);
    WatchRun run = spawn_watcher(requested);
    pid_t child;
    g_assert_cmpint(read_report(run, &child, sizeof(child)), ==, sizeof(child));
    expect_watch_exit(run, requested == CHILD_KILLED ? 128 + SIGKILL : requested);
}

static void
test_watch_stop(gconstpointer data)
{
    int signum = GPOINTER_TO_INT(data);
    WatchRun run = spawn_watcher(CHILD_HOLD);
    pid_t child;
    g_assert_cmpint(read_report(run, &child, sizeof(child)), ==, sizeof(child));
    if (signum == 0) {
        g_assert_cmpint(close(run.reader), ==, 0);
        run.reader = -1;
    } else {
        g_assert_cmpint(kill(run.supervisor, signum), ==, 0);
    }
    unsigned char forwarded;
    g_assert_cmpint(read_report(run, &forwarded, 1), ==, 1);
    g_assert_cmpint(forwarded, ==, signum == 0 ? SIGTERM : signum);
    expect_watch_exit(run, signum == 0 ? 0 : 128 + signum);
}

static void
test_watch_stop_escalation(void)
{
    WatchRun run = spawn_watcher(CHILD_IGNORE_TERM);
    pid_t child;
    g_assert_cmpint(read_report(run, &child, sizeof(child)), ==, sizeof(child));
    gint64 start = g_get_monotonic_time();
    g_assert_cmpint(kill(run.supervisor, SIGTERM), ==, 0);
    expect_watch_exit(run, 128 + SIGTERM);
    g_assert_cmpint(g_get_monotonic_time() - start, >=, G_TIME_SPAN_SECOND);
}

static void
test_watch_parent_death(void)
{
    /* Adopt the UI only for this test, so the killed grandchild is reaped. */
    int old_subreaper;
    g_assert_cmpint(prctl(PR_GET_CHILD_SUBREAPER, &old_subreaper, 0L, 0L, 0L), ==, 0);
    g_assert_cmpint(prctl(PR_SET_CHILD_SUBREAPER, 1L, 0L, 0L, 0L), ==, 0);
    WatchRun run = spawn_watcher(CHILD_HOLD);
    pid_t child;
    g_assert_cmpint(read_report(run, &child, sizeof(child)), ==, sizeof(child));
    g_assert_cmpint(kill(run.supervisor, SIGKILL), ==, 0);
    unsigned char extra;
    g_assert_cmpint(read_report(run, &extra, 1), ==, 0);
    int status = reap(run.supervisor);
    g_assert_true(WIFSIGNALED(status));
    g_assert_cmpint(WTERMSIG(status), ==, SIGKILL);
    status = reap(child);
    g_assert_true(WIFSIGNALED(status));
    g_assert_cmpint(WTERMSIG(status), ==, SIGKILL);
    close(run.reports);
    close(run.reader);
    g_assert_cmpint(prctl(PR_SET_CHILD_SUBREAPER, (long) old_subreaper, 0L, 0L, 0L), ==, 0);
}

int
main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add("/session/exclusive-lock", Fixture, NULL, setup, test_exclusive_lock, teardown);
    g_test_add("/session/unsafe-lock-file", Fixture, NULL, setup, test_unsafe_lock_file, teardown);
    g_test_add_func("/session/supervisor-reader", test_supervisor_reader);
    g_test_add("/session/managed-startup", Fixture, NULL, setup, test_managed_startup, teardown);
    g_test_add("/session/managed-timeout", Fixture, NULL, setup, test_managed_timeout, teardown);
    g_test_add_func("/session/watch/retries", test_watch_retries);
    g_test_add_data_func("/session/watch/exit-0", GINT_TO_POINTER(0), test_watch_terminal_status);
    g_test_add_data_func("/session/watch/exit-2", GINT_TO_POINTER(2), test_watch_terminal_status);
    g_test_add_data_func("/session/watch/signaled-child", GINT_TO_POINTER(CHILD_KILLED),
                         test_watch_terminal_status);
    g_test_add_data_func("/session/watch/pipe-closed", GINT_TO_POINTER(0), test_watch_stop);
    g_test_add_data_func("/session/watch/sigterm", GINT_TO_POINTER(SIGTERM), test_watch_stop);
    g_test_add_data_func("/session/watch/sigint", GINT_TO_POINTER(SIGINT), test_watch_stop);
    g_test_add_func("/session/watch/stop-escalation", test_watch_stop_escalation);
    g_test_add_func("/session/watch/parent-death", test_watch_parent_death);
    return g_test_run();
}
