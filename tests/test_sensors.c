#include "island_sensors.h"

#include <glib/gstdio.h>

static char *make_root(void)
{
    g_autoptr(GError) error = NULL;
    char *root = g_dir_make_tmp("island-sensors-XXXXXX", &error);
    g_assert_no_error(error);
    return root;
}

static void put(const char *root, const char *name, const char *attr, const char *value)
{
    g_autofree char *device = g_build_filename(root, name, NULL);
    g_autofree char *path = g_build_filename(device, attr, NULL);
    g_autoptr(GError) error = NULL;
    g_assert_cmpint(g_mkdir_with_parents(device, 0700), ==, 0);
    g_assert_true(g_file_set_contents(path, value, -1, &error));
    g_assert_no_error(error);
}

static void remove_tree(const char *path)
{
    g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
    g_assert_nonnull(dir);
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        g_autofree char *entry = g_build_filename(path, name, NULL);
        if (g_file_test(entry, G_FILE_TEST_IS_DIR))
            remove_tree(entry);
        else
            g_assert_cmpint(g_remove(entry), ==, 0);
    }
    g_assert_cmpint(g_rmdir(path), ==, 0);
}

static void test_brightness(void)
{
    g_autofree char *root = make_root();
    IslandSensors sensors = {0};
    put(root, "a-invalid", "brightness", "1\n");
    put(root, "a-invalid", "max_brightness", "0\n");
    put(root, "panel", "brightness", " 1\n");
    put(root, "panel", "max_brightness", "3\n");
    int percent;
    g_assert_null(island_sensors_backlight(&sensors, &percent));
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);
    g_assert_cmpstr(island_sensors_backlight(&sensors, &percent), ==, "panel");
    g_assert_cmpint(percent, ==, 33);
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);

    put(root, "panel", "brightness", "2\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, 67);
    put(root, "panel", "brightness", "4\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, 100);
    put(root, "panel", "brightness", "2bad\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);
    g_assert_null(island_sensors_backlight(&sensors, &percent));
    put(root, "panel", "brightness", "1\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);
    put(root, "panel", "brightness", "0\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, 0);

    island_sensors_clear(&sensors);
    put(root, "panel", "brightness", "3\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);
    island_sensors_clear(&sensors);
    remove_tree(root);
}

static void test_brightness_hotplug(void)
{
    g_autofree char *fixture = make_root();
    g_autofree char *root = g_build_filename(fixture, "backlight", NULL);
    g_autofree char *primary = g_build_filename(root, "a-primary", NULL);
    IslandSensors sensors = {0};
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);

    put(root, "z-backup", "max_brightness", "10\n");
    put(root, "z-backup", "brightness", "1\n");
    put(root, "a-primary", "max_brightness", "10\n");
    put(root, "a-primary", "brightness", "5\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);
    put(root, "a-primary", "brightness", "6\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, 60);

    remove_tree(primary);
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);
    int percent;
    g_assert_cmpstr(island_sensors_backlight(&sensors, &percent), ==, "z-backup");
    g_assert_cmpint(percent, ==, 10);
    put(root, "z-backup", "brightness", "2\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, 20);

    remove_tree(root);
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);
    put(root, "z-backup", "max_brightness", "10\n");
    put(root, "z-backup", "brightness", "9\n");
    g_assert_cmpint(island_sensors_brightness(&sensors, root), ==, -1);
    island_sensors_clear(&sensors);
    remove_tree(fixture);
}

static void test_caps(void)
{
    g_autofree char *root = make_root();
    IslandSensors sensors = {0};
    put(root, "platform::capslock", "brightness", "1\n");
    put(root, "input2::numlock", "brightness", "1\n");
    put(root, "input2::capslock", "brightness", "0\n");
    put(root, "input4::capslock", "brightness", "0\n");
    put(root, "input5::capslock", "brightness", "unknown\n");
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, -1);
    put(root, "input4::capslock", "brightness", "12\n");
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, 1);
    put(root, "input2::capslock", "brightness", "1\n");
    put(root, "input4::capslock", "brightness", "0\n");
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, -1);
    put(root, "input2::capslock", "brightness", "0\n");
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, 0);
    island_sensors_clear(&sensors);
    remove_tree(root);
}

static void test_caps_hotplug(void)
{
    g_autofree char *root = make_root();
    g_autofree char *external = g_build_filename(root, "input4::capslock", NULL);
    IslandSensors sensors = {0};
    put(root, "input2::capslock", "brightness", "0\n");
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, -1);
    put(root, "input4::capslock", "brightness", "1\n");
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, -1);
    put(root, "input4::capslock", "brightness", "0\n");
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, 0);
    put(root, "input4::capslock", "brightness", "1\n");
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, 1);

    remove_tree(external);
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, -1);
    put(root, "input2::capslock", "brightness", "1\n");
    g_assert_cmpint(island_sensors_caps(&sensors, root), ==, 1);
    island_sensors_clear(&sensors);
    remove_tree(root);
}

static void test_num_scroll(void)
{
    g_autofree char *root = make_root();
    g_autofree char *other_root = make_root();
    g_autofree char *external = g_build_filename(root, "input4::numlock", NULL);
    IslandSensors sensors = {0};
    put(root, "input2::capslock", "brightness", "1\n");
    g_assert_cmpint(island_sensors_num(&sensors, root), ==, -1);
    g_assert_cmpint(island_sensors_scroll(&sensors, root), ==, -1);

    put(root, "input2::numlock", "brightness", "0\n");
    put(root, "input2::scrolllock", "brightness", "0\n");
    g_assert_cmpint(island_sensors_num(&sensors, root), ==, -1);
    g_assert_cmpint(island_sensors_scroll(&sensors, root), ==, -1);
    put(root, "input2::numlock", "brightness", "9\n");
    g_assert_cmpint(island_sensors_num(&sensors, root), ==, 1);
    g_assert_cmpint(island_sensors_scroll(&sensors, root), ==, -1);
    g_assert_cmpint(island_sensors_num(&sensors, root), ==, -1);

    put(root, "input2::numlock", "brightness", "0\n");
    put(root, "input4::numlock", "brightness", "0\n");
    put(root, "input2::scrolllock", "brightness", "1\n");
    g_assert_cmpint(island_sensors_num(&sensors, root), ==, -1);
    g_assert_cmpint(island_sensors_scroll(&sensors, root), ==, 1);
    put(root, "input4::numlock", "brightness", "1\n");
    g_assert_cmpint(island_sensors_num(&sensors, root), ==, 1);
    remove_tree(external);
    g_assert_cmpint(island_sensors_num(&sensors, root), ==, -1);

    put(other_root, "input2::scrolllock", "brightness", "0\n");
    g_assert_cmpint(island_sensors_scroll(&sensors, other_root), ==, -1);
    put(other_root, "input2::scrolllock", "brightness", "1\n");
    g_assert_cmpint(island_sensors_scroll(&sensors, other_root), ==, 1);
    put(other_root, "input2::scrolllock", "brightness", "unknown\n");
    g_assert_cmpint(island_sensors_scroll(&sensors, other_root), ==, -1);
    put(other_root, "input2::scrolllock", "brightness", "0\n");
    g_assert_cmpint(island_sensors_scroll(&sensors, other_root), ==, -1);
    island_sensors_clear(&sensors);
    remove_tree(other_root);
    remove_tree(root);
}

static void test_keyboard(void)
{
    g_autofree char *root = make_root();
    g_autofree char *other_root = make_root();
    g_autofree char *primary = g_build_filename(root, "platform::kbd_backlight", NULL);
    IslandSensors sensors = {0};
    put(root, "a::numlock", "brightness", "1\n");
    put(root, "a::numlock", "max_brightness", "2\n");
    g_assert_cmpint(island_sensors_keyboard(&sensors, root), ==, -1);
    put(root, "a::numlock", "brightness", "2\n");
    g_assert_cmpint(island_sensors_keyboard(&sensors, root), ==, -1);

    put(root, "platform::kbd_backlight", "max_brightness", "3\n");
    put(root, "platform::kbd_backlight", "brightness", "1\n");
    g_assert_cmpint(island_sensors_keyboard(&sensors, root), ==, -1);
    put(root, "platform::kbd_backlight", "brightness", "2\n");
    g_assert_cmpint(island_sensors_keyboard(&sensors, root), ==, 67);
    g_assert_cmpint(island_sensors_keyboard(&sensors, root), ==, -1);
    put(root, "platform::kbd_backlight", "brightness", "4\n");
    g_assert_cmpint(island_sensors_keyboard(&sensors, root), ==, 100);

    put(root, "z::kbd_backlight", "max_brightness", "10\n");
    put(root, "z::kbd_backlight", "brightness", "1\n");
    g_assert_cmpint(island_sensors_keyboard(&sensors, root), ==, -1);
    remove_tree(primary);
    g_assert_cmpint(island_sensors_keyboard(&sensors, root), ==, -1);
    put(root, "z::kbd_backlight", "brightness", "0\n");
    g_assert_cmpint(island_sensors_keyboard(&sensors, root), ==, 0);

    put(other_root, "z::kbd_backlight", "brightness", "1\n");
    put(other_root, "z::kbd_backlight", "max_brightness", "2\n");
    g_assert_cmpint(island_sensors_keyboard(&sensors, other_root), ==, -1);
    put(other_root, "z::kbd_backlight", "brightness", "2\n");
    g_assert_cmpint(island_sensors_keyboard(&sensors, other_root), ==, 100);
    island_sensors_clear(&sensors);
    remove_tree(other_root);
    remove_tree(root);
}

static void test_low(void)
{
    IslandSensors sensors = {0};
    g_assert_false(island_sensors_low(&sensors, -1, FALSE, 20));
    g_assert_false(island_sensors_low(&sensors, 17, FALSE, 20)); /* quiet startup */
    g_assert_false(island_sensors_low(&sensors, 16, FALSE, 20));
    g_assert_false(island_sensors_low(&sensors, 21, FALSE, 20));
    g_assert_false(island_sensors_low(&sensors, -1, FALSE, 20));
    g_assert_true(island_sensors_low(&sensors, 20, FALSE, 20)); /* inclusive crossing */
    g_assert_false(island_sensors_low(&sensors, 19, FALSE, 20));
    g_assert_false(island_sensors_low(&sensors, 18, TRUE, 20));
    g_assert_false(island_sensors_low(&sensors, 17, TRUE, 20));
    g_assert_true(island_sensors_low(&sensors, 17, FALSE, 20)); /* unplugged low */
    g_assert_false(island_sensors_low(&sensors, 17, FALSE, 20));

    g_assert_false(island_sensors_low(&sensors, 24, FALSE, 20));
    g_assert_false(island_sensors_low(&sensors, 24, FALSE, 25)); /* configuration alone */
    g_assert_false(island_sensors_low(&sensors, 15, TRUE, 20));
    g_assert_false(island_sensors_low(&sensors, 15, FALSE, 0)); /* disabled */
    g_assert_false(island_sensors_low(&sensors, 15, FALSE, 20));
    island_sensors_clear(&sensors);
    g_assert_false(island_sensors_low(&sensors, 14, FALSE, 20));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/sensors/brightness", test_brightness);
    g_test_add_func("/sensors/brightness-hotplug", test_brightness_hotplug);
    g_test_add_func("/sensors/caps", test_caps);
    g_test_add_func("/sensors/caps-hotplug", test_caps_hotplug);
    g_test_add_func("/sensors/num-scroll", test_num_scroll);
    g_test_add_func("/sensors/keyboard", test_keyboard);
    g_test_add_func("/sensors/low", test_low);
    return g_test_run();
}
