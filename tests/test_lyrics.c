#define _POSIX_C_SOURCE 200809L

#include "island_lyrics.h"

#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    GMainContext *context;
    IslandLyrics *lyrics;
    char *directory;
} Fixture;

static void setup(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    fixture->directory = g_dir_make_tmp("orbit-lyrics-XXXXXX", &error);
    g_assert_no_error(error);
    fixture->context = g_main_context_new();
    g_main_context_push_thread_default(fixture->context);
    fixture->lyrics = island_lyrics_new();
}

static void teardown(Fixture *fixture, gconstpointer data)
{
    (void)data;
    island_lyrics_free(fixture->lyrics);
    g_main_context_pop_thread_default(fixture->context);
    g_main_context_unref(fixture->context);

    g_autoptr(GError) error = NULL;
    g_autoptr(GDir) dir = g_dir_open(fixture->directory, 0, &error);
    g_assert_no_error(error);
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        g_autofree char *path = g_build_filename(fixture->directory, name, NULL);
        g_assert_cmpint(g_remove(path), ==, 0);
    }
    g_clear_pointer(&dir, g_dir_close);
    g_assert_cmpint(g_rmdir(fixture->directory), ==, 0);
    g_free(fixture->directory);
}

static char *track_uri(Fixture *fixture, const char *track, const char *host)
{
    g_autofree char *path = g_build_filename(fixture->directory, track, NULL);
    g_autoptr(GError) error = NULL;
    char *uri = g_filename_to_uri(path, host, &error);
    g_assert_no_error(error);
    return uri;
}

static void write_sidecar(Fixture *fixture, const char *name,
                          const char *text, gssize length)
{
    g_autofree char *path = g_build_filename(fixture->directory, name, NULL);
    g_autoptr(GError) error = NULL;
    g_assert_true(g_file_set_contents(path, text, length, &error));
    g_assert_no_error(error);
}

static void dispatch_completion(Fixture *fixture)
{
    /* The private context has no other sources. Avoid guessing worker duration. */
    gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (!g_main_context_iteration(fixture->context, FALSE)) {
        g_assert_true(g_get_monotonic_time() < deadline);
        g_usleep(1000);
    }
}

static void assert_line(Fixture *fixture, gint64 position_us, const char *text)
{
    g_assert_cmpstr(island_lyrics_line(fixture->lyrics, position_us), ==, text);
}

static void test_timeline(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *uri = track_uri(fixture, "song #1.mix.flac", "LOCALHOST");
    write_sidecar(fixture, "song #1.mix.lrc",
                  "\xef\xbb\xbf[ar:Artist]\r\n"
                  "[00:04.25][00:01.2]  Điệp khúc  \r\n"
                  "[00:02.005]  \r\n"
                  "[00:05] Ending\r\n"
                  "[00:05] Final\r\n"
                  "[00:03.1234] invalid precision\r\n"
                  "[00:60] invalid seconds\r\n"
                  "[9999999999999999999999999:00] overflow\r\n"
                  "[offset:+200]\r\n", -1);
    island_lyrics_update(fixture->lyrics, uri);
    assert_line(fixture, 1000000, NULL);
    dispatch_completion(fixture);

    assert_line(fixture, -1, NULL);
    assert_line(fixture, 999999, NULL);
    assert_line(fixture, 1000000, "Điệp khúc");
    assert_line(fixture, 1804999, "Điệp khúc");
    assert_line(fixture, 1805000, NULL);
    assert_line(fixture, 4049999, NULL);
    assert_line(fixture, 4050000, "Điệp khúc");
    assert_line(fixture, 4800000, "Final");
    assert_line(fixture, G_MAXINT64, "Final");
    assert_line(fixture, 1000000, "Điệp khúc");
    island_lyrics_update(fixture->lyrics, uri);
    assert_line(fixture, 1000000, "Điệp khúc");
}

static void test_negative_offset(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *uri = track_uri(fixture, "extensionless", NULL);
    write_sidecar(fixture, "extensionless.lrc",
                  "[offset:-500]\n[00:00] Zero\n[offset:-99999999999999999]\n"
                  "[00:01] One", -1);
    island_lyrics_update(fixture->lyrics, uri);
    dispatch_completion(fixture);
    assert_line(fixture, 499999, NULL);
    assert_line(fixture, 500000, "Zero");
    assert_line(fixture, 1499999, "Zero");
    assert_line(fixture, 1500000, "One");
}

static void test_rejected_sources(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *local = track_uri(fixture, "probe.mp3", NULL);
    g_autofree char *remote = track_uri(fixture, "probe.mp3", "remote.example");
    g_autofree char *fragment = g_strconcat(local, "#frag", NULL);
    g_autofree char *query = g_strconcat(local, "?q=1", NULL);
    g_autofree char *escaped_host = g_strconcat("file://%6cocalhost", local + 7, NULL);
    g_autofree char *bad_escape = g_strconcat(local, "%XX", NULL);
    const char *file_urls[] = { remote, fragment, query, escaped_host, bad_escape };
    write_sidecar(fixture, "probe.lrc", "[00:00] Should not load", -1);
    for (guint i = 0; i < G_N_ELEMENTS(file_urls); i++) {
        island_lyrics_update(fixture->lyrics, file_urls[i]);
        dispatch_completion(fixture);
        assert_line(fixture, G_MAXINT64, NULL);
    }

    const char *other_urls[] = { "https://example.org/probe.mp3", "probe.mp3", local + 7 };
    for (guint i = 0; i < G_N_ELEMENTS(other_urls); i++) {
        island_lyrics_update(fixture->lyrics, local);
        dispatch_completion(fixture);
        assert_line(fixture, 0, "Should not load");
        island_lyrics_update(fixture->lyrics, other_urls[i]);
        assert_line(fixture, G_MAXINT64, NULL);
    }
}

static void test_rejected_files(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *fifo = g_build_filename(fixture->directory, "fifo.lrc", NULL);
    g_autofree char *link = g_build_filename(fixture->directory, "link.lrc", NULL);
    g_autofree char *dir = g_build_filename(fixture->directory, "dir.lrc", NULL);
    g_assert_cmpint(mkfifo(fifo, 0600), ==, 0);
    g_assert_cmpint(symlink("target.lrc", link), ==, 0);
    g_assert_cmpint(g_mkdir(dir, 0700), ==, 0);
    write_sidecar(fixture, "target.lrc", "[00:00] Symlink target", -1);
    write_sidecar(fixture, "invalid.lrc", "[00:00] Text \xff", -1);
    const char embedded_nul[] = "[00:00] Text\0hidden";
    write_sidecar(fixture, "nul.lrc", embedded_nul, sizeof(embedded_nul) - 1);
    gsize size = 256 * 1024 + 1;
    g_autofree char *big = g_strnfill(size, 'x');
    const char *cue = "[00:00] Oversized";
    memcpy(big, cue, strlen(cue));
    write_sidecar(fixture, "big.lrc", big, (gssize)size);

    const char *tracks[] = {
        "missing.mp3", "fifo.mp3", "link.mp3", "dir.mp3",
        "invalid.mp3", "nul.mp3", "big.mp3"
    };
    for (guint i = 0; i < G_N_ELEMENTS(tracks); i++) {
        g_autofree char *uri = track_uri(fixture, tracks[i], NULL);
        island_lyrics_update(fixture->lyrics, uri);
        dispatch_completion(fixture);
        assert_line(fixture, G_MAXINT64, NULL);
    }
}

static void test_stale_and_free(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_autofree char *first = track_uri(fixture, "first.mp3", NULL);
    g_autofree char *second = track_uri(fixture, "second.mp3", NULL);
    g_autofree char *third = track_uri(fixture, "third.mp3", NULL);
    write_sidecar(fixture, "first.lrc", "[00:00] First", -1);
    write_sidecar(fixture, "second.lrc", "[00:00] Second", -1);
    write_sidecar(fixture, "third.lrc", "[00:00] Third", -1);
    island_lyrics_update(fixture->lyrics, first);
    island_lyrics_update(fixture->lyrics, second);
    island_lyrics_update(fixture->lyrics, third);
    dispatch_completion(fixture);
    assert_line(fixture, 0, NULL);
    dispatch_completion(fixture);
    assert_line(fixture, 0, "Third");

    island_lyrics_update(fixture->lyrics, first);
    assert_line(fixture, 0, NULL);
    island_lyrics_update(fixture->lyrics, NULL);
    dispatch_completion(fixture);
    assert_line(fixture, G_MAXINT64, NULL);

    island_lyrics_update(fixture->lyrics, second);
    island_lyrics_free(fixture->lyrics);
    fixture->lyrics = NULL;
    dispatch_completion(fixture);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add("/lyrics/timeline", Fixture, NULL, setup, test_timeline, teardown);
    g_test_add("/lyrics/negative-offset", Fixture, NULL, setup, test_negative_offset, teardown);
    g_test_add("/lyrics/rejected-sources", Fixture, NULL, setup, test_rejected_sources, teardown);
    g_test_add("/lyrics/rejected-files", Fixture, NULL, setup, test_rejected_files, teardown);
    g_test_add("/lyrics/stale-and-free", Fixture, NULL, setup, test_stale_and_free, teardown);
    return g_test_run();
}
