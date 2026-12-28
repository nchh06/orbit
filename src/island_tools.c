#include "island_tools.h"
#include <gio/gdesktopappinfo.h>
#include <string.h>
#include <math.h>

const IslandQuick *island_tools_init(IslandTools *t, GtkWidget *area,
                                     const char *ids, gboolean history)
{
    IslandQuick *q = &t->view;
    t->area = area;
    t->default_video_mic = q->video_mic;
    for (int i = 0; i < METRIC_COUNT; i++)
        q->values[i] = -1;
    for (guint i = 0; i < 3; i++)
        q->state[i] = -1;
    for (guint i = 5; i < 10; i++)
        q->enabled[i] = history;
    for (guint i = 13; i < 16; i++)
        q->enabled[i] = history;
    if (ids && *ids) {
        g_auto(GStrv) list = g_strsplit(ids, ",", 4);
        for (guint i = 0; i < 3 && list[i]; i++) {
            char *id = g_strstrip(list[i]);
            if (!*id || strlen(id) > 255 || strchr(id, '/') || !g_str_has_suffix(id, ".desktop"))
                continue;
            GDesktopAppInfo *app = g_desktop_app_info_new(id);
            if (app) {
                t->apps[i] = G_APP_INFO(app);
                q->favorite[i] = g_app_info_get_display_name(t->apps[i]);
                q->enabled[10 + i] = TRUE;
            }
        }
    }
    for (guint i = 0; i < G_N_ELEMENTS(q->enabled); i++)
        if (q->enabled[i])
            return q;
    return q->metrics ? q : NULL;
}

static gboolean animate(GtkWidget *area, GdkFrameClock *clock, gpointer data)
{
    IslandTools *t = data;
    double x = CLAMP((gdk_frame_clock_get_frame_time(clock) - t->started) / 360000., 0., 1.);
    double remaining = 1 - x;
    t->view.progress = 1 - remaining * remaining * remaining * (t->bounce ? cos(5 * x) : 1);
    gtk_widget_queue_draw(area);
    if (x < 1)
        return G_SOURCE_CONTINUE;
    t->view.animating = t->view.camera_zoom = FALSE;
    t->tick = 0;
    return G_SOURCE_REMOVE;
}

static void transition(IslandTools *t, gboolean camera)
{
    if (!t->motion)
        return;
    t->view.animating = TRUE;
    t->view.camera_zoom = camera;
    t->view.progress = 0;
    t->started = g_get_monotonic_time();
    if (!t->tick)
        t->tick = gtk_widget_add_tick_callback(t->area, animate, t, NULL);
}

static gboolean refresh(gpointer data)
{
    IslandTools *t = data;
    IslandQuick *q = &t->view;
    double before[METRIC_COUNT];
    memcpy(before, q->values, sizeof before);
    island_controls_read(t->controls, q->state, q->values);
    q->gpu_sample_us = q->values[METRIC_GPU] >= 0 ? g_get_monotonic_time() : 0;
    if (!q->camera_on && memcmp(before, q->values, sizeof before)) {
        memcpy(q->previous, before, sizeof before);
        transition(t, FALSE);
    }
    gtk_widget_queue_draw(t->area);
    return G_SOURCE_CONTINUE;
}

static gboolean initial_snapshot(gpointer data)
{
    IslandTools *t = data;
    t->initial = 0;
    refresh(t);
    return G_SOURCE_REMOVE;
}

void island_tools_open(IslandTools *t)
{
    guint mask = 0;
    for (guint i = 0; i < 3; i++)
        if (t->view.enabled[i])
            mask |= 1u << i;
    guint metrics = t->view.metrics;
    if (!t->view.gpu_probe)
        metrics &= ~METRICS_GPU;
    if (!t->controls && (mask || metrics)) {
        t->controls = island_controls_new(mask, metrics);
        refresh(t);
        t->initial = g_timeout_add(400, initial_snapshot, t);
        t->refresh = g_timeout_add_seconds(2, refresh, t);
    }
    for (guint i = 0; i < ISLAND_HISTORY_SIZE; i++)
        t->view.history[i] = t->history.items[i];
}

typedef struct IslandPhoto {
    IslandTools *owner; /* Main context only; detached when the preview closes. */
    cairo_surface_t *snapshot;
    char *directory;
    gboolean mirror;
} IslandPhoto;

static void photo_free(gpointer data)
{
    IslandPhoto *photo = data;
    cairo_surface_destroy(photo->snapshot);
    g_free(photo->directory);
    g_free(photo);
}

static void save_photo(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    IslandPhoto *photo = data;
    g_task_return_boolean(task, island_camera_save_png(photo->snapshot, photo->mirror,
                                                       photo->directory));
}

static void photo_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    (void)data;
    IslandPhoto *photo = g_task_get_task_data(G_TASK(result));
    IslandTools *t = photo->owner;
    const gboolean ok = g_task_propagate_boolean(G_TASK(result), NULL);
    if (t) {
        t->photo = NULL;
        t->view.photo_busy = FALSE;
        t->view.status = ok ? "Đã lưu vào Ảnh/Orbit" : "Không thể lưu ảnh";
        gtk_widget_queue_draw(t->area);
    }
}

static void take_photo(IslandTools *t)
{
    IslandQuick *q = &t->view;
    if (!q->camera_on || !q->camera_capture || !q->frame || t->photo)
        return;
    const char *pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    if (!pictures || !*pictures || g_str_equal(pictures, g_get_home_dir()))
        pictures = NULL;
    /* The stream updates its surface in place. Freeze the exact frame before
     * the worker starts, without any UI overlays, labels or countdown. */
    cairo_surface_t *snapshot = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
        cairo_image_surface_get_width(q->frame), cairo_image_surface_get_height(q->frame));
    cairo_t *cr = cairo_create(snapshot);
    cairo_set_source_surface(cr, q->frame, 0, 0);
    cairo_paint(cr);
    cairo_status_t status = cairo_status(cr);
    cairo_destroy(cr);
    if (status != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(snapshot);
        q->status = "Không thể chụp ảnh";
        return;
    }
    IslandPhoto *photo = g_new0(IslandPhoto, 1);
    photo->owner = t;
    photo->snapshot = snapshot;
    photo->mirror = q->camera_mirror;
    photo->directory = pictures ? g_build_filename(pictures, "Orbit", NULL) :
        g_build_filename(g_get_home_dir(), "Pictures", "Orbit", NULL);
    t->photo = photo;
    q->photo_busy = TRUE;
    q->status = "Đang lưu ảnh…";
    g_autoptr(GTask) task = g_task_new(NULL, NULL, photo_done, NULL);
    g_task_set_task_data(task, photo, photo_free);
    g_task_run_in_thread(task, save_photo);
}

static gboolean video_frame(gpointer data);

static void start_preview(IslandTools *t)
{
    t->camera = island_camera_new();
    t->camera_deadline = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
    if (!t->video)
        t->video = g_timeout_add(100, video_frame, t);
}

static void recording_done(gboolean ok, gpointer data)
{
    IslandTools *t = data;
    IslandQuick *q = &t->view;
    q->finalizing = FALSE;
    q->status = ok ? "Đã lưu vào Video/Orbit" : "Không thể lưu video";
    if (q->camera_on)
        start_preview(t);
    gtk_widget_queue_draw(t->area);
}

static void finish_recording(IslandTools *t)
{
    IslandQuick *q = &t->view;
    q->recording = FALSE;
    q->finalizing = TRUE;
    q->status = "Đang lưu video…";
    g_clear_handle_id(&t->video, g_source_remove);
    g_clear_pointer(&q->frame, cairo_surface_destroy);
    island_camera_finish(g_steal_pointer(&t->camera), recording_done, t);
}

static void capture(IslandTools *t)
{
    IslandQuick *q = &t->view;
    if (!q->video_mode) {
        take_photo(t);
        return;
    }
    if (!q->video_enabled || !q->camera_on || !q->frame || q->recording || q->finalizing)
        return;
    const char *videos = g_get_user_special_dir(G_USER_DIRECTORY_VIDEOS);
    g_autofree char *directory = videos && *videos && !g_str_equal(videos, g_get_home_dir())
        ? g_build_filename(videos, "Orbit", NULL)
        : g_build_filename(g_get_home_dir(), "Videos", "Orbit", NULL);
    /* Only one process owns the camera. FFmpeg supplies the live preview
     * while recording; the normal preview resumes after the muxer exits. */
    g_clear_pointer(&q->frame, cairo_surface_destroy);
    g_clear_pointer(&t->camera, island_camera_free);
    t->camera = island_camera_record(q->video_height ? q->video_height : 720,
                                     q->video_mic, q->camera_mirror, directory);
    if (!t->camera) {
        q->status = "Kiểm tra FFmpeg và thư mục Video";
        start_preview(t);
        return;
    }
    q->status = NULL;
    q->recording = TRUE;
    q->video_seconds = 0;
    t->recording_start = g_get_monotonic_time();
    t->camera_deadline = t->recording_start + 8 * G_TIME_SPAN_SECOND;
}

static void stop_video(IslandTools *t)
{
    t->view.camera_on = FALSE;
    t->view.video_mic = t->default_video_mic;
    if (t->view.recording)
        finish_recording(t);
    t->shutter_deadline = 0;
    t->view.countdown = 0;
    if (t->photo) {
        t->photo->owner = NULL;
        t->photo = NULL;
        t->view.photo_busy = FALSE;
    }
    g_clear_handle_id(&t->video, g_source_remove);
    g_clear_pointer(&t->view.frame, cairo_surface_destroy);
    g_clear_pointer(&t->camera, island_camera_free);
}

static gboolean video_frame(gpointer data)
{
    IslandTools *t = data;
    cairo_surface_t *frame = island_camera_frame(t->camera);
    if (island_camera_failed(t->camera) || (!frame && g_get_monotonic_time() >= t->camera_deadline)) {
        t->video = 0;
        if (t->view.recording) {
            finish_recording(t);
            return G_SOURCE_REMOVE;
        }
        stop_video(t);
        t->view.status = "Không mở được camera";
    } else {
        if (frame && !t->view.frame) {
            t->view.frame = cairo_surface_reference(frame);
            transition(t, TRUE);
        }
        if (t->view.recording) {
            t->view.video_seconds = (g_get_monotonic_time() - t->recording_start) / G_TIME_SPAN_SECOND;
            if (t->view.video_mic && !island_camera_mic_enabled(t->camera)) {
                t->view.video_mic = FALSE;
                t->view.status = "Lỗi mic";
            }
        }
        if (frame && t->shutter_deadline) {
            gint64 left = t->shutter_deadline - g_get_monotonic_time();
            if (left > 0)
                t->view.countdown = (left + G_TIME_SPAN_SECOND - 1) / G_TIME_SPAN_SECOND;
            else {
                t->shutter_deadline = 0;
                t->view.countdown = 0;
                capture(t);
            }
        }
    }
    gtk_widget_queue_draw(t->area);
    return t->camera != NULL;
}

void island_tools_close(IslandTools *t)
{
    if (t->tick) {
        gtk_widget_remove_tick_callback(t->area, t->tick);
        t->tick = 0;
    }
    t->view.animating = t->view.camera_zoom = FALSE;
    stop_video(t);
    g_clear_handle_id(&t->initial, g_source_remove);
    g_clear_handle_id(&t->refresh, g_source_remove);
    g_clear_pointer(&t->controls, island_controls_free);
    island_history_cancel(&t->history);
    memset(t->view.history, 0, sizeof t->view.history);
    t->view.status = NULL;
}

static void captured(gpointer data, gboolean ok)
{
    IslandTools *t = data;
    for (guint i = 0; i < ISLAND_HISTORY_SIZE; i++)
        t->view.history[i] = t->history.items[i];
    t->view.status = ok ? "Đã lưu trong RAM" : "Cần văn bản UTF-8 tối đa 4 KiB";
    gtk_widget_queue_draw(t->area);
}

void island_tools_action(IslandTools *t, int action)
{
    IslandQuick *q = &t->view;
    if (q->camera_on && action != 4) {
        if (action == QUICK_ENLARGE)
            q->camera_large = !q->camera_large;
        else if (q->finalizing || q->photo_busy)
            return;
        else if (q->recording) {
            if (action == QUICK_SHUTTER)
                finish_recording(t);
            else if (action == QUICK_VIDEO_MIC) {
                gboolean ok = island_camera_set_mic(t->camera, !q->video_mic);
                q->video_mic = island_camera_mic_enabled(t->camera);
                q->status = ok ? NULL : "Lỗi mic";
            }
        } else if (q->countdown && action != QUICK_SHUTTER)
            return;
        else if (action == QUICK_MIRROR)
            q->camera_mirror = !q->camera_mirror;
        else if (action == QUICK_MODE && q->video_enabled && q->camera_capture) {
            q->video_mode = !q->video_mode;
            q->status = NULL;
        } else if (action == QUICK_VIDEO_MIC && q->video_enabled && q->video_mode)
            q->video_mic = !q->video_mic;
        else if (action == QUICK_QUALITY && q->video_enabled && q->video_mode)
            q->video_height = q->video_height == 480 ? 720 : q->video_height == 1080 ? 480 : 1080;
        else if (!(q->video_mode ? q->video_enabled : q->camera_capture) || !q->frame)
            return;
        else if (action == QUICK_DELAY && !q->countdown) {
            q->camera_delay = q->camera_delay == 0 ? 3 : q->camera_delay == 3 ? 5 :
                              q->camera_delay == 5 ? 10 : 0;
            q->status = NULL;
        } else if (action == QUICK_SHUTTER) {
            if (t->shutter_deadline) {
                t->shutter_deadline = 0;
                q->countdown = 0;
                q->status = q->video_mode ? "Đã hủy quay" : "Đã hủy chụp";
            } else if (q->camera_delay) {
                q->status = q->video_mode ? "Đang chờ quay" : "Đang chờ chụp";
                q->countdown = q->camera_delay;
                t->shutter_deadline = g_get_monotonic_time() + q->countdown * G_TIME_SPAN_SECOND;
            } else
                capture(t);
        }
        gtk_widget_queue_draw(t->area);
        return;
    }
    if (action < 0 || action >= (int)G_N_ELEMENTS(q->enabled) || !q->enabled[action])
        return;
    q->status = NULL;
    if (action == 3) {
        /* Orbit DND belongs to the session, not the system device controls. */
        q->state[3] = !q->state[3];
    } else if (action < 3) {
        if (q->state[action] < 0 || !t->controls)
            q->status = "Chưa có trạng thái thiết bị";
        else {
            island_controls_toggle(t->controls, action);
            g_clear_handle_id(&t->initial, g_source_remove);
            t->initial = g_timeout_add(500, initial_snapshot, t);
        }
    } else if (action == 4) {
        if (q->camera_on)
            stop_video(t);
        else if (!q->finalizing) {
            island_history_cancel(&t->history);
            q->camera_on = TRUE;
            if (!q->camera_capture)
                q->video_mode = q->video_enabled;
            start_preview(t);
        } else
            q->status = "Đang lưu video…";
    } else if (action == 5) {
        island_history_capture(&t->history, gtk_widget_get_clipboard(t->area), captured, t);
    } else if (action == 6) {
        memset(q->history, 0, sizeof q->history);
        island_history_clear(&t->history);
        q->status = "Đã xóa lịch sử";
    } else if (action < 10) {
        if (q->history[action - 7]) {
            gdk_clipboard_set_text(gtk_widget_get_clipboard(t->area), q->history[action - 7]);
            q->status = "Đã sao chép";
        }
    } else if (action >= 13) {
        int index = action - 13;
        if (!t->history.items[index])
            return;
        island_history_cancel(&t->history);
        g_free(t->history.items[index]);
        for (int i = index; i < ISLAND_HISTORY_SIZE - 1; i++)
            t->history.items[i] = t->history.items[i + 1];
        t->history.items[ISLAND_HISTORY_SIZE - 1] = NULL;
        for (int i = 0; i < ISLAND_HISTORY_SIZE; i++)
            q->history[i] = t->history.items[i];
        q->status = "Đã xóa một mục";
    } else if (t->apps[action - 10]) {
        g_autoptr(GdkAppLaunchContext) context =
            gdk_display_get_app_launch_context(gtk_widget_get_display(t->area));
        if (!g_app_info_launch(t->apps[action - 10], NULL, G_APP_LAUNCH_CONTEXT(context), NULL))
            q->status = "Không mở được ứng dụng";
    }
    gtk_widget_queue_draw(t->area);
}

void island_tools_clear(IslandTools *t)
{
    island_tools_close(t);
    /* Only at process shutdown. The recorder bounds its own exit timeout. */
    while (t->view.finalizing)
        g_main_context_iteration(NULL, TRUE);
    island_history_clear(&t->history);
    for (guint i = 0; i < G_N_ELEMENTS(t->apps); i++) {
        g_clear_pointer(&t->view.icons[i], cairo_surface_destroy);
        g_clear_object(&t->apps[i]);
    }
}
