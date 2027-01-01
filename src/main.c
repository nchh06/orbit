#include "island_view.h"
#include "island_artwork.h"
#include "island_shelf_store.h"
#include "island_lyrics.h"
#include "island_motion.h"
#include "island_playback.h"
#include "island_power.h"
#include "island_events.h"
#include "island_pointer.h"
#include "island_focus.h"
#include "island_visibility.h"
#include "island_fcitx.h"
#include "island_privacy.h"
#include "island_radio.h"
#include "island_sensors.h"
#include "island_session.h"
#include "orbit_control.h"
#include "orbit_display.h"
#include "orbit_pin_store.h"
#include "island_sources.h"
#include "island_agenda.h"
#include "island_holidays.h"
#include "island_notifications.h"
#include "island_timer.h"
#include "island_theme.h"
#include "island_tools.h"

#include <glib-unix.h>
#include <gio/gdesktopappinfo.h>
#include <gtk/gtk.h>
#include <gdk/wayland/gdkwayland.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

enum {
    VIEW_HEIGHT = 256, CLOCK_HEIGHT = 36, MUSIC_HEIGHT = 44, SPRING_PAD_Y = 8,
    MAX_VIEW_HEIGHT = ISLAND_CALENDAR_HEIGHT + SPRING_PAD_Y,
    MIN_UI_SCALE = 85, MAX_UI_SCALE = 120,
    NOTCH_WIDTH = 680, NOTCH_SPRING_PAD = 24,
    SHADOW_PAD = 12,
    DEFAULT_CLOSE_DELAY_MS = 250,
    MAX_CLOSE_DELAY_MS = 2000,
    DEFAULT_CORNER_RADIUS = 28, MAX_CORNER_RADIUS = 40, MIN_BACKGROUND_OPACITY = 60,
    REFRESH_MS = 100, AUDIO_FEEDBACK_US = 1600000, VOLUME_INTERVAL_US = 35000,
    COVER_FADE_US = 260000,
    SPECTRUM_FRAME_US = G_USEC_PER_SEC / 30,
};

typedef struct {
    double width, height, radius, expansion;
} Geometry;

typedef struct {
    IslandMotionAxis width, height, radius, expansion, music;
    gint64 sampled_at;
} CapsuleSpring;

typedef enum { DRAG_NONE, DRAG_VOLUME, DRAG_SEEK, DRAG_BRIGHTNESS } DragKind;
typedef enum { MOTION_QUICK, MOTION_SMOOTH, MOTION_DYNAMIC, MOTION_OFF } Motion;

typedef struct {
    gboolean no_auto_open, no_hover_preview, no_scroll_volume;
    int hover_delay_ms, hover_growth, volume_step, volume_feedback_ms, brightness_step;
    double damping;
} Interaction;

typedef struct {
    int hit, offset;
    guint id;
    guint64 revision;
    IslandNoticeMode mode;
    double x, y;
} NoticePress;

static const Interaction default_interaction = {
    .hover_delay_ms = 140, .hover_growth = 6, .volume_step = 5,
    .volume_feedback_ms = 1600, .brightness_step = 5, .damping = .79,
};

/* Only configuration data crosses the validation boundary. No pointers to
 * the temporary parser, GTK objects or mutable session state are copied. */
typedef enum { OUTPUT_AUTO, OUTPUT_FIXED, OUTPUT_POINTER, OUTPUT_ALL } OutputMode;

typedef struct LiveSettings {
    Interaction interaction;
    Motion motion;
    IslandPage default_page, page_order[6];
    char font_family[129], clock_font[129], font_weight[16], cover_shape[16];
    IslandFavoriteIds favorite_apps;
    int offset, ui_scale, corner_radius, font_scale, cover_scale, cover_radius;
    int close_delay_ms, low_threshold, banner_seconds;
    int compact_hold_seconds;
    gboolean compact_remember_pin;
    IslandPerformanceStyle compact_performance_style;
    IslandPerformanceOrder compact_performance_order;
    IslandPerformanceColors performance_colors;
    gboolean no_brightness, no_brightness_control, no_caps, no_extra_locks, no_keyboard_light;
    gboolean no_layout, no_fcitx, no_profile, no_camera_alerts, no_capture_alerts, no_sharing_alerts;
    gboolean no_wifi, no_bluetooth, no_headset, no_hide_fullscreen, no_hide_games;
    char *game_apps, *hide_exceptions;
    guint game_allow, fullscreen_allow;
    gboolean reserve_space, shelf_edge, shadow, no_expanded_clock, no_resume_page;
    gboolean no_page_transition, no_context_open, no_button_hover, auto_sliders;
    gboolean no_month_slide, lunar_dates, no_shelf_add, no_shelf_paste;
    gboolean no_timer_progress, no_timer_alerts, banner_hold, banner_close;
    gboolean time_tools;
    int countdown, focus_minutes, break_minutes;
    guint shelf_capacity;
    gboolean no_media_alerts, no_mic_level, no_device_alerts, no_audio_alerts, no_dnd_alerts;
    gboolean no_shuffle_control, no_repeat_control, no_cover_transition, no_player_badge;
    gboolean cover_zoom, cover_vinyl, blur_enabled, no_spectrum;
    gboolean show_battery, no_power_alerts, no_low_battery;
    gboolean app_dnd, no_native_sound, no_fullscreen_alerts, no_quick_dnd, no_favorites;
    guint quick_controls_mask, quick_metrics_mask;
    gboolean no_quick_tools, quick_gpu_probe, clipboard_history, no_shelf_thumbnails;
    IslandCameraSettings camera_settings;
    gboolean no_media_volume, no_artwork, no_player_switcher, no_tab_sources;
    gboolean no_raise_player, synced_lyrics, no_calendar, calendar_events;
    guint calendar_holiday_groups;
    OutputMode output_mode;
    char *monitor_connector;
    gboolean touchpad;
    gboolean no_app_fallback, no_notification_center, hide_app_content;
    char *allow_apps, *block_apps;
} LiveSettings;

static void live_settings_clear(LiveSettings *live)
{
    g_clear_pointer(&live->game_apps, g_free);
    g_clear_pointer(&live->hide_exceptions, g_free);
    g_clear_pointer(&live->monitor_connector, g_free);
    g_clear_pointer(&live->allow_apps, g_free);
    g_clear_pointer(&live->block_apps, g_free);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(LiveSettings, live_settings_clear)

typedef struct {
    char live_family[129], live_clock[129], live_weight[16], live_shape[16];
    GtkWindow *window;
    GtkWindow *notice_window;
    GtkWidget *area;
    char *connector;
    gboolean follow_pointer, all_monitors, touchpad;
    IslandPointer *pointer_watch;
    IslandVisibility *visibility;
    GHashTable *focus_outputs;
    IslandFocus focus;
    gboolean no_hide_games, no_hide_fullscreen, focus_deferred;
    char *game_apps, *hide_exceptions;
    guint game_allow, fullscreen_allow;
    GListModel *monitors;
    GList *pending_connectors;
    GList *satellites;
    gulong monitor_watch;
    guint monitor_idle;
    GMainLoop *loop;
    OrbitReload reload;
    gpointer reload_data;
    char reload_error[4096];
    OrbitDisplay display;
    int compact_hold_seconds;
    gboolean compact_remember_pin;
    const char *pin_state_home, *pin_session;
    guint display_deadline_id;
    IslandControls *display_metrics;
    gint64 gauge_started;
    double gauge_cpu_from, gauge_ram_from;
    IslandMedia *media;
    IslandSources *sources;
    IslandTimer timer;
    IslandTools tools;
    IslandFavoriteIds favorite_apps; /* Applied (visible) favorites only. */
    gboolean no_quick_dnd, no_quick_tools;
    IslandAgenda *agenda, *selected_agenda;
    gboolean personal_calendar_events;
    gboolean no_month_slide, no_page_transition;
    gint64 month_started;
    gboolean no_timer_progress, no_timer_alerts;
    gboolean no_resume_page, no_context_open;
    IslandPage resume_page, default_page;
    gboolean resume_saved, resume_sources;
    int recent_timer;
    IslandAudio *audio;
    IslandArtwork *artwork;
    IslandLyrics *lyrics;
    guint64 lyrics_revision;
    gboolean no_player_switcher, no_raise_player, no_shuffle_control, no_repeat_control;
    gboolean no_artwork, synced_lyrics, no_tab_sources, tab_lookup;
    gboolean cover_accent, no_cover_transition;
    gboolean cover_zoom, blur_enabled, spinning;
    gint64 spin_frame, zoom_started;
    double zoom_from, zoom_target;
    guint32 cover_color;
    gint64 cover_started;
    char *cover_uri;
    gboolean no_player_badge;
    char *player_entry;
    IslandScene scene;
    IslandPanel panel;
    gboolean no_shelf_thumbnails;
    GCancellable *shelf_job;
    struct ShelfImport *shelf_import;
    const char *shelf_path;
    IslandPower power;
    IslandSensors sensors;
    IslandRadio *radio;
    IslandNotifications *notifications;
    IslandNoticeRow notice_rows[ISLAND_NOTICE_ROWS];
    guint notice_ids[ISLAND_NOTICE_ROWS];
    guint64 notice_revisions[ISLAND_NOTICE_ROWS], banner_revision;
    guint notice_detail_id;
    guint64 notice_detail_revision;
    gboolean notice_key_held;
    NoticePress notice_press;
    guint banner_id;
    gint64 banner_until, banner_sample;
    int banner_seconds;
    gboolean banner_hold, app_fallback, no_native_sound;
    gboolean app_dnd; /* Configured value; tools.view.state[3] is session DND. */
    char notice[128];
    IslandEvents events;
    IslandEventKind notice_kind;
    guint64 notice_source;
    gint64 notice_started, playback_command_until;
    gboolean track_command;
    gint64 status_burst_started, status_end;
    gboolean critical_battery;
    int notice_timer; /* Mode + 1; zero for non-timer notices. */
    IslandPrivacy *privacy;
    guint capture_mask, local_capture;
    gboolean privacy_ready, no_camera_alerts, no_capture_alerts, no_sharing_alerts;
    gboolean no_device_alerts, no_audio_alerts;
    gboolean no_dnd_alerts;
    gint64 notice_until;
    guint power_id, sensors_id;
    char *brightnessctl, *screen_device;
    gboolean no_brightness_control, no_profile, no_layout, no_fcitx;
    gboolean no_wifi, no_bluetooth, no_headset;
    guint screen_write_id, screen_child_id;
    gboolean no_power_alerts, no_low_battery, no_brightness, no_caps;
    gboolean no_extra_locks, no_keyboard_light, no_media_alerts, no_media_volume, no_mic_level;
    IslandPlayback playback;
    gboolean had_volume;
    guint64 last_track;
    int last_volume;
    GDBusConnection *profile_bus;
    guint profile_watch, profile_signal;
    GdkDevice *layout_keyboard;
    gulong layout_watch;
    IslandFcitx *fcitx;
    gint64 last_im_change;
    guint layout_delay;
    char layout_label[128];
    gboolean no_fullscreen_alerts;
    int low_threshold;
    gint64 page_started;
    gboolean shelf_edge, exporting, swiping;
    double swipe_x, swipe_y;
    IslandAudioSnapshot last_audio;
    IslandAudioFeedback feedback;
    Geometry from, target;
    CapsuleSpring spring;
    cairo_region_t *input_region;
    char clock[64], clock_time[6];
    gboolean no_expanded_clock;
    gint64 started, animation_started, feedback_until, volume_written_at;
    gint64 next_spectrum_draw;
    double duration_us, pointer_x, pointer_y;
    double drag_x, drag_y, seek_fraction;
    guint64 seek_revision;
    DragKind drag_kind;
    Motion motion;
    Interaction interaction;
    gboolean preview_hover, hover_pending;
    gboolean no_button_hover;
    gint64 press_started;
    int slider_target, context_slider;
    double slider_from;
    gint64 slider_started;
    gboolean music_target;
    gboolean compact_playing, compact_toggle;
    char *compact_title, *compact_artist;
    float drawn_bands[ISLAND_SPECTRUM_BANDS];
    float fading_bands[ISLAND_SPECTRUM_BANDS];
    gint64 fade_until;
    guint hover_id;
    int volume_percent, close_delay_ms, corner_radius;
    int ui_scale;
    guint tick_id, close_id, clock_id, refresh_id, smoke_timeout_id;
    gboolean expanded, auto_closing, pointer_present, keyboard_supported;
    gboolean waiting_for_pointer;
    gboolean smoke, smoke_complete;
    gboolean no_spectrum, spectrum_enabled, spectrum_visible;
} Preview;

typedef enum {
    ALERT_BATTERY = 1, ALERT_PRIVACY = 2, ALERT_TIMER = 4, ALERT_AUDIO = 8,
    ALERT_MEDIA = 16, ALERT_SYSTEM = 32, ALERT_APPS = 64
} AlertGroup;

static gboolean parse_alerts(const char *csv, guint *mask)
{
    static const char *const names[] = {"battery", "privacy", "timer", "audio", "media", "system", "apps"};
    *mask = ALERT_BATTERY | ALERT_PRIVACY | ALERT_TIMER;
    if (!csv)
        return TRUE;
    *mask = 0;
    if (g_str_equal(csv, "none"))
        return TRUE;
    g_auto(GStrv) tokens = g_strsplit(csv, ",", -1);
    for (guint i = 0; tokens[i]; i++) {
        guint j = 0;
        while (j < G_N_ELEMENTS(names) && !g_str_equal(tokens[i], names[j]))
            j++;
        if (j == G_N_ELEMENTS(names))
            return FALSE;
        *mask |= 1u << j;
    }
    return *mask != 0;
}

static AlertGroup event_group(IslandEventKind kind)
{
    switch (kind) {
    case EVENT_CRITICAL_BATTERY: case EVENT_LOW_BATTERY: return ALERT_BATTERY;
    case EVENT_CAMERA: case EVENT_MIC_USE: case EVENT_SHARING: return ALERT_PRIVACY;
    case EVENT_TIMER: return ALERT_TIMER;
    case EVENT_SPEAKER: case EVENT_MIC_LEVEL: case EVENT_INPUT_ROUTE: case EVENT_OUTPUT_ROUTE:
        return ALERT_AUDIO;
    case EVENT_PLAYBACK: case EVENT_VOLUME: case EVENT_BG_VOLUME: return ALERT_MEDIA;
    default: return ALERT_SYSTEM;
    }
}

static gboolean alert_allowed(const Preview *p, AlertGroup group)
{
    if (group == ALERT_APPS && p->tools.view.state[3] == 1)
        return FALSE;
    if (p->focus == ISLAND_FOCUS_NORMAL)
        return TRUE;
    const guint mask = p->focus == ISLAND_FOCUS_GAME ? p->game_allow : p->fullscreen_allow;
    return !p->no_fullscreen_alerts && (mask & group) != 0;
}

static IslandFocus window_focus(const Preview *p, GtkWindow *window)
{
    if (!p->focus_outputs || !window)
        return ISLAND_FOCUS_NORMAL;
    GdkMonitor *monitor = gtk_layer_get_monitor(window);
    const char *name = monitor ? gdk_monitor_get_connector(monitor) : NULL;
    return name ? GPOINTER_TO_INT(g_hash_table_lookup(p->focus_outputs, name)) : ISLAND_FOCUS_NORMAL;
}

static gboolean has_visible_output(const Preview *p)
{
    if (p->focus == ISLAND_FOCUS_NORMAL)
        return TRUE;
    for (GList *l = p->satellites; l; l = l->next)
        if (window_focus(p, l->data) == ISLAND_FOCUS_NORMAL)
            return TRUE;
    return FALSE;
}

static void sync_focus(Preview *p);
static void finish_deferred_focus(Preview *p);
static void sync_visibility_watch(Preview *p, gboolean policy_changed);

static void queue_compact_draw(Preview *p)
{
    /* A covered TOP surface may stop receiving frame callbacks. Its snapshot
     * must not be the only way to invalidate the other outputs. */
    gtk_widget_queue_draw(p->area);
    for (GList *l = p->satellites; l; l = l->next)
        if (window_focus(p, l->data) == ISLAND_FOCUS_NORMAL)
            gtk_widget_queue_draw(gtk_window_get_child(l->data));
}

static IslandMediaSnapshot live_media_snapshot(const Preview *p)
{
    IslandMediaSnapshot m = p->media ? island_media_snapshot(p->media) : (IslandMediaSnapshot){ 0 };
    if (p->no_player_switcher)
        m.player_count = 0;
    m.can_raise = !p->no_raise_player && (m.can_raise ||
        (p->tab_lookup && m.player_pid && m.title));
    m.can_shuffle = m.can_shuffle && !p->no_shuffle_control;
    m.can_loop = m.can_loop && !p->no_repeat_control;
    return m;
}

static IslandMediaSnapshot display_media(const Preview *p, IslandMediaSnapshot live)
{
    if (!p->playback.playing || (live.has_player && live.playing))
        return live;
    /* Keep the last drawn row, never borrowed player pointers or stale controls.
     * A render can happen before the next backend refresh detects the gap. */
    return (IslandMediaSnapshot){
        .has_player = TRUE, .playing = TRUE, .title = p->compact_title,
        .artist = p->compact_artist, .art_url = p->cover_uri,
        .desktop_entry = p->player_entry, .player_count = live.player_count,
    };
}

static IslandMediaSnapshot media_snapshot(const Preview *p)
{
    return display_media(p, live_media_snapshot(p));
}

static gboolean compact_playing(const IslandScene *scene, IslandMediaSnapshot media)
{
    return scene->display_kind == ORBIT_DISPLAY_MEDIA ||
        (scene->display_kind == ORBIT_DISPLAY_AUTO &&
         (scene->demo_media || (media.has_player && media.playing)));
}

#ifdef ORBIT_RUST_ENTRY
static guint32 display_metric_mask(const Preview *p)
{
    const IslandQuick *q = p->scene.quick;
    if (!q)
        return 0;
    const IslandPerformanceOrder *order = island_view_performance_order(&p->scene);
    guint32 selected = 0;
    for (guint i = 0; i < order->count; ++i)
        selected |= METRIC_BIT(order->items[i]);
    return selected & q->metrics & (q->gpu_probe ? METRICS_ALL : ~METRICS_GPU);
}

static guint32 display_available(const Preview *p, IslandMediaSnapshot media)
{
    guint32 available = (1u << ORBIT_DISPLAY_AUTO) | (1u << ORBIT_DISPLAY_CLOCK);
    if (p->scene.demo_media || media.has_player)
        available |= 1u << ORBIT_DISPLAY_MEDIA;
    if (p->scene.time_tools && !p->no_timer_progress) {
        for (guint i = 0; i < G_N_ELEMENTS(p->timer.modes); ++i)
            if (p->timer.modes[i].active) {
                available |= 1u << ORBIT_DISPLAY_TIMER;
                break;
            }
    }
    if (p->scene.notification_center && alert_allowed(p, ALERT_APPS))
        available |= 1u << ORBIT_DISPLAY_NOTIFICATIONS;
    if (display_metric_mask(p))
        available |= 1u << ORBIT_DISPLAY_PERFORMANCE;
    return available;
}
#endif

enum { SPECTRUM_FADE_US = 200000 };

static IslandAudioSnapshot display_audio(const Preview *p, gint64 now)
{
    IslandAudioSnapshot audio = island_audio_snapshot(p->audio);
    if (p->fade_until > now) {
        const double gain = MIN(1., (p->fade_until - now) / (double)SPECTRUM_FADE_US);
        audio.spectrum_available = TRUE;
        for (guint i = 0; i < ISLAND_SPECTRUM_BANDS; i++)
            audio.spectrum[i] = p->fading_bands[i] * gain;
    }
    return audio;
}

static IslandAudioFeedback visible_feedback(const Preview *p, IslandAudioSnapshot audio,
                                            gint64 now)
{
    if (p->expanded || now >= p->feedback_until)
        return ISLAND_AUDIO_FEEDBACK_NONE;
    if ((p->feedback == ISLAND_AUDIO_FEEDBACK_OUTPUT && audio.has_output) ||
        (p->feedback == ISLAND_AUDIO_FEEDBACK_INPUT && audio.has_input))
        return p->feedback;
    return ISLAND_AUDIO_FEEDBACK_NONE;
}

/* GTK coordinates are logical pixels. Monitor scale is applied separately
 * during snapshot; all model geometry stays in the original design units. */
static double zoom(const Preview *p)
{
    return p->ui_scale ? p->ui_scale / 100.0 : 1.0;
}

static int viewport_width(const IslandScene *s)
{
    return NOTCH_WIDTH + (s->dynamic_motion ? NOTCH_SPRING_PAD : 0);
}

static int viewport_height(const IslandScene *s)
{
    const gboolean camera = s->quick && s->quick->enabled[4];
    const int height = s->no_calendar && !camera ? VIEW_HEIGHT : ISLAND_CALENDAR_HEIGHT;
    return height + (s->dynamic_motion ? SPRING_PAD_Y : 0);
}

static Geometry compact_geometry(const Preview *p, gboolean playing, double growth)
{
    double width = playing ? 248 : 192, height = playing ? MUSIC_HEIGHT : CLOCK_HEIGHT;
    const IslandScene *s = &p->scene;
    switch (s->display_kind) {
    case ORBIT_DISPLAY_CLOCK: width = 220; break;
    case ORBIT_DISPLAY_MEDIA: width = 280; break;
    case ORBIT_DISPLAY_TIMER: width = 210; height = 38; break;
    case ORBIT_DISPLAY_NOTIFICATIONS: width = 190; break;
    case ORBIT_DISPLAY_PERFORMANCE: {
        /* Size by occupied slots, never by the number of digits in a reading. */
        const int count = island_view_performance_count(s);
        static const int widths[] = {192, 192, 220, 296, 400};
        width = widths[count];
        height = 40;
        break;
    }
    }
    width += growth;
    height += growth / 3;
    return (Geometry){ width, height, height / 2 * p->corner_radius / DEFAULT_CORNER_RADIUS, 0 };
}

static Geometry target_geometry(const Preview *p, IslandMediaSnapshot media)
{
    const double rounding = (double)p->corner_radius / DEFAULT_CORNER_RADIUS;
    if (p->expanded) {
        /* Keep the header under the pointer when switching between Home and Time. */
        if (p->scene.page == PAGE_HOME || p->scene.page == PAGE_TIME)
            return (Geometry){ p->scene.no_calendar ? 440 : NOTCH_WIDTH,
                               p->scene.page == PAGE_TIME || p->scene.display_available ? VIEW_HEIGHT : 208,
                               p->corner_radius, 1 };
        int height = p->scene.page == PAGE_CALENDAR ? ISLAND_CALENDAR_HEIGHT : VIEW_HEIGHT;
        if (p->scene.page == PAGE_QUICK && p->scene.quick && p->scene.quick->camera_on)
            height = p->scene.quick->camera_large ? ISLAND_CALENDAR_HEIGHT : VIEW_HEIGHT;
        return (Geometry){ NOTCH_WIDTH, height, p->corner_radius, 1 };
    }
    if (p->scene.app_name)
        return (Geometry){ 416, 86, 24 * rounding, 0 };
    const gboolean playing = compact_playing(&p->scene, media);
    if (!playing && (p->feedback != ISLAND_AUDIO_FEEDBACK_NONE || p->scene.system_notice))
        return (Geometry){ 224, 40, 20 * rounding, 0 };
    const double growth = p->preview_hover ? p->interaction.hover_growth : 0;
    return compact_geometry(p, playing, growth);
}

static void scene_geometry(IslandScene *s, Geometry geometry)
{
    s->width = geometry.width;
    s->height = geometry.height;
    s->radius = MIN(geometry.radius, MIN(geometry.width / 2, geometry.height));
    s->expansion = geometry.expansion;
    s->x = (viewport_width(s) - geometry.width) / 2;
    if (s->shadow)
        s->x += SHADOW_PAD;
    s->y = 0;
}

static void apply_geometry(Preview *p, Geometry geometry)
{
    scene_geometry(&p->scene, geometry);
}

/* Wayland shares the input region between pointer and drag events. Extend
 * only into the already reserved strip, never over application windows. */
static cairo_rectangle_int_t shelf_edge_rect(const Preview *p)
{
    const IslandScene *s = &p->scene;
    const int width = 240;
    return (cairo_rectangle_int_t){
        (int)((s->x + s->width / 2) * zoom(p) - width / 2), 0, width, CLOCK_HEIGHT
    };
}

static cairo_region_t *scene_region(const Preview *p, const IslandScene *s)
{
    /* Use the same flush or floating silhouette as the renderer. */
    const double z = zoom(p);
    cairo_rectangle_int_t rows[MAX_VIEW_HEIGHT * MAX_UI_SCALE / 100 + 1];
    int count = 0;
    for (int y = (int)ceil(s->y * z - 0.5); y + 0.5 < (s->y + s->height) * z; ++y) {
        const double inset = island_view_side_inset(s, (y + 0.5) / z);
        const int left = (int)ceil((s->x + inset) * z - 0.5);
        const int right = (int)ceil((s->x + s->width - inset) * z - 0.5);
        rows[count++] = (cairo_rectangle_int_t){ left, y, right - left, 1 };
    }
    cairo_region_t *region = cairo_region_create_rectangles(rows, count);
    if (p->shelf_edge && !s->no_file_shelf) {
        const cairo_rectangle_int_t edge = shelf_edge_rect(p);
        cairo_region_union_rectangle(region, &edge);
    }
    return region;
}

static cairo_region_t *canvas_region(const Preview *p)
{
    if (p->focus != ISLAND_FOCUS_NORMAL)
        return cairo_region_create();
    return scene_region(p, &p->scene);
}

static void update_input_region(Preview *p)
{
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(p->window));
    if (!surface)
        return;
    cairo_region_t *region = canvas_region(p);
    if (p->input_region && cairo_region_equal(p->input_region, region)) {
        cairo_region_destroy(region);
        return;
    }
    gdk_surface_set_input_region(surface, region);
    g_clear_pointer(&p->input_region, cairo_region_destroy);
    p->input_region = region;
}

static void realized(GtkWidget *widget, Preview *p)
{
    if (widget != GTK_WIDGET(p->window)) {
        GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
        cairo_region_t *empty = cairo_region_create();
        gdk_surface_set_input_region(surface, empty);
        cairo_region_destroy(empty);
        return;
    }
    g_clear_pointer(&p->input_region, cairo_region_destroy);
    update_input_region(p);
}

static void submit_notice(Preview *p, IslandEventKind kind, const char *label, int timer, int brightness);

static void update_timers(Preview *p, gint64 now)
{
    if (!p->scene.time_tools)
        return;
    const gboolean countdown_running = p->timer.modes[0].running;
    gboolean completed = island_timer_update(&p->timer, now);
    if (completed && !p->no_timer_alerts) {
        IslandTimerSnapshot phase = island_timer_snapshot(&p->timer, 2, now);
        const gboolean finished = countdown_running && island_timer_snapshot(&p->timer, 0, now).done;
        submit_notice(p, EVENT_TIMER, finished ? "Hết giờ" : phase.on_break ? "Đến giờ nghỉ" : "Giờ tập trung",
                      finished ? 1 : 3, -1);
    }
    const gboolean preview = p->scene.display_available && p->scene.page == PAGE_HOME &&
        !p->scene.sources_open && (p->scene.display_kind == ORBIT_DISPLAY_TIMER ||
                                  p->scene.display_kind == ORBIT_DISPLAY_AUTO);
    if (p->scene.page != PAGE_TIME && ((p->expanded && !preview) || p->no_timer_progress))
        return;
    for (int i = 0; i < 3; i++) {
        if (completed || island_timer_snapshot(&p->timer, i, now).running) {
            queue_compact_draw(p);
            break;
        }
    }
}

static gboolean calendar_events_changed(gpointer data)
{
    Preview *p = data;
    IslandScene events = {0};
    const IslandAgenda *agenda = p->selected_agenda ? p->selected_agenda : p->agenda;
    if (agenda && p->scene.page == PAGE_CALENDAR &&
        (p->selected_agenda || !p->panel.year))
        island_agenda_snapshot(agenda, &events);
    for (guint i = 0; i < G_N_ELEMENTS(p->panel.events); i++)
        p->panel.events[i] = events.agenda_holidays ? NULL : events.agenda_lines[i];
    if (p->area)
        gtk_widget_queue_draw(p->area);
    return G_SOURCE_REMOVE;
}

static char *helper_beside_executable(const char *name)
{
    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (!exe)
        return NULL;
    g_autofree char *dir = g_path_get_dirname(exe);
    return g_build_filename(dir, name, NULL);
}

static void retarget_geometry(Preview *p, IslandMediaSnapshot media, double duration_us);

static void ensure_tick(Preview *p);

static void sample_gauges(Preview *p, gint64 now)
{
    const double t = CLAMP((now - p->gauge_started) / 240000., 0., 1.);
    const double eased = t * t * (3 - 2 * t);
    IslandScene *s = &p->scene;
    s->display_cpu_gauge = p->gauge_cpu_from + (s->display_cpu - p->gauge_cpu_from) * eased;
    s->display_ram_gauge = p->gauge_ram_from + (s->display_ram - p->gauge_ram_from) * eased;
    if (t >= 1) {
        p->gauge_started = 0;
        s->display_gauges_animated = FALSE;
    }
}

#ifdef ORBIT_RUST_ENTRY
static void set_gauge_targets(Preview *p, int cpu, int ram)
{
    IslandScene *s = &p->scene;
    if (s->display_cpu == cpu && s->display_ram == ram)
        return;
    /* New sensors appear at their first real reading, never a fabricated zero. */
    p->gauge_cpu_from = s->display_cpu < 0 || cpu < 0 ? cpu :
        (s->display_gauges_animated ? s->display_cpu_gauge : s->display_cpu);
    p->gauge_ram_from = s->display_ram < 0 || ram < 0 ? ram :
        (s->display_gauges_animated ? s->display_ram_gauge : s->display_ram);
    s->display_cpu = cpu;
    s->display_ram = ram;
    s->display_gauges_animated = s->compact_performance_style == ISLAND_PERFORMANCE_GAUGES &&
        !p->expanded && p->motion != MOTION_OFF &&
        (p->gauge_cpu_from != cpu || p->gauge_ram_from != ram);
    p->gauge_started = 0;
    if (s->display_gauges_animated) {
        p->gauge_started = g_get_monotonic_time();
        sample_gauges(p, p->gauge_started);
        ensure_tick(p);
    }
}

static void update_display_metrics(Preview *p)
{
    if (!p->display_metrics)
        return;
    int state[3];
    double values[METRIC_COUNT];
    island_controls_read(p->display_metrics, state, values);
    const int cpu = values[METRIC_CPU] < 0 ? -1 : (int)lround(values[METRIC_CPU]);
    const int ram = values[METRIC_RAM] < 0 ? -1 : (int)lround(values[METRIC_RAM]);
    const int temp = values[METRIC_CPU_TEMP] < 0 ? -1 : (int)lround(values[METRIC_CPU_TEMP]);
    if (cpu != p->scene.display_cpu || ram != p->scene.display_ram ||
        temp != p->scene.display_temp) {
        set_gauge_targets(p, cpu, ram);
        p->scene.display_temp = temp;
        queue_compact_draw(p);
    }
}

static int cached_display_gpu(const IslandQuick *q, guint32 allowed, gint64 now)
{
    /* This path never owns a GPU sampler. A configured but unreadable
     * source stays selectable and is omitted from the current readings. */
    if (!(allowed & METRIC_BIT(METRIC_GPU)) || !q || q->gpu_sample_us <= 0 ||
        q->gpu_sample_us > now || now - q->gpu_sample_us >= 60 * G_USEC_PER_SEC)
        return -1;
    const double usage = q->values[METRIC_GPU];
    return isfinite(usage) && usage >= 0 ? (int)lround(fmin(usage, 100)) : -1;
}
#endif

static gboolean update_clock(gpointer data)
{
    static const char *const weekdays[] = {
        "Thứ Hai", "Thứ Ba", "Thứ Tư", "Thứ Năm",
        "Thứ Sáu", "Thứ Bảy", "Chủ Nhật",
    };
    Preview *p = data;
    update_timers(p, g_get_monotonic_time());
#ifdef ORBIT_RUST_ENTRY
    if (p->display.mode != ORBIT_DISPLAY_MODE_AUTO) {
        update_display_metrics(p);
        retarget_geometry(p, media_snapshot(p), 180000);
    }
#endif
    GDateTime *now = g_date_time_new_now_local();
    char next[sizeof p->clock];
    g_snprintf(p->clock_time, sizeof p->clock_time, "%02d:%02d",
               g_date_time_get_hour(now), g_date_time_get_minute(now));
    g_snprintf(next, sizeof next, "%s %02d/%02d · %s",
               weekdays[g_date_time_get_day_of_week(now) - 1],
               g_date_time_get_day_of_month(now), g_date_time_get_month(now),
               p->clock_time);
    g_date_time_unref(now);
    if (strcmp(p->clock, next) != 0) {
        if (p->expanded) {
            memset(p->panel.events, 0, sizeof p->panel.events);
            island_agenda_refresh(p->agenda);
            island_agenda_refresh(p->selected_agenda);
            calendar_events_changed(p);
        }
        g_strlcpy(p->clock, next, sizeof p->clock);
        p->scene.expanded_clock = p->no_expanded_clock ? NULL : p->clock_time;
        queue_compact_draw(p);
    }
    return G_SOURCE_CONTINUE;
}

static gboolean seek_is_current(const Preview *p, const IslandMediaSnapshot *media)
{
    return p->expanded && p->drag_kind == DRAG_SEEK &&
        media->has_player && media->can_seek && media->length_us > 0 &&
        media->track_revision == p->seek_revision;
}

static IslandScene scene_now(const Preview *p)
{
    const gint64 now = g_get_monotonic_time();
    IslandScene scene = p->scene;
    if (p->agenda)
        island_agenda_snapshot(p->agenda, &scene);
    if (scene.time_tools) {
        const gboolean editing = scene.page == PAGE_TIME && scene.time_mode < 3;
        int mode = editing ? scene.time_mode : p->recent_timer;
        IslandTimerSnapshot t = island_timer_snapshot(&p->timer, mode, now);
        if (!editing && !t.running) {
            for (int i = 0; i < 3; i++) {
                IslandTimerSnapshot other = island_timer_snapshot(&p->timer, i, now);
                if (other.running || (!t.active && other.active)) {
                    mode = i;
                    t = other;
                }
                if (t.running)
                    break;
            }
        }
        scene.timer_mode = mode;
        scene.timer_seconds = t.seconds;
        scene.timer_progress = t.progress;
        scene.timer_active = t.active && (editing || !p->no_timer_progress);
        scene.timer_running = scene.timer_active && t.running;
        scene.timer_done = scene.timer_active && t.done;
        scene.timer_break = t.on_break;
    }
    scene.elapsed = (now - p->started) / (double)G_USEC_PER_SEC;
    scene.media = media_snapshot(p);
    if (scene.sources_open && p->sources)
        island_sources_snapshot(p->sources, &scene);
    if (seek_is_current(p, &scene.media)) {
        const gint64 length = scene.media.length_us;
        const long double preview = (long double)length * p->seek_fraction;
        scene.media.position_us = preview >= length ? length : (gint64)preview;
    }
    scene.cover = island_artwork_get(p->artwork, scene.media.art_url);
    if (!scene.cover)
        scene.cover_blur = NULL;
    if (scene.cover && p->cover_color)
        scene.accent = p->cover_color;
    if (!scene.cover || !p->cover_started)
        scene.previous_cover = NULL;
    scene.cover_progress = scene.previous_cover ?
        CLAMP((now - p->cover_started) / (double)COVER_FADE_US, 0., 1.) : 1.;
    if (p->synced_lyrics && p->lyrics && p->expanded && scene.page == PAGE_HOME &&
        scene.media.track_revision == p->lyrics_revision)
        scene.lyric = island_lyrics_line(p->lyrics, scene.media.position_us);
    scene.audio = display_audio(p, now);
    scene.audio_feedback = visible_feedback(p, scene.audio, now);
    return scene;
}

/* Rasterize at the fractional Wayland scale rather than letting the compositor
 * enlarge a 1x Cairo text bitmap. Keep input and layout in logical pixels. */
typedef struct {
    GtkWidget parent;
    Preview *preview;
} IslandCanvas;
typedef GtkWidgetClass IslandCanvasClass;
G_DEFINE_TYPE(IslandCanvas, island_canvas, GTK_TYPE_WIDGET)

static void compact_scene(const Preview *p, IslandScene *scene)
{
    /* Only the active output may show a banner, a private page or a live preview. */
    scene->app_name = scene->app_title = scene->app_body = NULL;
    scene->system_notice = scene->expanded_notice = NULL;
    scene->audio_feedback = ISLAND_AUDIO_FEEDBACK_NONE;
    scene->page = PAGE_HOME;
    scene->page_transition = scene->sources_open = FALSE;
    scene->page_progress = 1;
    scene->quick = NULL;
    scene->brightness_notice = FALSE;
    const gboolean playing = compact_playing(scene, scene->media);
    scene->music_progress = playing;
    scene_geometry(scene, compact_geometry(p, playing, 0));
}

/* Keep the horizontal origin for text rasterization. Include the shadow's 9 px
 * stroke radius, 2 px offset and a pixel for fractional-scale antialiasing. */
static graphene_rect_t paint_bounds(const IslandScene *scene, double factor, int w, int h)
{
    const double margin = scene->shadow ? SHADOW_PAD : 1;
    const int bottom = MIN(h, (int)ceil((scene->y + scene->height + margin) * factor));
    return GRAPHENE_RECT_INIT(0, 0, w, bottom);
}

static void canvas_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
    Preview *p = ((IslandCanvas *)widget)->preview;
    const gboolean overlay = p->notice_window && gtk_widget_get_visible(GTK_WIDGET(p->notice_window));
    const gboolean notice = p->notice_window && widget == gtk_window_get_child(p->notice_window);
    const gboolean satellite = widget != p->area && !notice;
    if (!notice && (satellite ? window_focus(p, GTK_WINDOW(gtk_widget_get_root(widget))) : p->focus)
        != ISLAND_FOCUS_NORMAL) {
        /* An empty snapshot can skip the surface commit, leaving the last
         * frame and input region on screen. Submit a transparent frame. */
        cairo_t *blank = gtk_snapshot_append_cairo(snapshot, &GRAPHENE_RECT_INIT(
            0, 0, gtk_widget_get_width(widget), gtk_widget_get_height(widget)));
        cairo_destroy(blank);
        return;
    }
    if (!satellite && overlay != notice)
        return;
    IslandScene scene = scene_now(p);
    if (!notice && p->spectrum_visible)
        memcpy(p->drawn_bands, scene.audio.spectrum, sizeof p->drawn_bands);
    if (notice && !scene.system_notice && !scene.app_name &&
        scene.audio_feedback == ISLAND_AUDIO_FEEDBACK_NONE)
        return;
    if (notice && p->focus != ISLAND_FOCUS_NORMAL) {
        scene.app_action = scene.banner_close = FALSE;
        scene_geometry(&scene, p->target);
    }
    GdkSurface *surface = gtk_native_get_surface(gtk_widget_get_native(widget));
    if (satellite) {
        compact_scene(p, &scene);
        cairo_region_t *region = scene_region(p, &scene);
        gdk_surface_set_input_region(surface, region);
        cairo_region_destroy(region);
    }
    const double scale = gdk_surface_get_scale(surface);
    const int w = ceil(gtk_widget_get_width(widget) * scale);
    const int h = ceil(gtk_widget_get_height(widget) * scale);
    gtk_snapshot_save(snapshot);
    gtk_snapshot_scale(snapshot, 1 / scale, 1 / scale);
    const graphene_rect_t bounds = paint_bounds(&scene, scale * zoom(p), w, h);
    cairo_t *cr = gtk_snapshot_append_cairo(snapshot, &bounds);
    cairo_scale(cr, scale * zoom(p), scale * zoom(p));
    island_view_draw(cr, &scene);
    cairo_destroy(cr);
    gtk_snapshot_restore(snapshot);
}

static void island_canvas_class_init(IslandCanvasClass *klass)
{
    klass->snapshot = canvas_snapshot;
    gtk_widget_class_set_css_name(klass, "drawingarea");
}

static void island_canvas_init(IslandCanvas *canvas)
{
    (void)canvas;
}

static cairo_surface_t *app_image(GtkWidget *widget, GIcon *icon, const char *theme_name)
{
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gtk_widget_get_display(widget));
    g_autoptr(GIcon) fallback = NULL;
    if (theme_name && (!icon || !gtk_icon_theme_has_gicon(theme, icon))) {
        fallback = g_themed_icon_new(theme_name);
        icon = fallback;
    }
    if (!icon || !gtk_icon_theme_has_gicon(theme, icon))
        return NULL;
    g_autoptr(GtkIconPaintable) paintable = gtk_icon_theme_lookup_by_gicon(
        theme, icon, 48, 1, GTK_TEXT_DIR_NONE, GTK_ICON_LOOKUP_PRELOAD);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(GDK_PAINTABLE(paintable), snapshot, 48, 48);
    g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
    if (!node)
        return NULL;
    cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 48, 48);
    cairo_t *cr = cairo_create(image);
    gsk_render_node_draw(node, cr);
    cairo_destroy(cr);
    return image;
}

static cairo_surface_t *application_icon(GtkWidget *widget, const char *entry, const char *theme_name)
{
    g_autoptr(GDesktopAppInfo) app = NULL;
    if (entry && *entry && strlen(entry) <= 255 && !strchr(entry, '/')) {
        g_autofree char *id = g_strconcat(entry, ".desktop", NULL);
        app = g_desktop_app_info_new(id);
    }
    return app_image(widget, app ? g_app_info_get_icon(G_APP_INFO(app)) : NULL, theme_name);
}

static void artwork_changed(gpointer data)
{
    Preview *p = data;
    cairo_surface_t *cover = island_artwork_get(p->artwork, p->cover_uri);
    g_clear_pointer(&p->scene.cover_blur, cairo_surface_destroy);
    if (cover && p->blur_enabled)
        p->scene.cover_blur = island_artwork_blur(cover);
    p->cover_color = cover && p->cover_accent ? island_artwork_accent(cover) : 0;
    if (cover && p->scene.previous_cover) {
        p->cover_started = g_get_monotonic_time();
        ensure_tick(p);
    }
    queue_compact_draw(p);
}

static void update_cover(Preview *p, const char *uri)
{
    if (g_strcmp0(p->cover_uri, uri) == 0)
        return;
    p->cover_started = 0;
    p->scene.cover_angle = 0;
    p->spin_frame = 0;
    p->spinning = FALSE;
    g_clear_pointer(&p->scene.previous_cover, cairo_surface_destroy);
    cairo_surface_t *old = island_artwork_get(p->artwork, p->cover_uri);
    if (old && !p->no_cover_transition && p->motion != MOTION_OFF &&
        uri && g_str_has_prefix(uri, "file:"))
        p->scene.previous_cover = cairo_surface_reference(old);
    g_free(p->cover_uri);
    p->cover_uri = g_strdup(uri);
    island_artwork_update(p->artwork, uri);
}

static void set_expanded(Preview *p, gboolean expanded);
static void open_compact(Preview *p);
static void open_from_hover(Preview *p);

static gboolean pointer_inside(const Preview *p)
{
    return p->pointer_present && island_view_contains(&p->scene, p->pointer_x, p->pointer_y);
}

static gboolean close_later(gpointer data)
{
    Preview *p = data;
    p->close_id = 0;
    if (p->expanded && !p->panel.drop_active && !p->exporting && !p->swiping &&
        p->drag_kind == DRAG_NONE && (p->smoke || !pointer_inside(p))) {
        if (!p->no_resume_page && !p->smoke) {
            p->resume_saved = TRUE;
            /* A timer can keep running without pulling the next hover into Time. */
            p->resume_page = p->scene.page == PAGE_TIME ? PAGE_HOME : p->scene.page;
            p->resume_sources = p->scene.sources_open;
        }
        set_expanded(p, FALSE);
        p->auto_closing = !p->smoke && p->motion != MOTION_OFF && p->scene.expansion > 0;
    }
    return G_SOURCE_REMOVE;
}

static void check_pointer(Preview *p)
{
    if (p->smoke || p->panel.drop_active || p->exporting || p->swiping || p->drag_kind != DRAG_NONE)
        return;
    if (pointer_inside(p)) {
        p->waiting_for_pointer = FALSE;
        g_clear_handle_id(&p->close_id, g_source_remove);
        if (p->auto_closing && p->scene.expansion > 0)
            open_from_hover(p);
    } else if (p->expanded && !p->waiting_for_pointer && !p->close_id) {
        p->close_id = g_timeout_add(p->close_delay_ms, close_later, p);
    }
}

static double mix(double start, double end, double t)
{
    return start + (end - start) * t;
}

static gboolean sample_spring(Preview *p, gint64 now)
{
    CapsuleSpring *s = &p->spring;
    const double elapsed = (now - s->sampled_at) / (double)G_USEC_PER_SEC;
    const gboolean opening = p->target.expansion != p->from.expansion
        ? p->target.expansion > p->from.expansion : p->target.height >= p->from.height;
    s->sampled_at = now;

    /* Open sideways first, close from the bottom first. Bounds match the
     * existing viewport, even when a gesture reverses the spring mid-flight. */
    const gboolean dynamic = p->scene.dynamic_motion;
    int width_done, height_done;
    if (dynamic && opening) {
        /* Leave a few transparent pixels for the spring to overshoot. */
        width_done = island_motion_bounce_step(&s->width, p->target.width,
            31, elapsed, .30, 160, viewport_width(&p->scene), p->interaction.damping);
        height_done = island_motion_bounce_step(&s->height, p->target.height,
            21, elapsed, .30, CLOCK_HEIGHT, MAX(VIEW_HEIGHT, p->target.height) + SPRING_PAD_Y,
            p->interaction.damping);
    } else {
        width_done = island_motion_step(&s->width, p->target.width,
            opening ? 28 : 23, elapsed, .30, 160, viewport_width(&p->scene));
        height_done = island_motion_step(&s->height, p->target.height,
            opening ? 23 : dynamic ? 35 : 29, elapsed, .30, CLOCK_HEIGHT,
            viewport_height(&p->scene));
    }
    const int radius_done = island_motion_step(&s->radius, p->target.radius,
        26, elapsed, .20, 0, MAX_CORNER_RADIUS);
    const int content_done = island_motion_step(&s->expansion, p->target.expansion,
        25, elapsed, .005, 0, 1);
    apply_geometry(p, (Geometry){ s->width.value, s->height.value,
                                  s->radius.value, s->expansion.value });
    if (dynamic) {
        const int music_done = island_motion_step(&s->music, p->music_target,
            30, elapsed, .005, 0, 1);
        p->scene.music_progress = s->music.value;
        if (!music_done)
            return FALSE;
    }
    return width_done && height_done && radius_done && content_done;
}

static gint64 page_duration(const Preview *p)
{
    return p->motion == MOTION_QUICK ? 120000 : 180000;
}

static void sample_page(Preview *p, gint64 now)
{
    const double t = CLAMP((now - p->page_started) / (double)page_duration(p), 0, 1);
    p->scene.page_progress = t;
    if (t >= 1) {
        p->page_started = 0;
        p->scene.page_transition = FALSE;
    }
}

static gboolean page_input_ready(const Preview *p)
{
    return !p->scene.page_transition || p->scene.page_progress >= .5;
}

static guint calendar_day_at(const Preview *p, double x, double y)
{
    return island_panel_day_at(&p->panel, x - p->scene.x - island_view_page_offset(&p->scene),
                               y - p->scene.y, p->scene.width);
}

static void sample_month(Preview *p, gint64 now)
{
    const double duration = p->motion == MOTION_QUICK ? 125000.0 : 220000.0;
    const double t = CLAMP((now - p->month_started) / duration, 0, 1);
    p->panel.slide_progress = t * t * (3 - 2 * t);
    if (t >= 1) {
        p->month_started = 0;
        p->panel.slide_direction = 0;
    }
    if (p->pointer_present && !p->no_button_hover)
        p->panel.hover_day = calendar_day_at(p, p->pointer_x, p->pointer_y);
}

static void update_cover_hover(Preview *p)
{
    if (!p->cover_zoom || p->motion == MOTION_OFF)
        return;
    double target = 0;
    if (p->pointer_present && p->expanded && !p->page_started &&
        p->scene.page == PAGE_HOME && p->drag_kind == DRAG_NONE) {
        const IslandScene scene = scene_now(p);
        target = island_view_cover_hit(&scene, p->pointer_x, p->pointer_y) ? 1 : 0;
    }
    if (target == p->zoom_target)
        return;
    p->zoom_target = target;
    p->zoom_from = p->scene.cover_hover;
    p->zoom_started = g_get_monotonic_time();
    ensure_tick(p);
}

static void update_button(Preview *p)
{
    update_cover_hover(p);
    if (p->no_button_hover)
        return;
    cairo_rectangle_t bounds = {0};
    if (p->pointer_present && p->expanded && p->scene.expansion >= .85 &&
        !p->page_started && !p->month_started && p->drag_kind == DRAG_NONE) {
        const IslandScene scene = scene_now(p);
        if (!island_view_button_at(&scene, p->pointer_x, p->pointer_y, &bounds))
            bounds = (cairo_rectangle_t){0};
    }
    const cairo_rectangle_t old = p->scene.hover_button;
    if (old.x == bounds.x && old.y == bounds.y &&
        old.width == bounds.width && old.height == bounds.height)
        return;
    if ((old.width > 0) != (bounds.width > 0))
        gtk_widget_set_cursor_from_name(p->area, bounds.width > 0 ? "pointer" : NULL);
    p->scene.hover_button = bounds;
    p->scene.button_press = 0;
    p->press_started = 0;
    gtk_widget_queue_draw(p->area);
}

static void sample_press(Preview *p, gint64 now)
{
    const double t = CLAMP((now - p->press_started) / 150000., 0., 1.);
    p->scene.button_press = (1 - t) * (1 - t);
    if (t >= 1)
        p->press_started = 0;
}

static void sample_slider(Preview *p, gint64 now)
{
    const double duration = p->motion == MOTION_QUICK ? 100000.0 : 160000.0;
    const double t = p->motion == MOTION_OFF ? 1 :
        CLAMP((now - p->slider_started) / duration, 0.0, 1.0);
    p->scene.slider_progress = mix(p->slider_from, p->slider_target ? 1 : 0, t * t * (3 - 2 * t));
    if (t >= 1) {
        p->slider_started = 0;
        p->scene.slider_kind = p->slider_target;
    }
}

static void update_slider(Preview *p)
{
    if (!p->scene.auto_sliders)
        return;
    int target = 0;
    if (p->expanded && page_input_ready(p) && p->scene.page == PAGE_HOME &&
        !p->scene.sources_open) {
        if (p->drag_kind == DRAG_VOLUME || p->drag_kind == DRAG_BRIGHTNESS)
            target = p->drag_kind == DRAG_VOLUME ? 1 : 2;
        else if (p->pointer_present && p->drag_kind == DRAG_NONE) {
            /* Slider geometry needs only device presence and the media row. */
            IslandScene scene = p->scene;
            scene.audio = island_audio_snapshot(p->audio);
            scene.media = media_snapshot(p);
            target = island_view_slider_hover(&scene, p->pointer_x, p->pointer_y);
            if (target)
                p->context_slider = 0;
            else if ((p->context_slider == 1 && scene.audio.has_output) ||
                     (p->context_slider == 2 && scene.has_brightness))
                target = p->context_slider;
        }
    }
    if (p->slider_target == target)
        return;
    if (target && target != p->scene.slider_kind) {
        p->scene.slider_kind = target;
        p->scene.slider_progress = 0;
    }
    p->slider_target = target;
    p->slider_from = p->scene.slider_progress;
    p->slider_started = g_get_monotonic_time();
    if (p->motion == MOTION_OFF)
        sample_slider(p, p->slider_started);
    else
        ensure_tick(p);
    gtk_widget_queue_draw(p->area);
}

static gboolean sample_cover_effects(Preview *p, gint64 now)
{
    gboolean redraw = FALSE;
    if (p->zoom_started) {
        double t = CLAMP((now - p->zoom_started) / 160000., 0., 1.);
        p->scene.cover_hover = mix(p->zoom_from, p->zoom_target, t * t * (3 - 2 * t));
        if (t >= 1)
            p->zoom_started = 0;
        redraw = TRUE;
    }
    if (p->spinning) {
        if (!p->spin_frame)
            p->spin_frame = now;
        if (now - p->spin_frame >= SPECTRUM_FRAME_US) {
            p->scene.cover_angle = fmod(p->scene.cover_angle +
                (now - p->spin_frame) * (2 * G_PI / 12000000.), 2 * G_PI);
            p->spin_frame = now;
            redraw = TRUE;
        }
    }
    return redraw;
}

static gboolean bands_changed(const Preview *p, const IslandAudioSnapshot *audio)
{
    return memcmp(p->drawn_bands, audio->spectrum, sizeof p->drawn_bands) != 0;
}

static gboolean tick(GtkWidget *widget, GdkFrameClock *frame_clock, gpointer data)
{
    (void)widget;
    Preview *p = data;
    gboolean redraw = p->scene.demo_media;
    if (p->gauge_started) {
        sample_gauges(p, g_get_monotonic_time());
        redraw = TRUE;
    }
    if (p->zoom_started || p->spinning)
        redraw |= sample_cover_effects(p, g_get_monotonic_time());
    if (p->press_started) {
        sample_press(p, g_get_monotonic_time());
        redraw = TRUE;
    }
    if (p->slider_started) {
        sample_slider(p, g_get_monotonic_time());
        redraw = TRUE;
    }
    if (p->cover_started) {
        redraw = TRUE;
        if (g_get_monotonic_time() - p->cover_started >= COVER_FADE_US) {
            p->cover_started = 0;
            g_clear_pointer(&p->scene.previous_cover, cairo_surface_destroy);
        }
    }
    if (p->page_started) {
        sample_page(p, g_get_monotonic_time());
        if (!p->page_started) {
            if (p->pointer_present && !p->no_button_hover && p->scene.page == PAGE_CALENDAR)
                p->panel.hover_day = calendar_day_at(p, p->pointer_x, p->pointer_y);
            update_slider(p);
            update_button(p);
        }
        redraw = TRUE;
    }
    if (p->month_started) {
        sample_month(p, g_get_monotonic_time());
        if (!p->month_started)
            update_button(p);
        redraw = TRUE;
    }
    if (p->animation_started) {
        const gint64 now = g_get_monotonic_time();
        gboolean settled;
        if (p->scene.elastic_motion) {
            settled = sample_spring(p, now);
        } else {
            const double t = p->duration_us > 0
                ? CLAMP((now - p->animation_started) / p->duration_us, 0, 1) : 1;
            const double eased = t * t * (3 - 2 * t);
            apply_geometry(p, (Geometry){
                mix(p->from.width, p->target.width, eased),
                mix(p->from.height, p->target.height, eased),
                mix(p->from.radius, p->target.radius, eased),
                mix(p->from.expansion, p->target.expansion, eased),
            });
            settled = t >= 1;
        }
        update_input_region(p);
        redraw = TRUE;
        if (settled) {
            p->animation_started = 0;
            p->auto_closing = FALSE;
            if (p->smoke && p->expanded) {
                g_print("smoke: expanded\n");
                p->close_id = g_timeout_add(p->close_delay_ms, close_later, p);
            } else if (p->smoke) {
                g_print("smoke: collapsed\n");
                p->smoke_complete = TRUE;
                g_main_loop_quit(p->loop);
            }
        }
        check_pointer(p);
        if (settled) {
            update_slider(p);
            update_button(p);
        }
    }
    if (p->spectrum_visible) {
        const gint64 frame_time = gdk_frame_clock_get_frame_time(frame_clock);
        if (!p->next_spectrum_draw)
            p->next_spectrum_draw = frame_time;
        if (frame_time >= p->next_spectrum_draw) {
            /* Keep the cadence across varying refresh rates without catch-up draws. */
            const gint64 late = frame_time - p->next_spectrum_draw;
            p->next_spectrum_draw = frame_time + SPECTRUM_FRAME_US - late % SPECTRUM_FRAME_US;
            const IslandAudioSnapshot audio = display_audio(p, frame_time);
            redraw |= bands_changed(p, &audio);
        }
    }
    if (redraw) {
        queue_compact_draw(p);
        if (p->notice_window && gtk_widget_get_visible(GTK_WIDGET(p->notice_window)))
            gtk_widget_queue_draw(gtk_window_get_child(p->notice_window));
    }
    if (p->gauge_started || p->press_started || p->slider_started || p->animation_started ||
        p->page_started || p->month_started || p->cover_started ||
        p->scene.demo_media || p->spectrum_visible || p->zoom_started || p->spinning)
        return G_SOURCE_CONTINUE;
    p->tick_id = 0;
    return G_SOURCE_REMOVE;
}

static void ensure_tick(Preview *p)
{
    if (!p->tick_id)
        p->tick_id = gtk_widget_add_tick_callback(p->area, tick, p, NULL);
}

static void notice_realized(GtkWidget *widget, gpointer data)
{
    (void)data;
    cairo_region_t *empty = cairo_region_create();
    gdk_surface_set_input_region(gtk_native_get_surface(GTK_NATIVE(widget)), empty);
    cairo_region_destroy(empty);
}

/* Hyprland can leave a TOP surface visible above fullscreen after a round trip
 * through OVERLAY. Keep the original reservation and input on TOP instead. */
static GtkWindow *create_notice_window(Preview *p)
{
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    gtk_widget_add_css_class(GTK_WIDGET(window), "dynamic-island-preview");
    gtk_window_set_decorated(window, FALSE);
    gtk_window_set_resizable(window, FALSE);
    gtk_layer_init_for_window(window);
    gtk_layer_set_namespace(window, "orbit-notice");
    gtk_layer_set_layer(window, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode(window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_exclusive_zone(window, -1);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_margin(window, GTK_LAYER_SHELL_EDGE_TOP,
                         gtk_layer_get_margin(p->window, GTK_LAYER_SHELL_EDGE_TOP));
    GdkMonitor *monitor = gtk_layer_get_monitor(p->window);
    if (monitor)
        gtk_layer_set_monitor(window, monitor);
    IslandCanvas *canvas = g_object_new(island_canvas_get_type(), NULL);
    canvas->preview = p;
    const int pad = p->scene.shadow ? SHADOW_PAD : 0;
    gtk_widget_set_size_request(GTK_WIDGET(canvas), ceil((viewport_width(&p->scene) + 2 * pad) * zoom(p)),
                                ceil((86 + pad) * zoom(p)));
    gtk_window_set_child(window, GTK_WIDGET(canvas));
    g_signal_connect(window, "realize", G_CALLBACK(notice_realized), NULL);
    return window;
}

static void sync_notice_layer(Preview *p)
{
    if (!p->window)
        return;
    /* The compact overlay cannot contain an expanded frame. Keep the
     * closing animation on the main surface until it has collapsed. */
    const gboolean show = !p->no_fullscreen_alerts && !p->expanded && p->scene.expansion == 0 &&
        (p->feedback != ISLAND_AUDIO_FEEDBACK_NONE || p->scene.system_notice ||
         (p->focus != ISLAND_FOCUS_NORMAL && p->scene.app_name && alert_allowed(p, ALERT_APPS)));
    if (show && !p->notice_window)
        p->notice_window = create_notice_window(p);
    if (!p->notice_window)
        return;
    if (gtk_widget_get_visible(GTK_WIDGET(p->notice_window)) != show) {
        gtk_widget_set_visible(GTK_WIDGET(p->notice_window), show);
        gtk_widget_queue_draw(p->area);
    }
    if (show)
        gtk_widget_queue_draw(gtk_window_get_child(p->notice_window));
}

static void display_message(Preview *p, const IslandMessage *message, gint64 now);
static void clear_notice(Preview *p);

#ifdef ORBIT_RUST_ENTRY
static void sync_compact_display(Preview *p, IslandMediaSnapshot media)
{
    /* Focus/DND determine which content can be shown without changing pin intent. */
    const guint32 available = display_available(p, media);
    const gint64 now = g_get_monotonic_time();
    const int kind = p->focus == ISLAND_FOCUS_NORMAL ?
        orbit_display_effective(&p->display, available, now) :
        ORBIT_DISPLAY_AUTO;
    const int mode = kind == ORBIT_DISPLAY_AUTO ? ORBIT_DISPLAY_MODE_AUTO : p->display.mode;
    gboolean changed = p->scene.display_kind != kind || p->scene.display_mode != mode ||
        p->scene.display_available != available || p->scene.display_selected != p->display.selected ||
        p->scene.display_intent_mode != p->display.mode;
    p->scene.display_available = available;
    p->scene.display_selected = p->display.selected;
    p->scene.display_intent_mode = p->display.mode;
    p->scene.display_kind = kind;
    p->scene.display_mode = mode;
    if (kind != ORBIT_DISPLAY_AUTO && !p->expanded) {
        if (p->banner_id)
            display_message(p, NULL, 0); /* Hide the presentation, not the live action. */
        if (p->scene.system_notice && p->notice_kind == EVENT_PLAYBACK)
            clear_notice(p);
    }
    const gboolean metrics_visible = kind == ORBIT_DISPLAY_PERFORMANCE &&
        (p->expanded ? p->scene.page == PAGE_HOME && !p->scene.sources_open :
         !p->scene.system_notice && p->feedback == ISLAND_AUDIO_FEEDBACK_NONE);
    if (!metrics_visible || p->expanded) {
        p->gauge_started = 0;
        p->scene.display_gauges_animated = FALSE;
    }
    const guint32 allowed = kind == ORBIT_DISPLAY_PERFORMANCE ? display_metric_mask(p) : 0;
    const guint32 sampled = metrics_visible ? allowed & ~METRICS_GPU : 0;
    if (!sampled) {
        g_clear_pointer(&p->display_metrics, island_controls_free);
    } else if (!island_controls_matches(p->display_metrics, 0, sampled)) {
        g_clear_pointer(&p->display_metrics, island_controls_free);
        p->display_metrics = island_controls_new(0, sampled);
        changed = TRUE;
        p->gauge_started = 0;
        p->scene.display_gauges_animated = FALSE;
        p->scene.display_cpu = p->scene.display_ram = p->scene.display_temp = -1;
        update_display_metrics(p);
    }
    if (metrics_visible) {
        if (!sampled && (p->scene.display_cpu >= 0 || p->scene.display_ram >= 0 ||
                         p->scene.display_temp >= 0)) {
            set_gauge_targets(p, -1, -1);
            p->scene.display_temp = -1;
            changed = TRUE;
        }
    }
    /* Other outputs can show a compact card while the active one is open
     * on another page. Expire the shared cache without starting a sampler. */
    const int gpu = cached_display_gpu(p->scene.quick, allowed, now);
    if (gpu != p->scene.display_gpu) {
        p->scene.display_gpu = gpu;
        changed = TRUE;
    }
    if (changed)
        queue_compact_draw(p); /* Clock, timer and summaries can have the same size. */
}
#endif

static void retarget_geometry(Preview *p, IslandMediaSnapshot media, double duration_us)
{
#ifdef ORBIT_RUST_ENTRY
    sync_compact_display(p, media);
#endif
    /* A notice can replace playing media without changing the capsule size. */
    sync_notice_layer(p);
    const Geometry target = target_geometry(p, media);
    const gboolean music = compact_playing(&p->scene, media);
    if (target.width == p->target.width && target.height == p->target.height &&
        target.radius == p->target.radius && target.expansion == p->target.expansion &&
        (!p->scene.dynamic_motion || music == p->music_target))
        return;

    p->music_target = music;
    /* Keep the velocity of a running spring when its destination changes. */
    if (p->scene.elastic_motion && !p->animation_started)
        p->spring = (CapsuleSpring){
            .width = {p->scene.width, 0}, .height = {p->scene.height, 0},
            .radius = {p->scene.radius, 0}, .expansion = {p->scene.expansion, 0},
            .music = {p->scene.music_progress, 0},
        };
    p->from = (Geometry){ p->scene.width, p->scene.height, p->scene.radius,
                          p->scene.expansion };
    p->target = target;
    p->duration_us = p->motion == MOTION_OFF ? 0 : duration_us;
    p->animation_started = g_get_monotonic_time();
    p->spring.sampled_at = p->animation_started;
    ensure_tick(p);
}

static void present_notice(Preview *p, const IslandEvent *event, gint64 now)
{
    const int brightness = event->brightness;
    g_strlcpy(p->notice, event->label, sizeof p->notice);
    p->notice_kind = event->kind;
    p->notice_source = event->source;
    p->notice_started = now;
    p->notice_timer = event->timer;
    p->notice_until = now + (brightness >= 0 ? 1200000 : 2000000);
    if (island_event_priority(event->kind) < 2) {
        if (!p->status_burst_started || now >= p->status_end + G_USEC_PER_SEC)
            p->status_burst_started = now;
        p->notice_until = MIN(p->notice_until, p->status_burst_started + 4 * G_USEC_PER_SEC);
        p->status_end = p->notice_until;
    }
    if (p->expanded) {
        p->scene.expanded_notice = p->notice;
        gtk_widget_queue_draw(p->area);
        return;
    }
    p->preview_hover = FALSE;
    g_clear_handle_id(&p->hover_id, g_source_remove);
    if (p->banner_id)
        display_message(p, NULL, 0);
    p->scene.system_notice = p->notice;
    p->scene.brightness_notice = brightness >= 0;
    p->scene.brightness_percent = brightness;
    retarget_geometry(p, media_snapshot(p), 180000);
    gtk_widget_queue_draw(p->area);
}

static gboolean notice_blocked(const Preview *p)
{
    return p->drag_kind != DRAG_NONE || p->panel.drop_active || p->exporting || p->swiping ||
        (!p->expanded && (p->scene.expansion > 0 || p->feedback != ISLAND_AUDIO_FEEDBACK_NONE));
}

static gboolean notice_active(const Preview *p)
{
    return p->scene.system_notice || p->scene.expanded_notice;
}

static void clear_notice(Preview *p)
{
    p->scene.expanded_notice = p->scene.system_notice = NULL;
    p->scene.brightness_notice = FALSE;
    gtk_widget_queue_draw(p->area);
}

static void cancel_notice(Preview *p, IslandEventKind kind, guint64 source)
{
    island_events_cancel(&p->events, kind, source);
    if (notice_active(p) && kind == p->notice_kind && source == p->notice_source)
        clear_notice(p);
}

static void cancel_sensor_notices(Preview *p, IslandEventKind kind)
{
    guint kept = 0;
    for (guint i = 0; i < p->events.count; ++i)
        if (p->events.items[i].kind != kind)
            p->events.items[kept++] = p->events.items[i];
    p->events.count = kept;
    if (notice_active(p) && p->notice_kind == kind)
        clear_notice(p);
}

static void dispatch_notice(Preview *p, gint64 now)
{
    if (notice_active(p) && now >= p->notice_until)
        clear_notice(p);
    if (!p->events.count || notice_blocked(p))
        return;
    const int rank = island_event_priority(p->events.items[0].kind);
    /* Even different sources can otherwise keep the capsule busy forever.
     * Let normal content return for a second. Alerts skip this limit. */
    if (rank < 2 && p->status_burst_started && now < p->status_end + G_USEC_PER_SEC &&
        now - p->status_burst_started >= 3500000)
        return;
    IslandEvent next;
    if (notice_active(p)) {
        /* Resume interrupted deadlines, not obsolete status feedback. */
        if (rank < 2 || rank <= island_event_priority(p->notice_kind))
            return;
        if (!island_events_pop(&p->events, &next, now))
            return;
        if (p->notice_timer || p->notice_kind == EVENT_LOW_BATTERY) {
            IslandEvent interrupted = {.kind = p->notice_kind,
                .timer = p->notice_timer, .brightness = -1, .interrupted = TRUE};
            g_strlcpy(interrupted.label, p->notice, sizeof interrupted.label);
            island_events_push(&p->events, &interrupted, now);
        }
        clear_notice(p);
    } else if (!island_events_pop(&p->events, &next, now))
        return;
    present_notice(p, &next, now);
}

static void submit_source_notice(Preview *p, IslandEventKind kind, guint64 source,
                                 const char *label, int timer, int brightness, gboolean immediate)
{
    if (!alert_allowed(p, event_group(kind)))
        return;
    if (kind == EVENT_PLAYBACK && !p->expanded && p->scene.display_kind != ORBIT_DISPLAY_AUTO)
        return;
    const gint64 now = island_events_now();
    if (notice_active(p) && now >= p->notice_until)
        clear_notice(p);
    if (island_event_priority(kind) >= 2) {
        p->feedback = ISLAND_AUDIO_FEEDBACK_NONE;
        p->feedback_until = 0;
    }
    IslandEvent event = { .kind = kind, .source = source, .timer = timer, .brightness = brightness };
    if (brightness >= 0 && p->expanded)
        g_snprintf(event.label, sizeof event.label, "%s · %d%%", label, brightness);
    else
        g_strlcpy(event.label, label, sizeof event.label);
    const gboolean same = notice_active(p) && kind == p->notice_kind &&
        source == p->notice_source && island_event_replaces(kind);
    if (kind == EVENT_PLAYBACK) {
        event.immediate = immediate;
        island_events_cancel(&p->events, kind, source);
    }
    if (same) {
        island_events_cancel(&p->events, kind, source);
        if (g_str_equal(p->notice, event.label) &&
            (brightness < 0 || brightness == p->scene.brightness_percent))
            return;
        const gint64 start = p->notice_started;
        clear_notice(p);
        if (!notice_blocked(p) && (!island_event_delay(kind) || event.immediate)) {
            present_notice(p, &event, now);
            p->notice_started = start;
            p->notice_until = MIN(p->notice_until, start + 3 * G_USEC_PER_SEC);
            if (island_event_priority(kind) < 2)
                p->status_end = p->notice_until;
            return;
        }
    }
    island_events_push(&p->events, &event, now);
    dispatch_notice(p, now);
}

static void submit_notice(Preview *p, IslandEventKind kind, const char *label, int timer, int brightness)
{
    submit_source_notice(p, kind, 0, label, timer, brightness, FALSE);
}

static void queue_notice(Preview *p, IslandEventKind kind, const char *label)
{
    submit_notice(p, kind, label, 0, -1);
}

static void show_notice(Preview *p, const char *label, int brightness)
{
    submit_notice(p, brightness >= 0 ? EVENT_BRIGHTNESS : EVENT_GENERAL, label, 0, brightness);
}

static void capture_changes(Preview *p, guint before, guint after)
{
    const guint changed = before ^ after;
    if (!p->no_camera_alerts && (changed & ISLAND_PRIVACY_CAMERA))
        queue_notice(p, EVENT_CAMERA, after & ISLAND_PRIVACY_CAMERA ? "Camera · Đang dùng" : "Camera · Đã tắt");
    if (!p->no_capture_alerts && (changed & ISLAND_PRIVACY_MIC))
        queue_notice(p, EVENT_MIC_USE, after & ISLAND_PRIVACY_MIC ? "Đang dùng mic" : "Đã ngừng dùng mic");
    if (!p->no_sharing_alerts && (changed & ISLAND_PRIVACY_SCREEN))
        queue_notice(p, EVENT_SHARING, after & ISLAND_PRIVACY_SCREEN ? "Đang chia sẻ màn hình" : "Đã dừng chia sẻ");
}

static void privacy_changed(guint mask, gpointer data)
{
    Preview *p = data;
    if (p->privacy_ready)
        capture_changes(p, p->capture_mask | p->local_capture, mask | p->local_capture);
    p->capture_mask = mask;
    p->privacy_ready = TRUE;
}

static void privacy_lost(gpointer data)
{
    Preview *p = data;
    p->privacy_ready = FALSE;
    p->capture_mask = 0;
    if (!(p->local_capture & ISLAND_PRIVACY_CAMERA))
        cancel_notice(p, EVENT_CAMERA, 0);
    if (!(p->local_capture & ISLAND_PRIVACY_MIC))
        cancel_notice(p, EVENT_MIC_USE, 0);
    cancel_notice(p, EVENT_SHARING, 0);
    retarget_geometry(p, media_snapshot(p), 180000);
}

static void local_capture_changed(Preview *p)
{
    const IslandQuick *q = &p->tools.view;
    /* V4L2 bypasses PipeWire. Wait for a frame before announcing success;
     * retain the camera state across preview/recording handovers. */
    guint mask = q->camera_on && (q->frame || (p->local_capture & ISLAND_PRIVACY_CAMERA &&
        (p->tools.camera || q->finalizing))) ? ISLAND_PRIVACY_CAMERA : 0;
    if (q->recording && q->video_mic && p->tools.camera && island_camera_mic_enabled(p->tools.camera))
        mask |= ISLAND_PRIVACY_MIC;
    capture_changes(p, p->capture_mask | p->local_capture, p->capture_mask | mask);
    p->local_capture = mask;
}

static void radio_notice(IslandRadioEvent kind, const char *label, guint64 source, gpointer data)
{
    static const IslandEventKind types[] = {
        [ISLAND_RADIO_WIFI] = EVENT_WIFI, [ISLAND_RADIO_BLUETOOTH] = EVENT_BLUETOOTH,
        [ISLAND_RADIO_HEADSET] = EVENT_HEADSET, [ISLAND_RADIO_WIFI_POWER] = EVENT_WIFI_POWER,
        [ISLAND_RADIO_BLUETOOTH_POWER] = EVENT_BT_POWER
    };
    Preview *p = data;
    const IslandEventKind type = types[kind];
    if (!label) {
        cancel_notice(p, type, source);
        return;
    }
    const IslandEvent *pending = island_events_find(&p->events, type, source);
    if ((type == EVENT_WIFI || type == EVENT_BLUETOOTH) && pending &&
        island_events_now() < pending->ready && !g_str_equal(pending->label, label)) {
        /* Two opposite edges inside the settling window restore the baseline. */
        island_events_cancel(&p->events, type, source);
        return;
    }
    submit_source_notice(p, type, source, label, 0, -1, FALSE);
}

#define PROFILE_NAME "org.freedesktop.UPower.PowerProfiles"
#define PROFILE_PATH "/org/freedesktop/UPower/PowerProfiles"

static void profile_changed(GDBusConnection *bus, const char *sender, const char *path,
                            const char *iface, const char *signal, GVariant *params, gpointer data)
{
    (void)bus; (void)sender; (void)path; (void)iface; (void)signal;
    if (!g_variant_is_of_type(params, G_VARIANT_TYPE("(sa{sv}as)")))
        return;
    g_autoptr(GVariant) changes = g_variant_get_child_value(params, 1);
    const char *profile;
    if (!g_variant_lookup(changes, "ActiveProfile", "&s", &profile))
        return;
    const char *label = g_str_equal(profile, "performance") ? "Nguồn · Hiệu năng" :
                        g_str_equal(profile, "balanced") ? "Nguồn · Cân bằng" :
                        g_str_equal(profile, "power-saver") ? "Nguồn · Tiết kiệm" : NULL;
    if (label)
        queue_notice(data, EVENT_PROFILE, label);
}

static void clear_profile_signal(Preview *p)
{
    if (p->profile_signal) {
        g_dbus_connection_signal_unsubscribe(p->profile_bus, p->profile_signal);
        p->profile_signal = 0;
    }
    g_clear_object(&p->profile_bus);
}

static void profile_vanished(GDBusConnection *bus, const char *name, gpointer data)
{
    (void)bus;
    (void)name;
    clear_profile_signal(data);
}

static void profile_appeared(GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
    (void)name;
    Preview *p = data;
    clear_profile_signal(p);
    p->profile_bus = g_object_ref(bus);
    p->profile_signal = g_dbus_connection_signal_subscribe(bus,
        owner, "org.freedesktop.DBus.Properties", "PropertiesChanged", PROFILE_PATH,
        PROFILE_NAME, G_DBUS_SIGNAL_FLAGS_NONE, profile_changed, p, NULL);
}

enum { INPUT_PAIR_MS = 180 };

static void input_method_changed(const char *id, gpointer data)
{
    Preview *p = data;
    p->last_im_change = g_get_monotonic_time();
    g_clear_handle_id(&p->layout_delay, g_source_remove);
    char label[96];
    if (g_str_equal(id, "unikey"))
        g_strlcpy(label, "VI · UniKey", sizeof label);
    else if (g_str_equal(id, "keyboard-us"))
        g_strlcpy(label, "EN · US", sizeof label);
    else
        g_snprintf(label, sizeof label, "Bộ gõ · %.32s", id);
    queue_notice(p, EVENT_INPUT_METHOD, label);
}

#if GTK_CHECK_VERSION(4, 18, 0)
static gboolean publish_layout(gpointer data)
{
    Preview *p = data;
    p->layout_delay = 0;
    queue_notice(p, EVENT_LAYOUT, p->layout_label);
    return G_SOURCE_REMOVE;
}

static void layout_notice(Preview *p, const char *name, gboolean pair_with_im)
{
    /* GTK and Fcitx can report the same switch in either order. Give the
     * confirmed input method precedence without hiding independent layouts. */
    if (p->last_im_change && g_get_monotonic_time() - p->last_im_change < INPUT_PAIR_MS * 1000)
        return;
    g_snprintf(p->layout_label, sizeof p->layout_label, "Phím · %s", name);
    g_clear_handle_id(&p->layout_delay, g_source_remove);
    if (pair_with_im)
        p->layout_delay = g_timeout_add(INPUT_PAIR_MS, publish_layout, p);
    else
        publish_layout(p);
}

static void layout_changed(GdkDevice *keyboard, GParamSpec *pspec, gpointer data)
{
    (void)pspec;
    const int index = gdk_device_get_active_layout_index(keyboard);
    g_auto(GStrv) names = gdk_device_get_layout_names(keyboard);
    if (names && index >= 0 && (guint)index < g_strv_length(names) && *names[index]) {
        g_autofree char *name = g_utf8_substring(names[index], 0, MIN(24, g_utf8_strlen(names[index], -1)));
        Preview *p = data;
        layout_notice(p, name, p->fcitx != NULL);
    }
}
#endif

static void background_volume(double volume, gpointer data)
{
    char label[48];
    g_snprintf(label, sizeof label, "Phát nền · %.0f%%", CLAMP(volume, 0, 10) * 100);
    queue_notice(data, EVENT_BG_VOLUME, label);
}

static void media_notice_at(Preview *p, IslandMediaSnapshot m, gint64 now)
{
    const gboolean direct = now < p->playback_command_until && m.has_player &&
        g_strcmp0(m.player_id, p->playback.player_id) == 0 &&
        (p->track_command ? m.track_revision != p->playback.track_revision &&
                            m.playing == p->playback.playing : m.playing != p->playback.playing);
    const gboolean was_playing = p->playback.playing;
    const gboolean had_player = p->playback.has_player;
    const gboolean switched = m.has_player && (!p->playback.has_player || p->last_track != m.track_revision);
    const IslandPlaybackEvent event = island_playback_update(&p->playback, m, now, direct);
    const int level = m.has_volume ? (int)round(CLAMP(m.volume, 0, 10) * 100) : 0;
    if (p->had_volume && (switched || !m.has_player || !m.has_volume))
        cancel_notice(p, EVENT_VOLUME, 0);
    if (event != PLAYBACK_NONE) {
        p->playback_command_until = 0;
        if (!p->no_media_alerts) {
            /* Confirmed pauses and stops already waited for their deadline. */
            const char *label = event == PLAYBACK_STOP ? "Đã dừng phát" :
                event == PLAYBACK_PAUSE ? "Đã tạm dừng" :
                event == PLAYBACK_TRACK ? "Đã chuyển bài" : "Đang phát";
            submit_source_notice(p, EVENT_PLAYBACK, 0, label, 0, -1,
                                 direct || event != PLAYBACK_PLAY);
        }
    } else if (was_playing != p->playback.playing || had_player != p->playback.has_player) {
        /* A suppressed duplicate must not leave an obsolete stop or play visible. */
        cancel_notice(p, EVENT_PLAYBACK, 0);
    } else if (!p->no_media_volume && !switched && m.has_player && m.has_volume &&
               p->had_volume && level != p->last_volume) {
        char label[48];
        g_snprintf(label, sizeof label, "Trình phát · %d%%", level);
        queue_notice(p, EVENT_VOLUME, label);
    }
    p->last_track = m.track_revision;
    p->had_volume = m.has_volume;
    p->last_volume = level;
}

static void media_notice(Preview *p, IslandMediaSnapshot m)
{
    media_notice_at(p, m, island_events_now());
}

static void configure_media_volume(Preview *p, gboolean disabled)
{
    p->no_media_volume = disabled;
    if (p->media)
        island_media_watch_background_volume(p->media, disabled ? NULL : background_volume,
                                             disabled ? NULL : p);
    if (disabled) {
        cancel_notice(p, EVENT_VOLUME, 0);
        cancel_notice(p, EVENT_BG_VOLUME, 0);
    } else {
        /* Do not report a volume difference observed while alerts were disabled. */
        const IslandMediaSnapshot m = live_media_snapshot(p);
        p->had_volume = m.has_volume;
        p->last_volume = m.has_volume ? (int)round(CLAMP(m.volume, 0, 10) * 100) : 0;
    }
}

static void sync_screen(Preview *p)
{
    int level = 0;
    const char *name = island_sensors_backlight(&p->sensors, &level);
    /* brightnessctl treats --device as a glob. Only target the exact panel
     * that provided the reading, never a wildcard or a keyboard backlight. */
    if (!p->brightnessctl || (name && strpbrk(name, "*?[]\\")))
        name = NULL;
    if (!name)
        level = 0;
    if (g_strcmp0(name, p->screen_device)) {
        g_clear_handle_id(&p->screen_write_id, g_source_remove);
        if (p->drag_kind == DRAG_BRIGHTNESS)
            p->drag_kind = DRAG_NONE;
        g_free(p->screen_device);
        p->screen_device = g_strdup(name);
    }
    if (name && (p->screen_child_id || p->screen_write_id || p->drag_kind == DRAG_BRIGHTNESS))
        return;
    if (p->scene.has_brightness != (name != NULL) || p->scene.screen_percent != level) {
        p->scene.has_brightness = name != NULL;
        p->scene.screen_percent = level;
        if (p->expanded)
            gtk_widget_queue_draw(p->area);
    }
}

static void screen_written(GPid pid, int status, gpointer data)
{
    Preview *p = data;
    p->screen_child_id = 0;
    g_spawn_close_pid(pid);
    if (!g_spawn_check_wait_status(status, NULL)) {
        g_clear_handle_id(&p->screen_write_id, g_source_remove);
        g_printerr("Orbit: brightnessctl failed; check backlight permissions.\n");
        sync_screen(p);
    }
}

/* Coalesce pointer motion and serialize writes so a slow command cannot
 * override the last level selected on button release. */
static gboolean write_screen(gpointer data)
{
    Preview *p = data;
    if (p->screen_child_id)
        return G_SOURCE_CONTINUE;
    p->screen_write_id = 0;
    if (!p->brightnessctl || !p->screen_device)
        return G_SOURCE_REMOVE;
    char percent[8];
    g_snprintf(percent, sizeof percent, "%d%%", p->scene.screen_percent);
    char *argv[] = {p->brightnessctl, "-q", "-c", "backlight", "-d",
                    p->screen_device, "set", percent, NULL};
    GPid pid;
    g_autoptr(GError) error = NULL;
    if (g_spawn_async(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD,
                      NULL, NULL, &pid, &error)) {
        p->screen_child_id = g_child_watch_add(pid, screen_written, p);
    } else {
        g_printerr("Orbit: %s\n", error->message);
        sync_screen(p);
    }
    return G_SOURCE_REMOVE;
}

static void set_screen(Preview *p, int percent)
{
    percent = CLAMP(percent, 1, 100);
    if (!p->expanded || !p->scene.has_brightness || !p->brightnessctl ||
        !p->screen_device || percent == p->scene.screen_percent)
        return;
    p->scene.screen_percent = percent;
    gtk_widget_queue_draw(p->area);
    if (!p->screen_write_id)
        p->screen_write_id = g_timeout_add(50, write_screen, p);
}

static void sample_sensors(Preview *p, const char *backlight_root, const char *led_root)
{
    if (!p->no_brightness || p->brightnessctl) {
        const int level = island_sensors_brightness(&p->sensors, backlight_root);
        if (p->brightnessctl)
            sync_screen(p);
        if (!p->no_brightness && level >= 0)
            show_notice(p, "Độ sáng", level);
    }
    if (!p->no_caps) {
        const int caps = island_sensors_caps(&p->sensors, led_root);
        if (caps >= 0)
            queue_notice(p, EVENT_CAPS, caps ? "Caps Lock · Bật" : "Caps Lock · Tắt");
    }
    if (!p->no_extra_locks) {
        int num = island_sensors_num(&p->sensors, led_root);
        int scroll = island_sensors_scroll(&p->sensors, led_root);
        if (num >= 0)
            queue_notice(p, EVENT_NUM, num ? "Num Lock · Bật" : "Num Lock · Tắt");
        if (scroll >= 0)
            queue_notice(p, EVENT_SCROLL, scroll ? "Scroll Lock · Bật" : "Scroll Lock · Tắt");
    }
    if (!p->no_keyboard_light) {
        int level = island_sensors_keyboard(&p->sensors, led_root);
        if (level >= 0) {
            char label[48];
            g_snprintf(label, sizeof label, "Đèn phím · %d%%", level);
            queue_notice(p, EVENT_KEY_LIGHT, label);
        }
    }
}

static gboolean check_sensors(gpointer data)
{
    sample_sensors(data, NULL, NULL);
    return G_SOURCE_CONTINUE;
}

static void sync_polled_sensors(Preview *p, gboolean baseline_brightness)
{
    const gboolean backlight = !p->no_brightness || p->brightnessctl;
    island_sensors_keep(&p->sensors, backlight, !p->no_caps, !p->no_extra_locks, !p->no_keyboard_light);
    /* Alerts and the control share one reader. Ignore changes made while
     * alerts were disabled even if the control kept the reader alive. */
    if (backlight && baseline_brightness)
        island_sensors_brightness(&p->sensors, NULL);
    sync_screen(p);
    if (backlight || !p->no_caps || !p->no_extra_locks || !p->no_keyboard_light) {
        if (!p->sensors_id)
            p->sensors_id = g_timeout_add(200, check_sensors, p);
    } else {
        g_clear_handle_id(&p->sensors_id, g_source_remove);
    }
}

static void stop_layout_watch(Preview *p)
{
    g_clear_handle_id(&p->layout_delay, g_source_remove);
    if (p->layout_watch) {
        g_signal_handler_disconnect(p->layout_keyboard, p->layout_watch);
        p->layout_watch = 0;
    }
    g_clear_object(&p->layout_keyboard);
}

static void stop_profile_watch(Preview *p)
{
    g_clear_handle_id(&p->profile_watch, g_bus_unwatch_name);
    clear_profile_signal(p);
}

static void sync_sensor_alert_sources(Preview *p)
{
    if (!p->no_camera_alerts || !p->no_capture_alerts || !p->no_sharing_alerts) {
        if (!p->privacy)
            p->privacy = island_privacy_new(privacy_changed, privacy_lost, p);
    } else {
        g_clear_pointer(&p->privacy, island_privacy_free);
        p->privacy_ready = FALSE;
        p->capture_mask = 0;
    }
    if (p->no_profile)
        stop_profile_watch(p);
    else if (!p->profile_watch)
        p->profile_watch = g_bus_watch_name(G_BUS_TYPE_SYSTEM, PROFILE_NAME,
            G_BUS_NAME_WATCHER_FLAGS_NONE, profile_appeared, profile_vanished, p, NULL);
    if (p->no_fcitx)
        g_clear_pointer(&p->fcitx, island_fcitx_free);
    else if (!p->fcitx)
        p->fcitx = island_fcitx_new(input_method_changed, p);
    if (p->no_layout)
        stop_layout_watch(p);
#if GTK_CHECK_VERSION(4, 18, 0)
    else if (!p->layout_watch) {
        GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(p->area));
        GdkDevice *keyboard = seat ? gdk_seat_get_keyboard(seat) : NULL;
        if (keyboard) {
            p->layout_keyboard = g_object_ref(keyboard);
            p->layout_watch = g_signal_connect(keyboard, "notify::active-layout-index",
                                               G_CALLBACK(layout_changed), p);
        }
    }
#endif
    if (p->no_wifi && p->no_bluetooth && p->no_headset)
        g_clear_pointer(&p->radio, island_radio_free);
    else if (p->radio)
        island_radio_configure(p->radio, !p->no_wifi, !p->no_bluetooth, !p->no_headset);
    else
        p->radio = island_radio_new(!p->no_wifi, !p->no_bluetooth, !p->no_headset, radio_notice, p);
}

typedef struct {
    gboolean replace_visibility, replace_brightnessctl;
    char *game_apps, *hide_exceptions, *brightnessctl;
} PreparedSensorSettings;

static void prepared_sensor_settings_clear(PreparedSensorSettings *prepared)
{
    g_free(prepared->game_apps);
    g_free(prepared->hide_exceptions);
    g_free(prepared->brightnessctl);
}

static void prepare_sensor_settings(const Preview *p, const LiveSettings *live,
                                    PreparedSensorSettings *prepared)
{
    prepared->replace_visibility = g_strcmp0(p->game_apps, live->game_apps) ||
                                  g_strcmp0(p->hide_exceptions, live->hide_exceptions);
    if (prepared->replace_visibility) {
        prepared->game_apps = g_strdup(live->game_apps);
        prepared->hide_exceptions = g_strdup(live->hide_exceptions);
    }
    prepared->replace_brightnessctl = p->no_brightness_control != live->no_brightness_control;
    if (prepared->replace_brightnessctl && !live->no_brightness_control &&
        p->window && !p->smoke && !p->scene.demo_media)
        prepared->brightnessctl = g_find_program_in_path("brightnessctl");
}

static void apply_sensor_settings(Preview *p, const LiveSettings *live,
                                  PreparedSensorSettings *prepared)
{
    const gboolean visibility_changed = prepared->replace_visibility ||
        p->no_hide_fullscreen != live->no_hide_fullscreen || p->no_hide_games != live->no_hide_games;
    const gboolean had_light = !p->no_brightness || p->brightnessctl;
    const gboolean enable_brightness_alerts = p->no_brightness && !live->no_brightness;
    const gboolean enable_caps = p->no_caps && !live->no_caps;
    const gboolean enable_extra_locks = p->no_extra_locks && !live->no_extra_locks;
    const gboolean enable_keyboard_light = p->no_keyboard_light && !live->no_keyboard_light;
    if (p->no_layout != live->no_layout || p->no_fcitx != live->no_fcitx) {
        g_clear_handle_id(&p->layout_delay, g_source_remove);
        p->last_im_change = 0;
    }
    p->no_brightness_control = live->no_brightness_control;
    if (prepared->replace_brightnessctl) {
        g_free(p->brightnessctl);
        p->brightnessctl = g_steal_pointer(&prepared->brightnessctl);
        if (p->no_brightness_control) {
            g_clear_handle_id(&p->screen_write_id, g_source_remove);
            if (p->context_slider == 2)
                p->context_slider = 0;
            sync_screen(p);
        }
    }
    /* Invalidate every source of a disabled kind, including device-specific
     * Bluetooth and headset notices. Leave unrelated history in place. */
    const struct { gboolean disabled; IslandEventKind kind; } notices[] = {
        {live->no_brightness, EVENT_BRIGHTNESS}, {live->no_caps, EVENT_CAPS},
        {live->no_extra_locks, EVENT_NUM}, {live->no_extra_locks, EVENT_SCROLL},
        {live->no_keyboard_light, EVENT_KEY_LIGHT}, {live->no_layout, EVENT_LAYOUT},
        {live->no_fcitx, EVENT_INPUT_METHOD}, {live->no_profile, EVENT_PROFILE},
        {live->no_camera_alerts, EVENT_CAMERA}, {live->no_capture_alerts, EVENT_MIC_USE},
        {live->no_sharing_alerts, EVENT_SHARING}, {live->no_wifi, EVENT_WIFI},
        {live->no_wifi, EVENT_WIFI_POWER}, {live->no_bluetooth, EVENT_BLUETOOTH},
        {live->no_bluetooth, EVENT_BT_POWER}, {live->no_headset, EVENT_HEADSET},
    };
    for (guint i = 0; i < G_N_ELEMENTS(notices); ++i)
        if (notices[i].disabled)
            cancel_sensor_notices(p, notices[i].kind);
    p->no_brightness = live->no_brightness;
    p->no_caps = live->no_caps;
    p->no_extra_locks = live->no_extra_locks;
    p->no_keyboard_light = live->no_keyboard_light;
    p->no_layout = live->no_layout;
    p->no_fcitx = live->no_fcitx;
    p->no_profile = live->no_profile;
    p->no_camera_alerts = live->no_camera_alerts;
    p->no_capture_alerts = live->no_capture_alerts;
    p->no_sharing_alerts = live->no_sharing_alerts;
    p->no_wifi = live->no_wifi;
    p->no_bluetooth = live->no_bluetooth;
    p->no_headset = live->no_headset;
    p->no_hide_fullscreen = live->no_hide_fullscreen;
    p->no_hide_games = live->no_hide_games;
    if (prepared->replace_visibility) {
        g_free(p->game_apps);
        g_free(p->hide_exceptions);
        p->game_apps = g_steal_pointer(&prepared->game_apps);
        p->hide_exceptions = g_steal_pointer(&prepared->hide_exceptions);
    }
    if (p->window && !p->smoke && !p->scene.demo_media) {
        sync_polled_sensors(p, !had_light || enable_brightness_alerts);
        /* Establish only new baselines. Unchanged readers report through
         * their ordinary poll and don't lose a pending edge. */
        if (enable_caps)
            island_sensors_caps(&p->sensors, NULL);
        if (enable_extra_locks) {
            island_sensors_num(&p->sensors, NULL);
            island_sensors_scroll(&p->sensors, NULL);
        }
        if (enable_keyboard_light)
            island_sensors_keyboard(&p->sensors, NULL);
        sync_sensor_alert_sources(p);
        sync_visibility_watch(p, visibility_changed);
    }
}

static void power_notice(Preview *p, gboolean changed)
{
    const gboolean baseline = p->sensors.have_battery;
    const gboolean low = !p->no_low_battery && p->power.have_online &&
        island_sensors_low(&p->sensors, p->power.percent, p->power.online, p->low_threshold);
    const gboolean valid = p->power.have_online && !p->power.online && !p->no_low_battery &&
        p->power.percent >= 0 && p->power.percent <= p->low_threshold;
    const gboolean critical = valid && p->power.percent <= 5;
    const gboolean warn = baseline && critical && !p->critical_battery;
    p->critical_battery = critical;
    if (!valid || critical)
        cancel_notice(p, EVENT_LOW_BATTERY, 0);
    if (!critical)
        cancel_notice(p, EVENT_CRITICAL_BATTERY, 0);
    if (low || warn)
        cancel_notice(p, EVENT_POWER, 0);
    const IslandEventKind warning = critical ? EVENT_CRITICAL_BATTERY : EVENT_LOW_BATTERY;
    const gboolean pending = valid && island_events_find(&p->events, warning, 0);
    if (!warn && !low && !pending && (!changed || p->no_power_alerts))
        return;

    const char *state = critical ? "Pin sắp cạn" : low || pending ? "Pin yếu" :
        (p->power.online ? "Đã cắm sạc" : "Đã rút sạc");
    char label[64];
    if (p->power.percent >= 0)
        g_snprintf(label, sizeof label, "%s  ·  %d%%", state, p->power.percent);
    else
        g_strlcpy(label, state, sizeof label);
    queue_notice(p, warn || low || pending ? warning : EVENT_POWER, label);
}

static gboolean check_power(gpointer data)
{
    Preview *p = data;
    const gboolean changed = island_power_poll(&p->power, "/sys/class/power_supply");
    if (p->scene.show_battery &&
        (p->scene.battery_percent != p->power.percent || p->scene.on_ac != p->power.online)) {
        p->scene.battery_percent = p->power.percent;
        p->scene.on_ac = p->power.online;
        if (p->expanded)
            gtk_widget_queue_draw(p->area);
    }
    power_notice(p, changed);
    return G_SOURCE_CONTINUE;
}

static void display_message(Preview *p, const IslandMessage *message, gint64 now)
{
    if (!alert_allowed(p, ALERT_APPS) || p->expanded || p->scene.expansion > 0 || p->scene.system_notice ||
        p->feedback != ISLAND_AUDIO_FEEDBACK_NONE || p->panel.drop_active || p->exporting ||
        p->swiping || p->drag_kind != DRAG_NONE || p->scene.display_kind != ORBIT_DISPLAY_AUTO)
        message = NULL;
    const guint id = message ? message->id : 0;
    if (id != p->banner_id || (message && message->revision != p->banner_revision)) {
        g_clear_pointer(&p->scene.app_icon, cairo_surface_destroy);
        p->banner_id = id;
        p->banner_revision = message ? message->revision : 0;
        if (message) {
            const int seconds = p->notifications ?
                island_notifications_banner_seconds(p->notifications, id) : p->banner_seconds;
            p->banner_sample = now;
            p->banner_until = now + (seconds ? seconds : 4) * G_USEC_PER_SEC;
            p->scene.app_icon = application_icon(p->area, message->desktop, message->icon);
            p->preview_hover = FALSE;
            g_clear_handle_id(&p->hover_id, g_source_remove);
        }
        gtk_widget_queue_draw(p->area);
    }
    /* Refresh borrowed strings even when an app replaces the same notification. */
    p->scene.app_name = message ? (message->app ? message->app : "Thông báo") : NULL;
    p->scene.app_title = message ? message->title : NULL;
    p->scene.app_body = message ? message->body : NULL;
    p->scene.app_action = message && message->action;
    if (message)
        gtk_widget_queue_draw(p->area);
}

static void sync_app_suppression(Preview *p)
{
    const gboolean suppress = !alert_allowed(p, ALERT_APPS);
    if (suppress)
        display_message(p, NULL, 0);
    if (p->notifications)
        island_notifications_suppress_banners(p->notifications, suppress);
}

static void sync_alert_policy(Preview *p)
{
    if (!alert_allowed(p, ALERT_AUDIO)) {
        p->feedback = ISLAND_AUDIO_FEEDBACK_NONE;
        p->feedback_until = 0;
    }
    if (notice_active(p) && !alert_allowed(p, event_group(p->notice_kind)))
        clear_notice(p);
    guint kept = 0;
    for (guint i = 0; i < p->events.count; ++i)
        if (alert_allowed(p, event_group(p->events.items[i].kind)))
            p->events.items[kept++] = p->events.items[i];
    p->events.count = kept;
    sync_app_suppression(p);
}

static char *notification_activation_token(void)
{
    GdkDisplay *display = gdk_display_get_default();
    if (!GDK_IS_WAYLAND_DISPLAY(display) || !gdk_display_get_default_seat(display) ||
        !gdk_wayland_display_query_registry(display, "xdg_activation_v1"))
        return NULL;
    /* GDK uses the seat's most recent implicit grab, not a GTK timestamp.
     * The client is already running; no desktop entry or process launch. */
    g_autoptr(GdkAppLaunchContext) ctx = gdk_display_get_app_launch_context(display);
    return g_app_launch_context_get_startup_notify_id(G_APP_LAUNCH_CONTEXT(ctx), NULL, NULL);
}

static void dismiss_message(Preview *p, gboolean invoke)
{
    island_notifications_dismiss(p->notifications, p->banner_id, invoke);
    display_message(p, NULL, 0);
}

static gboolean banner_expired(Preview *p, gint64 now)
{
    if (!p->banner_id)
        return FALSE;
    if (p->banner_hold && pointer_inside(p))
        p->banner_until += MAX((gint64)0, now - p->banner_sample);
    p->banner_sample = now;
    return now >= p->banner_until;
}

static int notice_hit_slot(int hit)
{
    if (hit >= NOTICE_BODY && hit < NOTICE_BODY + ISLAND_NOTICE_ROWS)
        return hit - NOTICE_BODY;
    if (hit >= NOTICE_DELETE && hit < NOTICE_DELETE + ISLAND_NOTICE_ROWS)
        return hit - NOTICE_DELETE;
    if (hit >= NOTICE_MORE && hit < NOTICE_MORE + ISLAND_NOTICE_ROWS)
        return hit - NOTICE_MORE;
    if (hit >= NOTICE_ACTION && hit < NOTICE_BACK)
        return (hit - NOTICE_ACTION) / ISLAND_NOTICE_ACTIONS;
    return -1;
}

static void reset_center_detail(Preview *p)
{
    p->notice_detail_id = 0;
    p->scene.notice_mode = ISLAND_NOTICE_LIST;
    p->scene.notice_slot = 0;
    p->scene.notice_focus = 0;
    p->notice_press.hit = 0;
}

static void sync_center(Preview *p)
{
    IslandScene *s = &p->scene;
    if (!s->notification_center)
        return;
    const int unread = island_notifications_unread(p->notifications);
    if (s->notice_unread != unread) {
        s->notice_unread = unread;
        queue_compact_draw(p);
    }
    s->notice_count = island_notifications_count(p->notifications);
    s->notice_offset = CLAMP(s->notice_offset, 0, MAX(0, s->notice_count - ISLAND_NOTICE_ROWS));
    const gboolean visible = s->page == PAGE_NOTIFICATIONS ||
        (p->page_started && s->previous_page == PAGE_NOTIFICATIONS);
    s->notices = visible ? p->notice_rows : NULL;
    const int focused_slot = notice_hit_slot(s->notice_focus);
    int detail_slot = -1;
    for (int i = 0; i < ISLAND_NOTICE_ROWS; ++i) {
        IslandNoticeRow *row = &p->notice_rows[i];
        const IslandMessage *m = visible ? island_notifications_at(p->notifications,
            s->notice_offset + i, &row->time, &row->unread) : NULL;
        if (!m || p->notice_ids[i] != m->id || p->notice_revisions[i] != m->revision) {
            if (focused_slot == i)
                s->notice_focus = 0;
            g_clear_pointer(&row->icon, cairo_surface_destroy);
            p->notice_ids[i] = m ? m->id : 0;
            p->notice_revisions[i] = m ? m->revision : 0;
            if (m)
                row->icon = application_icon(p->area, m->desktop, m->icon);
        }
        if (m) {
            row->app = m->app;
            row->title = m->title;
            row->body = m->body;
            row->action = m->action;
            row->pending = island_notifications_pending(p->notifications, m->id);
            row->action_count = island_notifications_actions(p->notifications, m->id, m->revision,
                                                              row->actions, ISLAND_NOTICE_ACTIONS);
            if (p->notice_detail_id == m->id && p->notice_detail_revision == m->revision)
                detail_slot = i;
        } else {
            *row = (IslandNoticeRow){0};
        }
    }
    if (p->notice_detail_id) {
        if (detail_slot < 0) {
            reset_center_detail(p);
        } else {
            const IslandNoticeRow *row = &p->notice_rows[detail_slot];
            s->notice_slot = detail_slot;
            if (row->pending)
                s->notice_mode = ISLAND_NOTICE_PENDING;
            else if (s->notice_mode == ISLAND_NOTICE_PENDING) {
                if (island_notifications_focused(p->notifications, p->notice_detail_id,
                                                 p->notice_detail_revision))
                    s->notice_mode = ISLAND_NOTICE_FOCUSED;
                else if (island_notifications_launch_requested(p->notifications, p->notice_detail_id,
                                                               p->notice_detail_revision))
                    s->notice_mode = ISLAND_NOTICE_LAUNCH_REQUESTED;
                else
                    s->notice_mode = ISLAND_NOTICE_UNCONFIRMED;
            } else if (s->notice_mode == ISLAND_NOTICE_MORE && !row->action_count)
                s->notice_mode = ISLAND_NOTICE_UNAVAILABLE;
        }
    }
    if (s->notice_focus && !island_view_notice_focusable(s, s->notice_focus))
        s->notice_focus = 0;
    if (visible) {
        update_button(p);
        gtk_widget_queue_draw(p->area);
    }
}

static void try_hover(Preview *p, gboolean preview);

static void update_vinyl(Preview *p, IslandMediaSnapshot media)
{
    p->spinning = p->scene.cover_vinyl && p->motion != MOTION_OFF && has_visible_output(p) &&
        media.has_player && media.playing && p->scene.page == PAGE_HOME &&
        !p->scene.sources_open && !p->scene.system_notice &&
        !p->scene.app_name && island_artwork_get(p->artwork, media.art_url);
    if (p->spinning)
        ensure_tick(p);
    else
        p->spin_frame = 0;
}

static void update_lyrics(Preview *p, IslandMediaSnapshot media)
{
    if (!p->playback.holding && p->synced_lyrics && p->lyrics &&
        p->expanded && p->scene.page == PAGE_HOME) {
        island_lyrics_update(p->lyrics, media.track_url);
        p->lyrics_revision = media.track_revision;
    }
}

static void configure_artwork_and_lyrics(Preview *p, gboolean no_artwork, gboolean synced_lyrics)
{
    /* Reuse the loaders so a quick off/on waits for the cancelled worker. */
    if (no_artwork != p->no_artwork || (!no_artwork && p->media && !p->artwork)) {
        p->no_artwork = no_artwork;
        if (no_artwork) {
            p->scene.cover = NULL;
            g_clear_pointer(&p->cover_uri, g_free);
            g_clear_pointer(&p->scene.previous_cover, cairo_surface_destroy);
            g_clear_pointer(&p->scene.cover_blur, cairo_surface_destroy);
            p->cover_color = 0;
            p->cover_started = p->spin_frame = p->zoom_started = 0;
            p->spinning = FALSE;
            p->scene.cover_angle = p->scene.cover_hover = p->zoom_target = 0;
            island_artwork_update(p->artwork, NULL);
        } else if (p->media) {
            if (!p->artwork)
                p->artwork = island_artwork_new(artwork_changed, p);
            update_cover(p, media_snapshot(p).art_url);
        }
    }
    if (synced_lyrics != p->synced_lyrics) {
        p->synced_lyrics = synced_lyrics;
        if (!synced_lyrics) {
            p->scene.lyric = NULL;
            p->lyrics_revision = 0;
            island_lyrics_update(p->lyrics, NULL);
        } else if (p->media) {
            if (!p->lyrics)
                p->lyrics = island_lyrics_new();
            update_lyrics(p, media_snapshot(p));
        }
    }
}

/* A stream may update metadata without changing track ID. Don't retain
 * borrowed MPRIS pointers, or invalidate the compact view for seek progress. */
static gboolean compact_media_changed(Preview *p, const IslandMediaSnapshot *media)
{
    const gboolean playing = media->has_player && media->playing;
    const gboolean toggle = playing && media->can_toggle;
    gboolean changed = playing != p->compact_playing || toggle != p->compact_toggle;
    p->compact_playing = playing;
    p->compact_toggle = toggle;
    changed |= g_set_str(&p->compact_title, playing ? media->title : NULL);
    changed |= g_set_str(&p->compact_artist, playing ? media->artist : NULL);
    return changed;
}

static gboolean refresh_backends(gpointer data)
{
    Preview *p = data;
    finish_deferred_focus(p);
    /* Only playback state transitions start or stop the optional monitor. */
    const IslandMediaSnapshot live = live_media_snapshot(p);
    const gboolean had_player = p->playback.has_player;
    media_notice(p, live);
    const IslandMediaSnapshot media = display_media(p, live);
    /* Orbit keeps the same expanded geometry when the last track disappears. */
    if (compact_media_changed(p, &media) || (had_player && !media.has_player))
        queue_compact_draw(p);
    const gboolean show_entry = !p->no_player_badge;
    const char *entry = p->playback.holding ? p->player_entry : (show_entry ? media.desktop_entry : NULL);
    if (g_strcmp0(entry, p->player_entry)) {
        g_free(p->player_entry);
        p->player_entry = g_strdup(entry);
        g_clear_pointer(&p->scene.player_icon, cairo_surface_destroy);
        p->scene.player_icon = application_icon(p->area, p->player_entry, NULL);
        queue_compact_draw(p);
    }
    if (p->artwork && !p->no_artwork)
        update_cover(p, media.art_url);
    if (p->scene.cover_vinyl)
        update_vinyl(p, media);
    update_cover_hover(p);
    update_lyrics(p, media);
    const gint64 now = g_get_monotonic_time();
    /* The selected Media card uses that space for a title. Keep the spectrum
     * running only where the existing Auto/expanded renderer can show it. */
    const gboolean show_spectrum = p->scene.display_kind == ORBIT_DISPLAY_AUTO ||
        (p->expanded && p->scene.page == PAGE_HOME);
    const gboolean visible = show_spectrum && !p->no_spectrum && p->audio && has_visible_output(p);
    const gboolean enable_spectrum = visible && live.has_player && live.playing;
    /* Fade the last measured bands without keeping a capture stream open. */
    if (!p->playback.holding || !visible)
        p->fade_until = 0;
    else if (p->spectrum_enabled && p->spectrum_visible) {
        memcpy(p->fading_bands, p->drawn_bands, sizeof p->fading_bands);
        p->fade_until = now + SPECTRUM_FADE_US;
    }
    if (enable_spectrum != p->spectrum_enabled) {
        island_audio_set_spectrum_enabled(p->audio, enable_spectrum);
        p->spectrum_enabled = enable_spectrum;
    }
    const IslandAudioSnapshot audio = island_audio_snapshot(p->audio);
    const IslandAudioFeedback previous = p->feedback;
    if (notice_active(p) && island_events_now() >= p->notice_until)
        clear_notice(p);
    local_capture_changed(p);
    if (!p->no_device_alerts) {
        if (p->last_audio.output_route && audio.output_route != p->last_audio.output_route)
            queue_notice(p, EVENT_OUTPUT_ROUTE, "Đổi thiết bị phát");
        if (p->last_audio.input_route && audio.input_route != p->last_audio.input_route)
            queue_notice(p, EVENT_INPUT_ROUTE, "Đổi thiết bị thu");
    }
    const gboolean output_changed = audio.output_revision != p->last_audio.output_revision;
    const gboolean input_changed = audio.input_mute_revision != p->last_audio.input_mute_revision ||
        (!p->no_mic_level && audio.has_input_volume && p->last_audio.has_input_volume &&
         audio.input_volume != p->last_audio.input_volume);
    const gboolean audio_changed = output_changed || input_changed ||
        audio.has_output != p->last_audio.has_output || audio.has_input != p->last_audio.has_input;
    if (!audio.has_input && p->last_audio.has_input)
        cancel_notice(p, EVENT_MIC_LEVEL, 0);
    if (!audio.has_output && p->last_audio.has_output)
        cancel_notice(p, EVENT_SPEAKER, 0);
    p->last_audio = audio;

    if (!p->no_audio_alerts && (p->expanded || p->scene.expansion > 0 || p->scene.system_notice ||
                               (input_changed && output_changed))) {
        char label[48];
        if (input_changed && audio.has_input) {
            g_snprintf(label, sizeof label, "Mic · %.0f%%", audio.input_volume * 100);
            queue_notice(p, EVENT_MIC_LEVEL, audio.input_muted ? "Mic đã tắt" : audio.has_input_volume ? label : "Mic bật");
        }
        if (output_changed && audio.has_output) {
            g_snprintf(label, sizeof label, "Loa · %.0f%%", audio.output_volume * 100);
            queue_notice(p, EVENT_SPEAKER, audio.output_muted ? "Loa đã tắt" : label);
        }
    } else if (!p->no_audio_alerts && alert_allowed(p, ALERT_AUDIO)) {
        if (input_changed && audio.has_input) {
            p->feedback = ISLAND_AUDIO_FEEDBACK_INPUT;
            p->feedback_until = now + AUDIO_FEEDBACK_US;
        } else if (output_changed && audio.has_output) {
            p->feedback = ISLAND_AUDIO_FEEDBACK_OUTPUT;
            p->feedback_until = now + p->interaction.volume_feedback_ms * 1000;
        }
    }
    p->feedback = visible_feedback(p, audio, now);
    if (p->feedback != ISLAND_AUDIO_FEEDBACK_NONE) {
        p->preview_hover = FALSE;
        if (p->no_context_open || previous != p->feedback)
            g_clear_handle_id(&p->hover_id, g_source_remove);
    } else if (p->events.count)
        dispatch_notice(p, island_events_now());
    if (p->notifications) {
        if (banner_expired(p, now)) {
            island_notifications_expire(p->notifications, p->banner_id);
            display_message(p, NULL, 0);
        }
        const IslandMessage *message = island_notifications_poll(p->notifications, now);
        /* Give a waiting pointer time to open Home between consecutive banners. */
        if (!p->banner_id && p->scene.dynamic_motion && p->hover_pending &&
            !p->interaction.no_auto_open && pointer_inside(p))
            message = NULL;
        display_message(p, message, now);
        sync_center(p);
    }
    try_hover(p, FALSE);
    if (p->expanded && p->pointer_present && p->scene.page == PAGE_HOME) {
        update_button(p);
        if (audio_changed)
            update_slider(p);
    }
    const gboolean had_spectrum = p->spectrum_visible;
    p->spectrum_visible = ((enable_spectrum && audio.spectrum_available) || p->fade_until > now) &&
        (p->satellites || (!p->scene.system_notice && !p->scene.app_name)) &&
        p->feedback == ISLAND_AUDIO_FEEDBACK_NONE;
    if (had_spectrum != p->spectrum_visible) {
        memset(p->drawn_bands, 0, sizeof p->drawn_bands);
        queue_compact_draw(p);
    }
    retarget_geometry(p, media, 180000.0);
    if (p->spectrum_visible)
        ensure_tick(p);
    else
        p->next_spectrum_draw = 0;
    /* Expanded transport, lyrics and seek position still follow the clock
     * even when a live spectrum has gone silent. */
    if ((p->expanded && (media.has_player || audio_changed)) ||
        previous != ISLAND_AUDIO_FEEDBACK_NONE || p->feedback != ISLAND_AUDIO_FEEDBACK_NONE)
        gtk_widget_queue_draw(p->area);
    return G_SOURCE_CONTINUE;
}

static gboolean sources_changed(gpointer data)
{
    Preview *p = data;
    update_button(p);
    gtk_widget_queue_draw(p->area);
    return G_SOURCE_REMOVE;
}

static void configure_player_helpers(Preview *p, gboolean no_switcher, gboolean no_tabs,
                                     gboolean no_raise, gboolean initial)
{
    const gboolean switcher_changed = p->no_player_switcher != no_switcher;
    const gboolean raise_changed = initial || p->no_raise_player != no_raise;
    const gboolean want_tabs = !no_tabs && (!no_switcher || !no_raise);
    const gboolean had_tabs = !p->no_tab_sources && (!p->no_player_switcher || !p->no_raise_player);
    p->no_player_switcher = no_switcher;
    p->no_raise_player = no_raise;
    p->no_tab_sources = no_tabs;
    if (switcher_changed && no_switcher) {
        p->scene.sources_open = p->resume_sources = FALSE;
        p->scene.source_offset = 0;
        island_sources_cancel_switcher(p->sources);
        if (live_media_snapshot(p).manual_player) {
            island_media_select(p->media, NULL);
            /* Rebaseline the selected source, without losing the notice dedupe history. */
            p->playback.initialized = FALSE;
            p->playback_command_until = 0;
            media_notice(p, live_media_snapshot(p));
            IslandMediaSnapshot media = media_snapshot(p);
            compact_media_changed(p, &media);
        }
    }
    if (raise_changed && p->media) {
        const char *instance = g_getenv("HYPRLAND_INSTANCE_SIGNATURE");
        g_autofree char *path = !no_raise && instance && *instance ?
            g_find_program_in_path("hyprctl") : NULL;
        if (no_raise)
            island_sources_cancel_raise(p->sources);
        island_media_set_hyprctl(p->media, path);
    }
    if (p->sources && (initial || want_tabs != had_tabs)) {
        g_autofree char *helper = want_tabs ? helper_beside_executable("orbit-tabs") : NULL;
        if (helper && !g_file_test(helper, G_FILE_TEST_IS_EXECUTABLE))
            g_clear_pointer(&helper, g_free);
        p->tab_lookup = helper != NULL;
        if (island_sources_set_helper(p->sources, helper) && p->scene.sources_open) {
            p->scene.source_offset = 0;
            island_sources_open(p->sources);
        }
    }
    p->scene.tab_sources = p->tab_lookup && !no_switcher;
}

static void close_sources(Preview *p)
{
    if (!p->scene.sources_open)
        return;
    p->scene.sources_open = FALSE;
    island_sources_close(p->sources);
    retarget_geometry(p, media_snapshot(p), 180000);
    gtk_widget_queue_draw(p->area);
}

static void clear_selected_agenda(Preview *p)
{
    memset(p->panel.events, 0, sizeof p->panel.events);
    g_clear_pointer(&p->selected_agenda, island_agenda_free);
}

static void leave_calendar(Preview *p)
{
    p->month_started = 0;
    p->panel.slide_direction = 0;
    p->panel.hover_day = 0;
    clear_selected_agenda(p);
}

static void set_expanded(Preview *p, gboolean expanded)
{
    if (!expanded)
        p->waiting_for_pointer = FALSE;
    p->hover_pending = FALSE;
    p->preview_hover = FALSE;
    g_clear_handle_id(&p->hover_id, g_source_remove);
    p->auto_closing = FALSE;
    if (p->expanded == expanded)
        return;
    g_clear_handle_id(&p->close_id, g_source_remove);
    p->feedback = ISLAND_AUDIO_FEEDBACK_NONE;
    p->feedback_until = 0;
    const gboolean leaving_tools = !expanded && p->scene.page == PAGE_QUICK;
    const gboolean carry = p->scene.system_notice || p->scene.expanded_notice;
    p->scene.system_notice = carry && !expanded ? p->notice : NULL;
    p->scene.expanded_notice = carry && expanded ? p->notice : NULL;
    p->scene.brightness_notice = FALSE;
    if (expanded && p->banner_id)
        display_message(p, NULL, 0);
    if (expanded) {
        island_agenda_refresh(p->agenda);
        p->resume_page = PAGE_HOME;
        p->resume_saved = FALSE;
        p->resume_sources = FALSE;
    }
    if (!expanded) {
        if (leaving_tools)
            island_tools_close(&p->tools);
        p->context_slider = 0;
        leave_calendar(p);
        close_sources(p);
        reset_center_detail(p);
        p->scene.page = PAGE_HOME;
        p->page_started = 0;
        p->scene.page_transition = FALSE;
        p->scene.page_progress = 1;
    }
    p->last_audio = island_audio_snapshot(p->audio);
    p->drag_kind = DRAG_NONE;
    p->expanded = expanded;
    if (leaving_tools)
        local_capture_changed(p);
    update_slider(p);
    update_button(p);
    retarget_geometry(p, media_snapshot(p), expanded ? 220000.0 : 160000.0);
    if (p->keyboard_supported)
        gtk_layer_set_keyboard_mode(p->window, expanded
            ? GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND
            : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
}

static void request_calendar_events(Preview *p);
static void shelf_next_preview(Preview *p);

/* Use the same snapshot as the renderer. A transient notice masks timers
 * and playback; never dispatch to a control hidden behind it. */
static gboolean open_visible_content(Preview *p, gboolean clicked)
{
    IslandScene s = scene_now(p);
    if (p->banner_id) {
        if (!s.notification_center)
            return FALSE;
        p->scene.notice_offset = 0;
        for (guint i = 0; i < island_notifications_count(p->notifications); ++i) {
            const IslandMessage *row = island_notifications_at(p->notifications, i, NULL, NULL);
            if (row && row->id == p->banner_id) {
                p->scene.notice_offset = i;
                break;
            }
        }
        dismiss_message(p, FALSE);
        p->scene.page = PAGE_NOTIFICATIONS;
        sync_center(p);
        return TRUE;
    }
    if (s.audio_feedback != ISLAND_AUDIO_FEEDBACK_NONE) {
        if (s.audio_feedback == ISLAND_AUDIO_FEEDBACK_OUTPUT)
            p->context_slider = 1;
        return TRUE;
    }
    if (s.system_notice && s.brightness_notice && s.has_brightness) {
        p->context_slider = 2;
        return TRUE;
    }
    if (!s.system_notice && s.display_kind == ORBIT_DISPLAY_NOTIFICATIONS) {
        p->scene.notice_offset = 0;
        p->scene.page = PAGE_NOTIFICATIONS;
        sync_center(p);
        return TRUE;
    }
    if (!s.system_notice && s.display_kind == ORBIT_DISPLAY_PERFORMANCE) {
        p->scene.page = PAGE_QUICK;
        island_tools_open(&p->tools);
        return TRUE;
    }
    if (s.time_tools && (s.system_notice ? p->notice_timer != 0 :
        clicked && s.timer_active && (s.display_kind == ORBIT_DISPLAY_AUTO || s.display_kind == ORBIT_DISPLAY_TIMER))) {
        p->scene.page = PAGE_TIME;
        p->scene.time_mode = s.system_notice ? p->notice_timer - 1 : s.timer_mode;
        return TRUE;
    }
    return !s.system_notice && compact_playing(&s, s.media);
}

/* Only automatic pointer dismissal records a destination. Explicit navigation
 * (including a file drop) bypasses this path and consumes the saved state. */
static void expand_compact(Preview *p, gboolean clicked)
{
    if (p->expanded)
        return;
    IslandScene *s = &p->scene;
    const gboolean contextual = !p->no_context_open && open_visible_content(p, clicked);
    if (!contextual) {
        const gboolean resume = p->resume_saved && !p->no_resume_page &&
                                island_view_page_enabled(s, p->resume_page);
        const IslandPage page = resume ? p->resume_page : p->default_page;
        if (page == PAGE_CALENDAR && !s->no_calendar) {
            s->page = PAGE_CALENDAR;
            request_calendar_events(p);
        } else if (page == PAGE_SHELF && !s->no_file_shelf) {
            s->page = PAGE_SHELF;
            shelf_next_preview(p);
        } else if (page == PAGE_NOTIFICATIONS && s->notification_center) {
            s->page = PAGE_NOTIFICATIONS;
            sync_center(p);
        } else if (page == PAGE_QUICK && s->quick && !s->quick->enabled[5]) {
            s->page = PAGE_QUICK;
            island_tools_open(&p->tools);
        } else if (page == PAGE_TIME && island_view_page_enabled(s, PAGE_TIME)) {
            s->page = PAGE_TIME;
        } else if (resume && p->resume_sources && p->sources && !p->no_player_switcher &&
                   media_snapshot(p).has_player) {
            s->sources_open = TRUE;
            s->source_offset = 0;
            island_sources_open(p->sources);
        }
    }
    set_expanded(p, TRUE);
}

static void open_compact(Preview *p)
{
    expand_compact(p, FALSE);
}

static void open_clicked_content(Preview *p)
{
    expand_compact(p, TRUE);
}

static void pointer_move(GtkEventControllerMotion *controller, double x, double y,
                         Preview *p)
{
    (void)controller;
    if (!p->pointer_present || !pointer_inside(p))
        p->hover_pending = !p->expanded;
    p->pointer_present = TRUE;
    p->pointer_x = x;
    p->pointer_y = y;
    if (!p->no_button_hover && p->scene.page == PAGE_CALENDAR && page_input_ready(p)) {
        guint day = calendar_day_at(p, x, y);
        if (p->panel.hover_day != day) {
            p->panel.hover_day = day;
            gtk_widget_queue_draw(p->area);
        }
    }
    check_pointer(p);
    try_hover(p, TRUE);
    update_slider(p);
    update_button(p);
}

static gboolean hover_content_ready(const Preview *p)
{
    if (p->banner_id)
        return !p->banner_hold && !p->no_context_open && p->scene.notification_center;
    if (p->feedback != ISLAND_AUDIO_FEEDBACK_NONE)
        return !p->no_context_open;
    if (p->scene.system_notice)
        return !p->no_context_open && (p->notice_timer ||
               (p->scene.brightness_notice && p->scene.has_brightness));
    return TRUE;
}

static void open_from_hover(Preview *p)
{
    /* Hover returns to the selector. A deliberate click still opens the
     * corresponding tools or inbox. Never override a transient alert. */
    if (p->display.mode != ORBIT_DISPLAY_MODE_AUTO && !p->banner_id &&
        !p->scene.system_notice && p->feedback == ISLAND_AUDIO_FEEDBACK_NONE) {
        p->scene.page = PAGE_HOME;
        set_expanded(p, TRUE);
    } else {
        open_compact(p);
    }
}

static gboolean open_on_hover(gpointer data)
{
    Preview *p = data;
    p->hover_id = 0;
    p->preview_hover = FALSE;
    if (pointer_inside(p) && p->drag_kind == DRAG_NONE && hover_content_ready(p))
        open_from_hover(p);
    else
        retarget_geometry(p, media_snapshot(p), 0);
    return G_SOURCE_REMOVE;
}

/* A rounded edge or a transient HUD can consume the initial enter event.
 * Keep that intent until the pointer leaves, opens, or explicitly cancels. */
static void try_hover(Preview *p, gboolean preview)
{
    if (p->hover_pending && p->scene.dynamic_motion && !p->smoke && !p->expanded &&
        !p->swiping && !p->exporting && !p->panel.drop_active && p->drag_kind == DRAG_NONE &&
        !p->hover_id && pointer_inside(p) && hover_content_ready(p)) {
        if (!p->interaction.no_auto_open)
            p->hover_id = g_timeout_add(p->interaction.hover_delay_ms, open_on_hover, p);
        if (preview && !p->preview_hover && !p->interaction.no_hover_preview &&
            !p->banner_id && !p->scene.system_notice && p->feedback == ISLAND_AUDIO_FEEDBACK_NONE) {
            p->preview_hover = TRUE;
            retarget_geometry(p, media_snapshot(p), 0);
        }
    }
}

static gboolean activate_canvas(Preview *p, GtkEventController *controller);

static void pointer_enter(GtkEventControllerMotion *controller, double x, double y,
                          Preview *p)
{
    if (controller && !activate_canvas(p, GTK_EVENT_CONTROLLER(controller)))
        return;
    pointer_move(controller, x / zoom(p), y / zoom(p), p);
}

static void cancel_hover(Preview *p)
{
    p->hover_pending = FALSE;
    if (!p->hover_id && !p->preview_hover)
        return;
    p->preview_hover = FALSE;
    g_clear_handle_id(&p->hover_id, g_source_remove);
    retarget_geometry(p, media_snapshot(p), 0);
}

static void pointer_leave(GtkEventControllerMotion *controller, Preview *p)
{
    if (controller && gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller)) != p->area)
        return;
    cancel_hover(p);
    p->pointer_present = FALSE;
    p->context_slider = 0;
    update_slider(p);
    update_button(p);
    if (p->panel.hover_day) {
        p->panel.hover_day = 0;
        gtk_widget_queue_draw(p->area);
    }
    check_pointer(p);
}

static void scroll_begin(GtkEventControllerScroll *controller, Preview *p)
{
    (void)controller;
    /* Touchpads can begin scrolling before GTK emits the first discrete step. */
    if (!p->interaction.no_scroll_volume)
        cancel_hover(p);
}

#ifdef ORBIT_RUST_ENTRY
static gboolean output_busy(const Preview *p);

static gboolean display_manual_ended(gpointer data)
{
    Preview *p = data;
    p->display_deadline_id = 0;
    orbit_display_reset(&p->display);
    retarget_geometry(p, media_snapshot(p), 180000);
    return G_SOURCE_REMOVE;
}

static int compact_pin_kind(const OrbitDisplay *display)
{
    return display->mode == ORBIT_DISPLAY_MODE_PINNED ? display->selected : ORBIT_DISPLAY_AUTO;
}

static void load_compact_pin(Preview *p)
{
    const int saved_pin = orbit_pin_load(p->pin_state_home, p->pin_session);
    if (saved_pin == ORBIT_DISPLAY_AUTO)
        return; /* No valid pin; don't create a state directory. */
    if (p->compact_remember_pin)
        orbit_display_restore_pin(&p->display, saved_pin);
    else
        /* Settings may have turned this off while the bar wasn't running. */
        p->scene.pin_store_failed = !orbit_pin_save(p->pin_state_home, p->pin_session, ORBIT_DISPLAY_AUTO);
}

static gboolean change_display(Preview *p, int choice)
{
    if (!p->expanded || p->smoke || p->focus != ISLAND_FOCUS_NORMAL || p->scene.page != PAGE_HOME ||
        !page_input_ready(p) || output_busy(p) || p->scene.sources_open)
        return FALSE;
    const gint64 now = g_get_monotonic_time();
    const IslandMediaSnapshot media = media_snapshot(p);
    const guint32 available = display_available(p, media);
    const int previous_pin = compact_pin_kind(&p->display);
    if (choice == DISPLAY_PIN) {
        int automatic = ORBIT_DISPLAY_CLOCK;
        if (available & (1u << ORBIT_DISPLAY_TIMER))
            automatic = ORBIT_DISPLAY_TIMER;
        else if (p->scene.demo_media || (media.has_player && media.playing))
            automatic = ORBIT_DISPLAY_MEDIA;
        orbit_display_pin(&p->display, available, automatic, now);
    } else {
        if (choice < ORBIT_DISPLAY_AUTO || choice > ORBIT_DISPLAY_PERFORMANCE ||
            !(available & (1u << choice)))
            return FALSE;
        orbit_display_select(&p->display, available, choice, now, p->compact_hold_seconds);
    }
    const int current_pin = compact_pin_kind(&p->display);
    if (p->compact_remember_pin && (previous_pin != current_pin || p->scene.pin_store_failed)) {
        p->scene.pin_store_failed = !orbit_pin_save(p->pin_state_home, p->pin_session, current_pin);
        gtk_widget_queue_draw(p->area);
    }
    g_clear_handle_id(&p->display_deadline_id, g_source_remove);
    if (p->display.mode == ORBIT_DISPLAY_MODE_MANUAL) {
        g_autoptr(GSource) deadline = g_timeout_source_new(0);
        g_source_set_ready_time(deadline, p->display.deadline_us);
        g_source_set_callback(deadline, display_manual_ended, p, NULL);
        p->display_deadline_id = g_source_attach(deadline, NULL);
    }
    retarget_geometry(p, media, 180000);
    update_button(p);
    return TRUE;
}

#endif

static gboolean scroll_volume(GtkEventControllerScroll *controller, double dx,
                              double dy, Preview *p)
{
    (void)controller;
    (void)dx;
    if (p->banner_id || p->swiping || !p->pointer_present || !page_input_ready(p) ||
        p->drag_kind != DRAG_NONE ||
        !isfinite(dy) || dy == 0)
        return FALSE;

    if (p->scene.page == PAGE_NOTIFICATIONS) {
        p->notice_press.hit = 0;
        if (p->scene.notice_mode == ISLAND_NOTICE_LIST) {
            p->scene.notice_offset += dy > 0 ? 1 : -1;
            sync_center(p);
        }
        return TRUE;
    }
    if (p->scene.page == PAGE_SHELF) {
        island_panel_shelf_action(&p->panel, dy > 0 ? SHELF_NEXT : SHELF_PREV, 0);
        shelf_next_preview(p);
        update_button(p);
        gtk_widget_queue_draw(p->area);
        return TRUE;
    }
    if (p->scene.page != PAGE_HOME)
        return FALSE;
    if (p->scene.sources_open) {
        const IslandScene scene = scene_now(p);
        p->scene.source_offset = CLAMP(scene.source_offset + (dy > 0 ? 1 : -1),
                                       0, MAX(0, scene.source_count - ISLAND_SOURCE_ROWS));
        update_button(p);
        gtk_widget_queue_draw(p->area);
        return TRUE;
    }
    const double step = p->interaction.volume_step / 100.0;
    if (!p->expanded) {
        if (p->interaction.no_scroll_volume || !p->audio ||
            !p->scene.dynamic_motion || !pointer_inside(p))
            return FALSE;
        cancel_hover(p);
        if (!island_audio_snapshot(p->audio).has_output)
            return FALSE;
        /* GTK normalizes smooth scrolling to discrete steps. Limit bursts. */
        island_audio_adjust_volume(p->audio, -CLAMP(dy, -1.0, 1.0) * step);
        if (p->no_audio_alerts)
            return TRUE;
        p->feedback = ISLAND_AUDIO_FEEDBACK_OUTPUT;
        p->feedback_until = g_get_monotonic_time() + p->interaction.volume_feedback_ms * 1000;
        retarget_geometry(p, media_snapshot(p), 180000);
        gtk_widget_queue_draw(p->area);
        return TRUE;
    }

    const IslandScene scene = scene_now(p);
    const IslandHit hit = island_view_hit(&scene, p->pointer_x, p->pointer_y, NULL);
    if (hit == ISLAND_HIT_BRIGHTNESS) {
        const int delta = dy < 0 ? p->interaction.brightness_step : -p->interaction.brightness_step;
        set_screen(p, scene.screen_percent + delta);
        return TRUE;
    }
    if (p->interaction.no_scroll_volume || !p->audio || !scene.audio.has_output ||
        (hit != ISLAND_HIT_OUTPUT_MUTE && hit != ISLAND_HIT_VOLUME))
        return FALSE;

    island_audio_adjust_volume(p->audio, -dy * step);
    return TRUE;
}

static void set_drag_volume(Preview *p, const IslandScene *scene, double x,
                            gboolean final)
{
    if (!p->audio || !scene->audio.has_output)
        return;
    const double fraction = island_view_volume_fraction(scene, x);
    if (!isfinite(fraction))
        return;

    const int percent = (int)lround(CLAMP(fraction, 0.0, 1.0) * 100);
    const gint64 now = g_get_monotonic_time();
    if (percent == p->volume_percent ||
        (!final && now - p->volume_written_at < VOLUME_INTERVAL_US))
        return;
    p->volume_percent = percent;
    p->volume_written_at = now;
    island_audio_set_volume(p->audio, percent / 100.0);
}

static void start_drag(Preview *p, DragKind kind, double x, double y)
{
    p->drag_kind = kind;
    p->drag_x = x;
    p->drag_y = y;
    g_clear_handle_id(&p->close_id, g_source_remove);
}

static void request_calendar_events(Preview *p)
{
    clear_selected_agenda(p);
    IslandPanel *panel = &p->panel;
    /* Browsing or hovering a month never requests its personal events. */
    if (!p->scene.no_calendar && panel->selected_day && p->agenda) {
        g_autoptr(GDateTime) date = g_date_time_new_local(panel->year, panel->month,
                                                         panel->selected_day, 12, 0, 0);
        p->selected_agenda = island_agenda_for_day(p->agenda, date);
    }
    calendar_events_changed(p);
}

static void configure_calendar(Preview *p, gboolean disabled, gboolean events,
                               guint groups, gboolean lunar_dates)
{
    const gboolean wanted_events = events && !disabled && !p->scene.demo_media && !p->smoke;
    const gboolean wanted_agenda = wanted_events || (!disabled && groups);
    const guint wanted_groups = disabled ? 0 : groups;
    const gboolean groups_changed = p->panel.holiday_groups != wanted_groups;
    const gboolean replace = (!!p->agenda != wanted_agenda) ||
        p->personal_calendar_events != wanted_events;
    if (disabled && !p->scene.no_calendar)
        leave_calendar(p);
    p->scene.no_calendar = disabled;
    p->panel.lunar_dates = lunar_dates && !disabled;
    p->panel.holiday_groups = wanted_groups;
    p->scene.agenda_enabled = wanted_agenda;
    if (disabled && p->resume_page == PAGE_CALENDAR)
        p->resume_saved = FALSE;
    if ((p->scene.page == PAGE_CALENDAR || p->scene.page == PAGE_TIME) &&
        !island_view_page_enabled(&p->scene, p->scene.page)) {
        p->scene.page = PAGE_HOME;
        p->context_slider = 0;
        p->page_started = 0;
        p->scene.page_transition = FALSE;
        p->scene.page_progress = 1;
    } else if (p->scene.page_transition &&
        (p->scene.previous_page == PAGE_CALENDAR || p->scene.previous_page == PAGE_TIME) &&
        !island_view_page_enabled(&p->scene, p->scene.previous_page)) {
        p->page_started = 0;
        p->scene.page_transition = FALSE;
        p->scene.page_progress = 1;
    }
    if (!wanted_agenda && p->scene.time_tools && p->scene.time_mode == 3)
        p->scene.time_mode = p->recent_timer;
    if (replace) {
        clear_selected_agenda(p);
        g_clear_pointer(&p->agenda, island_agenda_free);
        if (wanted_agenda) {
            g_autofree char *script = wanted_events ? helper_beside_executable("orbit-agenda") : NULL;
            p->agenda = island_agenda_new(wanted_events && !script ? "" : script,
                                         wanted_groups, calendar_events_changed, p);
        }
        p->personal_calendar_events = wanted_events;
        if (p->expanded)
            island_agenda_refresh(p->agenda);
        if (p->scene.page == PAGE_CALENDAR)
            request_calendar_events(p);
    } else if (groups_changed) {
        memset(p->panel.events, 0, sizeof p->panel.events);
        island_agenda_set_groups(p->agenda, wanted_groups);
        calendar_events_changed(p);
    }
}

static void show_page(Preview *p, IslandPage page)
{
    if (page == PAGE_QUICK && !p->scene.quick)
        return;
    if (page != p->scene.page)
        reset_center_detail(p);
    if (p->scene.page == PAGE_QUICK && page != PAGE_QUICK)
        island_tools_close(&p->tools);
    if (page == PAGE_QUICK && p->scene.page != PAGE_QUICK)
        island_tools_open(&p->tools);
    p->context_slider = 0;
    close_sources(p);
    if (p->scene.page == PAGE_CALENDAR && page != PAGE_CALENDAR)
        leave_calendar(p);
    if (page != p->scene.page) {
        IslandScene *s = &p->scene;
        const gboolean animate = p->expanded && !p->no_page_transition &&
                                 p->motion != MOTION_OFF && !p->panel.drop_active;
        /* Reverse from the frame the user saw. For a third destination,
         * depart from the more visible page rather than flashing the other. */
        const gboolean reverse = s->page_transition && page == s->previous_page;
        const double start = reverse ? 1 - s->page_progress : 0;
        if (reverse || !s->page_transition || s->page_progress >= .5)
            s->previous_page = s->page;
        s->page_transition = animate && start < 1;
        s->page_progress = s->page_transition ? start : 1;
        p->page_started = 0;
        if (s->page_transition) {
            p->page_started = g_get_monotonic_time() - llround(start * page_duration(p));
            ensure_tick(p);
        }
    }
    p->scene.page = page;
    if (page == PAGE_SHELF)
        shelf_next_preview(p);
    update_slider(p);
    update_button(p);
    if (page == PAGE_NOTIFICATIONS) {
        p->scene.notice_offset = 0;
        sync_center(p);
    }
    if (page == PAGE_CALENDAR)
        request_calendar_events(p);
    if (!p->expanded)
        set_expanded(p, TRUE);
    else
        retarget_geometry(p, media_snapshot(p), 180000);
    gtk_widget_queue_draw(p->area);
}

static void sync_quick_tools(Preview *p)
{
    if (!p->tools.area)
        return;
    p->tools.view.enabled[3] = p->notifications && !p->no_quick_dnd;
    p->scene.quick = p->no_quick_tools ? NULL : island_tools_view(&p->tools);
    if (!p->scene.quick && p->scene.page == PAGE_QUICK)
        show_page(p, PAGE_HOME);
}

static void apply_tools_settings(Preview *p, const LiveSettings *live)
{
    p->no_quick_tools = live->no_quick_tools;
    if (!p->tools.area)
        return;
    island_tools_set_camera_settings(&p->tools, &live->camera_settings);
    const gboolean open = !p->no_quick_tools && p->expanded && p->scene.page == PAGE_QUICK;
    island_tools_set_sampling(&p->tools, live->quick_controls_mask, live->quick_metrics_mask,
                              live->quick_gpu_probe, open);
    island_tools_set_history(&p->tools, live->clipboard_history, open);
    if (p->no_quick_tools)
        p->tools.view.gpu_sample_us = 0;
    if (!p->tools.view.gpu_sample_us)
        p->scene.display_gpu = -1;
}

static double panel_x(const Preview *p, double x)
{
    return island_panel_local_x(x - p->scene.x - island_view_page_offset(&p->scene),
                                p->scene.width);
}

static void calendar_click(Preview *p, double x, double y)
{
    IslandPanel *panel = &p->panel;
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    guint year = panel->year ? panel->year : (guint)g_date_time_get_year(now);
    guint month = panel->month ? panel->month : (guint)g_date_time_get_month(now);
    guint day = calendar_day_at(p, x, y);
    if (day) {
        if (day == panel->selected_day)
            return;
        panel->year = year;
        panel->month = month;
        panel->selected_day = day;
    } else {
        guint old_year = panel->year, old_month = panel->month;
        island_panel_click(panel, TRUE, panel_x(p, x), y - p->scene.y);
        if (old_year == panel->year && old_month == panel->month)
            return;
        panel->selected_day = panel->hover_day = 0;
        const guint current = g_date_time_get_year(now) * 12 + g_date_time_get_month(now);
        const guint from = year * 12 + month;
        const guint to = panel->year ? panel->year * 12 + panel->month : current;
        if (to == current)
            panel->year = panel->month = 0;
        p->month_started = 0;
        panel->slide_direction = 0;
        if (from != to && !p->no_month_slide && p->motion != MOTION_OFF) {
            panel->previous_year = year;
            panel->previous_month = month;
            panel->slide_direction = to > from ? 1 : -1;
            panel->slide_progress = 0;
            p->month_started = g_get_monotonic_time();
            ensure_tick(p);
        }
    }
    request_calendar_events(p);
}

typedef struct {
    gboolean thumbnails;
    char *detail;
    cairo_surface_t *image;
} ShelfPreview;

static void shelf_preview_free(gpointer data)
{
    ShelfPreview *result = data;
    g_free(result->detail);
    g_clear_pointer(&result->image, cairo_surface_destroy);
    g_free(result);
}

static void shelf_probe(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    ShelfPreview *result = data;
    GFile *file = G_FILE(source);
    g_autoptr(GFileInfo) info = g_file_query_info(file,
        "standard::type,standard::size,standard::fast-content-type",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancel, NULL);
    if (!info) {
        result->detail = g_strdup("Không khả dụng");
    } else if (g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY) {
        result->detail = g_strdup("Thư mục");
    } else {
        const char *type = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE);
        g_autofree char *mime = type ? g_content_type_get_mime_type(type) : NULL;
        g_autofree char *size = g_format_size(g_file_info_get_size(info));
        const char *subtype = mime ? strchr(mime, '/') : NULL;
        g_autofree char *kind = subtype ? g_ascii_strup(subtype + 1, -1) : g_strdup("Tệp");
        result->detail = g_strdup_printf("%s · %s", kind, size);
        if (result->thumbnails && g_file_info_get_file_type(info) == G_FILE_TYPE_REGULAR &&
            (!g_strcmp0(mime, "image/png") || !g_strcmp0(mime, "image/jpeg"))) {
            g_autofree char *path = g_file_get_path(file);
            result->image = island_artwork_thumbnail(path, cancel);
        }
    }
    g_task_return_boolean(task, TRUE);
}

static void shelf_preview_done(GObject *source, GAsyncResult *async, gpointer data)
{
    GTask *task = G_TASK(async);
    /* Closing the overlay cancels the task before Preview is released. */
    if (g_cancellable_is_cancelled(g_task_get_cancellable(task)))
        return;
    Preview *p = data;
    g_clear_object(&p->shelf_job);
    ShelfPreview *result = g_task_get_task_data(task);
    for (guint i = 0; i < p->panel.count; ++i) {
        if (p->panel.files[i] != G_FILE(source))
            continue;
        p->panel.details[i] = g_steal_pointer(&result->detail);
        p->panel.thumbnails[i] = g_steal_pointer(&result->image);
        gtk_widget_queue_draw(p->area);
        break;
    }
    shelf_next_preview(p);
}

/* One image at a time, only on demand. Pinning may reorder rows mid-decode. */
static void shelf_next_preview(Preview *p)
{
    if (p->shelf_job || p->scene.no_file_shelf || p->scene.page != PAGE_SHELF)
        return;
    for (guint i = p->panel.offset; i < MIN(p->panel.count, p->panel.offset + ISLAND_SHELF_ROWS); ++i) {
        if (p->panel.details[i])
            continue;
        p->shelf_job = g_cancellable_new();
        g_autoptr(GTask) task = g_task_new(p->panel.files[i], p->shelf_job, shelf_preview_done, p);
        ShelfPreview *result = g_new0(ShelfPreview, 1);
        result->thumbnails = !p->no_shelf_thumbnails;
        g_task_set_task_data(task, result, shelf_preview_free);
        g_task_run_in_thread(task, shelf_probe);
        break;
    }
}

static void shelf_cancel_preview(Preview *p)
{
    if (p->shelf_job) {
        g_cancellable_cancel(p->shelf_job);
        g_clear_object(&p->shelf_job);
    }
}

static void apply_shelf_thumbnail_setting(Preview *p, gboolean disabled)
{
    if (p->no_shelf_thumbnails == disabled)
        return;
    shelf_cancel_preview(p);
    p->no_shelf_thumbnails = disabled;
    for (guint i = 0; i < p->panel.count; ++i) {
        if (disabled)
            g_clear_pointer(&p->panel.thumbnails[i], cairo_surface_destroy);
        else if (!p->panel.thumbnails[i])
            g_clear_pointer(&p->panel.details[i], g_free); /* Reprobe only visible rows. */
    }
    if (p->expanded)
        shelf_next_preview(p);
}

static void shelf_restore(Preview *p, const char *path, gboolean persist)
{
    g_autoptr(GError) error = NULL;
    if (persist && !p->scene.no_file_shelf) {
        p->shelf_path = path;
        p->panel.count = island_shelf_load(path, p->panel.files, p->panel.pinned,
                                           p->panel.capacity, &error);
    }
    if (error)
        g_warning("Shelf state: %s", error->message);
}

static void shelf_save(Preview *p)
{
    if (!p->shelf_path)
        return;
    g_autoptr(GError) error = NULL;
    if (p->panel.count)
        island_shelf_save(p->shelf_path, p->panel.files, p->panel.pinned, p->panel.count, &error);
    else
        island_shelf_forget(p->shelf_path, &error);
    if (error)
        g_warning("Shelf state: %s", error->message);
}

/* Some external sources expose only copied-files or newline-separated
 * paths. Keep GTK's native file-list and portal conversions first. */
enum { SHELF_TEXT_LIMIT = 65536 };

static GdkFileList *shelf_text_files(char *text, gsize length, gboolean gnome)
{
    if (!length || length > SHELF_TEXT_LIMIT || !g_utf8_validate(text, length, NULL))
        return NULL;
    if (gnome && !g_str_has_prefix(text, "copy\n") && !g_str_has_prefix(text, "copy\r\n"))
        return NULL;
    if (gnome)
        text = strchr(text, '\n') + 1;
    g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_object_unref);
    for (char *line = text; line && *line; ) {
        char *next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        gsize size = strlen(line);
        if (size && line[size - 1] == '\r')
            line[size - 1] = '\0';
        if (*line && *line != '#') {
            g_autofree char *host = NULL;
            g_autofree char *path = NULL;
            if (g_str_has_prefix(line, "file:") && !strpbrk(line, "?#"))
                path = g_filename_from_uri(line, &host, NULL);
            else if (!gnome && g_path_is_absolute(line))
                path = g_filename_from_utf8(line, -1, NULL, NULL, NULL);
            if (!path || !g_path_is_absolute(path) ||
                (host && *host && g_ascii_strcasecmp(host, "localhost")))
                return NULL;
            if (g_file_test(path, G_FILE_TEST_IS_REGULAR | G_FILE_TEST_IS_DIR))
                g_ptr_array_add(files, g_file_new_for_path(path));
            if (files->len == ISLAND_SHELF_MAX)
                break;
        }
        line = next;
    }
    return files->len ? gdk_file_list_new_from_array((GFile **)files->pdata, files->len) : NULL;
}

static void shelf_text_done(GObject *stream, GAsyncResult *result, gpointer data)
{
    g_autoptr(GdkContentDeserializer) decoder = data;
    gsize length;
    GError *error = NULL;
    if (!g_input_stream_read_all_finish(G_INPUT_STREAM(stream), result, &length, &error)) {
        gdk_content_deserializer_return_error(decoder, error);
        return;
    }
    const char *mime = gdk_content_deserializer_get_mime_type(decoder);
    GdkFileList *files = shelf_text_files(gdk_content_deserializer_get_task_data(decoder),
                                         length, g_str_equal(mime, "x-special/gnome-copied-files"));
    if (!files) {
        gdk_content_deserializer_return_error(decoder, g_error_new_literal(
            G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Expected local file paths"));
        return;
    }
    g_value_take_boxed(gdk_content_deserializer_get_value(decoder), files);
    gdk_content_deserializer_return_success(decoder);
}

static void shelf_text_read(GdkContentDeserializer *decoder)
{
    char *buffer = g_malloc0(SHELF_TEXT_LIMIT + 1);
    gdk_content_deserializer_set_task_data(decoder, buffer, g_free);
    g_input_stream_read_all_async(gdk_content_deserializer_get_input_stream(decoder),
        buffer, SHELF_TEXT_LIMIT + 1, gdk_content_deserializer_get_priority(decoder),
        gdk_content_deserializer_get_cancellable(decoder), shelf_text_done, g_object_ref(decoder));
}

static gboolean shelf_accepts_point(const Preview *p, double x, double y)
{
    if (p->scene.no_file_shelf || p->exporting || p->drag_kind != DRAG_NONE)
        return FALSE;
    const cairo_rectangle_int_t edge = shelf_edge_rect(p);
    return island_view_contains(&p->scene, x / zoom(p), y / zoom(p)) ||
           (p->shelf_edge && x >= edge.x && x < edge.x + edge.width &&
            y >= 0 && y < edge.height);
}

static GdkDragAction file_enter(GtkDropTarget *target, double x, double y, Preview *p)
{
    if (target && !activate_canvas(p, GTK_EVENT_CONTROLLER(target)))
        return 0;
    if (!shelf_accepts_point(p, x, y))
        return 0;
    if (!p->panel.drop_active) {
        p->panel.drop_active = TRUE;
        p->pointer_present = FALSE;
        cancel_hover(p);
        g_clear_handle_id(&p->close_id, g_source_remove);
        show_page(p, PAGE_SHELF);
    }
    return GDK_ACTION_COPY;
}

static void file_leave(GtkDropTarget *target, Preview *p)
{
    (void)target;
    if (!p->panel.drop_active)
        return;
    p->panel.drop_active = FALSE;
    gtk_widget_queue_draw(p->area);
    check_pointer(p);
    finish_deferred_focus(p);
}

static gboolean shelf_insert(Preview *p, GdkFileList *files, GListModel *selection)
{
    gboolean added = FALSE;
    const guint limit = p->panel.capacity ? p->panel.capacity : ISLAND_PANEL_FILE_LIMIT;
    for (GSList *it = files ? gdk_file_list_get_files(files) : NULL;
         it && p->panel.count < limit; it = it->next)
        added |= island_panel_add(&p->panel, it->data);
    const guint count = selection ? g_list_model_get_n_items(selection) : 0;
    for (guint i = 0; i < count && p->panel.count < limit; ++i) {
        g_autoptr(GFile) file = g_list_model_get_item(selection, i);
        added |= island_panel_add(&p->panel, file);
    }
    if (added) {
        shelf_save(p);
        p->panel.offset = MAX(p->panel.count, ISLAND_SHELF_ROWS) - ISLAND_SHELF_ROWS;
        show_page(p, PAGE_SHELF);
    }
    return added;
}

static gboolean file_drop(GtkDropTarget *target, const GValue *value,
                          double x, double y, Preview *p)
{
    if (target && gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target)) != p->area)
        return FALSE;
    const gboolean accepted = shelf_accepts_point(p, x, y) && G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST) &&
                              shelf_insert(p, g_value_get_boxed(value), NULL);
    file_leave(target, p);
    return accepted;
}

typedef struct ShelfImport {
    Preview *preview;
    GCancellable *cancel;
} ShelfImport;

static void shelf_cancel_import(Preview *p)
{
    ShelfImport *request = g_steal_pointer(&p->shelf_import);
    if (request) {
        request->preview = NULL;
        g_cancellable_cancel(request->cancel);
    }
}

static void shelf_import_done(GObject *source, GAsyncResult *result, gpointer data)
{
    ShelfImport *request = data;
    Preview *p = request->preview;
    g_autoptr(GListModel) selection = NULL;
    GdkFileList *files = NULL;
    if (GTK_IS_FILE_DIALOG(source)) {
        selection = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(source), result, NULL);
    } else {
        const GValue *value = gdk_clipboard_read_value_finish(GDK_CLIPBOARD(source), result, NULL);
        if (value && G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST))
            files = g_value_get_boxed(value);
    }
    if (p) {
        p->shelf_import = NULL;
        if ((selection || (p->expanded && p->scene.page == PAGE_SHELF)) &&
            shelf_insert(p, files, selection) && !pointer_inside(p)) {
            /* The pointer is usually still over the file chooser. */
            g_clear_handle_id(&p->close_id, g_source_remove);
            p->close_id = g_timeout_add(MAX(1800, p->close_delay_ms), close_later, p);
        }
    }
    g_object_unref(request->cancel);
    g_free(request);
}

static gboolean shelf_import(Preview *p, gboolean paste)
{
    const guint limit = p->panel.capacity ? p->panel.capacity : ISLAND_PANEL_FILE_LIMIT;
    if (p->smoke || !p->expanded || p->scene.page != PAGE_SHELF || p->scene.no_file_shelf ||
        p->panel.drop_active || p->exporting || p->shelf_import || p->panel.count >= limit ||
        (paste ? p->panel.no_shelf_paste : p->panel.no_shelf_add))
        return FALSE;
    GdkClipboard *clipboard = NULL;
    if (paste) {
        /* Only explicit file pastes. Never request ordinary text or images. */
        clipboard = gtk_widget_get_clipboard(p->area);
        GdkContentFormats *formats = gdk_clipboard_get_formats(clipboard);
        if (!gdk_content_formats_contain_mime_type(formats, "text/uri-list") &&
            !gdk_content_formats_contain_mime_type(formats, "x-special/gnome-copied-files") &&
            !gdk_content_formats_contain_mime_type(formats, "application/vnd.portal.filetransfer") &&
            !(gdk_clipboard_is_local(clipboard) &&
              gdk_content_formats_contain_gtype(formats, GDK_TYPE_FILE_LIST)))
            return FALSE;
    }
    ShelfImport *request = g_new0(ShelfImport, 1);
    p->shelf_import = request;
    request->preview = p;
    request->cancel = g_cancellable_new();
    if (paste) {
        gdk_clipboard_read_value_async(clipboard, GDK_TYPE_FILE_LIST, G_PRIORITY_DEFAULT,
                                       request->cancel, shelf_import_done, request);
    } else {
        set_expanded(p, FALSE);
        g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
        gtk_file_dialog_set_title(dialog, "Thêm tệp vào khay");
        gtk_file_dialog_open_multiple(dialog, NULL, request->cancel, shelf_import_done, request);
    }
    return TRUE;
}

static GdkContentProvider *file_prepare(GtkDragSource *source, double x, double y, Preview *p)
{
    if (source && gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source)) != p->area)
        return NULL;
    x /= zoom(p);
    y /= zoom(p);
    if (p->scene.no_file_shelf || p->scene.page != PAGE_SHELF ||
        !page_input_ready(p) ||
        !island_view_contains(&p->scene, x, y))
        return NULL;
    GFile *file = island_panel_file_at(&p->panel, panel_x(p, x), y - p->scene.y);
    if (!file)
        return NULL;
    GFile *files[ISLAND_SHELF_MAX];
    guint count = 0;
    gboolean drag_selection = FALSE;
    for (guint i = 0; i < p->panel.count; ++i) {
        if (p->panel.selected[i]) {
            files[count++] = p->panel.files[i];
            drag_selection |= file == p->panel.files[i];
        }
    }
    if (!drag_selection) {
        files[0] = file;
        count = 1;
    }
    GValue value = G_VALUE_INIT;
    g_value_init(&value, GDK_TYPE_FILE_LIST);
    g_value_take_boxed(&value, gdk_file_list_new_from_array(files, count));
    GdkContentProvider *provider = gdk_content_provider_new_for_value(&value);
    g_value_unset(&value);
    return provider;
}

static void export_begin(GtkDragSource *source, GdkDrag *drag, Preview *p)
{
    (void)source;
    (void)drag;
    p->exporting = TRUE;
    g_clear_handle_id(&p->close_id, g_source_remove);
}

static void export_end(GtkDragSource *source, GdkDrag *drag, gboolean delete_data, Preview *p)
{
    (void)source;
    (void)drag;
    (void)delete_data; /* The shelf never owns the source files. */
    p->exporting = FALSE;
    check_pointer(p);
    finish_deferred_focus(p);
}

static void step_page(Preview *p, int step)
{
    const IslandScene *s = &p->scene;
    if (!p->expanded || s->expansion < .85 || s->sources_open ||
        p->drag_kind != DRAG_NONE || p->panel.drop_active || p->exporting ||
        (s->page == PAGE_QUICK && s->quick && s->quick->camera_on))
        return;
    const int count = G_N_ELEMENTS(s->page_order);
    int i = 0;
    while (i < count && island_view_page_at(s, i) != s->page)
        ++i;
    if (i == count)
        return;
    for (i += step; i >= 0 && i < count; i += step) {
        IslandPage target = island_view_page_at(s, i);
        if (island_view_page_enabled(s, target)) {
            show_page(p, target);
            return;
        }
    }
}

static void finish_swipe(Preview *p, gboolean completed)
{
    p->swiping = FALSE;
    if (completed && fabs(p->swipe_y) >= 36 && fabs(p->swipe_y) > fabs(p->swipe_x) * 1.5) {
        if (p->swipe_y > 0)
            open_compact(p);
        else
            set_expanded(p, FALSE);
    } else if (completed && fabs(p->swipe_x) >= 36 && fabs(p->swipe_x) > fabs(p->swipe_y) * 1.5) {
        step_page(p, p->swipe_x < 0 ? 1 : -1);
    }
    check_pointer(p);
    finish_deferred_focus(p);
}

static gboolean swipe_event(GtkEventControllerLegacy *controller, GdkEvent *event, Preview *p)
{
    if (!p->touchpad ||
        (controller && gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller)) != p->area))
        return FALSE;
    if (gdk_event_get_event_type(event) != GDK_TOUCHPAD_SWIPE)
        return FALSE;
    GdkTouchpadGesturePhase phase = gdk_touchpad_event_get_gesture_phase(event);
    if (phase == GDK_TOUCHPAD_GESTURE_PHASE_BEGIN) {
        if (!pointer_inside(p) || gdk_touchpad_event_get_n_fingers(event) != 3 ||
            p->drag_kind != DRAG_NONE || p->panel.drop_active || p->exporting)
            return FALSE;
        cancel_hover(p);
        p->swiping = TRUE;
        p->swipe_x = p->swipe_y = 0;
    } else if (!p->swiping) {
        return FALSE;
    } else if (phase == GDK_TOUCHPAD_GESTURE_PHASE_UPDATE) {
        double dx, dy;
        gdk_touchpad_event_get_deltas(event, &dx, &dy);
        p->swipe_x += dx;
        p->swipe_y += dy;
    } else {
        finish_swipe(p, phase == GDK_TOUCHPAD_GESTURE_PHASE_END);
    }
    return TRUE;
}

static void center_back(Preview *p, gboolean keyboard)
{
    const int slot = p->scene.notice_slot;
    const gboolean more = p->scene.notice_mode == ISLAND_NOTICE_MORE;
    reset_center_detail(p);
    if (keyboard)
        p->scene.notice_focus = (more ? NOTICE_MORE : NOTICE_BODY) + slot;
    sync_center(p);
}

static void center_dispatch(Preview *p, int hit, gboolean keyboard)
{
    if (!keyboard)
        p->scene.notice_focus = 0;
    if (hit == NOTICE_BELL) {
        show_page(p, PAGE_NOTIFICATIONS);
        return;
    }
    if (hit == NOTICE_BACK) {
        center_back(p, keyboard);
        return;
    }
    const int i = notice_hit_slot(hit);
    if (hit == NOTICE_CLEAR) {
        island_notifications_remove(p->notifications, 0);
    } else if (hit == NOTICE_PREV || hit == NOTICE_NEXT) {
        p->scene.notice_offset += hit == NOTICE_PREV ? -ISLAND_NOTICE_ROWS : ISLAND_NOTICE_ROWS;
    } else if (i >= 0 && p->notice_ids[i]) {
        const guint id = p->notice_ids[i];
        const guint64 revision = p->notice_revisions[i];
        const IslandNoticeRow *row = &p->notice_rows[i];
        IslandNoticeMode mode;
        if (hit == NOTICE_DELETE + i) {
            island_notifications_remove(p->notifications, id);
            sync_center(p);
            return;
        }
        if (hit == NOTICE_MORE + i) {
            mode = ISLAND_NOTICE_MORE;
        } else {
            const int index = hit == NOTICE_BODY + i ? -1 :
                              (hit - NOTICE_ACTION) % ISLAND_NOTICE_ACTIONS;
            const gboolean has_action = index >= 0 || row->action;
            if (!island_notifications_pending(p->notifications, id) &&
                island_notifications_activate(p->notifications, id, revision, index)) {
                /* Dispatch is not proof that the sender opened the content. */
                reset_center_detail(p);
                sync_center(p);
                set_expanded(p, FALSE);
                return;
            }
            if (island_notifications_pending(p->notifications, id))
                mode = ISLAND_NOTICE_PENDING;
            else if (island_notifications_launch_requested(p->notifications, id, revision))
                mode = ISLAND_NOTICE_LAUNCH_REQUESTED;
            else
                mode = has_action ? ISLAND_NOTICE_UNAVAILABLE : ISLAND_NOTICE_DETAILS;
        }
        p->notice_detail_id = id;
        p->notice_detail_revision = revision;
        p->scene.notice_mode = mode;
        p->scene.notice_focus = keyboard ? NOTICE_BACK : 0;
    }
    sync_center(p);
}

static gboolean center_click(Preview *p, const IslandScene *scene, double x, double y)
{
    if (!scene->notification_center || !p->expanded || scene->expansion < .85)
        return FALSE;
    const int hit = island_view_notice_hit(scene, x, y);
    if (!hit)
        return FALSE;
    center_dispatch(p, hit, FALSE);
    return TRUE;
}

static gboolean center_activation_key(guint key)
{
    return key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_space;
}

static void key_released(GtkEventControllerKey *controller, guint keyval, guint keycode,
                         GdkModifierType state, Preview *p)
{
    (void)keycode;
    (void)state;
    if (center_activation_key(keyval) &&
        gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller)) == GTK_WIDGET(p->window))
        p->notice_key_held = FALSE;
}

static void center_focus_left(GtkEventControllerFocus *controller, Preview *p)
{
    if (gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller)) == GTK_WIDGET(p->window)) {
        p->notice_key_held = FALSE;
        p->scene.notice_focus = 0;
        gtk_widget_queue_draw(p->area);
    }
}

static gboolean center_key(Preview *p, guint key, GdkModifierType modifiers, gboolean held)
{
    IslandScene *s = &p->scene;
    if (!s->notification_center || !p->expanded || s->page != PAGE_NOTIFICATIONS ||
        s->expansion < .85 || s->page_transition ||
        (modifiers && modifiers != GDK_SHIFT_MASK))
        return FALSE;
    if (!modifiers && key == GDK_KEY_Escape && s->notice_mode != ISLAND_NOTICE_LIST) {
        center_back(p, TRUE);
        return TRUE;
    }
    int step = 0;
    if (key == GDK_KEY_Tab || key == GDK_KEY_ISO_Left_Tab)
        step = modifiers == GDK_SHIFT_MASK || key == GDK_KEY_ISO_Left_Tab ? -1 : 1;
    else if (!modifiers && (key == GDK_KEY_Right || key == GDK_KEY_Down))
        step = 1;
    else if (!modifiers && (key == GDK_KEY_Left || key == GDK_KEY_Up))
        step = -1;
    if (step) {
        s->notice_focus = island_view_notice_focus_step(s, step);
        gtk_widget_queue_draw(p->area);
        return TRUE;
    }
    if (!modifiers && center_activation_key(key) && s->notice_focus) {
        if (!held && island_view_notice_focusable(s, s->notice_focus))
            center_dispatch(p, s->notice_focus, TRUE);
        return TRUE;
    }
    return FALSE;
}

static void shelf_click(Preview *p, double x, double y)
{
    guint index;
    const IslandShelfAction action = island_panel_shelf_hit(&p->panel, panel_x(p, x),
                                                           y - p->scene.y, &index);
    if (action == SHELF_NONE)
        return;
    if (action == SHELF_ADD || action == SHELF_PASTE) {
        shelf_import(p, action == SHELF_PASTE);
        return;
    }
    if (action == SHELF_OPEN || action == SHELF_FOLDER) {
        g_autoptr(GtkFileLauncher) launcher = gtk_file_launcher_new(p->panel.files[index]);
        if (action == SHELF_FOLDER)
            gtk_file_launcher_open_containing_folder(launcher, p->window, NULL, NULL, NULL);
        else
            gtk_file_launcher_launch(launcher, p->window, NULL, NULL, NULL);
        return;
    }
    island_panel_shelf_action(&p->panel, action, index);
    if (action == SHELF_PIN || action == SHELF_CLEAR || action == SHELF_REMOVE)
        shelf_save(p);
    if (action == SHELF_CLEAR || action == SHELF_REMOVE)
        shelf_cancel_preview(p);
    shelf_next_preview(p);
}

static void dispatch_press(double x, double y, Preview *p)
{
    if (p->smoke || !island_view_contains(&p->scene, x, y))
        return;

    const gboolean was_expanded = p->expanded;
    pointer_move(NULL, x, y, p);
    if (!was_expanded && p->expanded)
        return; /* Reversing auto-collapse must not also activate a restored row. */
    if (p->scene.hover_button.width > 0 && p->motion != MOTION_OFF) {
        p->press_started = g_get_monotonic_time();
        p->scene.button_press = 1;
        ensure_tick(p);
        gtk_widget_queue_draw(p->area);
    }
    cancel_hover(p);
    if (p->banner_id) {
        dismiss_message(p, !island_view_banner_close_hit(&p->scene, x, y));
        retarget_geometry(p, media_snapshot(p), 160000);
        return;
    }
    /* Do not activate controls on an incoming page under the outgoing one.
     * The fixed Orbit header remains usable for an immediate reversal. */
    if (!page_input_ready(p) && y - p->scene.y >= 40)
        return;
    /* Header spacing and visibility depend on the current audio devices. */
    const IslandScene scene = scene_now(p);
#ifdef ORBIT_RUST_ENTRY
    if (p->expanded && island_view_settings_hit(&scene, x, y)) {
        char *argv[] = { "/proc/self/exe", "settings", NULL };
        g_autoptr(GError) error = NULL;
        if (g_spawn_async(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &error))
            set_expanded(p, FALSE);
        else
            g_warning("Cannot open Orbit Settings: %s", error->message);
        return;
    }
    const int choice = island_view_display_hit(&scene, x, y);
    if (choice >= 0) {
        change_display(p, choice);
        return;
    }
#endif
    if (p->expanded && island_view_quick_hit(&scene, x, y)) {
        show_page(p, PAGE_QUICK);
        return;
    }
    if (center_click(p, &scene, x, y))
        return;
    if (p->scene.sources_open) {
        const int hit = island_view_source_hit(&scene, x, y);
        if (hit == -2) {
            close_sources(p);
        } else if (hit == -3 || hit == -4) {
            int offset = scene.source_offset + (hit == -3 ? -1 : 1) * ISLAND_SOURCE_ROWS;
            p->scene.source_offset = CLAMP(offset, 0, MAX(0, scene.source_count - 1));
            gtk_widget_queue_draw(p->area);
        } else if (hit >= 0 && hit < scene.source_count) {
            p->scene.sources_open = FALSE;
            if (island_sources_choose(p->sources, hit))
                set_expanded(p, FALSE);
            refresh_backends(p);
            gtk_widget_queue_draw(p->area);
        }
        return;
    }
    if (p->expanded && p->scene.expansion >= .85) {
        IslandPage page;
        if (island_view_nav_hit(&scene, x, y, &page)) {
            show_page(p, page);
            return;
        }
    }
    if (p->scene.page == PAGE_TIME) {
        const int hit = island_view_time_hit(&scene, x, y);
        if (hit >= 2 && hit <= 5) {
            p->scene.time_mode = hit - 2;
        } else if (hit >= 6 && hit <= 9 && scene.time_mode < 3) {
            p->recent_timer = scene.time_mode;
            island_timer_action(&p->timer, scene.time_mode, hit, g_get_monotonic_time());
        }
        gtk_widget_queue_draw(p->area);
        return;
    }
    if (p->scene.page == PAGE_QUICK) {
        if (p->expanded && p->scene.expansion >= .85 && p->scene.page_progress >= .85) {
            int action = island_view_quick_action(&scene, x, y);
            const int previous_dnd = p->tools.view.state[3];
            island_tools_action(&p->tools, action);
            if (previous_dnd != p->tools.view.state[3]) {
                sync_app_suppression(p);
                if (!p->no_dnd_alerts)
                    queue_notice(p, EVENT_DND, p->tools.view.state[3] ?
                                 "Không làm phiền · Bật" : "Không làm phiền · Tắt");
            }
            if (action == 4 || action == QUICK_ENLARGE) {
                retarget_geometry(p, scene.media, 180000);
                update_button(p);
            }
        }
        return;
    }
    if (p->scene.page != PAGE_HOME) {
        if (y >= 40) {
            if (p->scene.page == PAGE_CALENDAR)
                calendar_click(p, x, y);
            else if (p->scene.page == PAGE_SHELF)
                shelf_click(p, x, y);
            gtk_widget_queue_draw(p->area);
        }
        return;
    }
    double fraction = 0;
    const IslandHit hit = island_view_hit(&scene, x, y, &fraction);
    const gboolean live_media = p->media && scene.media.has_player;

    switch (hit) {
    case ISLAND_HIT_BODY:
        open_clicked_content(p);
        break;
    case ISLAND_HIT_TOGGLE:
        if (live_media && scene.media.can_toggle) {
            p->track_command = FALSE;
            p->playback_command_until = island_events_now() + 800000;
            island_media_toggle(p->media);
        }
        break;
    case ISLAND_HIT_PLAYER:
        if (p->sources && p->expanded && !p->no_player_switcher) {
            p->context_slider = 0;
            p->scene.sources_open = TRUE;
            update_slider(p);
            p->scene.source_offset = 0;
            island_sources_open(p->sources);
            retarget_geometry(p, scene.media, 180000);
            gtk_widget_queue_draw(p->area);
        }
        break;
    case ISLAND_HIT_RAISE:
        if (live_media && p->expanded && scene.media.can_raise) {
            set_expanded(p, FALSE);
            island_media_raise(p->media);
            if (p->sources && p->tab_lookup)
                island_sources_raise(p->sources, scene.media);
        }
        break;
    case ISLAND_HIT_SHUFFLE:
        if (live_media && p->expanded && scene.media.can_shuffle)
            island_media_shuffle(p->media);
        break;
    case ISLAND_HIT_LOOP:
        if (live_media && p->expanded && scene.media.can_loop)
            island_media_loop(p->media);
        break;
    case ISLAND_HIT_PREVIOUS:
        if (live_media && p->expanded && scene.media.can_previous) {
            p->track_command = TRUE;
            p->playback_command_until = island_events_now() + 800000;
            island_media_previous(p->media);
        }
        break;
    case ISLAND_HIT_NEXT:
        if (live_media && p->expanded && scene.media.can_next) {
            p->track_command = TRUE;
            p->playback_command_until = island_events_now() + 800000;
            island_media_next(p->media);
        }
        break;
    case ISLAND_HIT_SEEK:
        if (live_media && p->expanded && scene.media.can_seek &&
            scene.media.length_us > 0 && scene.media.track_revision && isfinite(fraction)) {
            start_drag(p, DRAG_SEEK, x, y);
            p->seek_revision = scene.media.track_revision;
            p->seek_fraction = fraction;
            gtk_widget_queue_draw(p->area);
        }
        break;
    case ISLAND_HIT_BRIGHTNESS:
        if (p->expanded && scene.has_brightness && isfinite(fraction)) {
            start_drag(p, DRAG_BRIGHTNESS, x, y);
            set_screen(p, (int)lround(fraction * 100));
        }
        break;
    case ISLAND_HIT_VOLUME:
        if (p->audio && p->expanded && scene.audio.has_output) {
            start_drag(p, DRAG_VOLUME, x, y);
            p->volume_percent = -1;
            set_drag_volume(p, &scene, x, TRUE);
        }
        break;
    case ISLAND_HIT_OUTPUT_MUTE:
        if (p->audio && scene.audio.has_output)
            island_audio_toggle_output_mute(p->audio);
        break;
    case ISLAND_HIT_INPUT_MUTE:
        if (p->audio && scene.audio.has_input)
            island_audio_toggle_input_mute(p->audio);
        break;
    }
}

static void drag_at(Preview *p, double dx, double dy, gboolean final)
{
    if (p->drag_kind == DRAG_NONE || !isfinite(dx) || !isfinite(dy))
        return;
    const double x = p->drag_x + dx;
    pointer_move(NULL, x, p->drag_y + dy, p);
    const IslandScene scene = scene_now(p);
    if (p->drag_kind == DRAG_VOLUME) {
        set_drag_volume(p, &scene, x, final);
    } else if (p->drag_kind == DRAG_BRIGHTNESS) {
        const double fraction = island_view_brightness_fraction(&scene, x);
        if (isfinite(fraction))
            set_screen(p, (int)lround(fraction * 100));
    } else if (seek_is_current(p, &scene.media)) {
        p->seek_fraction = island_view_seek_fraction(&scene, x);
        if (final)
            island_media_seek(p->media, p->seek_fraction);
        else
            gtk_widget_queue_draw(p->area);
    }
}

static void drag_begin(GtkGestureDrag *gesture, double x, double y, Preview *p)
{
    if (gesture && !activate_canvas(p, GTK_EVENT_CONTROLLER(gesture)))
        return;
    x /= zoom(p);
    y /= zoom(p);
    p->notice_press.hit = 0;
    if (gesture && p->expanded && p->scene.expansion >= .85 && page_input_ready(p) &&
        p->scene.page == PAGE_NOTIFICATIONS) {
        const int hit = island_view_notice_hit(&p->scene, x, y);
        if (hit) {
            /* Commit on release, not on the start of a drag or a scroll. */
            const int slot = notice_hit_slot(hit);
            p->notice_press = (NoticePress){.hit = hit, .x = x, .y = y,
                .offset = p->scene.notice_offset, .mode = p->scene.notice_mode,
                .id = slot >= 0 ? p->notice_ids[slot] : p->notice_detail_id,
                .revision = slot >= 0 ? p->notice_revisions[slot] : p->notice_detail_revision};
            return;
        }
    }
    dispatch_press(x, y, p);
    update_button(p);
}

static void drag_update(GtkGestureDrag *gesture, double dx, double dy, Preview *p)
{
    (void)gesture;
    if (hypot(dx, dy) > 8)
        p->notice_press.hit = 0;
    drag_at(p, dx / zoom(p), dy / zoom(p), FALSE);
}

static void finish_drag(Preview *p)
{
    if (p->drag_kind == DRAG_NONE)
        return;
    if (p->drag_kind == DRAG_SEEK)
        gtk_widget_queue_draw(p->area);
    p->drag_kind = DRAG_NONE;
    check_pointer(p);
    update_slider(p);
    update_button(p);
    finish_deferred_focus(p);
}

static void drag_end(GtkGestureDrag *gesture, double dx, double dy, Preview *p)
{
    (void)gesture;
    const NoticePress press = p->notice_press;
    p->notice_press.hit = 0;
    if (press.hit && p->expanded && p->scene.expansion >= .85 && page_input_ready(p) &&
        p->scene.page == PAGE_NOTIFICATIONS && !p->swiping && hypot(dx, dy) <= 8 &&
        press.offset == p->scene.notice_offset && press.mode == p->scene.notice_mode) {
        const int slot = notice_hit_slot(press.hit);
        if ((slot < 0 ? p->notice_detail_id : p->notice_ids[slot]) == press.id &&
            (slot < 0 ? p->notice_detail_revision : p->notice_revisions[slot]) == press.revision &&
            island_view_notice_hit(&p->scene, press.x + dx / zoom(p), press.y + dy / zoom(p)) == press.hit)
            dispatch_press(press.x + dx / zoom(p), press.y + dy / zoom(p), p);
    }
    drag_at(p, dx / zoom(p), dy / zoom(p), TRUE);
    finish_drag(p);
}

static void drag_cancel(GtkGesture *gesture, GdkEventSequence *sequence, Preview *p)
{
    (void)gesture;
    (void)sequence;
    p->notice_press.hit = 0;
    finish_drag(p);
}

static gboolean key_pressed(GtkEventControllerKey *controller, guint keyval,
                            guint keycode, GdkModifierType state, Preview *p)
{
    if (controller && gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller)) != GTK_WIDGET(p->window))
        return FALSE;
    (void)keycode;
    const GdkModifierType modifiers = state & gtk_accelerator_get_default_mod_mask();
    if ((keyval == GDK_KEY_v || keyval == GDK_KEY_V) &&
        modifiers == GDK_CONTROL_MASK)
        return shelf_import(p, TRUE);
    if (p->smoke)
        return FALSE;
    const gboolean held = p->notice_key_held;
    if (controller && center_activation_key(keyval))
        p->notice_key_held = TRUE;
    if (center_key(p, keyval, modifiers, held))
        return TRUE;
    if (keyval != GDK_KEY_Escape)
        return FALSE;
    if (p->scene.sources_open) {
        close_sources(p);
        return TRUE;
    }
    if (p->hover_id || p->preview_hover) {
        cancel_hover(p);
        return TRUE;
    }
    if (!p->expanded && !p->auto_closing)
        return FALSE;
    set_expanded(p, FALSE);
    return TRUE;
}

static void mapped(GtkWidget *widget, Preview *p)
{
    if (!p->smoke || widget != GTK_WIDGET(p->window))
        return;
    g_print("smoke: mapped\n");
    set_expanded(p, TRUE);
}

static gboolean smoke_timeout(gpointer data)
{
    Preview *p = data;
    p->smoke_timeout_id = 0;
    g_printerr("smoke: timed out before mapping and transitions completed\n");
    g_main_loop_quit(p->loop);
    return G_SOURCE_REMOVE;
}

static gboolean close_window(GtkWindow *window, Preview *p)
{
    (void)window;
    g_main_loop_quit(p->loop);
    return TRUE;
}

static gboolean stop_loop(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_CONTINUE;
}

#ifdef ORBIT_RUST_ENTRY
static gboolean settings_tooltip(GtkWidget *area, int x, int y, gboolean keyboard,
                                 GtkTooltip *tooltip, Preview *p)
{
    if (keyboard || !p->expanded || area != p->area)
        return FALSE;
    const IslandScene scene = scene_now(p);
    if (!island_view_settings_hit(&scene, x / zoom(p), y / zoom(p)))
        return FALSE;
    gtk_tooltip_set_text(tooltip, island_view_settings_label());
    return TRUE;
}
#endif

static void sync_canvas_touchpad(Preview *p, GtkWidget *area)
{
    GtkEventController *swipe = g_object_get_data(G_OBJECT(area), "orbit-swipe-controller");
    if (p->touchpad && !swipe) {
        swipe = gtk_event_controller_legacy_new();
        gtk_event_controller_set_propagation_phase(swipe, GTK_PHASE_CAPTURE);
        g_signal_connect(swipe, "event", G_CALLBACK(swipe_event), p);
        gtk_widget_add_controller(area, swipe);
        /* The canvas owns the controller for exactly as long as it is attached. */
        g_object_set_data(G_OBJECT(area), "orbit-swipe-controller", swipe);
    } else if (!p->touchpad && swipe) {
        g_object_set_data(G_OBJECT(area), "orbit-swipe-controller", NULL);
        gtk_widget_remove_controller(area, swipe);
    }
}

static void bind_canvas(Preview *p, GtkWindow *window, GtkWidget *area, GdkMonitor *monitor,
                        int offset, gboolean reserve_space)
{
    gtk_widget_add_css_class(GTK_WIDGET(window), "dynamic-island-preview");
    gtk_window_set_decorated(window, FALSE);
    gtk_window_set_resizable(window, FALSE);
    const int pad = p->scene.shadow ? SHADOW_PAD : 0;
    const int width = ceil((viewport_width(&p->scene) + 2 * pad) * zoom(p));
    const int height = ceil((viewport_height(&p->scene) + pad) * zoom(p));
    gtk_window_set_default_size(window, width, height);
    gtk_layer_init_for_window(window);
    gtk_layer_set_namespace(window, "dynamic-island-preview");
    gtk_layer_set_layer(window, GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_margin(window, GTK_LAYER_SHELL_EDGE_TOP, offset);
    gtk_layer_set_exclusive_zone(window, reserve_space ? CLOCK_HEIGHT : 0);
    gtk_layer_set_keyboard_mode(window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    if (monitor)
        gtk_layer_set_monitor(window, monitor);
    gtk_widget_set_size_request(area, width, height);
    gtk_window_set_child(window, area);
#ifdef ORBIT_RUST_ENTRY
    gtk_widget_set_has_tooltip(area, TRUE);
    g_signal_connect(area, "query-tooltip", G_CALLBACK(settings_tooltip), p);
#endif
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(pointer_enter), p);
    g_signal_connect(motion, "motion", G_CALLBACK(pointer_enter), p);
    g_signal_connect(motion, "leave", G_CALLBACK(pointer_leave), p);
    gtk_widget_add_controller(area, motion);
    GtkEventController *scroll = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_VERTICAL | GTK_EVENT_CONTROLLER_SCROLL_DISCRETE);
    g_signal_connect(scroll, "scroll-begin", G_CALLBACK(scroll_begin), p);
    g_signal_connect(scroll, "scroll", G_CALLBACK(scroll_volume), p);
    gtk_widget_add_controller(area, scroll);
    GtkGesture *drag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), GDK_BUTTON_PRIMARY);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(drag_begin), p);
    g_signal_connect(drag, "drag-update", G_CALLBACK(drag_update), p);
    g_signal_connect(drag, "drag-end", G_CALLBACK(drag_end), p);
    g_signal_connect(drag, "cancel", G_CALLBACK(drag_cancel), p);
    gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(drag));
    if (!p->scene.no_file_shelf) {
        GtkDropTarget *target = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
        g_signal_connect(target, "enter", G_CALLBACK(file_enter), p);
        g_signal_connect(target, "motion", G_CALLBACK(file_enter), p);
        g_signal_connect(target, "leave", G_CALLBACK(file_leave), p);
        g_signal_connect(target, "drop", G_CALLBACK(file_drop), p);
        gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(target));
        GtkDragSource *source = gtk_drag_source_new();
        gtk_drag_source_set_actions(source, GDK_ACTION_COPY);
        g_signal_connect(source, "prepare", G_CALLBACK(file_prepare), p);
        g_signal_connect(source, "drag-begin", G_CALLBACK(export_begin), p);
        g_signal_connect(source, "drag-end", G_CALLBACK(export_end), p);
        gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(source));
    }
    sync_canvas_touchpad(p, area);
    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(key_pressed), p);
    g_signal_connect(key, "key-released", G_CALLBACK(key_released), p);
    gtk_widget_add_controller(GTK_WIDGET(window), key);
    GtkEventController *keyboard_focus = gtk_event_controller_focus_new();
    g_signal_connect(keyboard_focus, "leave", G_CALLBACK(center_focus_left), p);
    gtk_widget_add_controller(GTK_WIDGET(window), keyboard_focus);
    g_signal_connect_after(window, "realize", G_CALLBACK(realized), p);
    g_signal_connect(window, "map", G_CALLBACK(mapped), p);
    g_signal_connect(window, "close-request", G_CALLBACK(close_window), p);
}

static int output_rank(const char *name, const char *preferred)
{
    if (!name)
        return 0;
    if (preferred && g_str_equal(name, preferred))
        return 3;
    if (g_str_equal(name, "eDP-2"))
        return 2;
    return g_str_has_prefix(name, "eDP-") || g_str_has_prefix(name, "LVDS-") ||
           g_str_has_prefix(name, "DSI-");
}

static GdkMonitor *target_monitor(const Preview *p)
{
    GdkMonitor *best = NULL;
    int score = -1;
    for (guint i = 0; i < g_list_model_get_n_items(p->monitors); ++i) {
        g_autoptr(GdkMonitor) monitor = g_list_model_get_item(p->monitors, i);
        int rank = output_rank(gdk_monitor_get_connector(monitor), p->connector);
        if (rank > score && gdk_monitor_is_valid(monitor)) {
            g_set_object(&best, monitor);
            score = rank;
        }
    }
    return best;
}

static const char *requested_monitor_connector(const LiveSettings *live)
{
    return live->output_mode == OUTPUT_FIXED && live->monitor_connector && *live->monitor_connector
        ? live->monitor_connector : NULL;
}

static gboolean output_settings_available(const Preview *p, const LiveSettings *live)
{
    const char *connector = requested_monitor_connector(live);
    if (!p->monitors || !connector)
        return TRUE;
    for (guint i = 0; i < g_list_model_get_n_items(p->monitors); ++i) {
        g_autoptr(GdkMonitor) monitor = g_list_model_get_item(p->monitors, i);
        if (gdk_monitor_is_valid(monitor) && g_strcmp0(gdk_monitor_get_connector(monitor), connector) == 0)
            return TRUE;
    }
    return FALSE;
}

static gboolean output_busy(const Preview *p)
{
    return p->exporting || p->panel.drop_active || p->swiping || p->drag_kind != DRAG_NONE ||
           p->tools.view.camera_on || p->tools.view.recording || p->tools.view.finalizing;
}

static void resize_canvas(Preview *p, GtkWindow *window, const LiveSettings *live)
{
    const int pad = p->scene.shadow ? SHADOW_PAD : 0;
    const int width = ceil((viewport_width(&p->scene) + 2 * pad) * zoom(p));
    const int height = ceil(((window == p->notice_window ? 86 : viewport_height(&p->scene)) + pad) * zoom(p));
    gtk_layer_set_margin(window, GTK_LAYER_SHELL_EDGE_TOP, live->offset);
    if (window != p->notice_window)
        gtk_layer_set_exclusive_zone(window, live->reserve_space ? CLOCK_HEIGHT : 0);
    gtk_window_set_default_size(window, width, height);
    gtk_widget_set_size_request(gtk_window_get_child(window), width, height);
}

typedef struct {
    gboolean replace_favorites;
    IslandFavorites favorites;
    PreparedSensorSettings sensors;
    gboolean replace_monitor_connector;
    char *monitor_connector;
    IslandNotificationsSettings *notifications;
} PreparedLiveSettings;

static void prepared_live_settings_clear(PreparedLiveSettings *prepared)
{
    island_favorites_clear(&prepared->favorites);
    prepared_sensor_settings_clear(&prepared->sensors);
    g_free(prepared->monitor_connector);
    g_clear_pointer(&prepared->notifications, island_notifications_settings_free);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(PreparedLiveSettings, prepared_live_settings_clear)

static const IslandFavoriteIds empty_favorite_apps = {0};

static const IslandFavoriteIds *visible_favorite_apps(const LiveSettings *live)
{
    return live->no_favorites || live->no_quick_tools ? &empty_favorite_apps : &live->favorite_apps;
}

static void prepare_live_settings(const Preview *p, const LiveSettings *live,
                                  PreparedLiveSettings *prepared)
{
    const IslandFavoriteIds *ids = visible_favorite_apps(live);
    prepared->replace_favorites = p->tools.area &&
        memcmp(&p->favorite_apps, ids, sizeof *ids) != 0;
    if (prepared->replace_favorites)
        prepared->favorites = island_tools_prepare_favorites(p->tools.area, ids, app_image);
    prepare_sensor_settings(p, live, &prepared->sensors);
    prepared->notifications = island_notifications_prepare_settings(p->notifications,
        !live->no_notification_center, !live->no_app_fallback, live->hide_app_content,
        live->allow_apps, live->block_apps);
    const char *connector = requested_monitor_connector(live);
    prepared->replace_monitor_connector = g_strcmp0(p->connector, connector) != 0;
    if (prepared->replace_monitor_connector)
        prepared->monitor_connector = g_strdup(connector);
}

static gboolean sync_outputs(gpointer data);

static void apply_output_settings(Preview *p, const LiveSettings *live, PreparedLiveSettings *prepared)
{
    const gboolean follow_pointer = live->output_mode == OUTPUT_POINTER;
    const gboolean all_monitors = live->output_mode == OUTPUT_ALL;
    const gboolean outputs_changed = prepared->replace_monitor_connector ||
        p->follow_pointer != follow_pointer || p->all_monitors != all_monitors;
    if (prepared->replace_monitor_connector) {
        g_free(p->connector);
        p->connector = g_steal_pointer(&prepared->monitor_connector);
    }
    p->follow_pointer = follow_pointer;
    p->all_monitors = all_monitors;
    if (p->touchpad != live->touchpad) {
        p->touchpad = live->touchpad;
        if (p->window) {
            sync_canvas_touchpad(p, p->area);
            for (GList *l = p->satellites; l; l = l->next)
                sync_canvas_touchpad(p, gtk_window_get_child(l->data));
        }
    }
    if (outputs_changed && p->window && p->monitors)
        sync_outputs(p);

}

static void apply_inbox_settings(Preview *p, const LiveSettings *live,
                                 IslandNotificationsSettings *prepared)
{
    if (!prepared)
        return;
    /* The scene borrows banner and center data, including secondary labels. */
    p->scene.app_name = p->scene.app_title = p->scene.app_body = NULL;
    p->scene.app_action = FALSE;
    p->scene.notices = NULL;
    for (guint i = 0; i < ISLAND_NOTICE_ROWS; ++i) {
        g_clear_pointer(&p->notice_rows[i].icon, cairo_surface_destroy);
        p->notice_rows[i] = (IslandNoticeRow){0};
        p->notice_ids[i] = 0;
        p->notice_revisions[i] = 0;
    }
    reset_center_detail(p);
    island_notifications_apply_settings(p->notifications, prepared);
    if (p->banner_id) {
        const IslandMessage *head = island_notifications_peek(p->notifications);
        /* Do not start a banner or restart the current deadline on reload. */
        display_message(p, head && head->id == p->banner_id && head->revision == p->banner_revision ?
                        head : NULL, 0);
    }
    p->scene.notification_center = !live->no_notification_center;
    if (p->scene.notification_center)
        sync_center(p);
    else {
        p->scene.notice_count = p->scene.notice_offset = p->scene.notice_unread = 0;
        if (p->scene.page == PAGE_NOTIFICATIONS) {
            /* Do not use the now-hidden center for an outgoing transition. */
            p->scene.page = PAGE_HOME;
            p->scene.previous_page = PAGE_HOME;
            p->scene.page_progress = 1;
            p->scene.page_transition = FALSE;
            p->page_started = 0;
        } else if (p->scene.previous_page == PAGE_NOTIFICATIONS) {
            p->scene.previous_page = p->scene.page;
            p->scene.page_progress = 1;
            p->scene.page_transition = FALSE;
            p->page_started = 0;
        }
    }
}

static void apply_policy_settings(Preview *p, const LiveSettings *live, PreparedLiveSettings *prepared)
{
    if (p->app_dnd != live->app_dnd)
        p->tools.view.state[3] = live->app_dnd;
    p->app_dnd = live->app_dnd;
    p->no_quick_dnd = live->no_quick_dnd;
    p->no_fullscreen_alerts = live->no_fullscreen_alerts;
    p->game_allow = live->game_allow;
    p->fullscreen_allow = live->fullscreen_allow;
    p->banner_seconds = live->banner_seconds;
    p->no_native_sound = live->no_native_sound;
    island_notifications_set_banner_policy(p->notifications, p->banner_seconds, p->no_native_sound);
    if (prepared->replace_favorites) {
        island_tools_replace_favorites(&p->tools, &prepared->favorites);
        p->favorite_apps = *visible_favorite_apps(live);
    }
    sync_quick_tools(p);
}

static void sync_backend_refresh(Preview *p)
{
    const gboolean needed = p->media || p->audio || p->power_id || p->sensors_id ||
        p->radio || p->notifications || p->privacy || p->profile_watch ||
        p->layout_watch || p->fcitx || p->scene.quick;
    if (!needed)
        g_clear_handle_id(&p->refresh_id, g_source_remove);
    else if (!p->refresh_id)
        p->refresh_id = g_timeout_add(REFRESH_MS, refresh_backends, p);
}

static void apply_settings(Preview *p, const LiveSettings *live, PreparedLiveSettings *prepared)
{
    p->compact_hold_seconds = live->compact_hold_seconds;
    if (p->compact_remember_pin != live->compact_remember_pin)
        p->scene.pin_store_failed = FALSE;
    p->compact_remember_pin = live->compact_remember_pin;
    p->scene.compact_performance_style = live->compact_performance_style;
    p->scene.compact_performance_order = live->compact_performance_order;
    p->scene.performance_colors = live->performance_colors;
    if (live->compact_performance_style == ISLAND_PERFORMANCE_MINIMAL) {
        p->gauge_started = 0;
        p->scene.display_gauges_animated = FALSE;
    }
    const gboolean radius_changed = p->corner_radius != live->corner_radius;
    const gboolean blur_changed = p->blur_enabled != live->blur_enabled;
    const gboolean motion_changed = p->motion != live->motion;
    const int old_viewport_height = viewport_height(&p->scene);
    const gboolean resize = p->scene.dynamic_motion != (live->motion == MOTION_DYNAMIC) ||
        p->ui_scale != live->ui_scale || p->scene.shadow != live->shadow ||
        (p->window && (gtk_layer_get_margin(p->window, GTK_LAYER_SHELL_EDGE_TOP) != live->offset ||
         gtk_layer_get_exclusive_zone(p->window) != (live->reserve_space ? CLOCK_HEIGHT : 0)));
    if (motion_changed || live->interaction.no_auto_open ||
        p->interaction.hover_delay_ms != live->interaction.hover_delay_ms)
        g_clear_handle_id(&p->hover_id, g_source_remove);
    if (motion_changed || live->interaction.no_hover_preview)
        p->preview_hover = FALSE;
    if (p->close_id && p->close_delay_ms != live->close_delay_ms) {
        g_clear_handle_id(&p->close_id, g_source_remove);
        p->close_id = g_timeout_add(live->close_delay_ms, close_later, p);
    }
    if ((!p->panel.no_shelf_add && live->no_shelf_add) ||
        (!p->panel.no_shelf_paste && live->no_shelf_paste))
        shelf_cancel_import(p);
    if (p->pointer_present && p->ui_scale != live->ui_scale) {
        p->pointer_x *= (double)p->ui_scale / live->ui_scale;
        p->pointer_y *= (double)p->ui_scale / live->ui_scale;
    }
    p->interaction = live->interaction;
    p->motion = live->motion;
    p->default_page = live->default_page;
    p->ui_scale = live->ui_scale;
    p->corner_radius = live->corner_radius;
    p->close_delay_ms = live->close_delay_ms;
    p->low_threshold = live->low_threshold;
    p->shelf_edge = live->shelf_edge;
    p->no_expanded_clock = live->no_expanded_clock;
    p->no_resume_page = live->no_resume_page;
    p->no_page_transition = live->no_page_transition;
    p->no_context_open = live->no_context_open;
    p->no_button_hover = live->no_button_hover;
    p->no_month_slide = live->no_month_slide;
    p->no_timer_progress = live->no_timer_progress;
    p->no_timer_alerts = live->no_timer_alerts;
    p->banner_hold = live->banner_hold;
    p->no_media_alerts = live->no_media_alerts;
    p->no_mic_level = live->no_mic_level;
    p->no_device_alerts = live->no_device_alerts;
    p->no_audio_alerts = live->no_audio_alerts;
    p->no_dnd_alerts = live->no_dnd_alerts;
    p->no_shuffle_control = live->no_shuffle_control;
    p->no_repeat_control = live->no_repeat_control;
    p->no_cover_transition = live->no_cover_transition;
    p->no_player_badge = live->no_player_badge;
    p->cover_zoom = live->cover_zoom;
    p->blur_enabled = live->blur_enabled;
    p->no_spectrum = live->no_spectrum;
    p->no_power_alerts = live->no_power_alerts;
    p->no_low_battery = live->no_low_battery;
    p->scene.font_scale = live->font_scale;
    p->scene.cover_scale = live->cover_scale;
    p->scene.cover_radius = live->cover_radius;
    p->scene.shadow = live->shadow;
    p->scene.auto_sliders = live->auto_sliders;
    p->scene.banner_close = live->banner_close;
    p->scene.cover_vinyl = live->cover_vinyl;
    p->scene.show_battery = live->show_battery;
    p->panel.no_shelf_add = live->no_shelf_add;
    p->panel.no_shelf_paste = live->no_shelf_paste;
    memcpy(p->scene.page_order, live->page_order, sizeof live->page_order);
    g_strlcpy(p->live_family, live->font_family, sizeof p->live_family);
    g_strlcpy(p->live_clock, live->clock_font, sizeof p->live_clock);
    g_strlcpy(p->live_weight, live->font_weight, sizeof p->live_weight);
    g_strlcpy(p->live_shape, live->cover_shape, sizeof p->live_shape);
    p->scene.font_family = *p->live_family ? p->live_family : NULL;
    p->scene.clock_font = *p->live_clock ? p->live_clock : NULL;
    p->scene.font_weight = *p->live_weight ? p->live_weight : NULL;
    p->scene.cover_shape = *p->live_shape ? p->live_shape : NULL;
    p->scene.expanded_clock = p->no_expanded_clock ? NULL : p->clock_time;
    p->scene.round_top = live->offset > 0;
    p->scene.dynamic_motion = p->motion == MOTION_DYNAMIC;
    p->scene.elastic_motion = p->motion == MOTION_SMOOTH || p->scene.dynamic_motion;
    p->tools.motion = p->motion != MOTION_OFF;
    p->tools.bounce = p->scene.dynamic_motion;
    if (p->motion == MOTION_OFF) {
        p->gauge_started = p->press_started = 0;
        p->scene.display_gauges_animated = FALSE;
        p->scene.button_press = 0;
        if (p->slider_started)
            sample_slider(p, g_get_monotonic_time());
    }
    if (!p->scene.cover_vinyl || p->motion == MOTION_OFF) {
        p->spinning = FALSE;
        p->spin_frame = 0;
    }
    if (!p->cover_zoom || p->motion == MOTION_OFF) {
        p->zoom_started = 0;
        p->zoom_target = p->scene.cover_hover = 0;
    }
    if (p->no_cover_transition || p->motion == MOTION_OFF) {
        p->cover_started = 0;
        g_clear_pointer(&p->scene.previous_cover, cairo_surface_destroy);
    }
    if (p->no_page_transition || p->motion == MOTION_OFF) {
        p->page_started = 0;
        p->scene.page_transition = FALSE;
        p->scene.page_progress = 1;
    }
    if (p->no_month_slide || p->motion == MOTION_OFF) {
        p->month_started = 0;
        p->panel.slide_direction = 0;
        p->panel.slide_progress = 1;
    }
    if (!p->scene.auto_sliders) {
        p->slider_started = p->slider_target = p->context_slider = 0;
        p->scene.slider_kind = p->scene.slider_progress = 0;
    }
    if (p->no_button_hover) {
        p->scene.hover_button = (cairo_rectangle_t){0};
        p->panel.hover_day = 0;
        if (p->area)
            gtk_widget_set_cursor_from_name(p->area, NULL);
    }
    p->panel.capacity = live->shelf_capacity;
    island_timer_set_defaults(&p->timer, live->countdown, live->focus_minutes, live->break_minutes);
    if (p->scene.time_tools != live->time_tools) {
        p->scene.time_tools = live->time_tools;
        p->scene.time_mode = live->time_tools ? p->recent_timer : 3;
        if (!live->time_tools)
            cancel_notice(p, EVENT_TIMER, 0);
    }
    apply_tools_settings(p, live);
    apply_shelf_thumbnail_setting(p, live->no_shelf_thumbnails);
    apply_policy_settings(p, live, prepared);
    apply_inbox_settings(p, live, prepared->notifications);
    configure_player_helpers(p, live->no_player_switcher, live->no_tab_sources,
                             live->no_raise_player, FALSE);
    if (p->no_media_volume != live->no_media_volume)
        configure_media_volume(p, live->no_media_volume);
    configure_artwork_and_lyrics(p, live->no_artwork, live->synced_lyrics);
    configure_calendar(p, live->no_calendar, live->calendar_events,
                       live->calendar_holiday_groups, live->lunar_dates);
    apply_sensor_settings(p, live, &prepared->sensors);
    if (!p->window) {
        apply_output_settings(p, live, prepared);
        sync_alert_policy(p);
        return;
    }
    const gboolean resize_viewport = resize || old_viewport_height != viewport_height(&p->scene);
    if (resize_viewport) {
        resize_canvas(p, p->window, live);
        for (GList *l = p->satellites; l; l = l->next)
            resize_canvas(p, l->data, live);
        if (p->notice_window)
            resize_canvas(p, p->notice_window, live);
    }
    apply_output_settings(p, live, prepared);
    sync_alert_policy(p);
    if (blur_changed && p->artwork && !p->no_artwork)
        artwork_changed(p);
    if (!p->smoke && !p->scene.demo_media) {
        const gboolean need_power = !p->no_power_alerts || p->scene.show_battery || !p->no_low_battery;
        if (!need_power)
            g_clear_handle_id(&p->power_id, g_source_remove);
        else if (!p->power_id) {
            check_power(p);
            p->power_id = g_timeout_add_seconds(2, check_power, p);
        }
    }
    sync_backend_refresh(p);
    /* Never interpret an in-flight easing curve as a spring or vice versa. */
    IslandMediaSnapshot media = media_snapshot(p);
    if (motion_changed || resize_viewport || radius_changed) {
        p->animation_started = 0;
        p->auto_closing = FALSE;
        p->target = target_geometry(p, media);
        p->music_target = compact_playing(&p->scene, media);
        p->scene.music_progress = p->music_target;
        apply_geometry(p, p->target);
    }
    retarget_geometry(p, media, 180000);
    update_input_region(p);
    update_slider(p);
    update_button(p);
}

static void apply_live_options(Preview *p, const OrbitLiveOptions *options)
{
    g_auto(PreparedLiveSettings) prepared = {0};
    if (options->native)
        prepare_live_settings(p, options->native, &prepared);
    p->scene.background_rgb = options->background_rgb;
    p->scene.accent_rgb = options->accent_rgb;
    p->scene.surface_opacity = options->background_opacity / 100.0;
    p->scene.hide_border = !options->notch_border;
    if (options->native)
        apply_settings(p, options->native, &prepared);
    p->interaction.volume_step = options->volume_step;
    if (p->cover_accent != options->cover_accent) {
        p->cover_accent = options->cover_accent;
        cairo_surface_t *cover = p->cover_accent && p->artwork ?
            island_artwork_get(p->artwork, p->cover_uri) : NULL;
        p->cover_color = cover ? island_artwork_accent(cover) : 0;
    }
    queue_compact_draw(p);
    if (p->notice_window)
        gtk_widget_queue_draw(gtk_window_get_child(p->notice_window));
}

static const char *control_command(OrbitCommand command, gboolean *expanded,
                                   OrbitApplyResult *apply, const char *fingerprint, gpointer data)
{
    Preview *p = data;
    *expanded = p->expanded;
    if (apply)
        *apply = ORBIT_APPLY_UNCONFIRMED;
    if (command == ORBIT_STATUS)
        return NULL;
    /* A notification release still uses the coordinates captured at press time. */
    if (output_busy(p) || (command == ORBIT_RELOAD && (p->notice_press.hit ||
        p->screen_write_id || p->screen_child_id || island_tools_photo_pending(&p->tools) ||
        island_controls_command_pending(p->tools.controls)))) {
        if (apply && command == ORBIT_RELOAD)
            *apply = ORBIT_APPLY_BUSY;
        return "Finish the current drag, gesture or camera session first.";
    }
    if (command == ORBIT_RELOAD) {
        if (!p->reload)
            return "Reload requires the Rust build.";
        g_auto(LiveSettings) native = {0};
        OrbitLiveOptions options = { .native = &native };
        p->reload_error[0] = '\0';
        const int status = p->reload(p->reload_data, fingerprint, &options, p->reload_error,
                                     sizeof p->reload_error);
        if (status) {
            if (apply && status == ORBIT_RELOAD_RESTART)
                *apply = ORBIT_APPLY_RESTART;
            else if (apply && status == ORBIT_RELOAD_SNAPSHOT_MISMATCH)
                *apply = ORBIT_APPLY_SNAPSHOT_MISMATCH;
            p->reload_error[sizeof p->reload_error - 1] = '\0';
            return *p->reload_error ? p->reload_error : "Could not reload the configuration.";
        }
        /* Preflight the whole snapshot before changing even the first color.
         * A callback without native storage only supplies the scalar options. */
        if (options.native) {
            if (!output_settings_available(p, &native)) {
                if (apply)
                    *apply = ORBIT_APPLY_BLOCKED;
                return "Connect the requested display or choose another monitor.";
            }
            if (!native.time_tools && island_timer_in_use(&p->timer)) {
                if (apply)
                    *apply = ORBIT_APPLY_TIMER;
                return "Reset active or paused timers before disabling time tools.";
            }
            if (native.shelf_capacity < p->panel.count) {
                if (apply)
                    *apply = ORBIT_APPLY_CAPACITY;
                return "Remove shelf items or increase shelf capacity.";
            }
#ifdef ORBIT_RUST_ENTRY
            /* Commit the pin state only after every runtime guard passed. */
            if (p->compact_remember_pin != native.compact_remember_pin &&
                !orbit_pin_save(p->pin_state_home, p->pin_session, native.compact_remember_pin ?
                                compact_pin_kind(&p->display) : ORBIT_DISPLAY_AUTO)) {
                if (apply)
                    *apply = ORBIT_APPLY_PIN_STORE;
                return "Could not update the saved pin. Check write access to the Orbit state directory.";
            }
#endif
        }
        apply_live_options(p, &options);
        if (apply)
            *apply = options.overridden ? ORBIT_APPLY_OVERRIDDEN : ORBIT_APPLY_CONFIRMED;
        return NULL;
    }
    if (command == ORBIT_QUIT) {
        g_main_loop_quit(p->loop);
        return NULL;
    }
    const gboolean open = command == ORBIT_EXPAND || (command == ORBIT_TOGGLE && !p->expanded);
    if (open) {
        if (p->focus != ISLAND_FOCUS_NORMAL || p->focus_deferred)
            return "Orbit is hidden by the fullscreen or game policy.";
        /* A shortcut can arrive with the mouse far from the overlay. Let the
         * user reach it before the normal pointer-leave delay takes over. */
        g_clear_handle_id(&p->close_id, g_source_remove);
        p->waiting_for_pointer = !pointer_inside(p);
        open_compact(p);
    } else {
        cancel_hover(p);
        set_expanded(p, FALSE);
    }
    *expanded = p->expanded;
    return NULL;
}

static void apply_focus(Preview *p, IslandFocus focus)
{
    p->focus_deferred = focus != ISLAND_FOCUS_NORMAL && output_busy(p);
    if (p->focus_deferred || p->focus == focus)
        return;
    p->focus = focus;
    if (focus != ISLAND_FOCUS_NORMAL) {
        pointer_leave(NULL, p);
        set_expanded(p, FALSE);
        /* Do not wait for a compositor frame on a covered TOP layer. */
        p->animation_started = 0;
        apply_geometry(p, p->target);
    }
    sync_alert_policy(p);
    if (p->window)
        update_input_region(p);
    retarget_geometry(p, media_snapshot(p), 180000);
    gtk_widget_queue_draw(p->area);
}

static void finish_deferred_focus(Preview *p)
{
    if (p->focus_deferred && !output_busy(p))
        apply_focus(p, window_focus(p, p->window));
}

static void sync_focus(Preview *p)
{
    apply_focus(p, window_focus(p, p->window));
    for (GList *l = p->satellites; l; l = l->next) {
        GtkWindow *window = l->data;
        if (window_focus(p, window) != ISLAND_FOCUS_NORMAL &&
            gtk_widget_get_realized(GTK_WIDGET(window)))
            notice_realized(GTK_WIDGET(window), NULL);
        gtk_widget_queue_draw(gtk_window_get_child(window));
    }
}

static void visibility_changed(const char *monitors, const char *clients, gpointer data)
{
    Preview *p = data;
    g_clear_pointer(&p->focus_outputs, g_hash_table_unref);
    if (monitors && clients)
        p->focus_outputs = island_focus_outputs(monitors, clients, !p->no_hide_fullscreen,
                                               !p->no_hide_games, p->game_apps, p->hide_exceptions);
    sync_focus(p);
}

static void sync_visibility_watch(Preview *p, gboolean policy_changed)
{
    if (p->no_hide_games && p->no_hide_fullscreen) {
        g_clear_pointer(&p->visibility, island_visibility_free);
        if (p->focus_outputs || p->focus != ISLAND_FOCUS_NORMAL || p->focus_deferred)
            visibility_changed(NULL, NULL, p);
    } else if (!p->visibility) {
        p->visibility = island_visibility_new(visibility_changed, p);
    } else if (policy_changed) {
        island_visibility_refresh(p->visibility);
    }
}

static void move_output(Preview *p, GdkMonitor *monitor)
{
    if (!monitor || !gdk_monitor_is_valid(monitor) || gtk_layer_get_monitor(p->window) == monitor)
        return;
    pointer_leave(NULL, p);
    gtk_layer_set_monitor(p->window, monitor);
    if (p->notice_window)
        gtk_layer_set_monitor(p->notice_window, monitor);
    sync_focus(p);
    g_clear_pointer(&p->input_region, cairo_region_destroy);
    update_input_region(p);
    gtk_widget_queue_draw(p->area);
}

static void follow_position(int x, int y, gpointer data)
{
    Preview *p = data;
    if (!p->follow_pointer || output_busy(p) || p->expanded || p->scene.expansion > 0)
        return;
    for (guint i = 0; i < g_list_model_get_n_items(p->monitors); i++) {
        g_autoptr(GdkMonitor) monitor = g_list_model_get_item(p->monitors, i);
        if (!gdk_monitor_is_valid(monitor))
            continue;
        GdkRectangle r;
        gdk_monitor_get_geometry(monitor, &r);
        if (gdk_rectangle_contains_point(&r, x, y)) {
            move_output(p, monitor);
            return;
        }
    }
}

/* Transfer the interactive role without remapping either surface under the
 * pointer. Controllers always refer to one Preview and one set of services. */
static gboolean activate_canvas(Preview *p, GtkEventController *controller)
{
    GtkWidget *area = gtk_event_controller_get_widget(controller);
    if (area == p->area)
        return p->focus == ISLAND_FOCUS_NORMAL;
    GList *link = g_list_find(p->satellites, gtk_widget_get_root(area));
    if (!link || output_busy(p) || window_focus(p, link->data) != ISLAND_FOCUS_NORMAL)
        return FALSE;
    pointer_leave(NULL, p);
    if (p->expanded)
        set_expanded(p, FALSE);
    GtkWindow *next = link->data;
    link->data = p->window;
    gtk_widget_set_cursor_from_name(p->area, NULL);
    gtk_widget_queue_draw(p->area);
    const gboolean ticking = p->tick_id != 0;
    if (ticking) {
        gtk_widget_remove_tick_callback(p->area, p->tick_id);
        p->tick_id = 0;
    }
    p->window = next;
    p->area = area;
    sync_focus(p);
    if (p->tools.area)
        p->tools.area = area;
    if (p->notice_window)
        gtk_layer_set_monitor(p->notice_window, gtk_layer_get_monitor(next));
    p->animation_started = 0;
    apply_geometry(p, p->target);
    g_clear_pointer(&p->input_region, cairo_region_destroy);
    update_input_region(p);
    gtk_widget_queue_draw(area);
    if (ticking)
        ensure_tick(p);
    return TRUE;
}

static void destroy_satellites(Preview *p)
{
    while (p->satellites) {
        GtkWindow *window = p->satellites->data;
        p->satellites = g_list_delete_link(p->satellites, p->satellites);
        gtk_window_destroy(window);
    }
}

static void connector_ready(GdkMonitor *monitor, GParamSpec *spec, gpointer data)
{
    (void)monitor; (void)spec;
    Preview *p = data;
    if (!p->monitor_idle)
        p->monitor_idle = g_idle_add(sync_outputs, p);
}

static void clear_connector_watches(Preview *p)
{
    for (GList *l = p->pending_connectors; l; l = l->next)
        g_signal_handlers_disconnect_by_data(l->data, p);
    g_list_free_full(p->pending_connectors, g_object_unref);
    p->pending_connectors = NULL;
}

static gboolean sync_outputs(gpointer data)
{
    Preview *p = data;
    /* Reload may consume a queued hotplug update before its idle fires. */
    g_clear_handle_id(&p->monitor_idle, g_source_remove);
    const guint count = g_list_model_get_n_items(p->monitors);
    g_autoptr(GPtrArray) usable = g_ptr_array_new_with_free_func(g_object_unref);
    /* Wayland announces a new output before its connector name arrives. */
    clear_connector_watches(p);
    for (guint i = 0; i < count; i++) {
        g_autoptr(GdkMonitor) m = g_list_model_get_item(p->monitors, i);
        if (!gdk_monitor_is_valid(m))
            continue;
        if (!gdk_monitor_get_connector(m)) {
            g_signal_connect(m, "notify::connector", G_CALLBACK(connector_ready), p);
            p->pending_connectors = g_list_prepend(p->pending_connectors, g_object_ref(m));
        }
        g_ptr_array_add(usable, g_steal_pointer(&m));
    }
    g_autoptr(GdkMonitor) preferred = target_monitor(p);
    GdkMonitor *current = gtk_layer_get_monitor(p->window);
    if (p->follow_pointer && usable->len > 1 && !p->smoke) {
        if (!p->pointer_watch)
            p->pointer_watch = island_pointer_new(follow_position, p);
    } else {
        g_clear_pointer(&p->pointer_watch, island_pointer_free);
    }
    const gboolean select_preferred = (!p->all_monitors && !p->pointer_watch) ||
                                      !g_ptr_array_find(usable, current, NULL);
    GdkMonitor *destination = select_preferred && preferred ? preferred : current;
    if (!p->all_monitors) {
        destroy_satellites(p);
    } else {
        /* Keep unaffected surfaces mapped. Remove a passive surface on the
         * new destination before moving the active one's exclusive zone. */
        for (GList *l = p->satellites, *next; l; l = next) {
            next = l->next;
            GtkWindow *window = l->data;
            GdkMonitor *m = gtk_layer_get_monitor(window);
            if (m == destination || !g_ptr_array_find(usable, m, NULL)) {
                p->satellites = g_list_delete_link(p->satellites, l);
                gtk_window_destroy(window);
            }
        }
    }
    if (select_preferred)
        move_output(p, preferred);
    sync_focus(p);
    if (!p->all_monitors)
        return G_SOURCE_REMOVE;
    for (guint i = 0; i < usable->len; i++) {
        GdkMonitor *monitor = g_ptr_array_index(usable, i);
        if (!gdk_monitor_is_valid(monitor) || monitor == gtk_layer_get_monitor(p->window))
            continue;
        GList *existing = p->satellites;
        while (existing && gtk_layer_get_monitor(existing->data) != monitor)
            existing = existing->next;
        if (existing)
            continue;
        GtkWindow *window = GTK_WINDOW(gtk_window_new());
        IslandCanvas *canvas = g_object_new(island_canvas_get_type(), NULL);
        canvas->preview = p;
        bind_canvas(p, window, GTK_WIDGET(canvas), monitor,
                    gtk_layer_get_margin(p->window, GTK_LAYER_SHELL_EDGE_TOP),
                    gtk_layer_get_exclusive_zone(p->window) == CLOCK_HEIGHT);
        p->satellites = g_list_prepend(p->satellites, window);
        gtk_widget_set_visible(GTK_WIDGET(window), TRUE);
    }
    return G_SOURCE_REMOVE;
}

static void outputs_changed(GListModel *model, guint position, guint removed, guint added, gpointer data)
{
    (void)model; (void)position; (void)removed; (void)added;
    Preview *p = data;
    if (!p->monitor_idle)
        p->monitor_idle = g_idle_add(sync_outputs, p);
}

static gboolean valid_family(const char *family)
{
    if (!family)
        return TRUE;
    if (strlen(family) > 128 || !g_utf8_validate(family, -1, NULL))
        return FALSE;
    for (const char *c = family; *c; c = g_utf8_next_char(c))
        if (g_unichar_iscntrl(g_utf8_get_char(c)))
            return FALSE;
    return TRUE;
}

static gboolean parse_page(const char *name, IslandPage *page)
{
    static const char *const names[] = {
        [PAGE_HOME] = "home", [PAGE_SHELF] = "shelf", [PAGE_CALENDAR] = "calendar",
        [PAGE_NOTIFICATIONS] = "notifications", [PAGE_QUICK] = "quick", [PAGE_TIME] = "time"
    };
    for (guint i = 0; i < G_N_ELEMENTS(names); ++i)
        if (g_str_equal(name, names[i])) {
            *page = (IslandPage)i;
            return TRUE;
        }
    return FALSE;
}

static gboolean parse_page_order(IslandScene *s, const char *csv)
{
    g_auto(GStrv) names = g_strsplit(csv, ",", -1);
    IslandPage order[G_N_ELEMENTS(s->page_order)];
    gboolean seen[G_N_ELEMENTS(order)] = {0};
    const guint count = g_strv_length(names);
    if (count != G_N_ELEMENTS(order) && count != G_N_ELEMENTS(order) - 1)
        return FALSE;
    for (guint i = 0; i < count; ++i) {
        if (!parse_page(names[i], &order[i]) || seen[order[i]])
            return FALSE;
        seen[order[i]] = TRUE;
    }
    /* Existing five-page configurations keep their order. */
    if (count < G_N_ELEMENTS(order)) {
        if (seen[PAGE_TIME])
            return FALSE;
        order[count] = PAGE_TIME;
    }
    memcpy(s->page_order, order, sizeof order);
    return TRUE;
}

static gboolean parse_performance_order(IslandPerformanceOrder *out, const char *csv)
{
    static const struct { const char *name; IslandMetric metric; } choices[] = {
        {"cpu", METRIC_CPU}, {"ram", METRIC_RAM}, {"cpu-temp", METRIC_CPU_TEMP}, {"gpu", METRIC_GPU},
    };
    g_auto(GStrv) names = g_strsplit(csv, ",", -1);
    IslandPerformanceOrder order = {.specified = TRUE, .count = g_strv_length(names)};
    guint seen = 0;
    if (order.count > G_N_ELEMENTS(order.items))
        return FALSE;
    for (guint i = 0; i < order.count; ++i) {
        guint at = 0;
        while (at < G_N_ELEMENTS(choices) && !g_str_equal(names[i], choices[at].name))
            at++;
        if (at == G_N_ELEMENTS(choices) || (seen & METRIC_BIT(choices[at].metric)))
            return FALSE;
        order.items[i] = choices[at].metric;
        seen |= METRIC_BIT(choices[at].metric);
    }
    *out = order;
    return TRUE;
}

G_GNUC_PRINTF(3, 4)
static int config_error(char *error, size_t capacity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    if (error && capacity) {
        g_vsnprintf(error, capacity, format, args);
        g_strchomp(error);
    } else if (!error) {
        g_autofree char *message = g_strdup_vprintf(format, args);
        g_printerr("%s", message);
    }
    va_end(args);
    return 2;
}

/* A dry run returns only owned configuration before taking any session action.
 * GLib can reorder argv but doesn't own it. The Rust callback's data stays
 * owned by the launcher for the lifetime of the GTK loop. */
static int run_or_check(int argc, char **argv, OrbitReload reload, gpointer reload_data,
                        OrbitLiveOptions *checked, char *diagnostic, size_t capacity)
{
    if (!checked && argc > 1 && argv[1][0] != '-')
        return orbit_control_send(argc, argv);
    Preview p = { .close_delay_ms = DEFAULT_CLOSE_DELAY_MS, .ui_scale = 100,
                  .low_threshold = 20,
                  .compact_hold_seconds = ORBIT_DISPLAY_DEFAULT_HOLD_SECONDS,
                  .interaction = default_interaction,
                  .corner_radius = DEFAULT_CORNER_RADIUS,
                  .reload = reload, .reload_data = reload_data };
    Interaction *prefs = &p.interaction;
    int offset = 45, opacity = 100;
    g_autofree char *background_color = NULL, *accent_color = NULL;
    g_autofree char *family = NULL, *clock_font = NULL, *weight = NULL, *shape = NULL;
    g_autofree char *performance_style = NULL, *performance_metrics = NULL;
    g_autofree char *cpu_color = NULL, *ram_color = NULL, *cpu_temp_color = NULL, *gpu_color = NULL;
    p.scene.font_scale = p.scene.cover_scale = 100;
    p.scene.cover_radius = 20;
    gboolean no_artwork = FALSE, no_media_volume = FALSE;
    gboolean no_player_switcher = FALSE, no_raise_player = FALSE;
    gboolean auto_restart = FALSE;
    gboolean check_config = FALSE;
    gboolean no_favorites = FALSE, history = FALSE;
    gboolean no_webcam_capture = FALSE;
    gboolean no_webcam_video = FALSE;
    IslandCameraSettings camera_settings = { .video_height = 720 };
    gboolean no_controls[3] = {0}, no_metrics = FALSE;
    gboolean hidden_metrics[METRIC_COUNT] = {0};
    g_autofree char *favorites = NULL;
    gboolean synced_lyrics = FALSE;
    gboolean app_notifications = FALSE, hide_content = FALSE;
    g_autofree char *notification_backend = NULL;
    gboolean allow_noctalia_handoff = FALSE;
    gboolean no_banner_hold = FALSE, no_banner_close = FALSE, no_app_fallback = FALSE;
    p.banner_seconds = 4;
    gboolean no_center = FALSE;
    gboolean no_auto_sliders = FALSE;
    g_autofree char *allow_apps = NULL, *block_apps = NULL;
    gboolean no_time_tools = FALSE;
    gboolean no_calendar = FALSE, no_lunar_dates = FALSE;
    gboolean personal_events = FALSE, no_vietnam = FALSE, no_international = FALSE, no_lunar = FALSE;
    int countdown = 5, focus = 25, rest = 5;
    int shelf_capacity = ISLAND_PANEL_FILE_LIMIT;
    gboolean persist_shelf = FALSE;
    gboolean no_tab_sources = FALSE;
    gboolean reserve_space = FALSE;
    gboolean no_shelf_edge = FALSE;
    gboolean touchpad_gestures = FALSE, notch_border = FALSE, no_battery = FALSE;
    g_autofree char *monitor_mode = NULL, *connector = NULL;
    g_autofree char *game_apps = NULL, *hide_exceptions = NULL;
    g_autofree char *game_allow = NULL, *fullscreen_allow = NULL;
    g_autofree char *page_order = NULL, *default_page = NULL;
    p.scene.panel = &p.panel;
    g_autofree char *motion_arg = NULL;
    g_autofree char *bounce = NULL;
    GOptionEntry entries[] = {
        { "no-hide-fullscreen", 0, 0, G_OPTION_ARG_NONE, &p.no_hide_fullscreen, "Keep Orbit in fullscreen mode", NULL },
        { "no-hide-games", 0, 0, G_OPTION_ARG_NONE, &p.no_hide_games, "Disable game window detection", NULL },
        { "game-apps", 0, 0, G_OPTION_ARG_STRING, &game_apps, "Additional game window classes", "CSV" },
        { "hide-exceptions", 0, 0, G_OPTION_ARG_STRING, &hide_exceptions, "Window classes exempt from automatic hiding", "CSV" },
        { "game-allow", 0, 0, G_OPTION_ARG_STRING, &game_allow, "Game alerts: battery,privacy,timer,audio,media,system,apps or none", "CSV" },
        { "fullscreen-allow", 0, 0, G_OPTION_ARG_STRING, &fullscreen_allow, "Fullscreen alerts: battery,privacy,timer,audio,media,system,apps or none", "CSV" },
        { "monitor-mode", 0, 0, G_OPTION_ARG_STRING, &monitor_mode, "Output selection: auto, fixed, pointer or all", "MODE" },
        { "monitor-connector", 0, 0, G_OPTION_ARG_STRING, &connector, "Preferred output for fixed mode", "NAME" },
        { "app-notifications", 0, 0, G_OPTION_ARG_NONE, &app_notifications, "Enable notifications with --notification-backend", NULL },
        { "notification-backend", 0, 0, G_OPTION_ARG_STRING, &notification_backend, "Receiver: native or mirror (requires GetNotifications)", "MODE" },
        { "allow-noctalia-handoff", 0, 0, G_OPTION_ARG_NONE, &allow_noctalia_handoff, "Allow Native mode to take over notifications from Noctalia at startup", NULL },
        { "no-native-sound", 0, 0, G_OPTION_ARG_NONE, &p.no_native_sound, "Mute Orbit Native notification sounds", NULL },
        { "banner-seconds", 0, 0, G_OPTION_ARG_INT, &p.banner_seconds, "App banner duration (1–15 seconds)", "SECONDS" },
        { "no-banner-hold", 0, 0, G_OPTION_ARG_NONE, &no_banner_hold, "Do not pause app banners on hover", NULL },
        { "no-banner-close", 0, 0, G_OPTION_ARG_NONE, &no_banner_close, "Hide the banner close button", NULL },
        { "no-app-fallback", 0, 0, G_OPTION_ARG_NONE, &no_app_fallback, "Only invoke native notification actions", NULL },
        { "no-notification-center", 0, 0, G_OPTION_ARG_NONE, &no_center, "Disable in-memory notification center", NULL },
        { "no-expanded-clock", 0, 0, G_OPTION_ARG_NONE, &p.no_expanded_clock, "Hide the centered time in expanded headers", NULL },
        { "app-dnd", 0, 0, G_OPTION_ARG_NONE, &p.app_dnd, "Start with Orbit app banners and sounds muted", NULL },
        { "hide-app-content", 0, 0, G_OPTION_ARG_NONE, &hide_content, "Hide titles and bodies", NULL },
        { "allow-apps", 0, 0, G_OPTION_ARG_STRING, &allow_apps, "Allowed app names or desktop IDs", "CSV" },
        { "block-apps", 0, 0, G_OPTION_ARG_STRING, &block_apps, "Blocked app names or desktop IDs", "CSV" },
        { "offset-y", 0, 0, G_OPTION_ARG_INT, &offset, "Top offset in logical pixels", "PX" },
        { "reserve-space", 0, 0, G_OPTION_ARG_NONE, &reserve_space, "Keep ordinary windows below Orbit's top strip", NULL },
        { "no-file-shelf", 0, 0, G_OPTION_ARG_NONE, &p.scene.no_file_shelf, "Disable temporary file shelf", NULL },
        { "no-shelf-edge", 0, 0, G_OPTION_ARG_NONE, &no_shelf_edge, "Accept file drops only inside Orbit in the reserved strip", NULL },
        { "no-shelf-add", 0, 0, G_OPTION_ARG_NONE, &p.panel.no_shelf_add, "Hide the shelf file picker", NULL },
        { "no-shelf-paste", 0, 0, G_OPTION_ARG_NONE, &p.panel.no_shelf_paste, "Disable pasting files into the shelf", NULL },
        { "shelf-capacity", 0, 0, G_OPTION_ARG_INT, &shelf_capacity, "Maximum local file references (1-16, default 4)", "COUNT" },
        { "no-shelf-thumbnails", 0, 0, G_OPTION_ARG_NONE, &p.no_shelf_thumbnails, "Disable local PNG and JPEG previews on the file shelf", NULL },
        { "persist-shelf", 0, 0, G_OPTION_ARG_NONE, &persist_shelf, "Remember local shelf paths and pins across restarts", NULL },
        { "no-calendar", 0, 0, G_OPTION_ARG_NONE, &no_calendar, "Disable calendar", NULL },
        { "no-lunar-dates", 0, 0, G_OPTION_ARG_NONE, &no_lunar_dates, "Hide lunar dates in the month view", NULL },
        { "no-month-slide", 0, 0, G_OPTION_ARG_NONE, &p.no_month_slide, "Disable month transition", NULL },
        { "calendar-events", 0, 0, G_OPTION_ARG_NONE, &personal_events, "Show selected EDS calendars", NULL },
        { "no-holiday-vietnam", 0, 0, G_OPTION_ARG_NONE, &no_vietnam, "Hide Vietnamese solar holidays", NULL },
        { "no-holiday-international", 0, 0, G_OPTION_ARG_NONE, &no_international, "Hide international holidays", NULL },
        { "no-holiday-lunar", 0, 0, G_OPTION_ARG_NONE, &no_lunar, "Hide Vietnamese lunar holidays", NULL },
        { "no-time-tools", 0, 0, G_OPTION_ARG_NONE, &no_time_tools, "Disable timers", NULL },
        { "no-timer-progress", 0, 0, G_OPTION_ARG_NONE, &p.no_timer_progress, "Hide compact timer", NULL },
        { "no-timer-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_timer_alerts, "Disable timer notices", NULL },
        { "countdown-minutes", 0, 0, G_OPTION_ARG_INT, &countdown, "Countdown minutes", "1..180" },
        { "focus-minutes", 0, 0, G_OPTION_ARG_INT, &focus, "Focus minutes", "1..90" },
        { "break-minutes", 0, 0, G_OPTION_ARG_INT, &rest, "Break minutes", "1..30" },
        { "no-power-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_power_alerts, "Disable charger alerts", NULL },
        { "no-fullscreen-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_fullscreen_alerts, "Keep compact alerts below fullscreen windows", NULL },
        { "no-brightness-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_brightness, "Disable brightness alerts", NULL },
        { "no-brightness-control", 0, 0, G_OPTION_ARG_NONE, &p.no_brightness_control, "Hide the display brightness control", NULL },
        { "brightness-step", 0, 0, G_OPTION_ARG_INT, &prefs->brightness_step, "Brightness step when scrolling (1–15, default 5)", "PERCENT" },
        { "no-caps-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_caps, "Disable Caps Lock alerts", NULL },
        { "no-extra-locks", 0, 0, G_OPTION_ARG_NONE, &p.no_extra_locks, "Disable Num and Scroll Lock alerts", NULL },
        { "no-keyboard-light", 0, 0, G_OPTION_ARG_NONE, &p.no_keyboard_light, "Disable keyboard backlight alerts", NULL },
        { "no-layout-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_layout, "Disable keyboard layout alerts", NULL },
        { "no-fcitx-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_fcitx, "Disable Fcitx5 input method alerts", NULL },
        { "no-profile-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_profile, "Disable power profile alerts", NULL },
        { "no-media-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_media_alerts, "Disable playback alerts", NULL },
        { "no-media-volume", 0, 0, G_OPTION_ARG_NONE, &no_media_volume, "Disable player volume alerts", NULL },
        { "no-mic-level", 0, 0, G_OPTION_ARG_NONE, &p.no_mic_level, "Disable mic level alerts", NULL },
        { "no-camera-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_camera_alerts, "Disable camera use alerts", NULL },
        { "no-capture-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_capture_alerts, "Disable microphone use alerts", NULL },
        { "no-sharing-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_sharing_alerts, "Disable screen sharing alerts", NULL },
        { "no-device-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_device_alerts, "Disable audio route alerts", NULL },
        { "no-audio-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_audio_alerts, "Disable volume and mute alerts", NULL },
        { "no-dnd-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_dnd_alerts, "Disable Quick Tools Do Not Disturb alerts", NULL },
        { "no-wifi-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_wifi, "Disable Wi-Fi alerts", NULL },
        { "no-bluetooth-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_bluetooth, "Disable Bluetooth alerts", NULL },
        { "no-headset-battery", 0, 0, G_OPTION_ARG_NONE, &p.no_headset, "Disable headset battery alerts", NULL },
        { "no-low-battery-alerts", 0, 0, G_OPTION_ARG_NONE, &p.no_low_battery, "Disable low battery alerts", NULL },
        { "low-battery-threshold", 0, 0, G_OPTION_ARG_INT, &p.low_threshold, "Low battery threshold (5–50, default 20)", "PERCENT" },
        { "notch-border", 0, 0, G_OPTION_ARG_NONE, &notch_border, "Show a border in Orbit", NULL },
        { "no-battery", 0, 0, G_OPTION_ARG_NONE, &no_battery, "Hide the Orbit battery indicator", NULL },
        { "shadow", 0, 0, G_OPTION_ARG_NONE, &p.scene.shadow, "Draw a soft shadow", NULL },
        { "page-order", 0, 0, G_OPTION_ARG_STRING, &page_order, "Page order: home,shelf,calendar,notifications,quick,time", "CSV" },
        { "default-page", 0, 0, G_OPTION_ARG_STRING, &default_page, "Page to open when not resuming or following content", "PAGE" },
        { "compact-hold-seconds", 0, 0, G_OPTION_ARG_INT, &p.compact_hold_seconds, "Duration of a manual compact selection (5–120 seconds; Rust only)", "SECONDS" },
        { "compact-remember-pin", 0, 0, G_OPTION_ARG_NONE, &p.compact_remember_pin, "Restore the pinned compact card after restarting (Rust only)", NULL },
        { "compact-performance-style", 0, 0, G_OPTION_ARG_STRING, &performance_style, "Compact Performance card style (default gauges; Rust only)", "{gauges,minimal}" },
        { "compact-performance-metrics", 0, 0, G_OPTION_ARG_STRING, &performance_metrics, "Ordered compact metrics: cpu,ram,cpu-temp,gpu; empty disables the card (Rust only)", "CSV" },
        { "compact-performance-cpu-color", 0, 0, G_OPTION_ARG_STRING, &cpu_color, "Set the compact CPU usage color (dark colors are brightened)", "RRGGBB" },
        { "compact-performance-ram-color", 0, 0, G_OPTION_ARG_STRING, &ram_color, "Set the compact RAM usage color (dark colors are brightened)", "RRGGBB" },
        { "compact-performance-cpu-temp-color", 0, 0, G_OPTION_ARG_STRING, &cpu_temp_color, "Set the compact CPU temperature color (dark colors are brightened)", "RRGGBB" },
        { "compact-performance-gpu-color", 0, 0, G_OPTION_ARG_STRING, &gpu_color, "Set the compact GPU reading color (dark colors are brightened)", "RRGGBB" },
        { "touchpad-gestures", 0, 0, G_OPTION_ARG_NONE, &touchpad_gestures, "Three-finger swipe: vertical to open/close, horizontal to switch pages", NULL },
        { "ui-scale", 0, 0, G_OPTION_ARG_INT, &p.ui_scale, "Scale the overlay without changing reserved space (85–120; default 100)", "PERCENT" },
        { "background-color", 0, 0, G_OPTION_ARG_STRING, &background_color, "Set a solid background (bright colors are darkened)", "RRGGBB" },
        { "accent-color", 0, 0, G_OPTION_ARG_STRING, &accent_color, "Override theme and cover accents (dark colors are brightened)", "RRGGBB" },
        { "corner-radius", 0, 0, G_OPTION_ARG_INT, &p.corner_radius, "Corner radius when expanded (0–40; default 28)", "PX" },
        { "background-opacity", 0, 0, G_OPTION_ARG_INT, &opacity, "Background opacity (60–100; default 100)", "PERCENT" },
        { "collapse-delay-ms", 0, 0, G_OPTION_ARG_INT, &p.close_delay_ms, "Auto-collapse delay in milliseconds (0–2000; default 250)", "MS" },
        { "motion", 0, 0, G_OPTION_ARG_STRING, &motion_arg, "Expand/collapse motion (default quick)", "{quick,smooth,dynamic,off}" },
        { "no-auto-open", 0, 0, G_OPTION_ARG_NONE, &prefs->no_auto_open, "Require a click to open in Dynamic mode", NULL },
        { "no-resume-page", 0, 0, G_OPTION_ARG_NONE, &p.no_resume_page, "Forget the current page after automatic collapse", NULL },
        { "no-page-transition", 0, 0, G_OPTION_ARG_NONE, &p.no_page_transition, "Switch page content without fading or sliding", NULL },
        { "no-context-open", 0, 0, G_OPTION_ARG_NONE, &p.no_context_open, "Do not prioritize compact content on expansion", NULL },
        { "hover-delay-ms", 0, 0, G_OPTION_ARG_INT, &prefs->hover_delay_ms, "Dynamic hover delay (0–2000; default 140)", "MS" },
        { "no-button-hover", 0, 0, G_OPTION_ARG_NONE, &p.no_button_hover, "Disable button highlights, pointer cursor and press feedback", NULL },
        { "no-auto-sliders", 0, 0, G_OPTION_ARG_NONE, &no_auto_sliders, "Keep volume and brightness tracks visible", NULL },
        { "no-hover-preview", 0, 0, G_OPTION_ARG_NONE, &prefs->no_hover_preview, "Disable Dynamic hover growth", NULL },
        { "hover-growth", 0, 0, G_OPTION_ARG_INT, &prefs->hover_growth, "Extra width on hover (1–18; default 6)", "PX" },
        { "bounce", 0, 0, G_OPTION_ARG_STRING, &bounce, "Dynamic opening bounce (default medium)", "{low,medium,high}" },
        { "no-scroll-volume", 0, 0, G_OPTION_ARG_NONE, &prefs->no_scroll_volume, "Disable volume adjustment by scrolling", NULL },
        { "volume-step", 0, 0, G_OPTION_ARG_INT, &prefs->volume_step, "Volume per scroll step (1–15; default 5)", "PERCENT" },
        { "volume-feedback-ms", 0, 0, G_OPTION_ARG_INT, &prefs->volume_feedback_ms, "Speaker feedback duration (200–5000; default 1600)", "MS" },
        { "no-spectrum", 0, 0, G_OPTION_ARG_NONE, &p.no_spectrum, "Do not capture real spectrum audio", NULL },
        { "font-family", 0, 0, G_OPTION_ARG_STRING, &family, "Installed UI font family", "NAME" },
        { "clock-font", 0, 0, G_OPTION_ARG_STRING, &clock_font, "Override the clock font family", "NAME" },
        { "font-scale", 0, 0, G_OPTION_ARG_INT, &p.scene.font_scale, "Scale text within its layout (85–120)", "PERCENT" },
        { "font-weight", 0, 0, G_OPTION_ARG_STRING, &weight, "Text weight", "default|normal|medium|bold" },
        { "cover-scale", 0, 0, G_OPTION_ARG_INT, &p.scene.cover_scale, "Scale artwork within its slot (70–100)", "PERCENT" },
        { "cover-shape", 0, 0, G_OPTION_ARG_STRING, &shape, "Artwork shape", "default|square|rounded|circle" },
        { "cover-radius", 0, 0, G_OPTION_ARG_INT, &p.scene.cover_radius, "Rounded artwork radius (0–50)", "PERCENT" },
        { "cover-hover", 0, 0, G_OPTION_ARG_NONE, &p.cover_zoom, "Zoom artwork on hover", NULL },
        { "cover-vinyl", 0, 0, G_OPTION_ARG_NONE, &p.scene.cover_vinyl, "Spin circular artwork while playing", NULL },
        { "cover-blur", 0, 0, G_OPTION_ARG_NONE, &p.blur_enabled, "Use a blurred local cover on Home", NULL },
        { "no-artwork", 0, 0, G_OPTION_ARG_NONE, &no_artwork, "Do not load album artwork", NULL },
        { "no-player-switcher", 0, 0, G_OPTION_ARG_NONE, &no_player_switcher, "Use automatic player selection only", NULL },
        { "no-tab-sources", 0, 0, G_OPTION_ARG_NONE, &no_tab_sources, "Do not look up media tabs via accessibility", NULL },
        { "no-raise-player", 0, 0, G_OPTION_ARG_NONE, &no_raise_player, "Disable raising the player from its cover", NULL },
        { "no-shuffle-control", 0, 0, G_OPTION_ARG_NONE, &p.no_shuffle_control, "Hide the shuffle control", NULL },
        { "no-repeat-control", 0, 0, G_OPTION_ARG_NONE, &p.no_repeat_control, "Hide the repeat control", NULL },
        { "no-cover-transition", 0, 0, G_OPTION_ARG_NONE, &p.no_cover_transition, "Switch covers without a crossfade", NULL },
        { "cover-accent", 0, 0, G_OPTION_ARG_NONE, &p.cover_accent, "Use an accent from local album artwork", NULL },
        { "synced-lyrics", 0, 0, G_OPTION_ARG_NONE, &synced_lyrics, "Read synchronized lyrics from local LRC files", NULL },
        { "no-player-badge", 0, 0, G_OPTION_ARG_NONE, &p.no_player_badge, "Hide the player icon in Orbit", NULL },
        { "auto-restart", 0, 0, G_OPTION_ARG_NONE, &auto_restart, "Retry exit status 1 up to three times per minute", NULL },
        { "no-quick-tools", 0, 0, G_OPTION_ARG_NONE, &p.no_quick_tools, "Hide quick tools", NULL },
        { "no-quick-wifi", 0, 0, G_OPTION_ARG_NONE, &no_controls[0], "Hide Wi-Fi control", NULL },
        { "no-quick-bluetooth", 0, 0, G_OPTION_ARG_NONE, &no_controls[1], "Hide Bluetooth control", NULL },
        { "no-quick-mic", 0, 0, G_OPTION_ARG_NONE, &no_controls[2], "Hide microphone control", NULL },
        { "no-quick-dnd", 0, 0, G_OPTION_ARG_NONE, &p.no_quick_dnd, "Hide Orbit Do Not Disturb control", NULL },
        { "no-system-metrics", 0, 0, G_OPTION_ARG_NONE, &no_metrics, "Hide all system gauges", NULL },
        { "no-metric-cpu", 0, 0, G_OPTION_ARG_NONE, &hidden_metrics[METRIC_CPU], "Hide CPU usage", NULL },
        { "no-metric-ram", 0, 0, G_OPTION_ARG_NONE, &hidden_metrics[METRIC_RAM], "Hide RAM usage", NULL },
        { "no-metric-gpu", 0, 0, G_OPTION_ARG_NONE, &hidden_metrics[METRIC_GPU], "Hide GPU usage", NULL },
        { "no-metric-cpu-temp", 0, 0, G_OPTION_ARG_NONE, &hidden_metrics[METRIC_CPU_TEMP], "Hide CPU temperature", NULL },
        { "no-metric-gpu-temp", 0, 0, G_OPTION_ARG_NONE, &hidden_metrics[METRIC_GPU_TEMP], "Hide GPU temperature", NULL },
        { "no-metric-vram", 0, 0, G_OPTION_ARG_NONE, &hidden_metrics[METRIC_VRAM], "Hide VRAM usage", NULL },
        { "gpu-probe", 0, 0, G_OPTION_ARG_NONE, &p.tools.view.gpu_probe, "Query an active GPU while tools are open (may increase power usage)", NULL },
        { "webcam", 0, 0, G_OPTION_ARG_NONE, &camera_settings.enabled, "Offer manual camera preview", NULL },
        { "webcam-mirror", 0, 0, G_OPTION_ARG_NONE, &camera_settings.mirror, "Mirror the camera preview and photos", NULL },
        { "webcam-large", 0, 0, G_OPTION_ARG_NONE, &camera_settings.large, "Start with an enlarged camera preview", NULL },
        { "no-webcam-capture", 0, 0, G_OPTION_ARG_NONE, &no_webcam_capture, "Disable still photos", NULL },
        { "no-webcam-video", 0, 0, G_OPTION_ARG_NONE, &no_webcam_video, "Disable video recording", NULL },
        { "webcam-mic", 0, 0, G_OPTION_ARG_NONE, &camera_settings.video_mic, "Include microphone audio when recording", NULL },
        { "webcam-quality", 0, 0, G_OPTION_ARG_INT, &camera_settings.video_height, "Video resolution (480, 720 or 1080)", "HEIGHT" },
        { "webcam-delay", 0, 0, G_OPTION_ARG_INT, &camera_settings.delay, "Shutter delay (0, 3, 5 or 10)", "SECONDS" },
        { "clipboard-history", 0, 0, G_OPTION_ARG_NONE, &history, "Offer manual clipboard text history", NULL },
        { "no-favorites", 0, 0, G_OPTION_ARG_NONE, &no_favorites, "Hide favorite app shortcuts", NULL },
        { "favorite-apps", 0, 0, G_OPTION_ARG_STRING, &favorites, "Up to three comma-separated desktop IDs", "IDS" },
        { "demo-media", 0, 0, G_OPTION_ARG_NONE, &p.scene.demo_media, "Show fake media without connecting to MPRIS or PulseAudio", NULL },
        { "smoke", 0, 0, G_OPTION_ARG_NONE, &p.smoke, "Map, exercise both transitions, and exit", NULL },
#ifdef ORBIT_RUST_ENTRY
        { "check-config", 0, 0, G_OPTION_ARG_NONE, &check_config, "Validate config.toml and CLI options without starting Orbit", NULL },
#endif
        { 0 },
    };
    g_autoptr(GOptionContext) options = g_option_context_new(NULL);
    g_option_context_set_summary(options,
        "Control Orbit on this Wayland display: orbit toggle|expand|collapse|status|quit|reload\n"
#ifdef ORBIT_RUST_ENTRY
        "Open Orbit Settings: orbit settings\n"
#endif
        "TOML reload requires a running Rust build.\n"
        "Run without a command to start the overlay.");
    if (checked)
        g_option_context_set_help_enabled(options, FALSE);
    g_autoptr(GError) error = NULL;
    g_option_context_add_main_entries(options, entries, NULL);
    if (!g_option_context_parse(options, &argc, &argv, &error)) {
        if (checked)
            return config_error(diagnostic, capacity, "Invalid launch options. Use --check-config for details.\n");
        return config_error(NULL, 0, "%s. Use --help for usage.\n", error->message);
    }
    if (argc != 1) {
        return config_error(diagnostic, capacity, "Unexpected positional arguments. Use --help for usage.\n");
    }
    if (p.compact_hold_seconds < 5 || p.compact_hold_seconds > 120)
        return config_error(diagnostic, capacity, "--compact-hold-seconds must be 5 to 120.\n");
    if (!performance_style || g_str_equal(performance_style, "gauges"))
        p.scene.compact_performance_style = ISLAND_PERFORMANCE_GAUGES;
    else if (g_str_equal(performance_style, "minimal"))
        p.scene.compact_performance_style = ISLAND_PERFORMANCE_MINIMAL;
    else
        return config_error(diagnostic, capacity, "--compact-performance-style must be gauges or minimal.\n");
    if (performance_metrics &&
        !parse_performance_order(&p.scene.compact_performance_order, performance_metrics))
        return config_error(diagnostic, capacity, "--compact-performance-metrics expects unique comma-separated metrics: cpu, ram, cpu-temp, gpu (or an empty value).\n");
    const char *modes[] = {"auto", "fixed", "pointer", "all", NULL};
    if ((monitor_mode && !g_strv_contains(modes, monitor_mode)) ||
        (connector && (!g_ascii_isalnum(*connector) ||
            strspn(connector, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") != strlen(connector)))) {
        return config_error(diagnostic, capacity, "Check --monitor-mode (auto, fixed, pointer or all) and --monitor-connector. See --help.\n");
    }
    const OutputMode output_mode = g_strcmp0(monitor_mode, "fixed") == 0 ? OUTPUT_FIXED :
        g_strcmp0(monitor_mode, "pointer") == 0 ? OUTPUT_POINTER :
        g_strcmp0(monitor_mode, "all") == 0 ? OUTPUT_ALL : OUTPUT_AUTO;
    p.follow_pointer = output_mode == OUTPUT_POINTER;
    p.all_monitors = output_mode == OUTPUT_ALL;
    p.touchpad = touchpad_gestures;
    if (!parse_alerts(game_allow, &p.game_allow) || !parse_alerts(fullscreen_allow, &p.fullscreen_allow)) {
        return config_error(diagnostic, capacity, "Invalid alert group in --game-allow or --fullscreen-allow. See --help for accepted groups.\n");
    }
    if ((default_page && !parse_page(default_page, &p.default_page)) ||
        (page_order && !parse_page_order(&p.scene, page_order))) {
        return config_error(diagnostic, capacity, "Use home, shelf, calendar, notifications, quick or time for --default-page and each exactly once in --page-order (time may be omitted).\n");
    }
    const gboolean native = g_strcmp0(notification_backend, "native") == 0;
    const gboolean mirror = g_strcmp0(notification_backend, "mirror") == 0;
    if (allow_noctalia_handoff && (!app_notifications || !native)) {
        return config_error(diagnostic, capacity, "--allow-noctalia-handoff requires --app-notifications --notification-backend native.\n");
    }
    if ((app_notifications || notification_backend) && !native && !mirror) {
        return config_error(diagnostic, capacity, "Choose --notification-backend native or mirror for app notifications.\n");
    }
    if (p.banner_seconds < 1 || p.banner_seconds > 15) {
        return config_error(diagnostic, capacity, "--banner-seconds must be 1 to 15.\n");
    }
    p.banner_hold = !no_banner_hold;
    p.scene.banner_close = !no_banner_close;
    p.app_fallback = !no_app_fallback;
    const int delay = camera_settings.delay;
    if (delay != 0 && delay != 3 && delay != 5 && delay != 10) {
        return config_error(diagnostic, capacity, "--webcam-delay must be 0, 3, 5 or 10 seconds.\n");
    }
    camera_settings.capture = !no_webcam_capture;
    camera_settings.video = !no_webcam_video;
    const int quality = camera_settings.video_height;
    if (quality != 480 && quality != 720 && quality != 1080) {
        return config_error(diagnostic, capacity, "--webcam-quality must be 480, 720 or 1080.\n");
    }
    const char *weights[] = {"default", "normal", "medium", "bold", NULL};
    const char *shapes[] = {"default", "square", "rounded", "circle", NULL};
    if (!valid_family(family) || !valid_family(clock_font) ||
        (weight && !g_strv_contains(weights, weight)) ||
        p.scene.font_scale < 85 || p.scene.font_scale > 120) {
        return config_error(diagnostic, capacity, "Invalid --font-family, --clock-font, --font-weight or --font-scale (85–120). See --help.\n");
    }
    if ((shape && !g_strv_contains(shapes, shape)) ||
        p.scene.cover_scale < 70 || p.scene.cover_scale > 100 ||
        p.scene.cover_radius < 0 || p.scene.cover_radius > 50) {
        return config_error(diagnostic, capacity, "Invalid --cover-shape, --cover-scale (70–100) or --cover-radius (0–50). See --help.\n");
    }
    p.scene.font_family = family;
    p.scene.clock_font = clock_font;
    p.scene.font_weight = weight;
    p.scene.cover_shape = shape;
    if (countdown < 1 || countdown > 180 || focus < 1 || focus > 90 || rest < 1 || rest > 30) {
        return config_error(diagnostic, capacity, "Use --countdown-minutes 1–180, --focus-minutes 1–90 and --break-minutes 1–30.\n");
    }
    if (shelf_capacity < 1 || shelf_capacity > ISLAND_SHELF_MAX) {
        return config_error(diagnostic, capacity, "--shelf-capacity must be between 1 and %d.\n", ISLAND_SHELF_MAX);
    }
    p.panel.capacity = shelf_capacity;
    p.shelf_edge = reserve_space && !no_shelf_edge;
    p.scene.time_tools = !no_time_tools;
    p.scene.time_mode = no_time_tools ? 3 : 0;
    const guint calendar_holiday_groups = (no_vietnam ? 0 : ISLAND_HOLIDAY_VN) |
        (no_international ? 0 : ISLAND_HOLIDAY_WORLD) | (no_lunar ? 0 : ISLAND_HOLIDAY_LUNAR);
    island_timer_init(&p.timer, countdown, focus, rest);
    if (prefs->brightness_step < 1 || prefs->brightness_step > 15) {
        return config_error(diagnostic, capacity, "--brightness-step must be between 1 and 15.\n");
    }
    if (p.low_threshold < 5 || p.low_threshold > 50) {
        return config_error(diagnostic, capacity, "--low-battery-threshold must be between 5 and 50.\n");
    }
    if (offset < 0) {
        return config_error(diagnostic, capacity, "--offset-y must be non-negative. Use --help for usage.\n");
    }
    if (reserve_space && offset > G_MAXINT - CLOCK_HEIGHT) {
        return config_error(diagnostic, capacity, "--offset-y is too large to reserve space safely.\n");
    }
    if (!island_theme_parse_color(background_color, &p.scene.background_rgb))
        return config_error(diagnostic, capacity, "--background-color expects RRGGBB or #RRGGBB.\n");
    if (!island_theme_parse_color(accent_color, &p.scene.accent_rgb))
        return config_error(diagnostic, capacity, "--accent-color expects RRGGBB or #RRGGBB.\n");
    if (!island_theme_parse_color(cpu_color, &p.scene.performance_colors.cpu))
        return config_error(diagnostic, capacity, "--compact-performance-cpu-color expects RRGGBB or #RRGGBB.\n");
    if (!island_theme_parse_color(ram_color, &p.scene.performance_colors.ram))
        return config_error(diagnostic, capacity, "--compact-performance-ram-color expects RRGGBB or #RRGGBB.\n");
    if (!island_theme_parse_color(cpu_temp_color, &p.scene.performance_colors.cpu_temp))
        return config_error(diagnostic, capacity, "--compact-performance-cpu-temp-color expects RRGGBB or #RRGGBB.\n");
    if (!island_theme_parse_color(gpu_color, &p.scene.performance_colors.gpu))
        return config_error(diagnostic, capacity, "--compact-performance-gpu-color expects RRGGBB or #RRGGBB.\n");
    if (p.scene.accent_rgb)
        p.cover_accent = FALSE;
    if (p.ui_scale < MIN_UI_SCALE || p.ui_scale > MAX_UI_SCALE) {
        return config_error(diagnostic, capacity, "--ui-scale must be between %d and %d.\n", MIN_UI_SCALE, MAX_UI_SCALE);
    }
    if (p.corner_radius < 0 || p.corner_radius > MAX_CORNER_RADIUS)
        return config_error(diagnostic, capacity, "--corner-radius must be between 0 and %d.\n", MAX_CORNER_RADIUS);
    if (opacity < MIN_BACKGROUND_OPACITY || opacity > 100)
        return config_error(diagnostic, capacity, "--background-opacity must be between %d and 100.\n", MIN_BACKGROUND_OPACITY);
    p.scene.surface_opacity = opacity / 100.0;
    p.scene.round_top = offset > 0;
    if (p.close_delay_ms < 0 || p.close_delay_ms > MAX_CLOSE_DELAY_MS) {
        return config_error(diagnostic, capacity, "--collapse-delay-ms must be between 0 and %d. Use --help for usage.\n", MAX_CLOSE_DELAY_MS);
    }
    if (prefs->hover_delay_ms < 0 || prefs->hover_delay_ms > 2000 ||
        prefs->hover_growth < 1 || prefs->hover_growth > 18 ||
        prefs->volume_step < 1 || prefs->volume_step > 15 ||
        prefs->volume_feedback_ms < 200 || prefs->volume_feedback_ms > 5000) {
        return config_error(diagnostic, capacity, "Invalid interaction setting: --hover-delay-ms 0–2000, --hover-growth 1–18, "
                            "--volume-step 1–15, --volume-feedback-ms 200–5000.\n");
    }
    if (bounce && g_str_equal(bounce, "low"))
        prefs->damping = .88;
    else if (bounce && g_str_equal(bounce, "high"))
        prefs->damping = .74;
    else if (bounce && !g_str_equal(bounce, "medium")) {
        return config_error(diagnostic, capacity, "--bounce must be low, medium, or high.\n");
    }
    if (!motion_arg || g_str_equal(motion_arg, "quick"))
        p.motion = MOTION_QUICK;
    else if (g_str_equal(motion_arg, "smooth"))
        p.motion = MOTION_SMOOTH;
    else if (g_str_equal(motion_arg, "dynamic"))
        p.motion = MOTION_DYNAMIC;
    else if (g_str_equal(motion_arg, "off"))
        p.motion = MOTION_OFF;
    else {
        return config_error(diagnostic, capacity, "--motion must be quick, smooth, dynamic, or off. Use --help for usage.\n");
    }
    p.scene.dynamic_motion = p.motion == MOTION_DYNAMIC;
    p.scene.auto_sliders = !no_auto_sliders;
    p.scene.show_battery = !no_battery;
    p.scene.battery_percent = -1;
    p.scene.page_progress = 1;
    p.scene.hide_border = !notch_border;
    p.scene.elastic_motion = p.motion == MOTION_SMOOTH || p.scene.dynamic_motion;
    const IslandFavoriteIds favorite_apps = island_tools_parse_favorites(favorites);
    guint quick_controls_mask = 0, quick_metrics_mask = no_metrics ? 0 : METRICS_ALL;
    for (guint i = 0; i < G_N_ELEMENTS(no_controls); ++i)
        if (!no_controls[i])
            quick_controls_mask |= 1u << i;
    for (int i = 0; i < METRIC_COUNT; ++i)
        if (hidden_metrics[i])
            quick_metrics_mask &= ~METRIC_BIT(i);
    if (checked) {
        LiveSettings *live = checked->native;
        if (live) {
            live_settings_clear(live);
            *live = (LiveSettings) {
                .offset = offset, .reserve_space = reserve_space,
                .output_mode = output_mode,
                .monitor_connector = g_steal_pointer(&connector),
                .touchpad = p.touchpad,
                .interaction = p.interaction,
                .motion = p.motion,
                .default_page = p.default_page,
                .ui_scale = p.ui_scale,
                .corner_radius = p.corner_radius,
                .close_delay_ms = p.close_delay_ms,
                .low_threshold = p.low_threshold,
                .compact_hold_seconds = p.compact_hold_seconds,
                .compact_remember_pin = p.compact_remember_pin,
                .compact_performance_style = p.scene.compact_performance_style,
                .compact_performance_order = p.scene.compact_performance_order,
                .performance_colors = p.scene.performance_colors,
                .time_tools = p.scene.time_tools,
                .countdown = countdown, .focus_minutes = focus, .break_minutes = rest,
                .shelf_capacity = p.panel.capacity,
                .no_brightness = p.no_brightness,
                .no_brightness_control = p.no_brightness_control,
                .no_caps = p.no_caps,
                .no_extra_locks = p.no_extra_locks,
                .no_keyboard_light = p.no_keyboard_light,
                .no_layout = p.no_layout,
                .no_fcitx = p.no_fcitx,
                .no_profile = p.no_profile,
                .no_camera_alerts = p.no_camera_alerts,
                .no_capture_alerts = p.no_capture_alerts,
                .no_sharing_alerts = p.no_sharing_alerts,
                .no_wifi = p.no_wifi,
                .no_bluetooth = p.no_bluetooth,
                .no_headset = p.no_headset,
                .no_hide_fullscreen = p.no_hide_fullscreen,
                .no_hide_games = p.no_hide_games,
                .game_apps = g_steal_pointer(&game_apps),
                .hide_exceptions = g_steal_pointer(&hide_exceptions),
                .shelf_edge = p.shelf_edge,
                .no_expanded_clock = p.no_expanded_clock,
                .no_resume_page = p.no_resume_page,
                .no_page_transition = p.no_page_transition,
                .no_context_open = p.no_context_open,
                .no_button_hover = p.no_button_hover,
                .no_month_slide = p.no_month_slide,
                .no_timer_progress = p.no_timer_progress,
                .no_timer_alerts = p.no_timer_alerts,
                .banner_hold = p.banner_hold,
                .no_media_alerts = p.no_media_alerts,
                .no_mic_level = p.no_mic_level,
                .no_device_alerts = p.no_device_alerts,
                .no_audio_alerts = p.no_audio_alerts,
                .no_dnd_alerts = p.no_dnd_alerts,
                .no_shuffle_control = p.no_shuffle_control,
                .no_repeat_control = p.no_repeat_control,
                .no_cover_transition = p.no_cover_transition,
                .no_player_badge = p.no_player_badge,
                .cover_zoom = p.cover_zoom,
                .blur_enabled = p.blur_enabled,
                .no_spectrum = p.no_spectrum,
                .no_power_alerts = p.no_power_alerts,
                .no_low_battery = p.no_low_battery,
                .font_scale = p.scene.font_scale,
                .cover_scale = p.scene.cover_scale,
                .cover_radius = p.scene.cover_radius,
                .shadow = p.scene.shadow,
                .auto_sliders = p.scene.auto_sliders,
                .banner_close = p.scene.banner_close,
                .cover_vinyl = p.scene.cover_vinyl,
                .show_battery = p.scene.show_battery,
                .lunar_dates = !no_lunar_dates,
                .no_shelf_add = p.panel.no_shelf_add,
                .no_shelf_paste = p.panel.no_shelf_paste,
                .banner_seconds = p.banner_seconds,
                .app_dnd = p.app_dnd,
                .no_native_sound = p.no_native_sound,
                .no_fullscreen_alerts = p.no_fullscreen_alerts,
                .game_allow = p.game_allow,
                .fullscreen_allow = p.fullscreen_allow,
                .no_quick_dnd = p.no_quick_dnd,
                .no_favorites = no_favorites,
                .favorite_apps = favorite_apps,
                .quick_controls_mask = quick_controls_mask,
                .quick_metrics_mask = quick_metrics_mask,
                .no_quick_tools = p.no_quick_tools,
                .quick_gpu_probe = p.tools.view.gpu_probe,
                .clipboard_history = history,
                .no_shelf_thumbnails = p.no_shelf_thumbnails,
                .camera_settings = camera_settings,
                .no_media_volume = no_media_volume,
                .no_artwork = no_artwork,
                .no_player_switcher = no_player_switcher,
                .no_tab_sources = no_tab_sources,
                .no_raise_player = no_raise_player,
                .synced_lyrics = synced_lyrics,
                .no_calendar = no_calendar,
                .calendar_events = personal_events,
                .calendar_holiday_groups = calendar_holiday_groups,
                .no_app_fallback = no_app_fallback,
                .no_notification_center = no_center,
                .hide_app_content = hide_content,
                .allow_apps = g_steal_pointer(&allow_apps),
                .block_apps = g_steal_pointer(&block_apps),
            };
            G_STATIC_ASSERT(sizeof live->page_order == sizeof p.scene.page_order);
            memcpy(live->page_order, p.scene.page_order, sizeof live->page_order);
            g_strlcpy(live->font_family, family ? family : "", sizeof live->font_family);
            g_strlcpy(live->clock_font, clock_font ? clock_font : "", sizeof live->clock_font);
            g_strlcpy(live->font_weight, weight ? weight : "", sizeof live->font_weight);
            g_strlcpy(live->cover_shape, shape ? shape : "", sizeof live->cover_shape);
        }
        *checked = (OrbitLiveOptions) {
            .native = live,
            .background_rgb = p.scene.background_rgb,
            .accent_rgb = p.scene.accent_rgb,
            .background_opacity = opacity,
            .notch_border = notch_border,
            .cover_accent = p.cover_accent,
            .volume_step = prefs->volume_step,
        };
        return 0;
    }
    if (check_config) {
        g_print("Orbit configuration is valid.\n");
        return 0;
    }
    /* Fork only after validating options, before GTK starts any workers. */
    if (auto_restart && !p.smoke) {
        int status = island_session_supervise();
        if (status >= 0)
            return status;
    }
    if (!gtk_init_check() || !gtk_layer_is_supported()) {
        g_printerr("A Wayland display with layer-shell support is required.\n");
        return 1;
    }

    int lock_fd = -1;
    if (!p.smoke) {
        const char *display_name = gdk_display_get_name(gdk_display_get_default());
        lock_fd = island_session_lock(g_getenv("XDG_RUNTIME_DIR"), display_name, &error);
        if (lock_fd < 0) {
            g_printerr("%s\n", error->message);
            return g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_AGAIN) ? 2 : 1;
        }
    }

    g_autofree char *shelf_path = g_build_filename(g_get_user_state_dir(), "orbit", "shelf", NULL);
    if (!p.smoke && !p.scene.demo_media)
        shelf_restore(&p, shelf_path, persist_shelf);
    p.started = g_get_monotonic_time();
    p.scene.date_time = p.clock;
    configure_calendar(&p, no_calendar, personal_events, calendar_holiday_groups, !no_lunar_dates);
    if (!p.scene.demo_media && !p.smoke) {
        p.media = island_media_new();
        p.audio = island_audio_new();
        p.sources = island_sources_new(p.media, p.audio, NULL, sources_changed, &p);
    }
    configure_player_helpers(&p, no_player_switcher, no_tab_sources, no_raise_player, TRUE);
    configure_media_volume(&p, no_media_volume);
    p.last_audio = island_audio_snapshot(p.audio);
    const IslandMediaSnapshot initial_media = media_snapshot(&p);
    p.target = target_geometry(&p, initial_media);
    p.music_target = p.scene.demo_media || (initial_media.has_player && initial_media.playing);
    p.scene.music_progress = p.music_target;
    apply_geometry(&p, p.target);

    p.loop = g_main_loop_new(NULL, FALSE);
    guint term_id = g_unix_signal_add(SIGTERM, stop_loop, p.loop);
    guint int_id = g_unix_signal_add(SIGINT, stop_loop, p.loop);
    p.window = GTK_WINDOW(gtk_window_new());
    IslandCanvas *canvas = g_object_new(island_canvas_get_type(), NULL);
    canvas->preview = &p;
    p.area = GTK_WIDGET(canvas);
    p.tools.view.state[3] = p.app_dnd;
    if (!p.smoke && !p.scene.demo_media) {
        p.tools.motion = p.motion != MOTION_OFF;
        p.tools.bounce = p.scene.dynamic_motion;
        island_tools_init(&p.tools, p.area, history);
        island_tools_set_camera_settings(&p.tools, &camera_settings);
        island_tools_set_sampling(&p.tools, quick_controls_mask, quick_metrics_mask,
                                  p.tools.view.gpu_probe, FALSE);
        if (!p.no_quick_tools && !no_favorites) {
            g_auto(IslandFavorites) prepared = island_tools_prepare_favorites(p.area, &favorite_apps, app_image);
            island_tools_replace_favorites(&p.tools, &prepared);
            p.favorite_apps = favorite_apps;
        }
        sync_quick_tools(&p);
    }
    configure_artwork_and_lyrics(&p, no_artwork, synced_lyrics);
    p.scene.accent = ISLAND_DEFAULT_ACCENT;
    GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(p.window));
    p.monitors = gdk_display_get_monitors(display);
    if (output_mode == OUTPUT_FIXED)
        p.connector = g_steal_pointer(&connector);
    g_autoptr(GdkMonitor) monitor = target_monitor(&p);
    g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css,
        "window.dynamic-island-preview, window.dynamic-island-preview drawingarea {"
        "  background: transparent; box-shadow: none;"
        "}");
    /* This surface needs alpha regardless of a user's window background rules.
     * Keep the override limited to the Orbit window and its drawing area. */
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
    p.keyboard_supported = gtk_layer_get_protocol_version() >= 4;
    if (!p.scene.no_file_shelf) {
        const char *formats[] = {"x-special/gnome-copied-files", "text/plain;charset=utf-8", "text/plain"};
        for (guint i = 0; i < G_N_ELEMENTS(formats); ++i)
            gdk_content_register_deserializer(formats[i], GDK_TYPE_FILE_LIST, shelf_text_read, NULL, NULL);
    }
    bind_canvas(&p, p.window, p.area, monitor, offset, reserve_space);
    update_clock(&p);
    p.clock_id = g_timeout_add_seconds(1, update_clock, &p);
    if (p.scene.demo_media)
        ensure_tick(&p);
    if (!p.smoke && !p.scene.demo_media) {
        if (!p.no_power_alerts || p.scene.show_battery || !p.no_low_battery) {
            check_power(&p);
            p.power_id = g_timeout_add_seconds(2, check_power, &p);
        }
        if (!p.no_brightness_control)
            p.brightnessctl = g_find_program_in_path("brightnessctl");
        sync_sensor_alert_sources(&p);
        sync_polled_sensors(&p, FALSE);
        if (p.sensors_id)
            check_sensors(&p);
    }
    gtk_window_present(p.window);
    p.monitor_watch = g_signal_connect(p.monitors, "items-changed", G_CALLBACK(outputs_changed), &p);
    sync_outputs(&p);
    if (!p.smoke && !p.scene.demo_media && app_notifications) {
        if (native && gtk_widget_get_mapped(GTK_WIDGET(p.window))) {
            p.notifications = island_notifications_native(allow_apps, block_apps, hide_content,
                p.banner_seconds, p.no_native_sound, FALSE,
                allow_noctalia_handoff ? ISLAND_NATIVE_ALLOW_NOCTALIA_HANDOFF : ISLAND_NATIVE_FREE_ONLY);
            island_notifications_set_activation_provider(p.notifications, notification_activation_token);
            if (!p.notifications) {
                g_warning("Native notifications unavailable; leaving the current receiver in place");
                show_notice(&p, "Không bật được Native", -1);
            }
        } else if (mirror)
            p.notifications = island_notifications_new(allow_apps, block_apps, hide_content);
        island_notifications_set_banner_policy(p.notifications, p.banner_seconds, p.no_native_sound);
        sync_app_suppression(&p);
        if (p.notifications && p.app_fallback)
            island_notifications_enable_fallback(p.notifications);
        if (p.notifications && !no_center) {
            p.scene.notification_center = TRUE;
            island_notifications_enable_center(p.notifications);
        }
    }
    sync_quick_tools(&p);
    p.game_apps = g_steal_pointer(&game_apps);
    p.hide_exceptions = g_steal_pointer(&hide_exceptions);
    if (!p.smoke && !p.scene.demo_media)
        sync_visibility_watch(&p, FALSE);
#ifdef ORBIT_RUST_ENTRY
    g_autofree char *pin_session = NULL;
    if (!p.smoke) {
        /* Match the identity used by the lock and control service, including
         * the runtime directory when the Wayland socket name is relative. */
        pin_session = island_session_key(g_getenv("XDG_RUNTIME_DIR"), gdk_display_get_name(display), NULL);
        p.pin_session = pin_session;
        p.pin_state_home = g_get_user_state_dir();
        load_compact_pin(&p);
        if (compact_pin_kind(&p.display) != ORBIT_DISPLAY_AUTO)
            retarget_geometry(&p, media_snapshot(&p), 0);
    }
#endif
    sync_backend_refresh(&p);
    if (p.smoke)
        p.smoke_timeout_id = g_timeout_add_seconds(4, smoke_timeout, &p);
    OrbitControl *control = p.smoke ? NULL : orbit_control_start(
        gdk_display_get_name(gdk_display_get_default()), control_command, &p);
    g_main_loop_run(p.loop);
    orbit_control_stop(control);

    g_clear_handle_id(&p.display_deadline_id, g_source_remove);
    g_clear_pointer(&p.display_metrics, island_controls_free);
    g_clear_pointer(&p.visibility, island_visibility_free);
    g_clear_pointer(&p.focus_outputs, g_hash_table_unref);
    g_free(p.game_apps);
    g_free(p.hide_exceptions);
    g_signal_handler_disconnect(p.monitors, p.monitor_watch);
    clear_connector_watches(&p);
    g_clear_handle_id(&p.monitor_idle, g_source_remove);
    g_free(p.connector);
    g_clear_pointer(&p.pointer_watch, island_pointer_free);
    destroy_satellites(&p);
    island_privacy_free(p.privacy);
    stop_profile_watch(&p);
    stop_layout_watch(&p);
    g_clear_pointer(&p.fcitx, island_fcitx_free);
    island_tools_clear(&p.tools);
    g_source_remove(int_id);
    g_source_remove(term_id);
    island_artwork_free(p.artwork);
    g_clear_pointer(&p.scene.cover_blur, cairo_surface_destroy);
    g_free(p.cover_uri);
    g_clear_pointer(&p.scene.previous_cover, cairo_surface_destroy);
    if (p.lyrics)
        island_lyrics_free(p.lyrics);
    g_clear_pointer(&p.scene.player_icon, cairo_surface_destroy);
    g_free(p.player_entry);
    g_free(p.compact_title);
    g_free(p.compact_artist);
    island_playback_clear(&p.playback);
    if (p.tick_id)
        gtk_widget_remove_tick_callback(p.area, p.tick_id);
    g_clear_handle_id(&p.close_id, g_source_remove);
    g_clear_handle_id(&p.hover_id, g_source_remove);
    g_clear_handle_id(&p.clock_id, g_source_remove);
    g_clear_handle_id(&p.refresh_id, g_source_remove);
    g_clear_handle_id(&p.power_id, g_source_remove);
    g_clear_handle_id(&p.sensors_id, g_source_remove);
    g_clear_handle_id(&p.screen_write_id, g_source_remove);
    g_clear_handle_id(&p.screen_child_id, g_source_remove);
    g_free(p.screen_device);
    g_free(p.brightnessctl);
    island_sensors_clear(&p.sensors);
    island_radio_free(p.radio);
    display_message(&p, NULL, 0);
    for (int i = 0; i < ISLAND_NOTICE_ROWS; ++i)
        g_clear_pointer(&p.notice_rows[i].icon, cairo_surface_destroy);
    island_notifications_free(p.notifications);
    g_clear_handle_id(&p.smoke_timeout_id, g_source_remove);
    p.drag_kind = DRAG_NONE;
    if (p.notice_window)
        gtk_window_destroy(p.notice_window);
    shelf_cancel_import(&p);
    gtk_window_destroy(p.window);
    shelf_cancel_preview(&p);
    island_panel_clear(&p.panel);
    g_clear_pointer(&p.input_region, cairo_region_destroy);
    gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(css));
    g_main_loop_unref(p.loop);
    island_agenda_free(p.selected_agenda);
    island_agenda_free(p.agenda);
    island_sources_free(p.sources);
    if (p.media)
        island_media_free(p.media);
    if (p.audio)
        island_audio_free(p.audio);
    if (lock_fd >= 0)
        close(lock_fd);
    return p.smoke && !p.smoke_complete ? 1 : 0;
}

int orbit_check_reload(int argc, char **argv, OrbitLiveOptions *options, char *error, size_t capacity)
{
    if (!options || !error || !capacity)
        return 2;
    error[0] = '\0';
    return run_or_check(argc, argv, NULL, NULL, options, error, capacity);
}

int orbit_run_with_reload(int argc, char **argv, OrbitReload reload, void *data)
{
    return run_or_check(argc, argv, reload, data, NULL, NULL, 0);
}

#ifndef ORBIT_RUST_ENTRY
int main(int argc, char **argv)
{
    return orbit_run_with_reload(argc, argv, NULL, NULL);
}
#endif
