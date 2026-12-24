#include "island_motion.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

typedef int (*MotionStep)(IslandMotionAxis *, double, double, double,
                          double, double, double);

static int default_bounce_step(IslandMotionAxis *axis, double target, double rate,
                               double elapsed, double tolerance, double lower, double upper)
{
    return island_motion_bounce_step(axis, target, rate, elapsed, tolerance, lower, upper, 0.79);
}

static void monotonic_from_rest(double start, double target, double hz)
{
    IslandMotionAxis axis = {start, 0};
    double previous = start;
    for (int i = 0; i < (int)hz; i++) {
        int settled = island_motion_step(&axis, target, 20, 1 / hz, 0.2, 0, 340);
        if (target > start)
            CHECK(axis.value >= previous && axis.value <= target && axis.velocity >= 0);
        else
            CHECK(axis.value <= previous && axis.value >= target && axis.velocity <= 0);
        if (settled) {
            CHECK(axis.value == target && axis.velocity == 0);
            CHECK(i + 1 < 0.65 * hz);
            return;
        }
        previous = axis.value;
    }
    CHECK(0);
}

static void step_rate_independence(MotionStep step)
{
    IslandMotionAxis one = {160, 72};
    IslandMotionAxis hz60 = one, hz144 = one, jitter = one;
    const double elapsed = 0.25;
    CHECK(!step(&one, 336, 16, elapsed, 0, 0, 340));
    for (int i = 0; i < 15; i++)
        CHECK(!step(&hz60, 336, 16, 1.0 / 60, 0, 0, 340));
    for (int i = 0; i < 36; i++)
        CHECK(!step(&hz144, 336, 16, 1.0 / 144, 0, 0, 340));
    const double steps[] = {0.008, 0.014, 0.123, 0.004, 0.101};
    for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++)
        CHECK(!step(&jitter, 336, 16, steps[i], 0, 0, 340));
    CHECK(fabs(one.value - hz60.value) < 1e-10);
    CHECK(fabs(one.value - hz144.value) < 1e-10);
    CHECK(fabs(one.value - jitter.value) < 1e-10);
    CHECK(fabs(one.velocity - hz60.velocity) < 1e-9);
    CHECK(fabs(one.velocity - hz144.velocity) < 1e-9);
    CHECK(fabs(one.velocity - jitter.velocity) < 1e-9);
}

static void retarget_keeps_velocity(MotionStep advance)
{
    IslandMotionAxis axis = {160, 0};
    advance(&axis, 336, 20, 0.075, 0.2, 0, 340);
    IslandMotionAxis before = axis;
    CHECK(before.velocity > 0);
    CHECK(!advance(&axis, 160, 20, 0, 0.2, 0, 340));
    CHECK(axis.value == before.value && axis.velocity == before.velocity);
    double step = 1e-6;
    CHECK(!advance(&axis, 160, 20, step, 0.2, 0, 340));
    CHECK(axis.value > before.value);
    CHECK(fabs(axis.velocity / before.velocity - 1) < 1e-4);
    CHECK(fabs((axis.value - before.value) / (step * before.velocity) - 1) < 1e-4);
    advance(&axis, 160, 20, 0.2, 0.2, 0, 340);
    CHECK(axis.velocity < 0);
}

static void envelope_and_snap(MotionStep step)
{
    IslandMotionAxis axis = {0.9, 30};
    step(&axis, 100, 10, 0.01, 0, 0, 1);
    CHECK(axis.value == 1 && axis.velocity == 0);
    CHECK(step(&axis, 100, 10, 0.01, 0, 0, 1));
    axis = (IslandMotionAxis){0.1, -30};
    step(&axis, -100, 10, 0.01, 0, 0, 1);
    CHECK(axis.value == 0 && axis.velocity == 0);

    axis = (IslandMotionAxis){0.9, 8};
    CHECK(!step(&axis, 0.9, 10, 0.15, 0, 0, 1));
    CHECK(axis.value == 1 && axis.velocity < 0);
    step(&axis, 0.9, 10, 0.01, 0, 0, 1);
    CHECK(axis.value < 1 && axis.velocity < 0);

    axis = (IslandMotionAxis){5, 7};
    CHECK(!step(&axis, 5, 10, 0.001, 0.1, 0, 10));
    CHECK(axis.value > 5 && axis.velocity > 1);
    axis = (IslandMotionAxis){5.05, -0.25};
    CHECK(step(&axis, 5, 10, 0.001, 0.1, 0, 10));
    CHECK(axis.value == 5 && axis.velocity == 0);
}

static void invalid_inputs(MotionStep step)
{
    IslandMotionAxis axis = {NAN, INFINITY};
    CHECK(step(&axis, 5, 10, 0.01, 0.1, 0, 10));
    CHECK(axis.value == 5 && axis.velocity == 0);
    axis = (IslandMotionAxis){5, -3};
    CHECK(!step(&axis, NAN, 10, 0.01, 0.1, 0, 10));
    CHECK(!step(&axis, 8, INFINITY, 0.01, 0.1, 0, 10));
    CHECK(!step(&axis, 8, 10, INFINITY, 0.1, 0, 10));
    CHECK(!step(&axis, 8, 10, NAN, 0.1, 0, 10));
    CHECK(axis.value == 5 && axis.velocity == -3);
    CHECK(step(&axis, 8, 10, 1000, NAN, 0, 10));
    CHECK(axis.value == 8 && axis.velocity == 0);
}

static double bounce_overshoots_and_settles(double damping)
{
    IslandMotionAxis axis = {0, 0};
    double peak = axis.value;
    for (int i = 0; i < 240; i++) {
        int settled = island_motion_bounce_step(&axis, 1, 20, 1.0 / 240, 0.0001, 0, 2, damping);
        CHECK(axis.value >= 0 && axis.value <= 2);
        peak = fmax(peak, axis.value);
        if (settled) {
            CHECK(axis.value == 1 && axis.velocity == 0);
            CHECK(peak > 1 && peak < 1.04);
            return peak;
        }
    }
    CHECK(0);
    return peak;
}

static void invalid_damping_defaults(void)
{
    const double invalid[] = {-0.1, 0, 1, 1.1, NAN, INFINITY, -INFINITY};
    const IslandMotionAxis start = {0, 0};
    IslandMotionAxis expected = start;
    int settled = default_bounce_step(&expected, 1, 20, 0.1, 0.0001, 0, 2);
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
        IslandMotionAxis axis = start;
        CHECK(island_motion_bounce_step(&axis, 1, 20, 0.1, 0.0001, 0, 2, invalid[i]) == settled);
        CHECK(axis.value == expected.value && axis.velocity == expected.velocity);
    }
}

static void small_damping_does_not_snap_early(void)
{
    IslandMotionAxis axis = {0, 0};
    CHECK(!island_motion_bounce_step(&axis, 1, 20, 125, 0.0001, 0, 2, 0.0001));
}

int main(void)
{
    monotonic_from_rest(160, 336, 60);
    monotonic_from_rest(336, 160, 144);
    const MotionStep modes[] = {island_motion_step, default_bounce_step};
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
        step_rate_independence(modes[i]);
        retarget_keeps_velocity(modes[i]);
        envelope_and_snap(modes[i]);
        invalid_inputs(modes[i]);
    }
    double peak88 = bounce_overshoots_and_settles(0.88);
    double peak79 = bounce_overshoots_and_settles(0.79);
    double peak74 = bounce_overshoots_and_settles(0.74);
    CHECK(peak88 < peak79 && peak79 < peak74);
    CHECK(peak79 > 1.016 && peak79 < 1.019);
    invalid_damping_defaults();
    small_damping_does_not_snap_early();
    puts("PASS motion: monotonic, bounce overshoot and convergence, timestep, retarget, bounds, snap, guards");
    return EXIT_SUCCESS;
}
