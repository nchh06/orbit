#define _POSIX_C_SOURCE 200809L

#include "island_lyrics.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { MAX_BYTES = 256 * 1024, CHUNK_SIZE = 4096 };

typedef struct {
    gint64 time_us;
    const char *text;
    guint order;
} Cue;

typedef struct {
    char *bytes;
    GArray *cues;
    gint64 offset_us;
} Timeline;

struct IslandLyrics {
    gatomicrefcount refs;
    GMainContext *context;
    char *uri;
    GCancellable *active;
    Timeline *timeline;
};

typedef struct {
    IslandLyrics *owner;
    char *uri;
} Request;

static void timeline_free(gpointer data)
{
    Timeline *timeline = data;
    if (!timeline)
        return;
    g_array_unref(timeline->cues);
    g_free(timeline->bytes);
    g_free(timeline);
}

static void lyrics_unref(IslandLyrics *lyrics)
{
    if (!g_atomic_ref_count_dec(&lyrics->refs))
        return;
    g_main_context_unref(lyrics->context);
    g_free(lyrics);
}

static void request_free(gpointer data)
{
    Request *request = data;
    lyrics_unref(request->owner);
    g_free(request->uri);
    g_free(request);
}

static char *sidecar_path(const char *uri)
{
    if (!g_str_has_prefix(uri, "file://") || strpbrk(uri, "?#"))
        return NULL;

    /* An encoded URI may contain only URI path/authority characters here. */
    for (const char *p = uri + strlen("file://"); *p; p++) {
        if (!g_ascii_isalnum(*p) && !strchr("-._~!$&'()*+,;=:@/%", *p))
            return NULL;
    }

    g_autofree char *host = NULL;
    g_autofree char *path = g_filename_from_uri(uri, &host, NULL);
    if (!path || path[0] != '/' || path[1] == '/' ||
        (host && *host && g_ascii_strcasecmp(host, "localhost") != 0))
        return NULL;

    char *base = strrchr(path, '/') + 1;
    if (!*base || strcmp(base, ".") == 0 || strcmp(base, "..") == 0)
        return NULL;
    char *dot = strrchr(base, '.');
    if (dot && dot != base)
        *dot = '\0';
    return g_strconcat(path, ".lrc", NULL);
}

static gboolean bounded_regular_file(const struct stat *st)
{
    return S_ISREG(st->st_mode) && st->st_size > 0 && st->st_size <= MAX_BYTES;
}

static ssize_t read_retry(int fd, void *bytes, size_t size)
{
    ssize_t count;
    do {
        count = read(fd, bytes, size);
    } while (count < 0 && errno == EINTR);
    return count;
}

static char *read_sidecar(const char *path, GCancellable *cancellable, gsize *size)
{
    struct stat st;
    if (lstat(path, &st) != 0 || !bounded_regular_file(&st))
        return NULL;

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW | O_NOCTTY);
    if (fd < 0)
        return NULL;

    g_autofree char *bytes = NULL;
    if (fstat(fd, &st) == 0 && bounded_regular_file(&st)) {
        *size = (gsize)st.st_size;
        bytes = g_malloc(*size + 1);
        gsize used = 0;
        while (used < *size && !g_cancellable_is_cancelled(cancellable)) {
            ssize_t count = read_retry(fd, bytes + used, MIN(CHUNK_SIZE, *size - used));
            if (count <= 0)
                break;
            used += (gsize)count;
        }
        char extra;
        if (used == *size && !g_cancellable_is_cancelled(cancellable) &&
            read_retry(fd, &extra, 1) == 0) {
            bytes[*size] = '\0';
            close(fd);
            return g_steal_pointer(&bytes);
        }
    }
    close(fd);
    return NULL;
}

static char *parse_timestamp(char *tag, gint64 *time_us)
{
    const gint64 minute_us = 60 * G_USEC_PER_SEC;
    const gint64 max_minutes = G_MAXINT64 / minute_us;
    if (*tag != '[' || !g_ascii_isdigit(tag[1]))
        return NULL;

    char *p = tag + 1;
    gint64 minutes = 0;
    while (g_ascii_isdigit(*p)) {
        int digit = *p++ - '0';
        if (minutes > (max_minutes - digit) / 10)
            return NULL;
        minutes = minutes * 10 + digit;
    }
    if (*p++ != ':' || !g_ascii_isdigit(p[0]) || !g_ascii_isdigit(p[1]))
        return NULL;
    int seconds = (p[0] - '0') * 10 + (p[1] - '0');
    if (seconds >= 60)
        return NULL;
    p += 2;

    gint64 subminute_us = seconds * G_USEC_PER_SEC;
    if (*p == '.') {
        p++;
        if (!g_ascii_isdigit(*p))
            return NULL;
        for (int scale = 100000; scale >= 1000 && g_ascii_isdigit(*p); scale /= 10)
            subminute_us += (*p++ - '0') * scale;
    }
    if (*p != ']' || G_MAXINT64 - minutes * minute_us < subminute_us)
        return NULL;
    *time_us = minutes * minute_us + subminute_us;
    return p + 1;
}

static void parse_offset(const char *line, gint64 *offset_us)
{
    const char *value = line + strlen("[offset:");
    const char *digits = value + (*value == '+' || *value == '-');
    if (!g_ascii_isdigit(*digits))
        return;

    char *end = NULL;
    errno = 0;
    gint64 ms = g_ascii_strtoll(value, &end, 10);
    if (errno == 0 && end[0] == ']' && end[1] == '\0' &&
        ms >= G_MININT64 / 1000 && ms <= G_MAXINT64 / 1000)
        *offset_us = ms * 1000;
}

static gint compare_cues(gconstpointer a, gconstpointer b)
{
    const Cue *left = a;
    const Cue *right = b;
    if (left->time_us != right->time_us)
        return left->time_us < right->time_us ? -1 : 1;
    /* Keep source order at duplicate timestamps: the last cue wins. */
    return (left->order > right->order) - (left->order < right->order);
}

static Timeline *load_timeline(const char *uri, GCancellable *cancellable)
{
    g_autofree char *path = sidecar_path(uri);
    if (!path || g_cancellable_is_cancelled(cancellable))
        return NULL;

    gsize length;
    g_autofree char *bytes = read_sidecar(path, cancellable, &length);
    if (!bytes || !g_utf8_validate(bytes, (gssize)length, NULL))
        return NULL;

    Timeline *timeline = g_new0(Timeline, 1);
    timeline->bytes = g_steal_pointer(&bytes);
    timeline->cues = g_array_new(FALSE, FALSE, sizeof(Cue));
    char *line = timeline->bytes;
    if (g_str_has_prefix(line, "\xef\xbb\xbf"))
        line += 3;
    while (line && !g_cancellable_is_cancelled(cancellable)) {
        char *next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        line = g_strstrip(line);
        if (g_str_has_prefix(line, "[offset:")) {
            parse_offset(line, &timeline->offset_us);
        } else {
            guint start = timeline->cues->len;
            gint64 timestamp;
            char *end;
            while ((end = parse_timestamp(line, &timestamp))) {
                Cue cue = { timestamp, NULL, timeline->cues->len };
                g_array_append_val(timeline->cues, cue);
                line = end;
            }
            if (timeline->cues->len != start) {
                line = g_strstrip(line);
                for (guint i = start; i < timeline->cues->len; i++)
                    g_array_index(timeline->cues, Cue, i).text = *line ? line : NULL;
            }
        }
        line = next;
    }
    if (timeline->cues->len == 0 || g_cancellable_is_cancelled(cancellable)) {
        timeline_free(timeline);
        return NULL;
    }
    g_array_sort(timeline->cues, compare_cues);
    return timeline;
}

static void load_worker(GTask *task, gpointer source, gpointer task_data,
                        GCancellable *cancellable)
{
    (void)source;
    const Request *request = task_data;
    g_task_return_pointer(task, load_timeline(request->uri, cancellable), timeline_free);
}

static void start_latest(IslandLyrics *lyrics);

static void load_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    (void)data;
    GTask *task = G_TASK(result);
    const Request *request = g_task_get_task_data(task);
    IslandLyrics *lyrics = request->owner;
    gboolean stale = g_cancellable_is_cancelled(lyrics->active);
    Timeline *timeline = g_task_propagate_pointer(task, NULL);
    g_clear_object(&lyrics->active);

    if (stale) {
        timeline_free(timeline);
        start_latest(lyrics);
    } else {
        lyrics->timeline = timeline;
    }
}

static void start_latest(IslandLyrics *lyrics)
{
    if (!lyrics->uri || !g_str_has_prefix(lyrics->uri, "file://"))
        return;

    Request *request = g_new(Request, 1);
    g_atomic_ref_count_inc(&lyrics->refs);
    *request = (Request){ lyrics, g_strdup(lyrics->uri) };
    lyrics->active = g_cancellable_new();
    g_main_context_push_thread_default(lyrics->context);
    g_autoptr(GTask) task = g_task_new(NULL, lyrics->active, load_done, NULL);
    g_main_context_pop_thread_default(lyrics->context);
    g_task_set_task_data(task, request, request_free);
    /* Start only the newest queued URL, after the current worker exits. */
    g_task_run_in_thread(task, load_worker);
}

IslandLyrics *island_lyrics_new(void)
{
    IslandLyrics *lyrics = g_new0(IslandLyrics, 1);
    g_atomic_ref_count_init(&lyrics->refs);
    lyrics->context = g_main_context_ref_thread_default();
    return lyrics;
}

void island_lyrics_free(IslandLyrics *lyrics)
{
    if (!lyrics)
        return;
    g_clear_pointer(&lyrics->uri, g_free);
    g_clear_pointer(&lyrics->timeline, timeline_free);
    if (lyrics->active)
        g_cancellable_cancel(lyrics->active);
    lyrics_unref(lyrics);
}

void island_lyrics_update(IslandLyrics *lyrics, const char *track_url)
{
    if (!lyrics)
        return;
    if (track_url && !*track_url)
        track_url = NULL;
    if (g_strcmp0(lyrics->uri, track_url) == 0)
        return;

    char *uri = g_strdup(track_url);
    g_free(lyrics->uri);
    lyrics->uri = uri;
    g_clear_pointer(&lyrics->timeline, timeline_free);
    if (lyrics->active)
        g_cancellable_cancel(lyrics->active);
    else
        start_latest(lyrics);
}

const char *island_lyrics_line(const IslandLyrics *lyrics, gint64 position_us)
{
    if (!lyrics || !lyrics->timeline || position_us < 0)
        return NULL;

    const Timeline *timeline = lyrics->timeline;
    gint64 offset = timeline->offset_us;
    /* A positive LRC offset advances display relative to the track position. */
    gint64 target = offset > 0 && position_us > G_MAXINT64 - offset
                  ? G_MAXINT64 : position_us + offset;
    guint low = 0, high = timeline->cues->len;
    while (low < high) {
        guint mid = low + (high - low) / 2;
        if (g_array_index(timeline->cues, Cue, mid).time_us <= target)
            low = mid + 1;
        else
            high = mid;
    }
    return low == 0 ? NULL : g_array_index(timeline->cues, Cue, low - 1).text;
}
