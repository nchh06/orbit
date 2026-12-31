#ifndef ORBIT_CONTROL_H
#define ORBIT_CONTROL_H

#include <gio/gio.h>

typedef enum {
    ORBIT_TOGGLE, ORBIT_EXPAND, ORBIT_COLLAPSE, ORBIT_STATUS, ORBIT_QUIT, ORBIT_RELOAD
} OrbitCommand;

/* C/Rust boundary: native points to optional caller-owned scratch storage.
 * Rust passes it through without inspecting or retaining it. A reload callback returns 0 with a
 * validated snapshot and its override status, or nonzero with a NUL-terminated
 * error in caller storage. ORBIT_RELOAD_RESTART identifies restart-only changes. */
typedef struct {
    guint32 background_rgb, accent_rgb;
    int background_opacity, notch_border, cover_accent, volume_step, overridden;
    struct LiveSettings *native;
} OrbitLiveOptions;
enum { ORBIT_RELOAD_RESTART = 2, ORBIT_RELOAD_SNAPSHOT_MISMATCH = 3 };
/* A non-NULL fingerprint must match the exact bytes parsed for this reload. */
typedef int (*OrbitReload)(void *data, const char *fingerprint, OrbitLiveOptions *options,
                           char *error, size_t capacity);
int orbit_run_with_reload(int argc, char **argv, OrbitReload reload, void *data);
int orbit_check_reload(int argc, char **argv, OrbitLiveOptions *options, char *error, size_t capacity);

typedef enum {
    ORBIT_APPLY_CONFIRMED, ORBIT_APPLY_NOT_RUNNING, ORBIT_APPLY_RESTART, ORBIT_APPLY_UNCONFIRMED,
    ORBIT_APPLY_OVERRIDDEN, ORBIT_APPLY_MISMATCH,
    ORBIT_APPLY_BUSY, ORBIT_APPLY_BLOCKED, ORBIT_APPLY_TIMER, ORBIT_APPLY_CAPACITY,
    ORBIT_APPLY_SNAPSHOT_MISMATCH, ORBIT_APPLY_PIN_STORE
} OrbitApplyResult;

typedef struct OrbitControl OrbitControl;
/* Runs on the GTK thread. Return NULL on success or an error borrowed until
 * the next dispatch. If apply is non-NULL, report the outcome of the reload.
 * The caller keeps data alive until orbit_control_stop(). */
typedef const char *(*OrbitDispatch)(OrbitCommand command, gboolean *expanded,
                                     OrbitApplyResult *apply, const char *fingerprint, gpointer data);

int orbit_control_send(int argc, char **argv);

enum { ORBIT_FINGERPRINT_SIZE = 65 }; /* SHA-256 hex, including NUL */
void orbit_snapshot_fingerprint(const guint8 *bytes, size_t len, char out[ORBIT_FINGERPRINT_SIZE]);

/* Use an existing session bus connection. If the call cannot be queued,
 * return FALSE without invoking callback; otherwise finish in callback. */
gboolean orbit_control_reload_async(GDBusConnection *bus, const char *display,
                                    const char *fingerprint, GAsyncReadyCallback callback, gpointer data);
OrbitApplyResult orbit_control_reload_finish(GDBusConnection *bus, GAsyncResult *result);

OrbitControl *orbit_control_start(const char *display, OrbitDispatch dispatch, gpointer data);
void orbit_control_stop(OrbitControl *control);

#endif
