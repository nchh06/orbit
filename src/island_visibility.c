#include "island_visibility.h"

#include <gio/gio.h>
#include <string.h>
#include <sys/un.h>

enum {
    DEBOUNCE_MS = 40,
    DEADLINE_MS = 1500,
    RETRY_MIN_MS = 100,
    RETRY_MAX_MS = 5000,
    MAX_RESPONSE_BYTES = 4 * 1024 * 1024,
    READ_SIZE = 8192,
    READ_ITERATIONS = 8
};

typedef struct {
    GSocket *socket;
    GSource *source;
    gboolean connecting;
} SocketWatch;

typedef struct {
    IslandVisibility *owner;
    SocketWatch io;
    const char *command;
    gsize sent;
    GString *response;
} SnapshotRequest;

struct IslandVisibility {
    GMainContext *context;
    void (*update)(const char *, const char *, gpointer);
    gpointer data;
    GSocketAddress *event_address;
    GSocketAddress *command_address;
    SocketWatch events;
    SnapshotRequest requests[2];
    GSource *retry;
    GSource *debounce;
    GSource *deadline;
    guint retry_ms;
    char event_prefix[32];
    gsize prefix_len;
    gboolean skip_payload;
    gboolean relevant_line;
    gboolean dirty;
    gboolean loss_reported;
};

static gboolean on_event_io(GSocket *socket, GIOCondition condition, gpointer data);
static gboolean on_request_io(GSocket *socket, GIOCondition condition, gpointer data);
static gboolean on_retry(gpointer data);
static gboolean on_debounce(gpointer data);
static gboolean on_deadline(gpointer data);

static void clear_source(GSource **source) {
    if (*source) {
        g_source_destroy(*source);
        g_clear_pointer(source, g_source_unref);
    }
}

static void set_timer(IslandVisibility *self, GSource **source, guint delay,
                      GSourceFunc callback) {
    clear_source(source);
    *source = delay ? g_timeout_source_new(delay) : g_idle_source_new();
    g_source_set_callback(*source, callback, self, NULL);
    g_source_attach(*source, self->context);
}

static void watch_socket(IslandVisibility *self, SocketWatch *watch,
                         GIOCondition condition, GSocketSourceFunc callback,
                         gpointer data) {
    clear_source(&watch->source);
    watch->source = g_socket_create_source(watch->socket, condition, NULL);
    g_source_set_callback(watch->source, G_SOURCE_FUNC(callback), data, NULL);
    g_source_attach(watch->source, self->context);
}

static gboolean open_socket(SocketWatch *watch, GSocketAddress *address) {
    g_autoptr(GError) error = NULL;
    watch->socket = g_socket_new(G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_STREAM,
                                 G_SOCKET_PROTOCOL_DEFAULT, NULL);
    if (!watch->socket)
        return FALSE;
    g_socket_set_blocking(watch->socket, FALSE);
    watch->connecting = !g_socket_connect(watch->socket, address, NULL, &error);
    return !watch->connecting || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PENDING);
}

static void close_socket(SocketWatch *watch) {
    clear_source(&watch->source);
    if (watch->socket) {
        g_socket_close(watch->socket, NULL);
        g_clear_object(&watch->socket);
    }
    watch->connecting = FALSE;
}

static void close_connections(IslandVisibility *self) {
    clear_source(&self->debounce);
    clear_source(&self->deadline);
    close_socket(&self->events);
    for (guint i = 0; i < G_N_ELEMENTS(self->requests); i++) {
        SnapshotRequest *request = &self->requests[i];
        close_socket(&request->io);
        if (request->response) {
            g_string_free(request->response, TRUE);
            request->response = NULL;
        }
    }
    self->dirty = FALSE;
    self->prefix_len = 0;
    self->skip_payload = FALSE;
    self->relevant_line = FALSE;
}

static void connection_lost(IslandVisibility *self) {
    close_connections(self);
    if (self->event_address) {
        set_timer(self, &self->retry, self->retry_ms, on_retry);
        self->retry_ms = MIN(self->retry_ms * 2, RETRY_MAX_MS);
    }
    if (!self->loss_reported) {
        self->loss_reported = TRUE;
        self->update(NULL, NULL, self->data);
    }
}

static gboolean on_deadline(gpointer data) {
    connection_lost(data);
    return G_SOURCE_REMOVE;
}

static void schedule_refresh(IslandVisibility *self) {
    /* Use one fixed coalescing window, so a continuous event stream cannot
     * postpone refresh indefinitely. Events during a pair queue the next pair. */
    if (self->dirty && !self->debounce && !self->requests[0].response)
        set_timer(self, &self->debounce, DEBOUNCE_MS, on_debounce);
}

static gboolean send_request(SnapshotRequest *request) {
    g_autoptr(GError) error = NULL;
    gssize n = g_socket_send(request->io.socket, request->command + request->sent,
                             strlen(request->command) - request->sent, NULL, &error);
    if (n > 0) {
        request->sent += (gsize)n;
        return TRUE;
    }
    return g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK);
}

static void start_snapshot(IslandVisibility *self) {
    self->dirty = FALSE;
    set_timer(self, &self->deadline, DEADLINE_MS, on_deadline);
    for (guint i = 0; i < G_N_ELEMENTS(self->requests); i++) {
        SnapshotRequest *request = &self->requests[i];
        request->sent = 0;
        request->response = g_string_new(NULL);
        if (!open_socket(&request->io, self->command_address) ||
            (!request->io.connecting && !send_request(request))) {
            connection_lost(self);
            return;
        }
        GIOCondition condition = request->sent == strlen(request->command) ? G_IO_IN : G_IO_OUT;
        watch_socket(self, &request->io, condition, on_request_io, request);
    }
}

static gboolean on_debounce(gpointer data) {
    IslandVisibility *self = data;
    clear_source(&self->debounce);
    start_snapshot(self);
    return G_SOURCE_REMOVE;
}

static void complete_request(SnapshotRequest *request) {
    IslandVisibility *self = request->owner;
    close_socket(&request->io);
    if (self->requests[0].io.socket || self->requests[1].io.socket)
        return;

    clear_source(&self->deadline);
    /* Keep callback buffers independent of the watcher in case the callback
     * destroys it or runs a nested main loop. */
    g_autofree char *monitors = g_string_free(self->requests[0].response, FALSE);
    g_autofree char *clients = g_string_free(self->requests[1].response, FALSE);
    self->requests[0].response = NULL;
    self->requests[1].response = NULL;
    self->retry_ms = RETRY_MIN_MS;
    self->loss_reported = FALSE;
    schedule_refresh(self);
    self->update(monitors, clients, self->data);
}

static gboolean on_request_io(GSocket *socket, GIOCondition condition, gpointer data) {
    SnapshotRequest *request = data;
    IslandVisibility *self = request->owner;
    g_autoptr(GError) error = NULL;

    if (condition & (G_IO_ERR | G_IO_NVAL))
        goto lost;
    if (request->io.connecting) {
        if (!g_socket_check_connect_result(socket, NULL))
            goto lost;
        request->io.connecting = FALSE;
    }
    const gsize length = strlen(request->command);
    if (request->sent < length) {
        if ((condition & G_IO_HUP) || !send_request(request))
            goto lost;
        if (request->sent < length)
            return G_SOURCE_CONTINUE;
        watch_socket(self, &request->io, G_IO_IN, on_request_io, request);
        return G_SOURCE_REMOVE;
    }

    char buffer[READ_SIZE];
    for (guint i = 0; i < READ_ITERATIONS; i++) {
        gssize n = g_socket_receive(socket, buffer, sizeof(buffer), NULL, &error);
        if (n < 0 && !(condition & G_IO_HUP) &&
            g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
            return G_SOURCE_CONTINUE;
        if (n == 0 && request->response->len > 0) {
            complete_request(request);
            return G_SOURCE_REMOVE;
        }
        if (n <= 0 || (gsize)n > MAX_RESPONSE_BYTES - request->response->len ||
            memchr(buffer, '\0', (gsize)n))
            goto lost;
        g_string_append_len(request->response, buffer, n);
    }
    return G_SOURCE_CONTINUE;

lost:
    connection_lost(self);
    return G_SOURCE_REMOVE;
}

static gboolean relevant_event(const char *prefix, gsize length) {
    static const char *const names[] = {
        "workspace", "workspacev2", "focusedmon", "focusedmonv2",
        "activewindow", "activewindowv2", "fullscreen",
        "monitoradded", "monitoraddedv2", "monitorremoved",
        "createworkspace", "createworkspacev2", "destroyworkspace", "destroyworkspacev2",
        "moveworkspace", "moveworkspacev2", "renameworkspace", "activespecial",
        "activespecialv2", "openwindow", "closewindow", "movewindow", "movewindowv2",
        "changefloatingmode", "minimize", "pin"
    };
    for (guint i = 0; i < G_N_ELEMENTS(names); i++) {
        if (strlen(names[i]) == length && memcmp(names[i], prefix, length) == 0)
            return TRUE;
    }
    return FALSE;
}

static void consume_events(IslandVisibility *self, const char *buffer, gsize length) {
    for (gsize i = 0; i < length; i++) {
        char ch = buffer[i];
        if (ch == '\n') {
            self->dirty |= self->relevant_line;
            self->prefix_len = 0;
            self->skip_payload = FALSE;
            self->relevant_line = FALSE;
        } else if (!self->skip_payload) {
            self->event_prefix[self->prefix_len++] = ch;
            if (self->prefix_len >= 2 && ch == '>' &&
                self->event_prefix[self->prefix_len - 2] == '>') {
                self->relevant_line = relevant_event(self->event_prefix, self->prefix_len - 2);
                self->skip_payload = TRUE;
            } else if (self->prefix_len == sizeof(self->event_prefix)) {
                self->skip_payload = TRUE;
            }
        }
    }
}

static void subscribe(IslandVisibility *self) {
    watch_socket(self, &self->events, G_IO_IN, on_event_io, self);
    start_snapshot(self);
}

static gboolean on_event_io(GSocket *socket, GIOCondition condition, gpointer data) {
    IslandVisibility *self = data;
    g_autoptr(GError) error = NULL;
    if (condition & (G_IO_ERR | G_IO_NVAL))
        goto lost;
    if (self->events.connecting) {
        if ((condition & G_IO_HUP) || !g_socket_check_connect_result(socket, NULL))
            goto lost;
        self->events.connecting = FALSE;
        subscribe(self);
        return G_SOURCE_REMOVE;
    }

    char buffer[READ_SIZE];
    for (guint i = 0; i < READ_ITERATIONS; i++) {
        gssize n = g_socket_receive(socket, buffer, sizeof(buffer), NULL, &error);
        if (n < 0 && !(condition & G_IO_HUP) &&
            g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
            break;
        if (n <= 0)
            goto lost;
        consume_events(self, buffer, (gsize)n);
    }
    schedule_refresh(self);
    return G_SOURCE_CONTINUE;

lost:
    connection_lost(self);
    return G_SOURCE_REMOVE;
}

static gboolean on_retry(gpointer data) {
    IslandVisibility *self = data;
    clear_source(&self->retry);
    if (!self->event_address || !open_socket(&self->events, self->event_address)) {
        connection_lost(self);
    } else if (self->events.connecting) {
        set_timer(self, &self->deadline, DEADLINE_MS, on_deadline);
        watch_socket(self, &self->events, G_IO_OUT, on_event_io, self);
    } else {
        subscribe(self);
    }
    return G_SOURCE_REMOVE;
}

IslandVisibility *island_visibility_new(
    void (*update)(const char *monitors_json, const char *clients_json, gpointer data),
    gpointer data) {
    g_return_val_if_fail(update != NULL, NULL);

    IslandVisibility *self = g_new0(IslandVisibility, 1);
    self->context = g_main_context_ref_thread_default();
    self->update = update;
    self->data = data;
    self->retry_ms = RETRY_MIN_MS;
    self->requests[0].owner = self;
    self->requests[0].command = "j/monitors";
    self->requests[1].owner = self;
    self->requests[1].command = "j/clients";

    const char *runtime = g_getenv("XDG_RUNTIME_DIR");
    const char *signature = g_getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (runtime && g_path_is_absolute(runtime) && signature && *signature &&
        !strchr(signature, '/') && strcmp(signature, ".") && strcmp(signature, "..")) {
        g_autofree char *events = g_build_filename(runtime, "hypr", signature, ".socket2.sock", NULL);
        g_autofree char *command = g_build_filename(runtime, "hypr", signature, ".socket.sock", NULL);
        if (strlen(events) < sizeof(((struct sockaddr_un *)0)->sun_path) &&
            strlen(command) < sizeof(((struct sockaddr_un *)0)->sun_path)) {
            self->event_address = g_unix_socket_address_new(events);
            self->command_address = g_unix_socket_address_new(command);
        }
    }
    set_timer(self, &self->retry, 0, on_retry);
    return self;
}

void island_visibility_refresh(IslandVisibility *self) {
    /* Request one fresh pair rather than retaining client metadata between events. */
    if (self && self->command_address && !self->retry) {
        self->dirty = TRUE;
        schedule_refresh(self);
    }
}

void island_visibility_free(IslandVisibility *self) {
    if (!self)
        return;
    clear_source(&self->retry);
    close_connections(self);
    g_clear_object(&self->event_address);
    g_clear_object(&self->command_address);
    g_main_context_unref(self->context);
    g_free(self);
}
