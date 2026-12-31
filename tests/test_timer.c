#include "island_timer.h"

enum { COUNTDOWN, STOPWATCH, POMODORO };
enum { TOGGLE = 6, RESET, MINUS_MINUTE, PLUS_MINUTE };

#define SEC ((gint64)G_USEC_PER_SEC)

static void assert_snapshot(const IslandTimer *t, int mode, gint64 now,
                            gboolean active, gboolean running, gboolean done,
                            gboolean on_break, int seconds, double progress)
{
    IslandTimerSnapshot s = island_timer_snapshot(t, mode, now);
    g_assert_cmpint(s.active, ==, active);
    g_assert_cmpint(s.running, ==, running);
    g_assert_cmpint(s.done, ==, done);
    g_assert_cmpint(s.on_break, ==, on_break);
    g_assert_cmpint(s.seconds, ==, seconds);
    g_assert_cmpfloat_with_epsilon(s.progress, progress, 1e-8);
}

static void test_countdown(void)
{
    IslandTimer t;
    island_timer_init(&t, 1, 25, 5);
    assert_snapshot(&t, COUNTDOWN, SEC, FALSE, FALSE, FALSE, FALSE, 60, 0);
    island_timer_action(&t, COUNTDOWN, TOGGLE, SEC);
    assert_snapshot(&t, COUNTDOWN, 2 * SEC - 1, TRUE, TRUE, FALSE, FALSE,
                    60, (1 - 1.0 / SEC) / 60);
    island_timer_action(&t, COUNTDOWN, TOGGLE, 11 * SEC + SEC / 2);
    island_timer_action(&t, COUNTDOWN, PLUS_MINUTE, 20 * SEC);
    g_assert_false(island_timer_update(&t, 100 * SEC));
    assert_snapshot(&t, COUNTDOWN, 100 * SEC, TRUE, FALSE, FALSE, FALSE,
                    50, 10.5 / 60);

    island_timer_action(&t, COUNTDOWN, TOGGLE, 100 * SEC);
    gint64 deadline = 149 * SEC + SEC / 2;
    g_assert_false(island_timer_update(&t, deadline - 1));
    assert_snapshot(&t, COUNTDOWN, deadline - 1, TRUE, TRUE, FALSE, FALSE,
                    1, 1 - 1.0 / (60 * SEC));
    assert_snapshot(&t, COUNTDOWN, deadline, TRUE, FALSE, TRUE, FALSE, 0, 1);
    g_assert_true(island_timer_update(&t, deadline));
    g_assert_false(island_timer_update(&t, deadline));
    island_timer_action(&t, COUNTDOWN, PLUS_MINUTE, deadline);
    island_timer_action(&t, COUNTDOWN, TOGGLE, deadline);
    assert_snapshot(&t, COUNTDOWN, deadline, TRUE, TRUE, FALSE, FALSE, 60, 0);
    island_timer_action(&t, COUNTDOWN, RESET, deadline + SEC);
    assert_snapshot(&t, COUNTDOWN, deadline + SEC, FALSE, FALSE, FALSE, FALSE, 60, 0);
    g_assert_false(island_timer_update(&t, deadline + 61 * SEC));
}

static void test_stopwatch_independent(void)
{
    IslandTimer t;
    island_timer_init(&t, 1, 2, 1);
    island_timer_action(&t, STOPWATCH, PLUS_MINUTE, 0);
    assert_snapshot(&t, STOPWATCH, 0, FALSE, FALSE, FALSE, FALSE, 0, 0);
    island_timer_action(&t, COUNTDOWN, TOGGLE, 0);
    island_timer_action(&t, STOPWATCH, TOGGLE, 0);
    island_timer_action(&t, POMODORO, TOGGLE, 0);
    assert_snapshot(&t, STOPWATCH, SEC - 1, TRUE, TRUE, FALSE, FALSE, 0,
                    (1 - 1.0 / SEC) / 60);
    assert_snapshot(&t, STOPWATCH, 59 * SEC + SEC / 2, TRUE, TRUE, FALSE, FALSE,
                    59, 59.5 / 60);
    g_assert_true(island_timer_update(&t, 60 * SEC));
    assert_snapshot(&t, STOPWATCH, 60 * SEC, TRUE, TRUE, FALSE, FALSE, 60, 0);
    assert_snapshot(&t, COUNTDOWN, 60 * SEC, TRUE, FALSE, TRUE, FALSE, 0, 1);
    assert_snapshot(&t, POMODORO, 60 * SEC, TRUE, TRUE, FALSE, FALSE, 60, 0.5);
    island_timer_action(&t, STOPWATCH, TOGGLE, 60 * SEC + SEC / 2);
    assert_snapshot(&t, STOPWATCH, 100 * SEC, TRUE, FALSE, FALSE, FALSE, 60, 0.5 / 60);
    island_timer_action(&t, STOPWATCH, TOGGLE, 100 * SEC);
    assert_snapshot(&t, STOPWATCH, 100 * SEC + SEC / 2, TRUE, TRUE, FALSE, FALSE,
                    61, 1.0 / 60);
    island_timer_action(&t, STOPWATCH, RESET, 101 * SEC);
    assert_snapshot(&t, STOPWATCH, 101 * SEC, FALSE, FALSE, FALSE, FALSE, 0, 0);
    assert_snapshot(&t, POMODORO, 101 * SEC, TRUE, TRUE, FALSE, FALSE, 19, 101.0 / 120);
}

static void test_pomodoro(void)
{
    IslandTimer t;
    island_timer_init(&t, 1, 2, 1);
    island_timer_action(&t, POMODORO, TOGGLE, 0);
    assert_snapshot(&t, POMODORO, 120 * SEC - 1, TRUE, TRUE, FALSE, FALSE,
                    1, 1 - 1.0 / (120 * SEC));
    g_assert_true(island_timer_update(&t, 120 * SEC));
    assert_snapshot(&t, POMODORO, 120 * SEC, TRUE, TRUE, FALSE, TRUE, 60, 0);
    g_assert_false(island_timer_update(&t, 120 * SEC));

    gint64 cycle_start = 180 * SEC * 1000000000;
    gint64 late = cycle_start + 120 * SEC + SEC / 2;
    g_assert_true(island_timer_update(&t, late));
    assert_snapshot(&t, POMODORO, late, TRUE, TRUE, FALSE, TRUE, 60, 0.5 / 60);
    g_assert_false(island_timer_update(&t, late));

    gint64 next_focus = cycle_start + 180 * SEC;
    g_assert_false(island_timer_update(&t, next_focus - 1));
    // Pause after the deadline but before the caller has polled for notices.
    island_timer_action(&t, POMODORO, TOGGLE, next_focus + SEC / 2);
    g_assert_true(island_timer_update(&t, next_focus + SEC));
    g_assert_false(island_timer_update(&t, next_focus + SEC));
    assert_snapshot(&t, POMODORO, next_focus + SEC, TRUE, FALSE, FALSE, FALSE,
                    120, 0.5 / 120);
    island_timer_action(&t, POMODORO, TOGGLE, next_focus + 20 * SEC);
    assert_snapshot(&t, POMODORO, next_focus + 21 * SEC, TRUE, TRUE, FALSE, FALSE,
                    119, 1.5 / 120);
    island_timer_action(&t, POMODORO, RESET, next_focus + 22 * SEC);
    assert_snapshot(&t, POMODORO, next_focus + 22 * SEC, FALSE, FALSE, FALSE, FALSE,
                    120, 0);
}

static void test_idle_duration_bounds(void)
{
    IslandTimer t;
    island_timer_init(&t, 0, 100, 31);
    island_timer_action(&t, COUNTDOWN, MINUS_MINUTE, 0);
    island_timer_action(&t, POMODORO, PLUS_MINUTE, 0);
    assert_snapshot(&t, COUNTDOWN, 0, FALSE, FALSE, FALSE, FALSE, 60, 0);
    assert_snapshot(&t, POMODORO, 0, FALSE, FALSE, FALSE, FALSE, 90 * 60, 0);
    island_timer_action(&t, COUNTDOWN, PLUS_MINUTE, 0);
    island_timer_action(&t, POMODORO, MINUS_MINUTE, 0);
    assert_snapshot(&t, COUNTDOWN, 0, FALSE, FALSE, FALSE, FALSE, 120, 0);
    assert_snapshot(&t, POMODORO, 0, FALSE, FALSE, FALSE, FALSE, 89 * 60, 0);
    island_timer_action(&t, POMODORO, TOGGLE, 0);
    assert_snapshot(&t, POMODORO, 89 * 60 * SEC, TRUE, TRUE, FALSE, TRUE,
                    30 * 60, 0);

    island_timer_init(&t, 181, 0, 0);
    island_timer_action(&t, COUNTDOWN, PLUS_MINUTE, 0);
    island_timer_action(&t, POMODORO, MINUS_MINUTE, 0);
    assert_snapshot(&t, COUNTDOWN, 0, FALSE, FALSE, FALSE, FALSE, 180 * 60, 0);
    assert_snapshot(&t, POMODORO, 0, FALSE, FALSE, FALSE, FALSE, 60, 0);
    island_timer_action(&t, POMODORO, TOGGLE, 0);
    assert_snapshot(&t, POMODORO, 60 * SEC, TRUE, TRUE, FALSE, TRUE, 60, 0);
}

static void test_live_defaults(void)
{
    IslandTimer t;
    island_timer_init(&t, 1, 2, 1);
    island_timer_action(&t, COUNTDOWN, PLUS_MINUTE, 0);
    island_timer_set_defaults(&t, 1, 2, 1);
    assert_snapshot(&t, COUNTDOWN, 0, FALSE, FALSE, FALSE, FALSE, 120, 0);
    island_timer_action(&t, COUNTDOWN, TOGGLE, 0);
    island_timer_action(&t, POMODORO, TOGGLE, 0);
    island_timer_action(&t, COUNTDOWN, TOGGLE, 30 * SEC);
    island_timer_set_defaults(&t, 8, 3, 4);
    island_timer_set_defaults(&t, 6, 3, 4);
    assert_snapshot(&t, COUNTDOWN, 120 * SEC, TRUE, FALSE, FALSE, FALSE, 90, .25);
    assert_snapshot(&t, POMODORO, 120 * SEC, TRUE, TRUE, FALSE, TRUE, 60, 0);
    island_timer_action(&t, POMODORO, RESET, 121 * SEC);
    assert_snapshot(&t, POMODORO, 121 * SEC, FALSE, FALSE, FALSE, FALSE, 180, 0);
    g_assert_true(island_timer_in_use(&t));
    island_timer_action(&t, COUNTDOWN, TOGGLE, 130 * SEC);
    g_assert_true(island_timer_update(&t, 220 * SEC));
    g_assert_false(island_timer_in_use(&t));
    island_timer_action(&t, COUNTDOWN, TOGGLE, 221 * SEC);
    assert_snapshot(&t, COUNTDOWN, 221 * SEC, TRUE, TRUE, FALSE, FALSE, 360, 0);
    island_timer_action(&t, POMODORO, TOGGLE, 221 * SEC);
    assert_snapshot(&t, POMODORO, 401 * SEC, TRUE, TRUE, FALSE, TRUE, 240, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/timer/countdown", test_countdown);
    g_test_add_func("/timer/stopwatch-independent", test_stopwatch_independent);
    g_test_add_func("/timer/pomodoro", test_pomodoro);
    g_test_add_func("/timer/idle-duration-bounds", test_idle_duration_bounds);
    g_test_add_func("/timer/live-defaults", test_live_defaults);
    return g_test_run();
}
