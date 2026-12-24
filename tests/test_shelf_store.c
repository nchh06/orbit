#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "island_shelf_store.h"

#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    char *root;
    char *dir;
    char *state;
} Fixture;

static void
setup(Fixture *f, gconstpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    f->root = g_dir_make_tmp("orbit-shelf-test-XXXXXX", &error);
    g_assert_no_error(error);
    g_assert_nonnull(f->root);
    f->dir = g_build_filename(f->root, "orbit", NULL);
    f->state = g_build_filename(f->dir, "shelf", NULL);
}

static void
teardown(Fixture *f, gconstpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    g_assert_true(island_shelf_forget(f->state, &error));
    g_assert_no_error(error);
    if (g_file_test(f->dir, G_FILE_TEST_IS_DIR))
        g_assert_cmpint(g_rmdir(f->dir), ==, 0);
    g_assert_cmpint(g_rmdir(f->root), ==, 0);
    g_free(f->state);
    g_free(f->dir);
    g_free(f->root);
}

static void
assert_mode(const char *path, mode_t mode)
{
    struct stat st;
    g_assert_cmpint(g_stat(path, &st), ==, 0);
    g_assert_cmpuint(st.st_mode & 07777, ==, mode);
    g_assert_cmpuint(st.st_uid, ==, geteuid());
}

static void
put_state(const Fixture *f, const char *data, gssize len)
{
    g_autoptr(GError) error = NULL;
    g_assert_true(g_file_set_contents(f->state, data, len, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_chmod(f->state, 0600), ==, 0);
}

static void
assert_missing_and_round_trip(Fixture *f, gconstpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    GFile *out[4] = { NULL };
    gboolean flags[4] = { FALSE, TRUE, TRUE, TRUE };
    g_assert_cmpuint(island_shelf_load(f->state, out, flags, 4, &error), ==, 0);
    g_assert_no_error(error);
    g_assert_true(island_shelf_forget(f->state, &error));
    g_assert_no_error(error);
    g_assert_false(g_file_test(f->dir, G_FILE_TEST_EXISTS));

    g_autofree char *local = g_build_filename(f->root, "local-\xff\n", NULL);
    g_assert_true(g_file_set_contents(local, "source contents", -1, &error));
    g_assert_no_error(error);
    g_autoptr(GFile) source = g_file_new_for_path(local);
    g_autoptr(GFile) dir = g_file_new_for_path(f->root);
    g_autoptr(GFile) remote = g_file_new_for_uri("https://example.invalid/a");
    GFile *input[] = { source, remote, source, dir };
    const gboolean pins[] = { TRUE, TRUE, FALSE, FALSE };
    g_assert_true(island_shelf_save(f->state, input, pins, G_N_ELEMENTS(input), &error));
    g_assert_no_error(error);
    assert_mode(f->dir, 0700);
    assert_mode(f->state, 0600);

    g_autofree char *state_data = NULL;
    g_assert_true(g_file_get_contents(f->state, &state_data, NULL, &error));
    g_assert_no_error(error);
    g_assert_null(strstr(state_data, "source contents"));
    g_assert_null(strstr(state_data, "example.invalid"));
    g_assert_cmpuint(island_shelf_load(f->state, out, flags, 4, &error), ==, 2);
    g_assert_no_error(error);
    g_autofree char *restored = g_file_get_path(out[0]);
    g_assert_cmpstr(restored, ==, local);
    g_assert_true(flags[0]);
    g_assert_true(g_file_equal(out[1], dir));
    g_assert_false(flags[1]);
    g_assert_null(out[2]);
    g_assert_true(flags[2]);
    g_object_unref(out[0]);
    g_object_unref(out[1]);

    struct stat before, after;
    g_assert_cmpint(g_stat(f->state, &before), ==, 0);
    g_assert_true(island_shelf_save(f->state, input, pins, 1, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_stat(f->state, &after), ==, 0);
    g_assert_true(before.st_ino != after.st_ino);
    assert_mode(f->state, 0600);

    /* A sibling in the state dir and a source listed in state are not owned. */
    g_autofree char *sibling = g_build_filename(f->dir, "keep", NULL);
    g_assert_true(g_file_set_contents(sibling, "unrelated", -1, &error));
    g_assert_no_error(error);
    g_assert_true(island_shelf_forget(f->state, &error));
    g_assert_no_error(error);
    g_assert_false(g_file_test(f->state, G_FILE_TEST_EXISTS));
    g_assert_true(g_file_test(f->dir, G_FILE_TEST_IS_DIR));
    g_autofree char *source_data = NULL;
    g_assert_true(g_file_get_contents(local, &source_data, NULL, &error));
    g_assert_no_error(error);
    g_assert_cmpstr(source_data, ==, "source contents");
    g_assert_cmpint(g_unlink(sibling), ==, 0);
    g_assert_cmpint(g_unlink(local), ==, 0);
}

static void
append_record(GString *state, const char *path, gboolean pinned)
{
    g_autofree char *encoded = g_base64_encode((const guchar *)path, strlen(path));
    g_string_append_printf(state, "%d %s\n", !!pinned, encoded);
}

static void
assert_limits(Fixture *f, gconstpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    GFile *input[18], *out[18] = { NULL };
    gboolean pins[18], flags[18] = { FALSE };
    g_autoptr(GString) state = g_string_new("orbit-shelf-1\n");
    for (guint i = 0; i < G_N_ELEMENTS(input); i++) {
        g_autofree char *local = g_strdup_printf("%s/item-%u", f->root, i);
        g_assert_true(g_file_set_contents(local, "", 0, &error));
        g_assert_no_error(error);
        input[i] = g_file_new_for_path(local);
        pins[i] = i % 2 == 0;
        append_record(state, local, pins[i]);
    }
    g_assert_true(island_shelf_save(f->state, input, pins, G_N_ELEMENTS(input), &error));
    g_assert_no_error(error);
    g_autofree char *saved = NULL;
    g_assert_true(g_file_get_contents(f->state, &saved, NULL, &error));
    g_assert_no_error(error);
    g_assert_true(g_str_has_prefix(state->str, saved));
    guint lines = 0;
    for (const char *p = saved; *p; p++)
        lines += *p == '\n';
    g_assert_cmpuint(lines, ==, 17);

    /* A manually enlarged valid state cannot bypass either output limit. */
    put_state(f, state->str, (gssize)state->len);
    g_assert_cmpuint(island_shelf_load(f->state, out, flags, 2, &error), ==, 2);
    g_assert_no_error(error);
    g_assert_null(out[2]);
    g_clear_object(&out[0]);
    g_clear_object(&out[1]);
    g_assert_cmpuint(island_shelf_load(f->state, out, flags, G_N_ELEMENTS(out), &error),
                     ==, 16);
    g_assert_no_error(error);
    g_assert_null(out[16]);
    for (guint i = 0; i < G_N_ELEMENTS(input); i++) {
        if (i < 16) {
            g_assert_true(g_file_equal(out[i], input[i]));
            g_assert_cmpint(flags[i], ==, pins[i]);
            g_object_unref(out[i]);
        }
        g_autofree char *local = g_file_get_path(input[i]);
        g_object_unref(input[i]);
        g_assert_cmpint(g_unlink(local), ==, 0);
    }
}

static void
assert_bad_entries_and_state(Fixture *f, gconstpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    GFile *out[4] = { NULL };
    gboolean flags[4] = { FALSE };
    g_autofree char *fifo = g_build_filename(f->root, "fifo", NULL);
    g_autofree char *deleted = g_build_filename(f->root, "deleted", NULL);
    g_autofree char *alias = g_strconcat(f->root, "/.", NULL);
    g_assert_cmpint(mkfifo(fifo, 0600), ==, 0);
    g_assert_true(island_shelf_save(f->state, NULL, NULL, 0, &error));
    g_assert_no_error(error);

    g_autoptr(GString) state = g_string_new("orbit-shelf-1\n"
                                           "9 invalid\n1 !!!\n1 LwA=\n");
    append_record(state, "relative/file", TRUE);
    append_record(state, "file:///remote", TRUE);
    append_record(state, fifo, TRUE);
    append_record(state, deleted, TRUE);
    append_record(state, f->root, TRUE);
    append_record(state, alias, FALSE);
    put_state(f, state->str, (gssize)state->len);
    g_assert_cmpuint(island_shelf_load(f->state, out, flags, 4, &error), ==, 1);
    g_assert_no_error(error);
    g_assert_true(flags[0]);
    g_autofree char *restored = g_file_get_path(out[0]);
    g_assert_cmpstr(restored, ==, f->root);
    g_clear_object(&out[0]);

    put_state(f, "bad-header\n", -1);
    g_assert_cmpuint(island_shelf_load(f->state, out, flags, 4, &error), ==, 0);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
    g_clear_error(&error);
    const char embedded_nul[] = "orbit-shelf-1\n1 Lw==\0\n";
    put_state(f, embedded_nul, sizeof embedded_nul - 1);
    g_assert_cmpuint(island_shelf_load(f->state, out, flags, 4, &error), ==, 0);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
    g_clear_error(&error);
    g_autofree char *large = g_strnfill(128 * 1024, 'x');
    put_state(f, large, -1);
    g_assert_cmpuint(island_shelf_load(f->state, out, flags, 4, &error), ==, 0);
    g_assert_nonnull(error);
    g_assert_null(out[0]);
    g_assert_cmpint(g_unlink(fifo), ==, 0);
}

static void
assert_private_state(Fixture *f, gconstpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    g_assert_cmpint(g_mkdir(f->dir, 0700), ==, 0);
    g_autofree char *link = g_build_filename(f->root, "link", NULL);
    g_autofree char *via_link = g_build_filename(link, "shelf", NULL);
    g_assert_cmpint(symlink(f->dir, link), ==, 0);
    g_assert_false(island_shelf_save(via_link, NULL, NULL, 0, &error));
    g_assert_nonnull(error);
    g_clear_error(&error);
    g_assert_cmpint(g_unlink(link), ==, 0);
    g_assert_cmpint(g_chmod(f->dir, 0755), ==, 0);
    g_assert_false(island_shelf_save(f->state, NULL, NULL, 0, &error));
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES);
    g_clear_error(&error);
    g_assert_false(g_file_test(f->state, G_FILE_TEST_EXISTS));
    g_assert_false(island_shelf_forget(f->state, &error));
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES);
    g_clear_error(&error);
    g_assert_cmpint(g_chmod(f->dir, 0700), ==, 0);
    g_assert_true(island_shelf_save(f->state, NULL, NULL, 0, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_chmod(f->state, 0644), ==, 0);
    g_assert_cmpuint(island_shelf_load(f->state, NULL, NULL, 0, &error), ==, 0);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES);
    g_clear_error(&error);
    g_assert_cmpint(g_unlink(f->state), ==, 0);

    g_autofree char *target = g_build_filename(f->root, "target", NULL);
    g_assert_true(g_file_set_contents(target, "keep me", -1, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_chmod(target, 0600), ==, 0);
    g_assert_cmpint(symlink(target, f->state), ==, 0);
    g_assert_cmpuint(island_shelf_load(f->state, NULL, NULL, 0, &error), ==, 0);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
    g_clear_error(&error);
    g_assert_false(island_shelf_save(f->state, NULL, NULL, 0, &error));
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
    g_clear_error(&error);
    g_assert_true(island_shelf_forget(f->state, &error));
    g_assert_no_error(error);
    g_assert_false(g_file_test(f->state, G_FILE_TEST_IS_SYMLINK));
    g_autofree char *untouched = NULL;
    g_assert_true(g_file_get_contents(target, &untouched, NULL, &error));
    g_assert_no_error(error);
    g_assert_cmpstr(untouched, ==, "keep me");
    g_assert_cmpint(g_unlink(target), ==, 0);

    g_assert_cmpint(mkfifo(f->state, 0600), ==, 0);
    g_assert_cmpuint(island_shelf_load(f->state, NULL, NULL, 0, &error), ==, 0);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
    g_clear_error(&error);
    g_assert_false(island_shelf_save(f->state, NULL, NULL, 0, &error));
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
}

int
main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add("/shelf-store/round-trip", Fixture, NULL,
               setup, assert_missing_and_round_trip, teardown);
    g_test_add("/shelf-store/limits", Fixture, NULL, setup, assert_limits, teardown);
    g_test_add("/shelf-store/bad-entries-and-state", Fixture, NULL,
               setup, assert_bad_entries_and_state, teardown);
    g_test_add("/shelf-store/private-state", Fixture, NULL,
               setup, assert_private_state, teardown);
    return g_test_run();
}
