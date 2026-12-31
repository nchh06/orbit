#include "island_inbox.h"

#include <string.h>

enum {
    MIRROR_CAPACITY = 8,
    APP_BYTES = 128,
    TITLE_BYTES = 256,
    BODY_BYTES = 512,
    DESKTOP_BYTES = 256,
    ICON_BYTES = 256,
};

struct IslandInbox {
    GQueue queue;
    GHashTable *active;
    IslandInboxFilter *filter;
    gboolean hide;
    guint capacity;
};

struct IslandInboxFilter {
    GHashTable *allow, *block;
};

static char *filter_key(const char *value)
{
    if (!value || !g_utf8_validate(value, -1, NULL))
        return NULL;
    char *key = g_utf8_casefold(value, -1);
    g_strstrip(key);
    if (*key)
        return key;
    g_free(key);
    return NULL;
}

static GHashTable *filter_parse(const char *csv)
{
    GHashTable *set = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if (csv) {
        g_auto(GStrv) fields = g_strsplit(csv, ",", -1);
        for (gsize i = 0; fields[i]; i++) {
            char *key = filter_key(fields[i]);
            if (key)
                g_hash_table_add(set, key);
        }
    }
    return set;
}

static gboolean filter_matches(GHashTable *set, const char *app, const char *desktop)
{
    return (app && g_hash_table_contains(set, app)) || (desktop && g_hash_table_contains(set, desktop));
}

IslandInboxFilter *island_inbox_filter_new(const char *allow, const char *block)
{
    IslandInboxFilter *filter = g_new(IslandInboxFilter, 1);
    *filter = (IslandInboxFilter){filter_parse(allow), filter_parse(block)};
    return filter;
}

void island_inbox_filter_free(IslandInboxFilter *filter)
{
    if (!filter)
        return;
    g_hash_table_unref(filter->allow);
    g_hash_table_unref(filter->block);
    g_free(filter);
}

gboolean island_inbox_allows_message(const IslandInbox *inbox, const IslandMessage *message)
{
    const IslandInboxFilter *filter = inbox->filter;
    if (!g_hash_table_size(filter->allow) && !g_hash_table_size(filter->block))
        return TRUE;
    const char *app_key = message->filter_app, *desktop_key = message->filter_desktop;
    return !filter_matches(filter->block, app_key, desktop_key) &&
           (!g_hash_table_size(filter->allow) || filter_matches(filter->allow, app_key, desktop_key));
}

static char *single_line(const char *value, gsize limit)
{
    if (!value)
        return NULL;
    GString *text = g_string_sized_new(MIN(limit, 64));
    gboolean space = FALSE;
    while (*value && text->len < limit) {
        gunichar ch = g_utf8_get_char_validated(value, -1);
        if (ch == (gunichar)-1 || ch == (gunichar)-2)
            break;
        const char *next = g_utf8_next_char(value);
        if (g_unichar_isspace(ch) || g_unichar_iscntrl(ch)) {
            space = text->len > 0;
        } else {
            gsize bytes = (gsize)(next - value);
            if (bytes + space > limit - text->len)
                break;
            if (space)
                g_string_append_c(text, ' ');
            g_string_append_len(text, value, bytes);
            space = FALSE;
        }
        value = next;
    }
    if (text->len)
        return g_string_free(text, FALSE);
    g_string_free(text, TRUE);
    return NULL;
}

static char *theme_icon(const char *value)
{
    if (!value || !*value || !strcmp(value, ".") || !strcmp(value, ".."))
        return NULL;
    /* Accept theme names only, never local paths or URI references. */
    for (gsize i = 0; value[i]; i++) {
        char ch = value[i];
        if (i == ICON_BYTES || !(g_ascii_isalnum(ch) || ch == '_' || ch == '-' || ch == '.'))
            return NULL;
    }
    return g_strdup(value);
}

static const char *string_field(GVariant *dict, const char *key)
{
    const char *value = NULL;
    g_variant_lookup(dict, key, "&s", &value);
    return value;
}

static gboolean has_default_action(GVariant *dict)
{
    g_autoptr(GVariant) actions = g_variant_lookup_value(dict, "actions", G_VARIANT_TYPE_STRING_ARRAY);
    if (!actions)
        return FALSE;
    gsize count = g_variant_n_children(actions);
    for (gsize i = 0; i + 1 < count; i += 2) {
        const char *key;
        g_variant_get_child(actions, i, "&s", &key);
        if (!strcmp(key, "default"))
            return TRUE;
    }
    return FALSE;
}

IslandMessage *island_inbox_decode(const IslandInbox *inbox, GVariant *dict, guint id)
{
    const char *app = string_field(dict, "app_name");
    const char *desktop = string_field(dict, "desktop_entry");
    g_autofree char *app_key = filter_key(app);
    g_autofree char *desktop_key = filter_key(desktop);
    if (!island_inbox_allows_message(inbox,
            &(IslandMessage){.filter_app = app_key, .filter_desktop = desktop_key}))
        return NULL;

    IslandMessage *message = g_new0(IslandMessage, 1);
    message->id = id;
    g_variant_lookup(dict, "arrival_revision", "t", &message->revision);
    message->app = single_line(app, APP_BYTES);
    message->desktop = single_line(desktop, DESKTOP_BYTES);
    message->filter_app = g_steal_pointer(&app_key);
    message->filter_desktop = g_steal_pointer(&desktop_key);
    message->icon = theme_icon(string_field(dict, "icon"));
    message->action = has_default_action(dict);
    g_variant_lookup(dict, "transient", "b", &message->transient);
    g_variant_lookup(dict, "default_timeout", "b", &message->default_timeout);
    g_variant_lookup(dict, "suppress_sound", "b", &message->silent);
    guint8 urgency;
    if (g_variant_lookup(dict, "urgency", "y", &urgency) && urgency == 0)
        message->silent = TRUE;
    if (!inbox->hide) {
        message->title = single_line(string_field(dict, "summary"), TITLE_BYTES);
        message->body = single_line(string_field(dict, "body"), BODY_BYTES);
    }
    return message;
}

void island_inbox_message_free(gpointer data)
{
    IslandMessage *message = data;
    if (!message)
        return;
    g_free(message->app);
    g_free(message->title);
    g_free(message->body);
    g_free(message->desktop);
    g_free(message->icon);
    g_free(message->filter_app);
    g_free(message->filter_desktop);
    g_free(message);
}

static IslandInbox *new_inbox(const char *allow, const char *block, gboolean hide, guint capacity)
{
    IslandInbox *inbox = g_new0(IslandInbox, 1);
    inbox->filter = island_inbox_filter_new(allow, block);
    inbox->hide = hide;
    inbox->capacity = capacity;
    return inbox;
}

IslandInbox *island_inbox_new(const char *allow, const char *block, gboolean hide)
{
    return new_inbox(allow, block, hide, MIRROR_CAPACITY);
}

IslandInbox *island_inbox_new_native(const char *allow, const char *block, gboolean hide)
{
    return new_inbox(allow, block, hide, ISLAND_NATIVE_CAPACITY);
}

void island_inbox_free(IslandInbox *inbox)
{
    if (!inbox)
        return;
    island_inbox_clear(inbox);
    g_clear_pointer(&inbox->active, g_hash_table_unref);
    island_inbox_filter_free(inbox->filter);
    g_free(inbox);
}

void island_inbox_set_filter(IslandInbox *inbox, IslandInboxFilter *filter)
{
    island_inbox_filter_free(inbox->filter);
    inbox->filter = filter;
    for (GList *link = inbox->queue.head; link;) {
        GList *next = link->next;
        const IslandMessage *message = link->data;
        if (!island_inbox_allows_message(inbox, message)) {
            island_inbox_message_free(link->data);
            g_queue_delete_link(&inbox->queue, link);
        }
        link = next;
    }
}

void island_inbox_set_hidden(IslandInbox *inbox, gboolean hide)
{
    inbox->hide = hide;
    if (hide)
        for (GList *link = inbox->queue.head; link; link = link->next) {
            IslandMessage *message = link->data;
            g_clear_pointer(&message->title, g_free);
            g_clear_pointer(&message->body, g_free);
        }
}

static GList *find_message(GQueue *queue, guint id)
{
    for (GList *link = queue->head; link; link = link->next) {
        const IslandMessage *message = link->data;
        if (message->id == id)
            return link;
    }
    return NULL;
}

static void enqueue(GQueue *queue, IslandMessage *message, guint capacity)
{
    if (queue->length == capacity)
        island_inbox_message_free(g_queue_pop_head(queue));
    g_queue_push_tail(queue, message);
}

static void update(IslandInbox *inbox, GVariant *list, gboolean boundary)
{
    if (!list || !g_variant_is_of_type(list, G_VARIANT_TYPE("aa{sv}")))
        return;

    GHashTable *active = g_hash_table_new(g_direct_hash, g_direct_equal);
    /* Keep new messages separate until closed messages have been removed. */
    GQueue pending = G_QUEUE_INIT;
    GVariantIter iter;
    g_variant_iter_init(&iter, list);
    GVariant *dict;
    while ((dict = g_variant_iter_next_value(&iter))) {
        g_autoptr(GVariant) entry = dict;
        guint id;
        if (!g_variant_lookup(entry, "id", "u", &id) || !id ||
            !g_hash_table_add(active, GUINT_TO_POINTER(id)) || !inbox->active)
            continue;

        GList *link = find_message(&inbox->queue, id);
        if (link) {
            IslandMessage *replacement = island_inbox_decode(inbox, entry, id);
            island_inbox_message_free(link->data);
            if (replacement)
                link->data = replacement;
            else
                g_queue_delete_link(&inbox->queue, link);
        } else if (!boundary && !g_hash_table_contains(inbox->active, GUINT_TO_POINTER(id))) {
            IslandMessage *message = island_inbox_decode(inbox, entry, id);
            if (message)
                enqueue(&pending, message, inbox->capacity);
        }
    }

    for (GList *link = inbox->queue.head; link;) {
        GList *next = link->next;
        IslandMessage *message = link->data;
        if (!g_hash_table_contains(active, GUINT_TO_POINTER(message->id))) {
            g_queue_delete_link(&inbox->queue, link);
            island_inbox_message_free(message);
        }
        link = next;
    }
    while (!g_queue_is_empty(&pending))
        enqueue(&inbox->queue, g_queue_pop_head(&pending), inbox->capacity);
    g_clear_pointer(&inbox->active, g_hash_table_unref);
    inbox->active = active;
}

void island_inbox_update(IslandInbox *inbox, GVariant *list)
{
    update(inbox, list, FALSE);
}

void island_inbox_update_boundary(IslandInbox *inbox, GVariant *list)
{
    update(inbox, list, TRUE);
}

const IslandMessage *island_inbox_peek(IslandInbox *inbox)
{
    return g_queue_peek_head(&inbox->queue);
}

const IslandMessage *island_inbox_at(const IslandInbox *inbox, guint index)
{
    return g_list_nth_data(inbox->queue.head, index);
}

void island_inbox_remove(IslandInbox *inbox, guint id)
{
    GList *link = find_message(&inbox->queue, id);
    if (link) {
        island_inbox_message_free(link->data);
        g_queue_delete_link(&inbox->queue, link);
    }
}

void island_inbox_pop(IslandInbox *inbox)
{
    island_inbox_message_free(g_queue_pop_head(&inbox->queue));
}

void island_inbox_clear(IslandInbox *inbox)
{
    g_queue_clear_full(&inbox->queue, island_inbox_message_free);
}
