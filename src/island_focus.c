#include "island_focus.h"

#include <json-glib/json-glib.h>

static JsonArray *read_array(JsonParser *parser, const char *data)
{
    if (!data || !json_parser_load_from_data(parser, data, -1, NULL))
        return NULL;
    JsonNode *root = json_parser_get_root(parser);
    return root && JSON_NODE_HOLDS_ARRAY(root) ? json_node_get_array(root) : NULL;
}

static JsonNode *field(JsonObject *object, const char *key, GType type)
{
    JsonNode *node = json_object_get_member(object, key);
    return node && json_node_get_value_type(node) == type ? node : NULL;
}

static const char *text(JsonObject *object, const char *key)
{
    JsonNode *node = field(object, key, G_TYPE_STRING);
    return node ? json_node_get_string(node) : "";
}

static JsonNode *workspace(JsonObject *object, const char *key)
{
    JsonNode *node = json_object_get_member(object, key);
    return node && JSON_NODE_HOLDS_OBJECT(node)
        ? field(json_node_get_object(node), "id", G_TYPE_INT64) : NULL;
}

static gboolean listed(char **names, const char *current, const char *initial)
{
    for (guint i = 0; names[i]; ++i) {
        const char *name = g_strstrip(names[i]);
        if (*name && (!g_ascii_strcasecmp(name, current) || !g_ascii_strcasecmp(name, initial)))
            return TRUE;
    }
    return FALSE;
}

static gboolean game_class(const char *name)
{
    if (!g_ascii_strcasecmp(name, "gamescope"))
        return TRUE;
    const gsize length = sizeof("steam_app_") - 1;
    if (g_ascii_strncasecmp(name, "steam_app_", length) || !name[length])
        return FALSE;
    for (const char *suffix = name + length; *suffix; ++suffix)
        if (!g_ascii_isdigit(*suffix))
            return FALSE;
    return TRUE;
}

static gboolean visible(JsonObject *client, gint64 output, gint64 active)
{
    JsonNode *monitor = field(client, "monitor", G_TYPE_INT64);
    JsonNode *mapped = field(client, "mapped", G_TYPE_BOOLEAN);
    JsonNode *hidden = field(client, "hidden", G_TYPE_BOOLEAN);
    JsonNode *pinned = field(client, "pinned", G_TYPE_BOOLEAN);
    JsonNode *space = workspace(client, "workspace");
    return monitor && json_node_get_int(monitor) == output &&
           mapped && json_node_get_boolean(mapped) && hidden && !json_node_get_boolean(hidden) &&
           ((space && json_node_get_int(space) == active) || (pinned && json_node_get_boolean(pinned)));
}

GHashTable *island_focus_outputs(const char *monitors_json, const char *clients_json,
    gboolean fullscreen, gboolean games, const char *game_apps, const char *exceptions)
{
    GHashTable *result = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if (!fullscreen && !games)
        return result;
    g_autoptr(JsonParser) outputs_parser = json_parser_new();
    g_autoptr(JsonParser) windows_parser = json_parser_new();
    JsonArray *outputs = read_array(outputs_parser, monitors_json);
    JsonArray *windows = read_array(windows_parser, clients_json);
    if (!outputs || !windows)
        return result;
    g_auto(GStrv) extra = g_strsplit(game_apps ? game_apps : "", ",", -1);
    g_auto(GStrv) exempt = g_strsplit(exceptions ? exceptions : "", ",", -1);
    for (guint i = 0; i < json_array_get_length(outputs); ++i) {
        JsonNode *node = json_array_get_element(outputs, i);
        if (!JSON_NODE_HOLDS_OBJECT(node))
            continue;
        JsonObject *monitor = json_node_get_object(node);
        const char *connector = text(monitor, "name");
        JsonNode *id = field(monitor, "id", G_TYPE_INT64);
        JsonNode *space = workspace(monitor, "activeWorkspace");
        JsonNode *special = workspace(monitor, "specialWorkspace");
        if (special && json_node_get_int(special) != 0)
            space = special;
        if (!*connector || !id || !space)
            continue;
        IslandFocus mode = ISLAND_FOCUS_NORMAL;
        for (guint j = 0; j < json_array_get_length(windows); ++j) {
            node = json_array_get_element(windows, j);
            if (!JSON_NODE_HOLDS_OBJECT(node))
                continue;
            JsonObject *client = json_node_get_object(node);
            if (!visible(client, json_node_get_int(id), json_node_get_int(space)))
                continue;
            const char *current = text(client, "class");
            const char *initial = text(client, "initialClass");
            if (listed(exempt, current, initial))
                continue;
            if (games && (game_class(current) || game_class(initial) || listed(extra, current, initial))) {
                mode = ISLAND_FOCUS_GAME;
                break;
            }
            JsonNode *state = field(client, "fullscreen", G_TYPE_INT64);
            /* Hyprland's internal state, not fullscreenClient: 1 is maximized. */
            if (fullscreen && state && (json_node_get_int(state) == 2 || json_node_get_int(state) == 3))
                mode = ISLAND_FOCUS_FULLSCREEN;
        }
        if (mode != ISLAND_FOCUS_NORMAL)
            g_hash_table_insert(result, g_strdup(connector), GINT_TO_POINTER(mode));
    }
    return result;
}

static gboolean safe_address(const char *address)
{
    if (!g_str_has_prefix(address, "0x") || !address[2])
        return FALSE;
    for (const char *p = address + 2; *p; ++p)
        if (!g_ascii_isxdigit(*p))
            return FALSE;
    return TRUE;
}

static gboolean same_class(const char *name, const char *identity)
{
    return *name && identity && *identity && !g_ascii_strcasecmp(name, identity);
}

/* NULL means uncertain, "" means no match. Any match that cannot be focused
 * still counts: launching another copy could duplicate an existing window. */
static const char *target_for(JsonArray *windows, const char *desktop_class,
    const char *wm_class, guint32 pid)
{
    const char *target = NULL;
    for (guint i = 0; i < json_array_get_length(windows); ++i) {
        JsonNode *item = json_array_get_element(windows, i);
        if (!JSON_NODE_HOLDS_OBJECT(item))
            return NULL;
        JsonObject *client = json_node_get_object(item);

        if (pid) {
            JsonNode *client_pid = field(client, "pid", G_TYPE_INT64);
            if (!client_pid || json_node_get_int(client_pid) <= 0 ||
                json_node_get_int(client_pid) > G_MAXUINT32)
                return NULL;
            if (json_node_get_int(client_pid) != pid)
                continue;
        } else {
            const char *current = text(client, "class");
            const char *initial = text(client, "initialClass");
            if ((!*current && !*initial) ||
                (json_object_has_member(client, "class") && !field(client, "class", G_TYPE_STRING)) ||
                (json_object_has_member(client, "initialClass") && !field(client, "initialClass", G_TYPE_STRING)))
                return NULL;
            if (!same_class(current, desktop_class) && !same_class(initial, desktop_class) &&
                !same_class(current, wm_class) && !same_class(initial, wm_class))
                continue;
        }

        JsonNode *mapped = field(client, "mapped", G_TYPE_BOOLEAN);
        JsonNode *hidden = field(client, "hidden", G_TYPE_BOOLEAN);
        const char *address = text(client, "address");
        if (target || !mapped || !json_node_get_boolean(mapped) ||
            !hidden || json_node_get_boolean(hidden) || !safe_address(address))
            return NULL;
        target = address;
    }
    return target ? target : "";
}

char *island_focus_target(const char *clients_json, const char *desktop_id,
    const char *wm_class, guint32 sender_pid)
{
    if (!clients_json)
        return NULL;
    /* JSON-GLib exposes strings as NUL-terminated; a decoded NUL could hide
     * part of an address or class from validation. Skip escaped backslashes. */
    for (const char *p = clients_json; *p; ++p)
        if (*p == '\\' && p[1]) {
            if (g_str_has_prefix(p + 1, "u0000"))
                return NULL;
            ++p;
        }

    g_autofree char *desktop_class = g_strdup(desktop_id ? desktop_id : "");
    gsize length = strlen(desktop_class);
    const gsize suffix = sizeof(".desktop") - 1;
    if (length >= suffix && !g_ascii_strcasecmp(desktop_class + length - suffix, ".desktop"))
        desktop_class[length - suffix] = '\0';
    gboolean have_class = *desktop_class || (wm_class && *wm_class);
    if (!sender_pid && !have_class)
        return NULL;

    g_autoptr(JsonParser) parser = json_parser_new();
#if JSON_CHECK_VERSION(1, 10, 0)
    json_parser_set_strict(parser, TRUE);
#endif
    JsonArray *windows = read_array(parser, clients_json);
    if (!windows)
        return NULL;

    if (sender_pid) {
        const char *address = target_for(windows, NULL, NULL, sender_pid);
        if (!address || *address || !have_class)
            return g_strdup(address);
    }
    return g_strdup(target_for(windows, desktop_class, wm_class, 0));
}
