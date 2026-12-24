#define _GNU_SOURCE
#include "island_events.h"

#include <string.h>
#include <time.h>

gint64 island_events_now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) == 0)
        return (gint64)ts.tv_sec * G_USEC_PER_SEC + ts.tv_nsec / 1000;
    return g_get_monotonic_time();
}

int island_event_priority(IslandEventKind kind)
{
    switch (kind) {
    case EVENT_CRITICAL_BATTERY:
        return 4;
    case EVENT_CAMERA: case EVENT_MIC_USE: case EVENT_SHARING:
        return 3;
    case EVENT_TIMER: case EVENT_LOW_BATTERY:
        return 2;
    case EVENT_LAYOUT: case EVENT_INPUT_METHOD:
        return 1;
    default:
        return 0;
    }
}

gint64 island_event_delay(IslandEventKind kind)
{
    switch (kind) {
    case EVENT_PLAYBACK: case EVENT_HEADSET:
        return 400000;
    case EVENT_WIFI:
        return 1000000;
    case EVENT_BLUETOOTH:
        return 700000;
    case EVENT_POWER:
        return 500000;
    case EVENT_OUTPUT_ROUTE: case EVENT_INPUT_ROUTE:
        return 300000;
    default:
        return 0;
    }
}

static gint64 event_ttl(IslandEventKind kind)
{
    switch (kind) {
    case EVENT_BRIGHTNESS: case EVENT_KEY_LIGHT: case EVENT_VOLUME:
    case EVENT_BG_VOLUME: case EVENT_SPEAKER: case EVENT_MIC_LEVEL:
        return 500000;
    case EVENT_LAYOUT: case EVENT_INPUT_METHOD:
    case EVENT_CAPS: case EVENT_NUM: case EVENT_SCROLL:
        return 1000000;
    case EVENT_PLAYBACK:
        return 1500000;
    case EVENT_WIFI: case EVENT_BLUETOOTH: case EVENT_HEADSET:
    case EVENT_OUTPUT_ROUTE: case EVENT_INPUT_ROUTE:
        return 3000000;
    case EVENT_TIMER: case EVENT_LOW_BATTERY: case EVENT_CRITICAL_BATTERY:
    case EVENT_CAMERA: case EVENT_MIC_USE: case EVENT_SHARING:
        return 0;
    default:
        return 2000000;
    }
}

gboolean island_event_replaces(IslandEventKind kind)
{
    return kind != EVENT_TIMER && kind != EVENT_GENERAL;
}

static void remove_at(IslandEvents *events, guint index)
{
    events->count--;
    memmove(events->items + index, events->items + index + 1,
            (events->count - index) * sizeof *events->items);
}

static gboolean expired(const IslandEvent *event, gint64 now)
{
    return event->expires != 0 && event->expires <= now;
}

static void prune_expired(IslandEvents *events, gint64 now)
{
    for (guint i = events->count; i > 0; --i)
        if (expired(&events->items[i - 1], now))
            remove_at(events, i - 1);
}

static gboolean matches(const IslandEvent *event, IslandEventKind kind, guint64 source)
{
    return event->kind == kind && event->source == source;
}

const IslandEvent *island_events_find(const IslandEvents *events, IslandEventKind kind,
                                     guint64 source)
{
    for (guint i = 0; i < events->count; ++i)
        if (matches(&events->items[i], kind, source))
            return &events->items[i];
    return NULL;
}

void island_events_cancel(IslandEvents *events, IslandEventKind kind, guint64 source)
{
    for (guint i = events->count; i > 0; --i)
        if (matches(&events->items[i - 1], kind, source))
            remove_at(events, i - 1);
}

void island_events_push(IslandEvents *events, const IslandEvent *event, gint64 now)
{
    IslandEvent next = *event;
    next.created = next.created > 0 ? next.created : now;
    next.ready = next.immediate ? next.created :
        MAX(next.ready, next.created + island_event_delay(next.kind));
    const gint64 ttl = event_ttl(next.kind);
    next.expires = ttl ? next.created + ttl : 0;
    prune_expired(events, now);
    if (expired(&next, now))
        return;

    if (island_event_replaces(next.kind)) {
        for (guint i = 0; i < events->count; ++i) {
            IslandEvent *queued = &events->items[i];
            if (!matches(queued, next.kind, next.source))
                continue;
            if (queued->timer == next.timer && queued->brightness == next.brightness &&
                g_str_equal(queued->label, next.label)) {
                /* A duplicate never postpones readiness or extends its lifetime. */
                if (next.immediate) {
                    queued->ready = MIN(queued->ready, next.ready);
                    queued->immediate = TRUE;
                }
            } else {
                *queued = next;
            }
            return;
        }
    }

    const int rank = island_event_priority(next.kind);
    if (events->count == G_N_ELEMENTS(events->items)) {
        guint victim = events->count - 1;
        const int lowest = island_event_priority(events->items[victim].kind);
        if (rank < lowest)
            return;
        while (victim && island_event_priority(events->items[victim - 1].kind) == lowest)
            victim--;
        if (next.kind != EVENT_TIMER && rank <= island_event_priority(EVENT_TIMER)) {
            while (victim < events->count && events->items[victim].kind == EVENT_TIMER)
                victim++;
            if (victim == events->count)
                return;
        }
        remove_at(events, victim);
    }
    guint at = events->count++;
    while (at) {
        const IslandEvent *previous = &events->items[at - 1];
        const int previous_rank = island_event_priority(previous->kind);
        /* A resumed timer retains its place ahead of later completions. */
        if (previous_rank > rank || (previous_rank == rank && !next.interrupted))
            break;
        events->items[at] = events->items[at - 1];
        at--;
    }
    events->items[at] = next;
}

gboolean island_events_pop(IslandEvents *events, IslandEvent *event, gint64 now)
{
    prune_expired(events, now);
    for (guint i = 0; i < events->count; ++i) {
        if (events->items[i].ready > now)
            continue;
        *event = events->items[i];
        remove_at(events, i);
        return TRUE;
    }
    return FALSE;
}
