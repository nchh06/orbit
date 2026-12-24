#include "island_holidays.h"

static void test_fixed_groups(void)
{
    const struct {
        guint group;
        int month;
        int day;
        const char *name;
    } cases[] = {
        { ISLAND_HOLIDAY_WORLD, 2, 14, "Lễ Tình nhân" },
        { ISLAND_HOLIDAY_WORLD, 3, 8, "Ngày Quốc tế Phụ nữ" },
        { ISLAND_HOLIDAY_VN, 4, 30, "Ngày Giải phóng miền Nam, thống nhất đất nước" },
        { ISLAND_HOLIDAY_VN, 5, 1, "Ngày Quốc tế Lao động" },
        { ISLAND_HOLIDAY_WORLD, 5, 1, "Ngày Quốc tế Lao động" },
        { ISLAND_HOLIDAY_VN, 9, 2, "Ngày Quốc khánh Việt Nam" },
        { ISLAND_HOLIDAY_VN, 10, 20, "Ngày Phụ nữ Việt Nam" },
        { ISLAND_HOLIDAY_VN, 11, 20, "Ngày Nhà giáo Việt Nam" },
        { ISLAND_HOLIDAY_WORLD, 12, 25, "Lễ Giáng sinh" },
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++)
        g_assert_cmpstr(island_holiday_name(cases[i].group, 2024, cases[i].month, cases[i].day),
                        ==, cases[i].name);

    g_assert_null(island_holiday_name(ISLAND_HOLIDAY_WORLD, 2024, 9, 2));
    g_assert_null(island_holiday_name(ISLAND_HOLIDAY_VN, 2024, 12, 25));
    g_assert_null(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 2024, 12, 25));
    g_assert_null(island_holiday_name(ISLAND_HOLIDAY_VN | ISLAND_HOLIDAY_WORLD, 2024, 2, 10));
    g_assert_null(island_holiday_name(0, 2024, 9, 2));
    g_assert_null(island_holiday_name(8, 2024, 9, 2));
}

static void test_lunar_dates(void)
{
    const struct {
        int year;
        int month;
        int day;
        const char *name;
    } cases[] = {
        { 2024,  2,  2, "Tết Táo Quân" },
        { 2024,  2,  9, "Giao thừa" }, /* 30th day of lunar month 12 */
        { 2024,  2, 10, "Tết Nguyên đán" },
        { 2024,  2, 11, "Tết Nguyên đán" },
        { 2024,  2, 12, "Tết Nguyên đán" },
        { 2024,  2, 13, NULL },
        { 2024,  2, 24, "Tết Nguyên tiêu" },
        { 2024,  4, 11, "Tết Hàn thực" },
        { 2024,  4, 18, "Giỗ Tổ Hùng Vương" },
        { 2024,  6, 10, "Tết Đoan ngọ" },
        { 2024,  9, 17, "Tết Trung thu" },
        { 2025,  1, 22, "Tết Táo Quân" },
        { 2025,  1, 28, "Giao thừa" }, /* 29th day of lunar month 12 */
        { 2025,  1, 29, "Tết Nguyên đán" },
        { 2025,  4,  7, "Giỗ Tổ Hùng Vương" },
        { 2025,  9,  6, "Lễ Vu Lan" },
        { 2025, 10,  6, "Tết Trung thu" },
        { 2026,  2, 10, "Tết Táo Quân" },
        { 2026,  2, 17, "Tết Nguyên đán" },
        { 2026,  4, 26, "Giỗ Tổ Hùng Vương" },
        { 2026,  9, 25, "Tết Trung thu" },
        { 2027,  1, 30, "Tết Táo Quân" },
        { 2027,  2,  6, "Tết Nguyên đán" },
        { 2027,  4, 16, "Giỗ Tổ Hùng Vương" },
        { 2027,  9, 15, "Tết Trung thu" },
        { 2024,  2, 10, "Tết Nguyên đán" }, /* revisit an earlier cached year */
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        const char *actual = island_holiday_name(ISLAND_HOLIDAY_LUNAR, cases[i].year,
                                                 cases[i].month, cases[i].day);
        g_assert_cmpstr(actual, ==, cases[i].name);
    }
}

static void test_leap_month(void)
{
    g_assert_cmpstr(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 2020, 5, 7), ==, "Lễ Phật đản");
    g_assert_null(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 2020, 6, 6)); /* leap 4/15 */
    g_assert_cmpstr(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 2020, 6, 25), ==, "Tết Đoan ngọ");
}

static void test_timezone_and_overlap(void)
{
    /* The new moon on Feb 17, 2007 fell on Feb 18 in UTC+8, not UTC+7. */
    g_assert_cmpstr(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 2007, 2, 17), ==, "Tết Nguyên đán");
    g_assert_null(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 2007, 2, 20));

    g_assert_cmpstr(island_holiday_name(ISLAND_HOLIDAY_LUNAR | ISLAND_HOLIDAY_WORLD, 2010, 2, 14),
                    ==, "Tết Nguyên đán");
    g_assert_cmpstr(island_holiday_name(ISLAND_HOLIDAY_WORLD, 2010, 2, 14), ==, "Lễ Tình nhân");
}

static void test_bounds(void)
{
    guint all = ISLAND_HOLIDAY_VN | ISLAND_HOLIDAY_WORLD | ISLAND_HOLIDAY_LUNAR;
    g_assert_null(island_holiday_name(all, 2024, 0, 1));
    g_assert_null(island_holiday_name(all, 2024, 13, 1));
    g_assert_null(island_holiday_name(all, 2024, 4, -1));
    g_assert_null(island_holiday_name(all, 2024, 4, 31));
    g_assert_null(island_holiday_name(all, 2025, 2, 29));
    g_assert_null(island_holiday_name(all, 0, 1, 1));
    g_assert_null(island_holiday_name(all, 10000, 1, 1));
    g_assert_null(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 1999, 2, 16));
    g_assert_cmpstr(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 2000, 2, 5), ==, "Tết Nguyên đán");
    g_assert_cmpstr(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 2050, 1, 23), ==, "Tết Nguyên đán");
    g_assert_null(island_holiday_name(ISLAND_HOLIDAY_LUNAR, 2051, 2, 11));
    g_assert_cmpstr(island_holiday_name(all, 2051, 1, 1), ==, "Tết Dương lịch");
    g_assert_cmpstr(island_holiday_name(all, 9999, 1, 1), ==, "Tết Dương lịch");
}

static void test_holiday_group(void)
{
    const guint vn = ISLAND_HOLIDAY_VN, world = ISLAND_HOLIDAY_WORLD, lunar = ISLAND_HOLIDAY_LUNAR;
    const guint all = vn | world | lunar;
    g_assert_cmpuint(island_holiday_group(all, 2024, 5, 1), ==, vn);
    g_assert_cmpuint(island_holiday_group(world | lunar, 2024, 5, 1), ==, world);
    g_assert_cmpuint(island_holiday_group(all, 2024, 9, 2), ==, vn);
    g_assert_cmpuint(island_holiday_group(world | lunar, 2024, 9, 2), ==, 0);
    g_assert_cmpuint(island_holiday_group(all, 2024, 12, 25), ==, world);
    g_assert_cmpuint(island_holiday_group(vn, 2024, 12, 25), ==, 0);
    g_assert_cmpuint(island_holiday_group(all, 2010, 2, 14), ==, lunar);
    g_assert_cmpuint(island_holiday_group(vn | world, 2010, 2, 14), ==, world);
    g_assert_cmpuint(island_holiday_group(all, 2020, 6, 6), ==, 0);
    g_assert_cmpuint(island_holiday_group(all, 2051, 1, 1), ==, vn);
    g_assert_cmpuint(island_holiday_group(all, 2025, 2, 29), ==, 0);
    g_assert_cmpuint(island_holiday_group(0, 2024, 5, 1), ==, 0);
}

static void test_lunar_conversion(void)
{
    const struct {
        int year, month, day;
        int lunar_month, lunar_day;
        gboolean leap;
    } cases[] = {
        { 2000,  1,  1, 11, 25, FALSE },
        { 2007,  2, 17,  1,  1, FALSE },
        { 2020,  5,  7,  4, 15, FALSE },
        { 2020,  5, 23,  4,  1, TRUE },
        { 2020,  6,  6,  4, 15, TRUE },
        { 2024,  2, 29,  1, 20, FALSE },
        { 2024,  9, 17,  8, 15, FALSE },
        { 2025,  1, 28, 12, 29, FALSE },
        { 2025,  1, 29,  1,  1, FALSE },
        { 2025,  7, 24,  6, 30, FALSE },
        { 2025,  7, 25,  6,  1, TRUE },
        { 2025,  8, 22,  6, 29, TRUE },
        { 2025,  8, 23,  7,  1, FALSE },
        { 2050,  1, 23,  1,  1, FALSE },
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        int month = 0, day = 0;
        gboolean leap = FALSE;
        g_assert_true(island_lunar_date(cases[i].year, cases[i].month, cases[i].day, &month, &day, &leap));
        g_assert_cmpint(month, ==, cases[i].lunar_month);
        g_assert_cmpint(day, ==, cases[i].lunar_day);
        g_assert_cmpint(leap, ==, cases[i].leap);
    }

    int month = 99, day = 98;
    gboolean leap = TRUE;
    g_assert_false(island_lunar_date(1999, 12, 31, &month, &day, &leap));
    g_assert_false(island_lunar_date(2051, 1, 1, &month, &day, &leap));
    g_assert_false(island_lunar_date(2025, 2, 29, &month, &day, &leap));
    g_assert_false(island_lunar_date(2024, 13, 1, &month, &day, &leap));
    g_assert_false(island_lunar_date(2024, 1, 0, &month, &day, &leap));
    g_assert_cmpint(month, ==, 99);
    g_assert_cmpint(day, ==, 98);
    g_assert_true(leap);
    g_assert_true(island_lunar_date(2024, 2, 10, NULL, &day, NULL));
    g_assert_cmpint(day, ==, 1);
    g_assert_true(island_lunar_date(2050, 12, 31, NULL, NULL, NULL));
}

static void test_lunar_conversion_coverage(void)
{
    int previous_month = 0, previous_day = 0;
    gboolean previous_leap = FALSE;
    GDate civil = { 0 };
    g_date_set_dmy(&civil, 1, G_DATE_JANUARY, 2000);
    for (; g_date_get_year(&civil) <= 2050; g_date_add_days(&civil, 1)) {
        int month = 0, day = 0;
        gboolean leap = FALSE;
        g_assert_true(island_lunar_date(g_date_get_year(&civil), g_date_get_month(&civil),
                                        g_date_get_day(&civil), &month, &day, &leap));
        g_assert_cmpint(month, >=, 1);
        g_assert_cmpint(month, <=, 12);
        g_assert_cmpint(day, >=, 1);
        g_assert_cmpint(day, <=, 30);
        if (previous_day && day == 1) {
            g_assert_cmpint(previous_day, >=, 29);
            g_assert_cmpint(month, ==, leap ? previous_month : previous_month % 12 + 1);
            if (leap)
                g_assert_false(previous_leap);
        } else if (previous_day) {
            g_assert_cmpint(month, ==, previous_month);
            g_assert_cmpint(day, ==, previous_day + 1);
            g_assert_cmpint(leap, ==, previous_leap);
        }
        previous_month = month;
        previous_day = day;
        previous_leap = leap;
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/holidays/fixed-groups", test_fixed_groups);
    g_test_add_func("/holidays/lunar-dates", test_lunar_dates);
    g_test_add_func("/holidays/leap-month", test_leap_month);
    g_test_add_func("/holidays/timezone-and-overlap", test_timezone_and_overlap);
    g_test_add_func("/holidays/bounds", test_bounds);
    g_test_add_func("/holidays/matching-group", test_holiday_group);
    g_test_add_func("/holidays/lunar-conversion", test_lunar_conversion);
    g_test_add_func("/holidays/lunar-conversion-coverage", test_lunar_conversion_coverage);
    return g_test_run();
}
