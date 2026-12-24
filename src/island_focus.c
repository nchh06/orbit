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
