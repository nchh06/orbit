#pragma once

/* Rust owns the draft and all strings. Row data stays valid until the next
 * mutation; copy what GTK needs. All calls run synchronously on the GTK thread. */
typedef struct {
    const char *key, *label, *description, *value, *choices;
    int group, kind, min, max, live, explicit_value;
    /* Values include inherited defaults; explicit flags distinguish a reset. */
    const char *saved_value;
    int saved_explicit, changed;
} OrbitSettingRow;
/* group: General, Appearance, Motion, Media, Notifications, Calendar, Shelf,
 * Quick Tools, Advanced (0..8). kind: 0 bool ("true"/"false"), 1 integer,
 * 2 dropdown (comma-separated choices), 3 text. Empty value means unset. */
int orbit_settings_count(void *ctx);
int orbit_settings_row(void *ctx, int index, int vi, OrbitSettingRow *out);
/* Empty when editable; otherwise a localized explanation, valid until mutation. */
const char *orbit_settings_reason(void *ctx, int index, int vi);
int orbit_settings_dirty(void *ctx);
/* Validate the combined draft without writing it or clearing earlier errors. */
int orbit_settings_review_valid(void *ctx);
/* On-demand disk check before retrying a saved configuration, never on redraw. */
int orbit_settings_can_retry(void *ctx);
/* Write the saved draft's fingerprint without reopening the file; out must
 * have ORBIT_FINGERPRINT_SIZE bytes. Return 0 if no clean snapshot exists. */
int orbit_settings_saved_fingerprint(void *ctx, char *out);
/* Describes this draft, not the state or CLI overrides of a running overlay. */
int orbit_settings_writable(void *ctx);
/* Empty string = no error. Copy before next action. */
const char *orbit_settings_error(void *ctx, int vi);
enum { SETTINGS_OTHER, SETTINGS_CONFLICT, SETTINGS_COMMITTED };
int orbit_settings_problem(void *ctx);
enum { SETTINGS_SET, SETTINGS_RESET, SETTINGS_RESET_GROUP, SETTINGS_RESET_ALL,
       SETTINGS_DISCARD, SETTINGS_SAVE, SETTINGS_RELOAD };
/* Return 1 on success, 0 on failure. Index = row for set/reset, group for
 * reset group. Only set needs a non-NULL value. */
int orbit_settings_action(void *ctx, int action, int index, const char *value);
int orbit_settings_run(void *ctx);
