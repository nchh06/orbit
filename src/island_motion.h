#ifndef ISLAND_MOTION_H
#define ISLAND_MOTION_H

typedef struct {
    double value;
    double velocity;
} IslandMotionAxis;

/* Advance a critically damped axis (seconds, logical units). The axis may be
 * retargeted without resetting velocity. Returns 1 at rest, 0 otherwise. */
int island_motion_step(IslandMotionAxis *axis, double target, double rate,
                       double elapsed, double tolerance, double lower, double upper);

/* Same contract as island_motion_step, with a damping ratio in (0, 1).
 * An invalid ratio falls back to 0.79. */
int island_motion_bounce_step(IslandMotionAxis *axis, double target, double rate,
                              double elapsed, double tolerance, double lower, double upper,
                              double damping);

#endif
