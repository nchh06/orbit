#ifndef ORBIT_CONTROL_H
#define ORBIT_CONTROL_H

#include <glib.h>

typedef enum {
    ORBIT_TOGGLE, ORBIT_EXPAND, ORBIT_COLLAPSE, ORBIT_STATUS, ORBIT_QUIT, ORBIT_RELOAD
} OrbitCommand;

/* C/Rust boundary: scalar values only. A reload callback returns 0 with a
 * validated snapshot, or nonzero with a NUL-terminated error in caller storage. */
typedef struct {
    guint32 background_rgb, accent_rgb;
    int background_opacity, notch_border, cover_accent, volume_step;
} OrbitLiveOptions;
typedef int (*OrbitReload)(void *data, OrbitLiveOptions *options, char *error, size_t capacity);
int orbit_run_with_reload(int argc, char **argv, OrbitReload reload, void *data);
int orbit_check_reload(int argc, char **argv, OrbitLiveOptions *options, char *error, size_t capacity);

typedef struct OrbitControl OrbitControl;
/* Runs on the GTK thread. Return NULL on success or an error borrowed until
 * the next dispatch. The caller keeps data alive until orbit_control_stop(). */
typedef const char *(*OrbitDispatch)(OrbitCommand command, gboolean *expanded, gpointer data);

int orbit_control_send(int argc, char **argv);
OrbitControl *orbit_control_start(const char *display, OrbitDispatch dispatch, gpointer data);
void orbit_control_stop(OrbitControl *control);

#endif
