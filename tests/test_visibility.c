#include "island_visibility.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

#define MONITORS_JSON "[{\"id\":0}]"
#define CLIENTS_JSON "[{\"monitor\":0,\"fullscreen\":2}]"

typedef struct {
    GSocket *socket;
    char command[16];
    gsize length;
    gboolean counted;
} FakeRequest;

typedef struct {
    GMainContext *context;
    char *runtime;
    char *hypr;
    char *instance;
    char *event_path;
    char *command_path;
    char *old_runtime;
    char *old_signature;
    GSocket *event_listener;
    GSocket *command_listener;
    GSocket *subscriber;
    FakeRequest requests[4];
    IslandVisibility *watcher;
    guint subscriptions;
    guint monitors;
    guint clients;
    guint updates;
    guint losses;
    gboolean stall_clients;
    gboolean free_on_update;
} Fixture;

static void updated(const char *monitors, const char *clients, gpointer data) {
    Fixture *f = data;
    if (!monitors) {
        g_assert_null(clients);
        f->losses++;
    } else {
        f->updates++;
        if (f->free_on_update)
            g_clear_pointer(&f->watcher, island_visibility_free);
        g_assert_cmpstr(monitors, ==, MONITORS_JSON);
        g_assert_cmpstr(clients, ==, CLIENTS_JSON);
    }
}

static void setup(Fixture *f, gconstpointer unused) {
    (void)unused;
    g_autoptr(GError) error = NULL;
    f->context = g_main_context_new();
    f->runtime = g_dir_make_tmp("orbit-visibility-XXXXXX", &error);
    g_assert_no_error(error);
    f->hypr = g_build_filename(f->runtime, "hypr", NULL);
    f->instance = g_build_filename(f->hypr, "fake", NULL);
    g_assert_cmpint(g_mkdir_with_parents(f->instance, 0700), ==, 0);
    f->event_path = g_build_filename(f->instance, ".socket2.sock", NULL);
    f->command_path = g_build_filename(f->instance, ".socket.sock", NULL);
    f->old_runtime = g_strdup(g_getenv("XDG_RUNTIME_DIR"));
    f->old_signature = g_strdup(g_getenv("HYPRLAND_INSTANCE_SIGNATURE"));
    g_assert_true(g_setenv("XDG_RUNTIME_DIR", f->runtime, TRUE));
    g_assert_true(g_setenv("HYPRLAND_INSTANCE_SIGNATURE", "fake", TRUE));
}

static void close_socket(GSocket **socket) {
    if (*socket) {
        g_assert_true(g_socket_close(*socket, NULL));
        g_clear_object(socket);
    }
}

static void close_request(FakeRequest *request) {
    close_socket(&request->socket);
    request->length = 0;
    request->counted = FALSE;
}

static void stop_server(Fixture *f) {
    close_socket(&f->subscriber);
    for (guint i = 0; i < G_N_ELEMENTS(f->requests); i++)
        close_request(&f->requests[i]);
    if (f->event_listener) {
        close_socket(&f->event_listener);
        g_assert_cmpint(g_unlink(f->event_path), ==, 0);
    }
    if (f->command_listener) {
        close_socket(&f->command_listener);
        g_assert_cmpint(g_unlink(f->command_path), ==, 0);
    }
}

static void restore_env(const char *name, char *value) {
    if (value)
        g_assert_true(g_setenv(name, value, TRUE));
    else
        g_unsetenv(name);
    g_free(value);
}

static void teardown(Fixture *f, gconstpointer unused) {
    (void)unused;
    g_clear_pointer(&f->watcher, island_visibility_free);
    stop_server(f);
    g_assert_cmpint(g_rmdir(f->instance), ==, 0);
    g_assert_cmpint(g_rmdir(f->hypr), ==, 0);
    g_assert_cmpint(g_rmdir(f->runtime), ==, 0);
    g_free(f->command_path);
    g_free(f->event_path);
    g_free(f->instance);
    g_free(f->hypr);
    g_free(f->runtime);
    restore_env("HYPRLAND_INSTANCE_SIGNATURE", f->old_signature);
    restore_env("XDG_RUNTIME_DIR", f->old_runtime);
    g_main_context_unref(f->context);
}

static GSocket *listen_at(const char *path) {
    g_autoptr(GError) error = NULL;
    g_autoptr(GSocketAddress) address = g_unix_socket_address_new(path);
    GSocket *socket = g_socket_new(G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_STREAM,
                                    G_SOCKET_PROTOCOL_DEFAULT, &error);
    g_assert_no_error(error);
    g_socket_set_blocking(socket, FALSE);
    g_assert_true(g_socket_bind(socket, address, FALSE, &error));
    g_assert_no_error(error);
    g_assert_true(g_socket_listen(socket, &error));
    g_assert_no_error(error);
    return socket;
}

static void start_server(Fixture *f) {
    f->event_listener = listen_at(f->event_path);
    f->command_listener = listen_at(f->command_path);
}

static void start_watcher(Fixture *f) {
    g_main_context_push_thread_default(f->context);
    f->watcher = island_visibility_new(updated, f);
    g_main_context_pop_thread_default(f->context);
    g_assert_nonnull(f->watcher);
    g_assert_cmpuint(f->losses, ==, 0);
    g_assert_cmpuint(f->updates, ==, 0);
}

static GSocket *accept_one(GSocket *listener) {
    if (!listener)
        return NULL;
    g_autoptr(GError) error = NULL;
    GSocket *socket = g_socket_accept(listener, NULL, &error);
    if (socket)
        g_socket_set_blocking(socket, FALSE);
    else
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK);
    return socket;
}

static void send_string(GSocket *socket, const char *message) {
    g_autoptr(GError) error = NULL;
    g_assert_nonnull(socket);
    g_assert_cmpint(g_socket_send(socket, message, strlen(message), NULL, &error),
                    ==, (gssize)strlen(message));
    g_assert_no_error(error);
}

static void pump_request(Fixture *f, FakeRequest *request) {
    if (!request->socket)
        request->socket = accept_one(f->command_listener);
    if (!request->socket)
        return;
    g_assert_cmpuint(f->subscriptions, >, 0);
    g_autoptr(GError) error = NULL;
    char buffer[16];
    gssize n = g_socket_receive(request->socket, buffer, sizeof(buffer), NULL, &error);
    if (n == 0) {
        close_request(request);
        return;
    }
    if (n < 0) {
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK);
    } else {
        g_assert_cmpuint(request->length + (gsize)n, <, sizeof(request->command));
        memcpy(request->command + request->length, buffer, (gsize)n);
        request->length += (gsize)n;
        request->command[request->length] = '\0';
    }
    if (request->length < strlen("j/clients"))
        return;
    gboolean monitors = g_strcmp0(request->command, "j/monitors") == 0;
    if (!monitors && request->length < strlen("j/monitors") &&
        g_str_has_prefix("j/monitors", request->command))
        return;
    if (!monitors)
        g_assert_cmpstr(request->command, ==, "j/clients");
    if (!request->counted) {
        request->counted = TRUE;
        if (monitors)
            f->monitors++;
        else
            f->clients++;
    }
    if (!monitors && f->stall_clients)
        return;
    send_string(request->socket, monitors ? MONITORS_JSON : CLIENTS_JSON);
    close_request(request);
}

static void pump(Fixture *f) {
    if (!f->subscriber) {
        f->subscriber = accept_one(f->event_listener);
        if (f->subscriber)
            f->subscriptions++;
    }
    for (guint i = 0; i < G_N_ELEMENTS(f->requests); i++)
        pump_request(f, &f->requests[i]);
    g_main_context_iteration(f->context, FALSE);
    g_usleep(1000);
}

static void pump_for(Fixture *f, guint ms) {
    gint64 end = g_get_monotonic_time() + ms * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < end)
        pump(f);
}

static void wait_for_count(Fixture *f, const guint *count, guint expected) {
    gint64 end = g_get_monotonic_time() + 4 * G_TIME_SPAN_SECOND;
    while (*count < expected && g_get_monotonic_time() < end)
        pump(f);
    g_assert_cmpuint(*count, ==, expected);
}

static void test_debounce(Fixture *f, gconstpointer unused) {
    (void)unused;
    start_server(f);
    start_watcher(f);
    wait_for_count(f, &f->updates, 1);
    send_string(f->subscriber, "windowtitlev2>>fullscreen>>1\n"
                                "windowtitle>>workspace>>2\n"
                                "openlayer>>monitoradded>>x\n");
    pump_for(f, 150);
    g_assert_cmpuint(f->monitors, ==, 1);
    g_assert_cmpuint(f->clients, ==, 1);

    send_string(f->subscriber, "fullsc");
    pump_for(f, 100);
    g_assert_cmpuint(f->updates, ==, 1);
    f->stall_clients = TRUE;
    send_string(f->subscriber, "reen>>1\nworkspacev2>>2,2\n"
                                "monitoraddedv2>>2,DP-1,x\nopenwindow>>x\n");
    wait_for_count(f, &f->clients, 2);
    pump_for(f, 100);
    g_assert_cmpuint(f->monitors, ==, 2);
    g_assert_cmpuint(f->updates, ==, 1);
    send_string(f->subscriber, "closewindow>>x\n");
    pump_for(f, 100);
    g_assert_cmpuint(f->monitors, ==, 2);
    f->stall_clients = FALSE;
    wait_for_count(f, &f->updates, 3);
    pump_for(f, 150);
    g_assert_cmpuint(f->monitors, ==, 3);
    g_assert_cmpuint(f->clients, ==, 3);
    g_assert_cmpuint(f->losses, ==, 0);
}

static void test_missing_and_recover(Fixture *f, gconstpointer unused) {
    (void)unused;
    start_watcher(f);
    wait_for_count(f, &f->losses, 1);
    pump_for(f, 250);
    g_assert_cmpuint(f->losses, ==, 1);
    g_assert_cmpuint(f->updates, ==, 0);
    start_server(f);
    wait_for_count(f, &f->updates, 1);

    stop_server(f);
    wait_for_count(f, &f->losses, 2);
    pump_for(f, 200);
    g_assert_cmpuint(f->updates, ==, 1);
    g_assert_cmpuint(f->losses, ==, 2);
    start_server(f);
    wait_for_count(f, &f->updates, 2);
    g_assert_cmpuint(f->subscriptions, ==, 2);
}

static void test_snapshot_timeout(Fixture *f, gconstpointer unused) {
    (void)unused;
    start_server(f);
    start_watcher(f);
    wait_for_count(f, &f->updates, 1);
    f->stall_clients = TRUE;
    send_string(f->subscriber, "fullscreen>>1\n");
    wait_for_count(f, &f->clients, 2);
    wait_for_count(f, &f->losses, 1);
    g_assert_cmpuint(f->updates, ==, 1);
    close_socket(&f->subscriber);
    f->stall_clients = FALSE;
    wait_for_count(f, &f->updates, 2);
    g_assert_cmpuint(f->subscriptions, ==, 2);
}

static void test_shutdown_in_flight(Fixture *f, gconstpointer unused) {
    (void)unused;
    start_server(f);
    f->stall_clients = TRUE;
    start_watcher(f);
    wait_for_count(f, &f->clients, 1);
    g_clear_pointer(&f->watcher, island_visibility_free);
    char byte;
    g_autoptr(GError) error = NULL;
    g_assert_cmpint(g_socket_receive(f->subscriber, &byte, 1, NULL, &error), ==, 0);
    g_assert_no_error(error);
    pump_for(f, 200);
    for (guint i = 0; i < G_N_ELEMENTS(f->requests); i++)
        g_assert_null(f->requests[i].socket);
    g_assert_cmpuint(f->updates, ==, 0);
    g_assert_cmpuint(f->losses, ==, 0);
    g_assert_false(g_main_context_pending(f->context));
}

static void test_shutdown_in_callback(Fixture *f, gconstpointer unused) {
    (void)unused;
    start_server(f);
    f->free_on_update = TRUE;
    start_watcher(f);
    wait_for_count(f, &f->updates, 1);
    g_assert_null(f->watcher);
    char byte;
    g_autoptr(GError) error = NULL;
    g_assert_cmpint(g_socket_receive(f->subscriber, &byte, 1, NULL, &error), ==, 0);
    g_assert_no_error(error);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add("/visibility/debounce", Fixture, NULL, setup, test_debounce, teardown);
    g_test_add("/visibility/missing-recover", Fixture, NULL, setup, test_missing_and_recover, teardown);
    g_test_add("/visibility/snapshot-timeout", Fixture, NULL, setup, test_snapshot_timeout, teardown);
    g_test_add("/visibility/shutdown-in-flight", Fixture, NULL, setup, test_shutdown_in_flight, teardown);
    g_test_add("/visibility/shutdown-in-callback", Fixture, NULL, setup, test_shutdown_in_callback, teardown);
    return g_test_run();
}
