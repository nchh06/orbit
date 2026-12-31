#ifndef ISLAND_CONTROLS_H
#define ISLAND_CONTROLS_H

#include <glib.h>

typedef struct IslandControls IslandControls;
typedef enum {
    METRIC_CPU, METRIC_RAM, METRIC_GPU, METRIC_CPU_TEMP, METRIC_GPU_TEMP, METRIC_VRAM,
    METRIC_COUNT
} IslandMetric;
#define METRIC_BIT(i) (1u << (i))
#define METRICS_ALL (METRIC_BIT(METRIC_COUNT) - 1)
#define METRICS_GPU (METRIC_BIT(METRIC_GPU) | METRIC_BIT(METRIC_GPU_TEMP) | METRIC_BIT(METRIC_VRAM))

/* Main-context API. Mask bits/indices: Wi-Fi, Bluetooth, microphone. */
IslandControls *island_controls_new(guint mask, guint metrics);
void island_controls_free(IslandControls *controls);
void island_controls_toggle(IslandControls *controls, guint index);
gboolean island_controls_matches(const IslandControls *controls, guint mask, guint metrics);
/* True only for user-requested changes, not background queries. */
gboolean island_controls_command_pending(const IslandControls *controls);

/* Copies the latest snapshot and starts a refresh if one is not pending.
 * State: -1 unavailable, 0 off, 1 on (microphone on means unmuted).
 * Percentages and temperatures in Celsius; negative means unavailable. */
void island_controls_read(IslandControls *controls, int state[3], double values[METRIC_COUNT]);

#endif
