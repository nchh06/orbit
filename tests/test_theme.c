#include "island_theme.h"

static void colors(void)
{
    guint32 rgb = 1;
    g_assert_true(island_theme_parse_color(NULL, &rgb));
    g_assert_cmphex(rgb, ==, 0);
    g_assert_true(island_theme_parse_color("#000000", &rgb));
    g_assert_cmphex(rgb, ==, 0x01000000);
    g_assert_true(island_theme_parse_color("9aDDcc", &rgb));
    g_assert_cmphex(rgb, ==, 0x01000000 | ISLAND_DEFAULT_ACCENT);
    g_assert_true(island_theme_parse_color("", &rgb));
    g_assert_cmphex(rgb, ==, 0);
}

static void invalid(void)
{
    const char *values[] = {"#", "#abc", "1234567", "ff-fff", "0x123456", "abcdef "};
    guint32 rgb = 1;
    for (guint i = 0; i < G_N_ELEMENTS(values); ++i) {
        g_assert_false(island_theme_parse_color(values[i], &rgb));
        g_assert_cmphex(rgb, ==, 1);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/theme/colors", colors);
    g_test_add_func("/theme/invalid", invalid);
    return g_test_run();
}
