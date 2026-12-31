#ifndef ORBIT_PIN_STORE_H
#define ORBIT_PIN_STORE_H

#include <glib.h>

/* Use an absolute state_home and the full Wayland session identity. A missing or
 * invalid pin loads as Auto (0). Card kinds 1–5 match orbit_display.h. */
int orbit_pin_load(const char *state_home, const char *display);

/* Zero removes the saved pin without creating directories. FALSE means the
 * update did not commit; a successful rename or unlink is final. */
gboolean orbit_pin_save(const char *state_home, const char *display, int kind);

#endif
