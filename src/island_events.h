#pragma once

#include <glib.h>

typedef enum {
    EVENT_GENERAL, EVENT_TIMER, EVENT_LOW_BATTERY, EVENT_POWER, EVENT_PROFILE,
    EVENT_CAMERA, EVENT_MIC_USE, EVENT_SHARING, EVENT_DND, EVENT_NIGHTLIGHT,
    EVENT_WIFI, EVENT_BLUETOOTH, EVENT_HEADSET, EVENT_WIFI_POWER, EVENT_BT_POWER,
    EVENT_INPUT_METHOD, EVENT_LAYOUT, EVENT_CAPS, EVENT_NUM, EVENT_SCROLL,
    EVENT_BRIGHTNESS, EVENT_KEY_LIGHT, EVENT_PLAYBACK, EVENT_VOLUME, EVENT_BG_VOLUME,
    EVENT_SPEAKER, EVENT_MIC_LEVEL, EVENT_OUTPUT_ROUTE, EVENT_INPUT_ROUTE,
    EVENT_CRITICAL_BATTERY
} IslandEventKind;

typedef struct {
    IslandEventKind kind;
    char label[128];
    int timer, brightness;
    guint64 source;
    gint64 created, ready, expires; /* Monotonic microseconds; expires == 0 means indefinite. */
    gboolean immediate, interrupted;
} IslandEvent;

typedef struct {
    IslandEvent items[32];
    guint count;
} IslandEvents;

/* The caller owns presentation. Only feed state changes, not initial snapshots. */
gint64 island_events_now(void);
int island_event_priority(IslandEventKind kind);
gint64 island_event_delay(IslandEventKind kind);
gboolean island_event_replaces(IslandEventKind kind);
/* Push computes deadlines from created (or now); ready may request extra settling. */
void island_events_push(IslandEvents *events, const IslandEvent *event, gint64 now);
gboolean island_events_pop(IslandEvents *events, IslandEvent *event, gint64 now);
void island_events_cancel(IslandEvents *events, IslandEventKind kind, guint64 source);
/* Raw pending lookup; the caller may inspect ready/expires against now. */
const IslandEvent *island_events_find(const IslandEvents *events, IslandEventKind kind,
                                     guint64 source);
