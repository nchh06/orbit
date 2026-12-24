#define _POSIX_C_SOURCE 200809L

#include "island_camera.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    WIDTH = 640,
    HEIGHT = 360,
    BYTES_PER_PIXEL = 4,
    FRAME_BYTES = WIDTH * HEIGHT * BYTES_PER_PIXEL,
    PCM_BYTES = 48000 * 2 / 50, /* 20 ms, mono S16LE */
};

struct IslandCamera {
    GSubprocess *process;
    GCancellable *cancel;
    cairo_surface_t *frame;
    gboolean ready;
    gboolean failed;
    gboolean closing;
    gboolean reading;
    gboolean recording;
    gboolean finishing;
    gboolean reaped;
    gboolean saved;
    int dirfd;
    int output;
    GSubprocess *mic;
    int mic_fd, audio_fd;
    guint audio_timer;
    gint64 audio_start, audio_blocks;
    guint8 pcm[PCM_BYTES];
    gsize filled, pending;
    char *temporary;
    char *name;
    GSource *stop_timeout;
    void (*done)(gboolean ok, gpointer data);
    gpointer done_data;
    guint8 raw[FRAME_BYTES];
};

static int open_capture_directory(const char *directory);
static void finish_recording(IslandCamera *camera, gboolean abort);

static void child_setup(gpointer data)
{
    const pid_t parent = *(const pid_t *)data;

    /* Check again after arming the signal in case the parent died first. */
    if (prctl(PR_SET_PDEATHSIG, (unsigned long)SIGKILL, 0UL, 0UL, 0UL) == -1 ||
        getppid() != parent)
        _exit(127);
}

static void stop_process(IslandCamera *camera)
{
    if (camera->process) {
        g_subprocess_force_exit(camera->process);
        /* GSubprocess reaps the child in the background even without wait(). */
        g_clear_object(&camera->process);
    }
}

static void stop_mic(IslandCamera *camera)
{
    if (camera->mic) {
        g_subprocess_force_exit(camera->mic);
        g_clear_object(&camera->mic);
        close(camera->mic_fd);
    }
    camera->filled = 0;
}

static void stop_audio(IslandCamera *camera)
{
    stop_mic(camera);
    g_clear_handle_id(&camera->audio_timer, g_source_remove);
    if (camera->audio_fd >= 0) {
        close(camera->audio_fd);
        camera->audio_fd = -1;
    }
}

static void destroy_camera(IslandCamera *camera)
{
    if (camera->recording) {
        stop_audio(camera);
        if (camera->temporary)
            unlinkat(camera->dirfd, camera->temporary, 0);
        if (camera->dirfd >= 0)
            close(camera->dirfd);
        if (camera->output >= 0)
            close(camera->output);
        g_free(camera->temporary);
        g_free(camera->name);
    }
    g_clear_pointer(&camera->frame, cairo_surface_destroy);
    g_clear_object(&camera->cancel);
    g_free(camera);
}

static void complete_recording(IslandCamera *camera)
{
    if (!camera->reaped || camera->reading)
        return;
    void (*done)(gboolean, gpointer) = camera->done;
    gpointer data = camera->done_data;
    gboolean saved = camera->saved;
    destroy_camera(camera);
    if (done)
        done(saved, data);
}

static void publish_frame(IslandCamera *camera)
{
    cairo_surface_flush(camera->frame);
    guint8 *data = cairo_image_surface_get_data(camera->frame);
    int stride = cairo_image_surface_get_stride(camera->frame);

    for (int y = 0; y < HEIGHT; y++) {
        guint32 *dst = (guint32 *)(data + y * stride);
        const guint8 *src = camera->raw + y * WIDTH * BYTES_PER_PIXEL;
        for (int x = 0; x < WIDTH; x++, src += BYTES_PER_PIXEL) {
            /* Cairo RGB24 stores 0x00RRGGBB in native byte order. */
            dst[x] = ((guint32)src[2] << 16) | ((guint32)src[1] << 8) | src[0];
        }
    }
    cairo_surface_mark_dirty(camera->frame);
    camera->ready = TRUE;
}

static void queue_frame(IslandCamera *camera, GInputStream *stream);

static void read_frame(GObject *source, GAsyncResult *result, gpointer data)
{
    IslandCamera *camera = data;
    GInputStream *stream = G_INPUT_STREAM(source);
    gsize size;
    gboolean ok = g_input_stream_read_all_finish(stream, result, &size, NULL);
    camera->reading = FALSE;

    if (camera->reaped) {
        complete_recording(camera);
        return;
    }
    if (camera->closing) {
        destroy_camera(camera);
        return;
    }
    if (!ok || size != FRAME_BYTES) {
        if (!camera->finishing) {
            camera->failed = TRUE;
            camera->ready = FALSE;
            g_clear_pointer(&camera->frame, cairo_surface_destroy);
        }
        if (!camera->recording)
            stop_process(camera);
        return;
    }

    if (!camera->finishing)
        publish_frame(camera);
    queue_frame(camera, stream);
}

static void queue_frame(IslandCamera *camera, GInputStream *stream)
{
    camera->reading = TRUE;
    g_input_stream_read_all_async(stream, camera->raw, FRAME_BYTES, G_PRIORITY_DEFAULT,
                                  camera->cancel, read_frame, camera);
}

static void start_preview_pipe(IslandCamera *camera)
{
    camera->cancel = g_cancellable_new();
    queue_frame(camera, g_subprocess_get_stdout_pipe(camera->process));
}

IslandCamera *island_camera_new(void)
{
    static const char *const argv[] = {
        "gst-launch-1.0", "-q", "v4l2src", "device=/dev/video0", "!",
        "videoconvert", "!", "videoscale", "!", "videorate", "!",
        "video/x-raw,format=BGRx,width=640,height=360,framerate=10/1,pixel-aspect-ratio=1/1",
        "!", "fdsink", "fd=1", NULL,
    };
    IslandCamera *camera = g_new0(IslandCamera, 1);
    camera->frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, WIDTH, HEIGHT);
    if (cairo_surface_status(camera->frame) == CAIRO_STATUS_SUCCESS) {
        pid_t parent = getpid();
        g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(
            G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
        g_subprocess_launcher_set_child_setup(launcher, child_setup, &parent, NULL);
        camera->process = g_subprocess_launcher_spawnv(launcher, argv, NULL);
    }
    if (!camera->process) {
        camera->failed = TRUE;
        g_clear_pointer(&camera->frame, cairo_surface_destroy);
        return camera;
    }

    start_preview_pipe(camera);
    return camera;
}

void island_camera_free(IslandCamera *camera)
{
    if (!camera)
        return;

    if (camera->recording) {
        finish_recording(camera, TRUE);
        return;
    }
    g_clear_pointer(&camera->frame, cairo_surface_destroy);
    if (camera->process) {
        /* A single outstanding read owns the buffer until its callback runs. */
        camera->closing = TRUE;
        g_cancellable_cancel(camera->cancel);
        stop_process(camera);
    } else {
        destroy_camera(camera);
    }
}

cairo_surface_t *island_camera_frame(IslandCamera *camera)
{
    return camera && camera->ready ? camera->frame : NULL;
}

gboolean island_camera_failed(IslandCamera *camera)
{
    return camera && camera->failed;
}

static int open_capture_directory(const char *directory)
{
    if (!directory || !g_path_is_absolute(directory))
        return -1;
    g_auto(GStrv) parts = g_strsplit(directory, "/", -1);
    for (gsize i = 0; parts[i]; i++)
        if (g_str_equal(parts[i], ".."))
            return -1;

    /* Pin each directory while walking the path; never follow symlinks. */
    const int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    int fd = open("/", flags);
    if (fd < 0)
        return -1;
    for (gsize i = 0; parts[i]; i++) {
        if (!parts[i][0] || g_str_equal(parts[i], "."))
            continue;
        int next = openat(fd, parts[i], flags);
        if (next < 0 && errno == ENOENT &&
            (mkdirat(fd, parts[i], 0700) == 0 || errno == EEXIST))
            next = openat(fd, parts[i], flags);
        close(fd);
        if (next < 0)
            return -1;
        fd = next;
    }
    return fd;
}

gboolean island_camera_mic_enabled(const IslandCamera *camera)
{
    return camera && camera->mic != NULL;
}

gboolean island_camera_set_mic(IslandCamera *camera, gboolean enabled)
{
    if (!camera || !camera->recording || camera->finishing || camera->failed)
        return FALSE;
    if (!enabled) {
        stop_mic(camera);
        return TRUE;
    }
    if (camera->mic)
        return TRUE;
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) < 0)
        return FALSE;
    g_autoptr(GSubprocessLauncher) launcher =
        g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    g_subprocess_launcher_take_stdout_fd(launcher, pair[1]);
    pid_t parent = getpid();
    g_subprocess_launcher_set_child_setup(launcher, child_setup, &parent, NULL);
    camera->mic = g_subprocess_launcher_spawn(launcher, NULL, "ffmpeg", "-nostdin",
        "-loglevel", "error", "-f", "pulse", "-i", "default", "-ac", "1",
        "-ar", "48000", "-flush_packets", "1", "-f", "s16le", "pipe:1", NULL);
    if (!camera->mic) {
        close(pair[0]);
        return FALSE;
    }
    camera->mic_fd = pair[0];
    return TRUE;
}

/* MP4 needs its tracks at startup. Feed silence on the same clock while
 * muted, with no capture process or open microphone. Never block GTK. */
static gboolean pump_audio(gpointer data)
{
    IslandCamera *c = data;
    gint64 due = (g_get_monotonic_time() - c->audio_start) / 20000;
    for (int i = 0; i < 8 && c->audio_blocks < due; i++) {
        if (!c->pending) {
            while (c->mic && c->filled < PCM_BYTES) {
                ssize_t n = recv(c->mic_fd, c->pcm + c->filled, PCM_BYTES - c->filled, MSG_DONTWAIT);
                if (n > 0)
                    c->filled += n;
                else {
                    if (!n || (errno != EAGAIN && errno != EINTR))
                        stop_mic(c);
                    break;
                }
            }
            c->pending = PCM_BYTES;
        }
        static const guint8 silence[PCM_BYTES];
        const guint8 *block = c->filled == PCM_BYTES ? c->pcm : silence;
        ssize_t n = send(c->audio_fd, block + PCM_BYTES - c->pending, c->pending,
                         MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n < 0 && (errno == EAGAIN || errno == EINTR))
            break;
        if (n <= 0) {
            c->audio_timer = 0;
            stop_mic(c);
            return G_SOURCE_REMOVE;
        }
        c->pending -= n;
        if (!c->pending) {
            if (c->filled == PCM_BYTES)
                c->filled = 0;
            c->audio_blocks++;
        }
    }
    return G_SOURCE_CONTINUE;
}

IslandCamera *island_camera_record(int height, gboolean mic, gboolean mirror,
                                   const char *directory)
{
    const char *size;
    switch (height) {
    case 480: size = "640x480"; break;
    case 720: size = "1280x720"; break;
    case 1080: size = "1920x1080"; break;
    default: return NULL;
    }

    IslandCamera *camera = g_new0(IslandCamera, 1);
    camera->recording = TRUE;
    camera->output = camera->audio_fd = -1;
    camera->dirfd = open_capture_directory(directory);
    camera->frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, WIDTH, HEIGHT);
    g_autoptr(GSubprocessLauncher) launcher = NULL;
    g_autoptr(GDateTime) now = NULL;
    g_autofree char *stamp = NULL;
    if (camera->dirfd < 0 || cairo_surface_status(camera->frame) != CAIRO_STATUS_SUCCESS)
        goto failed;

    now = g_date_time_new_now_local();
    stamp = now ? g_date_time_format(now, "%Y%m%d-%H%M%S") : NULL;
    if (!stamp)
        goto failed;
    for (int attempt = 0; attempt < 8; attempt++) {
        g_autofree char *suffix = g_uuid_string_random();
        g_autofree char *name = g_strdup_printf("Orbit-%s-%s.mp4", stamp, suffix);
        g_autofree char *temporary = g_strdup_printf(".%s.part", name);
        camera->output = openat(camera->dirfd, temporary,
                                O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (camera->output < 0 && errno == EEXIST)
            continue;
        if (camera->output < 0)
            goto failed;
        camera->name = g_steal_pointer(&name);
        camera->temporary = g_steal_pointer(&temporary);
        break;
    }
    if (camera->output < 0 || fchmod(camera->output, 0600) < 0)
        goto failed;

    launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                         G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    int child_output = fcntl(camera->output, F_DUPFD_CLOEXEC, 4);
    if (child_output < 0)
        goto failed;
    g_subprocess_launcher_take_fd(launcher, child_output, 3);

    int audio[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, audio) < 0)
        goto failed;
    camera->audio_fd = audio[0];
    g_subprocess_launcher_take_stdin_fd(launcher, audio[1]);

    const char *argv[80];
    gsize n = 0;
#define ADD(...) do { \
        const char *const args[] = { __VA_ARGS__ }; \
        G_STATIC_ASSERT(G_N_ELEMENTS(args) < G_N_ELEMENTS(argv)); \
        g_assert(n + G_N_ELEMENTS(args) <= G_N_ELEMENTS(argv)); \
        for (gsize i = 0; i < G_N_ELEMENTS(args); i++) \
            argv[n++] = args[i]; \
    } while (0)
    ADD("ffmpeg", "-hide_banner", "-loglevel", "error", "-xerror",
        "-abort_on", "empty_output_stream", "-filter_threads", "1",
        "-f", "v4l2", "-video_size", size, "-i", "/dev/video0");
    ADD("-f", "s16le", "-ar", "48000", "-ac", "1", "-probesize", "32", "-i", "pipe:0");
    ADD("-map", "0:v:0", "-vf",
        "fps=10,scale=640:360:force_original_aspect_ratio=decrease,"
        "pad=640:360:(ow-iw)/2:(oh-ih)/2,setsar=1",
        "-an", "-c:v", "rawvideo", "-pix_fmt", "bgr0", "-threads:v", "1",
        "-f", "rawvideo", "pipe:1",
        "-map", "0:v:0");
    if (mirror)
        ADD("-vf", "hflip");
    ADD("-map", "1:a:0", "-c:a", "aac", "-shortest");
    ADD("-c:v", "libx264", "-preset", "ultrafast", "-tune", "zerolatency",
        "-threads:v", "4", "-pix_fmt", "yuv420p",
        "-movflags", "+frag_keyframe+empty_moov+default_base_moof",
        "-f", "mp4", "pipe:3", NULL);
#undef ADD

    pid_t parent = getpid();
    g_subprocess_launcher_set_child_setup(launcher, child_setup, &parent, NULL);
    camera->process = g_subprocess_launcher_spawnv(launcher, argv, NULL);
    if (!camera->process)
        goto failed;
    camera->audio_start = g_get_monotonic_time();
    camera->audio_timer = g_timeout_add(10, pump_audio, camera);
    if (mic)
        island_camera_set_mic(camera, TRUE);
    start_preview_pipe(camera);
    return camera;

failed:
    destroy_camera(camera);
    return NULL;
}

static gboolean force_recording_exit(gpointer data)
{
    IslandCamera *camera = data;
    camera->failed = TRUE;
    g_subprocess_force_exit(camera->process);
    return G_SOURCE_REMOVE;
}

static gboolean publish_recording(IslandCamera *camera)
{
    struct stat st;
    if (fstat(camera->output, &st) < 0 || st.st_size <= 0)
        return FALSE;
    /* Link the pinned file, not whatever might now be at its temporary name.
     * linkat never replaces an existing destination. */
    g_autofree char *source = g_strdup_printf("/proc/self/fd/%d", camera->output);
    return linkat(AT_FDCWD, source, camera->dirfd, camera->name, AT_SYMLINK_FOLLOW) == 0;
}

static void recording_exited(GObject *source, GAsyncResult *result, gpointer data)
{
    IslandCamera *camera = data;
    gboolean ok = g_subprocess_wait_check_finish(G_SUBPROCESS(source), result, NULL);
    /* FFmpeg returns 255 after flushing on an intentional SIGINT. Never
     * accept a killed process or a recording that didn't start. */
    if (!ok && camera->ready && g_subprocess_get_if_exited(camera->process) &&
        g_subprocess_get_exit_status(camera->process) == 255)
        ok = TRUE;
    if (camera->stop_timeout) {
        g_source_destroy(camera->stop_timeout);
        g_clear_pointer(&camera->stop_timeout, g_source_unref);
    }
    camera->saved = ok && !camera->failed && publish_recording(camera);
    camera->reaped = TRUE;
    g_clear_object(&camera->process);
    if (camera->reading)
        g_cancellable_cancel(camera->cancel);
    complete_recording(camera);
}

static void finish_recording(IslandCamera *camera, gboolean abort)
{
    camera->finishing = TRUE;
    stop_mic(camera);
    if (abort) {
        camera->failed = TRUE;
        g_subprocess_force_exit(camera->process);
    } else {
        camera->stop_timeout = g_timeout_source_new(3000);
        g_source_set_callback(camera->stop_timeout, force_recording_exit, camera, NULL);
        g_source_attach(camera->stop_timeout, g_main_context_get_thread_default());
        g_subprocess_send_signal(camera->process, SIGINT);
    }
    stop_audio(camera);
    /* Don't cancel the preview read until the child exits: FFmpeg may still
     * need to write a final raw frame before it can close the MP4. */
    g_subprocess_wait_check_async(camera->process, NULL, recording_exited, camera);
}

void island_camera_finish(IslandCamera *camera, void (*done)(gboolean ok, gpointer data),
                          gpointer data)
{
    g_return_if_fail(camera && camera->recording && !camera->finishing);
    camera->done = done;
    camera->done_data = data;
    finish_recording(camera, FALSE);
}

static cairo_status_t write_png(void *closure, const unsigned char *data,
                                unsigned int length)
{
    int fd = *(const int *)closure;
    while (length > 0) {
        ssize_t written = write(fd, data, length);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
            return CAIRO_STATUS_WRITE_ERROR;
        data += written;
        length -= (unsigned int)written;
    }
    return CAIRO_STATUS_SUCCESS;
}

gboolean island_camera_save_png(cairo_surface_t *frame, gboolean mirror, const char *directory)
{
    if (!frame || cairo_surface_status(frame) != CAIRO_STATUS_SUCCESS ||
        cairo_surface_get_type(frame) != CAIRO_SURFACE_TYPE_IMAGE)
        return FALSE;
    int width = cairo_image_surface_get_width(frame);
    int height = cairo_image_surface_get_height(frame);
    if (width <= 0 || height <= 0)
        return FALSE;

    cairo_surface_t *flipped = NULL;
    if (mirror) {
        flipped = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
        cairo_t *cr = cairo_create(flipped);
        cairo_translate(cr, width, 0);
        cairo_scale(cr, -1, 1);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_surface(cr, frame, 0, 0);
        cairo_paint(cr);
        cairo_status_t status = cairo_status(cr);
        cairo_destroy(cr);
        if (status != CAIRO_STATUS_SUCCESS) {
            cairo_surface_destroy(flipped);
            return FALSE;
        }
    }

    gboolean saved = FALSE;
    int dirfd = open_capture_directory(directory);
    if (dirfd >= 0) {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        g_autofree char *stamp = now ? g_date_time_format(now, "%Y%m%d-%H%M%S") : NULL;
        if (stamp) {
            for (int attempt = 0; attempt < 8; attempt++) {
                g_autofree char *suffix = g_uuid_string_random();
                g_autofree char *name = g_strdup_printf("Orbit-%s-%s.png", stamp, suffix);
                int fd = openat(dirfd, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
                if (fd < 0 && errno == EEXIST)
                    continue;
                if (fd < 0)
                    break;
                saved = fchmod(fd, 0600) == 0 &&
                    cairo_surface_write_to_png_stream(flipped ? flipped : frame, write_png, &fd)
                    == CAIRO_STATUS_SUCCESS;
                if (close(fd) < 0)
                    saved = FALSE;
                if (!saved)
                    unlinkat(dirfd, name, 0);
                break;
            }
        }
        close(dirfd);
    }
    g_clear_pointer(&flipped, cairo_surface_destroy);
    return saved;
}
