#define _POSIX_C_SOURCE 200809L
#include <atspi/atspi-constants.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ACC "org.a11y.atspi.Accessible"
#define ACTION "org.a11y.atspi.Action"
#define SELECTION "org.a11y.atspi.Selection"
#define PROPS "org.freedesktop.DBus.Properties"
#define DBUS "org.freedesktop.DBus"
#define ROOT "/org/a11y/atspi/accessible/root"
#define NULL_OBJECT "/org/a11y/atspi/null"

enum {
    MAX_TITLE = 4096,
    MAX_LINE = 16 + ((MAX_TITLE + 2) / 3) * 4,
    MAX_HINTS = 128,
    MAX_DEPTH = 24,
    MAX_NODES = 2048,
    MAX_APPS = 256,
    MAX_SOCKET_ENTRIES = 128,
    CALL_MS = 120,
    SCAN_MS = 1200
};

typedef struct {
    const char *bus;
    const char *path;
} Ref;

typedef struct {
    char *bus, *path, *parent, *title, *key;
    gboolean playing;
} Tab;

typedef struct {
    GPtrArray *hints, *tabs;
    GHashTable *seen;
    guint nodes;
    gboolean incomplete;
} App;

typedef struct {
    GDBusConnection *bus;
    gint64 deadline;
} Scan;

static gboolean parse_uint(const char *s, guint max, guint *n)
{
    guint x = 0;
    if (!*s)
        return FALSE;
    for (; *s; ++s) {
        if (!g_ascii_isdigit(*s))
            return FALSE;
        guint digit = (guint) (*s - '0');
        if (x > max / 10 || (x == max / 10 && digit > max % 10))
            return FALSE;
        x = x * 10 + digit;
    }
    *n = x;
    return TRUE;
}

static char *parse_hint(char *line, guint *pid)
{
    char *encoded = strchr(line, '\t');
    if (!encoded)
        return NULL;
    *encoded++ = '\0';
    if (!parse_uint(line, G_MAXINT, pid) || !*pid)
        return NULL;
    gsize len = 0;
    g_autofree guchar *data = g_base64_decode(encoded, &len);
    if (len > MAX_TITLE || memchr(data, 0, len) ||
        !g_utf8_validate((const char *) data, (gssize) len, NULL))
        return NULL;
    /* GLib's decoder accepts extraneous characters and incomplete groups. */
    g_autofree char *canonical = g_base64_encode(data, len);
    return strcmp(encoded, canonical) == 0 ? g_strndup((const char *) data, len) : NULL;
}

static char *squeeze_spaces(const char *s)
{
    GString *out = g_string_new(NULL);
    gboolean space = FALSE;
    for (; *s; s = g_utf8_next_char(s)) {
        gunichar c = g_utf8_get_char(s);
        if (g_unichar_isspace(c) || g_unichar_iscntrl(c)) {
            space = out->len != 0;
            continue;
        }
        if (space)
            g_string_append_c(out, ' ');
        g_string_append_unichar(out, c);
        space = FALSE;
    }
    return g_string_free(out, FALSE);
}

static char *fold(const char *s)
{
    g_autofree char *casefolded = g_utf8_casefold(s, -1);
    return g_utf8_normalize(casefolded, -1, G_NORMALIZE_NFC);
}

/* Return the rightmost spaced dash; don't split ordinary hyphenated words. */
static char *last_dash(char *s, const char **after)
{
    char *last = NULL;
    for (char *p = s; *p; p = g_utf8_next_char(p)) {
        if (*p != ' ')
            continue;
        char *dash = p + 1;
        if (!*dash)
            break;
        gunichar c = g_utf8_get_char(dash);
        char *end = g_utf8_next_char(dash);
        if ((c == '-' || c == 0x2013 || c == 0x2014) && *end == ' ') {
            last = p;
            *after = end + 1;
        }
    }
    return last;
}

static gboolean memory_value(const char *s)
{
    if (!g_ascii_isdigit(*s))
        return FALSE;
    while (g_ascii_isdigit(*s) || *s == ',' || *s == '.')
        ++s;
    if (*s == ' ')
        ++s;
    return !strcmp(s, "kb") || !strcmp(s, "mb") || !strcmp(s, "gb") ||
           !strcmp(s, "kib") || !strcmp(s, "mib") || !strcmp(s, "gib") ||
           !strcmp(s, "b");
}

static gboolean one_of(const char *s, const char *const *choices)
{
    for (; *choices; ++choices)
        if (!strcmp(s, *choices))
            return TRUE;
    return FALSE;
}

static char *clean_title(const char *raw, gboolean *playing)
{
    static const char *const audible[] = {
        "audio playing", "phát âm thanh", "đang phát âm thanh",
        "âm thanh đang phát", NULL
    };
    static const char *const other[] = {
        "audio muted", "đã tắt âm thanh", "picture in picture",
        "đang phát video ở chế độ hình trong hình", NULL
    };
    static const char *const memory[] = {
        "memory usage", "high memory usage", "mức sử dụng bộ nhớ",
        "mức sử dụng bộ nhớ cao", NULL
    };
    char *title = squeeze_spaces(raw);
    *playing = FALSE;
    /* Strip only complete trailing browser labels, preserving the page title. */
    for (guint i = 0; i < 8; ++i) {
        const char *suffix = NULL;
        char *dash = last_dash(title, &suffix);
        if (!dash)
            break;
        g_autofree char *key = fold(suffix);
        if (one_of(key, audible) || one_of(key, other)) {
            *playing |= one_of(key, audible);
            *dash = '\0';
            continue;
        }
        if (memory_value(key)) {
            *dash = '\0';
            const char *label = NULL;
            char *label_dash = last_dash(title, &label);
            g_autofree char *label_key = label ? fold(label) : NULL;
            if (label_key && one_of(label_key, memory)) {
                *label_dash = '\0';
                continue;
            }
            *dash = ' ';
        }
        break;
    }
    return title;
}

static char *title_key(const char *title)
{
    static const char *const trailers[] = {
        "youtube", "youtube music", "mozilla firefox", "firefox", "brave",
        "google chrome", "chromium", "microsoft edge", NULL
    };
    g_autofree char *spaces = squeeze_spaces(title);
    char *key = fold(spaces);
    for (guint i = 0; i < 3; ++i) {
        const char *suffix = NULL;
        char *dash = last_dash(key, &suffix);
        if (!dash || !one_of(suffix, trailers))
            break;
        *dash = '\0';
    }
    return key;
}

static void tab_free(gpointer data)
{
    Tab *tab = data;
    g_free(tab->bus);
    g_free(tab->path);
    g_free(tab->parent);
    g_free(tab->title);
    g_free(tab->key);
    g_free(tab);
}

static App *app_new(void)
{
    App *app = g_new0(App, 1);
    app->hints = g_ptr_array_new_with_free_func(g_free);
    app->tabs = g_ptr_array_new_with_free_func(tab_free);
    app->seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    return app;
}

static void app_free(gpointer data)
{
    App *app = data;
    g_ptr_array_unref(app->hints);
    g_ptr_array_unref(app->tabs);
    g_hash_table_unref(app->seen);
    g_free(app);
}

static gboolean read_hints(GHashTable *apps, gboolean selecting, guint select_pid)
{
    char line[MAX_LINE + 1];
    guint lines = 0;
    gsize len = 0;
    int c;
    while ((c = fgetc(stdin)) != EOF) {
        if (c != '\n') {
            if (c == 0 || len == MAX_LINE)
                return FALSE;
            line[len++] = (char) c;
            continue;
        }
        if (++lines > (selecting ? 1 : MAX_HINTS))
            return FALSE;
        line[len] = '\0';
        len = 0;
        guint pid;
        g_autofree char *hint = parse_hint(line, &pid);
        if (!hint || (selecting && pid != select_pid))
            return FALSE;
        App *app = g_hash_table_lookup(apps, GUINT_TO_POINTER(pid));
        if (!app) {
            app = app_new();
            g_hash_table_insert(apps, GUINT_TO_POINTER(pid), app);
        }
        g_ptr_array_add(app->hints, selecting ? g_steal_pointer(&hint) : title_key(hint));
    }
    return !ferror(stdin) && len == 0 && (!selecting || lines == 1);
}

static GDBusConnection *connect_address(const char *address)
{
    /* Accept only existing Unix endpoints, never the autolaunch transport. */
    if (!(g_str_has_prefix(address, "unix:path=") ||
          g_str_has_prefix(address, "unix:abstract=")) || strchr(address, ';') ||
        !g_dbus_is_supported_address(address, NULL))
        return NULL;
    return g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, NULL);
}

static gboolean owned_socket(const char *path)
{
    GStatBuf info;
    return g_lstat(path, &info) == 0 && S_ISSOCK(info.st_mode) && info.st_uid == geteuid();
}

static GDBusConnection *connect_socket(const char *path)
{
    if (!owned_socket(path))
        return NULL;
    g_autofree char *escaped = g_dbus_address_escape_value(path);
    g_autofree char *address = g_strconcat("unix:path=", escaped, NULL);
    return connect_address(address);
}

static gboolean socket_name(const char *name)
{
    if (!strcmp(name, "bus"))
        return TRUE;
    if (!g_str_has_prefix(name, "bus_"))
        return FALSE;
    name += 4;
    if (!g_ascii_isdigit(*name))
        return FALSE;
    while (g_ascii_isdigit(*name))
        ++name;
    if (*name == '.' && g_ascii_isdigit(name[1])) {
        ++name;
        while (g_ascii_isdigit(*name))
            ++name;
    }
    return !*name;
}

static GDBusConnection *connect_existing(void)
{
    const char *configured = g_getenv("AT_SPI_BUS_ADDRESS");
    if (configured && *configured)
        return connect_address(configured);

    /* GetAddress on an already-owned org.a11y.Bus can itself launch a bus.
     * Connect directly to the launcher's conventional runtime socket instead. */
    const char *runtime = g_getenv("XDG_RUNTIME_DIR");
    const char *display = g_getenv("DISPLAY");
    if (!runtime || !g_path_is_absolute(runtime))
        return NULL;
    g_autofree char *dir_path = g_build_filename(runtime, "at-spi", NULL);
    if (display && *display && !strchr(display, '/')) {
        g_autofree char *name = g_strconcat("bus", display, NULL);
        char *colon = strchr(name, ':');
        if (colon)
            *colon = '_';
        g_autofree char *path = g_build_filename(dir_path, name, NULL);
        GDBusConnection *connection = connect_socket(path);
        if (connection)
            return connection;
    }

    /* Wayland helpers may not inherit DISPLAY even though the launcher did.
     * Only guess the socket when exactly one owned endpoint is present. */
    g_autoptr(GDir) dir = g_dir_open(dir_path, 0, NULL);
    g_autofree char *candidate = NULL;
    const char *name;
    guint entries = 0;
    while (dir && (name = g_dir_read_name(dir))) {
        if (++entries > MAX_SOCKET_ENTRIES)
            return NULL;
        if (!socket_name(name))
            continue;
        g_autofree char *path = g_build_filename(dir_path, name, NULL);
        if (owned_socket(path)) {
            if (candidate)
                return NULL;
            candidate = g_steal_pointer(&path);
        }
    }
    return candidate ? connect_socket(candidate) : NULL;
}

static GVariant *call(Scan *scan, Ref ref, const char *iface, const char *method,
                      GVariant *args, const char *signature)
{
    g_autoptr(GVariant) owned = args ? g_variant_ref_sink(args) : NULL;
    gint64 remaining = scan->deadline - g_get_monotonic_time();
    if (remaining <= 0)
        return NULL;
    gint timeout = (gint) MIN((remaining + 999) / 1000, CALL_MS);
    return g_dbus_connection_call_sync(scan->bus, ref.bus, ref.path, iface, method,
        owned, G_VARIANT_TYPE(signature), G_DBUS_CALL_FLAGS_NO_AUTO_START,
        timeout, NULL, NULL);
}

static GVariant *property(Scan *scan, Ref ref, const char *iface,
                          const char *name, const GVariantType *type)
{
    g_autoptr(GVariant) reply = call(scan, ref, PROPS, "Get",
                                    g_variant_new("(ss)", iface, name), "(v)");
    if (!reply)
        return NULL;
    GVariant *value;
    g_variant_get(reply, "(v)", &value);
    if (!g_variant_is_of_type(value, type)) {
        g_variant_unref(value);
        return NULL;
    }
    return value;
}

static guint role_of(Scan *scan, Ref ref)
{
    g_autoptr(GVariant) reply = call(scan, ref, ACC, "GetRole", NULL, "(u)");
    guint role = ATSPI_ROLE_INVALID;
    if (reply)
        g_variant_get(reply, "(u)", &role);
    return role;
}

static GVariant *children_of(Scan *scan, Ref ref)
{
    g_autoptr(GVariant) reply = call(scan, ref, ACC, "GetChildren", NULL, "(a(so))");
    return reply ? g_variant_get_child_value(reply, 0) : NULL;
}

static char *name_of_tab(Scan *scan, Ref ref, gboolean *playing)
{
    g_autoptr(GVariant) value = property(scan, ref, ACC, "Name", G_VARIANT_TYPE_STRING);
    if (!value)
        return NULL;
    gsize len;
    const char *name = g_variant_get_string(value, &len);
    return len <= MAX_TITLE ? clean_title(name, playing) : NULL;
}

/* Allowlist only chrome wrappers. Never recurse into documents, embedded
 * renderers, content views, controls, or the children of a tab itself. */
static gboolean chrome_container(guint role)
{
    switch (role) {
    case ATSPI_ROLE_APPLICATION:
    case ATSPI_ROLE_FRAME:
    case ATSPI_ROLE_WINDOW:
    case ATSPI_ROLE_FILLER:
    case ATSPI_ROLE_PANEL:
    case ATSPI_ROLE_GROUPING:
    case ATSPI_ROLE_LAYERED_PANE:
    case ATSPI_ROLE_ROOT_PANE:
    case ATSPI_ROLE_TOOL_BAR:
    case ATSPI_ROLE_SPLIT_PANE:
    case ATSPI_ROLE_PAGE_TAB_LIST:
    case ATSPI_ROLE_REDUNDANT_OBJECT:
        return TRUE;
    default:
        return FALSE;
    }
}

static void walk(Scan *scan, App *app, Ref ref, const char *parent, guint depth)
{
    if (app->incomplete)
        return;
    if (depth > MAX_DEPTH || ++app->nodes > MAX_NODES) {
        app->incomplete = TRUE;
        return;
    }
    g_autofree char *memo = g_strconcat(ref.bus, " ", ref.path, NULL);
    if (g_hash_table_contains(app->seen, memo))
        return;
    g_hash_table_add(app->seen, g_steal_pointer(&memo));
    guint role = role_of(scan, ref);
    if (role == ATSPI_ROLE_INVALID) {
        app->incomplete = TRUE;
        return;
    }
    if (role == ATSPI_ROLE_PAGE_TAB) {
        Tab *tab = g_new0(Tab, 1);
        tab->bus = g_strdup(ref.bus);
        tab->path = g_strdup(ref.path);
        tab->parent = g_strdup(parent);
        tab->title = name_of_tab(scan, ref, &tab->playing);
        if (!tab->title)
            app->incomplete = TRUE;
        else
            tab->key = title_key(tab->title);
        g_ptr_array_add(app->tabs, tab);
        return;
    }
    if (!chrome_container(role))
        return;
    g_autoptr(GVariant) children = children_of(scan, ref);
    if (!children || g_variant_n_children(children) > MAX_NODES) {
        app->incomplete = TRUE;
        return;
    }
    GVariantIter iter;
    g_variant_iter_init(&iter, children);
    Ref child;
    while (!app->incomplete && g_variant_iter_next(&iter, "(&s&o)", &child.bus, &child.path)) {
        if ((!*child.bus || !strcmp(ref.bus, child.bus)) && strcmp(child.path, NULL_OBJECT)) {
            child.bus = ref.bus;
            walk(scan, app, child, ref.path, depth + 1);
        }
    }
}

static gboolean scan_apps(Scan *scan, GHashTable *apps)
{
    Ref desktop = { "org.a11y.atspi.Registry", ROOT };
    Ref daemon = { DBUS, "/org/freedesktop/DBus" };
    g_autoptr(GVariant) children = children_of(scan, desktop);
    if (!children || g_variant_n_children(children) > MAX_APPS)
        return FALSE;
    GVariantIter iter;
    g_variant_iter_init(&iter, children);
    Ref root;
    while (g_variant_iter_next(&iter, "(&s&o)", &root.bus, &root.path)) {
        if (g_get_monotonic_time() >= scan->deadline)
            return FALSE;
        /* Registry entries normally have a unique name. Never query an
         * unverified peer or follow a reference to another application. */
        if (!g_dbus_is_unique_name(root.bus) || strcmp(root.path, ROOT))
            continue;
        g_autoptr(GVariant) reply = call(scan, daemon, DBUS, "GetConnectionUnixProcessID",
                                       g_variant_new("(s)", root.bus), "(u)");
        if (!reply)
            continue;
        guint pid;
        g_variant_get(reply, "(u)", &pid);
        App *app = g_hash_table_lookup(apps, GUINT_TO_POINTER(pid));
        if (app)
            walk(scan, app, root, NULL, 0);
    }
    return TRUE;
}

static gboolean unique_title(const App *app, const Tab *tab, gboolean normalized)
{
    const char *value = normalized ? tab->key : tab->title;
    if (!value || !*value)
        return FALSE;
    for (guint i = 0; i < app->tabs->len; ++i) {
        const Tab *other = g_ptr_array_index(app->tabs, i);
        if (other != tab && !g_strcmp0(value, normalized ? other->key : other->title))
            return FALSE;
    }
    return TRUE;
}

static gboolean listed(const App *app, const Tab *tab, gboolean match_only)
{
    if (!unique_title(app, tab, FALSE))
        return FALSE;
    if (!match_only && tab->playing)
        return TRUE;
    return tab->key && *tab->key &&
           g_ptr_array_find_with_equal_func(app->hints, tab->key, g_str_equal, NULL) &&
           unique_title(app, tab, TRUE);
}

static gboolean output_tabs(GHashTable *apps, gboolean match_only)
{
    g_autoptr(GList) pids = g_hash_table_get_keys(apps);
    for (GList *p = pids; p; p = p->next) {
        App *app = g_hash_table_lookup(apps, p->data);
        if (app->incomplete)
            continue;
        for (guint i = 0; i < app->tabs->len; ++i) {
            const Tab *tab = g_ptr_array_index(app->tabs, i);
            if (!listed(app, tab, match_only))
                continue;
            g_autofree char *encoded = g_base64_encode((const guchar *) tab->title,
                                                     strlen(tab->title));
            if (printf("%u\t%u\t%s\n", GPOINTER_TO_UINT(p->data), i, encoded) < 0)
                return FALSE;
        }
    }
    return fflush(stdout) == 0;
}

static gboolean bool_reply(GVariant *reply)
{
    gboolean value = FALSE;
    if (reply)
        g_variant_get(reply, "(b)", &value);
    return value;
}

static gint child_index(Scan *scan, Ref ref, Ref parent)
{
    if (!parent.path)
        return -1;
    g_autoptr(GVariant) reply = call(scan, ref, ACC, "GetIndexInParent", NULL, "(i)");
    gint index = -1;
    if (reply)
        g_variant_get(reply, "(i)", &index);
    if (index < 0)
        return -1;
    g_autoptr(GVariant) child = call(scan, parent, ACC, "GetChildAtIndex",
                                    g_variant_new("(i)", index), "((so))");
    if (!child)
        return -1;
    Ref current;
    g_variant_get(child, "((&s&o))", &current.bus, &current.path);
    return (!*current.bus || !strcmp(ref.bus, current.bus)) &&
           !strcmp(ref.path, current.path) ? index : -1;
}

static gboolean is_selected(Scan *scan, Ref ref, Ref parent)
{
    g_autoptr(GVariant) reply = call(scan, ref, ACC, "GetState", NULL, "(au)");
    if (reply) {
        g_autoptr(GVariant) array = g_variant_get_child_value(reply, 0);
        gsize len = 0;
        const guint32 *states = g_variant_get_fixed_array(array, &len, sizeof(guint32));
        if (len == 2) {
            if (states[0] & (1u << ATSPI_STATE_DEFUNCT))
                return FALSE;
            if (states[0] & (1u << ATSPI_STATE_SELECTED))
                return TRUE;
        }
    }
    if (!parent.path || role_of(scan, parent) != ATSPI_ROLE_PAGE_TAB_LIST)
        return FALSE;
    gint index = child_index(scan, ref, parent);
    if (index < 0)
        return FALSE;
    g_autoptr(GVariant) selected = call(scan, parent, SELECTION, "IsChildSelected",
                                       g_variant_new("(i)", index), "(b)");
    return bool_reply(selected);
}

static gint allowed_action(Scan *scan, Ref ref)
{
    static const char *const allowed[] = { "switch", "dodefault", "select", NULL };
    g_autoptr(GVariant) count = property(scan, ref, ACTION, "NActions", G_VARIANT_TYPE_INT32);
    if (!count)
        return -1;
    gint n = g_variant_get_int32(count);
    for (gint i = 0; i < n && i < 12; ++i) {
        g_autoptr(GVariant) reply = call(scan, ref, ACTION, "GetName",
                                       g_variant_new("(i)", i), "(s)");
        if (reply) {
            const char *name;
            g_variant_get(reply, "(&s)", &name);
            g_autofree char *key = g_ascii_strdown(name, -1);
            if (one_of(key, allowed))
                return i;
        }
    }
    return -1;
}

static gboolean same_tab(Scan *scan, Ref ref, const char *title)
{
    if (role_of(scan, ref) != ATSPI_ROLE_PAGE_TAB)
        return FALSE;
    gboolean playing;
    g_autofree char *current = name_of_tab(scan, ref, &playing);
    return current && !strcmp(current, title);
}

static gboolean select_tab(Scan *scan, const App *app, guint ordinal)
{
    if (app->incomplete || ordinal >= app->tabs->len)
        return FALSE;
    const Tab *tab = g_ptr_array_index(app->tabs, ordinal);
    const char *hint = g_ptr_array_index(app->hints, 0);
    if (!unique_title(app, tab, FALSE) || strcmp(tab->title, hint))
        return FALSE;
    Ref ref = { tab->bus, tab->path };
    Ref parent = { tab->bus, tab->parent };
    if (is_selected(scan, ref, parent))
        return same_tab(scan, ref, hint);

    gint action = allowed_action(scan, ref);
    if (!same_tab(scan, ref, hint))
        return FALSE;
    if (action >= 0) {
        g_autoptr(GVariant) reply = call(scan, ref, ACTION, "DoAction",
                                        g_variant_new("(i)", action), "(b)");
        if (!bool_reply(reply))
            return FALSE;
    } else {
        if (!parent.path || role_of(scan, parent) != ATSPI_ROLE_PAGE_TAB_LIST)
            return FALSE;
        gint index = child_index(scan, ref, parent);
        if (index < 0)
            return FALSE;
        g_autoptr(GVariant) reply = call(scan, parent, SELECTION, "SelectChild",
                                        g_variant_new("(i)", index), "(b)");
        if (!bool_reply(reply))
            return FALSE;
    }
    for (guint i = 0; i < 5; ++i) {
        if (is_selected(scan, ref, parent))
            return same_tab(scan, ref, hint);
        if (g_get_monotonic_time() >= scan->deadline)
            break;
        g_usleep(20 * 1000);
    }
    return FALSE;
}

static int self_test(void)
{
    static const struct {
        const char *line, *expected;
    } hints[] = {
        { "1\t", "" }, { "42\tVOG6rXA=", "Tập" }, { "0\t", NULL },
        { "+42\t", NULL }, { "2147483648\t", NULL }, { "42", NULL },
        { "42\tAB==", NULL }, { "42\t!YQ==", NULL }, { "42\tYQ=", NULL },
        { "42\tAA==", NULL }, { "42\t/w==", NULL }, { "42\tYQ==\t", NULL }
    };
    for (guint i = 0; i < G_N_ELEMENTS(hints); ++i) {
        g_autofree char *line = g_strdup(hints[i].line);
        guint pid;
        g_autofree char *actual = parse_hint(line, &pid);
        if (g_strcmp0(actual, hints[i].expected))
            return 1;
    }
    static const struct {
        const char *raw, *clean, *key;
        gboolean playing;
    } titles[] = {
        { "OrbitAlpha - Audio playing - Memory usage - 26.1 MB",
          "OrbitAlpha", "orbitalpha", TRUE },
        { "Tiêu đề - Phát âm thanh – Mức sử dụng bộ nhớ – 26,1 MB",
          "Tiêu đề", "tiêu đề", TRUE },
        { " Tuyệt  vời – YouTube - Firefox ", "Tuyệt vời – YouTube - Firefox",
          "tuyệt vời", FALSE },
        { "OrbitBeta", "OrbitBeta", "orbitbeta", FALSE },
        { "OrbitBeta - Audio muted", "OrbitBeta", "orbitbeta", FALSE },
        { "OrbitBeta - Audio playing tricks", "OrbitBeta - Audio playing tricks",
          "orbitbeta - audio playing tricks", FALSE },
        { "Music - 3 MB", "Music - 3 MB", "music - 3 mb", FALSE },
        { "Audio playing", "Audio playing", "audio playing", FALSE },
        { "  ", "", "", FALSE }
    };
    for (guint i = 0; i < G_N_ELEMENTS(titles); ++i) {
        gboolean playing;
        g_autofree char *clean = clean_title(titles[i].raw, &playing);
        g_autofree char *key = title_key(clean);
        if (strcmp(clean, titles[i].clean) || strcmp(key, titles[i].key) ||
            playing != titles[i].playing)
            return 1;
    }

    if (!socket_name("bus") || !socket_name("bus_1") || !socket_name("bus_0.0") ||
        socket_name("bus_") || socket_name("bus_1.lock") || socket_name("bus__1"))
        return 1;

    /* A matching hint cannot break ties; even an audible tab cannot safely
     * be selected using an exact title shared with a second tab. */
    g_autofree char *hint_key = title_key(" Track ");
    g_autofree char *tab_key = title_key("Track - YouTube");
    Tab plain = { .title = "Track", .key = hint_key };
    Tab audible = { .title = "Track - YouTube", .key = tab_key, .playing = TRUE };
    Tab playback = { .title = "Playback", .key = "playback", .playing = TRUE };
    g_autoptr(GPtrArray) matching_hints = g_ptr_array_new();
    g_autoptr(GPtrArray) matching_tabs = g_ptr_array_new();
    const App app = { .hints = matching_hints, .tabs = matching_tabs };
    g_ptr_array_add(matching_hints, "");
    g_ptr_array_add(matching_tabs, &playback);
    if (!listed(&app, &playback, FALSE) || listed(&app, &playback, TRUE))
        return 1;
    g_ptr_array_add(matching_hints, hint_key);
    g_ptr_array_add(matching_tabs, &audible);
    if (!listed(&app, &audible, TRUE) || listed(&app, &playback, TRUE))
        return 1;
    audible.playing = FALSE;
    if (!listed(&app, &audible, TRUE))
        return 1;
    audible.playing = TRUE;
    g_ptr_array_add(matching_tabs, &plain);
    if (listed(&app, &plain, FALSE) || !listed(&app, &audible, FALSE) ||
        listed(&app, &plain, TRUE) || listed(&app, &audible, TRUE))
        return 1;
    audible.title = plain.title;
    if (listed(&app, &audible, FALSE) || listed(&app, &plain, FALSE) ||
        listed(&app, &audible, TRUE) || listed(&app, &plain, TRUE))
        return 1;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--self-test"))
        return self_test();
    gboolean selecting = argc == 4 && !strcmp(argv[1], "select");
    gboolean match_only = argc == 2 && !strcmp(argv[1], "match");
    guint pid = 0, ordinal = 0;
    if (selecting) {
        if (!parse_uint(argv[2], G_MAXINT, &pid) || !pid ||
            !parse_uint(argv[3], MAX_NODES - 1, &ordinal))
            return 2;
    } else if (!match_only && (argc != 2 || strcmp(argv[1], "list"))) {
        return 2;
    }
    g_autoptr(GHashTable) apps = g_hash_table_new_full(g_direct_hash, g_direct_equal,
                                                     NULL, app_free);
    if (!read_hints(apps, selecting, pid))
        return 2;
    if (!g_hash_table_size(apps))
        return 0;
    g_autoptr(GDBusConnection) connection = connect_existing();
    if (!connection)
        return selecting ? 1 : 0;
    Scan scan = { connection, g_get_monotonic_time() + SCAN_MS * 1000 };
    if (!scan_apps(&scan, apps))
        return selecting ? 1 : 0;
    if (!selecting)
        return output_tabs(apps, match_only) ? 0 : 1;
    return select_tab(&scan, g_hash_table_lookup(apps, GUINT_TO_POINTER(pid)), ordinal)
        ? 0 : 1;
}
