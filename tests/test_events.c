#include "island_events.h"

#define MS(n) ((gint64)(n) * 1000)

static const gint64 start = MS(10000);

static IslandEvent pop(IslandEvents *q, gint64 now, IslandEventKind kind)
{
    IslandEvent e;
    g_assert_true(island_events_pop(q, &e, now));
    g_assert_cmpint(e.kind, ==, kind);
    return e;
}

static void policy(void)
{
    static const struct {
        IslandEventKind kind;
        int priority, delay_ms, ttl_ms;
        gboolean replaces;
    } cases[] = {
        { EVENT_GENERAL,          0,    0, 2000, FALSE },
        { EVENT_TIMER,            2,    0,    0, FALSE },
        { EVENT_LOW_BATTERY,      2,    0,    0, TRUE },
        { EVENT_POWER,            0,  500, 2000, TRUE },
        { EVENT_PROFILE,          0,    0, 2000, TRUE },
        { EVENT_CAMERA,           3,    0,    0, TRUE },
        { EVENT_MIC_USE,          3,    0,    0, TRUE },
        { EVENT_SHARING,          3,    0,    0, TRUE },
        { EVENT_DND,              0,    0, 2000, TRUE },
        { EVENT_NIGHTLIGHT,       0,    0, 2000, TRUE },
        { EVENT_WIFI,             0, 1000, 3000, TRUE },
        { EVENT_BLUETOOTH,        0,  700, 3000, TRUE },
        { EVENT_HEADSET,          0,  400, 3000, TRUE },
        { EVENT_WIFI_POWER,       0,    0, 2000, TRUE },
        { EVENT_BT_POWER,         0,    0, 2000, TRUE },
        { EVENT_INPUT_METHOD,     1,    0, 1000, TRUE },
        { EVENT_LAYOUT,           1,    0, 1000, TRUE },
        { EVENT_CAPS,             0,    0, 1000, TRUE },
        { EVENT_NUM,              0,    0, 1000, TRUE },
        { EVENT_SCROLL,           0,    0, 1000, TRUE },
        { EVENT_BRIGHTNESS,       0,    0,  500, TRUE },
        { EVENT_KEY_LIGHT,        0,    0,  500, TRUE },
        { EVENT_PLAYBACK,         0,  400, 1500, TRUE },
        { EVENT_VOLUME,           0,    0,  500, TRUE },
        { EVENT_BG_VOLUME,        0,    0,  500, TRUE },
        { EVENT_SPEAKER,          0,    0,  500, TRUE },
        { EVENT_MIC_LEVEL,        0,    0,  500, TRUE },
        { EVENT_OUTPUT_ROUTE,     0,  300, 3000, TRUE },
        { EVENT_INPUT_ROUTE,      0,  300, 3000, TRUE },
        { EVENT_CRITICAL_BATTERY, 4,    0,    0, TRUE },
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        IslandEvents q = {0};
        IslandEvent event = { .kind = cases[i].kind };
        const gint64 ready = start + MS(cases[i].delay_ms);
        const gint64 expires = cases[i].ttl_ms ? start + MS(cases[i].ttl_ms) : 0;

        g_assert_cmpint(island_event_priority(event.kind), ==, cases[i].priority);
        g_assert_cmpint(island_event_delay(event.kind), ==, MS(cases[i].delay_ms));
        g_assert_cmpint(island_event_replaces(event.kind), ==, cases[i].replaces);

        island_events_push(&q, &event, start);
        if (cases[i].delay_ms)
            g_assert_false(island_events_pop(&q, &event, ready - 1));
        event = pop(&q, ready, cases[i].kind);
        g_assert_cmpint(event.created, ==, start);
        g_assert_cmpint(event.ready, ==, ready);
        g_assert_cmpint(event.expires, ==, expires);
        island_events_push(&q, &event, ready);
        if (expires) {
            pop(&q, expires - 1, cases[i].kind);
            island_events_push(&q, &event, expires - 1);
            g_assert_false(island_events_pop(&q, &event, expires));
            g_assert_cmpuint(q.count, ==, 0);
        } else {
            pop(&q, start + MS(86400000), cases[i].kind);
        }
    }
}

static void deadlines(void)
{
    IslandEvents q = {0};
    IslandEvent e = { .kind = EVENT_PLAYBACK, .label = "playing", .created = start };
    island_events_push(&q, &e, start + MS(100));
    e.created = 0;
    island_events_push(&q, &e, start + MS(300));
    e = pop(&q, start + MS(400), EVENT_PLAYBACK);
    g_assert_cmpint(e.created, ==, start);
    g_assert_cmpint(e.ready, ==, start + MS(400));
    g_assert_cmpint(e.expires, ==, start + MS(1500));

    island_events_push(&q, &e, start + MS(500));
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_PLAYBACK, .label = "paused" },
                       start + MS(600));
    g_assert_false(island_events_pop(&q, &e, start + MS(999)));
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_PLAYBACK, .label = "paused",
                                         .immediate = TRUE }, start + MS(999));
    e = pop(&q, start + MS(999), EVENT_PLAYBACK);
    g_assert_cmpstr(e.label, ==, "paused");
    g_assert_cmpint(e.created, ==, start + MS(600));
    g_assert_cmpint(e.expires, ==, start + MS(2100));

    island_events_push(&q, &(IslandEvent){ .kind = EVENT_WIFI, .immediate = TRUE },
                       start + MS(2100));
    e = pop(&q, start + MS(2100), EVENT_WIFI);
    g_assert_cmpint(e.ready, ==, e.created);
    g_assert_cmpint(e.expires, ==, start + MS(5100));
    island_events_push(&q, &e, e.expires);
    g_assert_cmpuint(q.count, ==, 0);
}

static void mixed_burst(void)
{
    IslandEvents q = {0};
    const guint64 source = G_GUINT64_CONSTANT(1) << 32;
    for (int i = 0; i < 128; i++) {
        const gint64 now = start + MS(i);
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_WIFI }, now);
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_OUTPUT_ROUTE }, now);
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_BRIGHTNESS,
                                             .brightness = i }, now);
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_LAYOUT,
                                             .label = "us" }, now);
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_LAYOUT,
                                             .source = source, .label = "vi" }, now);
    }
    for (int i = 0; i < 3; i++)
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_TIMER, .timer = i }, start + MS(128));
    for (int i = 0; i < 2; i++)
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_GENERAL, .label = "same" },
                           start + MS(128));
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_CAMERA }, start + MS(128));
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_LOW_BATTERY }, start + MS(128));
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_CRITICAL_BATTERY }, start + MS(128));
    g_assert_cmpuint(q.count, ==, 13);

    const gint64 now = start + MS(200);
    pop(&q, now, EVENT_CRITICAL_BATTERY);
    pop(&q, now, EVENT_CAMERA);
    for (int i = 0; i < 3; i++) {
        IslandEvent e = pop(&q, now, EVENT_TIMER);
        g_assert_cmpint(e.timer, ==, i);
    }
    pop(&q, now, EVENT_LOW_BATTERY);
    const IslandEvent *pending = island_events_find(&q, EVENT_LAYOUT, source);
    g_assert_nonnull(pending);
    g_assert_cmpstr(pending->label, ==, "vi");
    island_events_cancel(&q, EVENT_LAYOUT, source);
    g_assert_null(island_events_find(&q, EVENT_LAYOUT, source));
    IslandEvent e = pop(&q, now, EVENT_LAYOUT);
    g_assert_cmpstr(e.label, ==, "us");
    e = pop(&q, now, EVENT_BRIGHTNESS);
    g_assert_cmpint(e.brightness, ==, 127);
    pop(&q, now, EVENT_GENERAL);
    pop(&q, now, EVENT_GENERAL);
    g_assert_false(island_events_pop(&q, &e, now));
    pop(&q, start + MS(300), EVENT_OUTPUT_ROUTE);
    pop(&q, start + MS(1000), EVENT_WIFI);
    g_assert_cmpuint(q.count, ==, 0);
}

static void overflow(void)
{
    IslandEvents q = {0};
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_BRIGHTNESS, .brightness = 12 }, start);
    for (int i = 0; i < 31; i++)
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_TIMER, .timer = i }, start);
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_BRIGHTNESS, .brightness = 70 }, start);
    g_assert_cmpint(q.items[31].brightness, ==, 70);
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_TIMER, .timer = 31 }, start);
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_LOW_BATTERY }, start);
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_WIFI }, start);
    g_assert_cmpuint(q.count, ==, 32);
    for (int i = 0; i < 32; i++) {
        IslandEvent e = pop(&q, start + MS(60000), EVENT_TIMER);
        g_assert_cmpint(e.timer, ==, i);
    }

    for (int i = 0; i < 32; i++)
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_LAYOUT, .source = i }, start);
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_PROFILE }, start + MS(1000));
    g_assert_cmpuint(q.count, ==, 1);
    pop(&q, start + MS(1000), EVENT_PROFILE);

    for (int i = 0; i < 33; i++)
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_GENERAL, .source = i }, start);
    g_assert_cmpuint(q.count, ==, 32);
    for (int i = 1; i <= 32; i++) {
        IslandEvent e = pop(&q, start, EVENT_GENERAL);
        g_assert_cmpuint(e.source, ==, i);
    }
}

static void cancel_matching(void)
{
    IslandEvents q = {0};
    for (int i = 0; i < 3; i++)
        island_events_push(&q, &(IslandEvent){ .kind = EVENT_TIMER, .timer = 1 }, start);
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_TIMER, .timer = 1, .source = 1 }, start);
    island_events_push(&q, &(IslandEvent){ .kind = EVENT_GENERAL }, start);
    island_events_cancel(&q, EVENT_TIMER, 0);
    IslandEvent e = pop(&q, start, EVENT_TIMER);
    g_assert_cmpuint(e.source, ==, 1);
    pop(&q, start, EVENT_GENERAL);
    g_assert_false(island_events_pop(&q, &e, start));
}

/* Repeatable pressure, including long simulated suspend gaps. Check global
 * invariants after each operation rather than only checking the final drain. */
static void sustained_pressure(void)
{
    IslandEvents q = {0};
    g_autoptr(GRand) rng = g_rand_new_with_seed(212121);
    gint64 now = start;
    guint full = 0, delivered = 0;
    for (guint i = 1; i <= 1000000; i++) {
        now += g_rand_int_range(rng, 0, 5000);
        if (i % 10000 == 0)
            now += G_TIME_SPAN_HOUR;
        IslandEvent e = {.kind = g_rand_int_range(rng, 0, EVENT_CRITICAL_BATTERY + 1),
                         .source = g_rand_int_range(rng, 0, 12),
                         .brightness = g_rand_int_range(rng, 0, 101)};
        int op = g_rand_int_range(rng, 0, 10);
        if (op < 6) {
            island_events_push(&q, &e, now);
        } else if (op < 8) {
            island_events_cancel(&q, e.kind, e.source);
            g_assert_null(island_events_find(&q, e.kind, e.source));
        } else {
            int highest = -1;
            for (guint j = 0; j < q.count; j++) {
                const IslandEvent *item = &q.items[j];
                if (item->ready <= now && (!item->expires || item->expires > now))
                    highest = MAX(highest, island_event_priority(item->kind));
            }
            gboolean popped = island_events_pop(&q, &e, now);
            g_assert_cmpint(popped, ==, highest >= 0);
            if (popped) {
                delivered++;
                g_assert_cmpint(island_event_priority(e.kind), ==, highest);
                g_assert_true(e.ready <= now && (!e.expires || e.expires > now));
            }
        }
        g_assert_cmpuint(q.count, <=, G_N_ELEMENTS(q.items));
        full += q.count == G_N_ELEMENTS(q.items);
        guint seen[EVENT_CRITICAL_BATTERY + 1] = {0};
        int previous = G_MAXINT;
        for (guint j = 0; j < q.count; j++) {
            const IslandEvent *item = &q.items[j];
            int priority = island_event_priority(item->kind);
            g_assert_cmpint(priority, <=, previous);
            previous = priority;
            if (island_event_replaces(item->kind)) {
                g_assert_cmpuint(item->source, <, 12);
                guint bit = 1u << item->source;
                g_assert_cmpuint(seen[item->kind] & bit, ==, 0);
                seen[item->kind] |= bit;
            }
        }
    }
    g_assert_cmpuint(full, >, 0);
    g_assert_cmpuint(delivered, >, 0);
    g_test_message("%u full queue samples, %u deliveries", full, delivered);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/events/policy", policy);
    g_test_add_func("/events/deadlines", deadlines);
    g_test_add_func("/events/mixed-burst", mixed_burst);
    g_test_add_func("/events/overflow", overflow);
    g_test_add_func("/events/cancel-matching", cancel_matching);
    g_test_add_func("/events/sustained-pressure", sustained_pressure);
    return g_test_run();
}
