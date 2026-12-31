#ifndef ORBIT_DISPLAY_H
#define ORBIT_DISPLAY_H

#include <glib.h>

enum {
    ORBIT_DISPLAY_AUTO = 0,
    ORBIT_DISPLAY_CLOCK = 1,
    ORBIT_DISPLAY_MEDIA = 2,
    ORBIT_DISPLAY_TIMER = 3,
    ORBIT_DISPLAY_NOTIFICATIONS = 4,
    ORBIT_DISPLAY_PERFORMANCE = 5
};

enum {
    ORBIT_DISPLAY_MODE_AUTO = 0,
    ORBIT_DISPLAY_MODE_MANUAL = 1,
    ORBIT_DISPLAY_MODE_PINNED = 2
};

enum { ORBIT_DISPLAY_DEFAULT_HOLD_SECONDS = 15 };

typedef struct {
    int selected;
    int mode;
    gint64 deadline_us;
} OrbitDisplay;

#ifdef ORBIT_RUST_ENTRY
/* Zero-initialize state. Times are monotonic; available uses (1u << kind).
 * AUTO is always available and delegates the display choice to the caller. */
/* AUTO resets; an available explicit choice starts Manual for hold_seconds
 * (5–120, otherwise 15). Unavailable choices leave state unchanged. */
void orbit_display_select(OrbitDisplay *state, guint32 available, int kind, gint64 now_us,
                          int hold_seconds);
void orbit_display_pin(OrbitDisplay *state, guint32 available, int automatic, gint64 now_us);
/* Restore pin intent even before its source is available. */
void orbit_display_restore_pin(OrbitDisplay *state, int kind);
void orbit_display_reset(OrbitDisplay *state);
int orbit_display_effective(const OrbitDisplay *state, guint32 available, gint64 now_us);
#endif

#endif
