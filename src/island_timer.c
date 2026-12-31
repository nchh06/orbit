#include "island_timer.h"

enum { COUNTDOWN, STOPWATCH, POMODORO };
enum { TOGGLE = 6, RESET, MINUS_MINUTE, PLUS_MINUTE };

#define MINUTE_US (60ULL * G_USEC_PER_SEC)

static gboolean valid_mode(int mode)
{
    return mode >= COUNTDOWN && mode <= POMODORO;
}

static guint64 stage_duration_us(const IslandTimer *t, int mode)
{
    int minutes = mode == COUNTDOWN ? t->countdown_minutes
                : t->modes[POMODORO].on_break ? t->break_minutes
                : t->focus_minutes;
    return (guint64)minutes * MINUTE_US;
}

static void advance_mode(IslandTimer *t, int mode, gint64 now_us)
{
    struct IslandTimerModeState *state = &t->modes[mode];
    if (!state->running || now_us <= state->started_us)
        return;

    state->elapsed_us += (guint64)now_us - (guint64)state->started_us;
    state->started_us = now_us;
    if (mode == STOPWATCH)
        return;

    guint64 duration = stage_duration_us(t, mode);
    if (state->elapsed_us < duration)
        return;

    t->notice_pending = TRUE;
    if (mode == COUNTDOWN) {
        state->elapsed_us = duration;
        state->running = FALSE;
        state->done = TRUE;
        return;
    }

    /* Consume the current stage, then skip entire pairs. Keep any overshoot
     * so the next deadline stays aligned with the original start time. */
    guint64 cycle = ((guint64)t->focus_minutes + t->break_minutes) * MINUTE_US;
    state->elapsed_us = (state->elapsed_us - duration) % cycle;
    state->on_break = !state->on_break;
    duration = stage_duration_us(t, mode);
    if (state->elapsed_us >= duration) {
        state->elapsed_us -= duration;
        state->on_break = !state->on_break;
    }
}

void island_timer_init(IslandTimer *t, int countdown_minutes,
                       int focus_minutes, int break_minutes)
{
    *t = (IslandTimer){0};
    island_timer_set_defaults(t, countdown_minutes, focus_minutes, break_minutes);
}

gboolean island_timer_in_use(const IslandTimer *t)
{
    for (guint i = 0; i < G_N_ELEMENTS(t->modes); ++i)
        if (t->modes[i].active && !t->modes[i].done)
            return TRUE;
    return FALSE;
}

/* A running or paused session owns its durations until reset. An unrelated
 * reload must not undo a manual +/- adjustment on the Time page either. */
static void set_default(int value, int *configured, int *minutes, int *pending, gboolean active)
{
    if (value == *configured)
        return;
    *configured = value;
    if (active)
        *pending = value;
    else
        *minutes = value;
}

void island_timer_set_defaults(IslandTimer *t, int countdown, int focus, int rest)
{
    set_default(CLAMP(countdown, 1, 180), &t->configured_countdown, &t->countdown_minutes,
                &t->next_countdown, t->modes[COUNTDOWN].active);
    set_default(CLAMP(focus, 1, 90), &t->configured_focus, &t->focus_minutes,
                &t->next_focus, t->modes[POMODORO].active);
    set_default(CLAMP(rest, 1, 30), &t->configured_break, &t->break_minutes,
                &t->next_break, t->modes[POMODORO].active);
}

static void reset_session(IslandTimer *t, int mode)
{
    t->modes[mode] = (struct IslandTimerModeState){0};
    if (mode == COUNTDOWN && t->next_countdown) {
        t->countdown_minutes = t->next_countdown;
        t->next_countdown = 0;
    } else if (mode == POMODORO) {
        if (t->next_focus)
            t->focus_minutes = t->next_focus;
        if (t->next_break)
            t->break_minutes = t->next_break;
        t->next_focus = t->next_break = 0;
    }
}

void island_timer_action(IslandTimer *t, int mode, int action, gint64 now_us)
{
    if (!valid_mode(mode))
        return;

    struct IslandTimerModeState *state = &t->modes[mode];
    switch (action) {
    case TOGGLE:
        advance_mode(t, mode, now_us);
        if (state->running) {
            state->running = FALSE;
        } else {
            if (state->done)
                reset_session(t, mode);
            state->active = TRUE;
            state->running = TRUE;
            state->started_us = now_us;
        }
        break;
    case RESET:
        advance_mode(t, mode, now_us);
        reset_session(t, mode);
        break;
    case MINUS_MINUTE:
    case PLUS_MINUTE: {
        if (state->active || mode == STOPWATCH)
            return;
        int delta = action == PLUS_MINUTE ? 1 : -1;
        int *minutes = mode == COUNTDOWN ? &t->countdown_minutes : &t->focus_minutes;
        *minutes = CLAMP(*minutes + delta, 1, mode == COUNTDOWN ? 180 : 90);
        break;
    }
    }
}

gboolean island_timer_update(IslandTimer *t, gint64 now_us)
{
    for (int mode = COUNTDOWN; mode <= POMODORO; mode++)
        advance_mode(t, mode, now_us);

    gboolean completed = t->notice_pending;
    t->notice_pending = FALSE;
    return completed;
}

IslandTimerSnapshot island_timer_snapshot(const IslandTimer *t, int mode,
                                          gint64 now_us)
{
    if (!valid_mode(mode))
        return (IslandTimerSnapshot) {0};

    IslandTimer projected = *t;
    advance_mode(&projected, mode, now_us);
    const struct IslandTimerModeState *state = &projected.modes[mode];
    IslandTimerSnapshot snapshot = {
        .active = state->active,
        .running = state->running,
        .done = state->done,
        .on_break = state->on_break,
    };
    if (mode == STOPWATCH) {
        snapshot.seconds = (int)MIN(state->elapsed_us / G_USEC_PER_SEC, (guint64)G_MAXINT);
        snapshot.progress = (double)(state->elapsed_us % MINUTE_US) / MINUTE_US;
    } else {
        guint64 duration = stage_duration_us(&projected, mode);
        guint64 remaining = duration - state->elapsed_us;
        snapshot.seconds = (int)((remaining + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC);
        snapshot.progress = (double)state->elapsed_us / duration;
    }
    return snapshot;
}
