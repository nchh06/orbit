#ifndef ORBIT_CONTROL_H
#define ORBIT_CONTROL_H

#include <glib.h>

typedef enum {
    ORBIT_TOGGLE, ORBIT_EXPAND, ORBIT_COLLAPSE, ORBIT_STATUS, ORBIT_QUIT
} OrbitCommand;

typedef struct OrbitControl OrbitControl;
/* Runs on the GTK thread. Return a static error or NULL and the target state.
 * The caller keeps data alive until orbit_control_stop(). */
typedef const char *(*OrbitDispatch)(OrbitCommand command, gboolean *expanded, gpointer data);

int orbit_control_send(int argc, char **argv);
OrbitControl *orbit_control_start(const char *display, OrbitDispatch dispatch, gpointer data);
void orbit_control_stop(OrbitControl *control);

#endif
