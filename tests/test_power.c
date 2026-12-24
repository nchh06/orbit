#include "island_power.h"

#include <glib/gstdio.h>

static char *make_root(void)
{
    g_autoptr(GError) error = NULL;
    char *root = g_dir_make_tmp("island-power-XXXXXX", &error);
    g_assert_no_error(error);
    return root;
}

static void put(const char *root, const char *name, const char *attr, const char *value)
{
    g_autofree char *supply = g_build_filename(root, name, NULL);
    g_autofree char *path = g_build_filename(supply, attr, NULL);
    g_autoptr(GError) error = NULL;

    g_assert_cmpint(g_mkdir_with_parents(supply, 0700), ==, 0);
    g_assert_true(g_file_set_contents(path, value, -1, &error));
    g_assert_no_error(error);
}

static void remove_root(const char *root)
{
    g_autoptr(GDir) supplies = g_dir_open(root, 0, NULL);
    g_assert_nonnull(supplies);
    const char *name;
    while ((name = g_dir_read_name(supplies))) {
        g_autofree char *supply = g_build_filename(root, name, NULL);
        g_autoptr(GDir) attrs = g_dir_open(supply, 0, NULL);
        g_assert_nonnull(attrs);
        const char *attr;
        while ((attr = g_dir_read_name(attrs))) {
            g_autofree char *path = g_build_filename(supply, attr, NULL);
            g_assert_cmpint(g_remove(path), ==, 0);
        }
        g_assert_cmpint(g_rmdir(supply), ==, 0);
    }
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

static void test_transitions(void)
{
    g_autofree char *root = make_root();
    IslandPower power = {0};

    put(root, "AC", "type", "Mains\n");
    put(root, "AC", "online", "0\n");
    put(root, "BAT0", "type", "Battery\n");
    put(root, "BAT0", "capacity", "57\n");
    g_assert_false(island_power_poll(&power, root));
    g_assert_false(power.online);
    g_assert_cmpint(power.percent, ==, 57);

    put(root, "AC", "online", "1\n");
    g_assert_true(island_power_poll(&power, root));
    g_assert_true(power.online);
    put(root, "BAT0", "capacity", "58\n");
    g_assert_false(island_power_poll(&power, root));
    g_assert_cmpint(power.percent, ==, 58);

    put(root, "AC", "online", "0\n");
    g_assert_true(island_power_poll(&power, root));
    g_assert_false(power.online);
    g_assert_false(island_power_poll(&power, root));
    remove_root(root);
}

static void test_unavailable(void)
{
    g_autofree char *root = make_root();
    g_autofree char *missing = g_build_filename(root, "missing", NULL);
    IslandPower power = {0};

    g_assert_false(island_power_poll(&power, missing));
    g_assert_cmpint(power.percent, ==, -1);
    g_assert_false(island_power_poll(&power, root));

    put(root, "AC", "type", "Mains\n");
    g_assert_false(island_power_poll(&power, root));
    put(root, "AC", "online", "1\n");
    g_assert_false(island_power_poll(&power, root));
    g_assert_true(power.online);

    put(root, "AC", "online", "1junk\n");
    put(root, "USB", "type", "USB\n");
    put(root, "USB", "online", "0\n");
    g_assert_false(island_power_poll(&power, root));
    g_assert_true(power.online);
    g_assert_false(island_power_poll(&power, missing));
    g_assert_true(power.online);

    put(root, "USB", "online", "1\n");
    g_assert_false(island_power_poll(&power, root));
    g_assert_true(power.online);
    put(root, "USB", "online", "0\n");
    put(root, "AC", "online", "1\n");
    g_assert_false(island_power_poll(&power, root));
    put(root, "AC", "online", "0\n");
    g_assert_true(island_power_poll(&power, root));
    g_assert_false(power.online);
    remove_root(root);
}

static void test_external_supplies(void)
{
    g_autofree char *root = make_root();
    IslandPower power = {0};

    put(root, "AC", "type", "Mains\n");
    put(root, "AC", "online", "0\n");
    put(root, "peripheral", "type", "USB\n");
    put(root, "peripheral", "scope", "Device\n");
    put(root, "peripheral", "online", "1\n");
    put(root, "wireless", "type", "Wireless\n");
    put(root, "wireless", "online", "1\n");
    g_assert_false(island_power_poll(&power, root));
    g_assert_false(power.online);

    const char *types[] = {"USB", "USB_C", "USB_PD"};
    for (guint i = 0; i < G_N_ELEMENTS(types); i++) {
        put(root, types[i], "type", types[i]);
        put(root, types[i], "scope", "System\n");
        put(root, types[i], "online", "1\n");
        g_assert_true(island_power_poll(&power, root));
        g_assert_true(power.online);
        g_assert_cmpint(power.percent, ==, -1);
        put(root, types[i], "online", "0\n");
        g_assert_true(island_power_poll(&power, root));
        g_assert_false(power.online);
    }
    remove_root(root);
}

static void test_battery_percentage(void)
{
    g_autofree char *root = make_root();
    IslandPower power = {0};

    put(root, "BAT1", "type", "Battery\n");
    put(root, "BAT1", "capacity", "100\n");
    put(root, "BAT0", "type", "Battery\n");
    put(root, "BAT0", "capacity", "0\n");
    put(root, "BAT0", "present", "0\n");
    put(root, "mouse", "type", "Battery\n");
    put(root, "mouse", "scope", "Device\n");
    put(root, "mouse", "capacity", "50\n");
    g_assert_false(island_power_poll(&power, root));
    g_assert_cmpint(power.percent, ==, 100);

    put(root, "BAT0", "present", "1\n");
    g_assert_false(island_power_poll(&power, root));
    g_assert_cmpint(power.percent, ==, 0);
    put(root, "BAT0", "capacity", "101\n");
    put(root, "BAT1", "capacity", "garbage\n");
    g_assert_false(island_power_poll(&power, root));
    g_assert_cmpint(power.percent, ==, -1);
    remove_root(root);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/power/transitions", test_transitions);
    g_test_add_func("/power/unavailable", test_unavailable);
    g_test_add_func("/power/external-supplies", test_external_supplies);
    g_test_add_func("/power/battery-percentage", test_battery_percentage);
    return g_test_run();
}
