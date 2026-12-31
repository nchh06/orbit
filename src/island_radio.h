#ifndef ISLAND_RADIO_H
#define ISLAND_RADIO_H

#include <glib.h>

typedef struct IslandRadio IslandRadio;

typedef enum {
    ISLAND_RADIO_WIFI,
    ISLAND_RADIO_BLUETOOTH,
    ISLAND_RADIO_HEADSET,
    ISLAND_RADIO_WIFI_POWER,
    ISLAND_RADIO_BLUETOOTH_POWER,
} IslandRadioEvent;

/* Create and free on the same main context. The label is borrowed for the callback.
 * Source is an opaque key for the lifetime of a tracked BlueZ device, or 0 for
 * Wi-Fi and adapter events. A NULL headset label invalidates notices for its source. */
IslandRadio *island_radio_new(gboolean wifi, gboolean bluetooth, gboolean headset,
                             void (*notify)(IslandRadioEvent kind, const char *label,
                                            guint64 source, gpointer data),
                             gpointer data);
/* Keep shared subscriptions and unaffected baselines. New consumers start
 * silently. The caller invalidates any queued notices for disabled kinds. */
void island_radio_configure(IslandRadio *radio, gboolean wifi, gboolean bluetooth,
                            gboolean headset);
void island_radio_free(IslandRadio *radio);

#endif
