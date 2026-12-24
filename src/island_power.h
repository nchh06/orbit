#ifndef ISLAND_POWER_H
#define ISLAND_POWER_H

#include <glib.h>

typedef struct {
    gboolean online;
    int percent;
    gboolean have_online;
} IslandPower;

/* Zero-initialize before the first poll. A NULL root uses
 * /sys/class/power_supply. The first confirmed reading sets the baseline;
 * unavailable readings leave online unchanged. Every poll refreshes percent
 * (-1 if unavailable). Returns TRUE only when the confirmed AC state changes. */
gboolean island_power_poll(IslandPower *power, const char *root);

#endif
