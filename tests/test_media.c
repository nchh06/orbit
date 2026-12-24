#include "island_media.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <unistd.h>

#define ROOT_IFACE "org.mpris.MediaPlayer2"
#define PLAYER_IFACE ROOT_IFACE ".Player"
#define PLAYER_PATH "/org/mpris/MediaPlayer2"
#define PROPERTIES_IFACE "org.freedesktop.DBus.Properties"
#define NO_TRACK PLAYER_PATH "/TrackList/NoTrack"
#define TRACK_LENGTH G_GINT64_CONSTANT(120000000)

static const char xml[] =
    "<node><interface name='" PLAYER_IFACE "'>"
    "<method name='Play'/><method name='Pause'/>"
    "<method name='Next'/><method name='Previous'/>"
    "<method name='SetPosition'><arg type='o' direction='in'/>"
    "<arg type='x' direction='in'/></method>"
    "<signal name='Seeked'><arg type='x'/></signal>"
    "<property name='PlaybackStatus' type='s' access='read'/>"
    "<property name='Volume' type='d' access='read'/>"
    "<property name='Metadata' type='a{sv}' access='read'/>"
    "<property name='Position' type='x' access='read'/>"
    "<property name='CanControl' type='b' access='read'/>"
    "<property name='CanPlay' type='b' access='read'/>"
    "<property name='CanPause' type='b' access='read'/>"
    "<property name='CanGoNext' type='b' access='read'/>"
    "<property name='CanGoPrevious' type='b' access='read'/>"
    "<property name='CanSeek' type='b' access='read'/>"
    "<property name='Shuffle' type='b' access='readwrite'/>"
    "<property name='LoopStatus' type='s' access='readwrite'/>"
    "</interface><interface name='" ROOT_IFACE "'>"
    "<method name='Raise'/>"
    "<property name='DesktopEntry' type='s' access='read'/>"
    "<property name='Identity' type='s' access='read'/>"
    "<property name='CanRaise' type='b' access='read'/>"
    "</interface></node>";

typedef struct {
    GDBusConnection *bus;
    guint registration, root_registration;
    const char *name, *status, *title, *track_id, *art_url, *desktop_entry;
    const char *identity, *loop_status;
    gboolean can_seek, bad_art_type, hold_root, can_raise, no_control, has_shuffle, shuffle;
    GDBusMethodInvocation *root_call;
    gint64 position;
    double volume;
    guint play_calls, pause_calls, seek_calls, next_calls, previous_calls;
    guint raise_calls, shuffle_calls, loop_calls;
    guint status_reads;
} MockPlayer;

static GVariant *metadata(const MockPlayer *mock)
{
    const char *artists[] = {" A\t ", " B\nBand ", NULL};
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&builder, "{sv}", "mpris:trackid",
                          g_variant_new_object_path(mock->track_id));
    g_variant_builder_add(&builder, "{sv}", "mpris:length",
                          g_variant_new_int64(TRACK_LENGTH));
    g_variant_builder_add(&builder, "{sv}", "xesam:title",
                          g_variant_new_string(mock->title));
    g_variant_builder_add(&builder, "{sv}", "xesam:artist",
                          g_variant_new_strv(artists, -1));
    g_variant_builder_add(&builder, "{sv}", "xesam:url",
                          g_variant_new_string("file:///mock/media.ogg"));
    if (mock->bad_art_type)
        g_variant_builder_add(&builder, "{sv}", "mpris:artUrl",
                              g_variant_new_object_path("/mock/not_a_string"));
    else if (mock->art_url)
        g_variant_builder_add(&builder, "{sv}", "mpris:artUrl",
                              g_variant_new_string(mock->art_url));
    return g_variant_builder_end(&builder);
}

static void emit(MockPlayer *mock, const char *interface, const char *signal, GVariant *parameters)
{
    g_autoptr(GError) error = NULL;
    g_assert_true(g_dbus_connection_emit_signal(mock->bus, NULL, PLAYER_PATH,
        interface, signal, parameters, &error));
    g_assert_no_error(error);
}

static void emit_interface_property(MockPlayer *mock, const char *iface,
                                    const char *key, GVariant *value)
{
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&builder, "{sv}", key, value);
    emit(mock, PROPERTIES_IFACE, "PropertiesChanged",
         g_variant_new("(s@a{sv}@as)", iface, g_variant_builder_end(&builder),
                        g_variant_new_strv(NULL, 0)));
}

static void emit_property(MockPlayer *mock, const char *key, GVariant *value)
{
    emit_interface_property(mock, PLAYER_IFACE, key, value);
}

static void update_status(MockPlayer *mock, const char *status)
{
    mock->status = status;
    emit_property(mock, "PlaybackStatus", g_variant_new_string(status));
}

static void update_volume(MockPlayer *mock, double volume)
{
    mock->volume = volume;
    emit_property(mock, "Volume", g_variant_new_double(volume));
}

static GVariant *get_property(GDBusConnection *connection, const char *sender,
                              const char *path, const char *interface,
                              const char *property, GError **error, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    MockPlayer *mock = data;
    if (g_str_equal(property, "Volume"))
        return g_variant_new_double(mock->volume);
    if (g_str_equal(property, "PlaybackStatus")) {
        mock->status_reads++;
        return g_variant_new_string(mock->status);
    }
    if (g_str_equal(property, "Metadata"))
        return metadata(mock);
    if (g_str_equal(property, "Position"))
        return g_variant_new_int64(mock->position);
    if (g_str_equal(property, "CanSeek"))
        return g_variant_new_boolean(mock->can_seek);
    if (g_str_equal(property, "CanControl"))
        return g_variant_new_boolean(!mock->no_control);
    if (g_str_equal(property, "Shuffle")) {
        if (mock->has_shuffle)
            return g_variant_new_boolean(mock->shuffle);
    } else if (g_str_equal(property, "LoopStatus")) {
        if (mock->loop_status)
            return g_variant_new_string(mock->loop_status);
    } else {
        return g_variant_new_boolean(TRUE);
    }
    g_set_error_literal(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "Unsupported");
    return NULL;
}

static gboolean set_property(GDBusConnection *connection, const char *sender,
                             const char *path, const char *interface,
                             const char *property, GVariant *value, GError **error,
                             gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)error;
    MockPlayer *mock = data;
    g_assert_false(mock->no_control);
    if (g_str_equal(property, "Shuffle")) {
        g_assert_true(mock->has_shuffle);
        mock->shuffle = g_variant_get_boolean(value);
        mock->shuffle_calls++;
    } else {
        g_assert_cmpstr(property, ==, "LoopStatus");
        g_assert_nonnull(mock->loop_status);
        const char *mode = g_variant_get_string(value, NULL);
        mock->loop_status = g_intern_string(mode);
        mock->loop_calls++;
    }
    emit_property(mock, property, value);
    return TRUE;
}

static void method_call(GDBusConnection *connection, const char *sender,
                        const char *path, const char *interface, const char *method,
                        GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    MockPlayer *mock = data;
    g_assert_true(g_dbus_message_get_flags(g_dbus_method_invocation_get_message(invocation))
                  & G_DBUS_MESSAGE_FLAGS_NO_AUTO_START);
    if (g_str_equal(method, "Pause")) {
        mock->pause_calls++;
        update_status(mock, "Paused");
    } else if (g_str_equal(method, "Play")) {
        mock->play_calls++;
        update_status(mock, "Playing");
    } else if (g_str_equal(method, "Next")) {
        mock->next_calls++;
    } else if (g_str_equal(method, "Previous")) {
        mock->previous_calls++;
    } else if (g_str_equal(method, "SetPosition")) {
        const char *track_id;
        g_variant_get(parameters, "(&ox)", &track_id, &mock->position);
        g_assert_cmpstr(track_id, ==, mock->track_id);
        mock->seek_calls++;
        emit(mock, PLAYER_IFACE, "Seeked", g_variant_new("(x)", mock->position));
    } else {
        g_assert_not_reached();
    }
    g_dbus_method_invocation_return_value(invocation, NULL);
}

static void reply_root(MockPlayer *mock)
{
    g_assert_nonnull(mock->root_call);
    GVariantBuilder properties;
    g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
    if (mock->desktop_entry)
        g_variant_builder_add(&properties, "{sv}", "DesktopEntry",
                              g_variant_new_string(mock->desktop_entry));
    if (mock->identity)
        g_variant_builder_add(&properties, "{sv}", "Identity", g_variant_new_string(mock->identity));
    g_variant_builder_add(&properties, "{sv}", "CanRaise", g_variant_new_boolean(mock->can_raise));
    g_dbus_method_invocation_return_value(g_steal_pointer(&mock->root_call),
                                         g_variant_new("(a{sv})", &properties));
}

static void root_get(GDBusConnection *connection, const char *sender,
                     const char *path, const char *interface, const char *method,
                     GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    MockPlayer *mock = data;
    if (g_str_equal(interface, ROOT_IFACE)) {
        g_assert_cmpstr(method, ==, "Raise");
        g_assert_true(mock->can_raise);
        g_assert_true(g_dbus_message_get_flags(g_dbus_method_invocation_get_message(invocation))
                      & G_DBUS_MESSAGE_FLAGS_NO_AUTO_START);
        mock->raise_calls++;
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    g_assert_cmpstr(interface, ==, PROPERTIES_IFACE);
    g_assert_cmpstr(method, ==, "GetAll");
    const char *target;
    g_variant_get(parameters, "(&s)", &target);
    g_assert_cmpstr(target, ==, ROOT_IFACE);
    g_assert_null(mock->root_call);
    mock->root_call = invocation;
    if (!mock->hold_root)
        reply_root(mock);
}

static void start_player(MockPlayer *mock, const char *address, GDBusNodeInfo *info)
{
    static const GDBusInterfaceVTable vtable = {
        .method_call = method_call,
        .get_property = get_property,
        .set_property = set_property,
    };
    static const GDBusInterfaceVTable root_vtable = { .method_call = root_get };
    g_autoptr(GError) error = NULL;
    mock->bus = g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(mock->bus);
    mock->registration = g_dbus_connection_register_object(
        mock->bus, PLAYER_PATH, info->interfaces[0], &vtable, mock, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpuint(mock->registration, >, 0);
    if (mock->desktop_entry || mock->identity || mock->can_raise) {
        mock->root_registration = g_dbus_connection_register_object(
            mock->bus, PLAYER_PATH, info->interfaces[1], &root_vtable, mock, NULL, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(mock->root_registration, >, 0);
    }
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(mock->bus,
        "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "RequestName", g_variant_new("(su)", mock->name, 0u), G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, 1500, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(reply);
    guint result;
    g_variant_get(reply, "(u)", &result);
    g_assert_cmpuint(result, ==, 1); /* DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER */
}

static void stop_player(MockPlayer *mock)
{
    if (mock->root_registration) {
        g_assert_true(g_dbus_connection_unregister_object(mock->bus, mock->root_registration));
        mock->root_registration = 0;
    }
    g_assert_true(g_dbus_connection_unregister_object(mock->bus, mock->registration));
    g_autoptr(GError) error = NULL;
    g_assert_true(g_dbus_connection_close_sync(mock->bus, NULL, &error));
    g_assert_no_error(error);
    g_clear_object(&mock->bus);
}

static void dispatch(void)
{
    while (g_main_context_iteration(NULL, FALSE));
    g_usleep(1000);
}

#define WAIT_FOR(condition) do { \
    gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC; \
    while (!(condition) && g_get_monotonic_time() < deadline) \
        dispatch(); \
    g_assert_true(condition); \
} while (0)

static gboolean shows(IslandMedia *media, const char *title, gboolean playing)
{
    IslandMediaSnapshot snapshot = island_media_snapshot(media);
    return snapshot.has_player && snapshot.playing == playing &&
           g_strcmp0(snapshot.title, title) == 0;
}

static void check_art_update(IslandMedia *media, MockPlayer *mock, const char *expected)
{
    emit_property(mock, "Metadata", metadata(mock));
    WAIT_FOR(g_strcmp0(island_media_snapshot(media).art_url, expected) == 0);
}

typedef struct {
    guint calls;
    double volume;
} VolumeWatch;

static void background_volume_changed(double volume, gpointer data)
{
    VolumeWatch *watch = data;
    watch->calls++;
    watch->volume = volume;
}

static void test_media(void)
{
    g_autoptr(GTestDBus) bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    const char *address = g_test_dbus_get_bus_address(bus);
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(xml, &error);
    g_assert_no_error(error);
    MockPlayer paused = {
        .name = "org.mpris.MediaPlayer2.z_paused", .status = "Paused",
        .title = "Paused peer", .track_id = "/mock/track/paused",
        .desktop_entry = "org.example.Paused", .volume = .4,
    };
    MockPlayer primary = {
        .name = "org.mpris.MediaPlayer2.a_primary", .status = "Playing",
        .title = "  First\n\342\200\256 song\t ", .track_id = "/mock/track/primary",
        .art_url = "file:///mock/Album%20Art%23.png",
        .desktop_entry = "org.example.Primary",
        .can_seek = TRUE, .position = 1000000, .volume = .5,
    };
    MockPlayer alias = {
        .name = "org.mpris.MediaPlayer2.playerctld", .status = "Playing",
        .title = "Alias", .track_id = "/mock/track/alias",
    };
    start_player(&paused, address, info);
    start_player(&primary, address, info);
    start_player(&alias, address, info);
    IslandMedia *media = island_media_new();
    VolumeWatch watch = {0};
    island_media_watch_background_volume(media, background_volume_changed, &watch);
    g_assert_cmpuint(island_media_snapshot(media).track_revision, ==, 0);
    g_assert_null(island_media_snapshot(media).desktop_entry);
    WAIT_FOR(shows(media, "First song", TRUE) && island_media_snapshot(media).player_count == 2);
    g_assert_cmpuint(watch.calls, ==, 0);
    IslandMediaSnapshot snapshot = island_media_snapshot(media);
    guint64 initial_revision = snapshot.track_revision;
    g_assert_true(snapshot.has_volume);
    g_assert_cmpfloat(snapshot.volume, ==, .5);
    update_volume(&primary, .7);
    WAIT_FOR(island_media_snapshot(media).volume == .7);
    g_assert_cmpuint(watch.calls, ==, 0);
    update_volume(&paused, .6);
    WAIT_FOR(watch.calls == 1);
    g_assert_cmpfloat(watch.volume, ==, .6);
    g_assert_cmpfloat(island_media_snapshot(media).volume, ==, .7);
    update_volume(&paused, .6); /* Duplicate, not a new event. */
    emit_property(&paused, "Metadata", metadata(&paused));
    paused.volume = .65;
    const char *invalidated[] = {"Volume", NULL};
    emit(&paused, PROPERTIES_IFACE, "PropertiesChanged",
         g_variant_new("(s@a{sv}^as)", PLAYER_IFACE,
                       g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0), invalidated));
    WAIT_FOR(watch.volume == .65);
    g_assert_cmpuint(watch.calls, ==, 2);
    g_assert_cmpuint(island_media_snapshot(media).track_revision, ==, initial_revision);
    g_assert_cmpuint(initial_revision, !=, 0);
    g_assert_cmpstr(snapshot.artist, ==, "A, B Band");
    g_assert_cmpstr(snapshot.art_url, ==, "file:///mock/Album%20Art%23.png");
    g_assert_true(snapshot.can_seek);
    g_assert_cmpint(snapshot.length_us, ==, TRACK_LENGTH);
    g_assert_cmpint(snapshot.position_us, >=, 1000000);
    WAIT_FOR(island_media_snapshot(media).position_us > snapshot.position_us);
    WAIT_FOR(g_strcmp0(island_media_snapshot(media).desktop_entry, primary.desktop_entry) == 0);
    g_assert_cmpuint(island_media_snapshot(media).track_revision, ==, initial_revision);

    island_media_toggle(media);
    WAIT_FOR(shows(media, "First song", FALSE));
    g_assert_cmpuint(primary.pause_calls, ==, 1);
    g_assert_cmpuint(island_media_snapshot(media).track_revision, ==, initial_revision);
    island_media_seek(media, 0.25);
    WAIT_FOR(island_media_snapshot(media).position_us == TRACK_LENGTH / 4);
    g_assert_cmpuint(primary.seek_calls, ==, 1);
    g_assert_cmpint(primary.position, ==, TRACK_LENGTH / 4);

    /* Deliberate whitespace and a remote URL: the snapshot forwards metadata
     * verbatim; scheme validation belongs to the independent artwork loader. */
    primary.art_url = " https://example.invalid/cover%2Btwo.png\t";
    check_art_update(media, &primary, primary.art_url);
    g_assert_true(shows(media, "First song", FALSE));
    g_assert_cmpuint(island_media_snapshot(media).track_revision, ==, initial_revision);
    g_assert_cmpint(island_media_snapshot(media).position_us, ==, TRACK_LENGTH / 4);
    primary.art_url = "";
    check_art_update(media, &primary, NULL);
    primary.art_url = "file:///mock/restored.png";
    check_art_update(media, &primary, primary.art_url);
    primary.bad_art_type = TRUE;
    check_art_update(media, &primary, NULL);
    primary.bad_art_type = FALSE;
    g_autofree char *long_url = g_strnfill(4097, 'a');
    long_url[4096] = '\0';
    primary.art_url = long_url;
    check_art_update(media, &primary, long_url);
    long_url[4096] = 'a';
    check_art_update(media, &primary, NULL);
    primary.art_url = "file:///mock/final.png";
    check_art_update(media, &primary, primary.art_url);
    primary.art_url = NULL;
    check_art_update(media, &primary, NULL);
    g_assert_cmpint(island_media_snapshot(media).position_us, ==, TRACK_LENGTH / 4);
    g_assert_cmpuint(island_media_snapshot(media).track_revision, ==, initial_revision);

    island_media_next(media);
    island_media_previous(media);
    WAIT_FOR(primary.next_calls == 1 && primary.previous_calls == 1);

    primary.can_seek = FALSE;
    emit_property(&primary, "CanSeek", g_variant_new_boolean(FALSE));
    WAIT_FOR(!island_media_snapshot(media).can_seek);
    island_media_seek(media, 0.7);
    island_media_toggle(media);
    WAIT_FOR(shows(media, "First song", TRUE));
    g_assert_cmpuint(primary.play_calls, ==, 1);
    g_assert_cmpuint(primary.seek_calls, ==, 1);

    primary.title = "Updated";
    emit_property(&primary, "Metadata", metadata(&primary));
    WAIT_FOR(shows(media, "Updated", TRUE));
    g_assert_cmpuint(island_media_snapshot(media).track_revision, ==, initial_revision);
    primary.track_id = "/mock/track/primary2";
    emit_property(&primary, "Metadata", metadata(&primary));
    WAIT_FOR(island_media_snapshot(media).track_revision != initial_revision);
    guint64 updated_revision = island_media_snapshot(media).track_revision;
    g_assert_cmpuint(updated_revision, !=, 0);
    g_assert_true(shows(media, "Updated", TRUE));

    MockPlayer other = {
        .name = "org.mpris.MediaPlayer2.A_other", .status = "Playing",
        .title = "Other", .track_id = "/mock/track/other",
        .desktop_entry = "org.example.Other", .hold_root = TRUE,
    };
    start_player(&other, address, info);
    WAIT_FOR(other.root_call != NULL);
    g_assert_true(shows(media, "Updated", TRUE));
    g_assert_cmpuint(island_media_snapshot(media).track_revision, ==, updated_revision);
    stop_player(&primary);
    WAIT_FOR(shows(media, "Other", TRUE));
    g_assert_null(island_media_snapshot(media).desktop_entry);
    guint64 other_revision = island_media_snapshot(media).track_revision;
    g_assert_cmpuint(other_revision, !=, 0);
    g_assert_cmpuint(other_revision, !=, updated_revision);
    update_status(&other, "Stopped");
    WAIT_FOR(shows(media, "Paused peer", FALSE) &&
             g_strcmp0(island_media_snapshot(media).desktop_entry, paused.desktop_entry) == 0);
    /* Complete the delayed read while a different player is selected. */
    reply_root(&other);
    dispatch();
    g_assert_cmpstr(island_media_snapshot(media).desktop_entry, ==, paused.desktop_entry);
    update_status(&other, "Playing");
    WAIT_FOR(shows(media, "Other", TRUE) &&
             g_strcmp0(island_media_snapshot(media).desktop_entry, other.desktop_entry) == 0);
    g_assert_cmpuint(watch.calls, ==, 2);
    stop_player(&other);
    WAIT_FOR(shows(media, "Paused peer", FALSE));
    guint64 fallback_revision = island_media_snapshot(media).track_revision;
    g_assert_cmpuint(fallback_revision, !=, 0);
    g_assert_cmpuint(fallback_revision, !=, other_revision);
    g_assert_false(island_media_snapshot(media).can_seek);
    paused.can_seek = TRUE;
    emit_property(&paused, "CanSeek", g_variant_new_boolean(TRUE));
    WAIT_FOR(island_media_snapshot(media).can_seek);
    paused.track_id = NO_TRACK;
    emit_property(&paused, "Metadata", metadata(&paused));
    WAIT_FOR(!island_media_snapshot(media).has_player);
    g_assert_cmpuint(island_media_snapshot(media).track_revision, ==, 0);
    g_assert_null(island_media_snapshot(media).desktop_entry);
    stop_player(&paused);
    paused.track_id = "/mock/track/paused";
    paused.desktop_entry = NULL; /* Same bus name, new owner without the optional property. */
    paused.volume = .9;
    start_player(&paused, address, info);
    WAIT_FOR(shows(media, "Paused peer", FALSE));
    g_assert_cmpuint(watch.calls, ==, 2);
    g_assert_cmpuint(island_media_snapshot(media).track_revision, !=, 0);
    g_assert_cmpuint(island_media_snapshot(media).track_revision, !=, fallback_revision);
    g_assert_null(island_media_snapshot(media).desktop_entry);
    stop_player(&paused);
    stop_player(&alias);

    g_assert_cmpuint(alias.status_reads, ==, 0);
    island_media_free(media);
    island_media_free(island_media_new());
    dispatch();
    g_test_dbus_down(bus);
}

static void collect_source(const IslandMediaSnapshot *source, gpointer data)
{
    GPtrArray *owners = data;
    g_assert_cmpuint(source->player_pid, ==, (guint)getpid());
    g_ptr_array_add(owners, g_strdup(source->player_id));
}

static void test_player_controls(void)
{
    g_autoptr(GTestDBus) bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    const char *address = g_test_dbus_get_bus_address(bus);
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(xml, &error);
    g_assert_no_error(error);
    MockPlayer first = {
        .name = "org.mpris.MediaPlayer2.a_first", .status = "Paused",
        .title = "First", .track_id = "/mock/track/first",
    };
    MockPlayer second = {
        .name = "org.mpris.MediaPlayer2.b_second", .status = "Playing",
        .title = "Second", .track_id = "/mock/track/second", .identity = " Second\nApp ",
        .can_raise = TRUE, .has_shuffle = TRUE, .loop_status = "None",
    };
    start_player(&first, address, info);
    start_player(&second, address, info);
    IslandMedia *media = island_media_new();
    island_media_enable_tab_pids(media);
    WAIT_FOR(island_media_snapshot(media).player_count == 2 &&
             island_media_snapshot(media).can_raise && island_media_snapshot(media).player_pid);
    IslandMediaSnapshot snapshot = island_media_snapshot(media);
    g_assert_true(shows(media, "Second", TRUE));
    g_assert_false(snapshot.manual_player);
    g_assert_cmpstr(snapshot.player_name, ==, "Second App");
    g_assert_cmpstr(snapshot.track_url, ==, "file:///mock/media.ogg");
    g_assert_true(snapshot.can_shuffle && snapshot.can_loop);
    g_assert_false(snapshot.shuffle);
    g_assert_cmpint(snapshot.loop_mode, ==, 0);

    island_media_cycle(media);
    WAIT_FOR(island_media_snapshot(media).player_pid);
    g_autoptr(GPtrArray) owners = g_ptr_array_new_with_free_func(g_free);
    island_media_foreach(media, collect_source, owners);
    g_assert_cmpuint(owners->len, ==, 2);
    g_assert_true(island_media_select(media, owners->pdata[1]));
    g_assert_true(shows(media, "Second", TRUE));
    g_assert_true(island_media_select(media, owners->pdata[0]));
    g_assert_true(shows(media, "First", FALSE));
    g_assert_true(island_media_select(media, NULL));
    g_assert_false(island_media_snapshot(media).manual_player);
    g_assert_true(shows(media, "Second", TRUE));

    island_media_cycle(media);
    snapshot = island_media_snapshot(media);
    g_assert_true(snapshot.manual_player);
    g_assert_true(shows(media, "First", FALSE));
    g_assert_cmpstr(snapshot.player_name, ==, "a_first");
    g_assert_false(snapshot.can_raise || snapshot.can_shuffle || snapshot.can_loop);
    island_media_raise(media);
    island_media_shuffle(media);
    island_media_loop(media);

    /* A paused manual choice with real metadata remains selectable. */
    update_status(&second, "Paused");
    update_status(&second, "Playing");
    island_media_next(media);
    WAIT_FOR(first.next_calls == 1);
    g_assert_true(shows(media, "First", FALSE));
    g_assert_cmpuint(second.next_calls, ==, 0);

    island_media_cycle(media);
    g_assert_true(island_media_snapshot(media).manual_player);
    g_assert_true(shows(media, "Second", TRUE));
    g_assert_cmpuint(island_media_snapshot(media).track_revision, !=, snapshot.track_revision);
    island_media_raise(media);
    island_media_shuffle(media);
    island_media_loop(media);
    WAIT_FOR(second.raise_calls == 1 && island_media_snapshot(media).shuffle &&
             island_media_snapshot(media).loop_mode == 1);
    island_media_loop(media);
    WAIT_FOR(island_media_snapshot(media).loop_mode == 2);
    island_media_loop(media);
    WAIT_FOR(island_media_snapshot(media).loop_mode == 0);
    g_assert_cmpuint(second.shuffle_calls, ==, 1);
    g_assert_cmpuint(second.loop_calls, ==, 3);
    g_assert_cmpuint(first.raise_calls, ==, 0);

    second.no_control = TRUE;
    emit_property(&second, "CanControl", g_variant_new_boolean(FALSE));
    second.can_raise = FALSE;
    emit_interface_property(&second, ROOT_IFACE, "CanRaise", g_variant_new_boolean(FALSE));
    WAIT_FOR(!island_media_snapshot(media).can_raise &&
             !island_media_snapshot(media).can_shuffle && !island_media_snapshot(media).can_loop);
    g_assert_true(island_media_snapshot(media).shuffle);
    island_media_raise(media);
    island_media_shuffle(media);
    island_media_loop(media);

    island_media_cycle(media);
    g_assert_false(island_media_snapshot(media).manual_player);
    g_assert_true(shows(media, "Second", TRUE));
    island_media_cycle(media);
    g_assert_true(shows(media, "First", FALSE));
    update_status(&first, "Stopped");
    WAIT_FOR(island_media_snapshot(media).player_count == 1);
    g_assert_false(island_media_snapshot(media).manual_player);
    g_assert_true(shows(media, "Second", TRUE));
    island_media_cycle(media);
    g_assert_true(shows(media, "Second", TRUE));
    update_status(&first, "Playing");
    WAIT_FOR(island_media_snapshot(media).player_count == 2);
    island_media_cycle(media);
    g_assert_true(shows(media, "First", TRUE));
    /* A browser may still report Playing while clearing the tab metadata. */
    GVariantBuilder empty;
    g_variant_builder_init(&empty, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&empty, "{sv}", "mpris:length", g_variant_new_int64(0));
    emit_property(&first, "Metadata", g_variant_builder_end(&empty));
    WAIT_FOR(island_media_snapshot(media).player_count == 1);
    g_assert_true(shows(media, "Second", TRUE));
    g_assert_false(island_media_snapshot(media).manual_player);
    emit_property(&first, "Metadata", metadata(&first));
    WAIT_FOR(island_media_snapshot(media).player_count == 2);
    island_media_cycle(media);
    g_assert_true(shows(media, "First", TRUE));
    stop_player(&first);
    WAIT_FOR(island_media_snapshot(media).player_count == 1);
    g_assert_false(island_media_select(media, owners->pdata[0]));
    g_assert_false(island_media_snapshot(media).manual_player);
    g_assert_true(shows(media, "Second", TRUE));

    update_status(&second, "Stopped");
    WAIT_FOR(!island_media_snapshot(media).has_player);
    g_assert_cmpint(island_media_snapshot(media).player_count, ==, 0);
    island_media_cycle(media);
    g_assert_false(island_media_snapshot(media).has_player);
    g_assert_false(island_media_snapshot(media).manual_player);
    g_assert_cmpuint(second.raise_calls, ==, 1);
    g_assert_cmpuint(second.shuffle_calls, ==, 1);
    g_assert_cmpuint(second.loop_calls, ==, 3);

    stop_player(&second);
    island_media_free(media);
    dispatch();
    g_test_dbus_down(bus);
}

static void test_focus_owner(void)
{
    g_autoptr(GTestDBus) bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(xml, NULL);
    MockPlayer browser = {
        .name = "org.mpris.MediaPlayer2.browser.instance123",
        .status = "Playing", .title = "Test", .track_id = "/mock/song",
        .identity = "Browser", .desktop_entry = "chromium-browser"
    };
    start_player(&browser, g_test_dbus_get_bus_address(bus), info);
    IslandMedia *media = island_media_new();
    WAIT_FOR(island_media_snapshot(media).has_player);
    g_assert_false(island_media_snapshot(media).can_raise);
    g_autofree char *dir = g_dir_make_tmp("orbit-focus-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *helper = g_build_filename(dir, "hyprctl", NULL);
    g_autofree char *log = g_build_filename(dir, "args", NULL);
    g_assert_true(g_file_set_contents(helper,
        "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$0.tmp\" && mv \"$0.tmp\" \"${0%/*}/args\"\n",
        -1, NULL));
    g_assert_cmpint(g_chmod(helper, 0700), ==, 0);
    island_media_set_hyprctl(media, helper);
    g_assert_true(island_media_snapshot(media).can_raise);
    island_media_raise(media);
    WAIT_FOR(g_file_test(log, G_FILE_TEST_EXISTS));
    g_autofree char *args = NULL;
    g_assert_true(g_file_get_contents(log, &args, NULL, NULL));
    g_autofree char *expected = g_strdup_printf(
        "dispatch\nhl.dsp.focus({window=\"pid:%u\"})\n", (guint)getpid());
    g_assert_cmpstr(args, ==, expected);
    g_assert_cmpuint(browser.raise_calls, ==, 0);
    island_media_set_hyprctl(media, NULL);
    g_assert_false(island_media_snapshot(media).can_raise);
    g_remove(log);
    island_media_set_hyprctl(media, helper);
    island_media_raise(media);
    island_media_free(media);
    stop_player(&browser);
    dispatch();
    g_test_dbus_down(bus);
    g_assert_false(g_file_test(log, G_FILE_TEST_EXISTS));
    g_remove(helper);
    g_rmdir(dir);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/media/private-mpris", test_media);
    g_test_add_func("/media/player-controls", test_player_controls);
    g_test_add_func("/media/focus-owner", test_focus_owner);
    return g_test_run();
}
