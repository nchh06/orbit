#define _POSIX_C_SOURCE 200809L

#include "island_sensors.h"

#include <glib/gstdio.h>

typedef struct {
    char *name;
    char *brightness;
    char *maximum;
    gboolean readable;
} SensorDevice;

struct IslandSensorCache {
    char *root;
    GPtrArray *devices;
    GStatBuf directory;
    gint64 next_scan;
    const SensorDevice *source;
    int previous;
};

static void device_free(gpointer data)
{
    SensorDevice *device = data;
    g_free(device->name);
    g_free(device->brightness);
    g_free(device->maximum);
    g_free(device);
}

static void cache_free(IslandSensorCache *cache)
{
    g_clear_pointer(&cache->devices, g_ptr_array_unref);
    g_free(cache->root);
    g_free(cache);
}

static gboolean same_directory(const GStatBuf *a, const GStatBuf *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

static gint compare_devices(gconstpointer a, gconstpointer b)
{
    const SensorDevice *const *left = a;
    const SensorDevice *const *right = b;
    return g_strcmp0((*left)->brightness, (*right)->brightness);
}

static gboolean same_devices(const GPtrArray *a, const GPtrArray *b)
{
    if (!a || a->len != b->len)
        return FALSE;

    for (guint i = 0; i < a->len; i++) {
        const SensorDevice *left = g_ptr_array_index(a, i);
        const SensorDevice *right = g_ptr_array_index(b, i);
        if (!g_str_equal(left->brightness, right->brightness))
            return FALSE;
    }
    return TRUE;
}

static void reset_devices(IslandSensorCache *cache)
{
    cache->previous = -1;
    cache->source = NULL;
    g_clear_pointer(&cache->devices, g_ptr_array_unref);
}

static IslandSensorCache *refresh_cache(IslandSensorCache **slot, const char *root,
                                        const char *suffix, gboolean backlight)
{
    if (!*slot || !g_str_equal((*slot)->root, root)) {
        g_clear_pointer(slot, cache_free);
        *slot = g_new0(IslandSensorCache, 1);
        (*slot)->root = g_strdup(root);
        (*slot)->previous = -1;
    }

    IslandSensorCache *cache = *slot;
    GStatBuf directory;
    if (g_stat(root, &directory) != 0 || !S_ISDIR(directory.st_mode)) {
        reset_devices(cache);
        cache->next_scan = 0;
        return cache;
    }

    /* Discover hotplug promptly when sysfs updates directory metadata, and
     * rescan occasionally even on filesystems that don't update timestamps. */
    gint64 now = g_get_monotonic_time();
    if (now < cache->next_scan && same_directory(&cache->directory, &directory))
        return cache;

    gboolean replaced = cache->next_scan &&
                        (cache->directory.st_dev != directory.st_dev ||
                         cache->directory.st_ino != directory.st_ino);
    cache->directory = directory;
    cache->next_scan = now + 2 * G_TIME_SPAN_SECOND;

    g_autoptr(GDir) dir = g_dir_open(root, 0, NULL);
    if (!dir) {
        reset_devices(cache);
        return cache;
    }

    g_autoptr(GPtrArray) devices = g_ptr_array_new_with_free_func(device_free);
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        if ((suffix && !g_str_has_suffix(name, suffix)) ||
            (!backlight && !g_str_has_prefix(name, "input")))
            continue;

        SensorDevice *device = g_new0(SensorDevice, 1);
        device->name = g_strdup(name);
        device->brightness = g_build_filename(root, name, "brightness", NULL);
        if (backlight)
            device->maximum = g_build_filename(root, name, "max_brightness", NULL);
        g_ptr_array_add(devices, device);
    }
    g_ptr_array_sort(devices, compare_devices);

    if (replaced || !same_devices(cache->devices, devices)) {
        reset_devices(cache);
        cache->devices = g_steal_pointer(&devices);
    }
    return cache;
}

static gboolean read_number(const char *path, guint64 *value)
{
    g_autofree char *contents = NULL;
    return g_file_get_contents(path, &contents, NULL, NULL) &&
           g_ascii_string_to_unsigned(g_strstrip(contents), 10, 0, G_MAXUINT, value, NULL);
}

static int changed_value(IslandSensorCache *cache, int value)
{
    int previous = cache->previous;
    cache->previous = value;
    return previous < 0 || previous == value ? -1 : value;
}

static int read_backlight(IslandSensorCache **slot, const char *root, const char *suffix)
{
    IslandSensorCache *cache = refresh_cache(slot, root, suffix, TRUE);
    if (cache->devices) {
        /* Use the first readable backlight in lexical order. A different
         * backlight establishes a fresh baseline, not a brightness change. */
        for (guint i = 0; i < cache->devices->len; i++) {
            const SensorDevice *device = g_ptr_array_index(cache->devices, i);
            guint64 value, maximum;
            if (!read_number(device->brightness, &value) ||
                !read_number(device->maximum, &maximum) || maximum == 0)
                continue;

            if (cache->source != device) {
                cache->previous = -1;
                cache->source = device;
            }
            return changed_value(cache, (int)((MIN(value, maximum) * 100 + maximum / 2) / maximum));
        }
    }
    cache->source = NULL;
    return changed_value(cache, -1);
}

int island_sensors_brightness(IslandSensors *s, const char *root)
{
    return read_backlight(&s->backlight, root ? root : "/sys/class/backlight", NULL);
}

int island_sensors_keyboard(IslandSensors *s, const char *root)
{
    return read_backlight(&s->keyboard, root ? root : "/sys/class/leds", "::kbd_backlight");
}

const char *island_sensors_backlight(const IslandSensors *s, int *percent)
{
    const IslandSensorCache *cache = s->backlight;
    if (!cache || !cache->source || cache->previous < 0)
        return NULL;
    *percent = cache->previous;
    return cache->source->name;
}

static int read_lock(IslandSensorCache **slot, const char *root, const char *suffix)
{
    IslandSensorCache *cache = refresh_cache(slot, root ? root : "/sys/class/leds", suffix, FALSE);
    int active = -1;
    if (cache->devices) {
        for (guint i = 0; i < cache->devices->len; i++) {
            SensorDevice *device = g_ptr_array_index(cache->devices, i);
            guint64 value;
            gboolean readable = read_number(device->brightness, &value);
            if (device->readable != readable) {
                device->readable = readable;
                cache->previous = -1;
            }
            if (readable)
                active = value > 0 || active == 1;
        }
    }
    return changed_value(cache, active);
}

int island_sensors_caps(IslandSensors *s, const char *root)
{
    return read_lock(&s->leds, root, "::capslock");
}

int island_sensors_num(IslandSensors *s, const char *root)
{
    return read_lock(&s->num, root, "::numlock");
}

int island_sensors_scroll(IslandSensors *s, const char *root)
{
    return read_lock(&s->scroll, root, "::scrolllock");
}

gboolean island_sensors_low(IslandSensors *s, int percent, gboolean online, int threshold)
{
    if (threshold <= 0 || threshold > 100) {
        s->have_battery = FALSE;
        return FALSE;
    }
    if (percent < 0 || percent > 100)
        return FALSE;

    gboolean notify = s->have_battery && !online && percent <= threshold &&
                      (s->previous_online || s->previous_percent > threshold);
    s->have_battery = TRUE;
    s->previous_percent = percent;
    s->previous_online = online;
    return notify;
}

void island_sensors_keep(IslandSensors *s, gboolean backlight, gboolean caps,
                         gboolean extra_locks, gboolean keyboard)
{
    if (!backlight)
        g_clear_pointer(&s->backlight, cache_free);
    if (!caps)
        g_clear_pointer(&s->leds, cache_free);
    if (!extra_locks) {
        g_clear_pointer(&s->num, cache_free);
        g_clear_pointer(&s->scroll, cache_free);
    }
    if (!keyboard)
        g_clear_pointer(&s->keyboard, cache_free);
}

void island_sensors_clear(IslandSensors *s)
{
    island_sensors_keep(s, FALSE, FALSE, FALSE, FALSE);
    *s = (IslandSensors){0};
}
