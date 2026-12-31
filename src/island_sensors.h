#ifndef ISLAND_SENSORS_H
#define ISLAND_SENSORS_H

#include <glib.h>

typedef struct IslandSensorCache IslandSensorCache;

typedef struct {
    IslandSensorCache *backlight;
    IslandSensorCache *leds;
    IslandSensorCache *num;
    IslandSensorCache *scroll;
    IslandSensorCache *keyboard;
    gboolean have_battery;
    int previous_percent;
    gboolean previous_online;
} IslandSensors;

/* Start with {0}. Skip calls for disabled features; no background work runs.
 * A NULL root selects the corresponding /sys/class directory. These readers
 * return -1 on an unavailable, initial (including after hotplug), or unchanged
 * sample. Backlights return 0–100; lock LEDs return 0 or 1. */
int island_sensors_brightness(IslandSensors *s, const char *root);
/* Last reading including the initial baseline. Device name is borrowed until
 * the next poll. NULL if no backlight can be read. */
const char *island_sensors_backlight(const IslandSensors *s, int *percent);
int island_sensors_caps(IslandSensors *s, const char *root);
int island_sensors_num(IslandSensors *s, const char *root);
int island_sensors_scroll(IslandSensors *s, const char *root);
int island_sensors_keyboard(IslandSensors *s, const char *root);

/* The threshold is inclusive; <= 0 disables and resets low-battery detection. */
gboolean island_sensors_low(IslandSensors *s, int percent, gboolean online, int threshold);

/* Release only unused caches; unrelated sensors keep their baselines. */
void island_sensors_keep(IslandSensors *s, gboolean backlight, gboolean caps,
                         gboolean extra_locks, gboolean keyboard);

/* Releases caches and resets all baselines. */
void island_sensors_clear(IslandSensors *s);

#endif
