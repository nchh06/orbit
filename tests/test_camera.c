#define _POSIX_C_SOURCE 200809L

#include "island_camera.h"

#include <errno.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

enum { WIDTH = 640, HEIGHT = 360, FRAME_BYTES = WIDTH * HEIGHT * 4 };

static char *directory;
static char *executable;
static char *launcher;

static void set_fixture(const char *name, const char *value)
{
    g_autofree char *path = g_build_filename(directory, name, NULL);
    g_autoptr(GError) error = NULL;
    g_assert_true(g_file_set_contents(path, value, -1, &error));
    g_assert_no_error(error);
}

static char *get_fixture(const char *name)
{
    g_autofree char *path = g_build_filename(directory, name, NULL);
    char *value = NULL;
    g_file_get_contents(path, &value, NULL, NULL);
    return value;
}

static void remove_fixture(const char *name)
{
    g_autofree char *path = g_build_filename(directory, name, NULL);
    g_assert_true(g_unlink(path) == 0 || errno == ENOENT);
}

static gboolean write_bytes(const guint8 *bytes, gsize size)
{
    while (size > 0) {
        ssize_t written = write(STDOUT_FILENO, bytes, size);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
            return FALSE;
        bytes += written;
        size -= (gsize)written;
    }
    return TRUE;
}

static void make_frame(guint8 *bytes, guint8 red, guint8 green, guint8 blue)
{
    for (gsize i = 0; i < FRAME_BYTES; i += 4) {
        bytes[i] = blue;
        bytes[i + 1] = green;
        bytes[i + 2] = red;
        bytes[i + 3] = 0xaa;
    }
}

static void wait_for_gate(const char *expected)
{
    for (;;) {
        g_autofree char *gate = get_fixture("gate");
        if (g_strcmp0(gate, expected) == 0)
            return;
        g_usleep(1000);
    }
}

static int fake_launcher(int argc, char **argv)
{
    static const char *const expected[] = {
        "-q", "v4l2src", "device=/dev/video0", "!", "videoconvert", "!",
        "videoscale", "!", "videorate", "!",
        "video/x-raw,format=BGRx,width=640,height=360,framerate=10/1,pixel-aspect-ratio=1/1",
        "!", "fdsink", "fd=1",
    };
    if (argc != (int)G_N_ELEMENTS(expected) + 1)
        return 2;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], expected[i - 1]) != 0)
            return 2;
    }

    g_autofree char *mode = get_fixture("mode");
    g_autofree char *pid = g_strdup_printf("%ld", (long)getpid());
    guint8 bytes[FRAME_BYTES];
    make_frame(bytes, 0x12, 0x34, 0x56);
    if (!write_bytes(bytes, 3))
        return 2;
    set_fixture("pid", pid);
    if (g_strcmp0(mode, "error") == 0)
        return 1;

    if (g_strcmp0(mode, "frames") == 0) {
        wait_for_gate("first");
        if (!write_bytes(bytes + 3, FRAME_BYTES - 3))
            return 2;
        wait_for_gate("second");
        make_frame(bytes, 0xa1, 0xb2, 0xc3);
        if (!write_bytes(bytes, FRAME_BYTES))
            return 2;
    }
    for (;;)
        pause();
}

static gint64 deadline(void)
{
    return g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
}

static void tick(gint64 until)
{
    g_assert_cmpint(g_get_monotonic_time(), <, until);
    g_main_context_iteration(NULL, FALSE);
    g_usleep(1000);
}

static void prepare(const char *mode)
{
    remove_fixture("pid");
    remove_fixture("gate");
    set_fixture("mode", mode);
}

static pid_t wait_for_pid(void)
{
    gint64 until = deadline();
    for (;;) {
        g_autofree char *text = get_fixture("pid");
        if (text) {
            gint64 pid = g_ascii_strtoll(text, NULL, 10);
            g_assert_cmpint(pid, >, 1);
            return (pid_t)pid;
        }
        tick(until);
    }
}

static void wait_for_reap(pid_t pid)
{
    gint64 until = deadline();
    while (kill(pid, 0) == 0)
        tick(until);
    g_assert_cmpint(errno, ==, ESRCH);
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static guint32 pixel(cairo_surface_t *surface, int x, int y)
{
    cairo_surface_flush(surface);
    const guint8 *data = cairo_image_surface_get_data(surface);
    int stride = cairo_image_surface_get_stride(surface);
    guint32 value;
    memcpy(&value, data + y * stride + x * 4, sizeof value);
    return value & 0x00ffffff;
}

static void wait_for_frame(IslandCamera *camera, guint32 color)
{
    gint64 until = deadline();
    for (;;) {
        g_assert_false(island_camera_failed(camera));
        cairo_surface_t *frame = island_camera_frame(camera);
        if (frame && pixel(frame, 0, 0) == color) {
            g_assert_cmpint(cairo_image_surface_get_width(frame), ==, WIDTH);
            g_assert_cmpint(cairo_image_surface_get_height(frame), ==, HEIGHT);
            g_assert_cmphex(pixel(frame, WIDTH - 1, HEIGHT - 1), ==, color);
            return;
        }
        tick(until);
    }
}

static void test_frames(void)
{
    prepare("frames");
    IslandCamera *camera = island_camera_new();
    pid_t pid = wait_for_pid();
    g_assert_null(island_camera_frame(camera));
    set_fixture("gate", "first");
    wait_for_frame(camera, 0x123456);
    set_fixture("gate", "second");
    wait_for_frame(camera, 0xa1b2c3);
    island_camera_free(camera);
    wait_for_reap(pid);
}

static void test_cancel(void)
{
    prepare("hold");
    IslandCamera *camera = island_camera_new();
    pid_t pid = wait_for_pid();
    g_assert_null(island_camera_frame(camera));
    g_assert_false(island_camera_failed(camera));
    island_camera_free(camera);
    wait_for_reap(pid);
}

static void test_error(void)
{
    prepare("error");
    IslandCamera *camera = island_camera_new();
    pid_t pid = wait_for_pid();
    gint64 until = deadline();
    while (!island_camera_failed(camera))
        tick(until);
    g_assert_null(island_camera_frame(camera));
    island_camera_free(camera);
    wait_for_reap(pid);
}

static void test_missing(void)
{
    g_assert_cmpint(g_unlink(launcher), ==, 0);
    IslandCamera *camera = island_camera_new();
    g_assert_true(island_camera_failed(camera));
    g_assert_null(island_camera_frame(camera));
    island_camera_free(camera);
    g_assert_cmpint(symlink(executable, launcher), ==, 0);
}

static void test_parent_death(void)
{
    prepare("hold");
    /* Adopt the orphaned fixture so the test can check its signal and reap it. */
    int was_subreaper;
    g_assert_cmpint(prctl(PR_GET_CHILD_SUBREAPER, &was_subreaper, 0UL, 0UL, 0UL), ==, 0);
    g_assert_cmpint(prctl(PR_SET_CHILD_SUBREAPER, 1UL, 0UL, 0UL, 0UL), ==, 0);
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) parent = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, &error,
                                                    executable, "--camera-parent", NULL);
    g_assert_no_error(error);
    pid_t child = wait_for_pid();
    g_subprocess_force_exit(parent);
    g_assert_true(g_subprocess_wait(parent, NULL, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_subprocess_get_term_sig(parent), ==, SIGKILL);
    int status;
    pid_t result;
    gint64 until = deadline();
    while ((result = waitpid(child, &status, WNOHANG)) == 0)
        tick(until);
    g_assert_cmpint(result, ==, child);
    g_assert_true(WIFSIGNALED(status));
    g_assert_cmpint(WTERMSIG(status), ==, SIGKILL);
    g_assert_cmpint(prctl(PR_SET_CHILD_SUBREAPER, (unsigned long)was_subreaper,
                         0UL, 0UL, 0UL), ==, 0);
}

static const guint32 snapshot_colors[2][2] = {
    { 0x123456, 0xdcba98 },
    { 0x0fa127, 0x446688 },
};

static cairo_surface_t *snapshot_frame(void)
{
    cairo_surface_t *frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 2, 2);
    g_assert_cmpint(cairo_surface_status(frame), ==, CAIRO_STATUS_SUCCESS);
    cairo_surface_flush(frame);
    guint8 *data = cairo_image_surface_get_data(frame);
    int stride = cairo_image_surface_get_stride(frame);
    for (int y = 0; y < 2; y++)
        memcpy(data + y * stride, snapshot_colors[y], sizeof snapshot_colors[y]);
    cairo_surface_mark_dirty(frame);
    return frame;
}

static void assert_snapshot(const char *dir, const char *name, gboolean mirror)
{
    g_assert_true(g_regex_match_simple("^Orbit-[0-9]{8}-[0-9]{6}-.+\\.png$", name, 0, 0));
    g_autofree char *path = g_build_filename(dir, name, NULL);
    GStatBuf st;
    g_assert_cmpint(g_stat(path, &st), ==, 0);
    g_assert_true(S_ISREG(st.st_mode));
    g_assert_cmpuint(st.st_mode & 0777, ==, 0600);
    cairo_surface_t *png = cairo_image_surface_create_from_png(path);
    g_assert_cmpint(cairo_surface_status(png), ==, CAIRO_STATUS_SUCCESS);
    g_assert_cmpint(cairo_image_surface_get_width(png), ==, 2);
    g_assert_cmpint(cairo_image_surface_get_height(png), ==, 2);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++)
            g_assert_cmphex(pixel(png, x, y), ==, snapshot_colors[y][mirror ? 1 - x : x]);
    cairo_surface_destroy(png);
}

static void test_save_png(void)
{
    g_autofree char *pictures = g_build_filename(directory, "pictures", NULL);
    g_autofree char *orbit = g_build_filename(pictures, "Orbit", NULL);
    cairo_surface_t *frame = snapshot_frame();
    g_assert_true(island_camera_save_png(frame, FALSE, orbit));

    GStatBuf st;
    g_assert_cmpint(g_stat(pictures, &st), ==, 0);
    g_assert_cmpuint(st.st_mode & 0777, ==, 0700);
    g_assert_cmpint(g_stat(orbit, &st), ==, 0);
    g_assert_cmpuint(st.st_mode & 0777, ==, 0700);
    g_autoptr(GDir) files = g_dir_open(orbit, 0, NULL);
    g_assert_nonnull(files);
    g_autofree char *first = g_strdup(g_dir_read_name(files));
    g_assert_nonnull(first);
    g_assert_null(g_dir_read_name(files));

    g_assert_true(island_camera_save_png(frame, TRUE, orbit));
    g_assert_cmphex(pixel(frame, 0, 0), ==, snapshot_colors[0][0]);
    cairo_surface_destroy(frame);

    g_clear_pointer(&files, g_dir_close);
    files = g_dir_open(orbit, 0, NULL);
    g_assert_nonnull(files);
    gboolean found_first = FALSE;
    g_autofree char *second = NULL;
    for (const char *name; (name = g_dir_read_name(files));) {
        if (g_str_equal(name, first)) {
            found_first = TRUE;
        } else {
            g_assert_null(second);
            second = g_strdup(name);
        }
    }
    g_assert_true(found_first);
    g_assert_nonnull(second);
    assert_snapshot(orbit, first, FALSE);
    assert_snapshot(orbit, second, TRUE);
    g_autofree char *first_path = g_build_filename(orbit, first, NULL);
    g_autofree char *second_path = g_build_filename(orbit, second, NULL);
    g_assert_cmpint(g_unlink(first_path), ==, 0);
    g_assert_cmpint(g_unlink(second_path), ==, 0);
    g_assert_cmpint(g_rmdir(orbit), ==, 0);
    g_assert_cmpint(g_rmdir(pictures), ==, 0);
}

static void test_save_png_failure(void)
{
    g_autofree char *target = g_build_filename(directory, "empty", NULL);
    g_autofree char *link = g_build_filename(directory, "link", NULL);
    g_autofree char *blocked = g_build_filename(directory, "blocked", NULL);
    g_autofree char *indirect = g_build_filename(link, "Orbit", NULL);
    g_assert_cmpint(g_mkdir(target, 0700), ==, 0);
    g_assert_cmpint(symlink(target, link), ==, 0);
    set_fixture("blocked", "original");

    cairo_surface_t *frame = snapshot_frame();
    g_assert_false(island_camera_save_png(frame, FALSE, "relative"));
    g_assert_false(island_camera_save_png(frame, FALSE, link));
    g_assert_false(island_camera_save_png(frame, FALSE, indirect));
    g_assert_false(island_camera_save_png(frame, FALSE, blocked));
    g_assert_false(island_camera_save_png(NULL, FALSE, target));
    g_autofree char *original = get_fixture("blocked");
    g_assert_cmpstr(original, ==, "original");

    /* Force a write error after Cairo has written the start of the PNG. */
    struct rlimit old_limit;
    struct sigaction old_action, ignore = { .sa_handler = SIG_IGN };
    g_assert_cmpint(sigemptyset(&ignore.sa_mask), ==, 0);
    g_assert_cmpint(sigaction(SIGXFSZ, &ignore, &old_action), ==, 0);
    g_assert_cmpint(getrlimit(RLIMIT_FSIZE, &old_limit), ==, 0);
    struct rlimit short_limit = old_limit;
    short_limit.rlim_cur = 16;
    g_assert_cmpint(setrlimit(RLIMIT_FSIZE, &short_limit), ==, 0);
    gboolean saved = island_camera_save_png(frame, TRUE, target);
    g_assert_cmpint(setrlimit(RLIMIT_FSIZE, &old_limit), ==, 0);
    g_assert_cmpint(sigaction(SIGXFSZ, &old_action, NULL), ==, 0);
    g_assert_false(saved);
    cairo_surface_destroy(frame);

    g_autoptr(GDir) files = g_dir_open(target, 0, NULL);
    g_assert_nonnull(files);
    g_assert_null(g_dir_read_name(files));
    remove_fixture("blocked");
    g_assert_cmpint(g_unlink(link), ==, 0);
    g_assert_cmpint(g_rmdir(target), ==, 0);
}

static void saved(gboolean ok, gpointer data)
{
    int *result = data;
    g_assert_cmpint(*result, ==, 0);
    *result = ok ? 1 : -1;
}

static void test_record(void)
{
    g_assert_cmpstr(g_getenv("PATH"), ==, directory);
    g_assert_null(island_camera_record(360, FALSE, FALSE, directory));
    g_assert_null(island_camera_record(720, FALSE, FALSE, "relative"));
    g_assert_null(island_camera_record(720, FALSE, FALSE, directory));
    g_autofree char *fake = g_build_filename(directory, "ffmpeg", NULL);
    /* Only pass the output arguments to FFmpeg, never a device input. */
    const char *script =
        "#!/bin/sh\nset -eu\n"
        "if [ \"$1\" = -nostdin ]; then\n"
        "  exec /usr/bin/ffmpeg -nostdin -loglevel error -re -f lavfi -i sine=frequency=500 "
        "-ac 1 -ar 48000 -flush_packets 1 -f s16le pipe:1\nfi\n"
        "while [ \"$1\" != -video_size ]; do shift; done\n"
        "size=$2; shift 4\n"
        "case \"$size\" in 640x480|1280x720|1920x1080) ;; *) exit 1;; esac\n"
        "[ \"$2\" = s16le ] && [ \"${10}\" = pipe:0 ] || exit 1\n"
        "shift 10\n"
        "[ \"$1\" = -map ] || exit 1\n"
        "for arg do case \"$arg\" in -i|/dev/*|pulse|v4l2) exit 1;; esac; done\n"
        "exec /usr/bin/ffmpeg -loglevel error -filter_threads 1 -re -f lavfi "
        "-i \"testsrc2=size=$size:rate=15\" -f s16le -ar 48000 -ac 1 -probesize 32 -i pipe:0 \"$@\"\n";
    g_assert_true(g_file_set_contents(fake, script, -1, NULL));
    g_assert_cmpint(g_chmod(fake, 0700), ==, 0);
    const int heights[] = {480, 720, 1080};
    for (int i = 0; i < 3; i++) {
        IslandCamera *camera = island_camera_record(heights[i], i == 1, i == 2, directory);
        g_assert_nonnull(camera);
        gint64 end = g_get_monotonic_time() + 6 * G_TIME_SPAN_SECOND;
        while (!island_camera_frame(camera) && g_get_monotonic_time() < end) {
            g_assert_false(island_camera_failed(camera));
            g_main_context_iteration(NULL, FALSE);
            g_usleep(1000);
        }
        g_assert_nonnull(island_camera_frame(camera));
        g_assert_cmpint(island_camera_mic_enabled(camera), ==, i == 1);
        if (i == 2) {
            g_assert_true(island_camera_set_mic(camera, TRUE));
            g_assert_true(island_camera_mic_enabled(camera));
            gint64 until = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
            while (g_get_monotonic_time() < until)
                g_main_context_iteration(NULL, TRUE);
            g_assert_true(island_camera_set_mic(camera, FALSE));
            g_assert_false(island_camera_mic_enabled(camera));
        }
        int result = 0;
        island_camera_finish(camera, saved, &result);
        while (!result && g_get_monotonic_time() < end)
            g_main_context_iteration(NULL, TRUE);
        g_assert_cmpint(result, ==, 1);
        g_autoptr(GDir) dir = g_dir_open(directory, 0, NULL);
        const char *file;
        int count = 0;
        while ((file = g_dir_read_name(dir))) {
            g_assert_false(g_str_has_suffix(file, ".part"));
            if (!g_str_has_suffix(file, ".mp4"))
                continue;
            count++;
            g_autofree char *path = g_build_filename(directory, file, NULL);
            GStatBuf st;
            g_assert_cmpint(g_stat(path, &st), ==, 0);
            g_assert_cmpint(st.st_mode & 0777, ==, 0600);
            char *args[] = {"/usr/bin/ffprobe", "-v", "error", "-show_entries",
                            "stream=codec_name,height", path, NULL};
            g_autofree char *info = NULL;
            int status;
            g_assert_true(g_spawn_sync(NULL, args, NULL, 0, NULL, NULL, &info, NULL, &status, NULL));
            g_assert_cmpint(status, ==, 0);
            g_autofree char *height = g_strdup_printf("height=%d", heights[i]);
            g_assert_nonnull(strstr(info, height));
            g_assert_nonnull(strstr(info, "codec_name=h264"));
            g_assert_nonnull(strstr(info, "codec_name=aac"));
            char *decode[] = {"/usr/bin/ffmpeg", "-nostdin", "-v", "info", "-i", path,
                              "-vn", "-af", "volumedetect", "-f", "null", "-", NULL};
            g_autofree char *levels = NULL;
            g_assert_true(g_spawn_sync(NULL, decode, NULL, 0, NULL, NULL, NULL, &levels, &status, NULL));
            g_assert_cmpint(status, ==, 0);
            const char *peak = strstr(levels, "max_volume: ");
            g_assert_nonnull(peak);
            double db = g_ascii_strtod(peak + strlen("max_volume: "), NULL);
            if (i == 0)
                g_assert_cmpfloat(db, <, -80);
            if (i == 2)
                g_assert_cmpfloat(db, >, -40);
            g_assert_cmpint(g_unlink(path), ==, 0);
        }
        g_assert_cmpint(count, ==, 1);
    }
    g_assert_cmpint(g_unlink(fake), ==, 0);
}

int main(int argc, char **argv)
{
    const char *fixture = g_getenv("ISLAND_CAMERA_TEST_FIXTURE");
    g_autofree char *basename = g_path_get_basename(argv[0]);
    if (fixture && strcmp(basename, "gst-launch-1.0") == 0) {
        directory = (char *)fixture;
        return fake_launcher(argc, argv);
    }
    if (argc == 2 && strcmp(argv[1], "--camera-parent") == 0) {
        /* Never run this helper with the system PATH. */
        if (!fixture || g_strcmp0(g_getenv("PATH"), fixture) != 0)
            return 2;
        IslandCamera *camera = island_camera_new();
        if (island_camera_failed(camera)) {
            island_camera_free(camera);
            return 2;
        }
        for (;;)
            pause();
    }

    g_test_init(&argc, &argv, NULL);
    g_autoptr(GError) error = NULL;
    executable = g_file_read_link("/proc/self/exe", &error);
    g_assert_no_error(error);
    directory = g_dir_make_tmp("island-camera-XXXXXX", &error);
    g_assert_no_error(error);
    launcher = g_build_filename(directory, "gst-launch-1.0", NULL);
    g_assert_cmpint(symlink(executable, launcher), ==, 0);
    g_assert_true(g_setenv("PATH", directory, TRUE));
    g_assert_true(g_setenv("ISLAND_CAMERA_TEST_FIXTURE", directory, TRUE));

    g_test_add_func("/camera/frames", test_frames);
    g_test_add_func("/camera/cancel", test_cancel);
    g_test_add_func("/camera/error", test_error);
    g_test_add_func("/camera/missing", test_missing);
    g_test_add_func("/camera/parent-death", test_parent_death);
    g_test_add_func("/camera/save-png", test_save_png);
    g_test_add_func("/camera/save-png-failure", test_save_png_failure);
    g_test_add_func("/camera/record", test_record);
    int result = g_test_run();

    remove_fixture("mode");
    remove_fixture("pid");
    remove_fixture("gate");
    g_assert_cmpint(g_unlink(launcher), ==, 0);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
    g_free(launcher);
    g_free(directory);
    g_free(executable);
    return result;
}
