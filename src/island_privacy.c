#define _GNU_SOURCE
#include "island_privacy.h"

#include <errno.h>
#include <glib-unix.h>
#include <string.h>

/* PipeWire's SPA headers and method macros use GNU C extensions. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <pipewire/extensions/protocol-native.h>
#include <pipewire/impl-module.h>
#include <pipewire/pipewire.h>
#include <pipewire/protocol.h>
#pragma GCC diagnostic pop

typedef enum {
    NODE_OTHER,
    NODE_MIC,
    NODE_CAMERA,
    NODE_SCREEN,
    NODE_AUDIO_INPUT,
    NODE_VIDEO_INPUT,
} NodeKind;

typedef struct {
    struct pw_proxy *proxy;
    struct spa_hook hook;
    gboolean is_link, running;
    NodeKind kind;
    guint output, input;
} PrivacyObject;

typedef enum {
    BASELINE_REGISTRY,
    BASELINE_OBJECTS,
    BASELINE_READY,
} Baseline;

struct IslandPrivacy {
    GHashTable *objects;
    struct pw_loop *loop;
    struct pw_context *context;
    struct pw_core *core;
    struct pw_registry *registry;
    struct spa_hook core_hook, registry_hook;
    guint io_source, startup_source;
    guint retry_source, retry_ms;
    int sync_seq;
    Baseline baseline;
    gboolean initialized, disconnected, published;
    guint active;
    void (*changed)(guint mask, gpointer data);
    void (*lost)(gpointer data);
    gpointer data;
};

/* Internal metadata path shared with the synthetic tests. */
IslandPrivacy *island_privacy_metadata_new(void (*changed)(guint, gpointer), gpointer data);
void island_privacy_metadata_node(IslandPrivacy *privacy, const struct pw_node_info *info);
void island_privacy_metadata_link(IslandPrivacy *privacy, const struct pw_link_info *info);
void island_privacy_metadata_remove(IslandPrivacy *privacy, guint id);
void island_privacy_metadata_publish(IslandPrivacy *privacy);

static const char *property(const struct spa_dict *props, const char *key)
{
    return props ? spa_dict_lookup(props, key) : NULL;
}

static gboolean boolean_property(const struct spa_dict *props, const char *key)
{
    const char *value = property(props, key);
    return value && spa_atob(value);
}

static gboolean screen_label(const char *value)
{
    if (!value)
        return FALSE;
    static const char *const prefixes[] = {
        "xdpw-stream", "xdph-streaming", "kwin-screencast", "mutter-screen-cast",
        "gsr-default", "screen cast", "screen capture", "desktop capture",
        "window capture", "monitor capture", "game capture",
    };
    static const char *const markers[] = {
        "screencast", "screen-cast", "screen-capture", "desktop-capture",
        "window-capture", "monitor-capture", "game-capture",
    };
    g_autofree char *lower = g_ascii_strdown(value, -1);
    for (gsize i = 0; i < G_N_ELEMENTS(prefixes); i++)
        if (g_str_has_prefix(lower, prefixes[i]))
            return TRUE;
    for (gsize i = 0; i < G_N_ELEMENTS(markers); i++)
        if (strstr(lower, markers[i]))
            return TRUE;
    return FALSE;
}

static gboolean class_is(const char *value, const char *expected)
{
    return g_strcmp0(value, expected) == 0;
}

static NodeKind classify(const struct spa_dict *props, const char *media_class)
{
    if (class_is(media_class, "Stream/Input/Audio")) {
        const char *group = property(props, PW_KEY_NODE_LINK_GROUP);
        /* As in Noctalia, internal, passive and sink-monitor streams are not
         * microphone consumers. The link must also originate at a source. */
        if ((group && *group) || boolean_property(props, PW_KEY_NODE_PASSIVE) ||
            boolean_property(props, PW_KEY_STREAM_CAPTURE_SINK))
            return NODE_OTHER;
        return NODE_AUDIO_INPUT;
    }
    if (class_is(media_class, "Audio/Source") || class_is(media_class, "Audio/Source/Virtual"))
        return NODE_MIC;
    if (class_is(media_class, "Stream/Input/Video"))
        return NODE_VIDEO_INPUT;

    gboolean video_source = class_is(media_class, "Video/Source");
    if (!video_source && !class_is(media_class, "Stream/Output/Video"))
        return NODE_OTHER;

    const char *role = property(props, PW_KEY_MEDIA_ROLE);
    const char *api = property(props, PW_KEY_DEVICE_API);
    if (class_is(api, "v4l2") || class_is(api, "libcamera"))
        return NODE_CAMERA;
    if (class_is(role, "Screen") || class_is(role, "ScreenCast") ||
        screen_label(property(props, PW_KEY_NODE_NAME)) ||
        screen_label(property(props, PW_KEY_MEDIA_NAME)))
        return NODE_SCREEN;
    return video_source || class_is(role, "Camera") ? NODE_CAMERA : NODE_OTHER;
}

static gboolean relevant_node(const char *media_class)
{
    /* An omitted class can still be supplied by the first node info. */
    return !media_class || class_is(media_class, "Stream/Input/Audio") ||
           class_is(media_class, "Audio/Source") || class_is(media_class, "Audio/Source/Virtual") ||
           class_is(media_class, "Stream/Input/Video") || class_is(media_class, "Video/Source") ||
           class_is(media_class, "Stream/Output/Video");
}

static void object_free(gpointer data)
{
    PrivacyObject *object = data;
    if (object->proxy) {
        spa_hook_remove(&object->hook);
        pw_proxy_destroy(object->proxy);
    }
    g_free(object);
}

static PrivacyObject *find_object(IslandPrivacy *privacy, guint id)
{
    return g_hash_table_lookup(privacy->objects, GUINT_TO_POINTER(id));
}

static PrivacyObject *ensure_object(IslandPrivacy *privacy, guint id, gboolean is_link)
{
    PrivacyObject *object = find_object(privacy, id);
    if (!object) {
        object = g_new0(PrivacyObject, 1);
        object->is_link = is_link;
        g_hash_table_insert(privacy->objects, GUINT_TO_POINTER(id), object);
    }
    return object;
}

void island_privacy_metadata_node(IslandPrivacy *privacy, const struct pw_node_info *info)
{
    PrivacyObject *object = ensure_object(privacy, info->id, FALSE);
    if (info->change_mask & PW_NODE_CHANGE_MASK_STATE)
        object->running = info->state == PW_NODE_STATE_RUNNING;
    if ((info->change_mask & PW_NODE_CHANGE_MASK_PROPS) && info->props)
        object->kind = classify(info->props, property(info->props, PW_KEY_MEDIA_CLASS));
}

void island_privacy_metadata_link(IslandPrivacy *privacy, const struct pw_link_info *info)
{
    PrivacyObject *object = ensure_object(privacy, info->id, TRUE);
    object->output = info->output_node_id;
    object->input = info->input_node_id;
    if (info->change_mask & PW_LINK_CHANGE_MASK_STATE)
        object->running = info->state == PW_LINK_STATE_ACTIVE;
}

void island_privacy_metadata_remove(IslandPrivacy *privacy, guint id)
{
    g_hash_table_remove(privacy->objects, GUINT_TO_POINTER(id));
}

static guint capture_mask(IslandPrivacy *privacy)
{
    guint mask = 0;
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, privacy->objects);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        const PrivacyObject *link = value;
        if (!link->is_link || !link->running)
            continue;
        const PrivacyObject *source = find_object(privacy, link->output);
        const PrivacyObject *consumer = find_object(privacy, link->input);
        if (!source || !consumer || !source->running || !consumer->running)
            continue;
        if (consumer->kind == NODE_AUDIO_INPUT && source->kind == NODE_MIC)
            mask |= ISLAND_PRIVACY_MIC;
        if (consumer->kind == NODE_VIDEO_INPUT && source->kind == NODE_CAMERA)
            mask |= ISLAND_PRIVACY_CAMERA;
        if (consumer->kind == NODE_VIDEO_INPUT && source->kind == NODE_SCREEN)
            mask |= ISLAND_PRIVACY_SCREEN;
    }
    return mask;
}

void island_privacy_metadata_publish(IslandPrivacy *privacy)
{
    const guint mask = capture_mask(privacy);
    if (privacy->published && mask == privacy->active)
        return;
    privacy->active = mask;
    privacy->published = TRUE;
    if (privacy->changed)
        privacy->changed(mask, privacy->data);
}

static void node_info(void *data, const struct pw_node_info *info)
{
    island_privacy_metadata_node(data, info);
}

static void link_info(void *data, const struct pw_link_info *info)
{
    island_privacy_metadata_link(data, info);
}

static const struct pw_node_events node_events = {
    .version = PW_VERSION_NODE_EVENTS,
    .info = node_info,
};

static const struct pw_link_events link_events = {
    .version = PW_VERSION_LINK_EVENTS,
    .info = link_info,
};

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
static void registry_global(void *data, uint32_t id, uint32_t permissions, const char *type,
                            uint32_t version, const struct spa_dict *props)
{
    IslandPrivacy *privacy = data;
    gboolean is_link = strcmp(type, PW_TYPE_INTERFACE_Link) == 0;
    const char *media_class = property(props, PW_KEY_MEDIA_CLASS);
    if (!(permissions & PW_PERM_R) ||
        (!is_link && (strcmp(type, PW_TYPE_INTERFACE_Node) != 0 || !relevant_node(media_class))))
        return;

    PrivacyObject *object = ensure_object(privacy, id, is_link);
    if (object->proxy)
        return;
    if (!is_link)
        object->kind = classify(props, media_class);
    const uint32_t bind_version = is_link ? PW_VERSION_LINK : PW_VERSION_NODE;
    object->proxy = pw_registry_bind(privacy->registry, id, type, MIN(version, bind_version), 0);
    if (!object->proxy || (is_link
            ? pw_link_add_listener((struct pw_link *)object->proxy, &object->hook, &link_events, privacy)
            : pw_node_add_listener((struct pw_node *)object->proxy, &object->hook, &node_events, privacy)) < 0)
        island_privacy_metadata_remove(privacy, id);
}

static void registry_remove(void *data, uint32_t id)
{
    island_privacy_metadata_remove(data, id);
}

static const struct pw_registry_events registry_events = {
    .version = PW_VERSION_REGISTRY_EVENTS,
    .global = registry_global,
    .global_remove = registry_remove,
};

static void core_done(void *data, uint32_t id, int seq)
{
    IslandPrivacy *privacy = data;
    if (id != PW_ID_CORE || seq != privacy->sync_seq)
        return;
    if (privacy->baseline == BASELINE_REGISTRY) {
        /* Binding occurs in registry callbacks. A second barrier orders their
         * initial node/link info before we publish the baseline. */
        privacy->baseline = BASELINE_OBJECTS;
        privacy->sync_seq = pw_core_sync(privacy->core, PW_ID_CORE, 0);
        if (privacy->sync_seq < 0)
            privacy->disconnected = TRUE;
    } else if (privacy->baseline == BASELINE_OBJECTS) {
        privacy->baseline = BASELINE_READY;
    }
}

static void core_error(void *data, uint32_t id, int seq, int res, const char *message)
{
    IslandPrivacy *privacy = data;
    (void)seq;
    (void)res;
    (void)message;
    if (id == PW_ID_CORE)
        privacy->disconnected = TRUE;
}

static const struct pw_core_events core_events = {
    .version = PW_VERSION_CORE_EVENTS,
    .done = core_done,
    .error = core_error,
};
#pragma GCC diagnostic pop

static void disconnect_server(IslandPrivacy *privacy)
{
    g_clear_handle_id(&privacy->startup_source, g_source_remove);
    g_clear_handle_id(&privacy->io_source, g_source_remove);
    g_hash_table_remove_all(privacy->objects);
    if (privacy->registry) {
        spa_hook_remove(&privacy->registry_hook);
        pw_proxy_destroy((struct pw_proxy *)privacy->registry);
        privacy->registry = NULL;
    }
    if (privacy->core) {
        spa_hook_remove(&privacy->core_hook);
        pw_core_disconnect(privacy->core);
        privacy->core = NULL;
    }
    g_clear_pointer(&privacy->context, pw_context_destroy);
    g_clear_pointer(&privacy->loop, pw_loop_destroy);
}

static gboolean connect_server(gpointer data);

static gboolean startup_failed(gpointer data)
{
    IslandPrivacy *privacy = data;
    privacy->startup_source = 0;
    disconnect_server(privacy);
    const gboolean was_ready = privacy->published;
    privacy->published = FALSE;
    privacy->active = 0;
    privacy->retry_source = g_timeout_add(privacy->retry_ms, connect_server, privacy);
    privacy->retry_ms = MIN(privacy->retry_ms * 2, 30000u);
    if (was_ready && privacy->lost)
        privacy->lost(privacy->data);
    return G_SOURCE_REMOVE;
}

static gboolean dispatch_pipewire(gint fd, GIOCondition condition, gpointer data)
{
    IslandPrivacy *privacy = data;
    (void)fd;
    if (!(condition & (G_IO_HUP | G_IO_ERR | G_IO_NVAL))) {
        pw_loop_enter(privacy->loop);
        int result = pw_loop_iterate(privacy->loop, 0);
        pw_loop_leave(privacy->loop);
        if (!privacy->disconnected && (result >= 0 || result == -EINTR || result == -EAGAIN)) {
            if (privacy->baseline == BASELINE_READY) {
                g_clear_handle_id(&privacy->startup_source, g_source_remove);
                privacy->retry_ms = 500;
                island_privacy_metadata_publish(privacy);
            }
            return G_SOURCE_CONTINUE;
        }
    }
    privacy->io_source = 0;
    g_clear_handle_id(&privacy->startup_source, g_source_remove);
    return startup_failed(privacy);
}

IslandPrivacy *island_privacy_metadata_new(void (*changed)(guint, gpointer), gpointer data)
{
    IslandPrivacy *privacy = g_new0(IslandPrivacy, 1);
    privacy->objects = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, object_free);
    privacy->changed = changed;
    privacy->data = data;
    return privacy;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
static gboolean connect_server(gpointer data)
{
    IslandPrivacy *privacy = data;
    privacy->retry_source = 0;
    privacy->baseline = BASELINE_REGISTRY;
    privacy->disconnected = FALSE;
    privacy->loop = pw_loop_new(NULL);
    if (!privacy->loop)
        goto unavailable;
    /* Only the native metadata protocol; no local devices, processing, RT or D-Bus. */
    struct pw_properties *props = pw_properties_new(
        PW_KEY_CONFIG_NAME, "null", "context.modules.allow-empty", "true",
        "context.num-data-loops", "0", "support.dbus", "false", NULL);
    if (!props)
        goto unavailable;
    privacy->context = pw_context_new(privacy->loop, props, 0);
    if (!privacy->context ||
        (!pw_context_find_protocol(privacy->context, PW_TYPE_INFO_PROTOCOL_Native) &&
         !pw_context_load_module(privacy->context, "libpipewire-module-protocol-native", NULL, NULL)))
        goto unavailable;
    privacy->core = pw_context_connect(privacy->context, NULL, 0);
    if (!privacy->core || pw_core_add_listener(privacy->core, &privacy->core_hook, &core_events, privacy) < 0)
        goto unavailable;
    privacy->registry = pw_core_get_registry(privacy->core, PW_VERSION_REGISTRY, 0);
    if (!privacy->registry ||
        pw_registry_add_listener(privacy->registry, &privacy->registry_hook, &registry_events, privacy) < 0)
        goto unavailable;
    privacy->sync_seq = pw_core_sync(privacy->core, PW_ID_CORE, 0);
    int fd = pw_loop_get_fd(privacy->loop);
    if (privacy->sync_seq < 0 || fd < 0)
        goto unavailable;
    privacy->io_source = g_unix_fd_add(fd, G_IO_IN | G_IO_HUP | G_IO_ERR | G_IO_NVAL,
                                      dispatch_pipewire, privacy);
    privacy->startup_source = g_timeout_add_seconds(5, startup_failed, privacy);
    return G_SOURCE_REMOVE;

unavailable:
    return startup_failed(privacy);
}
#pragma GCC diagnostic pop

IslandPrivacy *island_privacy_new(void (*changed)(guint, gpointer),
                                  void (*lost)(gpointer), gpointer data)
{
    IslandPrivacy *privacy = island_privacy_metadata_new(changed, data);
    pw_init(NULL, NULL);
    privacy->initialized = TRUE;
    privacy->lost = lost;
    privacy->retry_ms = 500;
    connect_server(privacy);
    return privacy;
}

guint island_privacy_active(IslandPrivacy *privacy)
{
    return privacy ? privacy->active : 0;
}

void island_privacy_free(IslandPrivacy *privacy)
{
    if (!privacy)
        return;
    g_clear_handle_id(&privacy->retry_source, g_source_remove);
    disconnect_server(privacy);
    if (privacy->initialized)
        pw_deinit();
    g_hash_table_unref(privacy->objects);
    g_free(privacy);
}
