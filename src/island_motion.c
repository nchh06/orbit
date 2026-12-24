#include "island_motion.h"

#include <float.h>
#include <math.h>

static void constrain(IslandMotionAxis *axis, long double value, long double velocity,
                      double lower, double upper)
{
    axis->value = (double)fminl(upper, fmaxl(lower, value));
    if ((axis->value == lower && velocity < 0) ||
        (axis->value == upper && velocity > 0))
        velocity = 0;
    axis->velocity = (double)fminl(DBL_MAX, fmaxl(-DBL_MAX, velocity));
}

static int motion_step(IslandMotionAxis *axis, double target, double rate,
                       double elapsed, double tolerance, double lower, double upper,
                       long double damping)
{
    if (!axis)
        return 1;
    if (!isfinite(lower))
        lower = -DBL_MAX;
    if (!isfinite(upper))
        upper = DBL_MAX;
    if (lower > upper) {
        double swap = lower;
        lower = upper;
        upper = swap;
    }
    const int valid_target = isfinite(target);
    if (valid_target)
        target = fmin(upper, fmax(lower, target));
    constrain(axis, isfinite(axis->value) ? axis->value : valid_target ? target : 0,
              isfinite(axis->velocity) ? axis->velocity : 0, lower, upper);
    if (!valid_target)
        return 0;
    if (axis->value == target && axis->velocity == 0)
        return 1;
    if (!isfinite(rate) || rate <= 0 || !isfinite(elapsed) || elapsed <= 0)
        return 0;
    if (!isfinite(tolerance) || tolerance < 0)
        tolerance = 0;

    const long double u = (long double)rate * elapsed;
    /* After this many time constants even extreme double inputs have decayed. */
    if (damping * u > 2400) {
        *axis = (IslandMotionAxis){target, 0};
        return 1;
    }

    /* y'' + 2*damping*rate*y' + rate^2*y = 0, where y = value - target. */
    const long double y = (long double)axis->value - target;
    const long double v = axis->velocity;
    long double value, velocity;
    if (damping < 1) {
        const long double phase = u * sqrtl(1 - damping * damping);
        const long double decay = expl(-damping * u);
        const long double cosine = decay * cosl(phase);
        /* Use sin(phase)/phase so the velocity term stays well defined as u -> 0. */
        const long double sinc = decay * (phase == 0 ? 1 : sinl(phase) / phase);
        const long double sine = u * sinc;
        value = target + y * (cosine + damping * sine) + v * (elapsed * sinc);
        velocity = v * (cosine - damping * sine) - y * (rate * sine);
    } else {
        const long double decay = expl(-u);
        value = target + y * ((1 + u) * decay) + v * (elapsed * decay);
        velocity = v * ((1 - u) * decay) - y * (rate * (u * decay));
    }
    constrain(axis, value, velocity, lower, upper);

    /* The velocity threshold bounds remaining motion in one spring time constant. */
    if (fabsl((long double)axis->value - target) <= tolerance &&
        fabs(axis->velocity) <= (long double)tolerance * rate) {
        *axis = (IslandMotionAxis){target, 0};
        return 1;
    }
    return 0;
}

int island_motion_step(IslandMotionAxis *axis, double target, double rate,
                       double elapsed, double tolerance, double lower, double upper)
{
    return motion_step(axis, target, rate, elapsed, tolerance, lower, upper, 1);
}

int island_motion_bounce_step(IslandMotionAxis *axis, double target, double rate,
                              double elapsed, double tolerance, double lower, double upper,
                              double damping)
{
    if (!(damping > 0 && damping < 1))
        damping = 0.79;
    return motion_step(axis, target, rate, elapsed, tolerance, lower, upper, damping);
}
