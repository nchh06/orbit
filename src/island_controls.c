#include "island_controls.h"

#include <gio/gio.h>
#include <math.h>

enum { WIFI, BLUETOOTH, MIC, N_CONTROLS };
enum { COMMAND_TIMEOUT_MS = 1500 };

typedef struct Command Command;

typedef struct {
    guint64 total, idle;
    gboolean valid;
} CpuSample;

typedef struct {
    CpuSample sample;
    double values[METRIC_COUNT];
} Metrics;

struct IslandControls {
    guint refs, mask, metrics_mask;
    gboolean stopped;
    GMainContext *context;
    int state[N_CONTROLS];
    Command *commands[N_CONTROLS];
    gboolean toggle_pending[N_CONTROLS];
    GCancellable *metrics_cancel;
    gboolean metrics_pending;
    char *proc_root, *sys_root;
    Metrics metrics;
};

struct Command {
    IslandControls *owner;
    GSubprocess *process;
    GCancellable *cancel;
    GSource *timeout;
    guint index;
    gboolean toggle;
};

static IslandControls *controls_ref(IslandControls *controls)
{
    controls->refs++;
    return controls;
}

static void controls_unref(IslandControls *controls)
{
    if (--controls->refs)
        return;
    g_main_context_unref(controls->context);
    g_clear_object(&controls->metrics_cancel);
    g_free(controls->proc_root);
    g_free(controls->sys_root);
    g_free(controls);
}

static const char *const queries[N_CONTROLS][6] = {
    [WIFI] = { "nmcli", "--colors", "no", "radio", "wifi", NULL },
    [BLUETOOTH] = { "bluetoothctl", "show", NULL },
    [MIC] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SOURCE@", NULL },
};

static int parse_state(guint index, char *output)
{
    if (!output)
        return -1;
    g_strstrip(output);

    if (index == WIFI) {
        if (g_str_equal(output, "enabled"))
            return 1;
        if (g_str_equal(output, "disabled"))
            return 0;
    } else if (index == BLUETOOTH) {
        g_auto(GStrv) lines = g_strsplit(output, "\n", -1);
        for (guint i = 0; lines[i]; i++) {
            const char *line = g_strstrip(lines[i]);
            if (g_str_equal(line, "Powered: yes"))
                return 1;
            if (g_str_equal(line, "Powered: no"))
                return 0;
        }
    } else if (index == MIC && g_str_has_prefix(output, "Volume: ")) {
        const char *volume = output + sizeof("Volume: ") - 1;
        char *end;
        double value = g_ascii_strtod(volume, &end);
        if (end != volume && isfinite(value) && value >= 0) {
            if (!*end)
                return 1;
            if (g_ascii_isspace(*end) && g_str_equal(g_strstrip(end), "[MUTED]"))
                return 0;
        }
    }
    return -1;
}

static void stop_command(Command *command)
{
    g_source_destroy(command->timeout);
    g_subprocess_force_exit(command->process);
    g_cancellable_cancel(command->cancel);
}

static gboolean command_timed_out(gpointer data)
{
    stop_command(data);
    return G_SOURCE_REMOVE;
}

static void start_command(IslandControls *controls, guint index, gboolean toggle);

static void command_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Command *command = data;
    IslandControls *controls = command->owner;
    guint index = command->index;
    g_assert(index < N_CONTROLS);
    g_autofree char *output = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &output,
                                                       NULL, NULL) &&
                  !g_cancellable_is_cancelled(command->cancel) &&
                  g_subprocess_get_successful(command->process);

    g_source_destroy(command->timeout);
    g_source_unref(command->timeout);
    controls->commands[index] = NULL;
    if (!controls->stopped) {
        if (command->toggle) {
            if (!ok)
                controls->state[index] = -1;
            start_command(controls, index, FALSE);
        } else {
            controls->state[index] = ok ? parse_state(index, output) : -1;
            if (controls->toggle_pending[index] && controls->state[index] >= 0)
                start_command(controls, index, TRUE);
            controls->toggle_pending[index] = FALSE;
        }
    }
    g_object_unref(command->process);
    g_object_unref(command->cancel);
    controls_unref(controls);
    g_free(command);
}

static void start_command(IslandControls *controls, guint index, gboolean toggle)
{
    gboolean on = controls->state[index] == 0;
    const char *const setters[N_CONTROLS][7] = {
        [WIFI] = { "nmcli", "--colors", "no", "radio", "wifi", on ? "on" : "off", NULL },
        [BLUETOOTH] = { "bluetoothctl", "power", on ? "on" : "off", NULL },
        [MIC] = { "wpctl", "set-mute", "@DEFAULT_AUDIO_SOURCE@", "toggle", NULL },
    };
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(
        G_SUBPROCESS_FLAGS_STDERR_SILENCE |
        (toggle ? G_SUBPROCESS_FLAGS_STDOUT_SILENCE : G_SUBPROCESS_FLAGS_STDOUT_PIPE));
    g_subprocess_launcher_setenv(launcher, "LC_ALL", "C", TRUE);
    g_subprocess_launcher_setenv(launcher, "NO_COLOR", "1", TRUE);
    GSubprocess *process = g_subprocess_launcher_spawnv(launcher,
        toggle ? setters[index] : queries[index], NULL);
    if (!process) {
        controls->state[index] = -1;
        return;
    }

    Command *command = g_new0(Command, 1);
    command->owner = controls_ref(controls);
    command->process = process;
    command->cancel = g_cancellable_new();
    command->index = index;
    command->toggle = toggle;
    command->timeout = g_timeout_source_new(COMMAND_TIMEOUT_MS);
    controls->commands[index] = command;

    g_source_set_callback(command->timeout, command_timed_out, command, NULL);
    g_source_attach(command->timeout, controls->context);
    g_subprocess_communicate_utf8_async(process, NULL, command->cancel, command_done, command);
}

static CpuSample sample_cpu(const char *root)
{
    g_autofree char *path = g_build_filename(root, "stat", NULL);
    g_autofree char *text = NULL;
    CpuSample sample = { 0 };
    if (!g_file_get_contents(path, &text, NULL, NULL) || !g_str_has_prefix(text, "cpu "))
        return sample;

    char *end = strchr(text, '\n');
    if (end)
        *end = '\0';
    g_auto(GStrv) parts = g_strsplit_set(text + 4, " \t", -1);
    guint fields = 0;
    /* guest and guest_nice are already accounted for in user and nice. */
    for (guint i = 0; fields < 8 && parts[i]; i++) {
        if (!*parts[i])
            continue;
        guint64 n;
        if (!g_ascii_string_to_unsigned(parts[i], 10, 0, G_MAXUINT64 - sample.total, &n, NULL))
            return (CpuSample){ 0 };
        sample.total += n;
        if (fields == 3 || fields == 4)
            sample.idle += n;
        fields++;
    }
    sample.valid = fields >= 4;
    return sample;
}

static gboolean read_kib(char *text, guint64 *value)
{
    char *number = g_strstrip(text);
    if (!g_str_has_suffix(number, " kB"))
        return FALSE;
    number[strlen(number) - 3] = '\0';
    return g_ascii_string_to_unsigned(g_strstrip(number), 10, 0, G_MAXUINT64, value, NULL);
}

static double sample_ram(const char *root)
{
    g_autofree char *path = g_build_filename(root, "meminfo", NULL);
    g_autofree char *text = NULL;
    if (!g_file_get_contents(path, &text, NULL, NULL))
        return -1;

    guint64 total = 0, available = 0;
    gboolean have_available = FALSE;
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    for (guint i = 0; lines[i]; i++) {
        if (g_str_has_prefix(lines[i], "MemTotal:"))
            read_kib(lines[i] + sizeof("MemTotal:") - 1, &total);
        else if (g_str_has_prefix(lines[i], "MemAvailable:"))
            have_available = read_kib(lines[i] + sizeof("MemAvailable:") - 1, &available);
    }
    return total && have_available && available <= total
        ? 100.0 * (double)(total - available) / (double)total : -1;
}

static double read_temp(const char *directory, const char *name)
{
    g_autofree char *path = g_build_filename(directory, name, NULL);
    g_autofree char *text = NULL;
    guint64 milli;
    return g_file_get_contents(path, &text, NULL, NULL) &&
           g_ascii_string_to_unsigned(g_strstrip(text), 10, 0, 200000, &milli, NULL)
        ? milli / 1000.0 : -1;
}

static gboolean cpu_sensor(const char *directory, gboolean hwmon)
{
    g_autofree char *path = g_build_filename(directory, hwmon ? "name" : "type", NULL);
    g_autofree char *text = NULL;
    if (!g_file_get_contents(path, &text, NULL, NULL))
        return FALSE;
    const char *type = g_strstrip(text);
    if (hwmon)
        return g_str_equal(type, "coretemp") || g_str_equal(type, "k10temp") ||
               g_str_equal(type, "zenpower") || g_str_equal(type, "cpu_thermal");
    return g_str_equal(type, "x86_pkg_temp") || g_str_has_prefix(type, "cpu-") ||
           g_str_has_prefix(type, "cpu_");
}

static double sample_temp_class(const char *root, gboolean hwmon, GCancellable *cancel)
{
    g_autofree char *path = g_build_filename(root, "class", hwmon ? "hwmon" : "thermal", NULL);
    g_autoptr(GDir) sensors = g_dir_open(path, 0, NULL);
    const char *name;
    double temp = -1;
    while (sensors && !g_cancellable_is_cancelled(cancel) && (name = g_dir_read_name(sensors))) {
        if (!g_str_has_prefix(name, hwmon ? "hwmon" : "thermal_zone"))
            continue;
        g_autofree char *directory = g_build_filename(path, name, NULL);
        if (cpu_sensor(directory, hwmon)) {
            double value = read_temp(directory, hwmon ? "temp1_input" : "temp");
            temp = MAX(temp, value);
        }
    }
    return temp;
}

static char *attribute(const char *device, const char *name)
{
    g_autofree char *path = g_build_filename(device, name, NULL);
    char *value = NULL;
    return g_file_get_contents(path, &value, NULL, NULL) ? g_strstrip(value) : NULL;
}

static gboolean active_device(const char *device)
{
    g_autofree char *status = attribute(device, "power/runtime_status");
    return g_strcmp0(status, "active") == 0;
}

static double number(const char *value, double limit)
{
    if (!value)
        return -1;
    char *end = NULL;
    double n = g_ascii_strtod(value, &end);
    return end != value && !*end && isfinite(n) && n >= 0 && n <= limit ? n : -1;
}

static double memory_percent(const char *used, const char *total)
{
    double max = number(total, G_MAXDOUBLE);
    double current = number(used, max);
    return max > 0 && current >= 0 ? current / max * 100 : -1;
}

static void sample_nvidia(const char *device, guint mask, double *values, GCancellable *cancel)
{
    g_autofree char *link = g_file_read_link(device, NULL);
    if (!link)
        return;
    g_autofree char *pci = g_path_get_basename(link);
    if (!g_regex_match_simple("^[[:xdigit:]]{4}:[[:xdigit:]]{2}:[[:xdigit:]]{2}\\.[0-7]$", pci, 0, 0))
        return;
    g_autofree char *id = g_strconcat("--id=", pci, NULL);
    g_autoptr(GString) query = g_string_new("--query-gpu=pci.bus_id");
    if (mask & METRIC_BIT(METRIC_GPU))
        g_string_append(query, ",utilization.gpu");
    if (mask & METRIC_BIT(METRIC_GPU_TEMP))
        g_string_append(query, ",temperature.gpu");
    if (mask & METRIC_BIT(METRIC_VRAM))
        g_string_append(query, ",memory.used,memory.total");
    if (g_cancellable_is_cancelled(cancel) || !active_device(device))
        return;
    g_autoptr(GSubprocess) proc = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
        G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "/usr/bin/timeout", "-k", "0.2", "1",
        "nvidia-smi", id, query->str, "--format=csv,noheader,nounits", NULL);
    g_autofree char *output = NULL;
    if (!proc || !g_subprocess_communicate_utf8(proc, NULL, cancel, &output, NULL, NULL) ||
        !g_subprocess_get_successful(proc) || !output)
        return;
    g_auto(GStrv) fields = g_strsplit(g_strstrip(output), ",", -1);
    guint n = g_strv_length(fields), i = 1;
    for (guint j = 0; j < n; j++)
        g_strstrip(fields[j]);
    if (i < n && (mask & METRIC_BIT(METRIC_GPU)))
        values[METRIC_GPU] = number(fields[i++], 100);
    if (i < n && (mask & METRIC_BIT(METRIC_GPU_TEMP)))
        values[METRIC_GPU_TEMP] = number(fields[i++], 200);
    if (i + 1 < n && (mask & METRIC_BIT(METRIC_VRAM)))
        values[METRIC_VRAM] = memory_percent(fields[i], fields[i + 1]);
}

static void sample_gpu(const char *root, guint mask, double *values, GCancellable *cancel)
{
    g_autofree char *path = g_build_filename(root, "class", "drm", NULL);
    g_autoptr(GDir) cards = g_dir_open(path, 0, NULL);
    const char *name;
    while (cards && !g_cancellable_is_cancelled(cancel) && (name = g_dir_read_name(cards))) {
        if (!g_str_has_prefix(name, "card") || !name[4] || name[4 + strspn(name + 4, "0123456789")])
            continue;
        g_autofree char *device = g_build_filename(path, name, "device", NULL);
        if (!active_device(device) || g_cancellable_is_cancelled(cancel))
            continue;
        g_autofree char *vendor = attribute(device, "vendor");
        if (g_strcmp0(vendor, "0x10de") == 0) {
            sample_nvidia(device, mask, values, cancel);
            return;
        }
        if (g_strcmp0(vendor, "0x1002") != 0)
            continue;
        if ((mask & METRIC_BIT(METRIC_GPU)) && !g_cancellable_is_cancelled(cancel)) {
            g_autofree char *load = attribute(device, "gpu_busy_percent");
            values[METRIC_GPU] = number(load, 100);
        }
        if ((mask & METRIC_BIT(METRIC_VRAM)) && !g_cancellable_is_cancelled(cancel)) {
            g_autofree char *used = attribute(device, "mem_info_vram_used");
            g_autofree char *total = attribute(device, "mem_info_vram_total");
            values[METRIC_VRAM] = memory_percent(used, total);
        }
        if ((mask & METRIC_BIT(METRIC_GPU_TEMP)) && !g_cancellable_is_cancelled(cancel)) {
            g_autofree char *dir = g_build_filename(device, "hwmon", NULL);
            g_autoptr(GDir) sensors = g_dir_open(dir, 0, NULL);
            const char *sensor;
            while (sensors && !g_cancellable_is_cancelled(cancel) &&
                   (sensor = g_dir_read_name(sensors))) {
                g_autofree char *hwmon = g_build_filename(dir, sensor, NULL);
                values[METRIC_GPU_TEMP] = read_temp(hwmon, "temp1_input");
                if (values[METRIC_GPU_TEMP] >= 0)
                    break;
            }
        }
        return; /* Never combine utilization and memory from different cards. */
    }
}

static void sample_metrics(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    const IslandControls *controls = data;
    if (g_task_return_error_if_cancelled(task))
        return;
    Metrics *metrics = g_new(Metrics, 1);
    CpuSample previous = controls->metrics.sample;
    guint mask = controls->metrics_mask;
    CpuSample current = (mask & METRIC_BIT(METRIC_CPU)) ? sample_cpu(controls->proc_root) : (CpuSample){0};
    metrics->sample = current;
    for (int i = 0; i < METRIC_COUNT; i++)
        metrics->values[i] = -1;
    if (previous.valid && current.valid && current.total > previous.total &&
        current.idle >= previous.idle) {
        guint64 total = current.total - previous.total;
        guint64 idle = current.idle - previous.idle;
        if (idle <= total)
            metrics->values[METRIC_CPU] = 100.0 * (double)(total - idle) / (double)total;
    }
    if ((mask & METRIC_BIT(METRIC_RAM)) && !g_cancellable_is_cancelled(cancel))
        metrics->values[METRIC_RAM] = sample_ram(controls->proc_root);
    if ((mask & METRIC_BIT(METRIC_CPU_TEMP)) && !g_cancellable_is_cancelled(cancel)) {
        double temp = sample_temp_class(controls->sys_root, FALSE, cancel);
        metrics->values[METRIC_CPU_TEMP] = temp >= 0 ? temp : sample_temp_class(controls->sys_root, TRUE, cancel);
    }
    if (mask & METRICS_GPU)
        sample_gpu(controls->sys_root, mask, metrics->values, cancel);
    g_task_return_pointer(task, metrics, g_free);
}

static void metrics_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    IslandControls *controls = data;
    g_autofree Metrics *metrics = g_task_propagate_pointer(G_TASK(result), NULL);
    controls->metrics_pending = FALSE;
    if (metrics && !controls->stopped)
        controls->metrics = *metrics;
    controls_unref(controls);
}

IslandControls *island_controls_new(guint mask, guint metrics)
{
    IslandControls *controls = g_new0(IslandControls, 1);
    controls->refs = 1;
    controls->mask = mask;
    controls->context = g_main_context_ref_thread_default();
    controls->metrics_mask = metrics;
    for (int i = 0; i < METRIC_COUNT; i++)
        controls->metrics.values[i] = -1;
    for (guint i = 0; i < N_CONTROLS; i++)
        controls->state[i] = -1;
    if (metrics) {
        /* Fixture roots allow testing without opening host procfs or sysfs. */
        const char *proc_root = g_getenv("ISLAND_CONTROLS_PROC_ROOT");
        const char *sys_root = g_getenv("ISLAND_CONTROLS_SYS_ROOT");
        controls->proc_root = g_strdup(proc_root && *proc_root ? proc_root : "/proc");
        controls->sys_root = g_strdup(sys_root && *sys_root ? sys_root : "/sys");
        controls->metrics_cancel = g_cancellable_new();
    }
    return controls;
}

void island_controls_free(IslandControls *controls)
{
    if (!controls)
        return;
    controls->stopped = TRUE;
    if (controls->metrics_cancel)
        g_cancellable_cancel(controls->metrics_cancel);
    for (guint i = 0; i < N_CONTROLS; i++)
        if (controls->commands[i])
            stop_command(controls->commands[i]);
    controls_unref(controls);
}

void island_controls_toggle(IslandControls *controls, guint index)
{
    if (index >= N_CONTROLS || !(controls->mask & (1u << index)) ||
        controls->state[index] < 0)
        return;
    Command *command = controls->commands[index];
    if (!command)
        start_command(controls, index, TRUE);
    else if (!command->toggle)
        controls->toggle_pending[index] = TRUE;
}

gboolean island_controls_matches(const IslandControls *controls, guint mask, guint metrics)
{
    return controls && controls->mask == mask && controls->metrics_mask == metrics;
}

gboolean island_controls_command_pending(const IslandControls *controls)
{
    if (!controls)
        return FALSE;
    for (guint i = 0; i < N_CONTROLS; i++)
        if (controls->toggle_pending[i] ||
            (controls->commands[i] && controls->commands[i]->toggle))
            return TRUE;
    return FALSE;
}

void island_controls_read(IslandControls *controls, int state[3], double values[METRIC_COUNT])
{
    for (guint i = 0; i < N_CONTROLS; i++) {
        state[i] = controls->state[i];
        if ((controls->mask & (1u << i)) && !controls->commands[i])
            start_command(controls, i, FALSE);
    }
    memcpy(values, controls->metrics.values, sizeof controls->metrics.values);
    if (controls->metrics_cancel && !controls->metrics_pending) {
        controls->metrics_pending = TRUE;
        g_autoptr(GTask) task = g_task_new(NULL, controls->metrics_cancel, metrics_done,
                                          controls_ref(controls));
        g_task_set_task_data(task, controls, NULL);
        g_task_run_in_thread(task, sample_metrics);
    }
}
