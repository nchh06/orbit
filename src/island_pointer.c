#include "island_pointer.h"

#include <errno.h>
#include <gio/gio.h>
#include <string.h>
#include <sys/un.h>

enum { POLL_MS = 200, REPLY_LIMIT = 63 };
static const char command[] = "cursorpos";

struct IslandPointer {
    void (*position)(int x, int y, gpointer data);
    gpointer data;
    GSocketAddress *address;
    GSocket *socket;
    GSource *watch;
    guint poll;
    gint64 deadline;
    gboolean connecting;
    gsize sent;
    gsize received;
    char reply[REPLY_LIMIT + 1];
};

static void clear_watch(IslandPointer *pointer)
{
    if (pointer->watch) {
        g_source_destroy(pointer->watch);
        g_clear_pointer(&pointer->watch, g_source_unref);
    }
}

static void stop_request(IslandPointer *pointer)
{
    clear_watch(pointer);
    if (pointer->socket) {
        g_socket_close(pointer->socket, NULL);
        g_clear_object(&pointer->socket);
    }
}

static char *skip_space(char *p)
{
    while (g_ascii_isspace(*p))
        p++;
    return p;
}

static gboolean parse_int(char **p, int *value)
{
    char *start = skip_space(*p);
    char *end = NULL;
    errno = 0;
    gint64 number = g_ascii_strtoll(start, &end, 10);
    if (end == start || errno == ERANGE || number < G_MININT || number > G_MAXINT)
        return FALSE;
    *p = skip_space(end);
    *value = (int)number;
    return TRUE;
}

static gboolean parse_reply(IslandPointer *pointer, int *x, int *y)
{
    if (memchr(pointer->reply, '\0', pointer->received))
        return FALSE;
    pointer->reply[pointer->received] = '\0';
    char *p = pointer->reply;
    return parse_int(&p, x) && *p++ == ',' && parse_int(&p, y) && *p == '\0';
}

static gboolean socket_ready(GSocket *socket, GIOCondition condition, gpointer data);

static void watch_socket(IslandPointer *pointer, GIOCondition condition)
{
    clear_watch(pointer);
    pointer->watch = g_socket_create_source(pointer->socket, condition, NULL);
    g_source_set_callback(pointer->watch, G_SOURCE_FUNC(socket_ready), pointer, NULL);
    g_source_attach(pointer->watch, NULL);
}

static void send_command(IslandPointer *pointer)
{
    g_autoptr(GError) error = NULL;
    gssize size = g_socket_send(pointer->socket, command + pointer->sent,
                                sizeof command - 1 - pointer->sent, NULL, &error);
    if (size > 0)
        pointer->sent += (gsize)size;
    else if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) {
        stop_request(pointer);
        return;
    }
    watch_socket(pointer, pointer->sent == sizeof command - 1 ? G_IO_IN : G_IO_OUT);
}

static gboolean socket_ready(GSocket *socket, GIOCondition condition, gpointer data)
{
    IslandPointer *pointer = data;
    if (g_get_monotonic_time() >= pointer->deadline || (condition & (G_IO_ERR | G_IO_NVAL))) {
        stop_request(pointer);
        return G_SOURCE_REMOVE;
    }

    if (pointer->sent < sizeof command - 1) {
        if ((condition & G_IO_HUP) ||
            (pointer->connecting && !g_socket_check_connect_result(socket, NULL))) {
            stop_request(pointer);
            return G_SOURCE_REMOVE;
        }
        pointer->connecting = FALSE;
        send_command(pointer);
        return G_SOURCE_REMOVE;
    }

    /* The request socket closes after its reply, which can span multiple reads.
     * Keep one extra byte to reject an overlong reply without truncating it. */
    g_autoptr(GError) error = NULL;
    gssize size = g_socket_receive(socket, pointer->reply + pointer->received,
                                   sizeof pointer->reply - pointer->received, NULL, &error);
    if (size > 0) {
        pointer->received += (gsize)size;
        if (pointer->received <= REPLY_LIMIT)
            return G_SOURCE_CONTINUE;
    } else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK) &&
               !(condition & G_IO_HUP)) {
        return G_SOURCE_CONTINUE;
    }

    int x, y;
    gboolean valid = size == 0 && parse_reply(pointer, &x, &y);
    stop_request(pointer);
    if (valid)
        pointer->position(x, y, pointer->data); /* May free pointer. */
    return G_SOURCE_REMOVE;
}

static gboolean poll_position(gpointer data)
{
    IslandPointer *pointer = data;
    /* Each tick is also the previous request's timeout. */
    stop_request(pointer);
    pointer->deadline = g_get_monotonic_time() + POLL_MS * G_TIME_SPAN_MILLISECOND;
    pointer->sent = pointer->received = 0;
    pointer->socket = g_socket_new(G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_STREAM,
                                   G_SOCKET_PROTOCOL_DEFAULT, NULL);
    if (!pointer->socket)
        return G_SOURCE_CONTINUE;
    g_socket_set_blocking(pointer->socket, FALSE);

    g_autoptr(GError) error = NULL;
    pointer->connecting = !g_socket_connect(pointer->socket, pointer->address, NULL, &error);
    if (!pointer->connecting)
        send_command(pointer);
    else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PENDING))
        watch_socket(pointer, G_IO_OUT);
    else
        stop_request(pointer);
    return G_SOURCE_CONTINUE;
}

IslandPointer *island_pointer_new(void (*position)(int x, int y, gpointer data),
                                  gpointer data)
{
    const char *runtime = g_getenv("XDG_RUNTIME_DIR");
    const char *instance = g_getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (!position || !runtime || !g_path_is_absolute(runtime) || !instance || !*instance ||
        strchr(instance, '/') || !strcmp(instance, ".") || !strcmp(instance, ".."))
        return NULL;

    g_autofree char *path = g_build_filename(runtime, "hypr", instance, ".socket.sock", NULL);
    if (strlen(path) >= sizeof(((struct sockaddr_un *)0)->sun_path))
        return NULL;

    IslandPointer *pointer = g_new0(IslandPointer, 1);
    pointer->position = position;
    pointer->data = data;
    pointer->address = g_unix_socket_address_new(path);
    pointer->poll = g_timeout_add(POLL_MS, poll_position, pointer);
    poll_position(pointer);
    return pointer;
}

void island_pointer_free(IslandPointer *pointer)
{
    if (!pointer)
        return;
    g_source_remove(pointer->poll);
    stop_request(pointer);
    g_object_unref(pointer->address);
    g_free(pointer);
}
