#define _POSIX_C_SOURCE 200809L

#include "island_theme.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PALETTE_LIMIT (64 * 1024)
#define RELOAD_DELAY_MS 50

struct IslandTheme {
    GFile *file;
    GFileMonitor *monitor;
    GMainContext *context;
    GSource *reload;
    guint32 accent;
    IslandThemeChanged changed;
    gpointer data;
};

static const char *skip_horizontal(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t'))
        p++;
    return p;
}

static gboolean identifier_char(char c)
{
    return g_ascii_isalnum(c) || c == '_';
}

static gboolean role_literal(const char *p, const char *end, guint32 *accent)
{
    p = skip_horizontal(p, end);
    if (p == end || *p++ != '=')
        return FALSE;
    p = skip_horizontal(p, end);
    if (end - p < 13 || memcmp(p, "\"rgb(", 5) != 0)
        return FALSE;
    p += 5;
    guint32 value = 0;
    for (int i = 0; i < 6; i++) {
        int digit = g_ascii_xdigit_value(*p++);
        if (digit < 0)
            return FALSE;
        value = (value << 4) | (guint32)digit;
    }
    if (p[0] != ')' || p[1] != '"' || skip_horizontal(p + 2, end) != end)
        return FALSE;
    *accent = value;
    return TRUE;
}

static gboolean starts_word(const char *line, const char *end, const char *word)
{
    gsize len = strlen(word);
    return (gsize)(end - line) >= len && memcmp(line, word, len) == 0 &&
           (line + len == end || !identifier_char(line[len]));
}

/* Noctalia emits a header of local RGB literals before its Lua template body.
 * Do not parse the template or search it for additional declarations. */
static guint32 parse_palette(const char *begin, gsize length)
{
    const char *end = begin + length;
    gboolean found = FALSE;
    guint32 accent = ISLAND_DEFAULT_ACCENT;

    for (const char *line = begin; line < end;) {
        const char *eol = memchr(line, '\n', end - line);
        const char *limit = eol ? eol : end;
        const char *p = skip_horizontal(line, limit);
        line = eol ? eol + 1 : end;
        if (p < limit && limit[-1] == '\r')
            limit--;
        if (memchr(p, '\0', limit - p) || memchr(p, '\r', limit - p))
            return ISLAND_DEFAULT_ACCENT;
        if (p == limit)
            continue;
        if (limit - p >= 2 && memcmp(p, "--", 2) == 0) {
            if (limit - p >= 3 && p[2] == '[')
                return ISLAND_DEFAULT_ACCENT;
            continue;
        }
        /* A following line can extend an apparent literal into an expression. */
        if (found && (strchr("+-*/%^&~|<>=.,", *p) || starts_word(p, limit, "and") ||
                      starts_word(p, limit, "or")))
            return ISLAND_DEFAULT_ACCENT;
        if (!starts_word(p, limit, "local"))
            break;

        const char *name = skip_horizontal(p + 5, limit);
        if (name == limit || (limit - name >= 2 && memcmp(name, "--", 2) == 0))
            return ISLAND_DEFAULT_ACCENT;
        if (name == p + 5 || !(g_ascii_isalpha(*name) || *name == '_'))
            break;
        p = name + 1;
        while (p < limit && identifier_char(*p))
            p++;

        gboolean primary = p - name == 7 && memcmp(name, "primary", 7) == 0;
        guint32 value;
        if (!role_literal(p, limit, &value)) {
            if (primary)
                return ISLAND_DEFAULT_ACCENT;
            break;
        }
        if (primary) {
            if (found)
                return ISLAND_DEFAULT_ACCENT;
            accent = value;
            found = TRUE;
        }
    }
    return accent;
}

static guint32 read_palette(GFile *file)
{
    int fd = g_open(g_file_peek_path(file), O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
    if (fd < 0)
        return ISLAND_DEFAULT_ACCENT;

    guint32 accent = ISLAND_DEFAULT_ACCENT;
    struct stat info;
    if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size <= PALETTE_LIMIT) {
        char contents[PALETTE_LIMIT + 1];
        gsize length = 0;
        while (length < sizeof contents) {
            ssize_t count = read(fd, contents + length, sizeof contents - length);
            if (count == 0) {
                accent = parse_palette(contents, length);
                break;
            }
            if (count < 0) {
                if (errno == EINTR)
                    continue;
                break;
            }
            length += (gsize)count;
        }
    }
    close(fd);
    return accent;
}

static gboolean reload_palette(gpointer data)
{
    IslandTheme *theme = data;
    g_clear_pointer(&theme->reload, g_source_unref);
    guint32 accent = read_palette(theme->file);
    if (accent != theme->accent) {
        theme->accent = accent;
        if (theme->changed)
            theme->changed(accent, theme->data);
    }
    return G_SOURCE_REMOVE;
}

static void palette_event(GFileMonitor *monitor, GFile *file, GFile *other_file,
                          GFileMonitorEvent event, gpointer data)
{
    (void)monitor;
    (void)event;
    IslandTheme *theme = data;
    if ((!file || !g_file_equal(file, theme->file)) &&
        (!other_file || !g_file_equal(other_file, theme->file)))
        return;
    if (!theme->reload) {
        theme->reload = g_timeout_source_new(RELOAD_DELAY_MS);
        g_source_set_callback(theme->reload, reload_palette, theme, NULL);
        g_source_attach(theme->reload, theme->context);
    }
}

IslandTheme *island_theme_new(const char *path, IslandThemeChanged changed, gpointer data)
{
    g_autofree char *default_path = NULL;
    if (!path) {
        default_path = g_build_filename(g_get_user_config_dir(), "hypr", "noctalia.lua", NULL);
        path = default_path;
    }

    IslandTheme *theme = g_new0(IslandTheme, 1);
    theme->file = g_file_new_for_path(path);
    theme->context = g_main_context_ref_thread_default();
    theme->changed = changed;
    theme->data = data;
    g_autoptr(GFile) parent = g_file_get_parent(theme->file);
    if (parent)
        theme->monitor = g_file_monitor_directory(parent, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (theme->monitor) {
        g_file_monitor_set_rate_limit(theme->monitor, 0);
        g_signal_connect(theme->monitor, "changed", G_CALLBACK(palette_event), theme);
    }
    theme->accent = read_palette(theme->file);
    return theme;
}

guint32 island_theme_accent(const IslandTheme *theme)
{
    return theme ? theme->accent : ISLAND_DEFAULT_ACCENT;
}

void island_theme_free(IslandTheme *theme)
{
    if (!theme)
        return;
    if (theme->monitor) {
        g_signal_handlers_disconnect_by_data(theme->monitor, theme);
        g_file_monitor_cancel(theme->monitor);
        g_object_unref(theme->monitor);
    }
    if (theme->reload) {
        g_source_destroy(theme->reload);
        g_source_unref(theme->reload);
    }
    g_main_context_unref(theme->context);
    g_object_unref(theme->file);
    g_free(theme);
}
