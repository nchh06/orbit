#ifndef ISLAND_TIMER_H
#define ISLAND_TIMER_H

#include <glib.h>

typedef struct {
    gboolean active;
    gboolean running;
    gboolean done;
    gboolean on_break;
    int seconds;
    double progress;
} IslandTimerSnapshot;

/* State is exposed only to allow stack allocation; use the functions below. */
typedef struct IslandTimer {
    struct IslandTimerModeState {
        gint64 started_us;
        guint64 elapsed_us;
        gboolean active;
        gboolean running;
        gboolean done;
        gboolean on_break;
    } modes[3];
    int countdown_minutes;
    int focus_minutes;
    int break_minutes;
    int configured_countdown, configured_focus, configured_break;
    int next_countdown, next_focus, next_break;
    gboolean notice_pending;
} IslandTimer;

void island_timer_init(IslandTimer *t, int countdown_minutes,
                       int focus_minutes, int break_minutes);
void island_timer_set_defaults(IslandTimer *t, int countdown, int focus, int rest);
gboolean island_timer_in_use(const IslandTimer *t);
void island_timer_action(IslandTimer *t, int mode, int action, gint64 now_us);

/* Coalesces completions observed in one update into a single notice. */
gboolean island_timer_update(IslandTimer *t, gint64 now_us);
IslandTimerSnapshot island_timer_snapshot(const IslandTimer *t, int mode,
                                          gint64 now_us);

#endif
