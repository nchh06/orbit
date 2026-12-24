#define _POSIX_C_SOURCE 200809L
#include "island_controls.h"
#include <unistd.h>
#include <glib/gstdio.h>

static void fixture(const char *name, const char *contents)
{
    g_assert_true(g_file_set_contents(name, contents, -1, NULL));
}

static void drain(int ms)
{
    gint64 end = g_get_monotonic_time() + ms * 1000;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
}

int main(void)
{
    g_autofree char *root = g_dir_make_tmp("orbit-controls-XXXXXX", NULL);
    g_assert_nonnull(root);
    g_assert_cmpint(g_chdir(root), ==, 0);
    g_assert_true(g_setenv("PATH", root, TRUE));
    g_assert_true(g_setenv("ISLAND_CONTROLS_PROC_ROOT", root, TRUE));
    g_assert_true(g_setenv("ISLAND_CONTROLS_SYS_ROOT", root, TRUE));
    const char *names[] = {"nmcli", "bluetoothctl", "wpctl", "noctalia"};
    for (guint i = 0; i < 4; i++) {
        fixture(names[i], "#!/bin/sh\n"
            "case \"${0##*/} $*\" in\n"
            "'nmcli --colors no radio wifi') echo enabled;;\n"
            "'bluetoothctl show') echo 'Powered: no';;\n"
            "'wpctl get-volume @DEFAULT_AUDIO_SOURCE@') echo 'Volume: 0.9 [MUTED]';;\n"
            "'noctalia msg notification-dnd-status') echo off;;\n"
            "'nmcli --colors no radio wifi off'|'bluetoothctl power on'|"
            "'wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle'|'noctalia msg notification-dnd-toggle')"
            " echo ok > \"${0##*/}.ok\";;\n"
            "*) exit 1;; esac\n");
        g_assert_cmpint(g_chmod(names[i], 0700), ==, 0);
    }
    fixture("stat", "cpu  20 0 10 70 0\n");
    fixture("meminfo", "MemTotal: 1000 kB\nMemAvailable: 250 kB\n");
    int state[4];
    double values[METRIC_COUNT];
    g_assert_cmpint(g_mkdir_with_parents("class/drm/card1/0000:01:00.0/power", 0700), ==, 0);
    g_assert_cmpint(symlink("0000:01:00.0", "class/drm/card1/device"), ==, 0);
    fixture("class/drm/card1/device/vendor", "0x10de\n");
    fixture("class/drm/card1/device/power/runtime_status", "suspended\n");
    fixture("nvidia-smi", "#!/bin/sh\necho query >> probe\n"
            "test \"$1\" = '--id=0000:01:00.0' || exit 1\n"
            "echo '00000000:01:00.0, 41, 72, 2048, 8192'\n");
    g_assert_cmpint(g_chmod("nvidia-smi", 0700), ==, 0);
    IslandControls *c = island_controls_new(15, METRICS_ALL);
    island_controls_read(c, state, values);
    drain(400);
    g_assert_false(g_file_test("probe", G_FILE_TEST_EXISTS));
    fixture("class/drm/card1/device/power/runtime_status", "active\n");
    fixture("stat", "cpu  40 0 15 145 0\n");
    island_controls_read(c, state, values);
    g_assert_cmpfloat(values[METRIC_CPU], ==, -1);
    g_assert_cmpfloat(values[METRIC_RAM], ==, 75);
    g_assert_cmpfloat(values[METRIC_CPU_TEMP], ==, -1);
    g_assert_cmpfloat(values[METRIC_GPU], ==, -1);
    for (int i = 0; i < 4; i++) {
        g_assert_cmpint(state[i], ==, i == 0);
        island_controls_toggle(c, i);
    }
    drain(500);
    fixture("class/drm/card1/device/power/runtime_status", "suspending\n");
    island_controls_read(c, state, values);
    g_assert_cmpfloat(values[METRIC_CPU], ==, 25);
    g_assert_cmpfloat(values[METRIC_GPU], ==, 41);
    g_assert_cmpfloat(values[METRIC_GPU_TEMP], ==, 72);
    g_assert_cmpfloat(values[METRIC_VRAM], ==, 25);
    island_controls_free(c);
    drain(100);
    g_remove("probe");
    fixture("class/drm/card1/device/power/runtime_status", "active\n");
    c = island_controls_new(0, METRICS_ALL & ~METRICS_GPU);
    island_controls_read(c, state, values);
    drain(150);
    island_controls_free(c);
    g_assert_false(g_file_test("probe", G_FILE_TEST_EXISTS));
    g_remove("nvidia-smi");
    fixture("class/drm/card1/device/vendor", "0x1002\n");
    fixture("class/drm/card1/device/gpu_busy_percent", "87\n");
    fixture("class/drm/card1/device/mem_info_vram_used", "300\n");
    fixture("class/drm/card1/device/mem_info_vram_total", "500\n");
    g_assert_cmpint(g_mkdir_with_parents("class/drm/card1/device/hwmon/hwmon0", 0700), ==, 0);
    fixture("class/drm/card1/device/hwmon/hwmon0/temp1_input", "84200\n");
    c = island_controls_new(0, METRICS_GPU);
    island_controls_read(c, state, values);
    drain(150);
    island_controls_read(c, state, values);
    g_assert_cmpfloat(values[METRIC_RAM], ==, -1);
    g_assert_cmpfloat(values[METRIC_GPU], ==, 87);
    g_assert_cmpfloat(values[METRIC_GPU_TEMP], ==, 84.2);
    g_assert_cmpfloat(values[METRIC_VRAM], ==, 60);
    island_controls_free(c);
    drain(100);
    g_remove("class/drm/card1/device/hwmon/hwmon0/temp1_input");
    g_rmdir("class/drm/card1/device/hwmon/hwmon0");
    g_rmdir("class/drm/card1/device/hwmon");
    g_remove("class/drm/card1/device/gpu_busy_percent");
    g_remove("class/drm/card1/device/mem_info_vram_used");
    g_remove("class/drm/card1/device/mem_info_vram_total");
    g_remove("class/drm/card1/device/vendor");
    g_remove("class/drm/card1/device/power/runtime_status");
    g_rmdir("class/drm/card1/device/power");
    g_remove("class/drm/card1/device");
    g_rmdir("class/drm/card1/0000:01:00.0");
    g_rmdir("class/drm/card1");
    g_rmdir("class/drm");
    g_rmdir("class");
    for (int i = 0; i < 4; i++) {
        g_autofree char *marker = g_strconcat(names[i], ".ok", NULL);
        g_assert_cmpint(g_remove(marker), ==, 0);
        g_remove(names[i]);
    }
    c = island_controls_new(1, FALSE);
    island_controls_read(c, state, values);
    for (int i = 0; i < 4; i++)
        g_assert_cmpint(state[i], ==, -1);
    g_assert_cmpfloat(values[METRIC_RAM], ==, -1);
    island_controls_free(c);
    g_remove("stat");
    g_remove("meminfo");
    g_chdir("/");
    g_assert_cmpint(g_rmdir(root), ==, 0);
    g_print("PASS controls: four simulated toggles, CPU, RAM, NVIDIA/AMD, suspend guard, masks and missing services\n");
}
