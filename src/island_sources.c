#include "island_sources.h"

#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

enum { MAX_ROWS = 128, MAX_HINTS = 64, AUDIO_TIMEOUT_MS = 350, TAB_TIMEOUT_MS = 3000 };

typedef struct {
    char *owner;
    guint32 pid, ordinal;
} Target;

typedef struct {
    IslandSources *sources;
    GSubprocess *child;
    guint timeout;
    guint32 focus_pid;
    gboolean cover_raise;
} Request;

struct IslandSources {
    IslandMedia *media;
    IslandAudio *audio;
    char *helper;
    GSourceFunc changed;
    gpointer data;
    IslandSourceRow rows[MAX_ROWS];
    Target targets[MAX_ROWS];
    int count;
    Request *pending;
    GString *input;
    GHashTable *apps;
    guint audio_timeout, hints;
    guint64 cover_revision;
    char *cover_title;
    guint32 cover_pid;
};

static void reset_rows(IslandSources *s)
{
    for (int i = 0; i < s->count; i++) {
        g_free((char *)s->rows[i].label);
        g_free((char *)s->rows[i].detail);
        g_free(s->targets[i].owner);
    }
    s->count = 0;
    s->hints = 0;
    g_hash_table_remove_all(s->apps);
    g_string_truncate(s->input, 0);
}

static void cancel(IslandSources *s)
{
    if (s->audio_timeout) {
        g_clear_handle_id(&s->audio_timeout, g_source_remove);
        island_audio_cancel_streams(s->audio);
    }
    if (s->pending) {
        Request *request = g_steal_pointer(&s->pending);
        request->sources = NULL;
        g_clear_handle_id(&request->timeout, g_source_remove);
        g_subprocess_force_exit(request->child);
    }
    g_clear_pointer(&s->cover_title, g_free);
    s->cover_revision = 0;
    s->cover_pid = 0;
}

IslandSources *island_sources_new(IslandMedia *media, IslandAudio *audio,
                                  const char *helper, GSourceFunc changed, gpointer data)
{
    IslandSources *s = g_new0(IslandSources, 1);
    s->media = media;
    s->audio = audio;
    s->changed = changed;
    s->data = data;
    s->input = g_string_new(NULL);
    s->apps = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    island_sources_set_helper(s, helper);
    return s;
}

void island_sources_close(IslandSources *s)
{
    if (!s)
        return;
    cancel(s);
    reset_rows(s);
}

gboolean island_sources_set_helper(IslandSources *s, const char *helper)
{
    if (!s || !g_set_str(&s->helper, helper))
        return FALSE;
    island_sources_close(s);
    island_media_set_tab_pids(s->media, helper != NULL);
    return TRUE;
}

void island_sources_cancel_switcher(IslandSources *s)
{
    if (s && (!s->pending || !s->pending->cover_raise))
        island_sources_close(s);
}

void island_sources_cancel_raise(IslandSources *s)
{
    if (s && s->pending && s->pending->cover_raise)
        island_sources_close(s);
}

void island_sources_free(IslandSources *s)
{
    if (!s)
        return;
    island_sources_close(s);
    g_string_free(s->input, TRUE);
    g_hash_table_unref(s->apps);
    g_free(s->helper);
    g_free(s);
}

void island_sources_snapshot(const IslandSources *s, IslandScene *scene)
{
    scene->sources = s->rows;
    scene->source_count = s->count;
    scene->sources_loading = s->pending || s->audio_timeout;
}

static void hint(IslandSources *s, guint32 pid, const char *app, const char *title)
{
    if (pid < 2 || s->hints >= MAX_HINTS)
        return;
    if (!title || !g_utf8_validate(title, -1, NULL) || strlen(title) > 4096 ||
        !g_ascii_strcasecmp(title, "Playback") || !g_ascii_strcasecmp(title, "AudioStream"))
        title = "";
    if (!app || !*app || !g_utf8_validate(app, -1, NULL))
        app = "Ứng dụng";
    g_autofree char *encoded = g_base64_encode((const guchar *)title, strlen(title));
    g_string_append_printf(s->input, "%u\t%s\n", pid, encoded);
    if (!g_hash_table_contains(s->apps, GUINT_TO_POINTER(pid)))
        g_hash_table_insert(s->apps, GUINT_TO_POINTER(pid), g_utf8_substring(app, 0, MIN(80, g_utf8_strlen(app, -1))));
    s->hints++;
}

static void append_player(const IslandMediaSnapshot *m, gpointer data)
{
    IslandSources *s = data;
    if (s->count >= MAX_ROWS)
        return;
    const IslandMediaSnapshot selected = island_media_snapshot(s->media);
    int i = s->count++;
    s->rows[i] = (IslandSourceRow){
        .label = g_strdup(m->title ? m->title : m->player_name),
        .detail = m->playing ? g_strdup(m->player_name) :
            g_strdup_printf("%s · Tạm dừng", m->player_name),
        .active = selected.manual_player && !g_strcmp0(selected.player_id, m->player_id),
        .playing = m->playing,
    };
    s->targets[i] = (Target){ .owner = g_strdup(m->player_id) };
    if (s->helper)
        hint(s, m->player_pid, m->player_name, m->title);
}

static void append_tabs(IslandSources *s, const char *output)
{
    g_auto(GStrv) lines = g_strsplit(output, "\n", MAX_ROWS + 1);
    for (int n = 0; lines[n] && s->count < MAX_ROWS; n++) {
        g_auto(GStrv) fields = g_strsplit(lines[n], "\t", 3);
        guint64 pid, ordinal;
        if (g_strv_length(fields) != 3 ||
            !g_ascii_string_to_unsigned(fields[0], 10, 2, G_MAXINT, &pid, NULL) ||
            !g_ascii_string_to_unsigned(fields[1], 10, 0, G_MAXINT, &ordinal, NULL))
            continue;
        const char *app = g_hash_table_lookup(s->apps, GUINT_TO_POINTER((guint)pid));
        gsize len;
        g_autofree guchar *bytes = g_base64_decode(fields[2], &len);
        if (!app || !len || len > 4096 || !g_utf8_validate((char *)bytes, len, NULL))
            continue;
        int i = s->count++;
        s->rows[i] = (IslandSourceRow){
            .label = g_strndup((char *)bytes, len),
            .detail = g_strdup_printf("Mở tab · %s", app),
        };
        s->targets[i] = (Target){ .pid = pid, .ordinal = ordinal };
    }
}

static gboolean expire(gpointer data)
{
    Request *request = data;
    request->timeout = 0;
    g_subprocess_force_exit(request->child);
    return G_SOURCE_REMOVE;
}

static void run_helper(IslandSources *s, const Target *tab, const char *label);

static void completed(GObject *object, GAsyncResult *result, gpointer data)
{
    Request *request = data;
    IslandSources *s = request->sources;
    g_autofree char *output = NULL;
    const gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(object), result,
        &output, NULL, NULL) && g_subprocess_get_successful(request->child);
    g_clear_handle_id(&request->timeout, g_source_remove);
    guint32 focus_pid = request->focus_pid;
    g_object_unref(request->child);
    g_free(request);
    if (!s)
        return;
    s->pending = NULL;
    if (focus_pid) {
        if (ok)
            island_media_focus_pid(s->media, focus_pid);
        reset_rows(s);
        return;
    }
    if (ok && output)
        append_tabs(s, output);
    if (s->cover_title) {
        /* A tab marked audible isn't necessarily the track shown on the cover. */
        IslandMediaSnapshot now = island_media_snapshot(s->media);
        if (now.track_revision == s->cover_revision && now.player_pid == s->cover_pid &&
            !g_strcmp0(now.title, s->cover_title) && s->count == 1 &&
            s->targets[0].pid == s->cover_pid)
            run_helper(s, &s->targets[0], s->rows[0].label);
        g_clear_pointer(&s->cover_title, g_free);
        reset_rows(s);
    } else {
        s->changed(s->data);
    }
}

static void run_helper(IslandSources *s, const Target *tab, const char *label)
{
    char pid[16], ordinal[16];
    if (tab) {
        g_snprintf(pid, sizeof pid, "%u", tab->pid);
        g_snprintf(ordinal, sizeof ordinal, "%u", tab->ordinal);
        g_string_truncate(s->input, 0);
        s->hints = 0;
        hint(s, tab->pid, NULL, label);
    }
    GSubprocess *child = g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL,
        s->helper, tab ? "select" : s->cover_title ? "match" : "list",
        tab ? pid : NULL, tab ? ordinal : NULL, NULL);
    if (!child)
        return;
    Request *request = g_new0(Request, 1);
    request->sources = s;
    request->child = child;
    request->focus_pid = tab ? tab->pid : 0;
    request->cover_raise = s->cover_title != NULL;
    s->pending = request;
    request->timeout = g_timeout_add(TAB_TIMEOUT_MS, expire, request);
    g_subprocess_communicate_utf8_async(child, s->input->str, NULL, completed, request);
}

/* Chromium-style audio services can own both playback streams while the
 * parent exports the tabs. Never walk up into a different executable. */
static guint32 audio_parent(guint32 pid)
{
    g_autofree char *path = g_strdup_printf("/proc/%u/stat", pid);
    g_autofree char *stat = NULL;
    if (!g_file_get_contents(path, &stat, NULL, NULL))
        return 0;
    char *end = strrchr(stat, ')');
    guint parent;
    if (!end || sscanf(end + 1, " %*c %u", &parent) != 1 || parent < 2)
        return 0;
    g_autofree char *child_path = g_strdup_printf("/proc/%u/exe", pid);
    g_autofree char *parent_path = g_strdup_printf("/proc/%u/exe", parent);
    g_autofree char *child_exe = g_file_read_link(child_path, NULL);
    g_autofree char *parent_exe = g_file_read_link(parent_path, NULL);
    return child_exe && !g_strcmp0(child_exe, parent_exe) ? parent : 0;
}

static void streams(guint32 pid, const char *app, const char *title, gpointer data)
{
    IslandSources *s = data;
    if (pid) {
        hint(s, pid, app, title);
        hint(s, audio_parent(pid), app, title);
        return;
    }
    g_clear_handle_id(&s->audio_timeout, g_source_remove);
    if (s->input->len)
        run_helper(s, NULL, NULL);
    if (!s->pending)
        s->changed(s->data);
}

static gboolean audio_expired(gpointer data)
{
    IslandSources *s = data;
    s->audio_timeout = 0;
    island_audio_cancel_streams(s->audio);
    streams(0, NULL, NULL, s);
    return G_SOURCE_REMOVE;
}

void island_sources_open(IslandSources *s)
{
    island_sources_close(s);
    IslandMediaSnapshot now = island_media_snapshot(s->media);
    if (now.has_player) {
        s->targets[0] = (Target){0};
        s->rows[0] = (IslandSourceRow){ .label = g_strdup("Tự động"),
            .detail = g_strdup("Ưu tiên nguồn đang phát"), .active = !now.manual_player };
        s->count++;
    }
    island_media_foreach(s->media, append_player, s);
    if (s->helper) {
        s->audio_timeout = g_timeout_add(AUDIO_TIMEOUT_MS, audio_expired, s);
        island_audio_query_streams(s->audio, streams, s);
    }
}

gboolean island_sources_choose(IslandSources *s, int index)
{
    if (!s || index < 0 || index >= s->count)
        return FALSE;
    cancel(s);
    Target *target = &s->targets[index];
    if (target->pid)
        run_helper(s, target, s->rows[index].label);
    else
        island_media_select(s->media, target->owner);
    const gboolean tab = target->pid != 0;
    reset_rows(s);
    return tab;
}

void island_sources_raise(IslandSources *s, IslandMediaSnapshot m)
{
    island_sources_close(s);
    if (!s->helper || !m.player_pid || !m.title || !*m.title)
        return;
    s->cover_revision = m.track_revision;
    s->cover_pid = m.player_pid;
    s->cover_title = g_strdup(m.title);
    hint(s, m.player_pid, m.player_name, m.title);
    run_helper(s, NULL, NULL);
}
