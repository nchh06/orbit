#include "island_agenda.c"
#include <glib/gstdio.h>

static void test_format(void)
{
    g_autoptr(GDateTime) now = g_date_time_new_local(2026, 6, 18, 12, 0, 0);
    gint64 t = g_date_time_to_unix(now);
    IslandAgenda *a = island_agenda_new("", 0, NULL, NULL);
    a->result = g_strdup_printf("READY\n%ld\t%ld\t1\t\n%ld\t%ld\t0\tSG9w\n",
        (long)t - 43200, (long)t + 43200, (long)t + 90, (long)t + 120);
    format_events(a, now);
    g_assert_null(a->status);
    g_assert_cmpstr(a->lines[0], ==, "Cả ngày · Không tiêu đề");
    g_assert_cmpstr(a->lines[1], ==, "12:01 · Hop");
    g_assert_cmpstr(a->next, ==, "Còn 2 phút · Hop");
    g_autoptr(GDateTime) later = g_date_time_add_minutes(now, 2);
    format_events(a, later);
    g_assert_null(a->next);
    g_free(a->result);
    a->result = g_strdup("DENIED\n");
    format_events(a, now);
    g_assert_null(a->lines[0]);
    g_assert_cmpstr(a->status, ==, "Không có quyền đọc lịch");
    g_free(a->result);
    a->result = g_strdup("READY\n");
    format_events(a, now);
    g_assert_cmpstr(a->status, ==, "Hôm nay không có sự kiện");
    island_agenda_free(a);
}

static void test_holiday_fallback(void)
{
    g_autoptr(GDateTime) now = g_date_time_new_local(2026, 3, 8, 10, 0, 0);
    g_autoptr(GDateTime) yesterday = g_date_time_add_days(now, -1);
    IslandAgenda *a = island_agenda_new(NULL, ISLAND_HOLIDAY_WORLD, NULL, NULL);
    island_agenda_refresh(a);
    g_assert_null(a->child);
    g_assert_null(a->result);
    format_events(a, yesterday);
    g_assert_true(g_str_has_prefix(a->lines[0], "08/03 · "));
    g_assert_true(g_str_has_prefix(a->next, "Còn 1 ngày · "));
    format_events(a, now);
    IslandScene scene = {0};
    island_agenda_snapshot(a, &scene);
    g_assert_true(scene.agenda_holidays);
    g_assert_cmpstr(scene.agenda_heading, ==, "Ngày lễ hôm nay");
    g_assert_cmpstr(scene.agenda_lines[0], ==, "08/03 · Ngày Quốc tế Phụ nữ");
    g_assert_null(scene.agenda_status);
    g_assert_nonnull(scene.agenda_next);

    gint64 t = g_date_time_to_unix(now);
    a->result = g_strdup_printf("READY\n%ld\t%ld\t0\tSG9w\n", (long)t, (long)t + 3600);
    format_events(a, yesterday);
    g_assert_nonnull(a->heading);
    g_assert_nonnull(strstr(a->lines[2], "Hop"));
    format_events(a, now);
    island_agenda_snapshot(a, &scene);
    g_assert_false(scene.agenda_holidays);
    g_assert_cmpstr(scene.agenda_lines[0], ==, "10:00 · Hop");
    g_assert_null(scene.agenda_lines[1]);
    g_free(a->result);
    a->result = g_strdup("DENIED\n");
    format_events(a, now);
    g_assert_nonnull(a->heading);
    g_assert_nonnull(a->status);
    g_assert_null(a->lines[2]);
    g_free(a->result);
    a->result = g_strdup("READY\n");
    format_events(a, now);
    g_assert_nonnull(a->heading);
    g_assert_null(a->status);
    island_agenda_free(a);
}

static gboolean finished(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_REMOVE;
}

static void test_helper(void)
{
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("agenda-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    g_close(fd, NULL);
    g_assert_true(g_file_set_contents(path, "print('UNAVAILABLE')", -1, NULL));
    IslandAgenda *a = island_agenda_new(path, 0, finished, loop);
    island_agenda_refresh(a);
    g_assert_nonnull(a->child);
    g_main_loop_run(loop);
    g_assert_cmpstr(a->status, ==, "Chưa kết nối lịch");
    island_agenda_refresh(a);
    g_assert_null(a->child);
    g_assert_true(g_file_set_contents(path,
        "import sys,datetime\n"
        "assert sys.argv[1:] == ['2027-03-08']\n"
        "t=int(datetime.datetime(2027,3,8,14,30).timestamp())\n"
        "print('READY');print(t,t+60,0,'SG9w',sep='\\t')\n", -1, NULL));
    g_autoptr(GDateTime) day = g_date_time_new_local(2027, 3, 8, 12, 0, 0);
    IslandAgenda *selected = island_agenda_for_day(a, day);
    g_assert_nonnull(selected->child);
    g_main_loop_run(loop);
    g_assert_cmpstr(selected->lines[0], ==, "14:30 · Hop");
    g_assert_null(selected->next);
    g_assert_cmpstr(a->status, ==, "Chưa kết nối lịch");
    island_agenda_free(selected);
    island_agenda_free(a);
    g_remove(path);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/agenda/format", test_format);
    g_test_add_func("/agenda/holiday-fallback", test_holiday_fallback);
    g_test_add_func("/agenda/helper", test_helper);
    return g_test_run();
}
