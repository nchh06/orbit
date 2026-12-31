#include "island_agenda.h"
#include "island_holidays.h"
#include <gio/gio.h>

struct IslandAgenda {
    char *path, *result, *lines[3], *next;
    const char *status, *heading;
    guint groups;
    GSourceFunc changed;
    gpointer data;
    GSubprocess *child;
    GDateTime *selected;
    guint timeout;
    gint64 refresh_at, minute;
    int day;
};

static void format_personal(IslandAgenda *a, GDateTime *now)
{
    const gint64 current = g_date_time_to_unix(now);
    g_auto(GStrv) rows = g_strsplit(a->result, "\n", 131);
    if (!rows[0] || (!g_str_equal(rows[0], "READY") && !g_str_equal(rows[0], "PARTIAL"))) {
        a->status = !g_strcmp0(rows[0], "DENIED") ? "Không có quyền đọc lịch" :
                    !g_strcmp0(rows[0], "UNAVAILABLE") ? "Chưa kết nối lịch" : "Không thể tải lịch";
        return;
    }
    a->status = g_str_equal(rows[0], "PARTIAL") ? "Chỉ tải được một số lịch" : NULL;
    g_autoptr(GDateTime) midnight = g_date_time_new_local(g_date_time_get_year(now),
        g_date_time_get_month(now), g_date_time_get_day_of_month(now), 0, 0, 0);
    if (!midnight)
        return;
    g_autoptr(GDateTime) tomorrow = g_date_time_add_days(midnight, 1);
    int n = 0;
    for (int i = 1; rows[i] && i <= 128; ++i) {
        g_auto(GStrv) fields = g_strsplit(rows[i], "\t", 4);
        gint64 start, end;
        if (g_strv_length(fields) != 4 ||
            !g_ascii_string_to_signed(fields[0], 10, G_MININT64, G_MAXINT64, &start, NULL) ||
            !g_ascii_string_to_signed(fields[1], 10, start, G_MAXINT64, &end, NULL))
            continue;
        gsize len;
        g_autofree guchar *decoded = g_base64_decode(fields[3], &len);
        if (len > 4096 || (len && !g_utf8_validate((char *)decoded, len, NULL)))
            continue;
        g_autofree char *title = len ? g_strndup((char *)decoded, len) : g_strdup("Không tiêu đề");
        if (!a->selected && !a->next && start > current) {
            gint64 mins = (start - current + 59) / 60;
            g_autofree char *delay = mins < 60 ? g_strdup_printf("%ld phút", (long)mins) :
                g_strdup_printf("%ld giờ %02ld", (long)(mins / 60), (long)(mins % 60));
            a->next = g_strdup_printf("Còn %s · %s", delay, title);
        }
        if (start >= g_date_time_to_unix(tomorrow))
            break;
        if (n == 3 || (start < g_date_time_to_unix(midnight) && end <= g_date_time_to_unix(midnight)))
            continue;
        g_autoptr(GDateTime) local = g_date_time_new_from_unix_local(start);
        g_autofree char *when = g_str_equal(fields[2], "1") ? g_strdup("Cả ngày") :
            start < g_date_time_to_unix(midnight) ? g_strdup("Từ hôm trước") :
            g_date_time_format(local, "%H:%M");
        a->lines[n++] = g_strdup_printf("%s · %s", when, title);
    }
}

static void format_events(IslandAgenda *a, GDateTime *now)
{
    for (int i = 0; i < 3; i++)
        g_clear_pointer(&a->lines[i], g_free);
    g_clear_pointer(&a->next, g_free);
    a->minute = g_date_time_to_unix(now) / 60;
    a->status = a->heading = NULL;
    if (a->result)
        format_personal(a, now);
    if (a->lines[0])
        return;

    /* Count local calendar days, not 24-hour intervals across DST changes. */
    if (a->groups) {
        GDate date = {0};
        g_date_set_dmy(&date, g_date_time_get_day_of_month(now), g_date_time_get_month(now),
                       g_date_time_get_year(now));
        int count = 0;
        const int limit = a->status ? 2 : 3;
        g_autofree char *countdown = NULL;
        for (int days = 0; days <= 366 && count < limit; days++, g_date_add_days(&date, 1)) {
            int month = g_date_get_month(&date), day = g_date_get_day(&date);
            const char *name = island_holiday_name(a->groups, g_date_get_year(&date), month, day);
            if (!name)
                continue;
            if (!count)
                a->heading = days ? "Ngày lễ sắp tới" : "Ngày lễ hôm nay";
            a->lines[count++] = g_strdup_printf("%02d/%02d · %s", day, month, name);
            if (days && !countdown)
                countdown = g_strdup_printf("Còn %d ngày · %s", days, name);
        }
        if (count && countdown) {
            /* Keep the next personal appointment visible even on an empty day. */
            if (a->next && count > 1) {
                g_free(a->lines[count - 1]);
                a->lines[count - 1] = g_steal_pointer(&a->next);
            }
            if (!a->next)
                a->next = g_steal_pointer(&countdown);
        }
    }
    if (!a->lines[0] && !a->status)
        a->status = "Hôm nay không có sự kiện";
}

static gboolean expire(gpointer data)
{
    IslandAgenda *a = data;
    a->timeout = 0;
    g_subprocess_force_exit(a->child);
    return G_SOURCE_REMOVE;
}

static void received(GObject *child, GAsyncResult *res, gpointer data)
{
    IslandAgenda *a = data;
    g_autofree char *output = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(child), res,
        &output, NULL, NULL) && g_subprocess_get_successful(a->child);
    g_clear_handle_id(&a->timeout, g_source_remove);
    g_clear_object(&a->child);
    if (!a->changed) {
        island_agenda_free(a);
        return;
    }
    g_free(a->result);
    a->result = ok && output ? g_steal_pointer(&output) : g_strdup("ERROR");
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    format_events(a, a->selected ? a->selected : now);
    a->changed(a->data);
}

IslandAgenda *island_agenda_new(const char *path, guint groups, GSourceFunc changed, gpointer data)
{
    IslandAgenda *a = g_new0(IslandAgenda, 1);
    a->path = g_strdup(path);
    a->groups = groups;
    a->changed = changed;
    a->data = data;
    a->status = "Đang tải lịch…";
    return a;
}

IslandAgenda *island_agenda_for_day(const IslandAgenda *home, GDateTime *date)
{
    if (!home || !home->path || !date)
        return NULL;
    IslandAgenda *a = island_agenda_new(home->path, 0, home->changed, home->data);
    a->selected = g_date_time_ref(date);
    island_agenda_refresh(a);
    return a;
}

void island_agenda_set_groups(IslandAgenda *a, guint groups)
{
    if (!a || a->groups == groups)
        return;
    a->groups = groups;
    if (a->day && !a->child) {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        format_events(a, now);
    }
}

void island_agenda_refresh(IslandAgenda *a)
{
    if (!a || a->child)
        return;
    g_autoptr(GDateTime) now = a->selected ? g_date_time_ref(a->selected) : g_date_time_new_now_local();
    int day = 1000 * g_date_time_get_year(now) + g_date_time_get_day_of_year(now);
    if (!a->path) {
        if (day != a->day) {
            a->day = day;
            format_events(a, now);
        }
        return;
    }
    const gint64 minute = g_date_time_to_unix(now) / 60;
    if (day == a->day && g_get_monotonic_time() < a->refresh_at &&
        minute >= a->minute && minute - a->minute <= 5) {
        if (a->result && a->minute != g_date_time_to_unix(now) / 60)
            format_events(a, now);
        return;
    }
    a->day = day;
    a->refresh_at = g_get_monotonic_time() + 5 * G_TIME_SPAN_MINUTE;
    g_autofree char *date = a->selected ? g_date_time_format(now, "%Y-%m-%d") : NULL;
    if (g_file_test(a->path, G_FILE_TEST_IS_REGULAR))
        a->child = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
            G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "python3", "-I", "-B", a->path, date, NULL);
    if (!a->child) {
        g_clear_pointer(&a->result, g_free);
        a->result = g_strdup("UNAVAILABLE");
        format_events(a, now);
        return;
    }
    a->timeout = g_timeout_add_seconds(12, expire, a);
    g_subprocess_communicate_utf8_async(a->child, NULL, NULL, received, a);
}

void island_agenda_snapshot(const IslandAgenda *a, IslandScene *scene)
{
    if (a->child) {
        scene->agenda_status = "Đang tải lịch…";
        return;
    }
    scene->agenda_status = a->status;
    scene->agenda_heading = a->heading;
    scene->agenda_holidays = a->heading != NULL;
    scene->agenda_next = a->next;
    for (int i = 0; i < 3; ++i)
        scene->agenda_lines[i] = a->lines[i];
}

void island_agenda_free(IslandAgenda *a)
{
    if (!a)
        return;
    if (a->child) {
        a->changed = NULL;
        g_clear_handle_id(&a->timeout, g_source_remove);
        g_subprocess_force_exit(a->child);
        return;
    }
    for (int i = 0; i < 3; ++i)
        g_free(a->lines[i]);
    g_free(a->next);
    g_free(a->result);
    g_free(a->path);
    g_clear_pointer(&a->selected, g_date_time_unref);
    g_free(a);
}
