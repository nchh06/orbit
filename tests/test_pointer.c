#include "island_pointer.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

typedef struct {
    char *runtime;
    char *dir;
    char *path;
    GSocket *listener;
    IslandPointer *pointer;
    guint samples;
    int x, y;
} Fixture;

static void setup(Fixture *f, gconstpointer unused)
{
    (void)unused;
    g_autoptr(GError) error = NULL;
    f->runtime = g_dir_make_tmp("orbit-pointer-XXXXXX", &error);
    g_assert_no_error(error);
    f->dir = g_build_filename(f->runtime, "hypr", "fake", NULL);
    f->path = g_build_filename(f->dir, ".socket.sock", NULL);
    g_assert_cmpint(g_mkdir_with_parents(f->dir, 0700), ==, 0);
    g_assert_true(g_setenv("XDG_RUNTIME_DIR", f->runtime, TRUE));
    g_assert_true(g_setenv("HYPRLAND_INSTANCE_SIGNATURE", "fake", TRUE));
}

static void teardown(Fixture *f, gconstpointer unused)
{
    (void)unused;
    island_pointer_free(f->pointer);
    g_clear_object(&f->listener);
    if (g_file_test(f->path, G_FILE_TEST_EXISTS))
        g_assert_cmpint(g_unlink(f->path), ==, 0);
    g_assert_cmpint(g_rmdir(f->dir), ==, 0);
    g_autofree char *parent = g_path_get_dirname(f->dir);
    g_assert_cmpint(g_rmdir(parent), ==, 0);
    g_assert_cmpint(g_rmdir(f->runtime), ==, 0);
    g_free(f->path);
    g_free(f->dir);
    g_free(f->runtime);
}

static void listen_private(Fixture *f)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GSocketAddress) addr = g_unix_socket_address_new(f->path);
    f->listener = g_socket_new(G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_STREAM,
                               G_SOCKET_PROTOCOL_DEFAULT, &error);
    g_assert_no_error(error);
    g_assert_true(g_socket_bind(f->listener, addr, FALSE, &error));
    g_assert_no_error(error);
    g_assert_true(g_socket_listen(f->listener, &error));
    g_assert_no_error(error);
    g_socket_set_blocking(f->listener, FALSE);
}

static void position(int x, int y, gpointer data)
{
    Fixture *f = data;
    f->samples++;
    f->x = x;
    f->y = y;
}

static void start(Fixture *f, void (*callback)(int, int, gpointer))
{
    f->pointer = island_pointer_new(callback, f);
    g_assert_nonnull(f->pointer);
    g_assert_cmpuint(f->samples, ==, 0);
}

static void pump(void)
{
    if (!g_main_context_iteration(NULL, FALSE))
        g_usleep(1000);
}

static void wait_ready(GSocket *socket)
{
    gint64 limit = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    while (!(g_socket_condition_check(socket, G_IO_IN | G_IO_HUP) & (G_IO_IN | G_IO_HUP))) {
        g_assert_true(g_get_monotonic_time() < limit);
        pump();
    }
}

static GSocket *take_request(Fixture *f)
{
    static const char expected[] = "cursorpos";
    g_autoptr(GError) error = NULL;
    wait_ready(f->listener);
    GSocket *client = g_socket_accept(f->listener, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(client);
    g_socket_set_blocking(client, FALSE);
    char command[sizeof expected];
    gsize received = 0;
    do {
        wait_ready(client);
        gssize size = g_socket_receive(client, command + received, sizeof command - received,
                                       NULL, &error);
        g_assert_no_error(error);
        g_assert_cmpint(size, >, 0);
        received += (gsize)size;
    } while (received < sizeof expected - 1);
    g_assert_cmpuint(received, ==, sizeof expected - 1);
    g_assert_true(memcmp(command, expected, received) == 0);
    return client;
}

static void write_reply(GSocket *client, const char *reply, gsize length)
{
    g_autoptr(GError) error = NULL;
    g_assert_cmpint(g_socket_send(client, reply, length, NULL, &error), ==, length);
    g_assert_no_error(error);
}

static void close_client(GSocket *client)
{
    g_autoptr(GError) error = NULL;
    g_assert_true(g_socket_close(client, &error));
    g_assert_no_error(error);
}

static void wait_for_sample(Fixture *f)
{
    gint64 limit = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    while (!f->samples) {
        g_assert_true(g_get_monotonic_time() < limit);
        pump();
    }
}

static void assert_peer_closed(GSocket *client)
{
    g_autoptr(GError) error = NULL;
    char byte;
    wait_ready(client);
    g_assert_cmpint(g_socket_receive(client, &byte, 1, NULL, &error), ==, 0);
    g_assert_no_error(error);
}

static void assert_no_new_requests(Fixture *f)
{
    gint64 limit = g_get_monotonic_time() + 300 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < limit) {
        g_assert_false(g_socket_condition_check(f->listener, G_IO_IN) & G_IO_IN);
        pump();
    }
}

static void unavailable(Fixture *f, gconstpointer unused)
{
    (void)unused;
    g_unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    g_assert_null(island_pointer_new(position, f));
    g_assert_true(g_setenv("HYPRLAND_INSTANCE_SIGNATURE", "..", TRUE));
    g_assert_null(island_pointer_new(position, f));
    g_assert_true(g_setenv("HYPRLAND_INSTANCE_SIGNATURE", "fake", TRUE));
    g_unsetenv("XDG_RUNTIME_DIR");
    g_assert_null(island_pointer_new(position, f));
    g_assert_true(g_setenv("XDG_RUNTIME_DIR", f->runtime, TRUE));

    start(f, position); /* Nothing is listening yet. */
    listen_private(f);
    g_autoptr(GSocket) client = take_request(f);
    static const char reply[] = "7, -8";
    write_reply(client, reply, sizeof reply - 1);
    close_client(client);
    wait_for_sample(f);
    g_assert_cmpuint(f->samples, ==, 1);
    g_assert_cmpint(f->x, ==, 7);
    g_assert_cmpint(f->y, ==, -8);
}

static void malformed_and_disconnect(Fixture *f, gconstpointer unused)
{
    (void)unused;
    listen_private(f);
    start(f, position);
    static const struct {
        const char *bytes;
        gsize length;
    } invalid[] = {
        { "", 0 },
        { "42, ", sizeof "42, " - 1 },
        { "42, 8garbage", sizeof "42, 8garbage" - 1 },
        { "42, 999999999999999999999", sizeof "42, 999999999999999999999" - 1 },
        { "42, 8\0garbage", sizeof "42, 8\0garbage" - 1 },
        { "42, 8                                                           ", 64 },
    };
    for (gsize i = 0; i < G_N_ELEMENTS(invalid); i++) {
        g_autoptr(GSocket) client = take_request(f);
        g_assert_cmpuint(f->samples, ==, 0);
        if (invalid[i].length)
            write_reply(client, invalid[i].bytes, invalid[i].length);
        close_client(client);
    }

    g_autoptr(GSocket) client = take_request(f);
    g_assert_cmpuint(f->samples, ==, 0);
    write_reply(client, "-42, 1", sizeof "-42, 1" - 1);
    g_main_context_iteration(NULL, FALSE);
    g_assert_cmpuint(f->samples, ==, 0);
    write_reply(client, "23\n", sizeof "23\n" - 1);
    close_client(client);
    wait_for_sample(f);
    g_assert_cmpuint(f->samples, ==, 1);
    g_assert_cmpint(f->x, ==, -42);
    g_assert_cmpint(f->y, ==, 123);
}

static void timeout_and_cleanup(Fixture *f, gconstpointer unused)
{
    (void)unused;
    listen_private(f);
    start(f, position);
    g_autoptr(GSocket) stalled = take_request(f);
    write_reply(stalled, "1, 2", sizeof "1, 2" - 1);
    /* The first peer must already have been closed before the next request. */
    g_autoptr(GSocket) in_flight = take_request(f);
    g_assert_true(g_socket_condition_check(stalled, G_IO_IN | G_IO_HUP) & (G_IO_IN | G_IO_HUP));
    assert_peer_closed(stalled);
    g_assert_cmpuint(f->samples, ==, 0);

    g_clear_pointer(&f->pointer, island_pointer_free);
    assert_peer_closed(in_flight);
    assert_no_new_requests(f);
    g_assert_cmpuint(f->samples, ==, 0);
}

static void free_from_callback(int x, int y, gpointer data)
{
    Fixture *f = data;
    position(x, y, data);
    g_clear_pointer(&f->pointer, island_pointer_free);
}

static void cleanup_from_callback(Fixture *f, gconstpointer unused)
{
    (void)unused;
    listen_private(f);
    start(f, free_from_callback);
    g_autoptr(GSocket) client = take_request(f);
    write_reply(client, "0, 0", sizeof "0, 0" - 1);
    close_client(client);
    wait_for_sample(f);
    g_assert_null(f->pointer);
    assert_no_new_requests(f);
    g_assert_cmpuint(f->samples, ==, 1);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add("/pointer/unavailable", Fixture, NULL, setup, unavailable, teardown);
    g_test_add("/pointer/malformed-and-disconnect", Fixture, NULL, setup,
               malformed_and_disconnect, teardown);
    g_test_add("/pointer/timeout-and-cleanup", Fixture, NULL, setup, timeout_and_cleanup, teardown);
    g_test_add("/pointer/cleanup-from-callback", Fixture, NULL, setup, cleanup_from_callback, teardown);
    return g_test_run();
}
