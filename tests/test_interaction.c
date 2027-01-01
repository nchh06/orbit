#define island_audio_snapshot test_audio_snapshot
#define island_audio_adjust_volume test_audio_adjust_volume
#define gtk_file_launcher_launch test_launch_file
#define gtk_file_launcher_open_containing_folder test_launch_folder
#define island_notifications_at test_notice_at
#define island_notifications_count test_notice_count
#define island_notifications_unread test_notice_unread
#define island_notifications_actions test_notice_actions
#define island_notifications_activate test_notice_activate
#define island_notifications_pending test_notice_pending
#define island_notifications_focused test_notice_focused
#define island_notifications_launch_requested test_notice_launch_requested
#define main island_entry
#include "main.c"
#undef main
#undef gtk_file_launcher_launch
#undef gtk_file_launcher_open_containing_folder
#undef island_audio_adjust_volume
#undef island_audio_snapshot
#undef island_notifications_at
#undef island_notifications_count
#undef island_notifications_unread
#undef island_notifications_actions
#undef island_notifications_activate
#undef island_notifications_pending
#undef island_notifications_focused
#undef island_notifications_launch_requested
#undef ISLAND_NOTIFICATIONS_H
#include "island_notifications.h"
#include <glib/gstdio.h>

typedef struct {
    IslandMessage message;
    const char *labels[ISLAND_NOTICE_ACTIONS];
    guint actions, clicks, id;
    guint64 revision;
    int index;
    gboolean dispatched, queue_on_click, pending, focused;
    gboolean launch_on_click, launch_requested;
} TestNotice;

static TestNotice *notice_fixture;

static gboolean fake_notice(const IslandNotifications *n)
{
    return notice_fixture && (const void *)n == notice_fixture;
}

const IslandMessage *test_notice_at(const IslandNotifications *n, guint index,
                                   const char **time, gboolean *unread)
{
    if (!fake_notice(n))
        return island_notifications_at(n, index, time, unread);
    if (time)
        *time = index ? NULL : "16:48";
    if (unread)
        *unread = !index;
    return index ? NULL : &notice_fixture->message;
}

guint test_notice_count(const IslandNotifications *n)
{
    return fake_notice(n) ? 1 : island_notifications_count(n);
}

guint test_notice_unread(const IslandNotifications *n)
{
    return fake_notice(n) ? 1 : island_notifications_unread(n);
}

guint test_notice_actions(IslandNotifications *n, guint id, guint64 revision,
                          const char **labels, guint capacity)
{
    if (!fake_notice(n))
        return island_notifications_actions(n, id, revision, labels, capacity);
    g_assert_cmpuint(id, ==, notice_fixture->message.id);
    g_assert_cmpuint(revision, ==, notice_fixture->message.revision);
    const guint count = MIN(capacity, notice_fixture->actions);
    for (guint i = 0; i < count; ++i)
        labels[i] = notice_fixture->labels[i];
    return count;
}

gboolean test_notice_activate(IslandNotifications *n, guint id, guint64 revision, int index)
{
    if (!fake_notice(n))
        return island_notifications_activate(n, id, revision, index);
    notice_fixture->clicks++;
    notice_fixture->id = id;
    notice_fixture->revision = revision;
    notice_fixture->index = index;
    notice_fixture->pending = notice_fixture->queue_on_click;
    notice_fixture->launch_requested = notice_fixture->launch_on_click;
    return notice_fixture->dispatched;
}

gboolean test_notice_pending(const IslandNotifications *n, guint id)
{
    return fake_notice(n) ? notice_fixture->pending : island_notifications_pending(n, id);
}

gboolean test_notice_focused(const IslandNotifications *n, guint id, guint64 revision)
{
    return fake_notice(n) ? notice_fixture->focused : island_notifications_focused(n, id, revision);
}

gboolean test_notice_launch_requested(const IslandNotifications *n, guint id, guint64 revision)
{
    if (!fake_notice(n))
        return island_notifications_launch_requested(n, id, revision);
    return notice_fixture->launch_requested && id == notice_fixture->id &&
           revision == notice_fixture->revision;
}

struct IslandAudio {
    IslandAudioSnapshot snapshot;
    unsigned writes;
};

IslandAudioSnapshot test_audio_snapshot(const IslandAudio *audio)
{
    return audio ? audio->snapshot : (IslandAudioSnapshot){0};
}

void test_audio_adjust_volume(IslandAudio *audio, double delta)
{
    g_assert_true(audio->snapshot.has_output);
    audio->snapshot.output_volume += delta;
    audio->snapshot.output_revision++;
    audio->writes++;
}

static void init_preview(Preview *p, Motion motion)
{
    *p = (Preview){
        .motion = motion, .corner_radius = 28, .close_delay_ms = 100,
        .interaction = default_interaction,
        .scene = {
            .date_time = "Thứ Tư 23/12 · 16:48", .expanded_clock = "16:48",
            .dynamic_motion = motion == MOTION_DYNAMIC,
            .elastic_motion = motion == MOTION_DYNAMIC || motion == MOTION_SMOOTH,
        },
        /* Keep the widget unmapped so the test controls the spring clock. */
        .area = g_object_ref_sink(gtk_drawing_area_new()),
    };
    p->target = target_geometry(p, (IslandMediaSnapshot){0});
    p->scene.panel = &p->panel;
    p->scene.page_progress = 1;
    apply_geometry(p, p->target);
}

static void clear_preview(Preview *p)
{
    island_playback_clear(&p->playback);
    g_free(p->compact_title);
    g_free(p->compact_artist);
    island_tools_clear(&p->tools);
    shelf_cancel_import(p);
    shelf_cancel_preview(p);
    g_clear_handle_id(&p->screen_write_id, g_source_remove);
    g_clear_handle_id(&p->screen_child_id, g_source_remove);
    g_free(p->screen_device);
    g_free(p->brightnessctl);
    island_sensors_clear(&p->sensors);
    clear_selected_agenda(p);
    g_clear_pointer(&p->agenda, island_agenda_free);
    g_clear_handle_id(&p->hover_id, g_source_remove);
    g_clear_handle_id(&p->close_id, g_source_remove);
    g_object_unref(p->area);
    island_panel_clear(&p->panel);
}

static void enter(Preview *p)
{
    pointer_enter(NULL, p->scene.x + p->scene.width / 2, 10, p);
}

static GSource *find_timer(guint id)
{
    return g_main_context_find_source_by_id(NULL, id);
}

static void fire_timer(guint *id)
{
    g_assert_cmpuint(*id, !=, 0);
    GSource *source = find_timer(*id);
    g_assert_nonnull(source);
    g_source_set_ready_time(source, 0);
    while (*id && g_main_context_iteration(NULL, FALSE))
        continue;
    g_assert_cmpuint(*id, ==, 0);
}

static void test_control_command(void)
{
    Preview p;
    gboolean expanded;
    init_preview(&p, MOTION_OFF);
    p.focus = ISLAND_FOCUS_GAME;
    g_assert_nonnull(control_command(ORBIT_TOGGLE, &expanded, NULL, NULL, &p));
    g_assert_false(p.expanded);
    p.focus = ISLAND_FOCUS_NORMAL;
    g_assert_null(control_command(ORBIT_EXPAND, &expanded, NULL, NULL, &p));
    g_assert_true(expanded);
    check_pointer(&p);
    g_assert_cmpuint(p.close_id, ==, 0);
    enter(&p);
    pointer_leave(NULL, &p);
    g_assert_cmpuint(p.close_id, !=, 0);
    g_assert_null(control_command(ORBIT_EXPAND, &expanded, NULL, NULL, &p));
    g_assert_cmpuint(p.close_id, ==, 0);
    enter(&p);
    pointer_leave(NULL, &p);
    fire_timer(&p.close_id);
    g_assert_false(p.expanded);
    p.tools.view.recording = TRUE;
    g_assert_nonnull(control_command(ORBIT_QUIT, &expanded, NULL, NULL, &p));
    g_assert_null(control_command(ORBIT_STATUS, &expanded, NULL, NULL, &p));
    g_assert_false(expanded);
    p.tools.view.recording = FALSE;
    clear_preview(&p);
}

static int fixture_reload(void *data, const char *fingerprint, OrbitLiveOptions *options,
                          char *error, size_t capacity)
{
    gboolean *reject = data;
    /* Write a different candidate even on failure to prove the controller
     * does not apply any output from a rejected transaction. */
    *options = (OrbitLiveOptions){
        .background_rgb = *reject ? 0x01000000 : 0x01112233,
        .accent_rgb = 0x01445566,
        .background_opacity = 83,
        .notch_border = 1,
        .volume_step = 9,
        .overridden = TRUE,
    };
    if (fingerprint) {
        g_strlcpy(error, "Snapshot changed.", capacity);
        return ORBIT_RELOAD_SNAPSHOT_MISMATCH;
    }
    if (!*reject)
        return 0;
    g_strlcpy(error, "reserve_space requires a restart.", capacity);
    return ORBIT_RELOAD_RESTART;
}

static void test_control_reload(void)
{
    enum { COUNTDOWN = 0, TIMER_TOGGLE = 6 };
    Preview p;
    gboolean expanded = FALSE, reject = TRUE;
    OrbitApplyResult apply;
    TestNotice notice = {.message = {.id = 42, .revision = 27, .app = "Test", .action = TRUE}};
    init_preview(&p, MOTION_DYNAMIC);
    p.scene.hide_border = TRUE;
    p.scene.surface_opacity = 1.0;
    p.cover_accent = TRUE;
    p.cover_color = 0x345678;
    p.reload = fixture_reload;
    p.reload_data = &reject;
    p.expanded = TRUE;
    p.scene.page = PAGE_NOTIFICATIONS;
    p.banner_id = 42;
    p.banner_revision = 27;
    notice_fixture = &notice;
    p.notifications = (IslandNotifications *)&notice;
    p.panel.files[0] = g_file_new_for_path("/synthetic-shelf-item");
    p.panel.count = 1;
    GFile *file = p.panel.files[0];
    island_timer_init(&p.timer, 5, 25, 5);
    const gint64 timer_start = g_get_monotonic_time();
    island_timer_action(&p.timer, COUNTDOWN, TIMER_TOGGLE, timer_start);
    g_assert_true(p.timer.modes[0].running);

    g_assert_cmpstr(control_command(ORBIT_RELOAD, &expanded, &apply, NULL, &p), ==,
                    "reserve_space requires a restart.");
    g_assert_cmpint(apply, ==, ORBIT_APPLY_RESTART);
    g_assert_cmpuint(p.scene.background_rgb, ==, 0);
    g_assert_cmpfloat(p.scene.surface_opacity, ==, 1.0);
    g_assert_cmpint(p.interaction.volume_step, ==, default_interaction.volume_step);
    g_assert_true(p.scene.hide_border);
    g_assert_true(p.cover_accent);

    reject = FALSE;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &apply, "stale", &p));
    g_assert_cmpint(apply, ==, ORBIT_APPLY_SNAPSHOT_MISMATCH);
    g_assert_cmpuint(p.scene.background_rgb, ==, 0);
    p.notice_press.hit = NOTICE_ACTION;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &apply, NULL, &p));
    g_assert_cmpint(apply, ==, ORBIT_APPLY_BUSY);
    g_assert_cmpuint(p.scene.background_rgb, ==, 0);
    p.notice_press.hit = 0;
    p.screen_child_id = 1;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &apply, NULL, &p));
    g_assert_cmpint(apply, ==, ORBIT_APPLY_BUSY);
    g_assert_cmpuint(p.scene.background_rgb, ==, 0);
    p.screen_child_id = 0;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &apply, NULL, &p));
    g_assert_cmpint(apply, ==, ORBIT_APPLY_OVERRIDDEN);
    g_assert_true(expanded);
    g_assert_cmpuint(p.scene.background_rgb, ==, 0x01112233);
    g_assert_cmpuint(p.scene.accent_rgb, ==, 0x01445566);
    g_assert_cmpfloat(p.scene.surface_opacity, ==, .83);
    g_assert_cmpint(p.interaction.volume_step, ==, 9);
    g_assert_false(p.scene.hide_border);
    g_assert_false(p.cover_accent);
    g_assert_cmpuint(p.cover_color, ==, 0);
    g_assert_cmpint(p.motion, ==, MOTION_DYNAMIC);
    g_assert_cmpint(p.scene.page, ==, PAGE_NOTIFICATIONS);
    g_assert_true(p.timer.modes[0].running);
    g_assert_cmpint(p.timer.modes[0].started_us, ==, timer_start);
    g_assert_true(p.panel.files[0] == file);
    g_assert_cmpuint(p.panel.count, ==, 1);
    g_assert_cmpuint(p.banner_id, ==, 42);
    g_assert_cmpuint(p.banner_revision, ==, 27);
    g_assert_cmpuint(notice.clicks, ==, 0);
    g_assert_true(notice.message.action);
    g_assert_true(p.notifications == (IslandNotifications *)&notice);
    p.notifications = NULL;
    notice_fixture = NULL;
    clear_preview(&p);
}

static void test_reload_validation(void)
{
    OrbitLiveOptions options = {.volume_step = 10};
    char error[256];
    char name[] = "orbit";
    char opacity[] = "--background-opacity=82";
    char color[] = "--accent-color=#112233";
    char handoff[] = "--allow-noctalia-handoff";
    char *invalid[] = {name, opacity, color, handoff, NULL};
    g_assert_cmpint(orbit_check_reload(4, invalid, &options, error, sizeof error), ==, 2);
    g_assert_nonnull(strstr(error, "--allow-noctalia-handoff"));
    g_assert_cmpint(options.volume_step, ==, 10);
    g_assert_cmpint(options.background_opacity, ==, 0);

    char *valid[] = {name, opacity, color, NULL};
    g_assert_cmpint(orbit_check_reload(3, valid, &options, error, sizeof error), ==, 0);
    g_assert_cmpstr(error, ==, "");
    g_assert_cmpint(options.background_opacity, ==, 82);
    g_assert_cmpuint(options.accent_rgb, ==, 0x01112233);
    g_assert_cmpint(options.volume_step, ==, default_interaction.volume_step);
}

static void test_live_settings(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    LiveSettings live = {0};
    OrbitLiveOptions options = { .native = &live };
    char error[256];
    char *args[] = {"orbit", "--no-expanded-clock", "--motion=off", "--font-family=Test Sans",
                    "--ui-scale=115", "--reserve-space", "--offset-y=0", "--shadow",
                    "--brightness-step=10", "--page-order=time,home,calendar,shelf,quick,notifications", NULL};
    g_assert_cmpint(orbit_check_reload(G_N_ELEMENTS(args) - 1, args, &options, error, sizeof error), ==, 0);
    apply_live_options(&p, &options);
    memset(&live, 0, sizeof live);
    g_assert_null(p.scene.expanded_clock);
    g_assert_cmpstr(p.scene.font_family, ==, "Test Sans");
    g_assert_cmpint(p.scene.page_order[0], ==, PAGE_TIME);
    g_assert_false(p.scene.dynamic_motion);
    g_assert_false(p.tools.motion);
    g_assert_true(p.scene.shadow);
    g_assert_false(p.scene.round_top);
    g_assert_true(p.shelf_edge);
    g_assert_cmpint(p.ui_scale, ==, 115);
    g_assert_cmpint(p.interaction.brightness_step, ==, 10);
    char *defaults[] = {"orbit", NULL};
    g_assert_cmpint(orbit_check_reload(1, defaults, &options, error, sizeof error), ==, 0);
    apply_live_options(&p, &options);
    g_assert_true(p.scene.expanded_clock == p.clock_time);
    g_assert_null(p.scene.font_family);
    g_assert_true(p.tools.motion);
    g_assert_false(p.shelf_edge);
    g_assert_cmpint(p.ui_scale, ==, 100);
    clear_preview(&p);
}

typedef struct {
    char **args;
    gboolean reject;
} PolicyReload;

static int reload_policy(void *data, const char *fingerprint, OrbitLiveOptions *options,
                         char *error, size_t capacity)
{
    g_assert_null(fingerprint);
    PolicyReload *fixture = data;
    const int argc = g_strv_length(fixture->args);
    g_autofree char **args = g_memdup2(fixture->args, (argc + 1) * sizeof *args);
    const int status = orbit_check_reload(argc, args, options, error, capacity);
    if (!status && fixture->reject) {
        g_strlcpy(error, "Mixed edit requires restart.", capacity);
        return ORBIT_RELOAD_RESTART;
    }
    return status;
}

typedef struct {
    GMainLoop *loop;
    guint id;
} PolicyNotify;

static void policy_notify_done(GObject *source, GAsyncResult *result, gpointer data)
{
    PolicyNotify *pending = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    g_assert_no_error(error);
    g_variant_get(reply, "(u)", &pending->id);
    g_main_loop_quit(pending->loop);
}

static guint policy_notify(GDBusConnection *bus, guint replaces, gboolean silent)
{
    const char *name = "org.freedesktop.Notifications";
    const char *actions[] = {"default", "Open", NULL};
    GVariantBuilder hints;
    g_variant_builder_init(&hints, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&hints, "{sv}", "suppress-sound", g_variant_new_boolean(silent));
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    PolicyNotify pending = { .loop = loop };
    g_dbus_connection_call(bus, name, "/org/freedesktop/Notifications", name, "Notify",
        g_variant_new("(susss^as@a{sv}i)", "Test", replaces, "", "Title", "Body",
                      actions, g_variant_builder_end(&hints), -1),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, NULL, policy_notify_done, &pending);
    g_main_loop_run(loop);
    g_assert_cmpuint(pending.id, >, 0);
    return pending.id;
}

static void test_reload_session_guards(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.panel.capacity = 4;
    p.scene.time_tools = TRUE;
    island_timer_init(&p.timer, 5, 25, 5);
    island_timer_action(&p.timer, 0, 6, 0);
    island_timer_action(&p.timer, 0, 6, G_USEC_PER_SEC);
    g_autoptr(GFile) first = g_file_new_for_path("/first");
    g_autoptr(GFile) second = g_file_new_for_path("/second");
    g_assert_true(island_panel_add(&p.panel, first));
    g_assert_true(island_panel_add(&p.panel, second));
    p.panel.pinned[0] = TRUE;
    char *args[] = {"orbit", "--motion=off", "--volume-step=10", "--no-time-tools",
                    "--shelf-capacity=1", NULL};
    PolicyReload fixture = {.args = args};
    p.reload = reload_policy;
    p.reload_data = &fixture;
    gboolean expanded;
    OrbitApplyResult result;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_TIMER);
    g_assert_true(p.scene.time_tools);
    args[3] = "--countdown-minutes=10";
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_CAPACITY);
    g_assert_cmpint(p.interaction.volume_step, ==, default_interaction.volume_step);
    g_assert_cmpuint(p.panel.capacity, ==, 4);
    g_assert_cmpuint(p.panel.count, ==, 2);
    g_assert_true(p.panel.pinned[0]);
    g_assert_cmpint(p.timer.configured_countdown, ==, 5);
    args[4] = "--shelf-capacity=2";
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_CONFIRMED);
    g_assert_cmpuint(p.panel.capacity, ==, 2);
    g_assert_cmpint(p.interaction.volume_step, ==, 10);
    g_assert_cmpint(island_timer_snapshot(&p.timer, 0, 0).seconds, ==, 299);
    island_timer_action(&p.timer, 0, 7, 0);
    g_assert_cmpint(island_timer_snapshot(&p.timer, 0, 0).seconds, ==, 600);
    clear_preview(&p);
}

static void test_reload_policy(void)
{
    g_autofree char *pid1 = NULL;
    g_file_get_contents("/proc/1/comm", &pid1, NULL, NULL);
    const char *bus_address = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    const char *data_dir = g_get_user_data_dir();
    if (g_strcmp0(pid1, "bwrap\n") || g_strcmp0(g_getenv("ISLAND_TEST_DISPLAY"), "orbit-test") ||
        g_strcmp0(gdk_display_get_name(gdk_display_get_default()), "orbit-test") ||
        !bus_address || !g_str_has_prefix(bus_address, "unix:path=/tmp/") ||
        !g_str_has_prefix(data_dir, "/tmp/home/")) {
        g_test_skip("Requires the private Wayland/D-Bus sandbox");
        return;
    }

    g_autofree char *dir = g_build_filename(data_dir, "applications", NULL);
    g_assert_cmpint(g_mkdir_with_parents(dir, 0700), ==, 0);
    g_autofree char *desktop = g_build_filename(dir, "org.orbit.ReloadTest.desktop", NULL);
    g_assert_true(g_file_set_contents(desktop, "[Desktop Entry]\nType=Application\n"
                         "Name=Orbit reload favorite\nExec=/usr/bin/false\n", -1, NULL));

    Preview p;
    init_preview(&p, MOTION_OFF);
    island_tools_init(&p.tools, p.area, FALSE);
    p.notifications = island_notifications_native(NULL, NULL, FALSE, 4, FALSE, FALSE,
                                                   ISLAND_NATIVE_FREE_ONLY);
    g_assert_nonnull(p.notifications);
    island_notifications_enable_center(p.notifications);
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    g_assert_no_error(error);

    gboolean expanded;
    OrbitApplyResult result;
    char *initial[] = {"orbit", "--motion=off", "--game-allow=apps,audio,system,timer",
                       "--fullscreen-allow=apps,system", "--favorite-apps=org.orbit.ReloadTest.desktop", NULL};
    PolicyReload reload = {.args = initial};
    p.reload = reload_policy;
    p.reload_data = &reload;
    p.focus = ISLAND_FOCUS_GAME;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_CONFIRMED);
    g_assert_cmpstr(p.tools.view.favorite[0], ==, "Orbit reload favorite");
    g_assert_true(p.tools.view.enabled[3]);

    const guint first = policy_notify(bus, 0, TRUE);
    const guint queued = policy_notify(bus, 0, TRUE);
    gint64 now = g_get_monotonic_time();
    const IslandMessage *head = island_notifications_poll(p.notifications, now);
    g_assert_nonnull(head);
    g_assert_cmpuint(head->id, ==, first);
    g_assert_true(head->action);
    display_message(&p, head, now);
    const gint64 first_deadline = p.banner_until;
    g_assert_cmpint(first_deadline, ==, now + 4 * G_USEC_PER_SEC);
    g_assert_cmpuint(island_notifications_count(p.notifications), ==, 2);

    char *muted[] = {"orbit", "--motion=off", "--game-allow=apps,audio,system,timer",
                     "--fullscreen-allow=apps,system", "--no-native-sound", "--banner-seconds=9",
                     "--favorite-apps=org.orbit.ReloadTest.desktop", NULL};
    reload.args = muted;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(p.banner_until, ==, first_deadline);
    g_assert_cmpint(island_notifications_banner_seconds(p.notifications, queued), ==, 4);
    const guint newest = policy_notify(bus, 0, FALSE);
    g_assert_cmpint(island_notifications_banner_seconds(p.notifications, newest), ==, 9);
    island_notifications_expire(p.notifications, first);
    now = g_get_monotonic_time();
    head = island_notifications_poll(p.notifications, now);
    g_assert_nonnull(head);
    g_assert_cmpuint(head->id, ==, queued);
    display_message(&p, head, now);
    g_assert_cmpint(p.banner_until, ==, now + 4 * G_USEC_PER_SEC);
    island_notifications_expire(p.notifications, queued);
    now = g_get_monotonic_time();
    head = island_notifications_poll(p.notifications, now);
    g_assert_nonnull(head);
    g_assert_cmpuint(head->id, ==, newest);
    g_assert_true(head->silent);
    display_message(&p, head, now);
    g_assert_cmpint(p.banner_until, ==, now + 9 * G_USEC_PER_SEC);

    GAppInfo *favorite = p.tools.favorites.apps[0];
    gpointer weak_favorite = favorite;
    g_object_add_weak_pointer(G_OBJECT(favorite), &weak_favorite);
    char *suppress[] = {"orbit", "--motion=off", "--no-fullscreen-alerts", "--game-allow=none",
                        "--fullscreen-allow=none", "--banner-seconds=12", "--no-quick-dnd",
                        "--no-favorites", "--favorite-apps=org.orbit.Other.desktop", "--app-dnd",
                        "--no-quick-wifi", "--no-quick-mic", "--no-quick-bluetooth", "--no-system-metrics", NULL};
    reload.args = suppress;
    reload.reject = TRUE;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_RESTART);
    g_assert_false(p.no_fullscreen_alerts);
    g_assert_cmpuint(p.banner_id, ==, newest);
    g_assert_true(p.tools.favorites.apps[0] == favorite);
    g_assert_cmpstr(p.tools.view.favorite[0], ==, "Orbit reload favorite");
    g_assert_cmpint(p.banner_seconds, ==, 9);

    g_clear_pointer(&p.scene.app_icon, cairo_surface_destroy);
    cairo_surface_t *dummy_icon = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    p.scene.app_icon = cairo_surface_reference(dummy_icon);
    p.feedback = ISLAND_AUDIO_FEEDBACK_OUTPUT;
    p.feedback_until = first_deadline;
    p.scene.system_notice = "Synthetic system notice";
    p.notice_kind = EVENT_CAPS;
    p.events.items[0] = (IslandEvent){.kind = EVENT_TIMER};
    p.events.count = 1;
    reload.reject = FALSE;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(p.focus, ==, ISLAND_FOCUS_GAME);
    g_assert_cmpint(p.feedback, ==, ISLAND_AUDIO_FEEDBACK_NONE);
    g_assert_cmpuint(p.events.count, ==, 0);
    g_assert_false(notice_active(&p));
    g_assert_null(p.scene.app_name);
    g_assert_null(p.scene.app_title);
    g_assert_null(p.scene.app_icon);
    g_assert_cmpuint(cairo_surface_get_reference_count(dummy_icon), ==, 1);
    cairo_surface_destroy(dummy_icon);
    g_assert_null(island_notifications_poll(p.notifications, g_get_monotonic_time()));
    g_assert_cmpuint(island_notifications_count(p.notifications), ==, 3);
    g_assert_null(p.scene.quick);
    g_assert_null(p.tools.view.favorite[0]);
    g_assert_null(p.tools.view.icons[0]);
    g_assert_null(weak_favorite);
    g_assert_true(p.app_dnd);
    g_assert_cmpint(p.tools.view.state[3], ==, 1);

    /* Reveal DND without resetting it; a manual change then survives unrelated policy edits. */
    char *reveal[] = {"orbit", "--motion=off", "--app-dnd", "--game-allow=apps",
                      "--fullscreen-allow=apps", "--banner-seconds=12", NULL};
    reload.args = reveal;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_true(p.tools.view.enabled[3]);
    g_assert_cmpint(p.tools.view.state[3], ==, 1);
    island_tools_action(&p.tools, 3);
    sync_app_suppression(&p);
    g_assert_null(island_notifications_poll(p.notifications, g_get_monotonic_time()));
    reveal[5] = "--banner-seconds=11";
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(p.tools.view.state[3], ==, 0);
    g_assert_true(alert_allowed(&p, ALERT_APPS));
    g_assert_null(island_notifications_poll(p.notifications, g_get_monotonic_time()));
    g_assert_cmpuint(island_notifications_count(p.notifications), ==, 3);
    const guint fresh = policy_notify(bus, 0, TRUE);
    now = g_get_monotonic_time();
    head = island_notifications_poll(p.notifications, now);
    g_assert_nonnull(head);
    g_assert_cmpuint(head->id, ==, fresh);
    display_message(&p, head, now);
    g_assert_cmpint(p.banner_until, ==, now + 11 * G_USEC_PER_SEC);
    display_message(&p, NULL, 0);
    g_clear_pointer(&p.notifications, island_notifications_free);
    clear_preview(&p);
    g_assert_cmpint(g_unlink(desktop), ==, 0);
}

static void test_reload_tools(void)
{
    g_autofree char *pid1 = NULL;
    g_file_get_contents("/proc/1/comm", &pid1, NULL, NULL);
    if (g_strcmp0(pid1, "bwrap\n") ||
        g_strcmp0(gdk_display_get_name(gdk_display_get_default()), "orbit-test") ||
        !g_str_has_prefix(g_get_user_data_dir(), "/tmp/home/")) {
        g_test_skip("Requires the private Wayland sandbox");
        return;
    }
    g_autofree char *dir = g_build_filename(g_get_user_data_dir(), "applications", NULL);
    g_assert_cmpint(g_mkdir_with_parents(dir, 0700), ==, 0);
    g_autofree char *desktop = g_build_filename(dir, "org.orbit.ReloadTest.desktop", NULL);
    g_assert_true(g_file_set_contents(desktop, "[Desktop Entry]\nType=Application\n"
        "Name=Orbit reload favorite\nExec=/usr/bin/false\n", -1, NULL));

    Preview p;
    init_preview(&p, MOTION_OFF);
    p.no_quick_tools = TRUE;
    p.tools.view.state[3] = 1; /* A session toggle, not an app-dnd config change. */
    p.tools.view.enabled[4] = TRUE;
    p.tools.view.camera_mirror = TRUE;
    p.tools.view.video_mic = TRUE;
    island_tools_init(&p.tools, p.area, FALSE);
    sync_quick_tools(&p);
    g_assert_null(p.scene.quick);

    gboolean expanded;
    OrbitApplyResult result;
#define TOOLS_CAMERA_CONFIG "--webcam", "--webcam-mirror", "--webcam-mic"
    char *hidden[] = {"orbit", TOOLS_CAMERA_CONFIG, "--motion=off", "--no-quick-tools", "--gpu-probe",
                      "--no-quick-wifi", "--no-quick-bluetooth", "--no-quick-mic",
                      "--no-metric-cpu", "--no-metric-ram", "--no-metric-cpu-temp",
                      "--no-metric-gpu", "--no-metric-gpu-temp", "--no-metric-vram",
                      "--favorite-apps=org.orbit.ReloadTest.desktop", NULL};
    PolicyReload reload = {.args = hidden};
    p.reload = reload_policy;
    p.reload_data = &reload;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_CONFIRMED);
    g_assert_null(p.scene.quick);
    g_assert_null(p.tools.favorites.apps[0]);
    g_assert_true(p.tools.view.gpu_probe);
    g_assert_cmpuint(p.tools.view.metrics, ==, 0);
    for (guint i = 0; i < 3; i++)
        g_assert_false(p.tools.view.enabled[i]);

    char *enabled[] = {"orbit", TOOLS_CAMERA_CONFIG, "--motion=off", "--clipboard-history", "--no-system-metrics",
                       "--no-quick-wifi", "--no-quick-bluetooth", "--no-quick-mic",
                       "--favorite-apps=org.orbit.ReloadTest.desktop", NULL};
    reload.args = enabled;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_nonnull(p.scene.quick);
    g_assert_cmpstr(p.tools.view.favorite[0], ==, "Orbit reload favorite");
    g_assert_cmpuint(p.tools.view.metrics, ==, 0);
    p.tools.history.items[0] = g_strdup("Retained sample");
    show_page(&p, PAGE_QUICK);
    g_assert_cmpstr(p.tools.view.history[0], ==, "Retained sample");
    g_assert_null(p.tools.controls);
    g_assert_null(p.tools.camera);
    g_assert_cmpuint(p.tools.refresh, ==, 0);

    GdkClipboard *clipboard = gtk_widget_get_clipboard(p.area);
    gdk_clipboard_set_text(clipboard, "Pending sample");
    island_tools_action(&p.tools, 5);
    g_assert_nonnull(p.tools.history.pending);
    char *no_history[] = {"orbit", TOOLS_CAMERA_CONFIG, "--motion=off", "--no-system-metrics",
                          "--no-quick-wifi", "--no-quick-bluetooth", "--no-quick-mic", NULL};
    reload.args = no_history;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(p.scene.page, ==, PAGE_QUICK);
    g_assert_null(p.tools.history.pending);
    g_assert_null(p.tools.view.history[0]);
    g_assert_false(p.tools.view.enabled[5]);
    g_assert_cmpstr(p.tools.history.items[0], ==, "Retained sample");
    reload.args = enabled;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpstr(p.tools.view.history[0], ==, "Retained sample");
    g_assert_null(p.tools.history.pending);

    /* Fixtures only; never sample host procfs/sysfs or spawn control helpers. */
    if (g_getenv("ISLAND_CONTROLS_PROC_ROOT") && g_getenv("ISLAND_CONTROLS_SYS_ROOT")) {
        char *metrics[] = {"orbit", TOOLS_CAMERA_CONFIG, "--motion=off", "--no-quick-wifi", "--no-quick-bluetooth",
                           "--no-quick-mic", "--no-metric-cpu", "--no-metric-cpu-temp",
                           "--no-metric-gpu", "--no-metric-gpu-temp", "--no-metric-vram", NULL};
        reload.args = metrics;
        g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
        g_assert_true(island_controls_matches(p.tools.controls, 0, METRIC_BIT(METRIC_RAM)));
        g_assert_false(island_controls_command_pending(p.tools.controls));
        const guint source = p.tools.refresh;
        g_assert_cmpuint(source, !=, 0);
        g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
        g_assert_cmpuint(p.tools.refresh, ==, source);
#ifdef ORBIT_RUST_ENTRY
        show_page(&p, PAGE_HOME);
        g_assert_true(change_display(&p, ORBIT_DISPLAY_PERFORMANCE));
        g_assert_true(island_controls_matches(p.display_metrics, 0, METRIC_BIT(METRIC_RAM)));
        char *cpu_only[] = {"orbit", TOOLS_CAMERA_CONFIG, "--motion=off", "--no-metric-ram", "--no-metric-cpu-temp",
                            "--no-metric-gpu", "--no-metric-gpu-temp", "--no-metric-vram", NULL};
        reload.args = cpu_only;
        g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
        retarget_geometry(&p, (IslandMediaSnapshot){0}, 0);
        g_assert_true(island_controls_matches(p.display_metrics, 0, METRIC_BIT(METRIC_CPU)));
        g_assert_cmpint(p.scene.display_ram, ==, -1);
#endif
    }
    reload.args = hidden;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    retarget_geometry(&p, (IslandMediaSnapshot){0}, 0);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    g_assert_null(p.scene.quick);
    g_assert_null(p.tools.controls);
    g_assert_null(p.display_metrics);
    g_clear_handle_id(&p.display_deadline_id, g_source_remove);
    g_assert_cmpuint(p.tools.refresh, ==, 0);
    g_assert_cmpuint(p.tools.initial, ==, 0);
    g_assert_true(p.tools.view.enabled[4]);
    g_assert_true(p.tools.view.camera_mirror);
    g_assert_true(p.tools.view.video_mic);
    g_assert_true(p.tools.camera_settings.video_mic);
    g_assert_cmpint(p.tools.view.state[3], ==, 1);

    g_autofree char *path = g_build_filename(dir, "reload-tools.png", NULL);
    cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 2, 2);
    g_assert_cmpint(cairo_surface_write_to_png(image, path), ==, CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(image);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_assert_true(island_panel_add(&p.panel, file));
    p.panel.pinned[0] = TRUE;
    show_page(&p, PAGE_SHELF);
    g_assert_nonnull(p.shelf_job);
    g_autoptr(GCancellable) old_job = g_object_ref(p.shelf_job);
    char *no_thumbnails[] = {"orbit", TOOLS_CAMERA_CONFIG, "--motion=off", "--no-quick-tools",
                             "--no-shelf-thumbnails", NULL};
#undef TOOLS_CAMERA_CONFIG
    reload.args = no_thumbnails;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_true(g_cancellable_is_cancelled(old_job));
    for (int i = 0; i < 2; i++) {
        const gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        while (p.shelf_job && g_get_monotonic_time() < deadline) {
            g_main_context_iteration(NULL, FALSE);
            g_usleep(1000);
        }
        g_assert_null(p.shelf_job);
        g_assert_nonnull(p.panel.details[0]);
        g_assert_true(g_str_has_prefix(p.panel.details[0], "PNG · "));
        g_assert_cmpint(p.panel.thumbnails[0] != NULL, ==, i);
        g_assert_true(p.panel.pinned[0]);
        g_assert_true(g_file_equal(p.panel.files[0], file));
        reload.args = hidden;
        g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    }
    reload.args = no_thumbnails;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_null(p.panel.thumbnails[0]);
    g_assert_null(p.shelf_job);
    clear_preview(&p);
    g_remove(path);
    g_remove(desktop);
}

#ifdef ORBIT_RUST_ENTRY
/* Locate controls through the same hit regions as the Home renderer. */
static void select_card(Preview *p, int choice)
{
    if (!p->expanded)
        set_expanded(p, TRUE);
    apply_geometry(p, p->target);
    const IslandScene scene = scene_now(p);
    for (int y = 208; y < scene.height; y += 4) {
        for (int x = 0; x < scene.width; x += 4) {
            if (island_view_display_hit(&scene, scene.x + x, scene.y + y) == choice) {
                dispatch_press(scene.x + x, scene.y + y, p);
                g_assert_true(p->expanded);
                g_assert_cmpint(p->scene.page, ==, PAGE_HOME);
                if (choice != DISPLAY_PIN)
                    g_assert_cmpint(p->scene.display_selected, ==, choice);
                return;
            }
        }
    }
    g_error("Missing Home display choice %d", choice);
}

static void leave_home(Preview *p)
{
    pointer_leave(NULL, p);
    fire_timer(&p->close_id);
    g_assert_false(p->expanded);
    apply_geometry(p, p->target);
    enter(p);
}

static void test_smart_display(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.scene.time_tools = TRUE;
    p.scene.notification_center = TRUE;
    p.scene.demo_media = TRUE;
    p.no_audio_alerts = TRUE;
    p.audio = &(IslandAudio){.snapshot = {.has_output = TRUE, .output_volume = .5}};
    p.pointer_present = TRUE;
    p.pointer_x = p.scene.x + p.scene.width / 2;
    p.pointer_y = p.scene.y + 10;
    const IslandMediaSnapshot playing = {.has_player = TRUE, .playing = TRUE, .title = "First"};
    retarget_geometry(&p, playing, 0);
    g_assert_cmpfloat(p.target.width, ==, 248);

    select_card(&p, ORBIT_DISPLAY_CLOCK);
    g_assert_false(change_display(&p, ORBIT_DISPLAY_TIMER));
    g_assert_cmpfloat(p.target.height, ==, 256);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_CLOCK);
    g_assert_cmpint(p.scene.display_mode, ==, ORBIT_DISPLAY_MODE_MANUAL);
    g_assert_cmpuint(p.audio->writes, ==, 0);
    leave_home(&p);
    cancel_hover(&p);
    g_assert_cmpfloat(p.target.width, ==, 220);
    fire_timer(&p.display_deadline_id);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_AUTO);
    g_assert_cmpfloat(p.target.width, ==, 248);

    select_card(&p, ORBIT_DISPLAY_CLOCK);
    select_card(&p, DISPLAY_PIN);
    leave_home(&p);
    cancel_hover(&p);
    g_assert_cmpint(p.scene.display_mode, ==, ORBIT_DISPLAY_MODE_PINNED);
    g_assert_cmpuint(p.display_deadline_id, ==, 0);
    retarget_geometry(&p, (IslandMediaSnapshot){.has_player = TRUE, .playing = TRUE, .title = "Second"}, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_CLOCK);
    g_assert_cmpfloat(p.target.width, ==, 220);

    g_assert_true(scroll_volume(NULL, 0, -1, &p));
    g_assert_cmpuint(p.audio->writes, ==, 1);
    g_assert_cmpint(p.scene.display_mode, ==, ORBIT_DISPLAY_MODE_PINNED);
    g_assert_false(p.expanded);
    queue_notice(&p, EVENT_PLAYBACK, "Playing");
    g_assert_cmpuint(p.events.count, ==, 0);
    submit_notice(&p, EVENT_TIMER, "Finished", 1, -1);
    submit_notice(&p, EVENT_CRITICAL_BATTERY, "Low battery", 0, -1);
    g_assert_cmpint(p.notice_kind, ==, EVENT_CRITICAL_BATTERY);
    g_assert_cmpuint(p.events.count, ==, 1);
    dispatch_notice(&p, p.notice_until);
    g_assert_cmpint(p.notice_kind, ==, EVENT_TIMER);
    dispatch_notice(&p, p.notice_until);
    g_assert_false(notice_active(&p));
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_CLOCK);
    g_assert_cmpint(p.display.mode, ==, ORBIT_DISPLAY_MODE_PINNED);

    select_card(&p, DISPLAY_PIN);
    g_assert_cmpint(p.display.mode, ==, ORBIT_DISPLAY_MODE_AUTO);
    select_card(&p, ORBIT_DISPLAY_MEDIA);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_MEDIA);
    select_card(&p, DISPLAY_PIN);
    leave_home(&p);
    cancel_hover(&p);
    p.scene.demo_media = FALSE;
    retarget_geometry(&p, (IslandMediaSnapshot){0}, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_AUTO);
    retarget_geometry(&p, (IslandMediaSnapshot){.has_player = TRUE}, 0); /* Paused player returns. */
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_MEDIA);
    g_assert_cmpfloat(p.target.width, ==, 280);

    p.scene.demo_media = TRUE;
    p.timer.modes[0].active = TRUE;
    select_card(&p, ORBIT_DISPLAY_TIMER);
    leave_home(&p);
    cancel_hover(&p);
    g_assert_cmpfloat(p.target.width, ==, 210);
    g_assert_cmpfloat(p.target.height, ==, 38);
    p.timer.modes[0].active = FALSE;
    select_card(&p, ORBIT_DISPLAY_NOTIFICATIONS);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_NOTIFICATIONS);
    select_card(&p, DISPLAY_PIN);
    leave_home(&p);
    cancel_hover(&p);
    g_assert_cmpfloat(p.target.width, ==, 190);
    p.tools.view.state[3] = 1;
    retarget_geometry(&p, playing, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_AUTO);
    p.tools.view.state[3] = 0;
    retarget_geometry(&p, playing, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_NOTIFICATIONS);
    p.focus = ISLAND_FOCUS_GAME;
    g_assert_false(change_display(&p, ORBIT_DISPLAY_CLOCK));
    retarget_geometry(&p, playing, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_AUTO);
    p.focus = ISLAND_FOCUS_NORMAL;
    retarget_geometry(&p, playing, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_NOTIFICATIONS);

    p.tools.view.metrics = METRICS_ALL;
    p.tools.view.gpu_probe = TRUE;
    p.tools.view.values[METRIC_GPU] = 42;
    p.tools.view.gpu_sample_us = g_get_monotonic_time();
    p.scene.quick = &p.tools.view;
    g_assert_cmpuint(display_metric_mask(&p) & METRICS_GPU, ==, METRIC_BIT(METRIC_GPU));
    select_card(&p, ORBIT_DISPLAY_PERFORMANCE);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_PERFORMANCE);
    g_assert_nonnull(p.display_metrics);
    g_assert_cmpint(p.scene.display_gpu, ==, 42);
    /* This fixture is provided by the isolated Wayland wrapper. */
    const gint64 limit = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
    while (p.scene.display_ram < 0 && g_get_monotonic_time() < limit) {
        g_main_context_iteration(NULL, FALSE);
        update_display_metrics(&p);
        g_usleep(1000);
    }
    g_assert_cmpint(p.scene.display_ram, ==, 64);
    g_assert_cmpint(p.scene.display_temp, ==, 53);
    p.scene.display_cpu = 10;
    leave_home(&p);
    g_assert_cmpfloat(p.scene.width, ==, 400);
    g_assert_cmpfloat(p.scene.height, ==, 40);
    set_gauge_targets(&p, 100, 24);
    g_assert_true(p.scene.display_gauges_animated);
    g_assert_cmpfloat(p.scene.display_cpu_gauge, ==, 10);
    sample_gauges(&p, p.gauge_started + 120000);
    g_assert_cmpfloat(p.scene.display_cpu_gauge, ==, 55);
    g_assert_cmpfloat(p.scene.display_ram_gauge, ==, 44);
    sample_gauges(&p, p.gauge_started + 240000);
    g_assert_false(p.scene.display_gauges_animated);
    g_assert_cmpint(p.gauge_started, ==, 0);
    g_assert_cmpfloat(p.scene.display_cpu_gauge, ==, 100);
    IslandScene satellite = scene_now(&p);
    compact_scene(&p, &satellite);
    g_assert_cmpfloat(satellite.width, ==, 400);
    g_assert_cmpfloat(satellite.x + satellite.width / 2, ==, viewport_width(&satellite) / 2.);
    p.tools.view.gpu_sample_us -= 61 * G_USEC_PER_SEC;
    retarget_geometry(&p, (IslandMediaSnapshot){0}, 0);
    g_assert_cmpint(p.scene.display_gpu, ==, -1);
    p.motion = MOTION_OFF;
    set_gauge_targets(&p, 1, 71);
    g_assert_false(p.scene.display_gauges_animated);
    g_assert_cmpfloat(compact_geometry(&p, FALSE, 0).width, ==, 296);
    set_gauge_targets(&p, -1, 71);
    g_assert_cmpfloat(compact_geometry(&p, FALSE, 0).width, ==, 220);
    set_gauge_targets(&p, -1, -1);
    g_assert_cmpfloat(compact_geometry(&p, FALSE, 0).width, ==, 192);
    p.motion = MOTION_DYNAMIC;
    p.scene.compact_performance_style = ISLAND_PERFORMANCE_MINIMAL;
    set_gauge_targets(&p, 8, 24);
    const Geometry low = compact_geometry(&p, FALSE, 0);
    set_gauge_targets(&p, 100, 99);
    g_assert_false(p.scene.display_gauges_animated);
    g_assert_cmpint(p.gauge_started, ==, 0);
    g_assert_cmpfloat(compact_geometry(&p, FALSE, 0).width, ==, low.width);
    g_assert_cmpfloat(compact_geometry(&p, FALSE, 0).height, ==, low.height);
    fire_timer(&p.hover_id);
    g_assert_true(p.expanded);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    select_card(&p, ORBIT_DISPLAY_AUTO);
    g_assert_null(p.display_metrics);
    g_assert_cmpuint(p.display_deadline_id, ==, 0);

    p.expanded = TRUE;
    p.scene.page = PAGE_SHELF;
    p.panel.drop_active = TRUE;
    g_assert_false(change_display(&p, ORBIT_DISPLAY_CLOCK));
    g_assert_true(p.panel.drop_active);
    g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);
    g_assert_cmpint(p.display.mode, ==, ORBIT_DISPLAY_MODE_AUTO);
    clear_preview(&p);
}

static void test_performance_metrics(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.scene.demo_media = TRUE;
    IslandQuick *q = &p.tools.view;
    q->metrics = METRIC_BIT(METRIC_RAM) | METRIC_BIT(METRIC_GPU);
    q->gpu_probe = TRUE;
    q->values[METRIC_GPU] = 43;
    q->gpu_sample_us = g_get_monotonic_time();
    p.scene.quick = q;
    orbit_display_restore_pin(&p.display, ORBIT_DISPLAY_PERFORMANCE);

    char *args[] = {"orbit", "--motion=off", "--demo-media", "--compact-performance-metrics=gpu", NULL};
    PolicyReload fixture = {.args = args};
    p.reload = reload_policy;
    p.reload_data = &fixture;
    gboolean expanded;
    OrbitApplyResult applied;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &applied, NULL, &p));
    g_assert_cmpint(applied, ==, ORBIT_APPLY_CONFIRMED);
    retarget_geometry(&p, (IslandMediaSnapshot){0}, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_PERFORMANCE);
    g_assert_cmpint(p.scene.display_gpu, ==, 43);
    g_assert_null(p.display_metrics);
    g_assert_null(p.tools.controls);
    g_assert_cmpuint(display_metric_mask(&p), ==, METRIC_BIT(METRIC_GPU));
    g_assert_cmpint(cached_display_gpu(q, display_metric_mask(&p),
        q->gpu_sample_us + 60 * G_USEC_PER_SEC - 1), ==, 43);
    g_assert_cmpint(cached_display_gpu(q, display_metric_mask(&p),
        q->gpu_sample_us + 60 * G_USEC_PER_SEC), ==, -1);
    p.expanded = TRUE;
    p.scene.page = PAGE_SHELF; /* Another output can still show the compact card. */
    q->gpu_sample_us -= 61 * G_USEC_PER_SEC;
    retarget_geometry(&p, (IslandMediaSnapshot){0}, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_PERFORMANCE);
    g_assert_cmpint(island_view_performance_count(&p.scene), ==, 0);
    IslandScene passive = p.scene;
    compact_scene(&p, &passive);
    g_assert_cmpint(passive.display_gpu, ==, -1);
    g_assert_null(p.display_metrics);
    p.expanded = FALSE;
    p.scene.page = PAGE_HOME;

    args[3] = "--compact-performance-metrics=gpu,gpu";
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &applied, NULL, &p));
    g_assert_cmpuint(island_view_performance_order(&p.scene)->count, ==, 1);

    args[3] = "--compact-performance-metrics=";
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &applied, NULL, &p));
    retarget_geometry(&p, (IslandMediaSnapshot){0}, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_AUTO);
    g_assert_cmpint(p.display.mode, ==, ORBIT_DISPLAY_MODE_PINNED);
    g_assert_cmpint(p.display.selected, ==, ORBIT_DISPLAY_PERFORMANCE);
    g_assert_null(p.display_metrics);

    /* A selected source disabled by Quick Tools must not create a sampler. */
    args[3] = "--compact-performance-metrics=cpu,gpu";
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &applied, NULL, &p));
    q->gpu_probe = FALSE;
    retarget_geometry(&p, (IslandMediaSnapshot){0}, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_AUTO);
    g_assert_null(p.display_metrics);
    q->gpu_probe = TRUE;
    q->gpu_sample_us = g_get_monotonic_time();
    q->values[METRIC_GPU] = 54;
    retarget_geometry(&p, (IslandMediaSnapshot){0}, 0);
    g_assert_cmpint(p.scene.display_kind, ==, ORBIT_DISPLAY_PERFORMANCE);
    g_assert_cmpint(p.scene.display_mode, ==, ORBIT_DISPLAY_MODE_PINNED);
    g_assert_cmpint(p.scene.display_gpu, ==, 54);
    g_assert_cmpuint(display_metric_mask(&p), ==, METRIC_BIT(METRIC_GPU));
    g_assert_null(p.display_metrics);
    g_assert_null(p.tools.controls);
    clear_preview(&p);
}

static void test_compact_preferences(void)
{
    g_autoptr(GError) error = NULL;
    g_autofree char *root = g_dir_make_tmp("orbit-pin-pref-XXXXXX", &error);
    g_assert_no_error(error);
    g_autofree char *dir = g_build_filename(root, "orbit", NULL);
    g_autofree char *display = island_session_key("/tmp/compact-session-a", "wayland-0", &error);
    g_assert_no_error(error);
    g_autofree char *other = island_session_key("/tmp/compact-session-b", "wayland-0", &error);
    g_assert_no_error(error);
    g_assert_cmpstr(display, !=, other);
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.scene.demo_media = TRUE;
    p.pin_state_home = root;
    p.pin_session = display;
    p.compact_hold_seconds = ORBIT_DISPLAY_DEFAULT_HOLD_SECONDS;
    select_card(&p, ORBIT_DISPLAY_CLOCK);
    const gint64 deadline = p.display.deadline_us;
    const guint timeout = p.display_deadline_id;
    g_assert_cmpuint(timeout, !=, 0);
    g_assert_cmpint(p.display.mode, ==, ORBIT_DISPLAY_MODE_MANUAL);
    g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));

    char *args[] = {"orbit", "--motion=off", "--demo-media", "--compact-hold-seconds=5",
                    "--compact-remember-pin", "--compact-performance-style=minimal",
                    "--compact-performance-cpu-color=#000000", "--compact-performance-ram-color=FF1122",
                    "--compact-performance-cpu-temp-color=#123456", "--compact-performance-gpu-color=AA8822",
                    NULL};
    PolicyReload fixture = {.args = args};
    p.reload = reload_policy;
    p.reload_data = &fixture;
    gboolean expanded;
    OrbitApplyResult applied;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &applied, NULL, &p));
    g_assert_cmpint(applied, ==, ORBIT_APPLY_CONFIRMED);
    g_assert_cmpint(p.scene.compact_performance_style, ==, ISLAND_PERFORMANCE_MINIMAL);
    g_assert_cmphex(p.scene.performance_colors.cpu, ==, 0x01000000);
    g_assert_cmphex(p.scene.performance_colors.ram, ==, 0x01ff1122);
    g_assert_cmphex(p.scene.performance_colors.cpu_temp, ==, 0x01123456);
    g_assert_cmphex(p.scene.performance_colors.gpu, ==, 0x01aa8822);
    g_assert_cmpint(p.display.deadline_us, ==, deadline);
    g_assert_cmpuint(p.display_deadline_id, ==, timeout);
    g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
    args[6] = "--compact-performance-cpu-color=#ff1122";
    args[9] = "--compact-performance-gpu-color=bad";
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &applied, NULL, &p));
    g_assert_cmphex(p.scene.performance_colors.cpu, ==, 0x01000000);
    g_assert_cmphex(p.scene.performance_colors.gpu, ==, 0x01aa8822);
    const gint64 before = g_get_monotonic_time();
    select_card(&p, ORBIT_DISPLAY_MEDIA);
    g_assert_cmpint(p.display.deadline_us, >=, before + 5 * G_USEC_PER_SEC);
    g_assert_cmpint(p.display.deadline_us, <=, g_get_monotonic_time() + 5 * G_USEC_PER_SEC);
    select_card(&p, DISPLAY_PIN);
    g_assert_cmpint(orbit_pin_load(root, display), ==, ORBIT_DISPLAY_MEDIA);
    g_assert_cmpint(orbit_pin_load(root, other), ==, ORBIT_DISPLAY_AUTO);
    select_card(&p, ORBIT_DISPLAY_AUTO);
    g_assert_cmpint(orbit_pin_load(root, display), ==, ORBIT_DISPLAY_AUTO);
    select_card(&p, ORBIT_DISPLAY_MEDIA);
    select_card(&p, DISPLAY_PIN);
    g_assert_cmpint(orbit_pin_load(root, display), ==, ORBIT_DISPLAY_MEDIA);

    /* With a bad state path, neither disable nor the duration change applies. */
    g_autofree char *invalid = g_build_filename(root, "invalid", NULL);
    g_assert_true(g_file_set_contents(invalid, "", 0, NULL));
    p.pin_state_home = invalid;
    args[3] = "--compact-hold-seconds=120";
    args[4] = NULL;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &applied, NULL, &p));
    g_assert_cmpint(applied, ==, ORBIT_APPLY_PIN_STORE);
    g_assert_true(p.compact_remember_pin);
    g_assert_cmpint(p.compact_hold_seconds, ==, 5);
    g_assert_cmpint(p.scene.compact_performance_style, ==, ISLAND_PERFORMANCE_MINIMAL);
    g_assert_cmpint(orbit_pin_load(root, display), ==, ORBIT_DISPLAY_MEDIA);
    p.pin_state_home = root;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &applied, NULL, &p));
    g_assert_cmpint(applied, ==, ORBIT_APPLY_CONFIRMED);
    g_assert_false(p.compact_remember_pin);
    g_assert_cmpint(p.compact_hold_seconds, ==, 120);
    g_assert_cmpint(p.scene.compact_performance_style, ==, ISLAND_PERFORMANCE_GAUGES);
    g_assert_cmphex(p.scene.performance_colors.cpu, ==, 0);
    g_assert_cmphex(p.scene.performance_colors.ram, ==, 0);
    g_assert_cmphex(p.scene.performance_colors.cpu_temp, ==, 0);
    g_assert_cmphex(p.scene.performance_colors.gpu, ==, 0);
    g_assert_cmpint(p.display.mode, ==, ORBIT_DISPLAY_MODE_PINNED);
    g_assert_cmpint(orbit_pin_load(root, display), ==, ORBIT_DISPLAY_AUTO);
    select_card(&p, DISPLAY_PIN);
    g_assert_false(p.scene.pin_store_failed);

    /* Apply an offline opt-out on startup without touching the pin of a
     * different Wayland server whose socket has the same basename. */
    g_assert_true(orbit_pin_save(root, display, ORBIT_DISPLAY_MEDIA));
    g_assert_true(orbit_pin_save(root, other, ORBIT_DISPLAY_CLOCK));
    load_compact_pin(&p);
    g_assert_false(p.scene.pin_store_failed);
    g_assert_cmpint(compact_pin_kind(&p.display), ==, ORBIT_DISPLAY_AUTO);
    g_assert_cmpint(orbit_pin_load(root, display), ==, ORBIT_DISPLAY_AUTO);
    g_assert_cmpint(orbit_pin_load(root, other), ==, ORBIT_DISPLAY_CLOCK);
    g_assert_true(orbit_pin_save(root, other, ORBIT_DISPLAY_AUTO));
    clear_preview(&p);
    g_assert_cmpint(g_unlink(invalid), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}
#endif

static void test_dynamic_hover(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);

    const gint64 before_enter = g_get_monotonic_time();
    enter(&p);
    const gint64 after_enter = g_get_monotonic_time();
    g_assert_cmpfloat(p.target.width, ==, 198);
    g_assert_cmpfloat(p.target.height, ==, 38);
    g_assert_false(p.expanded);
    const guint hover = p.hover_id;
    g_assert_cmpuint(hover, !=, 0);
    GSource *source = find_timer(hover);
    g_assert_nonnull(source);
    const gint64 deadline = g_source_get_ready_time(source);
    g_assert_cmpint(deadline, >=, before_enter + 140000);
    /* GLib rounds timeout deadlines up to a millisecond boundary. */
    g_assert_cmpint(deadline, <, after_enter + 141000);

    pointer_leave(NULL, &p);
    g_assert_cmpuint(p.hover_id, ==, 0);
    g_assert_null(find_timer(hover));
    g_assert_false(p.expanded);
    g_assert_cmpfloat(p.target.width, ==, 192);
    g_assert_cmpfloat(p.target.height, ==, 36);

    enter(&p);
    sample_spring(&p, p.spring.sampled_at + 60000);
    const double width = p.scene.width, height = p.scene.height;
    g_assert_cmpfloat(width, >, 192);
    fire_timer(&p.hover_id);
    g_assert_true(p.expanded);
    g_assert_cmpfloat(p.scene.width, ==, width);
    g_assert_cmpfloat(p.scene.height, ==, height);
    sample_spring(&p, p.spring.sampled_at + 60000);
    g_assert_cmpfloat((p.scene.width - width) / (p.target.width - width), >,
                      (p.scene.height - height) / (p.target.height - height));
    clear_preview(&p);
}

static void test_hover_recovery(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    pointer_enter(NULL, p.scene.x - 1, 10, &p);
    g_assert_cmpuint(p.hover_id, ==, 0);
    pointer_move(NULL, p.scene.x + 80, 10, &p);
    g_assert_cmpuint(p.hover_id, !=, 0);
    show_notice(&p, "Caps Lock", -1);
    g_assert_cmpuint(p.hover_id, ==, 0);
    p.notice_until = 0;
    refresh_backends(&p);
    g_assert_cmpuint(p.hover_id, !=, 0);
    pointer_leave(NULL, &p);
    IslandMessage message = {.id = 1, .app = "Mail"};
    display_message(&p, &message, 1);
    enter(&p);
    g_assert_cmpuint(p.hover_id, ==, 0);
    display_message(&p, NULL, 0);
    refresh_backends(&p);
    g_assert_cmpuint(p.hover_id, !=, 0);
    fire_timer(&p.hover_id);
    g_assert_true(p.expanded);
    clear_preview(&p);
}

static void test_closing(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    enter(&p);
    fire_timer(&p.hover_id);
    g_assert_true(sample_spring(&p, p.spring.sampled_at + G_USEC_PER_SEC));

    pointer_leave(NULL, &p);
    const guint close = p.close_id;
    g_assert_cmpuint(close, !=, 0);
    enter(&p);
    g_assert_true(p.expanded);
    g_assert_cmpuint(p.close_id, ==, 0);
    g_assert_null(find_timer(close));

    pointer_leave(NULL, &p);
    fire_timer(&p.close_id);
    g_assert_false(p.expanded);
    g_assert_true(p.auto_closing);
    sample_spring(&p, p.spring.sampled_at + 45000);
    const double height = p.scene.height, velocity = p.spring.height.velocity;
    g_assert_cmpfloat(velocity, <, 0);
    enter(&p);
    g_assert_true(p.expanded);
    g_assert_cmpuint(p.hover_id, ==, 0);
    g_assert_cmpfloat(p.scene.height, ==, height);
    g_assert_cmpfloat(p.spring.height.velocity, ==, velocity);
    clear_preview(&p);
}

static void test_drag(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    enter(&p);
    fire_timer(&p.hover_id);
    const DragKind kinds[] = {DRAG_VOLUME, DRAG_SEEK};
    for (size_t i = 0; i < G_N_ELEMENTS(kinds); i++) {
        start_drag(&p, kinds[i], p.pointer_x, p.pointer_y);
        pointer_leave(NULL, &p);
        g_assert_true(p.expanded);
        g_assert_cmpuint(p.close_id, ==, 0);
        finish_drag(&p);
        g_assert_cmpuint(p.close_id, !=, 0);
        enter(&p);
        g_assert_cmpuint(p.close_id, ==, 0);
    }
    clear_preview(&p);
}

static void test_escape(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    enter(&p);
    fire_timer(&p.hover_id);

    g_assert_true(key_pressed(NULL, GDK_KEY_Escape, 0, 0, &p));
    g_assert_false(p.expanded);
    pointer_move(NULL, p.pointer_x, p.pointer_y, &p);
    g_assert_cmpuint(p.hover_id, ==, 0);
    g_assert_false(p.expanded);
    g_assert_cmpfloat(p.target.width, ==, 192);

    pointer_leave(NULL, &p);
    enter(&p);
    fire_timer(&p.hover_id);
    g_assert_true(p.expanded);
    clear_preview(&p);
}

static void test_other_modes(void)
{
    const Motion modes[] = {MOTION_QUICK, MOTION_SMOOTH, MOTION_OFF};
    for (size_t i = 0; i < G_N_ELEMENTS(modes); i++) {
        Preview p;
        init_preview(&p, modes[i]);
        enter(&p);
        g_assert_cmpuint(p.hover_id, ==, 0);
        g_assert_false(p.expanded);
        g_assert_cmpfloat(p.target.width, ==, 192);
        g_assert_cmpfloat(p.target.height, ==, 36);
        clear_preview(&p);
    }
}

static void test_compact_scroll(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    IslandAudio audio = {.snapshot = {.has_output = TRUE, .output_volume = 0.40}};
    p.audio = &audio;
    enter(&p);
    const guint hover = p.hover_id;
    g_assert_cmpuint(hover, !=, 0);

    const gint64 before_scroll = g_get_monotonic_time();
    g_assert_true(scroll_volume(NULL, 0, -1, &p));
    g_assert_cmpuint(audio.writes, ==, 1);
    g_assert_cmpfloat(audio.snapshot.output_volume, >, 0.40);
    g_assert_cmpuint(p.hover_id, ==, 0);
    g_assert_null(find_timer(hover));
    g_assert_false(p.expanded);
    g_assert_cmpint(p.feedback, ==, ISLAND_AUDIO_FEEDBACK_OUTPUT);
    g_assert_cmpint(p.feedback_until, >=, before_scroll + 1600000);
    clear_preview(&p);
}

static void test_hover_options(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.interaction.no_auto_open = TRUE;
    p.interaction.hover_growth = 12;
    enter(&p);
    g_assert_cmpuint(p.hover_id, ==, 0);
    g_assert_cmpfloat(p.target.width, ==, 204);
    g_assert_cmpfloat(p.target.height, ==, 40);
    pointer_leave(NULL, &p);
    g_assert_cmpfloat(p.target.width, ==, 192);
    p.interaction.no_hover_preview = TRUE;
    enter(&p);
    g_assert_cmpfloat(p.target.width, ==, 192);
    g_assert_cmpuint(p.hover_id, ==, 0);
    drag_begin(NULL, p.pointer_x, p.pointer_y, &p);
    g_assert_true(p.expanded);
    set_expanded(&p, FALSE);
    pointer_leave(NULL, &p);
    p.interaction.no_auto_open = FALSE;
    p.interaction.hover_delay_ms = 500;
    const gint64 start = g_get_monotonic_time();
    enter(&p);
    g_assert_cmpfloat(p.target.width, ==, 192);
    g_assert_cmpint(g_source_get_ready_time(find_timer(p.hover_id)), >=, start + 500000);
    fire_timer(&p.hover_id);
    g_assert_true(p.expanded);
    clear_preview(&p);
}

static void test_volume_options(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    IslandAudio audio = {.snapshot = {.has_output = TRUE, .output_volume = .45}};
    p.audio = &audio;
    p.interaction.no_scroll_volume = TRUE;
    enter(&p);
    scroll_begin(NULL, &p);
    g_assert_false(scroll_volume(NULL, 0, 1, &p));
    g_assert_cmpuint(p.hover_id, !=, 0);
    g_assert_cmpuint(audio.writes, ==, 0);
    p.interaction.no_scroll_volume = FALSE;
    p.interaction.volume_step = 2;
    p.interaction.volume_feedback_ms = 800;
    const gint64 start = g_get_monotonic_time();
    g_assert_true(scroll_volume(NULL, 0, -1, &p));
    g_assert_cmpfloat_with_epsilon(audio.snapshot.output_volume, .47, 1e-8);
    g_assert_cmpint(p.feedback_until, >=, start + 800000);
    g_assert_cmpint(p.feedback_until, <=, g_get_monotonic_time() + 800000);
    clear_preview(&p);
}

static void click_page_navigation(Preview *p, IslandPage requested)
{
    const double y = p->scene.y + (requested == PAGE_CALENDAR ? 100 : 22);
    for (double x = p->scene.x; x < p->scene.x + p->scene.width; ++x) {
        IslandPage page;
        if (island_view_nav_hit(&p->scene, x, y, &page) && page == requested) {
            drag_begin(NULL, x, y, p);
            g_assert_cmpint(p->scene.page, ==, requested);
            return;
        }
    }
    g_error("Missing navigation target for page %d", requested);
}

static void test_panel_navigation(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    enter(&p);
    fire_timer(&p.hover_id);
    sample_spring(&p, p.spring.sampled_at + G_USEC_PER_SEC);
    click_page_navigation(&p, PAGE_CALENDAR);
    g_assert_cmpfloat(p.target.height, ==, ISLAND_CALENDAR_HEIGHT);
    sample_spring(&p, p.spring.sampled_at + G_USEC_PER_SEC);
    /* This unmapped fixture drives geometry and page content separately. */
    g_assert_true(p.scene.page_transition);
    p.panel.year = 2024;
    p.panel.month = 2;
    const double next_month = p.scene.x + p.scene.width - 48;
    drag_begin(NULL, next_month, 64, &p);
    g_assert_cmpuint(p.panel.month, ==, 2);
    sample_page(&p, p.page_started + G_USEC_PER_SEC);
    drag_begin(NULL, next_month, 64, &p);
    g_assert_cmpuint(p.panel.month, ==, 3);
    g_assert_cmpuint(p.close_id, ==, 0);
    click_page_navigation(&p, PAGE_HOME);
    g_assert_cmpfloat(p.target.height, ==, 208);
    sample_spring(&p, p.spring.sampled_at + G_USEC_PER_SEC);
    sample_page(&p, p.page_started + G_USEC_PER_SEC);
    click_page_navigation(&p, PAGE_SHELF);
    g_assert_cmpfloat(p.target.height, ==, VIEW_HEIGHT);
    set_expanded(&p, FALSE);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    clear_preview(&p);
}

static void test_app_notifications(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    IslandMessage message = {.id = 12, .app = "Mail", .title = "Hello", .action = TRUE};
    enter(&p);
    display_message(&p, &message, 100);
    g_assert_cmpuint(p.hover_id, ==, 0);
    g_assert_cmpstr(p.scene.app_title, ==, "Hello");
    g_assert_true(p.scene.app_action);
    const Geometry banner = target_geometry(&p, (IslandMediaSnapshot){.has_player=TRUE,.playing=TRUE});
    g_assert_cmpfloat(banner.width, ==, 416);
    g_assert_cmpfloat(banner.height, ==, 86);
    apply_geometry(&p, banner);
    pointer_leave(NULL, &p);
    enter(&p);
    g_assert_cmpuint(p.hover_id, ==, 0);
    g_assert_false(scroll_volume(NULL, 0, 1, &p));
    message.title = NULL;
    display_message(&p, &message, 500);
    g_assert_null(p.scene.app_title);
    g_assert_cmpint(p.banner_until, ==, 100 + 4 * G_USEC_PER_SEC);
    p.banner_hold = TRUE;
    p.scene.notification_center = TRUE;
    p.scene.banner_close = TRUE;
    g_assert_false(hover_content_ready(&p));
    g_assert_false(banner_expired(&p, 100 + 5 * G_USEC_PER_SEC));
    pointer_leave(NULL, &p);
    g_assert_true(banner_expired(&p, 100 + 9 * G_USEC_PER_SEC));
    const double close_x = p.scene.x + p.scene.width - 38;
    g_assert_true(island_view_banner_close_hit(&p.scene, close_x, p.scene.y + 43));
    g_assert_false(island_view_banner_close_hit(&p.scene, p.scene.x + 90, p.scene.y + 43));
    dispatch_press(close_x, p.scene.y + 43, &p);
    g_assert_null(p.scene.app_name);
    p.banner_seconds = 12;
    display_message(&p, &message, 500);
    g_assert_cmpint(p.banner_until, ==, 500 + 12 * G_USEC_PER_SEC);
    message.revision = 2;
    display_message(&p, &message, 900);
    g_assert_cmpint(p.banner_until, ==, 900 + 12 * G_USEC_PER_SEC);
    drag_begin(NULL, p.scene.x + 90, 32, &p);
    g_assert_false(p.expanded);
    g_assert_null(p.scene.app_name);
    display_message(&p, &message, 600);
    show_notice(&p, "Caps Lock", -1);
    g_assert_null(p.scene.app_name);
    display_message(&p, &message, 700);
    g_assert_null(p.scene.app_name);
    set_expanded(&p, TRUE);
    display_message(&p, &message, 800);
    g_assert_null(p.scene.app_name);
    clear_preview(&p);
}

static void test_extended_osd(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    IslandMediaSnapshot m = {.has_player=TRUE, .playing=TRUE, .track_revision=1,
                             .has_volume=TRUE, .volume=.6, .title="Private"};
    media_notice(&p, m);
    g_assert_null(p.scene.system_notice);
    m.track_revision++;
    media_notice(&p, m);
    g_assert_null(p.scene.system_notice);
    g_assert_cmpuint(p.events.count, ==, 0);
    p.track_command = TRUE;
    p.playback_command_until = island_events_now() + G_USEC_PER_SEC;
    m.track_revision++;
    media_notice(&p, m);
    g_assert_cmpstr(p.scene.system_notice, ==, "Đã chuyển bài");
    p.track_command = FALSE;
    p.scene.system_notice = NULL;
    m.playing = FALSE;
    p.playback_command_until = island_events_now() + G_USEC_PER_SEC;
    media_notice(&p, m);
    g_assert_cmpstr(p.scene.system_notice, ==, "Đã tạm dừng");
    p.scene.system_notice = NULL;
    m.playing = TRUE;
    p.playback_command_until = island_events_now() + G_USEC_PER_SEC;
    media_notice(&p, m);
    g_assert_cmpstr(p.scene.system_notice, ==, "Đang phát");
    m.volume = .42;
    media_notice(&p, m);
    g_assert_cmpuint(p.events.count, ==, 1);
    p.notice_until = 0;
    dispatch_notice(&p, p.events.items[0].ready);
    g_assert_cmpstr(p.scene.system_notice, ==, "Trình phát · 42%");
    p.scene.system_notice = NULL;
    p.no_media_volume = p.no_media_alerts = TRUE;
    m.volume = .55;
    m.track_revision++;
    media_notice(&p, m);
    g_assert_null(p.scene.system_notice);
    g_autoptr(GVariant) props = g_variant_ref_sink(g_variant_new_parsed(
        "('org.freedesktop.UPower.PowerProfiles', {'ActiveProfile': <'balanced'>}, @as [])"));
    profile_changed(NULL, NULL, NULL, NULL, NULL, props, &p);
    g_assert_cmpstr(p.scene.system_notice, ==, "Nguồn · Cân bằng");
    p.scene.system_notice = NULL;
    IslandAudio audio = {.snapshot = {.has_input=TRUE, .has_input_volume=TRUE, .input_volume=.6}};
    p.audio = &audio;
    p.last_audio = audio.snapshot;
    audio.snapshot.input_volume = .72;
    refresh_backends(&p);
    g_assert_cmpint(p.feedback, ==, ISLAND_AUDIO_FEEDBACK_INPUT);
    p.feedback = ISLAND_AUDIO_FEEDBACK_NONE;
    p.no_mic_level = TRUE;
    audio.snapshot.input_volume = .5;
    refresh_backends(&p);
    g_assert_cmpint(p.feedback, ==, ISLAND_AUDIO_FEEDBACK_NONE);
    clear_preview(&p);
}

static void click_notice(Preview *p, int wanted)
{
    for (int y = 5; y < p->scene.height; y += 3)
        for (int x = 10; x < p->scene.width; x += 3) {
            const double px = p->scene.x + x, py = p->scene.y + y;
            if (island_view_notice_hit(&p->scene, px, py) == wanted) {
                cairo_rectangle_t b;
                g_assert_true(island_view_button_at(&p->scene, px, py, &b));
                drag_begin(NULL, (p->scene.x + b.x + b.width / 2) * zoom(p),
                           (p->scene.y + b.y + b.height / 2) * zoom(p), p);
                return;
            }
        }
    g_error("Missing notification control %d", wanted);
}

static double header_button_x(const IslandScene *s, gboolean quick)
{
    const double y = s->y + 22;
    double first = -1, last = -1;
    for (int x = 0; x < s->width; ++x) {
        const double px = s->x + x;
        if (quick ? island_view_quick_hit(s, px, y) : island_view_notice_hit(s, px, y) == 1) {
            if (first < 0)
                first = px;
            else
                g_assert_cmpfloat(px, ==, last + 1);
            last = px;
        }
    }
    g_assert_cmpfloat(last, >, first);
    return (first + last) / 2;
}

static void test_expanded_clock(void)
{
    for (int disabled = 0; disabled <= 1; ++disabled) {
        Preview p;
        init_preview(&p, MOTION_OFF);
        p.no_expanded_clock = disabled;
        p.scene.date_time = p.clock;
        p.scene.quick = &p.tools.view;
        p.scene.notification_center = TRUE;
        update_clock(&p);
        g_assert_true(g_regex_match_simple(" · [0-2][0-9]:[0-5][0-9]$", p.clock, 0, 0));
        set_expanded(&p, TRUE);
        apply_geometry(&p, p.target);
        g_assert_cmpfloat(header_button_x(&p.scene, TRUE), >, p.scene.x);
        g_assert_cmpfloat(header_button_x(&p.scene, FALSE), >, p.scene.x);
        show_page(&p, PAGE_SHELF);
        /* Force the next minute refresh without depending on wall-clock timing. */
        p.clock[0] = '\0';
        update_clock(&p);
        g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);
        g_assert_true(g_str_has_suffix(p.scene.date_time, p.clock_time));
        if (p.no_expanded_clock)
            g_assert_null(p.scene.expanded_clock);
        else {
            g_assert_nonnull(p.scene.expanded_clock);
            g_assert_cmpuint(strlen(p.scene.expanded_clock), ==, 5);
            g_assert_true(g_str_has_suffix(p.scene.date_time, p.scene.expanded_clock));
        }
        clear_preview(&p);
    }
}

static void test_quick_shortcut(void)
{
    for (int i = 0; i < 8; ++i) {
        Preview p;
        init_preview(&p, MOTION_OFF);
        p.scene.notification_center = !!(i & 1);
        p.scene.no_file_shelf = !!(i & 2);
        p.scene.time_tools = !!(i & 4);
        island_tools_init(&p.tools, p.area, TRUE);
        const IslandQuick *quick = island_tools_view(&p.tools);
        g_assert_nonnull(quick);
        p.scene.quick = quick;
        set_expanded(&p, TRUE);
        apply_geometry(&p, p.target);
        const double x = header_button_x(&p.scene, TRUE), y = p.scene.y + 22;
        pointer_move(NULL, x, y, &p);
        g_assert_cmpfloat(p.scene.hover_button.width, >, 0);
        g_assert_cmpint(island_view_notice_hit(&p.scene, x, y), ==, 0);
        g_assert_cmpint(island_view_time_hit(&p.scene, x, y), ==, -1);
        g_assert_false(island_view_shelf_hit(&p.scene, x, y));
        p.scene.quick = NULL;
        g_assert_false(island_view_quick_hit(&p.scene, x, y));
        p.scene.quick = quick;
        dispatch_press(x, y, &p);
        g_assert_cmpint(p.scene.page, ==, PAGE_QUICK);
        g_assert_false(island_view_quick_hit(&p.scene, x, y));
        apply_geometry(&p, p.target);
        click_page_navigation(&p, PAGE_HOME);
        clear_preview(&p);
    }
}

static void test_notification_center(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.scene.notification_center = TRUE;
    p.scene.time_tools = TRUE;
    p.scene.has_brightness = TRUE;
    p.scene.show_battery = TRUE;
    set_expanded(&p, TRUE);
    apply_geometry(&p, p.target);
    click_notice(&p, 1);
    g_assert_cmpint(p.scene.page, ==, PAGE_NOTIFICATIONS);
    apply_geometry(&p, p.target);
    g_assert_cmpfloat(p.scene.height, ==, VIEW_HEIGHT);
    g_assert_true(scroll_volume(NULL, 0, 1, &p));
    g_assert_cmpint(p.scene.notice_offset, ==, 0);
    drag_begin(NULL, p.scene.x + 120, 128, &p);
    g_assert_cmpint(p.scene.page, ==, PAGE_NOTIFICATIONS);
    click_page_navigation(&p, PAGE_HOME);
    set_expanded(&p, FALSE);
    clear_preview(&p);
}

static void test_notification_actions(void)
{
    const int scales[] = {85, 100, 120};
    for (guint scale = 0; scale < G_N_ELEMENTS(scales); ++scale) {
        TestNotice mock = {
            .message = {.id = 42, .revision = 27, .app = "Synthetic App",
                        .title = "Item B", .body = "Test notification"},
            .actions = 8,
            .labels = {"Choose A", "Review", "Pin", "Mark read", "Reply", "Later", "Flag", "Choose B"},
        };
        Preview p;
        init_preview(&p, MOTION_OFF);
        p.ui_scale = scales[scale];
        notice_fixture = &mock;
        p.notifications = (IslandNotifications *)&mock;
        p.scene.notification_center = TRUE;
        set_expanded(&p, TRUE);
        apply_geometry(&p, p.target);
        click_notice(&p, NOTICE_BELL);
        apply_geometry(&p, p.target);
        g_assert_cmpuint(p.notice_rows[0].action_count, ==, 8);

        /* Body does not pick the first button when there is no default action. */
        g_assert_true(key_pressed(NULL, GDK_KEY_Tab, 0, 0, &p));
        g_assert_cmpint(p.scene.notice_focus, ==, NOTICE_BODY);
        g_assert_true(key_pressed(NULL, GDK_KEY_Return, 0, 0, &p));
        g_assert_cmpuint(mock.clicks, ==, 1);
        g_assert_cmpint(mock.index, ==, -1);
        g_assert_true(p.expanded);
        g_assert_cmpint(p.scene.notice_mode, ==, ISLAND_NOTICE_DETAILS);
        g_assert_true(center_key(&p, GDK_KEY_Return, 0, TRUE)); /* Held Enter must not return to list. */
        g_assert_cmpint(p.scene.notice_mode, ==, ISLAND_NOTICE_DETAILS);
        g_assert_true(key_pressed(NULL, GDK_KEY_Escape, 0, 0, &p));
        g_assert_cmpint(p.scene.notice_focus, ==, NOTICE_BODY);

        mock.queue_on_click = TRUE;
        click_notice(&p, NOTICE_BODY);
        g_assert_cmpuint(mock.clicks, ==, 2);
        g_assert_cmpint(p.scene.notice_mode, ==, ISLAND_NOTICE_PENDING);
        g_assert_true(p.expanded);
        click_notice(&p, NOTICE_BACK);
        g_assert_false(island_view_notice_focusable(&p.scene, NOTICE_ACTION));
        click_notice(&p, NOTICE_BODY);
        g_assert_cmpuint(mock.clicks, ==, 2);
        mock.pending = FALSE;
        mock.focused = TRUE;
        sync_center(&p);
        g_assert_true(p.expanded);
        g_assert_cmpint(p.scene.notice_mode, ==, ISLAND_NOTICE_FOCUSED);
        click_notice(&p, NOTICE_BACK);

        mock.queue_on_click = FALSE;
        mock.focused = FALSE;
        click_notice(&p, NOTICE_MORE);
        g_assert_cmpint(p.scene.notice_mode, ==, ISLAND_NOTICE_MORE);
        click_notice(&p, NOTICE_ACTION + 7);
        g_assert_cmpuint(mock.clicks, ==, 3);
        g_assert_cmpint(mock.index, ==, 7);
        g_assert_true(p.expanded);
        g_assert_cmpint(p.scene.notice_mode, ==, ISLAND_NOTICE_UNAVAILABLE);
        click_notice(&p, NOTICE_BACK);

        click_notice(&p, NOTICE_MORE);
        g_assert_true(key_pressed(NULL, GDK_KEY_ISO_Left_Tab, 0, GDK_SHIFT_MASK, &p));
        g_assert_cmpint(p.scene.notice_focus, ==, NOTICE_ACTION + 7);
        ++mock.message.revision;
        sync_center(&p);
        g_assert_cmpint(p.scene.notice_mode, ==, ISLAND_NOTICE_LIST);
        g_assert_cmpint(p.scene.notice_focus, ==, 0);
        g_assert_false(key_pressed(NULL, GDK_KEY_space, 0, 0, &p));
        g_assert_cmpuint(mock.clicks, ==, 3);

        /* Release cannot activate the replacement now under a pressed button. */
        const double x = p.scene.x + p.scene.width - 286, y = p.scene.y + 104;
        g_assert_cmpint(island_view_notice_hit(&p.scene, x, y), ==, NOTICE_ACTION);
        p.notice_press = (NoticePress){.hit = NOTICE_ACTION, .x = x, .y = y,
                                      .id = mock.message.id, .revision = mock.message.revision};
        ++mock.message.revision;
        sync_center(&p);
        drag_end(NULL, 0, 0, &p);
        g_assert_cmpuint(mock.clicks, ==, 3);

        mock.dispatched = TRUE;
        click_notice(&p, NOTICE_MORE);
        g_assert_true(key_pressed(NULL, GDK_KEY_ISO_Left_Tab, 0, GDK_SHIFT_MASK, &p));
        g_assert_true(key_pressed(NULL, GDK_KEY_space, 0, 0, &p));
        g_assert_cmpuint(mock.clicks, ==, 4);
        g_assert_cmpuint(mock.id, ==, 42);
        g_assert_cmpuint(mock.revision, ==, mock.message.revision);
        g_assert_cmpint(mock.index, ==, 7);
        g_assert_false(p.expanded);
        p.notifications = NULL;
        notice_fixture = NULL;
        clear_preview(&p);
    }
}

static void test_notification_launch_result(void)
{
    TestNotice mock = {
        .message = {.id = 42, .revision = 27, .app = "Synthetic App", .title = "Item"},
        .launch_on_click = TRUE,
    };
    Preview p;
    init_preview(&p, MOTION_OFF);
    notice_fixture = &mock;
    p.notifications = (IslandNotifications *)&mock;
    p.scene.notification_center = TRUE;
    set_expanded(&p, TRUE);
    apply_geometry(&p, p.target);
    click_notice(&p, NOTICE_BELL);
    apply_geometry(&p, p.target);

    click_notice(&p, NOTICE_BODY);
    g_assert_cmpint(p.scene.notice_mode, ==, ISLAND_NOTICE_LAUNCH_REQUESTED);
    g_assert_true(p.expanded);
    click_notice(&p, NOTICE_BACK);

    mock.launch_on_click = FALSE;
    mock.queue_on_click = TRUE;
    for (int launched = 0; launched < 2; ++launched) {
        click_notice(&p, NOTICE_BODY);
        g_assert_cmpint(p.scene.notice_mode, ==, ISLAND_NOTICE_PENDING);
        mock.pending = FALSE;
        mock.launch_requested = launched;
        sync_center(&p);
        g_assert_cmpint(p.scene.notice_mode, ==, launched ? ISLAND_NOTICE_LAUNCH_REQUESTED :
                                                          ISLAND_NOTICE_UNCONFIRMED);
        g_assert_true(p.expanded);
        click_notice(&p, NOTICE_BACK);
    }

    p.notifications = NULL;
    notice_fixture = NULL;
    clear_preview(&p);
}

static void test_calendar_height(void)
{
    const Motion modes[] = {MOTION_OFF, MOTION_QUICK, MOTION_SMOOTH, MOTION_DYNAMIC};
    for (guint i = 0; i < G_N_ELEMENTS(modes); ++i) {
        Preview p;
        init_preview(&p, modes[i]);
        p.scene.no_calendar = TRUE;
        g_assert_cmpint(viewport_height(&p.scene), ==, p.scene.dynamic_motion ? 264 : 256);
        p.scene.no_calendar = FALSE;
        p.panel.year = 2021;
        p.panel.month = 8; /* August 31 is on the sixth row. */
        p.panel.lunar_dates = TRUE;
        set_expanded(&p, TRUE);
        show_page(&p, PAGE_CALENDAR);
        if (p.page_started)
            sample_page(&p, p.page_started + G_USEC_PER_SEC);
        if (p.scene.elastic_motion)
            sample_spring(&p, p.spring.sampled_at + 2 * G_USEC_PER_SEC);
        else
            apply_geometry(&p, p.target);
        g_assert_cmpfloat(p.scene.height, ==, ISLAND_CALENDAR_HEIGHT);
        g_assert_cmpfloat(p.scene.height, <=, viewport_height(&p.scene));
        p.window = GTK_WINDOW(gtk_window_new());
        gtk_window_set_default_size(p.window, viewport_width(&p.scene), viewport_height(&p.scene));
        gtk_widget_realize(GTK_WIDGET(p.window));
        update_input_region(&p);
        int center = p.scene.x + p.scene.width / 2;
        g_assert_true(cairo_region_contains_point(p.input_region, center, ISLAND_CALENDAR_HEIGHT - 1));
        g_assert_false(cairo_region_contains_point(p.input_region, center, ISLAND_CALENDAR_HEIGHT));
        for (int y = VIEW_HEIGHT; y < p.scene.height && !p.panel.selected_day; y += 3)
            for (int x = 12; x < p.scene.width; x += 3)
                if (calendar_day_at(&p, p.scene.x + x, y) == 31) {
                    drag_begin(NULL, p.scene.x + x, y, &p);
                    break;
                }
        g_assert_cmpuint(p.panel.selected_day, ==, 31);
        show_page(&p, PAGE_SHELF);
        g_assert_cmpfloat(p.target.height, ==, VIEW_HEIGHT);
        apply_geometry(&p, p.target);
        update_input_region(&p);
        g_assert_false(cairo_region_contains_point(p.input_region, center, VIEW_HEIGHT));
        set_expanded(&p, FALSE);
        g_assert_cmpfloat(p.target.height, ==, CLOCK_HEIGHT);
        cairo_region_destroy(p.input_region);
        gtk_window_destroy(p.window);
        clear_preview(&p);
    }
}

static void test_calendar_selection(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.panel.lunar_dates = TRUE;
    p.panel.month = 2;
    p.panel.year = 2024;
    set_expanded(&p, TRUE);
    show_page(&p, PAGE_CALENDAR);
    apply_geometry(&p, p.target);
    if (p.page_started)
        sample_page(&p, p.page_started + G_USEC_PER_SEC);
    double x = 0, y = 0;
    for (int row = 95; row < p.scene.height && !x; row += 2)
        for (int col = 10; col < p.scene.width; col += 2)
            if (calendar_day_at(&p, p.scene.x + col, row) == 29) {
                x = p.scene.x + col;
                y = row;
                break;
            }
    g_assert_cmpfloat(x, >, 0);
    pointer_move(NULL, x, y, &p);
    g_assert_cmpuint(p.panel.hover_day, ==, 29);
    drag_begin(NULL, x, y, &p);
    g_assert_cmpuint(p.panel.selected_day, ==, 29);
    pointer_move(NULL, x, 50, &p);
    g_assert_cmpuint(p.panel.hover_day, ==, 0);
    g_assert_cmpuint(p.panel.selected_day, ==, 29);
    double arrow = p.scene.x + p.scene.width - 48;
    drag_begin(NULL, arrow, 64, &p);
    g_assert_cmpuint(p.panel.month, ==, 3);
    g_assert_cmpuint(p.panel.selected_day, ==, 0);
    g_assert_cmpint(p.panel.slide_direction, ==, 1);
    sample_month(&p, p.month_started + 110000);
    g_assert_cmpfloat(p.panel.slide_progress, ==, .5);
    sample_month(&p, p.month_started + 220000);
    g_assert_cmpint(p.month_started, ==, 0);
    p.no_month_slide = TRUE;
    drag_begin(NULL, arrow, 64, &p);
    g_assert_cmpuint(p.panel.month, ==, 4);
    g_assert_cmpint(p.month_started, ==, 0);
    p.no_month_slide = FALSE;
    p.motion = MOTION_OFF;
    drag_begin(NULL, arrow - 32, 64, &p);
    g_assert_cmpuint(p.panel.month, ==, 3);
    g_assert_cmpint(p.month_started, ==, 0);
    drag_begin(NULL, arrow - 92, 64, &p);
    g_assert_cmpuint(p.panel.month, ==, 0);
    g_assert_cmpuint(p.panel.selected_day, ==, 0);
    set_expanded(&p, FALSE);
    clear_preview(&p);
}

static void test_calendar_events(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    g_autofree char *script = NULL;
    int fd = g_file_open_tmp("orbit-selected-XXXXXX", &script, NULL);
    g_assert_cmpint(fd, >=, 0);
    g_close(fd, NULL);
    g_assert_true(g_file_set_contents(script,
        "import sys, datetime\n"
        "print('READY')\n"
        "if len(sys.argv)>1:\n"
        "    d=datetime.datetime.fromisoformat(sys.argv[1]).replace(hour=9)\n"
        "    t=int(d.timestamp())\n"
        "    print(t,t+60,0,'SG9w' if d.day==8 else 'QmFk',sep='\\t')\n", -1, NULL));
    p.agenda = island_agenda_new(script, 0, calendar_events_changed, &p);
    p.scene.agenda_enabled = TRUE;
    set_expanded(&p, TRUE);
    show_page(&p, PAGE_CALENDAR);
    p.panel.year = 2027;
    p.panel.month = 3;
    p.panel.selected_day = 7;
    request_calendar_events(&p);
    p.panel.selected_day = 8;
    request_calendar_events(&p);
    gint64 until = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (!p.panel.events[0] && g_get_monotonic_time() < until) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_cmpstr(p.panel.events[0], ==, "09:00 · Hop");
    show_page(&p, PAGE_HOME);
    g_assert_null(p.panel.events[0]);
    g_assert_null(p.selected_agenda);
    g_remove(script);
    clear_preview(&p);
}

static void test_reload_media_calendar(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    char *filter[] = {"orbit", "--motion=off", "--calendar-events", "--no-holiday-vietnam", NULL};
    char *disable[] = {"orbit", "--motion=off", "--no-calendar", "--calendar-events",
        "--no-holiday-international", "--no-holiday-lunar", "--no-media-volume", "--no-artwork",
        "--no-player-switcher", "--no-tab-sources", "--no-raise-player", NULL};
    char *restore[] = {"orbit", "--motion=off", "--synced-lyrics", NULL};
    PolicyReload reload = {.args = filter};
    p.reload = reload_policy;
    p.reload_data = &reload;
    gboolean expanded;
    OrbitApplyResult result;
    g_autofree char *script = NULL;
    const int fd = g_file_open_tmp("orbit-hot-calendar-XXXXXX", &script, NULL);
    g_assert_cmpint(fd, >=, 0);
    g_close(fd, NULL);
    g_assert_true(g_file_set_contents(script,
        "import sys, datetime\n"
        "print('READY')\n"
        "if len(sys.argv)>1:\n"
        "    t=int(datetime.datetime.fromisoformat(sys.argv[1]).replace(hour=12).timestamp())\n"
        "    print(t,t+60,0,'SG90',sep='\\t')\n", -1, NULL));
    const guint all_holidays = ISLAND_HOLIDAY_VN | ISLAND_HOLIDAY_WORLD | ISLAND_HOLIDAY_LUNAR;
    p.panel.holiday_groups = all_holidays;
    p.agenda = island_agenda_new(script, all_holidays, calendar_events_changed, &p);
    p.personal_calendar_events = p.scene.agenda_enabled = TRUE;
    IslandAgenda *agenda = p.agenda;
    p.scene.time_tools = TRUE;
    island_timer_init(&p.timer, 5, 25, 5);
    const gint64 started = g_get_monotonic_time();
    island_timer_action(&p.timer, 0, 6, started);
    g_assert_true(p.timer.modes[0].running);
    set_expanded(&p, TRUE);
    show_page(&p, PAGE_CALENDAR);
    p.panel.year = 2027;
    p.panel.month = 3;
    p.panel.selected_day = 8;
    request_calendar_events(&p);
    IslandAgenda *selected = p.selected_agenda;
    g_assert_nonnull(selected);

    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_CONFIRMED);
    g_assert_true(p.agenda == agenda);
    g_assert_true(p.selected_agenda == selected);
    g_assert_cmpuint(p.panel.holiday_groups, ==, ISLAND_HOLIDAY_WORLD | ISLAND_HOLIDAY_LUNAR);
    const gint64 until = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (!p.panel.events[0] && g_get_monotonic_time() < until) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_cmpstr(p.panel.events[0], ==, "12:00 · Hot");
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_true(p.selected_agenda == selected);
    g_assert_cmpstr(p.panel.events[0], ==, "12:00 · Hot");

    p.panel.selected_day = 9;
    request_calendar_events(&p); /* Disable before this child delivers a result. */
    p.artwork = island_artwork_new(artwork_changed, &p);
    p.cover_uri = g_filename_to_uri(script, NULL, NULL);
    island_artwork_update(p.artwork, p.cover_uri);
    p.scene.cover_blur = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    p.scene.previous_cover = cairo_surface_reference(p.scene.cover_blur);
    p.cover_color = 0x345678;
    p.lyrics = island_lyrics_new();
    p.synced_lyrics = TRUE;
    p.lyrics_revision = 9;
    island_lyrics_update(p.lyrics, p.cover_uri);
    p.sources = island_sources_new(NULL, NULL, NULL, sources_changed, &p);
    p.resume_sources = TRUE;
    p.events.count = 2;
    p.events.items[0] = (IslandEvent){.kind = EVENT_BG_VOLUME};
    p.events.items[1] = (IslandEvent){.kind = EVENT_TIMER};
    p.scene.expanded_notice = "Volume";
    p.notice_kind = EVENT_VOLUME;

    reload.args = disable;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_true(expanded);
    g_assert_true(p.scene.no_calendar);
    g_assert_false(p.panel.lunar_dates);
    g_assert_cmpuint(p.panel.holiday_groups, ==, 0);
    g_assert_false(p.scene.agenda_enabled);
    g_assert_false(p.personal_calendar_events);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    g_assert_cmpuint(p.panel.selected_day, ==, 9);
    g_assert_null(p.panel.events[0]);
    g_assert_null(p.selected_agenda);
    g_assert_null(p.agenda);
    g_assert_true(p.no_media_volume);
    g_assert_null(p.scene.expanded_notice);
    g_assert_cmpuint(p.events.count, ==, 1);
    g_assert_cmpint(p.events.items[0].kind, ==, EVENT_TIMER);
    g_assert_true(p.no_artwork);
    g_assert_null(p.cover_uri);
    g_assert_null(p.scene.previous_cover);
    g_assert_null(p.scene.cover_blur);
    g_assert_cmpuint(p.cover_color, ==, 0);
    g_assert_false(p.synced_lyrics);
    g_assert_cmpuint(p.lyrics_revision, ==, 0);
    g_assert_true(p.no_player_switcher);
    g_assert_true(p.no_tab_sources);
    g_assert_true(p.no_raise_player);
    g_assert_false(p.resume_sources);

    reload.args = restore;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    while (g_main_context_iteration(NULL, FALSE))
        ;
    g_assert_false(p.scene.no_calendar);
    g_assert_true(p.panel.lunar_dates);
    g_assert_cmpuint(p.panel.holiday_groups, ==, all_holidays);
    g_assert_true(p.scene.agenda_enabled);
    g_assert_null(p.panel.events[0]);
    g_assert_null(p.selected_agenda);
    g_assert_true(scene_now(&p).agenda_holidays);
    g_assert_false(p.no_media_volume);
    g_assert_false(p.no_artwork);
    g_assert_true(p.synced_lyrics);
    g_assert_false(p.no_player_switcher);
    g_assert_false(p.no_tab_sources);
    g_assert_false(p.no_raise_player);
    g_assert_true(p.timer.modes[0].running);
    g_assert_cmpint(p.timer.modes[0].started_us, ==, started);
    island_sources_free(p.sources);
    island_artwork_free(p.artwork);
    island_lyrics_free(p.lyrics);
    g_assert_cmpint(g_remove(script), ==, 0);
    clear_preview(&p);
}

static GFile *opened_file;
static gboolean opened_folder;

void test_launch_file(GtkFileLauncher *launcher, GtkWindow *window, GCancellable *cancel,
                      GAsyncReadyCallback callback, gpointer data)
{
    (void)window;
    (void)cancel;
    (void)callback;
    (void)data;
    g_set_object(&opened_file, gtk_file_launcher_get_file(launcher));
    opened_folder = FALSE;
}

void test_launch_folder(GtkFileLauncher *launcher, GtkWindow *window, GCancellable *cancel,
                        GAsyncReadyCallback callback, gpointer data)
{
    test_launch_file(launcher, window, cancel, callback, data);
    opened_folder = TRUE;
}

static void shelf_action_at(Preview *p, IslandShelfAction action, guint expected)
{
    for (int row = 40; row < 256; row += 3)
        for (int col = 12; col < p->scene.width; col += 3) {
            const double x = p->scene.x + col, y = p->scene.y + row;
            guint index;
            if (island_panel_shelf_hit(&p->panel, panel_x(p, x), row, &index) != action ||
                (expected != G_MAXUINT && index != expected))
                continue;
            g_assert_null(file_prepare(NULL, x, y, p));
            drag_begin(NULL, x, y, p);
            return;
        }
    g_error("Missing shelf action %d at index %u", action, expected);
}

static void test_shelf_multiple(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.panel.capacity = 6;
    show_page(&p, PAGE_SHELF);
    apply_geometry(&p, p.target);
    GFile *items[7];
    for (guint i = 0; i < G_N_ELEMENTS(items); ++i) {
        g_autofree char *name = g_strdup_printf("test %u.txt", i);
        items[i] = g_file_new_build_filename(g_get_tmp_dir(), name, NULL);
    }
    GValue files = G_VALUE_INIT;
    g_value_init(&files, GDK_TYPE_FILE_LIST);
    g_value_take_boxed(&files, gdk_file_list_new_from_array(items, G_N_ELEMENTS(items)));
    g_assert_true(file_drop(NULL, &files, p.scene.x + 100, 100, &p));
    g_assert_false(file_drop(NULL, &files, p.scene.x + 100, 100, &p));
    g_value_unset(&files);
    g_assert_cmpuint(p.panel.count, ==, 6);
    g_assert_cmpuint(p.panel.offset, ==, 2);
    shelf_action_at(&p, SHELF_SELECT, 5);
    g_assert_true(scroll_volume(NULL, 0, -1, &p));
    g_assert_true(scroll_volume(NULL, 0, -1, &p));
    g_assert_cmpuint(p.panel.offset, ==, 0);
    shelf_action_at(&p, SHELF_SELECT, 0);
    g_autoptr(GdkContentProvider) provider = file_prepare(NULL, p.scene.x + 120, 100, &p);
    g_assert_nonnull(provider);
    g_value_init(&files, GDK_TYPE_FILE_LIST);
    g_assert_true(gdk_content_provider_get_value(provider, &files, NULL));
    GSList *out = gdk_file_list_get_files(g_value_get_boxed(&files));
    g_assert_cmpuint(g_slist_length(out), ==, 2);
    g_assert_true(g_file_equal(out->data, items[0]));
    g_assert_true(g_file_equal(out->next->data, items[5]));
    g_value_unset(&files);
    shelf_action_at(&p, SHELF_PIN, 1);
    g_assert_true(p.panel.pinned[0]);
    shelf_action_at(&p, SHELF_OPEN, 0);
    g_assert_false(opened_folder);
    g_assert_true(g_file_equal(opened_file, items[1]));
    shelf_action_at(&p, SHELF_FOLDER, 1);
    g_assert_true(opened_folder);
    g_assert_true(g_file_equal(opened_file, items[0]));
    g_clear_object(&opened_file);
    shelf_action_at(&p, SHELF_REMOVE, 1);
    g_assert_cmpuint(p.panel.count, ==, 5);
    shelf_action_at(&p, SHELF_CLEAR, G_MAXUINT);
    g_assert_cmpuint(p.panel.count, ==, 0);
    for (guint i = 0; i < G_N_ELEMENTS(items); ++i)
        g_object_unref(items[i]);
    clear_preview(&p);
}

static void test_shelf_previews(void)
{
    g_autofree char *dir = g_dir_make_tmp("orbit-preview-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *path = g_build_filename(dir, "sample.png", NULL);
    cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 12, 12);
    g_assert_cmpint(cairo_surface_write_to_png(image, path), ==, CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(image);
    g_autoptr(GFile) folder = g_file_new_for_path(dir);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    for (int disable = 0; disable < 2; ++disable) {
        Preview p;
        init_preview(&p, MOTION_OFF);
        p.no_shelf_thumbnails = disable;
        g_assert_true(island_panel_add(&p.panel, file));
        g_assert_true(island_panel_add(&p.panel, folder));
        show_page(&p, PAGE_SHELF);
        apply_geometry(&p, p.target);
        shelf_action_at(&p, SHELF_PIN, 1);
        const gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        while (p.shelf_job && g_get_monotonic_time() < deadline) {
            g_main_context_iteration(NULL, FALSE);
            g_usleep(1000);
        }
        g_assert_null(p.shelf_job);
        g_assert_cmpstr(p.panel.details[0], ==, "Thư mục");
        g_assert_null(p.panel.thumbnails[0]);
        g_assert_true(g_str_has_prefix(p.panel.details[1], "PNG · "));
        g_assert_cmpint(p.panel.thumbnails[1] == NULL, ==, disable);
        shelf_action_at(&p, SHELF_CLEAR, G_MAXUINT);
        g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
        clear_preview(&p);
    }
    g_remove(path);
    g_rmdir(dir);
}

static void test_shelf_restart(void)
{
    g_autofree char *dir = g_dir_make_tmp("orbit-restart-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *path = g_build_filename(dir, "shelf", NULL);
    g_autofree char *original = g_build_filename(dir, "original", NULL);
    g_assert_true(g_file_set_contents(original, "unchanged", -1, NULL));
    g_autoptr(GFile) file = g_file_new_for_path(original);
    for (int pass = 0; pass < 5; ++pass) {
        Preview p;
        init_preview(&p, MOTION_OFF);
        p.panel.capacity = 4;
        const gboolean persist = pass == 1 || pass == 2 || pass == 4;
        shelf_restore(&p, path, persist);
        g_assert_cmpuint(p.panel.count, ==, persist && pass > 1 ? 1 : 0);
        show_page(&p, PAGE_SHELF);
        apply_geometry(&p, p.target);
        if (pass < 2) {
            GValue files = G_VALUE_INIT;
            g_value_init(&files, GDK_TYPE_FILE_LIST);
            g_value_take_boxed(&files, gdk_file_list_new_from_array(&file, 1));
            g_assert_true(file_drop(NULL, &files, p.scene.x + 100, 100, &p));
            g_value_unset(&files);
            shelf_action_at(&p, SHELF_SELECT, 0);
            shelf_action_at(&p, SHELF_PIN, 0);
        } else if (persist) {
            g_assert_true(g_file_equal(p.panel.files[0], file));
            g_assert_true(p.panel.pinned[0]);
            g_assert_false(p.panel.selected[0]);
        }
        clear_preview(&p);
        g_assert_cmpint(g_file_test(path, G_FILE_TEST_EXISTS), ==, pass > 0);
    }
    g_autofree char *contents = NULL;
    g_assert_true(g_file_get_contents(original, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, "unchanged");
    g_remove(path);
    g_remove(original);
    g_rmdir(dir);
}

static void test_shelf_import(void)
{
    g_autoptr(GListStore) selection = g_list_store_new(G_TYPE_FILE);
    g_autoptr(GFile) first = g_file_new_for_path("/tmp/first.txt");
    g_autoptr(GFile) second = g_file_new_for_path("/tmp/second.txt");
    g_autoptr(GFile) third = g_file_new_for_path("/tmp/third.txt");
    g_autoptr(GFile) remote = g_file_new_for_uri("https://example.org/test");
    g_list_store_append(selection, remote);
    g_list_store_append(selection, first);
    g_list_store_append(selection, first);
    g_list_store_append(selection, second);
    g_list_store_append(selection, third);
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.panel.capacity = 2;
    /* Never consult the user's clipboard in regression tests. */
    g_assert_false(key_pressed(NULL, GDK_KEY_v, 0, GDK_CONTROL_MASK, &p));
    set_expanded(&p, TRUE);
    g_assert_false(key_pressed(NULL, GDK_KEY_v, 0, GDK_CONTROL_MASK, &p));
    show_page(&p, PAGE_SHELF);
    p.panel.no_shelf_add = p.panel.no_shelf_paste = TRUE;
    g_assert_false(shelf_import(&p, FALSE));
    g_assert_false(key_pressed(NULL, GDK_KEY_v, 0, GDK_CONTROL_MASK, &p));
    p.panel.no_shelf_add = p.panel.no_shelf_paste = FALSE;
    g_assert_false(key_pressed(NULL, GDK_KEY_v, 0, 0, &p));
    p.panel.drop_active = TRUE;
    g_assert_false(shelf_import(&p, TRUE));
    p.panel.drop_active = FALSE;
    set_expanded(&p, FALSE);
    g_assert_true(shelf_insert(&p, NULL, G_LIST_MODEL(selection)));
    g_assert_true(p.expanded);
    g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);
    g_assert_cmpuint(p.panel.count, ==, 2);
    g_assert_true(g_file_equal(p.panel.files[0], first));
    g_assert_true(g_file_equal(p.panel.files[1], second));
    g_assert_false(shelf_import(&p, FALSE));
    g_assert_false(shelf_import(&p, TRUE));
    clear_preview(&p);
}

static void test_shelf_text(void)
{
    g_autofree char *dir = g_dir_make_tmp("orbit-dnd-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *path = g_build_filename(dir, "ảnh thử #1.txt", NULL);
    g_assert_true(g_file_set_contents(path, "fixture", -1, NULL));
    g_autofree char *uri = g_filename_to_uri(path, NULL, NULL);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    for (int gnome = 0; gnome < 2; ++gnome) {
        g_autofree char *payload = g_strdup_printf("%s%s\r\n%s\n", gnome ? "copy\n" : "",
                                                   gnome ? uri : path, uri);
        GdkFileList *list = shelf_text_files(payload, strlen(payload), gnome);
        g_assert_nonnull(list);
        GSList *items = gdk_file_list_get_files(list);
        g_assert_cmpuint(g_slist_length(items), ==, 2);
        g_assert_true(g_file_equal(items->data, file));
        g_assert_true(g_file_equal(items->next->data, file));
        g_boxed_free(GDK_TYPE_FILE_LIST, list);
    }
    const char *reject[] = {"", "relative.txt", "https://example.org/a", "file://remote/etc",
                            "plain text", "file:///tmp?query", "not a path\n/tmp", "\xff"};
    for (guint i = 0; i < G_N_ELEMENTS(reject); ++i) {
        g_autofree char *text = g_strdup(reject[i]);
        g_assert_null(shelf_text_files(text, strlen(text), FALSE));
    }
    g_autofree char *cut = g_strconcat("cut\n", uri, NULL);
    g_assert_null(shelf_text_files(cut, strlen(cut), TRUE));
    char embedded[] = "/tmp\0/etc";
    g_assert_null(shelf_text_files(embedded, sizeof embedded - 1, FALSE));
    g_autofree char *large = g_strnfill(SHELF_TEXT_LIMIT + 1, 'a');
    g_assert_null(shelf_text_files(large, strlen(large), FALSE));
    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_null(shelf_text_files(path, strlen(path), FALSE));
    g_rmdir(dir);
}

static void test_shelf_edge(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    const double x = p.scene.x + p.scene.width / 2 + 112;
    g_assert_false(island_view_contains(&p.scene, x, 24));
    g_assert_cmpint(file_enter(NULL, x, 24, &p), ==, 0);
    p.shelf_edge = TRUE;
    p.scene.no_file_shelf = TRUE;
    g_assert_cmpint(file_enter(NULL, x, 24, &p), ==, 0);
    p.scene.no_file_shelf = FALSE;
    g_assert_cmpint(file_enter(NULL, x, 37, &p), ==, 0);
    g_assert_cmpint(file_enter(NULL, x + 9, 24, &p), ==, 0);
    enter(&p);
    g_assert_cmpint(file_enter(NULL, x, 24, &p), ==, GDK_ACTION_COPY);
    g_assert_true(p.panel.drop_active);
    g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);
    g_assert_cmpuint(p.hover_id, ==, 0);
    g_assert_cmpint(file_enter(NULL, x, 25, &p), ==, GDK_ACTION_COPY);
    g_assert_cmpuint(p.close_id, ==, 0);
    file_leave(NULL, &p);
    g_assert_false(p.panel.drop_active);
    fire_timer(&p.close_id);
    g_assert_false(p.expanded);
    g_assert_cmpuint(p.panel.count, ==, 0);
    clear_preview(&p);
}

static void test_file_transfer(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    const double center = p.scene.x + p.scene.width / 2;
    g_assert_cmpint(file_enter(NULL, center, 12, &p), ==, GDK_ACTION_COPY);
    g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);
    g_assert_true(p.expanded);
    check_pointer(&p);
    g_assert_cmpuint(p.close_id, ==, 0);
    g_autoptr(GFile) file = g_file_new_for_path("/tmp/orbit-test/file transfer.txt");
    GValue value = G_VALUE_INIT;
    g_value_init(&value, GDK_TYPE_FILE_LIST);
    g_value_take_boxed(&value, gdk_file_list_new_from_array(&file, 1));
    g_assert_true(file_drop(NULL, &value, center, 12, &p));
    g_assert_false(p.panel.drop_active);
    g_value_unset(&value);
    sample_spring(&p, p.spring.sampled_at + G_USEC_PER_SEC);
    enter(&p);
    file_leave(NULL, &p);
    g_autoptr(GdkContentProvider) provider = file_prepare(NULL, p.scene.x + 180, 100, &p);
    g_assert_nonnull(provider);
    g_value_init(&value, GDK_TYPE_FILE_LIST);
    g_assert_true(gdk_content_provider_get_value(provider, &value, NULL));
    GSList *files = gdk_file_list_get_files(g_value_get_boxed(&value));
    g_assert_true(g_file_equal(files->data, file));
    g_value_unset(&value);
    export_begin(NULL, NULL, &p);
    pointer_leave(NULL, &p);
    g_assert_cmpuint(p.close_id, ==, 0);
    export_end(NULL, NULL, TRUE, &p);
    g_assert_cmpuint(p.panel.count, ==, 1);
    g_assert_cmpuint(p.close_id, !=, 0);
    clear_preview(&p);
}

static void test_orbit_pages(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.scene.shadow = TRUE;
    p.target = target_geometry(&p, (IslandMediaSnapshot){0});
    apply_geometry(&p, p.target);
    g_assert_cmpfloat(p.scene.width, ==, 192);
    g_assert_cmpfloat(p.scene.x + p.scene.width / 2, ==, viewport_width(&p.scene) / 2 + SHADOW_PAD);
    enter(&p);
    fire_timer(&p.hover_id);
    sample_spring(&p, p.spring.sampled_at + G_USEC_PER_SEC);
    g_assert_cmpfloat(p.scene.width, ==, 680);
    g_assert_cmpfloat(p.scene.height, ==, 208);
    p.scene.no_calendar = TRUE;
    g_assert_cmpfloat(target_geometry(&p, (IslandMediaSnapshot){0}).width, ==, 440);
    p.scene.no_calendar = FALSE;
    click_page_navigation(&p, PAGE_CALENDAR);
    g_assert_cmpfloat(p.scene.page_progress, ==, 0);
    sample_page(&p, p.page_started + 90000);
    g_assert_cmpfloat(p.scene.page_progress, ==, .5);
    sample_spring(&p, p.spring.sampled_at + G_USEC_PER_SEC);
    sample_page(&p, p.page_started + 180000);
    g_assert_cmpfloat(p.scene.height, ==, ISLAND_CALENDAR_HEIGHT);
    g_assert_cmpint(p.page_started, ==, 0);
    p.panel.month = 2;
    p.panel.year = 2024;
    g_autoptr(GFile) file = g_file_new_for_path("/tmp/orbit-test/page test.txt");
    g_assert_true(island_panel_add(&p.panel, file));
    click_page_navigation(&p, PAGE_SHELF);
    g_assert_cmpfloat(p.target.height, ==, VIEW_HEIGHT);
    g_assert_cmpint(p.scene.previous_page, ==, PAGE_CALENDAR);
    sample_page(&p, p.page_started + 180000);
    g_autoptr(GdkContentProvider) provider = file_prepare(NULL, p.scene.x + 180, 100, &p);
    g_assert_nonnull(provider);
    p.motion = MOTION_OFF;
    click_page_navigation(&p, PAGE_HOME);
    g_assert_cmpfloat(p.scene.page_progress, ==, 1);
    g_assert_cmpint(p.page_started, ==, 0);
    g_assert_cmpuint(p.panel.count, ==, 1);
    g_assert_cmpuint(p.panel.month, ==, 2);
    g_assert_null(file_prepare(NULL, p.scene.x + 180, 100, &p));
    clear_preview(&p);
}

static void test_media_gaps(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.no_media_alerts = p.no_media_volume = TRUE;
    char title[] = "First";
    IslandMediaSnapshot m = {.has_player = TRUE, .playing = TRUE, .title = title,
        .artist = "Artist", .player_id = ":1.5", .track_revision = 5,
        .can_toggle = TRUE, .can_seek = TRUE};
    const gint64 start = island_events_now();
    media_notice_at(&p, m, start);
    compact_media_changed(&p, &m);
    const Geometry playing = target_geometry(&p, m);
    title[0] = 'X';
    /* A draw may land between the MPRIS disconnect and the next refresh. */
    g_assert_true(media_snapshot(&p).playing);
    refresh_backends(&p);
    g_assert_true(p.playback.holding);
    g_assert_true(p.music_target);
    IslandMediaSnapshot held = media_snapshot(&p);
    g_assert_cmpstr(held.title, ==, "First");
    g_assert_cmpstr(held.artist, ==, "Artist");
    g_assert_false(held.can_toggle || held.can_seek);
    g_assert_cmpfloat(target_geometry(&p, held).width, ==, playing.width);
    p.fade_until = start + SPECTRUM_FADE_US;
    p.fading_bands[0] = .8f;
    g_assert_cmpfloat_with_epsilon(display_audio(&p, start + SPECTRUM_FADE_US / 2).spectrum[0],
                                   .4f, .001f);
    g_assert_false(display_audio(&p, p.fade_until).spectrum_available);
    p.fade_until = 0;
    p.no_media_alerts = FALSE;
    m.player_id = ":1.6";
    m.track_revision++;
    media_notice_at(&p, m, start + 1500000);
    g_assert_false(p.playback.holding);
    g_assert_cmpstr(display_media(&p, m).title, ==, "Xirst");
    g_assert_cmpuint(p.events.count, ==, 0);
    g_assert_false(notice_active(&p));
    media_notice_at(&p, (IslandMediaSnapshot){0}, start + 2000000);
    media_notice_at(&p, (IslandMediaSnapshot){0}, start + 4000000);
    g_assert_false(media_snapshot(&p).has_player);
    g_assert_cmpstr(p.scene.system_notice, ==, "Đã dừng phát");
    clear_preview(&p);
}

static void test_media_invalidation(void)
{
    Preview p = {0};
    char title[] = "A";
    IslandMediaSnapshot m = {.playing = TRUE, .has_player = TRUE, .title = title};
    g_assert_true(compact_media_changed(&p, &m));
    for (int i = 0; i < 120; i++) {
        m.position_us += 100000;
        g_assert_false(compact_media_changed(&p, &m));
    }
    title[0] = 'B';
    g_assert_true(compact_media_changed(&p, &m));
    m.artist = "Artist";
    g_assert_true(compact_media_changed(&p, &m));
    m.can_toggle = TRUE;
    g_assert_true(compact_media_changed(&p, &m));
    m.playing = FALSE;
    g_assert_true(compact_media_changed(&p, &m));
    g_assert_null(p.compact_title);
    g_assert_null(p.compact_artist);
    IslandAudioSnapshot audio = {0};
    g_assert_false(bands_changed(&p, &audio));
    audio.spectrum[5] = .4f;
    g_assert_true(bands_changed(&p, &audio));
    memcpy(p.drawn_bands, audio.spectrum, sizeof p.drawn_bands);
    g_assert_false(bands_changed(&p, &audio));
    audio.spectrum[5] = 0;
    g_assert_true(bands_changed(&p, &audio));
}

static cairo_surface_t *render_bounds(const IslandScene *s, double factor, gboolean bounded)
{
    const int w = 900, h = 750;
    graphene_rect_t rect = bounded ? paint_bounds(s, factor, w, h) : GRAPHENE_RECT_INIT(0, 0, w, h);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    cairo_t *cr = gtk_snapshot_append_cairo(snapshot, &rect);
    cairo_scale(cr, factor, factor);
    island_view_draw(cr, s);
    cairo_destroy(cr);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cr = cairo_create(surface);
    gsk_render_node_draw(node, cr);
    cairo_destroy(cr);
    gsk_render_node_unref(node);
    cairo_surface_flush(surface);
    return surface;
}

static void test_paint_bounds(void)
{
    for (int flags = 0; flags < 8; flags++) {
        Preview p;
        init_preview(&p, MOTION_DYNAMIC);
        p.scene.shadow = !!(flags & 1);
        p.expanded = !!(flags & 2);
        const double factor = flags & 4 ? 1.25 * 1.13 : 1.;
        apply_geometry(&p, target_geometry(&p, (IslandMediaSnapshot){0}));
        graphene_rect_t rect = paint_bounds(&p.scene, factor, 900, 750);
        if (!p.expanded)
            g_assert_cmpfloat(rect.size.height, <, 80);
        cairo_surface_t *full = render_bounds(&p.scene, factor, FALSE);
        cairo_surface_t *crop = render_bounds(&p.scene, factor, TRUE);
        const int bytes = cairo_image_surface_get_stride(full) * cairo_image_surface_get_height(full);
        g_assert_cmpmem(cairo_image_surface_get_data(full), bytes, cairo_image_surface_get_data(crop), bytes);
        cairo_surface_destroy(full);
        cairo_surface_destroy(crop);
        clear_preview(&p);
    }
}

static void test_ui_scale(void)
{
    const int scales[] = {85, 100, 113, 120};
    for (guint i = 0; i < G_N_ELEMENTS(scales); ++i) {
        Preview p;
        init_preview(&p, MOTION_OFF);
        p.ui_scale = scales[i];
        const double z = scales[i] / 100.;
        p.scene.shadow = TRUE;
        p.shelf_edge = TRUE;
        apply_geometry(&p, target_geometry(&p, (IslandMediaSnapshot){0}));
        const cairo_rectangle_int_t edge = shelf_edge_rect(&p);
        g_assert_cmpint(edge.width, ==, 240);
        g_assert_cmpint(edge.height, ==, 36);
        g_assert_true(shelf_accepts_point(&p, edge.x, 35));
        g_assert_false(shelf_accepts_point(&p, edge.x, 36));
        p.shelf_edge = FALSE;
        IslandAudio audio = {.snapshot = {.has_output = TRUE, .output_volume = .4}};
        p.audio = &audio;
        p.scene.auto_sliders = TRUE;
        p.scene.has_brightness = TRUE;
        set_expanded(&p, TRUE);
        apply_geometry(&p, p.target);
        IslandScene s = scene_now(&p);
        cairo_region_t *region = canvas_region(&p);
        for (int y = 0; y <= ceil(s.height * z); y++)
            for (int x = 0; x <= ceil((s.x + s.width) * z); x += 3) {
                gboolean inside = island_view_contains(&s, (x + .5) / z, (y + .5) / z);
                g_assert_cmpint(cairo_region_contains_point(region, x, y), ==, inside);
                g_assert_cmpint(shelf_accepts_point(&p, x + .5, y + .5), ==, inside);
            }
        cairo_region_destroy(region);
        double x, y;
        g_assert_true(island_view_slider_icon(&s, 1, &x, &y));
        pointer_enter(NULL, (s.x + x) * z, (s.y + y) * z, &p);
        g_assert_cmpint(p.slider_target, ==, 1);
        s = scene_now(&p);
        double mid = 0;
        for (int col = 0; col < s.width; col++) {
            double f = NAN;
            if (island_view_hit(&s, s.x + col, s.y + y, &f) == ISLAND_HIT_VOLUME &&
                fabs(f - .5) < .03) {
                mid = s.x + col;
                break;
            }
        }
        g_assert_cmpfloat(mid, >, 0);
        drag_begin(NULL, mid * z, (s.y + y) * z, &p);
        g_assert_cmpint(p.drag_kind, ==, DRAG_VOLUME);
        drag_update(NULL, 5 * z, 0, &p);
        g_assert_cmpfloat_with_epsilon(p.pointer_x, mid + 5, .001);
        drag_end(NULL, 8 * z, 0, &p);
        g_assert_cmpfloat_with_epsilon(p.pointer_x, mid + 8, .001);
        clear_preview(&p);
    }
}

static void test_auto_sliders(void)
{
    const Motion modes[] = {MOTION_DYNAMIC, MOTION_OFF};
    for (int no_calendar = 0; no_calendar <= 1; ++no_calendar) {
        for (guint i = 0; i < G_N_ELEMENTS(modes); ++i) {
            Preview p;
            init_preview(&p, modes[i]);
            IslandAudio audio = {.snapshot = {.has_output = TRUE, .has_input = TRUE, .output_volume = .4}};
            p.audio = &audio;
            p.scene.no_calendar = no_calendar;
            p.scene.notification_center = TRUE;
            p.scene.auto_sliders = TRUE;
            p.scene.has_brightness = TRUE;
            p.scene.screen_percent = 45;
            p.scene.show_battery = TRUE;
            p.scene.battery_percent = 81;
            set_expanded(&p, TRUE);
            apply_geometry(&p, p.target);
            for (int kind = 1; kind <= 2; ++kind) {
                IslandScene s = scene_now(&p);
                double x, y, sun_x;
                g_assert_true(island_view_slider_icon(&s, kind, &x, &y));
                g_assert_true(island_view_slider_icon(&s, 2, &sun_x, NULL));
                pointer_move(NULL, s.x + x, s.y + y, &p);
                g_assert_cmpint(p.slider_target, ==, kind);
                if (kind == 1) {
                    /* Move across Sun's old position before the first frame. */
                    const IslandScene opening = scene_now(&p);
                    g_assert_false(island_view_slider_icon(&opening, 2, NULL, NULL));
                    pointer_move(NULL, s.x + sun_x, s.y + y, &p);
                    g_assert_cmpint(p.slider_target, ==, 1);
                    if (p.motion != MOTION_OFF)
                        g_assert_cmpint(island_view_hit(&opening, s.x + sun_x, s.y + y, NULL),
                                        ==, ISLAND_HIT_BODY);
                }
                if (p.motion != MOTION_OFF) {
                    sample_slider(&p, p.slider_started + 80000);
                    g_assert_cmpfloat_with_epsilon(p.scene.slider_progress, .5, .01);
                    sample_slider(&p, p.slider_started + 200000);
                }
                g_assert_cmpint(p.slider_started, ==, 0);
                g_assert_cmpfloat(p.scene.slider_progress, ==, 1);
                s = scene_now(&p);
                const IslandHit expected = kind == 1 ? ISLAND_HIT_VOLUME : ISLAND_HIT_BRIGHTNESS;
                double anchor_x, anchor_y;
                g_assert_true(island_view_slider_icon(&s, kind, &anchor_x, &anchor_y));
                g_assert_cmpfloat(anchor_x, ==, x);
                g_assert_cmpfloat(anchor_y, ==, y);
                pointer_move(NULL, s.x + x, s.y + y, &p);
                g_assert_cmpint(p.slider_target, ==, kind);
                gboolean found = FALSE;
                for (int px = 0; px < s.width; ++px) {
                    double f = NAN;
                    if (island_view_hit(&s, s.x + px, s.y + y, &f) != expected ||
                        !(f > .45 && f < .55))
                        continue;
                    for (int step = 1; step <= 20; ++step) {
                        pointer_move(NULL, s.x + mix(x, px, step / 20.), s.y + y, &p);
                        g_assert_cmpint(p.slider_target, ==, kind);
                    }
                    g_assert_cmpint(island_view_slider_hover(&s, s.x + px, s.y + 44), ==, 0);
                    g_assert_cmpint(island_view_hit(&s, s.x + px, s.y + 50, NULL),
                                    ==, ISLAND_HIT_BODY);
                    g_assert_cmpint(p.slider_target, ==, kind);
                    drag_begin(NULL, s.x + px, s.y + y, &p);
                    g_assert_cmpint(p.drag_kind, ==, kind == 1 ? DRAG_VOLUME : DRAG_BRIGHTNESS);
                    pointer_leave(NULL, &p);
                    g_assert_cmpint(p.slider_target, ==, kind);
                    finish_drag(&p);
                    g_assert_cmpint(p.slider_target, ==, 0);
                    found = TRUE;
                    break;
                }
                g_assert_true(found);
                if (p.slider_started)
                    sample_slider(&p, p.slider_started + 200000);
                g_assert_cmpint(p.scene.slider_kind, ==, 0);
                g_assert_cmpfloat(p.scene.slider_progress, ==, 0);
            }
            clear_preview(&p);
        }
    }
}

static void test_brightness_control(void)
{
    g_autofree char *root = g_dir_make_tmp("orbit-light-XXXXXX", NULL);
    g_assert_nonnull(root);
    g_autofree char *panel = g_build_filename(root, "panel", NULL);
    g_autofree char *level = g_build_filename(panel, "brightness", NULL);
    g_autofree char *maximum = g_build_filename(panel, "max_brightness", NULL);
    g_autofree char *command = g_build_filename(root, "mock", NULL);
    g_assert_cmpint(g_mkdir(panel, 0700), ==, 0);
    g_assert_true(g_file_set_contents(maximum, "100", -1, NULL));
    g_assert_true(g_file_set_contents(command,
        "#!/bin/sh\n"
        "test \"$*\" = '-q -c backlight -d panel set 100%' || exit 1\n"
        "echo 100 > \"${0%/*}/panel/brightness\"\n", -1, NULL));
    g_assert_cmpint(g_chmod(command, 0700), ==, 0);

    for (int auto_sliders = 0; auto_sliders <= 1; ++auto_sliders) {
        Preview p;
        init_preview(&p, MOTION_OFF);
        p.scene.auto_sliders = auto_sliders;
        p.expanded = TRUE;
        p.no_brightness = TRUE; /* Compact alerts off, slider still available. */
        p.interaction.no_scroll_volume = TRUE;
        p.interaction.brightness_step = 7;
        p.target = target_geometry(&p, (IslandMediaSnapshot){0});
        apply_geometry(&p, p.target);
        g_assert_true(g_file_set_contents(level, "40", -1, NULL));
        island_sensors_brightness(&p.sensors, root);
        sync_screen(&p);
        g_assert_false(p.scene.has_brightness);
        p.brightnessctl = g_strdup(command);
        sync_screen(&p);
        g_assert_true(p.scene.has_brightness);
        g_assert_cmpint(p.scene.screen_percent, ==, 40);
        double x = -1, y = -1;
        if (p.scene.auto_sliders) {
            double sun_x, sun_y;
            g_assert_true(island_view_slider_icon(&p.scene, 2, &sun_x, &sun_y));
            pointer_move(NULL, p.scene.x + sun_x, p.scene.y + sun_y, &p);
            g_assert_cmpint(p.scene.slider_kind, ==, 2);
        }
        for (int row = 0; row < p.scene.height && x < 0; ++row) {
            for (int col = 0; col < p.scene.width; ++col) {
                double fraction = NAN;
                if (island_view_hit(&p.scene, p.scene.x + col, row, &fraction) ==
                        ISLAND_HIT_BRIGHTNESS && fabs(fraction - .5) < .02) {
                    x = p.scene.x + col;
                    y = row;
                    break;
                }
            }
        }
        g_assert_cmpfloat(x, >=, 0);
        pointer_move(NULL, x, y, &p);
        g_assert_true(scroll_volume(NULL, 0, -1, &p));
        g_assert_cmpint(p.scene.screen_percent, ==, 47);
        guint pending = p.screen_write_id;
        g_assert_cmpuint(pending, !=, 0);
        drag_begin(NULL, x, y, &p);
        g_assert_cmpint(p.drag_kind, ==, DRAG_BRIGHTNESS);
        drag_update(NULL, -1000, 0, &p);
        g_assert_cmpint(p.scene.screen_percent, ==, 1);
        drag_end(NULL, 1000, 0, &p);
        g_assert_cmpint(p.scene.screen_percent, ==, 100);
        g_assert_cmpuint(p.screen_write_id, ==, pending);
        fire_timer(&p.screen_write_id);
        gint64 until = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
        while (p.screen_child_id && g_get_monotonic_time() < until) {
            g_main_context_iteration(NULL, FALSE);
            g_usleep(1000);
        }
        g_assert_cmpuint(p.screen_child_id, ==, 0);
        g_assert_cmpint(island_sensors_brightness(&p.sensors, root), ==, 100);
        g_assert_true(g_file_set_contents(level, "25", -1, NULL));
        island_sensors_brightness(&p.sensors, root);
        sync_screen(&p);
        g_assert_cmpint(p.scene.screen_percent, ==, 25);
        set_screen(&p, 33);
        g_assert_cmpint(g_remove(level), ==, 0);
        island_sensors_brightness(&p.sensors, root);
        sync_screen(&p);
        g_assert_false(p.scene.has_brightness);
        g_assert_cmpuint(p.screen_write_id, ==, 0);
        clear_preview(&p);
    }
    g_remove(command);
    g_remove(maximum);
    g_rmdir(panel);
    g_rmdir(root);
}

static gboolean unused_sensor_callback(gpointer data)
{
    (void)data;
    g_assert_not_reached();
    return G_SOURCE_REMOVE;
}

static void test_reload_sensors(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    char *args[] = {"orbit", "--no-brightness-alerts", "--no-brightness-control",
        "--no-caps-alerts", "--no-extra-locks", "--no-keyboard-light",
        "--no-layout-alerts", "--no-fcitx-alerts", "--no-profile-alerts",
        "--no-camera-alerts", "--no-capture-alerts", "--no-sharing-alerts",
        "--no-wifi-alerts", "--no-bluetooth-alerts", "--no-headset-battery",
        "--no-hide-fullscreen", "--no-hide-games", "--game-apps=Custom,Simulator",
        "--hide-exceptions=Meeting", NULL};
    PolicyReload fixture = {.args = args, .reject = TRUE};
    p.reload = reload_policy;
    p.reload_data = &fixture;
    p.scene.system_notice = "Bluetooth";
    p.notice_kind = EVENT_BLUETOOTH;
    p.notice_source = 21;
    p.layout_delay = g_timeout_add_seconds(60, unused_sensor_callback, NULL);
    p.last_im_change = 1;
    p.brightnessctl = g_strdup("unused");
    p.screen_device = g_strdup("panel");
    p.scene.has_brightness = TRUE;

    const gint64 now = island_events_now();
    const IslandEventKind muted[] = {EVENT_BRIGHTNESS, EVENT_CAPS, EVENT_NUM, EVENT_SCROLL,
        EVENT_KEY_LIGHT, EVENT_LAYOUT, EVENT_INPUT_METHOD, EVENT_PROFILE, EVENT_CAMERA,
        EVENT_MIC_USE, EVENT_SHARING, EVENT_WIFI, EVENT_WIFI_POWER,
        EVENT_BLUETOOTH, EVENT_BT_POWER, EVENT_HEADSET};
    for (guint i = 0; i < G_N_ELEMENTS(muted); ++i)
        island_events_push(&p.events, &(IslandEvent){.kind = muted[i], .source = i + 1,
            .label = "Old source"}, now);
    island_events_push(&p.events, &(IslandEvent){.kind = EVENT_HEADSET, .source = 51,
        .label = "Another headset"}, now);
    island_events_push(&p.events, &(IslandEvent){.kind = EVENT_TIMER, .label = "Keep me"}, now);
    const guint pending_layout = p.layout_delay;
    gboolean expanded;
    OrbitApplyResult apply;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &apply, NULL, &p));
    g_assert_cmpint(apply, ==, ORBIT_APPLY_RESTART);
    g_assert_cmpuint(p.events.count, ==, G_N_ELEMENTS(muted) + 2);
    g_assert_cmpuint(p.layout_delay, ==, pending_layout);
    g_assert_null(p.game_apps);

    fixture.reject = FALSE;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &apply, NULL, &p));
    g_assert_cmpint(apply, ==, ORBIT_APPLY_CONFIRMED);
    g_assert_true(p.no_brightness && p.no_brightness_control && p.no_caps &&
                  p.no_extra_locks && p.no_keyboard_light && p.no_layout &&
                  p.no_fcitx && p.no_profile && p.no_camera_alerts && p.no_capture_alerts &&
                  p.no_sharing_alerts && p.no_wifi && p.no_bluetooth && p.no_headset &&
                  p.no_hide_fullscreen && p.no_hide_games);
    g_assert_cmpstr(p.game_apps, ==, "Custom,Simulator");
    g_assert_cmpstr(p.hide_exceptions, ==, "Meeting");
    g_assert_cmpuint(p.events.count, ==, 1);
    g_assert_cmpint(p.events.items[0].kind, ==, EVENT_TIMER);
    g_assert_false(notice_active(&p));
    g_assert_null(find_timer(pending_layout));
    g_assert_cmpint(p.last_im_change, ==, 0);
    g_assert_false(p.scene.has_brightness);
    g_assert_null(p.screen_device);

    /* No compositor event is required to change classification of a known
     * snapshot, and privacy's first reading is never a use/stop alert. */
    char *enabled[] = {"orbit", "--game-apps=Custom,Simulator", "--hide-exceptions=Meeting", NULL};
    fixture.args = enabled;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &apply, NULL, &p));
    privacy_changed(ISLAND_PRIVACY_CAMERA | ISLAND_PRIVACY_MIC | ISLAND_PRIVACY_SCREEN, &p);
    g_assert_cmpuint(p.events.count, ==, 1);
    const char *monitors = "[{\"id\":0,\"name\":\"A\",\"activeWorkspace\":{\"id\":1}}]";
    const char *clients = "[{\"monitor\":0,\"workspace\":{\"id\":1},"
        "\"mapped\":true,\"hidden\":false,\"class\":\"Custom\",\"fullscreen\":0},"
        "{\"monitor\":0,\"workspace\":{\"id\":1},"
        "\"mapped\":true,\"hidden\":false,\"class\":\"Meeting\",\"fullscreen\":2}]";
    visibility_changed(monitors, clients, &p);
    g_assert_cmpint(GPOINTER_TO_INT(g_hash_table_lookup(p.focus_outputs, "A")), ==, ISLAND_FOCUS_GAME);
    fixture.args = args;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &apply, NULL, &p));
    sync_visibility_watch(&p, TRUE);
    g_assert_null(p.focus_outputs);

    /* When Caps is the last consumer, its timeout and cache can stop without
     * discarding battery state. An unchanged consumer keeps the same source. */
    p.no_caps = FALSE;
    p.sensors.have_battery = TRUE;
    sync_polled_sensors(&p, FALSE);
    const guint poll = p.sensors_id;
    g_assert_nonnull(find_timer(poll));
    sync_polled_sensors(&p, FALSE);
    g_assert_cmpuint(p.sensors_id, ==, poll);
    p.no_caps = TRUE;
    sync_polled_sensors(&p, FALSE);
    g_assert_cmpuint(p.sensors_id, ==, 0);
    g_assert_null(find_timer(poll));
    g_assert_true(p.sensors.have_battery);

    g_free(p.game_apps);
    g_free(p.hide_exceptions);
    clear_preview(&p);
}

static void click_time_navigation(Preview *p, IslandPage target)
{
    const double x = p->scene.x + (target == PAGE_TIME ? 66 : 40);
    const double y = p->scene.y + 21;
    IslandPage page;
    g_assert_true(island_view_nav_hit(&p->scene, x, y, &page));
    g_assert_cmpint(page, ==, target);
    drag_begin(NULL, x, y, p);
    g_assert_true(p->expanded);
    g_assert_cmpint(p->scene.page, ==, target);
    apply_geometry(p, p->target);
}

static void click_time(Preview *p, int action)
{
    g_assert_cmpint(p->scene.page, ==, PAGE_TIME);
    if (p->page_started)
        sample_page(p, p->page_started + G_USEC_PER_SEC);
    IslandScene scene = scene_now(p);
    for (int y = 0; y < scene.height; ++y)
        for (int x = 0; x < scene.width; ++x)
            if (island_view_time_hit(&scene, scene.x + x, scene.y + y) == action &&
                island_view_contains(&scene, scene.x + x, scene.y + y)) {
                drag_begin(NULL, scene.x + x, scene.y + y, p);
                apply_geometry(p, p->target);
                return;
            }
    g_error("Missing time action %d", action);
}

static void test_button_hover(void)
{
    const Motion modes[] = {MOTION_OFF, MOTION_DYNAMIC};
    for (guint i = 0; i < G_N_ELEMENTS(modes); ++i) {
        Preview p;
        init_preview(&p, modes[i]);
        p.scene.time_tools = TRUE;
        p.scene.notification_center = TRUE;
        island_timer_init(&p.timer, 5, 25, 5);
        set_expanded(&p, TRUE);
        apply_geometry(&p, p.target);
        const double bell = header_button_x(&p.scene, FALSE);
        pointer_move(NULL, bell, p.scene.y + 22, &p);
        g_assert_cmpfloat(p.scene.hover_button.width, >, 0);
        g_assert_cmpstr(gdk_cursor_get_name(gtk_widget_get_cursor(p.area)), ==, "pointer");
        pointer_leave(NULL, &p);
        g_assert_null(gtk_widget_get_cursor(p.area));
        g_assert_cmpfloat(p.scene.hover_button.width, ==, 0);
        p.no_button_hover = TRUE;
        pointer_move(NULL, bell, p.scene.y + 22, &p);
        g_assert_null(gtk_widget_get_cursor(p.area));
        click_time_navigation(&p, PAGE_TIME);
        g_assert_cmpint(p.press_started, ==, 0);
        p.no_button_hover = FALSE;
        click_time(&p, 9);
        g_assert_cmpint(scene_now(&p).timer_seconds, ==, 360);
        g_assert_cmpfloat(p.scene.hover_button.width, >, 0);
        if (p.motion != MOTION_OFF) {
            g_assert_cmpfloat(p.scene.button_press, ==, 1);
            sample_press(&p, p.press_started + 75000);
            g_assert_cmpfloat(p.scene.button_press, ==, .25);
            sample_press(&p, p.press_started + 150000);
        }
        g_assert_cmpint(p.press_started, ==, 0);
        g_assert_cmpfloat(p.scene.button_press, ==, 0);
        set_expanded(&p, FALSE);
        g_assert_null(gtk_widget_get_cursor(p.area));
        clear_preview(&p);
    }
}

static void test_time_tools(void)
{
    for (int no_calendar = 0; no_calendar <= 1; ++no_calendar) {
        Preview p;
        init_preview(&p, MOTION_OFF);
        p.scene.no_calendar = no_calendar;
        p.scene.time_tools = TRUE;
        island_timer_init(&p.timer, 5, 25, 5);
        set_expanded(&p, TRUE);
        apply_geometry(&p, p.target);
        const double home_width = p.scene.width;
        click_time_navigation(&p, PAGE_TIME);
        g_assert_cmpfloat(p.scene.width, ==, home_width);
        g_assert_cmpfloat(p.scene.height, ==, VIEW_HEIGHT);
        const double old_close_x = p.scene.x + p.scene.width - 43;
        const double old_close_y = p.scene.y + 59;
        g_assert_cmpint(island_view_time_hit(&p.scene, old_close_x, old_close_y), ==, -1);
        drag_begin(NULL, old_close_x, old_close_y, &p);
        g_assert_cmpint(p.scene.page, ==, PAGE_TIME);
        click_time(&p, 9);
        g_assert_cmpint(scene_now(&p).timer_seconds, ==, 360);
        click_time(&p, 3);
        g_assert_cmpint(p.scene.time_mode, ==, 1);
        click_time(&p, 6);
        g_assert_true(scene_now(&p).timer_running);
        click_time(&p, 6);
        g_assert_false(scene_now(&p).timer_running);
        click_time(&p, 7);
        click_time(&p, 2);
        click_time(&p, 6);
        g_assert_true(scene_now(&p).timer_running);
        const gint64 started = p.timer.modes[0].started_us;
        click_time_navigation(&p, PAGE_HOME);
        g_assert_true(pointer_inside(&p));
        g_assert_cmpint(p.timer.modes[0].started_us, ==, started);
        const gint64 later = started + 17 * G_USEC_PER_SEC;
        update_timers(&p, later);
        const IslandTimerSnapshot countdown = island_timer_snapshot(&p.timer, 0, later);
        g_assert_true(countdown.running);
        g_assert_cmpint(countdown.seconds, ==, 343);
        g_assert_null(p.scene.expanded_notice);
        set_expanded(&p, FALSE);
        apply_geometry(&p, p.target);
        g_assert_true(scene_now(&p).timer_active);
        p.no_timer_progress = TRUE;
        g_assert_false(scene_now(&p).timer_running);
        update_timers(&p, started + 360 * G_USEC_PER_SEC);
        g_assert_cmpstr(p.scene.system_notice, ==, "Hết giờ");
        if (p.notice_window)
            gtk_window_destroy(p.notice_window);
        clear_preview(&p);
    }
}

static void open_from_compact(Preview *p, gboolean hover)
{
    g_assert_false(p->expanded);
    apply_geometry(p, p->target);
    if (hover) {
        enter(p);
        fire_timer(&p->hover_id);
    } else {
        drag_begin(NULL, p->scene.x + p->scene.width / 2, 10, p);
    }
    g_assert_true(p->expanded);
    apply_geometry(p, p->target);
}

static void auto_close_preview(Preview *p)
{
    apply_geometry(p, p->target);
    pointer_leave(NULL, p);
    fire_timer(&p->close_id);
    g_assert_false(p->expanded);
    apply_geometry(p, p->target);
}

static void test_context_timer(void)
{
    enum { HOVER, GENERIC_OPEN, COMPACT_CLICK };
    for (int mode = 0; mode < 3; ++mode) {
        for (int running = 0; running <= 1; ++running) {
            for (int trigger = HOVER; trigger <= COMPACT_CLICK; ++trigger) {
                Preview p;
                init_preview(&p, MOTION_DYNAMIC);
                p.scene.time_tools = TRUE;
                island_timer_init(&p.timer, 5, 25, 5);
                const gint64 now = g_get_monotonic_time();
                island_timer_action(&p.timer, mode, 6, now - 23 * G_USEC_PER_SEC);
                if (!running)
                    island_timer_action(&p.timer, mode, 6, now);
                p.target = target_geometry(&p, (IslandMediaSnapshot){0});
                const IslandScene before = scene_now(&p);
                g_assert_cmpint(before.timer_mode, ==, mode);
                g_assert_true(before.timer_active);
                g_assert_cmpint(before.timer_running, ==, running);

                if (trigger == GENERIC_OPEN)
                    open_compact(&p);
                else
                    open_from_compact(&p, trigger == HOVER);
                g_assert_true(p.expanded);
                const IslandScene after = scene_now(&p);
                g_assert_cmpint(after.page, ==, trigger == COMPACT_CLICK ? PAGE_TIME : PAGE_HOME);
                if (trigger == COMPACT_CLICK)
                    g_assert_cmpint(after.time_mode, ==, mode);
                g_assert_cmpint(after.timer_mode, ==, mode);
                g_assert_true(after.timer_active);
                g_assert_cmpint(after.timer_running, ==, running);
                if (!running)
                    g_assert_cmpint(after.timer_seconds, ==, before.timer_seconds);
                if (trigger == COMPACT_CLICK && running) {
                    auto_close_preview(&p);
                    open_from_compact(&p, TRUE);
                    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
                    g_assert_true(scene_now(&p).timer_running);
                }
                clear_preview(&p);
            }
        }
    }
}

static void test_context_hidden_timer(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.scene.time_tools = TRUE;
    p.no_timer_progress = TRUE;
    island_timer_init(&p.timer, 1, 25, 5);
    const gint64 now = g_get_monotonic_time();
    island_timer_action(&p.timer, 0, 6, now);
    p.target = target_geometry(&p, (IslandMediaSnapshot){0});
    g_assert_false(scene_now(&p).timer_active);
    open_from_compact(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);

    auto_close_preview(&p);
    update_timers(&p, now + 60 * G_USEC_PER_SEC);
    g_assert_cmpstr(p.scene.system_notice, ==, "Hết giờ");
    g_assert_false(scene_now(&p).timer_active);
    open_from_compact(&p, FALSE);
    g_assert_cmpint(p.scene.page, ==, PAGE_TIME);
    g_assert_cmpint(p.scene.time_mode, ==, 0);
    g_assert_true(scene_now(&p).timer_done);
    clear_preview(&p);
}

static void test_context_app_banner(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.scene.notification_center = TRUE;
    IslandMessage message = {.id = 12, .app = "Mail", .title = "Hello", .action = TRUE};
    display_message(&p, &message, g_get_monotonic_time());
    p.target = target_geometry(&p, (IslandMediaSnapshot){0});
    open_from_compact(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_NOTIFICATIONS);
    g_assert_null(p.scene.app_name);
    auto_close_preview(&p);
    open_from_compact(&p, FALSE);
    g_assert_cmpint(p.scene.page, ==, PAGE_NOTIFICATIONS);
    clear_preview(&p);
}

static void test_context_hud(void)
{
    for (int kind = 1; kind <= 2; ++kind) {
        for (int hover = 0; hover <= 1; ++hover) {
            Preview p;
            init_preview(&p, MOTION_DYNAMIC);
            IslandAudio audio = {.snapshot = {.has_output = TRUE, .output_volume = .4}};
            p.audio = &audio;
            p.scene.auto_sliders = TRUE;
            p.scene.has_brightness = TRUE;
            p.scene.screen_percent = 45;
            p.screen_device = g_strdup("fake-panel");
            p.brightnessctl = g_strdup("/nonexistent/brightnessctl");
            if (kind == 1) {
                audio.snapshot.output_revision++;
                refresh_backends(&p);
                g_assert_cmpint(scene_now(&p).audio_feedback, ==, ISLAND_AUDIO_FEEDBACK_OUTPUT);
            } else {
                show_notice(&p, "Độ sáng", 45);
                g_assert_true(p.scene.brightness_notice);
            }

            open_from_compact(&p, hover);
            g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
            g_assert_cmpint(p.slider_target, ==, kind);
            g_assert_cmpint(p.drag_kind, ==, DRAG_NONE);
            g_assert_cmpuint(audio.writes, ==, 0);
            g_assert_cmpuint(p.screen_write_id, ==, 0);
            g_assert_cmpuint(p.screen_child_id, ==, 0);
            g_assert_cmpint(p.scene.screen_percent, ==, 45);
            clear_preview(&p);
        }
    }
}

static void test_resume_pages(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.scene.time_tools = p.scene.agenda_enabled = TRUE;
    island_timer_init(&p.timer, 5, 25, 5);

    show_page(&p, PAGE_SHELF);
    auto_close_preview(&p);
    open_from_compact(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);

    show_page(&p, PAGE_CALENDAR);
    p.panel.year = 2024;
    p.panel.month = 2;
    p.panel.selected_day = 29;
    auto_close_preview(&p);
    open_from_compact(&p, FALSE);
    g_assert_cmpint(p.scene.page, ==, PAGE_CALENDAR);
    g_assert_cmpuint(p.panel.year, ==, 2024);
    g_assert_cmpuint(p.panel.month, ==, 2);
    g_assert_cmpuint(p.panel.selected_day, ==, 29);

    IslandAudio audio = {.snapshot = {.has_input = TRUE}};
    p.audio = &audio;
    auto_close_preview(&p);
    audio.snapshot.input_mute_revision++;
    refresh_backends(&p);
    g_assert_cmpint(p.feedback, ==, ISLAND_AUDIO_FEEDBACK_INPUT);
    open_from_compact(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    g_assert_false(audio.snapshot.input_muted);
    g_assert_cmpint(p.slider_target, ==, 0);

    const int modes[] = {1, 3};
    for (guint i = 0; i < G_N_ELEMENTS(modes); ++i) {
        click_time_navigation(&p, PAGE_TIME);
        g_assert_true(p.scene.page_transition);
        g_assert_cmpint(p.scene.previous_page, ==, PAGE_HOME);
        click_time(&p, 2 + modes[i]);
        auto_close_preview(&p);
        open_from_compact(&p, TRUE);
        g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
        click_time_navigation(&p, PAGE_TIME);
        g_assert_cmpint(p.scene.time_mode, ==, modes[i]);
        sample_page(&p, p.page_started + G_USEC_PER_SEC);
        click_time_navigation(&p, PAGE_HOME);
        g_assert_true(p.scene.page_transition);
        g_assert_cmpint(p.scene.previous_page, ==, PAGE_TIME);
        sample_page(&p, p.page_started + G_USEC_PER_SEC);
    }
    click_time_navigation(&p, PAGE_TIME);
    g_assert_true(key_pressed(NULL, GDK_KEY_Escape, 0, 0, &p));
    g_assert_false(p.expanded);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    clear_preview(&p);
}

static void test_resume_fallback(void)
{
    enum { EXPLICIT_CLOSE, NO_RESUME, DISABLED_PAGE, ACTIVE_TIMER, NO_CONTEXT };
    for (int reason = EXPLICIT_CLOSE; reason <= NO_CONTEXT; ++reason) {
        Preview p;
        init_preview(&p, MOTION_DYNAMIC);
        p.no_resume_page = reason == NO_RESUME;
        p.no_context_open = reason == NO_CONTEXT;
        show_page(&p, PAGE_SHELF);
        if (reason == EXPLICIT_CLOSE) {
            g_assert_true(key_pressed(NULL, GDK_KEY_Escape, 0, 0, &p));
        } else {
            auto_close_preview(&p);
        }
        if (reason == DISABLED_PAGE)
            p.scene.no_file_shelf = TRUE;
        if (reason == ACTIVE_TIMER || reason == NO_CONTEXT) {
            p.scene.time_tools = TRUE;
            island_timer_init(&p.timer, 5, 25, 5);
            island_timer_action(&p.timer, 2, 6, g_get_monotonic_time());
            g_assert_true(scene_now(&p).timer_running);
        }
        open_from_compact(&p, reason != NO_CONTEXT);
        const gboolean resume_shelf = reason == ACTIVE_TIMER || reason == NO_CONTEXT;
        g_assert_cmpint(p.scene.page, ==, resume_shelf ? PAGE_SHELF : PAGE_HOME);
        if (reason == ACTIVE_TIMER) {
            auto_close_preview(&p);
            open_from_compact(&p, FALSE);
            g_assert_cmpint(p.scene.page, ==, PAGE_TIME);
            g_assert_cmpint(p.scene.time_mode, ==, 2);
            g_assert_true(scene_now(&p).timer_running);
        }
        clear_preview(&p);
    }
}

static void test_offline_holidays(void)
{
    for (int time_tools = 0; time_tools <= 1; ++time_tools) {
        Preview p;
        init_preview(&p, MOTION_OFF);
        p.scene.time_tools = time_tools;
        p.scene.time_mode = time_tools ? 0 : 3;
        p.panel.holiday_groups = ISLAND_HOLIDAY_VN | ISLAND_HOLIDAY_WORLD | ISLAND_HOLIDAY_LUNAR;
        p.scene.agenda_enabled = TRUE;
        p.agenda = island_agenda_new(NULL, p.panel.holiday_groups, sources_changed, &p);
        set_expanded(&p, TRUE);
        apply_geometry(&p, p.target);
        g_assert_true(scene_now(&p).agenda_holidays);
        click_time_navigation(&p, PAGE_TIME);
        if (p.scene.time_tools)
            click_time(&p, 5);
        IslandScene scene = scene_now(&p);
        g_assert_cmpint(scene.page, ==, PAGE_TIME);
        g_assert_cmpint(scene.time_mode, ==, 3);
        g_assert_nonnull(scene.agenda_lines[0]);
        g_assert_nonnull(scene.agenda_next);
        g_assert_null(scene.agenda_status);
        click_time_navigation(&p, PAGE_HOME);
        clear_preview(&p);
    }
}

static void test_source_list(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.window = GTK_WINDOW(gtk_window_new());
    p.scene.tab_sources = TRUE;
    p.sources = island_sources_new(NULL, NULL, NULL, sources_changed, &p);
    set_expanded(&p, TRUE);
    apply_geometry(&p, p.target);
    const double x = p.scene.x + 369;
    const double y = 83;
    drag_begin(NULL, x, y, &p);
    g_assert_true(p.scene.sources_open);
    apply_geometry(&p, p.target);
    g_assert_cmpint(p.scene.height, ==, 208);
    g_assert_cmpint(scene_now(&p).source_count, ==, 0);
    g_assert_true(scroll_volume(NULL, 0, 1, &p));
    g_assert_cmpint(p.scene.source_offset, ==, 0);
    g_assert_true(key_pressed(NULL, GDK_KEY_Escape, 0, 0, &p));
    g_assert_false(p.scene.sources_open);
    g_assert_true(p.expanded);
    apply_geometry(&p, p.target);
    g_assert_cmpint(p.scene.height, ==, 208);
    drag_begin(NULL, x, y, &p);
    g_assert_true(p.scene.sources_open);
    set_expanded(&p, FALSE);
    g_assert_false(p.scene.sources_open);
    island_sources_free(p.sources);
    gtk_window_destroy(p.window);
    clear_preview(&p);
}

static void test_cover_transition(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.cover_accent = TRUE;
    p.scene.cover_vinyl = TRUE;
    p.artwork = island_artwork_new(artwork_changed, &p);
    g_autofree char *root = g_dir_make_tmp("orbit-cover-XXXXXX", NULL);
    g_assert_nonnull(root);
    g_autofree char *path = g_build_filename(root, "cover.png", NULL);
    g_autofree char *first = g_filename_to_uri(path, NULL, NULL);
    g_autofree char *second = g_filename_to_uri(path, "localhost", NULL);
    cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4);
    cairo_t *cr = cairo_create(image);
    for (int i = 0; i < 3; i++) {
        const char *uri = i == 1 ? second : first;
        cairo_set_source_rgb(cr, i != 1, i == 1, 0);
        cairo_paint(cr);
        g_assert_cmpint(cairo_surface_write_to_png(image, path), ==, CAIRO_STATUS_SUCCESS);
        if (i == 2)
            p.motion = MOTION_OFF;
        p.blur_enabled = i != 0;
        update_cover(&p, uri);
        g_assert_null(p.scene.cover_blur);
        g_assert_cmphex(p.cover_color, ==, 0);
        gint64 until = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
        while (!island_artwork_get(p.artwork, uri) && g_get_monotonic_time() < until) {
            g_main_context_iteration(NULL, FALSE);
            g_usleep(1000);
        }
        g_assert_cmphex(p.cover_color, ==, i == 1 ? 0x00ff00 : 0xff0000);
        g_assert_cmpint(p.cover_started != 0, ==, i == 1);
        g_assert_cmpint(p.scene.cover_blur != NULL, ==, p.blur_enabled);
        IslandMediaSnapshot media = {.has_player = TRUE, .playing = TRUE, .art_url = uri};
        update_vinyl(&p, media);
        g_assert_cmpint(p.spinning, ==, i != 2);
        if (i == 0) {
            sample_cover_effects(&p, 1000000);
            g_assert_true(sample_cover_effects(&p, 1100000));
            double angle = p.scene.cover_angle;
            g_assert_cmpfloat(angle, >, 0);
            media.playing = FALSE;
            update_vinyl(&p, media);
            g_assert_false(sample_cover_effects(&p, 5000000));
            g_assert_cmpfloat(p.scene.cover_angle, ==, angle);
            media.playing = TRUE;
            update_vinyl(&p, media);
            sample_cover_effects(&p, 6000000);
            g_assert_cmpfloat(p.scene.cover_angle, ==, angle);
            p.scene.page = PAGE_SHELF;
            update_vinyl(&p, media);
            g_assert_false(p.spinning);
            p.scene.page = PAGE_HOME;
            p.zoom_started = 6000000;
            p.zoom_target = 1;
            g_assert_true(sample_cover_effects(&p, 6080000));
            g_assert_cmpfloat(p.scene.cover_hover, ==, .5);
            g_assert_true(sample_cover_effects(&p, 6160000));
            g_assert_cmpfloat(p.scene.cover_hover, ==, 1);
            g_assert_cmpint(p.zoom_started, ==, 0);
        }
        media.playing = FALSE;
        update_vinyl(&p, media);
        if (i == 1) {
            g_assert_cmphex(island_artwork_accent(p.scene.previous_cover), ==, 0xff0000);
            p.cover_started -= COVER_FADE_US;
            gtk_widget_remove_tick_callback(p.area, p.tick_id);
            g_assert_false(tick(p.area, NULL, &p));
        }
        g_assert_null(p.scene.previous_cover);
    }
    update_cover(&p, NULL);
    g_assert_null(p.scene.cover_blur);
    g_free(p.cover_uri);
    g_assert_cmphex(p.cover_color, ==, 0);
    cairo_destroy(cr);
    cairo_surface_destroy(image);
    island_artwork_free(p.artwork);
    g_remove(path);
    g_rmdir(root);
    clear_preview(&p);
}

static void test_fullscreen_alerts(void)
{
    if (!gtk_layer_is_supported()) {
        g_test_skip("Requires a Wayland compositor with layer-shell");
        return;
    }
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.window = GTK_WINDOW(gtk_window_new());
    gtk_layer_init_for_window(p.window);
    gtk_layer_set_layer(p.window, GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_exclusive_zone(p.window, CLOCK_HEIGHT);
    gtk_layer_set_keyboard_mode(p.window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    IslandAudio audio = {.snapshot = {.has_output = TRUE, .has_input = TRUE}};
    p.audio = &audio;
    refresh_backends(&p);
    g_assert_cmpint(gtk_layer_get_layer(p.window), ==, GTK_LAYER_SHELL_LAYER_TOP);
    audio.snapshot.output_revision++;
    refresh_backends(&p);
    g_assert_nonnull(p.notice_window);
    g_assert_true(gtk_widget_get_visible(GTK_WIDGET(p.notice_window)));
    g_assert_cmpint(gtk_layer_get_layer(p.notice_window), ==, GTK_LAYER_SHELL_LAYER_OVERLAY);
    g_assert_cmpint(gtk_layer_get_exclusive_zone(p.notice_window), ==, -1);
    g_assert_cmpint(gtk_layer_get_keyboard_mode(p.notice_window), ==, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    g_assert_cmpint(gtk_layer_get_layer(p.window), ==, GTK_LAYER_SHELL_LAYER_TOP);
    show_notice(&p, "Độ sáng", 50);
    p.feedback_until = 0;
    refresh_backends(&p);
    g_assert_true(gtk_widget_get_visible(GTK_WIDGET(p.notice_window)));
    p.notice_until = 0;
    refresh_backends(&p);
    g_assert_false(gtk_widget_get_visible(GTK_WIDGET(p.notice_window)));
    g_assert_cmpint(gtk_layer_get_layer(p.window), ==, GTK_LAYER_SHELL_LAYER_TOP);
    audio.snapshot.input_mute_revision++;
    refresh_backends(&p);
    g_assert_true(gtk_widget_get_visible(GTK_WIDGET(p.notice_window)));
    g_assert_false(p.expanded);
    g_assert_cmpint(gtk_layer_get_exclusive_zone(p.window), ==, CLOCK_HEIGHT);
    g_assert_cmpint(gtk_layer_get_keyboard_mode(p.window), ==, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    set_expanded(&p, TRUE);
    g_assert_false(gtk_widget_get_visible(GTK_WIDGET(p.notice_window)));
    g_assert_cmpint(gtk_layer_get_layer(p.window), ==, GTK_LAYER_SHELL_LAYER_TOP);
    set_expanded(&p, FALSE);
    p.no_fullscreen_alerts = TRUE;
    show_notice(&p, "Caps Lock · Bật", -1);
    audio.snapshot.output_revision++;
    refresh_backends(&p);
    g_assert_cmpint(gtk_layer_get_layer(p.window), ==, GTK_LAYER_SHELL_LAYER_TOP);
    g_assert_nonnull(p.scene.system_notice);
    g_assert_cmpuint(p.events.count, ==, 1);
    p.notice_until = 0;
    refresh_backends(&p);
    g_assert_true(g_str_has_prefix(p.scene.system_notice, "Loa · "));
    g_assert_false(gtk_widget_get_visible(GTK_WIDGET(p.notice_window)));
    gtk_window_destroy(p.notice_window);
    gtk_window_destroy(p.window);
    clear_preview(&p);
}

static void test_auto_hide(void)
{
    guint mask;
    g_assert_false(parse_alerts("timer,other", &mask));
    g_assert_false(parse_alerts("", &mask));
    g_assert_true(parse_alerts("none", &mask));
    g_assert_cmpuint(mask, ==, 0);
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.shelf_edge = TRUE;
    g_assert_true(parse_alerts(NULL, &p.fullscreen_allow));
    g_assert_true(parse_alerts("apps,audio,system,media", &p.game_allow));
    set_expanded(&p, TRUE);
    apply_geometry(&p, p.target);
    queue_notice(&p, EVENT_PROFILE, "Power");
    queue_notice(&p, EVENT_PLAYBACK, "Play");
    g_assert_nonnull(p.scene.expanded_notice);
    g_assert_cmpuint(p.events.count, ==, 1);
    p.tools.view.recording = TRUE;
    apply_focus(&p, ISLAND_FOCUS_FULLSCREEN);
    g_assert_true(p.focus_deferred);
    g_assert_true(p.expanded);
    p.tools.view.recording = FALSE;
    apply_focus(&p, ISLAND_FOCUS_FULLSCREEN);
    g_assert_false(p.expanded);
    g_assert_false(p.focus_deferred);
    g_assert_false(notice_active(&p));
    g_assert_cmpuint(p.events.count, ==, 0);
    cairo_region_t *region = canvas_region(&p);
    g_assert_true(cairo_region_is_empty(region));
    cairo_region_destroy(region);
    for (int i = 0; i < 100; ++i) {
        queue_notice(&p, EVENT_PLAYBACK, i % 2 ? "Play" : "Pause");
        queue_notice(&p, EVENT_CAPS, "Caps");
        show_notice(&p, "Brightness", i);
    }
    IslandAudio audio = {.snapshot = {.has_output = TRUE, .output_revision = 1}};
    p.audio = &audio;
    refresh_backends(&p);
    g_assert_cmpint(p.feedback, ==, ISLAND_AUDIO_FEEDBACK_NONE);
    g_assert_false(notice_active(&p));
    g_assert_cmpuint(p.events.count, ==, 0);
    IslandMessage message = {.id = 1, .app = "Mail"};
    display_message(&p, &message, 1);
    g_assert_null(p.scene.app_name);
    submit_notice(&p, EVENT_TIMER, "Timer", 1, -1);
    g_assert_cmpstr(p.scene.system_notice, ==, "Timer");
    queue_notice(&p, EVENT_CAMERA, "Camera");
    g_assert_cmpstr(p.scene.system_notice, ==, "Camera");
    queue_notice(&p, EVENT_CRITICAL_BATTERY, "Battery");
    g_assert_cmpstr(p.scene.system_notice, ==, "Battery");
    apply_focus(&p, ISLAND_FOCUS_GAME);
    g_assert_false(notice_active(&p));
    g_assert_cmpuint(p.events.count, ==, 0);
    display_message(&p, &message, 2);
    g_assert_cmpstr(p.scene.app_name, ==, "Mail");
    display_message(&p, NULL, 0);
    queue_notice(&p, EVENT_PROFILE, "Profile");
    g_assert_cmpstr(p.scene.system_notice, ==, "Profile");
    p.no_fullscreen_alerts = TRUE;
    apply_focus(&p, ISLAND_FOCUS_FULLSCREEN);
    queue_notice(&p, EVENT_CAMERA, "Camera");
    g_assert_false(notice_active(&p));
    apply_focus(&p, ISLAND_FOCUS_NORMAL);
    region = canvas_region(&p);
    g_assert_false(cairo_region_is_empty(region));
    cairo_region_destroy(region);
    dispatch_notice(&p, island_events_now() + 30 * G_USEC_PER_SEC);
    g_assert_false(notice_active(&p));
    queue_notice(&p, EVENT_CAPS, "Caps");
    g_assert_cmpstr(p.scene.system_notice, ==, "Caps");
    clear_preview(&p);
}

static void test_output_policy(void)
{
    g_assert_cmpint(output_rank("DP-3", "DP-3"), >, output_rank("eDP-2", "DP-3"));
    g_assert_cmpint(output_rank("eDP-2", NULL), >, output_rank("eDP-1", NULL));
    g_assert_cmpint(output_rank("eDP-1", "absent"), >, output_rank("HDMI-A-1", "absent"));
    g_assert_cmpint(output_rank(NULL, NULL), ==, 0);
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.scene.quick = &p.tools.view;
    p.scene.page = PAGE_QUICK;
    p.scene.expansion = 1;
    p.scene.app_name = "Test";
    p.scene.app_body = "Private";
    p.scene.expanded_notice = "Test";
    p.tools.view.camera_on = TRUE;
    g_assert_true(output_busy(&p));
    IslandScene passive = p.scene;
    compact_scene(&p, &passive);
    g_assert_null(passive.quick);
    g_assert_null(passive.app_name);
    g_assert_null(passive.app_body);
    g_assert_null(passive.expanded_notice);
    g_assert_cmpfloat(passive.expansion, ==, 0);
    g_assert_cmpfloat(passive.width, ==, 192);
    g_assert_cmpint(p.scene.page, ==, PAGE_QUICK);
    g_assert_nonnull(p.scene.app_body);
    p.tools.view.camera_on = FALSE;
    p.panel.drop_active = TRUE;
    g_assert_true(output_busy(&p));
    clear_preview(&p);
}

static void apply_test_outputs(Preview *p, const LiveSettings *live)
{
    g_auto(PreparedLiveSettings) prepared = {0};
    prepare_live_settings(p, live, &prepared);
    apply_output_settings(p, live, &prepared);
}

static GtkEventController *canvas_swipe(GtkWidget *area)
{
    return g_object_get_data(G_OBJECT(area), "orbit-swipe-controller");
}

static void test_reload_output_settings(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.scene.demo_media = TRUE;
    g_autoptr(GListStore) monitors = g_list_store_new(GDK_TYPE_MONITOR);
    p.monitors = G_LIST_MODEL(monitors);
    p.window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_child(p.window, p.area);

    g_auto(LiveSettings) live = {0};
    OrbitLiveOptions options = {.native = &live};
    char error[256];
    char *fixed[] = {"orbit", "--monitor-mode=fixed", "--monitor-connector=Orbit-Missing", NULL};
    g_assert_cmpint(orbit_check_reload(3, fixed, &options, error, sizeof error), ==, 0);
    g_assert_cmpint(live.output_mode, ==, OUTPUT_FIXED);
    g_assert_cmpstr(live.monitor_connector, ==, "Orbit-Missing");
    g_assert_false(output_settings_available(&p, &live));
    g_assert_null(p.connector);

    /* An inactive connector does not block a batch in another mode. */
    char *touch[] = {"orbit", "--monitor-mode=auto", "--monitor-connector=Orbit-Missing",
                     "--touchpad-gestures", NULL};
    g_assert_cmpint(orbit_check_reload(4, touch, &options, error, sizeof error), ==, 0);
    g_assert_true(output_settings_available(&p, &live));
    apply_test_outputs(&p, &live);
    g_assert_true(p.touchpad);
    g_assert_null(p.connector);
    GtkEventController *controller = canvas_swipe(p.area);
    g_assert_nonnull(controller);
    g_assert_cmpint(gtk_event_controller_get_propagation_phase(controller), ==, GTK_PHASE_CAPTURE);
    apply_test_outputs(&p, &live);
    g_assert_true(canvas_swipe(p.area) == controller);

    char *defaults[] = {"orbit", "--monitor-mode=fixed", NULL};
    g_assert_cmpint(orbit_check_reload(2, defaults, &options, error, sizeof error), ==, 0);
    g_assert_null(live.monitor_connector);
    g_assert_true(output_settings_available(&p, &live));
    apply_test_outputs(&p, &live);
    g_assert_false(p.touchpad);
    g_assert_null(canvas_swipe(p.area));
    gtk_window_destroy(p.window);
    clear_preview(&p);
}

/* Test topology changes only on the disposable two-output compositor. */
static void test_reload_output_topology(void)
{
    g_assert_nonnull(g_getenv("ISLAND_TEST_DISPLAY"));
    g_assert_cmpstr(g_getenv("ISLAND_TEST_DISPLAY"), ==, g_getenv("WAYLAND_DISPLAY"));
    GListModel *outputs = gdk_display_get_monitors(gdk_display_get_default());
    g_assert_cmpuint(g_list_model_get_n_items(outputs), ==, 2);
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.scene.demo_media = TRUE;
    p.monitors = outputs;
    p.window = GTK_WINDOW(gtk_window_new());
    g_object_unref(p.area);
    IslandCanvas *canvas = g_object_new(island_canvas_get_type(), NULL);
    canvas->preview = &p;
    p.area = GTK_WIDGET(canvas);
    GtkWindow *active = p.window;
    g_autoptr(GdkMonitor) primary = target_monitor(&p);
    bind_canvas(&p, p.window, p.area, primary, 17, TRUE);
    gtk_window_present(p.window);

    g_auto(LiveSettings) live = {.output_mode = OUTPUT_ALL, .touchpad = TRUE};
    apply_test_outputs(&p, &live);
    g_assert_true(p.all_monitors);
    g_assert_cmpuint(g_list_length(p.satellites), ==, 1);
    GtkWindow *passive = p.satellites->data;
    g_assert_nonnull(canvas_swipe(p.area));
    g_assert_nonnull(canvas_swipe(gtk_window_get_child(passive)));
    g_autoptr(GdkMonitor) secondary = g_object_ref(gtk_layer_get_monitor(passive));
    g_assert_true(secondary != primary);
    g_assert_cmpint(gtk_layer_get_margin(passive, GTK_LAYER_SHELL_EDGE_TOP), ==, 17);
    g_assert_cmpint(gtk_layer_get_exclusive_zone(passive), ==, CLOCK_HEIGHT);

    live.touchpad = FALSE;
    apply_test_outputs(&p, &live);
    g_assert_true(p.satellites->data == passive);
    g_assert_null(canvas_swipe(p.area));
    g_assert_null(canvas_swipe(gtk_window_get_child(passive)));

    live.output_mode = OUTPUT_FIXED;
    live.monitor_connector = g_strdup(gdk_monitor_get_connector(secondary));
    g_assert_nonnull(live.monitor_connector);
    g_assert_true(output_settings_available(&p, &live));
    p.monitor_idle = g_idle_add(sync_outputs, &p);
    const guint old_idle = p.monitor_idle;
    apply_test_outputs(&p, &live);
    live_settings_clear(&live);
    g_assert_true(p.window == active);
    g_assert_true(gtk_layer_get_monitor(p.window) == secondary);
    g_assert_cmpstr(p.connector, ==, gdk_monitor_get_connector(secondary));
    g_assert_null(p.satellites);
    g_assert_cmpuint(p.monitor_idle, ==, 0);
    g_assert_null(find_timer(old_idle));
    g_assert_cmpint(gtk_layer_get_exclusive_zone(p.window), ==, CLOCK_HEIGHT);

    live.output_mode = OUTPUT_POINTER;
    apply_test_outputs(&p, &live);
    g_assert_true(p.follow_pointer);
    g_assert_null(p.connector);
    g_assert_null(p.satellites);
    live.output_mode = OUTPUT_AUTO;
    apply_test_outputs(&p, &live);
    g_assert_false(p.follow_pointer);
    g_assert_null(p.pointer_watch);
    g_assert_true(gtk_layer_get_monitor(p.window) == primary);
    if (p.tick_id)
        gtk_widget_remove_tick_callback(p.area, p.tick_id);
    clear_connector_watches(&p);
    g_clear_handle_id(&p.monitor_idle, g_source_remove);
    g_object_ref(p.area);
    gtk_window_destroy(p.window);
    g_clear_pointer(&p.input_region, cairo_region_destroy);
    clear_preview(&p);
}

/* Opt in only on a disposable, two-output compositor. */
static void test_output_handoff(void)
{
    g_assert_nonnull(g_getenv("ISLAND_TEST_DISPLAY"));
    g_assert_cmpstr(g_getenv("ISLAND_TEST_DISPLAY"), ==, g_getenv("WAYLAND_DISPLAY"));
    GListModel *outputs = gdk_display_get_monitors(gdk_display_get_default());
    g_assert_cmpuint(g_list_model_get_n_items(outputs), ==, 2);
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.all_monitors = p.shelf_edge = TRUE;
    p.monitors = outputs;
    p.window = GTK_WINDOW(gtk_window_new());
    g_object_unref(p.area);
    IslandCanvas *canvas = g_object_new(island_canvas_get_type(), NULL);
    canvas->preview = &p;
    p.area = GTK_WIDGET(canvas);
    p.tools.area = p.area;
    g_autoptr(GdkMonitor) primary = target_monitor(&p);
    bind_canvas(&p, p.window, p.area, primary, 0, TRUE);
    gtk_window_present(p.window);
    sync_outputs(&p);
    g_assert_cmpuint(g_list_length(p.satellites), ==, 1);
    GtkWindow *second = p.satellites->data;
    g_assert_true(gtk_layer_get_monitor(second) != primary);
    g_assert_cmpint(gtk_layer_get_exclusive_zone(second), ==, CLOCK_HEIGHT);
    g_assert_true(parse_alerts(NULL, &p.fullscreen_allow));
    p.focus_outputs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_hash_table_insert(p.focus_outputs, g_strdup(gdk_monitor_get_connector(primary)),
                        GINT_TO_POINTER(ISLAND_FOCUS_FULLSCREEN));
    p.drag_kind = DRAG_SEEK;
    sync_focus(&p);
    g_assert_true(p.focus_deferred);
    g_assert_cmpint(p.focus, ==, ISLAND_FOCUS_NORMAL);
    drag_cancel(NULL, NULL, &p);
    g_assert_false(p.focus_deferred);
    g_assert_cmpint(p.focus, ==, ISLAND_FOCUS_FULLSCREEN);
    g_assert_true(cairo_region_is_empty(p.input_region));
    apply_focus(&p, ISLAND_FOCUS_NORMAL);
    p.swiping = TRUE;
    sync_focus(&p);
    g_assert_true(p.focus_deferred);
    g_hash_table_remove_all(p.focus_outputs);
    sync_focus(&p);
    finish_swipe(&p, FALSE);
    g_assert_false(p.focus_deferred);
    g_assert_cmpint(p.focus, ==, ISLAND_FOCUS_NORMAL);
    g_assert_false(cairo_region_is_empty(p.input_region));
    p.exporting = TRUE;
    g_hash_table_insert(p.focus_outputs, g_strdup(gdk_monitor_get_connector(primary)),
                        GINT_TO_POINTER(ISLAND_FOCUS_FULLSCREEN));
    sync_focus(&p);
    g_assert_true(p.focus_deferred);
    export_end(NULL, NULL, FALSE, &p);
    g_assert_false(p.focus_deferred);
    g_assert_cmpint(p.focus, ==, ISLAND_FOCUS_FULLSCREEN);
    g_assert_cmpint(window_focus(&p, second), ==, ISLAND_FOCUS_NORMAL);
    g_assert_true(cairo_region_is_empty(p.input_region));
    g_assert_cmpint(gtk_layer_get_exclusive_zone(p.window), ==, CLOCK_HEIGHT);
    queue_notice(&p, EVENT_PLAYBACK, "Play");
    g_assert_cmpuint(p.events.count, ==, 0);
    queue_notice(&p, EVENT_CAMERA, "Camera");
    g_assert_true(gtk_widget_get_visible(GTK_WIDGET(p.notice_window)));
    clear_notice(&p);
    visibility_changed(NULL, NULL, &p);
    g_assert_cmpint(p.focus, ==, ISLAND_FOCUS_NORMAL);
    g_assert_false(cairo_region_is_empty(p.input_region));
    g_assert_false(gtk_widget_get_visible(GTK_WIDGET(p.notice_window)));
    sync_outputs(&p);
    g_assert_true(second == p.satellites->data);
    GtkWidget *area = gtk_window_get_child(second);
    GtkEventController *controller = gtk_event_controller_motion_new();
    gtk_widget_add_controller(area, controller);
    show_notice(&p, "Test", -1);
    g_assert_nonnull(p.notice_window);
    p.exporting = TRUE;
    g_assert_false(activate_canvas(&p, controller));
    p.exporting = FALSE;
    g_assert_true(activate_canvas(&p, controller));
    g_assert_true(p.area == area && p.tools.area == area);
    g_assert_true(p.window == second);
    g_assert_true(gtk_layer_get_monitor(p.notice_window) == gtk_layer_get_monitor(second));
    g_assert_cmpstr(p.scene.system_notice, ==, "Test");
    g_assert_cmpuint(p.events.count, ==, 0);
    g_assert_cmpint(file_enter(NULL, p.scene.x + p.scene.width / 2, 10, &p), ==, GDK_ACTION_COPY);
    g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);
    file_leave(NULL, &p);
    if (p.tick_id)
        gtk_widget_remove_tick_callback(p.area, p.tick_id);
    clear_connector_watches(&p);
    destroy_satellites(&p);
    gtk_window_destroy(p.notice_window);
    g_object_ref(p.area);
    gtk_window_destroy(p.window);
    g_clear_pointer(&p.input_region, cairo_region_destroy);
    clear_preview(&p);
}

static void test_notice_burst(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    IslandMediaSnapshot m = {.has_player = TRUE, .track_revision = 1};
    media_notice(&p, m);
    for (int i = 0; i < 201; ++i) {
        m.playing = !m.playing;
        media_notice(&p, m);
        g_assert_null(p.scene.system_notice);
        g_assert_cmpuint(p.events.count, ==, 1);
    }
    gint64 ready = p.events.items[0].ready;
    dispatch_notice(&p, ready - 1);
    g_assert_null(p.scene.system_notice);
    dispatch_notice(&p, ready);
    g_assert_cmpstr(p.scene.system_notice, ==, "Đang phát");
    m.playing = FALSE;
    media_notice_at(&p, m, ready);
    g_assert_true(p.playback.holding);
    media_notice_at(&p, m, ready + 600000);
    g_assert_cmpstr(p.scene.system_notice, ==, "Đã tạm dừng");
    dispatch_notice(&p, ready + 42 * G_USEC_PER_SEC);
    g_assert_cmpuint(p.events.count, ==, 0);
    g_assert_null(p.scene.system_notice);

    radio_notice(ISLAND_RADIO_WIFI, "down", 0, &p);
    radio_notice(ISLAND_RADIO_WIFI, "up", 0, &p);
    g_assert_cmpuint(p.events.count, ==, 0);
    radio_notice(ISLAND_RADIO_BLUETOOTH, "on", 1, &p);
    radio_notice(ISLAND_RADIO_BLUETOOTH, "on", 2, &p);
    radio_notice(ISLAND_RADIO_HEADSET, "75%", 1, &p);
    radio_notice(ISLAND_RADIO_HEADSET, NULL, 1, &p);
    radio_notice(ISLAND_RADIO_BLUETOOTH, "off", 1, &p);
    g_assert_cmpuint(p.events.count, ==, 1);
    g_assert_cmpuint(p.events.items[0].source, ==, 2);
    queue_notice(&p, EVENT_CAPS, "on");
    g_assert_cmpstr(p.scene.system_notice, ==, "on");
    submit_notice(&p, EVENT_TIMER, "Timer A", 1, -1);
    g_assert_cmpstr(p.scene.system_notice, ==, "Timer A");
    submit_notice(&p, EVENT_TIMER, "Timer B", 2, -1);
    queue_notice(&p, EVENT_CAMERA, "Camera");
    g_assert_cmpstr(p.scene.system_notice, ==, "Camera");
    for (int i = 0; i < 200; ++i)
        show_notice(&p, "Brightness", i % 101);
    dispatch_notice(&p, p.notice_until + 60 * G_USEC_PER_SEC);
    g_assert_cmpstr(p.scene.system_notice, ==, "Timer A");
    dispatch_notice(&p, p.notice_until);
    g_assert_cmpstr(p.scene.system_notice, ==, "Timer B");
    dispatch_notice(&p, p.notice_until);
    g_assert_null(p.scene.system_notice);
    g_assert_cmpuint(p.events.count, ==, 0);
    /* Sustained, distinct status events must yield to normal content. */
    gint64 t = island_events_now() + 90 * G_USEC_PER_SEC;
    for (int i = 0; i < 3; ++i) {
        island_events_push(&p.events, &(IslandEvent){.kind = EVENT_PROFILE,
            .brightness = -1, .label = "Profile"}, t);
        dispatch_notice(&p, t);
        g_assert_cmpint(notice_active(&p), ==, i < 2);
        t += 2 * G_USEC_PER_SEC;
    }
    t -= 2 * G_USEC_PER_SEC;
    island_events_push(&p.events, &(IslandEvent){.kind = EVENT_MIC_USE,
        .brightness = -1, .label = "Mic"}, t);
    dispatch_notice(&p, t);
    g_assert_cmpstr(p.scene.system_notice, ==, "Mic");
    dispatch_notice(&p, p.notice_until);
    g_assert_null(p.scene.system_notice);
    g_assert_cmpuint(p.events.count, ==, 0);
    clear_preview(&p);
}

static void test_system_notices(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.target = target_geometry(&p, (IslandMediaSnapshot){0});
    apply_geometry(&p, p.target);
    enter(&p);
    g_assert_cmpuint(p.hover_id, !=, 0);
    show_notice(&p, "Độ sáng", 0);
    g_assert_false(p.expanded);
    g_assert_cmpuint(p.hover_id, ==, 0);
    g_assert_false(p.preview_hover);
    g_assert_true(p.scene.brightness_notice);
    g_assert_cmpint(p.scene.brightness_percent, ==, 0);
    g_assert_cmpfloat(p.target.width, ==, 224);
    show_notice(&p, "Độ sáng", 95);
    g_assert_cmpint(p.scene.brightness_percent, ==, 95);
    radio_notice(ISLAND_RADIO_BLUETOOTH, "Bluetooth", 1, &p);
    radio_notice(ISLAND_RADIO_HEADSET, "Tai nghe · 78%", 1, &p);
    p.notice_until = 0;
    dispatch_notice(&p, island_events_now() + 800000);
    g_assert_cmpstr(p.scene.system_notice, ==, "Bluetooth");
    p.notice_until = 0;
    dispatch_notice(&p, island_events_now() + 900000);
    g_assert_cmpstr(p.scene.system_notice, ==, "Tai nghe · 78%");
    g_assert_false(p.scene.brightness_notice);
    p.notice_until = 0;
    refresh_backends(&p);
    g_assert_null(p.scene.system_notice);
    g_assert_cmpfloat(p.target.width, ==, 192);
    g_assert_false(p.expanded);

    p.drag_kind = DRAG_SEEK;
    radio_notice(ISLAND_RADIO_WIFI, "Wi-Fi", 0, &p);
    g_assert_null(p.scene.system_notice);
    g_assert_cmpint(p.drag_kind, ==, DRAG_SEEK);
    p.drag_kind = DRAG_NONE;
    refresh_backends(&p);
    g_assert_null(p.scene.system_notice);
    dispatch_notice(&p, island_events_now() + G_USEC_PER_SEC);
    g_assert_cmpstr(p.scene.system_notice, ==, "Wi-Fi");
    radio_notice(ISLAND_RADIO_WIFI, "Wi-Fi", 0, &p);
    radio_notice(ISLAND_RADIO_BLUETOOTH, "Bluetooth", 1, &p);
    set_expanded(&p, TRUE);
    g_assert_null(p.scene.system_notice);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "Wi-Fi");
    g_assert_cmpuint(p.events.count, ==, 1);
    show_notice(&p, "Caps Lock · Bật", -1);
    g_assert_null(p.scene.system_notice);
    g_assert_cmpuint(p.events.count, ==, 2);
    p.notice_until = 0;
    dispatch_notice(&p, island_events_now() + 800000);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "Bluetooth");
    p.notice_until = 0;
    refresh_backends(&p);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "Caps Lock · Bật");
    clear_preview(&p);
}

static void test_input_notices(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
#if GTK_CHECK_VERSION(4, 18, 0)
    layout_notice(&p, "US", TRUE);
    g_assert_cmpuint(p.layout_delay, !=, 0);
#endif
    input_method_changed("unikey", &p);
    g_assert_cmpuint(p.layout_delay, ==, 0);
    g_assert_cmpstr(p.scene.system_notice, ==, "VI · UniKey");
    input_method_changed("keyboard-us", &p);
#if GTK_CHECK_VERSION(4, 18, 0)
    layout_notice(&p, "US", TRUE);
    g_assert_cmpuint(p.layout_delay, ==, 0);
#endif
    g_assert_cmpstr(p.scene.system_notice, ==, "EN · US");
    g_assert_cmpuint(p.events.count, ==, 0);
    set_expanded(&p, TRUE);
    input_method_changed("mozc", &p);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "Bộ gõ · mozc");
    p.notice_until = 0;
    refresh_backends(&p);
#if GTK_CHECK_VERSION(4, 18, 0)
    p.last_im_change = 0;
    layout_notice(&p, "French", TRUE);
    fire_timer(&p.layout_delay);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "Phím · French");
    p.notice_until = 0;
    refresh_backends(&p);
#endif
    background_volume(.42, &p);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "Phát nền · 42%");
    radio_notice(ISLAND_RADIO_WIFI_POWER, "Wi-Fi · Bật", 0, &p);
    input_method_changed("unikey", &p);
    input_method_changed("keyboard-us", &p);
    g_assert_cmpuint(p.events.count, ==, 2);
    p.notice_until = 0;
    refresh_backends(&p);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "EN · US");
    p.notice_until = 0;
    refresh_backends(&p);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "Wi-Fi · Bật");
    clear_preview(&p);
}

static void test_camera_leave(void)
{
    for (int camera_large = 0; camera_large <= 1; ++camera_large) {
        Preview p;
        init_preview(&p, MOTION_DYNAMIC);
        p.close_delay_ms = 250;
        p.tools.view.enabled[4] = TRUE;
        island_tools_init(&p.tools, p.area, FALSE);
        p.scene.quick = island_tools_view(&p.tools);
        show_page(&p, PAGE_QUICK);
        p.tools.view.camera_on = TRUE;
        p.tools.view.camera_large = camera_large;
        p.tools.view.frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, 1);
        refresh_backends(&p);
        g_assert_true(sample_spring(&p, p.spring.sampled_at + G_USEC_PER_SEC));
        p.animation_started = 0;
        g_assert_nonnull(p.scene.expanded_notice);
        enter(&p);
        const gint64 start = g_get_monotonic_time();
        pointer_leave(NULL, &p);
        const gint64 deadline = g_source_get_ready_time(find_timer(p.close_id));
        g_assert_cmpint(deadline, >=, start + 250000);
        g_assert_cmpint(deadline, <=, g_get_monotonic_time() + 251000);
        enter(&p);
        g_assert_cmpuint(p.close_id, ==, 0);
        g_assert_true(p.tools.view.camera_on);
        pointer_leave(NULL, &p);
        fire_timer(&p.close_id);
        g_assert_false(p.expanded);
        g_assert_false(p.tools.view.camera_on);
        g_assert_null(p.tools.view.frame);
        refresh_backends(&p);
        g_test_message("closing height=%.0f, compact alert=%s, queued=%u", p.scene.height,
                       p.scene.system_notice ? p.scene.system_notice : "-", p.events.count);
        g_assert_null(p.scene.system_notice);
        g_assert_cmpuint(p.events.count, ==, 1);
        const gint64 closing = p.spring.sampled_at;
        sample_spring(&p, closing + 45000);
        g_assert_cmpfloat(p.scene.height, <, VIEW_HEIGHT);
        g_assert_true(sample_spring(&p, closing + G_USEC_PER_SEC));
        refresh_backends(&p);
        g_assert_cmpstr(p.scene.system_notice, ==, "Camera · Đã tắt");
        g_assert_cmpuint(p.events.count, ==, 0);
        clear_preview(&p);
    }
}

static void test_privacy_reconnect(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    privacy_changed(0, &p);
    privacy_changed(ISLAND_PRIVACY_SCREEN | ISLAND_PRIVACY_MIC, &p);
    g_assert_true(notice_active(&p));
    g_assert_cmpuint(p.events.count, ==, 1);
    privacy_lost(&p);
    g_assert_false(notice_active(&p));
    g_assert_cmpuint(p.events.count, ==, 0);
    g_assert_false(p.privacy_ready);
    privacy_changed(ISLAND_PRIVACY_SCREEN, &p);
    g_assert_false(notice_active(&p));
    privacy_changed(0, &p);
    g_assert_cmpstr(p.scene.system_notice, ==, "Đã dừng chia sẻ");
    privacy_lost(&p);
    p.local_capture = ISLAND_PRIVACY_CAMERA;
    capture_changes(&p, 0, p.local_capture);
    privacy_changed(ISLAND_PRIVACY_CAMERA, &p);
    privacy_lost(&p);
    g_assert_cmpstr(p.scene.system_notice, ==, "Camera · Đang dùng");
    g_assert_cmpuint(p.local_capture, ==, ISLAND_PRIVACY_CAMERA);
    clear_preview(&p);
}

static void test_capture_notices(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    privacy_changed(ISLAND_PRIVACY_SCREEN, &p);
    g_assert_null(p.scene.system_notice);
    privacy_changed(ISLAND_PRIVACY_MIC, &p);
    g_assert_cmpstr(p.scene.system_notice, ==, "Đang dùng mic");
    p.notice_until = 0;
    refresh_backends(&p);
    g_assert_cmpstr(p.scene.system_notice, ==, "Đã dừng chia sẻ");
    p.notice_until = 0;
    refresh_backends(&p);
    set_expanded(&p, TRUE);
    p.tools.view.camera_on = TRUE;
    refresh_backends(&p);
    g_assert_null(p.scene.expanded_notice);
    p.tools.view.frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, 1);
    refresh_backends(&p);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "Camera · Đang dùng");
    g_clear_pointer(&p.tools.view.frame, cairo_surface_destroy);
    p.tools.view.camera_on = FALSE;
    refresh_backends(&p);
    g_assert_cmpuint(p.events.count, ==, 0);
    g_assert_cmpstr(p.scene.expanded_notice, ==, "Camera · Đã tắt");
    set_expanded(&p, FALSE);
    g_assert_cmpstr(p.scene.system_notice, ==, "Camera · Đã tắt");
    p.no_capture_alerts = p.no_sharing_alerts = p.no_camera_alerts = TRUE;
    privacy_changed(ISLAND_PRIVACY_CAMERA | ISLAND_PRIVACY_SCREEN, &p);
    g_assert_cmpuint(p.events.count, ==, 0);
    queue_notice(&p, EVENT_DND, "Không làm phiền · Bật");
    g_assert_cmpuint(p.events.count, ==, 1);
    IslandAudio audio = {.snapshot = {.output_route = 1, .input_route = 1}};
    p.audio = &audio;
    refresh_backends(&p);
    g_assert_cmpuint(p.events.count, ==, 1);
    audio.snapshot.input_route++;
    audio.snapshot.output_route++;
    refresh_backends(&p);
    g_assert_cmpuint(p.events.count, ==, 3);
    clear_preview(&p);
}

static void test_low_battery_notices(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.low_threshold = 20;
    p.no_power_alerts = TRUE;
    p.power = (IslandPower){ .have_online = TRUE, .percent = 21 };
    power_notice(&p, FALSE);
    g_assert_null(p.scene.system_notice);
    p.power.percent = 20;
    power_notice(&p, FALSE);
    g_assert_nonnull(p.scene.system_notice);
    g_assert_true(g_str_has_prefix(p.scene.system_notice, "Pin yếu"));
    p.notice_until = 0;
    refresh_backends(&p);
    p.power.percent = 19;
    power_notice(&p, FALSE);
    g_assert_null(p.scene.system_notice);
    p.power.percent = 5;
    power_notice(&p, FALSE);
    g_assert_true(g_str_has_prefix(p.scene.system_notice, "Pin sắp cạn"));
    p.power.online = TRUE;
    power_notice(&p, TRUE);
    g_assert_null(p.scene.system_notice);
    p.no_low_battery = TRUE;
    p.no_power_alerts = FALSE;
    p.power.online = FALSE;
    power_notice(&p, TRUE);
    g_assert_null(p.scene.system_notice);
    dispatch_notice(&p, island_events_now() + 500000);
    g_assert_nonnull(p.scene.system_notice);
    g_assert_true(g_str_has_prefix(p.scene.system_notice, "Đã rút sạc"));
    clear_preview(&p);
}

static void test_page_transition(void)
{
    const Motion modes[] = {MOTION_QUICK, MOTION_SMOOTH, MOTION_DYNAMIC, MOTION_OFF};
    for (guint i = 0; i < G_N_ELEMENTS(modes); i++) {
        Preview p;
        init_preview(&p, modes[i]);
        set_expanded(&p, TRUE);
        apply_geometry(&p, p.target);
        show_page(&p, PAGE_SHELF);
        apply_geometry(&p, p.target);
        if (modes[i] != MOTION_OFF) {
            const gint64 duration = modes[i] == MOTION_QUICK ? 120000 : 180000;
            g_assert_true(p.scene.page_transition);
            g_assert_cmpint(p.page_started, >, 0);
            sample_page(&p, p.page_started + duration / 4);
            g_assert_cmpfloat(p.scene.page_progress, ==, .25);
            g_assert_false(page_input_ready(&p));
            p.pointer_present = TRUE;
            g_assert_false(scroll_volume(NULL, 0, 1, &p));
            show_page(&p, PAGE_HOME);
            g_assert_cmpint(p.scene.previous_page, ==, PAGE_SHELF);
            g_assert_cmpfloat(p.scene.page_progress, ==, .75);
            g_assert_true(page_input_ready(&p));
            sample_page(&p, p.page_started + duration);
            g_assert_false(p.scene.page_transition);
            g_assert_cmpint(p.page_started, ==, 0);
            show_page(&p, PAGE_SHELF);
            sample_page(&p, p.page_started + duration / 4);
            show_page(&p, PAGE_CALENDAR);
            g_assert_cmpint(p.scene.previous_page, ==, PAGE_HOME);
            g_assert_cmpint(p.scene.page, ==, PAGE_CALENDAR);
            g_assert_cmpfloat(p.scene.page_progress, ==, 0);
            apply_geometry(&p, p.target);
            p.panel.year = 2026;
            p.panel.month = 12;
            double day_x = 0, day_y = 0;
            for (int y = 95; !day_x && y < p.scene.height; y += 4)
                for (int x = 20; x < p.scene.width; x += 4)
                    if (calendar_day_at(&p, p.scene.x + x, p.scene.y + y) == 15) {
                        day_x = p.scene.x + x;
                        day_y = p.scene.y + y;
                        break;
                    }
            g_assert_cmpfloat(day_x, >, 0);
            dispatch_press(day_x, day_y, &p);
            g_assert_cmpuint(p.panel.selected_day, ==, 0);
            set_expanded(&p, FALSE);
            g_assert_false(p.scene.page_transition);
            g_assert_cmpint(p.page_started, ==, 0);
            show_page(&p, PAGE_SHELF); /* Direct opening, not a page turn. */
        }
        g_assert_false(p.scene.page_transition);
        g_assert_cmpfloat(p.scene.page_progress, ==, 1);
        p.no_page_transition = TRUE;
        show_page(&p, PAGE_CALENDAR);
        g_assert_cmpint(p.page_started, ==, 0);
        g_assert_cmpfloat(p.scene.page_progress, ==, 1);
        g_assert_true(page_input_ready(&p));
        p.no_page_transition = FALSE;
        p.panel.drop_active = TRUE;
        show_page(&p, PAGE_SHELF);
        g_assert_false(p.scene.page_transition);
        clear_preview(&p);
    }
}

static void test_page_order(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.scene.quick = &p.tools.view;
    p.scene.notification_center = TRUE;
    const IslandPage default_order[] = {
        PAGE_HOME, PAGE_SHELF, PAGE_CALENDAR, PAGE_NOTIFICATIONS, PAGE_QUICK, PAGE_TIME
    };
    for (guint i = 0; i < G_N_ELEMENTS(default_order); ++i)
        g_assert_cmpint(island_view_page_at(&p.scene, i), ==, default_order[i]);
    g_assert_false(parse_page_order(&p.scene, "quick,shelf"));
    g_assert_false(parse_page_order(&p.scene, "quick,shelf,calendar,home,home"));
    g_assert_false(parse_page_order(&p.scene, "quick,shelf,calendar,home,unknown"));
    g_assert_false(parse_page_order(&p.scene, "quick,shelf,calendar,home,time"));
    g_assert_true(parse_page_order(&p.scene, "calendar,home,quick,notifications,shelf"));
    const IslandPage legacy_order[] = {
        PAGE_CALENDAR, PAGE_HOME, PAGE_QUICK, PAGE_NOTIFICATIONS, PAGE_SHELF, PAGE_TIME
    };
    for (guint i = 0; i < G_N_ELEMENTS(legacy_order); ++i)
        g_assert_cmpint(island_view_page_at(&p.scene, i), ==, legacy_order[i]);
    g_assert_true(parse_page("calendar", &p.default_page));
    open_compact(&p);
    g_assert_cmpint(p.scene.page, ==, PAGE_CALENDAR);
    apply_geometry(&p, p.target);
    p.swipe_x = -60;
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    apply_geometry(&p, p.target);
    int quick = -1, bell = -1, shelf = -1;
    for (int i = 0; i < p.scene.width; i++) {
        const double x = p.scene.x + i, y = p.scene.y + 21;
        if (island_view_quick_hit(&p.scene, x, y))
            quick = i;
        if (island_view_notice_hit(&p.scene, x, y) == 1)
            bell = i;
        if (island_view_shelf_hit(&p.scene, x, y))
            shelf = i;
    }
    g_assert_true(quick > 0 && quick < bell && bell < shelf);
    auto_close_preview(&p);
    open_compact(&p);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME); /* Resume takes priority. */
    apply_geometry(&p, p.target);
    p.scene.notification_center = FALSE;
    finish_swipe(&p, FALSE);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_QUICK);
    p.tools.view.camera_on = TRUE;
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_QUICK);
    p.tools.view.camera_on = FALSE;
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);
    p.scene.time_tools = TRUE;
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_TIME);
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_TIME);
    p.swipe_x = 65;
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_SHELF);
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_QUICK);
    set_expanded(&p, FALSE);
    p.scene.no_calendar = TRUE;
    open_compact(&p);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    set_expanded(&p, FALSE);
    p.default_page = PAGE_QUICK;
    p.tools.view.enabled[5] = TRUE;
    open_compact(&p);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);

    g_assert_true(parse_page_order(&p.scene, "home,time,quick,calendar,notifications,shelf"));
    g_assert_false(parse_page_order(&p.scene, "home,time,quick,calendar,notifications,time"));
    const IslandPage custom_order[] = {
        PAGE_HOME, PAGE_TIME, PAGE_QUICK, PAGE_CALENDAR, PAGE_NOTIFICATIONS, PAGE_SHELF
    };
    for (guint i = 0; i < G_N_ELEMENTS(custom_order); ++i)
        g_assert_cmpint(island_view_page_at(&p.scene, i), ==, custom_order[i]);
    apply_geometry(&p, p.target);
    p.swipe_x = -60;
    finish_swipe(&p, TRUE);
    g_assert_cmpint(p.scene.page, ==, PAGE_TIME);
    clear_preview(&p);
}

static void test_swipe_direction(void)
{
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.scene.time_tools = TRUE;
    island_timer_init(&p.timer, 5, 25, 5);
    island_timer_action(&p.timer, 0, 6, g_get_monotonic_time());
    p.target = target_geometry(&p, (IslandMediaSnapshot){0});
    apply_geometry(&p, p.target);
    g_assert_true(scene_now(&p).timer_running);
    p.swipe_x = 80;
    p.swipe_y = 55;
    finish_swipe(&p, TRUE);
    g_assert_false(p.expanded);
    p.swipe_x = 0;
    finish_swipe(&p, FALSE);
    g_assert_false(p.expanded);
    finish_swipe(&p, TRUE);
    g_assert_true(p.expanded);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    g_assert_true(scene_now(&p).timer_running);
    p.swipe_y = -55;
    finish_swipe(&p, TRUE);
    g_assert_false(p.expanded);
    clear_preview(&p);
}

static void test_camera_controls(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.scene.no_calendar = TRUE;
    IslandQuick *q = &p.tools.view;
    q->metrics = METRICS_ALL;
    island_tools_init(&p.tools, p.area, FALSE);
    p.scene.quick = island_tools_view(&p.tools);
    p.scene.page = PAGE_QUICK;
    p.expanded = TRUE;
    Geometry before = target_geometry(&p, (IslandMediaSnapshot){0});
    q->enabled[4] = TRUE;
    g_assert_cmpfloat(target_geometry(&p, (IslandMediaSnapshot){0}).height, ==, before.height);
    g_assert_cmpint(viewport_height(&p.scene), >=, ISLAND_CALENDAR_HEIGHT);
    /* No device or output files: use a synthetic frame, and only arm
     * a delayed shutter with no video source running to trigger it. */
    q->camera_on = TRUE;
    q->frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 640, 360);
    g_assert_cmpfloat(target_geometry(&p, (IslandMediaSnapshot){0}).height, ==, VIEW_HEIGHT);
    island_tools_action(&p.tools, QUICK_ENLARGE);
    g_assert_cmpfloat(target_geometry(&p, (IslandMediaSnapshot){0}).height, ==, ISLAND_CALENDAR_HEIGHT);
    island_tools_action(&p.tools, QUICK_MIRROR);
    g_assert_true(q->camera_mirror);
    q->camera_delay = 3;
    island_tools_action(&p.tools, QUICK_SHUTTER);
    g_assert_cmpint(q->countdown, ==, 0);
    q->camera_capture = TRUE;
    q->video_enabled = TRUE;
    island_tools_action(&p.tools, QUICK_MODE);
    g_assert_true(q->video_mode);
    g_assert_false(q->video_mic);
    island_tools_action(&p.tools, QUICK_VIDEO_MIC);
    island_tools_action(&p.tools, QUICK_QUALITY);
    g_assert_cmpint(q->video_height, ==, 1080);
    island_tools_action(&p.tools, QUICK_SHUTTER);
    g_assert_cmpint(q->countdown, ==, 3);
    island_tools_action(&p.tools, QUICK_VIDEO_MIC);
    island_tools_action(&p.tools, QUICK_MODE);
    g_assert_true(q->video_mode && q->video_mic);
    island_tools_action(&p.tools, QUICK_SHUTTER);
    g_assert_cmpint(q->countdown, ==, 0);
    island_tools_action(&p.tools, QUICK_MODE);
    g_assert_false(q->video_mode);
    for (int i = 0; i < 3; i++) {
        int delay = q->camera_delay;
        g_assert_cmpint(delay, ==, i == 0 ? 3 : i == 1 ? 5 : 10);
        island_tools_action(&p.tools, QUICK_SHUTTER);
        g_assert_cmpint(q->countdown, ==, delay);
        island_tools_action(&p.tools, QUICK_DELAY);
        g_assert_cmpint(q->camera_delay, ==, delay);
        island_tools_action(&p.tools, QUICK_SHUTTER);
        g_assert_cmpint(p.tools.shutter_deadline, ==, 0);
        island_tools_action(&p.tools, QUICK_DELAY);
    }
    g_assert_cmpint(q->camera_delay, ==, 0);
    island_tools_action(&p.tools, QUICK_DELAY);
    island_tools_action(&p.tools, QUICK_SHUTTER);
    g_assert_cmpint(q->countdown, ==, 3);
    set_expanded(&p, FALSE);
    g_assert_null(q->frame);
    g_assert_null(p.tools.photo);
    g_assert_false(q->camera_on);
    g_assert_false(q->video_mic);
    g_assert_cmpint(q->countdown, ==, 0);
    g_assert_cmpint(p.tools.shutter_deadline, ==, 0);
    clear_preview(&p);
}

static void test_reload_camera(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    island_tools_init(&p.tools, p.area, FALSE);
    IslandQuick *q = &p.tools.view;
    g_assert_null(p.scene.quick);
    g_assert_false(island_tools_photo_pending(&p.tools));

#define CAMERA_RELOAD_BASE "orbit", "--motion=off", "--no-calendar", "--no-system-metrics", \
    "--no-quick-wifi", "--no-quick-bluetooth", "--no-quick-mic"
#define CAMERA_RELOAD_VIDEO "--webcam", "--webcam-mirror", "--webcam-large", \
    "--no-webcam-capture", "--webcam-mic", "--webcam-quality=1080"
    char *initial[] = {CAMERA_RELOAD_BASE, CAMERA_RELOAD_VIDEO, "--webcam-delay=3", NULL};
    char *unrelated[] = {CAMERA_RELOAD_BASE, CAMERA_RELOAD_VIDEO, "--webcam-delay=3", "--offset-y=49", NULL};
    char *delay[] = {CAMERA_RELOAD_BASE, CAMERA_RELOAD_VIDEO, "--webcam-delay=10", NULL};
    char *photo[] = {CAMERA_RELOAD_BASE, "--webcam", "--no-webcam-video", "--webcam-quality=480", NULL};
    char *invalid[] = {CAMERA_RELOAD_BASE, "--webcam", "--webcam-quality=500", NULL};
    char *disabled[] = {CAMERA_RELOAD_BASE, NULL};
#undef CAMERA_RELOAD_VIDEO
#undef CAMERA_RELOAD_BASE
    PolicyReload reload = {.args = initial};
    p.reload = reload_policy;
    p.reload_data = &reload;
    gboolean expanded;
    OrbitApplyResult result;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_CONFIRMED);
    g_assert_true(p.scene.quick == q);
    g_assert_true(q->enabled[4] && q->camera_mirror && q->camera_large && q->video_mic);
    g_assert_true(q->video_mode && q->video_enabled);
    g_assert_false(q->camera_capture);
    g_assert_cmpint(q->video_height, ==, 1080);
    g_assert_cmpint(q->camera_delay, ==, 3);
    g_assert_null(p.tools.camera);
    g_assert_cmpuint(p.tools.video, ==, 0);
    show_page(&p, PAGE_QUICK);

    /* Exercise session controls with a fake preview, never a real device. */
    q->camera_on = TRUE;
    q->frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 2, 2);
    island_tools_action(&p.tools, QUICK_MIRROR);
    island_tools_action(&p.tools, QUICK_ENLARGE);
    island_tools_action(&p.tools, QUICK_QUALITY);
    island_tools_action(&p.tools, QUICK_DELAY);
    reload.args = disabled;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_BUSY);
    g_assert_true(q->camera_on && q->enabled[4]);
    island_tools_action(&p.tools, 4);
    g_assert_false(q->camera_on);
    q->finalizing = TRUE;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(result, ==, ORBIT_APPLY_BUSY);
    q->finalizing = FALSE;

    reload.args = unrelated;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(p.scene.page, ==, PAGE_QUICK);
    g_assert_false(q->camera_mirror || q->camera_large);
    g_assert_cmpint(q->video_height, ==, 480);
    g_assert_cmpint(q->camera_delay, ==, 5);
    reload.args = delay;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_false(q->camera_mirror || q->camera_large);
    g_assert_cmpint(q->video_height, ==, 480);
    g_assert_cmpint(q->camera_delay, ==, 10);
    reload.args = invalid;
    g_assert_nonnull(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_cmpint(q->camera_delay, ==, 10);
    reload.args = photo;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_true(q->enabled[4] && q->camera_capture);
    g_assert_false(q->video_enabled || q->video_mode || q->video_mic);
    g_assert_false(p.tools.camera_settings.video_mic);
    g_assert_cmpint(q->camera_delay, ==, 0);

    g_autofree char *pid1 = NULL;
    g_file_get_contents("/proc/1/comm", &pid1, NULL, NULL);
    const char *home = g_get_home_dir();
    const char *pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    if (g_strcmp0(pid1, "bwrap\n") == 0 &&
        (g_str_equal(home, "/tmp/home") || g_str_has_prefix(home, "/tmp/home/")) &&
        (!pictures || !*pictures || g_str_equal(home, pictures) ||
         g_str_has_prefix(pictures, "/tmp/home/"))) {
        q->camera_on = TRUE;
        q->frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 2, 2);
        island_tools_action(&p.tools, QUICK_SHUTTER);
        g_assert_true(q->photo_busy);
        g_assert_true(island_tools_photo_pending(&p.tools));
        island_tools_action(&p.tools, 4);
        g_assert_false(q->photo_busy || q->camera_on);
        g_assert_null(p.tools.photo);
        g_assert_true(island_tools_photo_pending(&p.tools));
        q->status = "Unrelated";
        const gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        while (island_tools_photo_pending(&p.tools) && g_get_monotonic_time() < deadline) {
            g_main_context_iteration(NULL, FALSE);
            g_usleep(1000);
        }
        g_assert_false(island_tools_photo_pending(&p.tools));
        g_assert_cmpstr(q->status, ==, "Unrelated");
    } else {
        g_test_message("Detached photo save requires the private home sandbox");
    }

    reload.args = disabled;
    g_assert_null(control_command(ORBIT_RELOAD, &expanded, &result, NULL, &p));
    g_assert_false(q->enabled[4]);
    g_assert_null(p.scene.quick);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    g_assert_null(p.tools.camera);
    g_assert_cmpuint(p.tools.video, ==, 0);
    clear_preview(&p);
}

static void test_quick_dnd(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.tools.area = p.area;
    p.tools.view.enabled[3] = TRUE;
    p.tools.view.state[3] = 0;
    island_tools_open(&p.tools);
    g_assert_null(p.tools.controls);
    g_assert_cmpuint(p.tools.refresh, ==, 0);
    island_tools_action(&p.tools, 3);
    g_assert_cmpint(p.tools.view.state[3], ==, 1);
    g_assert_false(alert_allowed(&p, ALERT_APPS));
    g_assert_true(alert_allowed(&p, ALERT_TIMER));
    island_tools_close(&p.tools);
    island_tools_open(&p.tools);
    g_assert_false(alert_allowed(&p, ALERT_APPS));
    p.focus = ISLAND_FOCUS_GAME;
    p.game_allow = ALERT_APPS;
    g_assert_false(alert_allowed(&p, ALERT_APPS));
    p.game_allow = 0;
    island_tools_action(&p.tools, 3);
    g_assert_cmpint(p.tools.view.state[3], ==, 0);
    g_assert_false(alert_allowed(&p, ALERT_APPS));
    p.focus = ISLAND_FOCUS_NORMAL;
    g_assert_true(alert_allowed(&p, ALERT_APPS));
    g_assert_null(p.tools.controls);
    clear_preview(&p);
}

static void test_quick_tools(void)
{
    Preview p;
    init_preview(&p, MOTION_OFF);
    p.scene.notification_center = TRUE;
    p.scene.time_tools = TRUE;
    const IslandFavoriteIds invalid = island_tools_parse_favorites("/tmp/invalid.desktop,not-an-id");
    g_assert_cmpstr(invalid.values[0], ==, "");
    g_assert_cmpstr(invalid.values[1], ==, "");
    island_tools_init(&p.tools, p.area, FALSE);
    g_assert_null(island_tools_view(&p.tools));
    show_page(&p, PAGE_QUICK);
    g_assert_false(p.expanded);
    island_tools_init(&p.tools, p.area, TRUE);
    p.scene.quick = island_tools_view(&p.tools);
    p.tools.history.items[0] = g_strdup("fixture");
    set_expanded(&p, TRUE);
    apply_geometry(&p, p.target);
    IslandScene s = scene_now(&p);
    for (int x = 0; x < s.width; x++)
        if (island_view_quick_hit(&s, s.x + x, s.y + 20)) {
            dispatch_press(s.x + x, s.y + 20, &p);
            break;
        }
    g_assert_cmpint(p.scene.page, ==, PAGE_QUICK);
    g_assert_null(p.tools.controls);
    g_assert_null(p.tools.camera);
    g_assert_null(p.tools.history.pending);
    g_assert_cmpstr(p.tools.view.history[0], ==, "fixture");
    p.tools.history.items[1] = g_strdup("second");
    p.tools.history.items[2] = g_strdup("third");
    island_tools_action(&p.tools, 14);
    g_assert_cmpstr(p.tools.view.history[0], ==, "fixture");
    g_assert_cmpstr(p.tools.view.history[1], ==, "third");
    g_assert_null(p.tools.view.history[2]);
    apply_geometry(&p, p.target);
    s = scene_now(&p);
    for (int x = 0; x < s.width; x++) {
        IslandPage page;
        if (island_view_nav_hit(&s, s.x + x, s.y + 20, &page) && page == PAGE_HOME) {
            dispatch_press(s.x + x, s.y + 20, &p);
            break;
        }
    }
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    g_assert_null(p.tools.view.history[0]);
    show_page(&p, PAGE_QUICK);
    island_tools_action(&p.tools, 6);
    g_assert_null(p.tools.history.items[0]);
    set_expanded(&p, FALSE);
    p.resume_page = PAGE_QUICK;
    open_compact(&p);
    g_assert_cmpint(p.scene.page, ==, PAGE_HOME);
    clear_preview(&p);
}

static void soak_iterate(void)
{
    if (!g_main_context_iteration(NULL, FALSE))
        g_usleep(1000);
}

static void soak_wait_idle(const Preview *p, IslandPage page)
{
    const gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (p->tick_id && g_get_monotonic_time() < deadline)
        soak_iterate();
    g_assert_cmpuint(p->tick_id, ==, 0);
    g_assert_cmpint(p->scene.page, ==, page);
    g_assert_false(p->scene.page_transition);
    g_assert_cmpfloat(p->scene.page_progress, ==, 1);
    g_assert_cmpint(p->page_started, ==, 0);
    g_assert_cmpint(p->month_started, ==, 0);
    g_assert_cmpint(p->animation_started, ==, 0);
}

static void soak_reverse_calendar(Preview *p)
{
    show_page(p, PAGE_CALENDAR);
    const gint64 deadline = g_get_monotonic_time() + G_USEC_PER_SEC;
    while (p->scene.page_progress < .25 && g_get_monotonic_time() < deadline)
        soak_iterate();
    /* Reverse the first frame at or beyond a quarter turn, not a synthetic tick. */
    const double progress = p->scene.page_progress;
    g_assert_cmpfloat(progress, >=, .25);
    g_assert_cmpfloat(progress, <, 1);
    g_assert_true(p->scene.page_transition);
    g_assert_cmpint(p->scene.previous_page, ==, PAGE_HOME);
    const double width = p->scene.width, height = p->scene.height;
    const double velocity = p->spring.height.velocity;
    show_page(p, PAGE_HOME);
    g_assert_true(p->scene.page_transition);
    g_assert_cmpint(p->scene.previous_page, ==, PAGE_CALENDAR);
    g_assert_cmpfloat_with_epsilon(p->scene.page_progress + progress, 1, 1e-9);
    g_assert_cmpfloat(p->scene.width, ==, width);
    g_assert_cmpfloat(p->scene.height, ==, height);
    g_assert_cmpfloat(p->spring.height.velocity, ==, velocity);
    soak_wait_idle(p, PAGE_HOME);
}

static void test_soak(void)
{
    GdkDisplay *display = gdk_display_get_default();
    /* The isolated runners use an explicitly named socket, never an inherited FD. */
    const char *wayland = g_getenv("WAYLAND_DISPLAY");
    if (g_strcmp0(wayland, "orbit-test") ||
        g_strcmp0(wayland, g_getenv("ISLAND_TEST_DISPLAY")) || g_getenv("WAYLAND_SOCKET") ||
        !GDK_IS_WAYLAND_DISPLAY(display) || g_strcmp0(wayland, gdk_display_get_name(display)) ||
        !gtk_layer_is_supported()) {
        g_test_skip("Requires the private orbit-test Wayland display with layer-shell");
        return;
    }

    const guint cycles = 60;
    Preview p;
    init_preview(&p, MOTION_DYNAMIC);
    p.close_delay_ms = 30000;
    p.scene.notification_center = TRUE;
    p.scene.quick = &p.tools.view;
    p.panel.year = 2026;
    p.panel.month = 12;
    p.target = target_geometry(&p, (IslandMediaSnapshot){0});
    apply_geometry(&p, p.target);

    g_object_unref(p.area);
    IslandCanvas *canvas = g_object_ref_sink(g_object_new(island_canvas_get_type(), NULL));
    canvas->preview = &p;
    p.area = p.tools.area = GTK_WIDGET(canvas);
    p.window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_default_size(p.window, viewport_width(&p.scene), viewport_height(&p.scene));
    gtk_layer_init_for_window(p.window);
    gtk_layer_set_namespace(p.window, "orbit-interaction-soak");
    gtk_layer_set_anchor(p.window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_window_set_child(p.window, p.area);
    g_signal_connect(p.window, "realize", G_CALLBACK(realized), &p);
    gtk_window_present(p.window);
    const gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (!gtk_widget_get_mapped(p.area) && g_get_monotonic_time() < deadline)
        soak_iterate();
    g_assert_true(gtk_widget_get_mapped(p.area));
    g_assert_nonnull(p.input_region);

    g_test_message("Starting %u Orbit cycles", cycles);
    IslandMediaSnapshot playback = {.has_player = TRUE};
    media_notice(&p, playback);
    for (guint cycle = 0; cycle < cycles; ++cycle) {
        open_compact(&p);
        g_assert_true(p.expanded);
        soak_wait_idle(&p, PAGE_HOME);
        soak_reverse_calendar(&p);

        show_page(&p, PAGE_SHELF);
        soak_wait_idle(&p, PAGE_SHELF);
        show_page(&p, PAGE_CALENDAR);
        soak_wait_idle(&p, PAGE_CALENDAR);
        dispatch_press(p.scene.x + p.scene.width - 48, 64, &p);
        g_assert_cmpint(p.panel.slide_direction, ==, 1);
        g_assert_cmpuint(p.panel.previous_year, ==, 2026);
        g_assert_cmpuint(p.panel.previous_month, ==, 12);
        soak_wait_idle(&p, PAGE_CALENDAR);
        g_assert_cmpfloat(p.panel.slide_progress, ==, 1);
        p.panel.year = 2026;
        p.panel.month = 12;

        show_page(&p, PAGE_NOTIFICATIONS);
        soak_wait_idle(&p, PAGE_NOTIFICATIONS);
        show_page(&p, PAGE_QUICK);
        soak_wait_idle(&p, PAGE_QUICK);
        show_page(&p, PAGE_HOME);
        soak_wait_idle(&p, PAGE_HOME);
        g_assert_true(key_pressed(NULL, GDK_KEY_Escape, 0, 0, &p));
        g_assert_false(p.expanded);
        soak_wait_idle(&p, PAGE_HOME);
        g_assert_cmpfloat(p.scene.expansion, ==, 0);
        g_assert_false(cairo_region_is_empty(p.input_region));
        cairo_region_t *normal_input = cairo_region_reference(p.input_region);

        const IslandFocus focus = cycle % 2 ? ISLAND_FOCUS_GAME : ISLAND_FOCUS_FULLSCREEN;
        apply_focus(&p, focus);
        g_assert_cmpint(p.focus, ==, focus);
        g_assert_true(cairo_region_is_empty(p.input_region));
        for (guint i = 0; i < 1000; ++i) {
            playback.playing = !playback.playing;
            media_notice(&p, playback);
            g_assert_cmpuint(p.events.count, ==, 0);
            g_assert_false(notice_active(&p));
        }
        g_assert_cmpint(p.playback_command_until, ==, 0);
        g_assert_null(p.notice_window);
        apply_focus(&p, ISLAND_FOCUS_NORMAL);
        g_assert_cmpint(p.focus, ==, ISLAND_FOCUS_NORMAL);
        g_assert_true(cairo_region_equal(normal_input, p.input_region));
        cairo_region_destroy(normal_input);
        soak_wait_idle(&p, PAGE_HOME);
    }
    g_test_message("Completed %u Orbit cycles", cycles);
    gtk_window_destroy(p.window);
    cairo_region_destroy(p.input_region);
    clear_preview(&p);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    gdk_set_allowed_backends("wayland");
    gtk_init();
    g_test_add_func("/interaction/quick-tools", test_quick_tools);
    g_test_add_func("/interaction/quick-dnd", test_quick_dnd);
    g_test_add_func("/interaction/camera-controls", test_camera_controls);
    g_test_add_func("/interaction/dynamic-hover", test_dynamic_hover);
    g_test_add_func("/interaction/control-command", test_control_command);
    g_test_add_func("/interaction/control-reload", test_control_reload);
    g_test_add_func("/interaction/reload-validation", test_reload_validation);
    g_test_add_func("/interaction/live-settings", test_live_settings);
    g_test_add_func("/interaction/hot/policy", test_reload_policy);
    g_test_add_func("/interaction/hot/session-guards", test_reload_session_guards);
    g_test_add_func("/interaction/hot/tools", test_reload_tools);
    g_test_add_func("/interaction/hot/camera", test_reload_camera);
    g_test_add_func("/interaction/hot/media-calendar", test_reload_media_calendar);
    g_test_add_func("/interaction/hot/sensors", test_reload_sensors);
    g_test_add_func("/interaction/hot/output-settings", test_reload_output_settings);
#ifdef ORBIT_RUST_ENTRY
    g_test_add_func("/interaction/smart-display", test_smart_display);
    g_test_add_func("/interaction/performance-metrics", test_performance_metrics);
    g_test_add_func("/interaction/compact-preferences", test_compact_preferences);
#endif
    g_test_add_func("/interaction/hover-recovery", test_hover_recovery);
    g_test_add_func("/interaction/closing", test_closing);
    g_test_add_func("/interaction/drag", test_drag);
    g_test_add_func("/interaction/escape", test_escape);
    g_test_add_func("/interaction/other-modes", test_other_modes);
    g_test_add_func("/interaction/compact-scroll", test_compact_scroll);
    g_test_add_func("/interaction/hover-options", test_hover_options);
    g_test_add_func("/interaction/volume-options", test_volume_options);
    g_test_add_func("/interaction/panel-navigation", test_panel_navigation);
    g_test_add_func("/interaction/calendar-selection", test_calendar_selection);
    g_test_add_func("/interaction/calendar-height", test_calendar_height);
    g_test_add_func("/interaction/app-notifications", test_app_notifications);
    g_test_add_func("/interaction/extended-osd", test_extended_osd);
    g_test_add_func("/interaction/notification-center", test_notification_center);
    g_test_add_func("/interaction/notification-actions", test_notification_actions);
    g_test_add_func("/interaction/notification-launch-result", test_notification_launch_result);
    g_test_add_func("/interaction/quick-shortcut", test_quick_shortcut);
    g_test_add_func("/interaction/expanded-clock", test_expanded_clock);
    g_test_add_func("/interaction/calendar-events", test_calendar_events);
    g_test_add_func("/interaction/file-transfer", test_file_transfer);
    g_test_add_func("/interaction/shelf-edge", test_shelf_edge);
    g_test_add_func("/interaction/shelf-text", test_shelf_text);
    g_test_add_func("/interaction/shelf-import", test_shelf_import);
    g_test_add_func("/interaction/shelf-multiple", test_shelf_multiple);
    g_test_add_func("/interaction/shelf-previews", test_shelf_previews);
    g_test_add_func("/interaction/shelf-restart", test_shelf_restart);
    g_test_add_func("/interaction/orbit-pages", test_orbit_pages);
    g_test_add_func("/interaction/system-notices", test_system_notices);
    g_test_add_func("/interaction/notice-burst", test_notice_burst);
    g_test_add_func("/interaction/output-policy", test_output_policy);
    g_test_add_func("/interaction/auto-hide", test_auto_hide);
    g_test_add_func("/interaction/privacy-reconnect", test_privacy_reconnect);
    g_test_add_func("/interaction/media-invalidation", test_media_invalidation);
    g_test_add_func("/interaction/media-gaps", test_media_gaps);
    g_test_add_func("/interaction/paint-bounds", test_paint_bounds);
    if (g_getenv("ISLAND_TEST_TWO_OUTPUTS")) {
        g_test_add_func("/interaction/output-handoff", test_output_handoff);
        g_test_add_func("/interaction/hot/output-topology", test_reload_output_topology);
    }
    g_test_add_func("/interaction/capture-notices", test_capture_notices);
    g_test_add_func("/interaction/camera-leave", test_camera_leave);
    g_test_add_func("/interaction/input-notices", test_input_notices);
    g_test_add_func("/interaction/fullscreen-alerts", test_fullscreen_alerts);
    g_test_add_func("/interaction/cover-transition", test_cover_transition);
    g_test_add_func("/interaction/source-list", test_source_list);
    g_test_add_func("/interaction/time-tools", test_time_tools);
    g_test_add_func("/interaction/context-timer", test_context_timer);
    g_test_add_func("/interaction/context-hidden-timer", test_context_hidden_timer);
    g_test_add_func("/interaction/context-app-banner", test_context_app_banner);
    g_test_add_func("/interaction/context-hud", test_context_hud);
    g_test_add_func("/interaction/resume-pages", test_resume_pages);
    g_test_add_func("/interaction/resume-fallback", test_resume_fallback);
    g_test_add_func("/interaction/offline-holidays", test_offline_holidays);
    g_test_add_func("/interaction/brightness-control", test_brightness_control);
    g_test_add_func("/interaction/auto-sliders", test_auto_sliders);
    g_test_add_func("/interaction/ui-scale", test_ui_scale);
    g_test_add_func("/interaction/button-hover", test_button_hover);
    g_test_add_func("/interaction/low-battery", test_low_battery_notices);
    g_test_add_func("/interaction/swipe-direction", test_swipe_direction);
    g_test_add_func("/interaction/page-order", test_page_order);
    g_test_add_func("/interaction/page-transition", test_page_transition);
    if (g_strcmp0(g_getenv("ISLAND_TEST_SOAK"), "1") == 0)
        g_test_add_func("/interaction/soak", test_soak);
    return g_test_run();
}
