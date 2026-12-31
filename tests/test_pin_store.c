#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "orbit_pin_store.h"
#include "orbit_display.h"

#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* slashes and dot segments in display names must never become path components. */
static const char display[] = "wayland-0";
static const char other[] = "../wayland-0";

typedef struct {
    char *root;
    char *home;
    char *dir;
    char *pin;
} Fixture;

static void
setup(Fixture *f, gconstpointer unused)
{
    (void)unused;
    g_autoptr(GError) error = NULL;
    f->root = g_dir_make_tmp("orbit-pin-test-XXXXXX", &error);
    g_assert_no_error(error);
    f->home = g_build_filename(f->root, "state", NULL);
    f->dir = g_build_filename(f->home, "orbit", NULL);
    g_autofree char *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, display, -1);
    g_autofree char *name = g_strconcat("compact-pin-", digest, NULL);
    f->pin = g_build_filename(f->dir, name, NULL);
}

static void
teardown(Fixture *f, gconstpointer unused)
{
    (void)unused;
    g_assert_true(orbit_pin_save(f->home, display, ORBIT_DISPLAY_AUTO));
    g_assert_true(orbit_pin_save(f->home, other, ORBIT_DISPLAY_AUTO));
    if (g_file_test(f->dir, G_FILE_TEST_IS_DIR))
        g_assert_cmpint(g_rmdir(f->dir), ==, 0);
    if (g_file_test(f->home, G_FILE_TEST_IS_DIR))
        g_assert_cmpint(g_rmdir(f->home), ==, 0);
    g_assert_cmpint(g_rmdir(f->root), ==, 0);
    g_free(f->pin);
    g_free(f->dir);
    g_free(f->home);
    g_free(f->root);
}

static void
assert_contents(const char *path, const char *expected)
{
    g_autoptr(GError) error = NULL;
    g_autofree char *bytes = NULL;
    gsize len;
    g_assert_true(g_file_get_contents(path, &bytes, &len, &error));
    g_assert_no_error(error);
    g_assert_cmpmem(bytes, len, expected, strlen(expected));
}

static void
test_round_trip(Fixture *f, gconstpointer unused)
{
    (void)unused;
    g_assert_cmpint(orbit_pin_load(f->home, display), ==, ORBIT_DISPLAY_AUTO);
    g_assert_true(orbit_pin_save(f->home, display, ORBIT_DISPLAY_AUTO));
    g_assert_false(orbit_pin_save(f->home, display, -1));
    g_assert_false(orbit_pin_save(f->home, display, ORBIT_DISPLAY_PERFORMANCE + 1));
    g_assert_false(orbit_pin_save(f->home, "", ORBIT_DISPLAY_CLOCK));
    g_assert_false(g_file_test(f->home, G_FILE_TEST_EXISTS));

    const char *const expected[] = {
        "clock", "media", "timer", "notifications", "performance",
    };
    ino_t previous = 0;
    for (guint i = 0; i < G_N_ELEMENTS(expected); i++) {
        int kind = ORBIT_DISPLAY_CLOCK + (int)i;
        g_assert_true(orbit_pin_save(f->home, display, kind));
        g_assert_cmpint(orbit_pin_load(f->home, display), ==, kind);
        assert_contents(f->pin, expected[i]);
        struct stat current;
        g_assert_cmpint(g_stat(f->pin, &current), ==, 0);
        g_assert_cmpuint(current.st_mode & 07777, ==, 0600);
        if (i)
            g_assert_true(previous != current.st_ino);
        previous = current.st_ino;
    }

    g_assert_cmpint(orbit_pin_load(f->home, other), ==, ORBIT_DISPLAY_AUTO);
    g_assert_true(orbit_pin_save(f->home, other, ORBIT_DISPLAY_TIMER));
    g_assert_cmpint(orbit_pin_load(f->home, other), ==, ORBIT_DISPLAY_TIMER);
    g_assert_cmpint(orbit_pin_load(f->home, display), ==, ORBIT_DISPLAY_PERFORMANCE);
    g_autofree char *sibling = g_build_filename(f->dir, "keep", NULL);
    g_assert_true(g_file_set_contents(sibling, "untouched", -1, NULL));
    g_assert_true(orbit_pin_save(f->home, display, ORBIT_DISPLAY_AUTO));
    g_assert_true(orbit_pin_save(f->home, display, ORBIT_DISPLAY_AUTO));
    g_assert_false(g_file_test(f->pin, G_FILE_TEST_EXISTS));
    g_assert_cmpint(orbit_pin_load(f->home, other), ==, ORBIT_DISPLAY_TIMER);
    assert_contents(sibling, "untouched");
    g_assert_cmpint(g_unlink(sibling), ==, 0);
}

static void
test_invalid_contents(Fixture *f, gconstpointer unused)
{
    (void)unused;
    g_assert_true(orbit_pin_save(f->home, display, ORBIT_DISPLAY_CLOCK));
    const struct { const char *bytes; gssize len; } invalid[] = {
        {"", 0}, {"unknown", -1}, {"clock\n", -1}, {"Clock", -1},
        {"clock\0", 6}, {"clock timer", -1}, {"notifications+", -1},
    };
    for (guint i = 0; i < G_N_ELEMENTS(invalid); i++) {
        g_assert_true(g_file_set_contents(f->pin, invalid[i].bytes, invalid[i].len, NULL));
        g_assert_cmpint(g_chmod(f->pin, 0600), ==, 0);
        g_assert_cmpint(orbit_pin_load(f->home, display), ==, ORBIT_DISPLAY_AUTO);
    }
    g_assert_true(orbit_pin_save(f->home, display, ORBIT_DISPLAY_NOTIFICATIONS));
    g_assert_cmpint(orbit_pin_load(f->home, display), ==, ORBIT_DISPLAY_NOTIFICATIONS);
}

static void
assert_rejected(const Fixture *f)
{
    g_assert_cmpint(orbit_pin_load(f->home, display), ==, ORBIT_DISPLAY_AUTO);
    g_assert_false(orbit_pin_save(f->home, display, ORBIT_DISPLAY_MEDIA));
    g_assert_false(orbit_pin_save(f->home, display, ORBIT_DISPLAY_AUTO));
}

static void
test_unsafe_pin(Fixture *f, gconstpointer unused)
{
    (void)unused;
    g_assert_true(orbit_pin_save(f->home, display, ORBIT_DISPLAY_CLOCK));
    g_assert_cmpint(g_chmod(f->pin, 0644), ==, 0);
    assert_rejected(f);
    assert_contents(f->pin, "clock");
    g_autofree char *target = g_build_filename(f->root, "target", NULL);
    g_assert_cmpint(g_rename(f->pin, target), ==, 0);
    g_assert_cmpint(g_chmod(target, 0600), ==, 0);

    g_assert_cmpint(symlink(target, f->pin), ==, 0);
    assert_rejected(f);
    g_assert_true(g_file_test(f->pin, G_FILE_TEST_IS_SYMLINK));
    g_assert_cmpint(g_unlink(f->pin), ==, 0);

    g_assert_cmpint(link(target, f->pin), ==, 0);
    assert_rejected(f);
    g_assert_cmpint(g_unlink(f->pin), ==, 0);
    assert_contents(target, "clock");
    g_assert_cmpint(g_unlink(target), ==, 0);

    g_assert_cmpint(mkfifo(f->pin, 0600), ==, 0);
    assert_rejected(f);
    g_assert_cmpint(g_unlink(f->pin), ==, 0);
}

static void
test_unsafe_directory(Fixture *f, gconstpointer unused)
{
    (void)unused;
    g_assert_true(orbit_pin_save(f->home, display, ORBIT_DISPLAY_CLOCK));
    g_assert_cmpint(g_chmod(f->dir, 0755), ==, 0);
    assert_rejected(f);
    g_assert_cmpint(g_chmod(f->dir, 0700), ==, 0);

    g_autofree char *target = g_build_filename(f->home, "moved", NULL);
    g_assert_cmpint(g_rename(f->dir, target), ==, 0);
    g_assert_cmpint(symlink(target, f->dir), ==, 0);
    assert_rejected(f);
    g_assert_cmpint(g_unlink(f->dir), ==, 0);
    g_assert_cmpint(g_rename(target, f->dir), ==, 0);

    g_autofree char *alias = g_build_filename(f->root, "alias", NULL);
    g_assert_cmpint(symlink(f->root, alias), ==, 0);
    g_autofree char *via_alias = g_build_filename(alias, "state", NULL);
    g_assert_cmpint(orbit_pin_load(via_alias, display), ==, ORBIT_DISPLAY_AUTO);
    g_assert_false(orbit_pin_save(via_alias, display, ORBIT_DISPLAY_TIMER));
    g_assert_false(orbit_pin_save(via_alias, display, ORBIT_DISPLAY_AUTO));
    g_assert_cmpint(g_unlink(alias), ==, 0);
    g_assert_cmpint(orbit_pin_load(f->home, display), ==, ORBIT_DISPLAY_CLOCK);
}

int
main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add("/pin-store/round-trip", Fixture, NULL, setup, test_round_trip, teardown);
    g_test_add("/pin-store/invalid-contents", Fixture, NULL, setup, test_invalid_contents, teardown);
    g_test_add("/pin-store/unsafe-pin", Fixture, NULL, setup, test_unsafe_pin, teardown);
    g_test_add("/pin-store/unsafe-directory", Fixture, NULL, setup, test_unsafe_directory, teardown);
    return g_test_run();
}
