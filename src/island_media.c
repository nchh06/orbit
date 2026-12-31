#include "island_media.h"

#include <gio/gio.h>
#include <math.h>

#define BUS_NAME "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define MPRIS_PREFIX "org.mpris.MediaPlayer2."
#define MPRIS_PATH "/org/mpris/MediaPlayer2"
#define ROOT_IFACE "org.mpris.MediaPlayer2"
#define PLAYER_IFACE "org.mpris.MediaPlayer2.Player"
#define PROPERTIES_IFACE "org.freedesktop.DBus.Properties"
#define NO_TRACK MPRIS_PATH "/TrackList/NoTrack"
#define CALL_TIMEOUT_MS 1500
#define RESYNC_SECONDS 5
#define MAX_URL_BYTES 4096

typedef enum { INACTIVE, PAUSED, PLAYING } Playback;
static const char *const loop_modes[] = {"None", "Track", "Playlist"};

typedef struct {
    IslandMedia *media;
    guint refs;
    gchar *name, *owner;
    guint32 pid;
    GDBusProxy *proxy, *root;
    GCancellable *cancel;
    Playback playback;
    gchar *title, *artist, *art_url, *track_id, *desktop_entry, *identity, *track_url;
    gboolean has_track, can_play, can_pause, can_previous, can_next, can_seek;
    gboolean can_raise, can_shuffle, shuffle, can_loop;
    int loop_mode;
    gint64 length, position, anchored_at;
    double rate;
    gboolean has_volume;
    double volume;
    gboolean position_pending, position_again;
    guint64 anchor_revision, request_revision;
} Player;

struct IslandMedia {
    guint refs;
    gboolean closed;
    GDBusConnection *bus;
    GCancellable *cancel;
    GHashTable *players;
    guint subscription, timer;
    Player *selected, *automatic, *manual;
    char *hyprctl;
    GCancellable *tab_lookup, *raise_lookup;
    int player_count;
    guint64 track_revision;
    void (*background_volume_changed)(double volume, gpointer data);
    gpointer background_volume_data;
};

static void request_position(Player *player);

static IslandMedia *media_ref(IslandMedia *media)
{
    media->refs++;
    return media;
}

static void media_unref(gpointer data)
{
    IslandMedia *media = data;
    if (--media->refs)
        return;
    g_clear_object(&media->bus);
    g_clear_object(&media->cancel);
    g_hash_table_unref(media->players);
    g_free(media->hyprctl);
    g_free(media);
}

static Player *player_ref(Player *player)
{
    player->refs++;
    return player;
}

static void player_unref(Player *player)
{
    if (--player->refs)
        return;
    g_clear_object(&player->cancel);
    g_free(player->name);
    g_free(player->owner);
    g_free(player->title);
    g_free(player->artist);
    g_free(player->art_url);
    g_free(player->track_id);
    g_free(player->desktop_entry);
    g_free(player->identity);
    g_free(player->track_url);
    g_free(player);
}

static void detach_player(gpointer data)
{
    Player *player = data;
    if (player->media->selected == player)
        player->media->selected = NULL;
    if (player->media->manual == player)
        player->media->manual = NULL;
    if (player->media->automatic == player)
        player->media->automatic = NULL;
    player->media = NULL;
    g_cancellable_cancel(player->cancel);
    if (player->proxy)
        g_signal_handlers_disconnect_by_data(player->proxy, player);
    if (player->root)
        g_signal_handlers_disconnect_by_data(player->root, player);
    g_clear_object(&player->proxy);
    g_clear_object(&player->root);
    player_unref(player);
}

static gint64 position_at(const Player *player, gint64 now)
{
    const gint64 limit = player->length > 0 ? player->length : G_MAXINT64;
    long double position = player->position;
    if (player->playback == PLAYING)
        position += (long double)(now - player->anchored_at) * player->rate;
    if (position <= 0)
        return 0;
    if (position >= limit)
        return limit;
    return (gint64)position;
}

static void anchor(Player *player, gint64 position, gint64 now)
{
    player->position = MAX(position, 0);
    if (player->length > 0)
        player->position = MIN(player->position, player->length);
    player->anchored_at = now;
    player->anchor_revision++;
}

static Playback priority(const Player *player)
{
    if (!player || !player->has_track)
        return INACTIVE;
    return player->playback;
}

static void advance_track_revision(IslandMedia *media)
{
    if (++media->track_revision == 0)
        media->track_revision = 1;
}

static void set_selected(IslandMedia *media, Player *player)
{
    if (player == media->selected)
        return;
    media->selected = player;
    if (player) {
        advance_track_revision(media);
        request_position(player);
    }
}

static void select_player(IslandMedia *media)
{
    Player *best = NULL;
    media->player_count = 0;
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, media->players);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        Player *candidate = value;
        if (priority(candidate) == INACTIVE)
            continue;
        media->player_count++;
        if (!best || priority(candidate) > priority(best) ||
            (priority(candidate) == priority(best) &&
             g_strcmp0(candidate->name, best->name) < 0))
            best = candidate;
    }
    /* Keep an already-playing peer until another player outranks it. */
    if (best && priority(best) == PLAYING && priority(media->automatic) == PLAYING)
        best = media->automatic;
    media->automatic = best;
    if (media->player_count < 2 || priority(media->manual) == INACTIVE)
        media->manual = NULL;
    set_selected(media, media->manual ? media->manual : best);
}

static GVariant *property(GDBusProxy *proxy, const char *name, const GVariantType *type)
{
    GVariant *value = g_dbus_proxy_get_cached_property(proxy, name);
    if (value && !g_variant_is_of_type(value, type))
        g_clear_pointer(&value, g_variant_unref);
    return value;
}

static gboolean capability(GDBusProxy *proxy, const char *name)
{
    g_autoptr(GVariant) value = property(proxy, name, G_VARIANT_TYPE_BOOLEAN);
    return value && g_variant_get_boolean(value);
}

/* Single-line, bounded plain text. Keep joiners used by emoji and scripts. */
static char *sanitize(const char *raw)
{
    if (!raw)
        return NULL;
    GString *text = g_string_new(NULL);
    gboolean space = FALSE;
    guint count = 0;
    for (const char *p = raw; *p && count < 240; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p); /* D-Bus strings are valid UTF-8. */
        if ((c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) ||
            c == 0x061c || c == 0x200e || c == 0x200f)
            continue;
        if (g_unichar_isspace(c) || g_unichar_iscntrl(c)) {
            space = text->len > 0;
            continue;
        }
        if (space)
            g_string_append_c(text, ' ');
        g_string_append_unichar(text, c);
        count++;
        space = FALSE;
    }
    if (text->len)
        return g_string_free(text, FALSE);
    g_string_free(text, TRUE);
    return NULL;
}

static char *read_artist(GVariant *metadata)
{
    g_autoptr(GVariant) artists =
        g_variant_lookup_value(metadata, "xesam:artist", G_VARIANT_TYPE_STRING_ARRAY);
    if (!artists)
        return NULL;
    GString *joined = g_string_new(NULL);
    GVariantIter iter;
    g_variant_iter_init(&iter, artists);
    const char *raw;
    while (joined->len < 240 && g_variant_iter_next(&iter, "&s", &raw)) {
        g_autofree char *artist = sanitize(raw);
        if (artist) {
            if (joined->len)
                g_string_append(joined, ", ");
            g_string_append(joined, artist);
        }
    }
    char *result = sanitize(joined->str);
    g_string_free(joined, TRUE);
    return result;
}

static char *read_url(GVariant *metadata, const char *key)
{
    g_autoptr(GVariant) value =
        g_variant_lookup_value(metadata, key, G_VARIANT_TYPE_STRING);
    if (!value)
        return NULL;
    gsize bytes;
    const char *url = g_variant_get_string(value, &bytes);
    return bytes > 0 && bytes <= MAX_URL_BYTES ? g_strdup(url) : NULL;
}

static gboolean update_metadata(Player *player, gboolean *track_id_changed)
{
    g_autoptr(GVariant) metadata = property(player->proxy, "Metadata", G_VARIANT_TYPE_VARDICT);
    const char *id = NULL, *raw_title = NULL;
    gint64 length = 0;
    if (metadata) {
        g_variant_lookup(metadata, "mpris:trackid", "&o", &id);
        g_variant_lookup(metadata, "mpris:length", "x", &length);
        g_variant_lookup(metadata, "xesam:title", "&s", &raw_title);
    }
    gboolean no_track = g_strcmp0(id, NO_TRACK) == 0;
    if (no_track)
        id = NULL;
    char *title = sanitize(raw_title);
    char *artist = metadata ? read_artist(metadata) : NULL;
    char *track_url = metadata && !no_track ? read_url(metadata, "xesam:url") : NULL;
    /* An isolated track ID or duration can remain after a browser tab closes. */
    gboolean has_track = !no_track && (title || artist || (id && length > 0));
    *track_id_changed = g_strcmp0(player->track_id, id) != 0;
    gboolean changed = *track_id_changed || player->has_track != has_track ||
                        (!id && (g_strcmp0(player->title, title) != 0 ||
                                g_strcmp0(player->artist, artist) != 0));
    g_free(player->track_id);
    g_free(player->title);
    g_free(player->artist);
    g_free(player->art_url);
    g_free(player->track_url);
    player->track_id = g_strdup(id);
    player->title = title;
    player->artist = artist;
    player->art_url = metadata ? read_url(metadata, "mpris:artUrl") : NULL;
    player->track_url = track_url;
    player->has_track = has_track;
    player->length = MAX(length, 0);
    return changed;
}

static void update_player(Player *player, GVariant *changed, gboolean metadata_changed)
{
    gint64 now = g_get_monotonic_time();
    gint64 previous_position = position_at(player, now);
    gint64 position = 0;
    gboolean has_position;
    if (changed) {
        has_position = g_variant_lookup(changed, "Position", "x", &position);
    } else {
        g_autoptr(GVariant) cached = property(player->proxy, "Position", G_VARIANT_TYPE_INT64);
        has_position = cached != NULL;
        if (cached)
            position = g_variant_get_int64(cached);
    }

    g_autoptr(GVariant) status = property(player->proxy, "PlaybackStatus", G_VARIANT_TYPE_STRING);
    const char *state = status ? g_variant_get_string(status, NULL) : NULL;
    Playback playback = g_strcmp0(state, "Playing") == 0 ? PLAYING :
                        g_strcmp0(state, "Paused") == 0 ? PAUSED : INACTIVE;
    g_autoptr(GVariant) rate_value = property(player->proxy, "Rate", G_VARIANT_TYPE_DOUBLE);
    double rate = rate_value ? g_variant_get_double(rate_value) : 1.0;
    if (!isfinite(rate) || rate == 0)
        rate = 1.0;

    Playback old_playback = player->playback;
    gint64 old_length = player->length;
    gboolean track_id_changed = FALSE;
    gboolean new_track = metadata_changed && update_metadata(player, &track_id_changed);
    gboolean transition = new_track || old_playback != playback || rate != player->rate;
    player->playback = playback;
    player->rate = rate;
    g_autoptr(GVariant) volume = property(player->proxy, "Volume", G_VARIANT_TYPE_DOUBLE);
    player->volume = volume ? g_variant_get_double(volume) : -1;
    player->has_volume = isfinite(player->volume) && player->volume >= 0;
    gboolean control = capability(player->proxy, "CanControl");
    player->can_play = control && capability(player->proxy, "CanPlay");
    player->can_pause = control && capability(player->proxy, "CanPause");
    player->can_next = control && capability(player->proxy, "CanGoNext");
    player->can_previous = control && capability(player->proxy, "CanGoPrevious");
    player->can_seek = control && capability(player->proxy, "CanSeek") &&
                       player->track_id && player->length > 0;

    g_autoptr(GVariant) shuffle = property(player->proxy, "Shuffle", G_VARIANT_TYPE_BOOLEAN);
    player->can_shuffle = control && shuffle != NULL;
    player->shuffle = shuffle && g_variant_get_boolean(shuffle);
    g_autoptr(GVariant) loop = property(player->proxy, "LoopStatus", G_VARIANT_TYPE_STRING);
    const char *mode = loop ? g_variant_get_string(loop, NULL) : NULL;
    player->can_loop = FALSE;
    player->loop_mode = 0;
    for (guint i = 0; i < G_N_ELEMENTS(loop_modes); i++) {
        if (g_strcmp0(mode, loop_modes[i]) == 0) {
            player->can_loop = control;
            player->loop_mode = (int)i;
            break;
        }
    }

    if (has_position || transition || player->length != old_length)
        anchor(player, has_position ? position :
               new_track || old_playback == INACTIVE || playback == INACTIVE ? 0 :
               previous_position, now);

    IslandMedia *media = player->media;
    gboolean was_selected = media->selected == player;
    select_player(media);
    if (was_selected && media->selected == player) {
        /* Metadata heuristics may reset timing without identifying a new track. */
        if (track_id_changed)
            advance_track_revision(media);
        if (transition && !has_position)
            request_position(player);
    }
}

static void properties_changed(GDBusProxy *proxy, GVariant *changed,
                               const gchar *const *invalidated, gpointer data)
{
    Player *player = data;
    g_autofree char *owner = g_dbus_proxy_get_name_owner(proxy);
    if (g_strcmp0(owner, player->owner) != 0)
        return;
    IslandMedia *media = player->media;
    const gboolean had_volume = player->has_volume;
    const double old_volume = player->volume;
    g_autoptr(GVariant) metadata = g_variant_lookup_value(changed, "Metadata", NULL);
    update_player(player, changed, metadata || g_strv_contains(invalidated, "Metadata"));
    /* With GET_INVALIDATED_PROPERTIES, resolved invalidations arrive in changed too. */
    if (media->background_volume_changed && media->selected != player &&
        had_volume && player->has_volume && old_volume != player->volume &&
        g_variant_lookup(changed, "Volume", "d", NULL))
        media->background_volume_changed(player->volume, media->background_volume_data);
}

static void player_signal(GDBusProxy *proxy, const gchar *sender,
                          const gchar *signal, GVariant *parameters, gpointer data)
{
    (void)proxy;
    Player *player = data;
    if (g_strcmp0(sender, player->owner) == 0 && g_str_equal(signal, "Seeked") &&
        g_variant_is_of_type(parameters, G_VARIANT_TYPE("(x)"))) {
        gint64 position;
        g_variant_get(parameters, "(x)", &position);
        anchor(player, position, g_get_monotonic_time());
    }
}

static void position_received(GObject *source, GAsyncResult *result, gpointer data)
{
    Player *player = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(
        G_DBUS_CONNECTION(source), result, NULL);
    player->position_pending = FALSE;
    gboolean again = player->position_again;
    player->position_again = FALSE;
    if (player->media && player->media->selected == player) {
        if (reply && player->request_revision == player->anchor_revision) {
            g_autoptr(GVariant) wrapped = g_variant_get_child_value(reply, 0);
            g_autoptr(GVariant) position = g_variant_get_variant(wrapped);
            if (g_variant_is_of_type(position, G_VARIANT_TYPE_INT64))
                anchor(player, g_variant_get_int64(position), g_get_monotonic_time());
        }
        if (again)
            request_position(player);
    }
    player_unref(player);
}

static void request_position(Player *player)
{
    if (player->position_pending) {
        player->position_again |= player->request_revision != player->anchor_revision;
        return;
    }
    player->position_pending = TRUE;
    player->request_revision = player->anchor_revision;
    g_dbus_connection_call(player->media->bus, player->owner, MPRIS_PATH,
        PROPERTIES_IFACE, "Get", g_variant_new("(ss)", PLAYER_IFACE, "Position"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT_MS,
        player->cancel, position_received, player_ref(player));
}

static gboolean resync_playing(gpointer data)
{
    IslandMedia *media = data;
    if (priority(media->selected) == PLAYING)
        request_position(media->selected);
    return G_SOURCE_CONTINUE;
}

static void update_root(Player *player)
{
    g_autoptr(GVariant) desktop = property(player->root, "DesktopEntry", G_VARIANT_TYPE_STRING);
    const char *entry = desktop ? g_variant_get_string(desktop, NULL) : NULL;
    g_free(player->desktop_entry);
    player->desktop_entry = entry && *entry ? g_strdup(entry) : NULL;
    g_autoptr(GVariant) identity = property(player->root, "Identity", G_VARIANT_TYPE_STRING);
    g_free(player->identity);
    player->identity = identity ? sanitize(g_variant_get_string(identity, NULL)) : NULL;
    player->can_raise = capability(player->root, "CanRaise");
}

static void root_changed(GDBusProxy *proxy, GVariant *changed,
                         const gchar *const *invalidated, gpointer data)
{
    (void)proxy;
    (void)changed;
    (void)invalidated;
    update_root(data);
}

static void root_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    Player *player = data;
    g_autoptr(GDBusProxy) root = g_dbus_proxy_new_finish(result, NULL);
    if (player->media && root) {
        player->root = g_steal_pointer(&root);
        g_signal_connect(player->root, "g-properties-changed", G_CALLBACK(root_changed), player);
        update_root(player);
    }
    player_unref(player);
}

typedef struct {
    Player *player;
    GCancellable *lookup;
} PidRequest;

static void free_pid_request(PidRequest *request)
{
    player_unref(request->player);
    g_object_unref(request->lookup);
    g_free(request);
}

static void cancel_lookup(GCancellable **lookup)
{
    if (*lookup) {
        g_cancellable_cancel(*lookup);
        g_clear_object(lookup);
    }
}

static void pid_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    PidRequest *request = data;
    Player *player = request->player;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(
        G_DBUS_CONNECTION(source), result, NULL);
    if (reply && player->media && !g_cancellable_is_cancelled(request->lookup))
        g_variant_get(reply, "(u)", &player->pid);
    free_pid_request(request);
}

static void query_pid(Player *player, GCancellable *lookup, GAsyncReadyCallback callback)
{
    PidRequest *request = g_new(PidRequest, 1);
    *request = (PidRequest){player_ref(player), g_object_ref(lookup)};
    g_dbus_connection_call(player->media->bus, BUS_NAME, BUS_PATH, BUS_NAME,
        "GetConnectionUnixProcessID", g_variant_new("(s)", player->owner),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
        CALL_TIMEOUT_MS, lookup, callback, request);
}

void island_media_enable_tab_pids(IslandMedia *media)
{
    island_media_set_tab_pids(media, TRUE);
}

void island_media_set_tab_pids(IslandMedia *media, gboolean enabled)
{
    if (!media || !!media->tab_lookup == enabled)
        return;
    if (enabled)
        media->tab_lookup = g_cancellable_new();
    else
        cancel_lookup(&media->tab_lookup);
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, media->players);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        Player *player = value;
        if (!enabled)
            player->pid = 0;
        else if (player->owner)
            query_pid(player, media->tab_lookup, pid_ready);
    }
}

static void proxy_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    Player *player = data;
    g_autoptr(GDBusProxy) proxy = g_dbus_proxy_new_finish(result, NULL);
    if (player->media && proxy) {
        char *owner = g_dbus_proxy_get_name_owner(proxy);
        if (owner) {
            player->owner = owner;
            if (player->media->tab_lookup)
                query_pid(player, player->media->tab_lookup, pid_ready);
            player->proxy = g_steal_pointer(&proxy);
            g_signal_connect(player->proxy, "g-properties-changed",
                             G_CALLBACK(properties_changed), player);
            g_signal_connect(player->proxy, "g-signal", G_CALLBACK(player_signal), player);
            update_player(player, NULL, TRUE);
            g_dbus_proxy_new(player->media->bus,
                G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START | G_DBUS_PROXY_FLAGS_GET_INVALIDATED_PROPERTIES,
                NULL, player->owner, MPRIS_PATH, ROOT_IFACE, player->cancel,
                root_ready, player_ref(player));
        }
    }
    player_unref(player);
}

static gboolean is_player_name(const char *name)
{
    return g_str_has_prefix(name, MPRIS_PREFIX) &&
           name[sizeof(MPRIS_PREFIX) - 1] != '\0' &&
           !g_str_equal(name, MPRIS_PREFIX "playerctld");
}

static void add_player(IslandMedia *media, const char *name, const char *owner)
{
    if (!is_player_name(name) || g_hash_table_contains(media->players, name))
        return;
    Player *player = g_new0(Player, 1);
    player->refs = 1;
    player->media = media;
    player->name = g_strdup(name);
    player->cancel = g_cancellable_new();
    player->rate = 1.0;
    player->anchored_at = g_get_monotonic_time();
    g_hash_table_insert(media->players, player->name, player);
    g_dbus_proxy_new(media->bus,
        G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START | G_DBUS_PROXY_FLAGS_GET_INVALIDATED_PROPERTIES,
        NULL, owner ? owner : name, MPRIS_PATH, PLAYER_IFACE, player->cancel,
        proxy_ready, player_ref(player));
}

static void name_changed(GDBusConnection *connection, const gchar *sender,
                         const gchar *path, const gchar *interface,
                         const gchar *signal, GVariant *parameters, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    IslandMedia *media = data;
    const char *name, *new_owner;
    g_variant_get(parameters, "(&s&s&s)", &name, NULL, &new_owner);
    if (media->closed || !is_player_name(name))
        return;
    g_hash_table_remove(media->players, name);
    if (*new_owner)
        add_player(media, name, new_owner);
    select_player(media);
}

static void names_received(GObject *source, GAsyncResult *result, gpointer data)
{
    IslandMedia *media = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(
        G_DBUS_CONNECTION(source), result, NULL);
    if (!media->closed && reply) {
        g_autofree const gchar **names = NULL;
        g_variant_get(reply, "(^a&s)", &names);
        for (gsize i = 0; names[i]; i++)
            add_player(media, names[i], NULL);
    }
    media_unref(media);
}

static void bus_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    IslandMedia *media = data;
    g_autoptr(GDBusConnection) bus = g_bus_get_finish(result, NULL);
    if (!media->closed && bus) {
        media->bus = g_steal_pointer(&bus);
        media->subscription = g_dbus_connection_signal_subscribe(
            media->bus, BUS_NAME, BUS_NAME, "NameOwnerChanged", BUS_PATH,
            "org.mpris.MediaPlayer2", G_DBUS_SIGNAL_FLAGS_MATCH_ARG0_NAMESPACE,
            name_changed, media_ref(media), media_unref);
        g_dbus_connection_call(media->bus, BUS_NAME, BUS_PATH, BUS_NAME,
            "ListNames", NULL, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
            CALL_TIMEOUT_MS, media->cancel, names_received, media_ref(media));
        media->timer = g_timeout_add_seconds(RESYNC_SECONDS, resync_playing, media);
    }
    media_unref(media);
}

IslandMedia *island_media_new(void)
{
    IslandMedia *media = g_new0(IslandMedia, 1);
    media->refs = 1;
    media->cancel = g_cancellable_new();
    media->players = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, detach_player);
    g_bus_get(G_BUS_TYPE_SESSION, media->cancel, bus_ready, media_ref(media));
    return media;
}

void island_media_watch_background_volume(IslandMedia *media,
    void (*changed)(double volume, gpointer data), gpointer data)
{
    media->background_volume_changed = changed;
    media->background_volume_data = data;
}

void island_media_free(IslandMedia *media)
{
    if (!media)
        return;
    media->closed = TRUE;
    g_cancellable_cancel(media->cancel);
    cancel_lookup(&media->tab_lookup);
    cancel_lookup(&media->raise_lookup);
    if (media->timer)
        g_source_remove(media->timer);
    if (media->subscription)
        g_dbus_connection_signal_unsubscribe(media->bus, media->subscription);
    g_hash_table_remove_all(media->players);
    media_unref(media);
}

static IslandMediaSnapshot snapshot_for(const IslandMedia *media, const Player *player)
{
    if (!player)
        return (IslandMediaSnapshot){ .player_count = media ? media->player_count : 0 };
    gboolean playing = player->playback == PLAYING;
    return (IslandMediaSnapshot){
        .has_player = TRUE,
        .playing = playing,
        .has_volume = player->has_volume,
        .volume = player->volume,
        .can_toggle = playing ? player->can_pause : player->can_play,
        .can_previous = player->can_previous,
        .can_next = player->can_next,
        .can_seek = player->can_seek,
        .title = player->title,
        .artist = player->artist,
        .art_url = player->art_url,
        .desktop_entry = player->desktop_entry,
        .track_revision = media->track_revision,
        .position_us = position_at(player, g_get_monotonic_time()),
        .length_us = player->length,
        .player_count = media->player_count,
        .manual_player = media->manual != NULL,
        .can_raise = player->can_raise || media->hyprctl != NULL,
        .can_shuffle = player->can_shuffle,
        .shuffle = player->shuffle,
        .can_loop = player->can_loop,
        .loop_mode = player->loop_mode,
        .player_name = player->identity ? player->identity : player->name + sizeof(MPRIS_PREFIX) - 1,
        .track_url = player->track_url,
        .player_id = player->owner,
        .player_pid = player->pid,
    };
}

IslandMediaSnapshot island_media_snapshot(const IslandMedia *media)
{
    return snapshot_for(media, media ? media->selected : NULL);
}

void island_media_foreach(const IslandMedia *media, IslandPlayerFunc visit, gpointer data)
{
    if (!media)
        return;
    GList *names = g_hash_table_get_keys(media->players);
    names = g_list_sort(names, (GCompareFunc)g_strcmp0);
    for (GList *item = names; item; item = item->next) {
        Player *player = g_hash_table_lookup(media->players, item->data);
        if (priority(player) == INACTIVE)
            continue;
        const IslandMediaSnapshot snapshot = snapshot_for(media, player);
        visit(&snapshot, data);
    }
    g_list_free(names);
}

gboolean island_media_select(IslandMedia *media, const char *owner)
{
    if (!media)
        return FALSE;
    Player *choice = NULL;
    if (owner) {
        GHashTableIter iter;
        gpointer value;
        g_hash_table_iter_init(&iter, media->players);
        while (g_hash_table_iter_next(&iter, NULL, &value)) {
            Player *player = value;
            if (priority(player) != INACTIVE && g_strcmp0(owner, player->owner) == 0) {
                choice = player;
                break;
            }
        }
        if (!choice)
            return FALSE;
    }
    media->manual = media->player_count > 1 ? choice : NULL;
    set_selected(media, choice ? choice : media->automatic);
    return TRUE;
}

static void send_command(Player *player, const char *interface, const char *method,
                         GVariant *parameters)
{
    /* Pin the command to the same owner whose capabilities we inspected. */
    g_dbus_connection_call(player->media->bus, player->owner, MPRIS_PATH,
        interface, method, parameters, G_VARIANT_TYPE_UNIT,
        G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT_MS, player->cancel, NULL, NULL);
}

void island_media_toggle(IslandMedia *media)
{
    Player *player = media ? media->selected : NULL;
    if (!player)
        return;
    if (player->playback == PLAYING && player->can_pause)
        send_command(player, PLAYER_IFACE, "Pause", NULL);
    else if (player->playback != PLAYING && player->can_play)
        send_command(player, PLAYER_IFACE, "Play", NULL);
}

void island_media_previous(IslandMedia *media)
{
    Player *player = media ? media->selected : NULL;
    if (player && player->can_previous)
        send_command(player, PLAYER_IFACE, "Previous", NULL);
}

void island_media_next(IslandMedia *media)
{
    Player *player = media ? media->selected : NULL;
    if (player && player->can_next)
        send_command(player, PLAYER_IFACE, "Next", NULL);
}

void island_media_seek(IslandMedia *media, double fraction)
{
    Player *player = media ? media->selected : NULL;
    if (!player || !player->can_seek || !isfinite(fraction))
        return;
    long double position = (long double)CLAMP(fraction, 0.0, 1.0) * player->length;
    gint64 target = position >= player->length ? player->length : (gint64)position;
    send_command(player, PLAYER_IFACE, "SetPosition",
                 g_variant_new("(ox)", player->track_id, target));
}

void island_media_cycle(IslandMedia *media)
{
    if (!media || media->player_count < 2)
        return;
    Player *next = NULL;
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, media->players);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        Player *candidate = value;
        if (priority(candidate) != INACTIVE &&
            (!media->manual || g_strcmp0(candidate->name, media->manual->name) > 0) &&
            (!next || g_strcmp0(candidate->name, next->name) < 0))
            next = candidate;
    }
    media->manual = next; /* Past the last player, return to Auto. */
    set_selected(media, next ? next : media->automatic);
}

void island_media_set_hyprctl(IslandMedia *media, const char *path)
{
    if (!media || !g_set_str(&media->hyprctl, path))
        return;
    cancel_lookup(&media->raise_lookup);
    if (path)
        media->raise_lookup = g_cancellable_new();
}

void island_media_focus_pid(IslandMedia *media, guint32 pid)
{
    if (!media || !media->hyprctl || pid <= 1 || pid > G_MAXINT)
        return;
    g_autofree char *selector = g_strdup_printf("hl.dsp.focus({window=\"pid:%u\"})", pid);
    g_autoptr(GSubprocess) command = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_SILENCE, NULL, media->hyprctl,
        "dispatch", selector, NULL);
}

static void focus_owner(GObject *source, GAsyncResult *result, gpointer data)
{
    PidRequest *request = data;
    Player *player = request->player;
    IslandMedia *media = player->media;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(
        G_DBUS_CONNECTION(source), result, NULL);
    if (reply && media && media->selected == player &&
        !g_cancellable_is_cancelled(request->lookup)) {
        guint32 pid;
        g_variant_get(reply, "(u)", &pid);
        island_media_focus_pid(media, pid);
    }
    free_pid_request(request);
}

void island_media_raise(IslandMedia *media)
{
    Player *player = media ? media->selected : NULL;
    if (!player)
        return;
    if (player->can_raise)
        send_command(player, ROOT_IFACE, "Raise", NULL);
    /* Native Raise can select a tab without activating its Wayland workspace. */
    if (media->raise_lookup)
        query_pid(player, media->raise_lookup, focus_owner);
}

void island_media_shuffle(IslandMedia *media)
{
    Player *player = media ? media->selected : NULL;
    if (player && player->can_shuffle)
        send_command(player, PROPERTIES_IFACE, "Set",
                     g_variant_new("(ssv)", PLAYER_IFACE, "Shuffle",
                                   g_variant_new_boolean(!player->shuffle)));
}

void island_media_loop(IslandMedia *media)
{
    Player *player = media ? media->selected : NULL;
    if (player && player->can_loop)
        send_command(player, PROPERTIES_IFACE, "Set",
                     g_variant_new("(ssv)", PLAYER_IFACE, "LoopStatus",
                                   g_variant_new_string(loop_modes[
                                       (player->loop_mode + 1) % G_N_ELEMENTS(loop_modes)])));
}
