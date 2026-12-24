#define _XOPEN_SOURCE 700

#include "island_audio.h"

#include <glib/gstdio.h>
#include <math.h>
#include <pulse/glib-mainloop.h>
#include <pulse/pulseaudio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define WAIT_FOR(condition) do { \
    gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC; \
    while (!(condition) && g_get_monotonic_time() < deadline) \
        dispatch(); \
    g_assert_true(condition); \
} while (0)

static void dispatch(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
    g_usleep(1000);
}

static void assert_spectrum_detached(IslandAudioSnapshot state)
{
    g_assert_false(state.spectrum_available);
    for (gsize i = 0; i < G_N_ELEMENTS(state.spectrum); i++)
        g_assert_cmpfloat(state.spectrum[i], ==, 0.0f);
}

static void assert_unavailable(const IslandAudio *audio)
{
    IslandAudioSnapshot state = island_audio_snapshot(audio);
    g_assert_false(state.has_output);
    g_assert_false(state.has_input);
    g_assert_false(state.output_muted);
    g_assert_false(state.input_muted);
    g_assert_cmpfloat(state.output_volume, ==, 0.0);
    g_assert_cmpuint(state.output_revision, ==, 0);
    g_assert_cmpuint(state.input_mute_revision, ==, 0);
    assert_spectrum_detached(state);
}

static void test_no_server(void)
{
    g_autoptr(GError) error = NULL;
    g_autofree char *dir = g_dir_make_tmp("island-audio-no-server.XXXXXX", &error);
    g_assert_no_error(error);
    g_assert_nonnull(dir);
    g_autofree char *saved = g_strdup(g_getenv("PULSE_SERVER"));
    g_autofree char *server = g_strdup_printf("unix:%s/missing.sock", dir);
    g_assert_true(g_setenv("PULSE_SERVER", server, TRUE));

    assert_unavailable(NULL);
    island_audio_set_volume(NULL, 1.0);
    island_audio_adjust_volume(NULL, 0.05);
    island_audio_toggle_output_mute(NULL);
    island_audio_toggle_input_mute(NULL);
    island_audio_set_spectrum_enabled(NULL, TRUE);
    island_audio_free(NULL);

    IslandAudio *audio = island_audio_new();
    assert_unavailable(audio);
    island_audio_set_spectrum_enabled(audio, TRUE);
    /* Exercise retries (250 ms, 500 ms) against a socket that does not exist. */
    gint64 deadline = g_get_monotonic_time() + 900 * 1000;
    while (g_get_monotonic_time() < deadline) {
        island_audio_set_volume(audio, 0.45);
        island_audio_adjust_volume(audio, -0.05);
        island_audio_toggle_output_mute(audio);
        island_audio_toggle_input_mute(audio);
        dispatch();
        assert_unavailable(audio);
    }
    island_audio_free(audio);
    dispatch();

    if (saved)
        g_assert_true(g_setenv("PULSE_SERVER", saved, TRUE));
    else
        g_unsetenv("PULSE_SERVER");
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* A disposable server only: one explicitly named local socket in a private
 * temporary directory. Never allow the normal per-user Pulse socket or TCP. */
static gboolean isolated_server_requested(void)
{
    const char *server = g_getenv("ISLAND_TEST_PULSE_SERVER");
    if (!server || !*server)
        return FALSE;
    g_assert_cmpstr(server, ==, g_getenv("PULSE_SERVER"));
    g_assert_true(g_str_has_prefix(server, "unix:/tmp/"));
    const char *path = server + sizeof("unix:") - 1;
    g_autofree char *canonical = realpath(path, NULL);
    g_assert_cmpstr(path, ==, canonical);
    struct stat socket_stat, dir_stat;
    g_assert_cmpint(g_lstat(path, &socket_stat), ==, 0);
    g_assert_true(S_ISSOCK(socket_stat.st_mode));
    g_assert_cmpuint(socket_stat.st_uid, ==, geteuid());
    g_autofree char *parent = g_path_get_dirname(path);
    g_assert_cmpint(g_stat(parent, &dir_stat), ==, 0);
    g_assert_true(S_ISDIR(dir_stat.st_mode));
    g_assert_cmpuint(dir_stat.st_uid, ==, geteuid());
    g_assert_cmpuint(dir_stat.st_mode & 077, ==, 0);
    return TRUE;
}

static gboolean volume_is(IslandAudio *audio, double expected)
{
    IslandAudioSnapshot state = island_audio_snapshot(audio);
    return state.has_output && fabs(state.output_volume - expected) < 0.015;
}

static gboolean output_is_muted(IslandAudio *audio, gboolean expected)
{
    IslandAudioSnapshot state = island_audio_snapshot(audio);
    return state.has_output && state.output_muted == expected;
}

static gboolean input_is_muted(IslandAudio *audio, gboolean expected)
{
    IslandAudioSnapshot state = island_audio_snapshot(audio);
    return state.has_input && state.input_muted == expected;
}

static void test_isolated_server(void)
{
    if (!isolated_server_requested()) {
        g_test_skip("Set ISLAND_TEST_PULSE_SERVER and PULSE_SERVER to the same private unix:/tmp socket");
        return;
    }

    IslandAudio *audio = island_audio_new();
    WAIT_FOR(island_audio_snapshot(audio).has_output && island_audio_snapshot(audio).has_input);
    IslandAudioSnapshot initial = island_audio_snapshot(audio);
    g_assert_cmpuint(initial.output_revision, ==, 0);
    g_assert_cmpuint(initial.input_mute_revision, ==, 0);

    double target = initial.output_volume > 0.35 ? 0.25 : 0.5;
    island_audio_set_volume(audio, target);
    WAIT_FOR(volume_is(audio, target));
    IslandAudioSnapshot state = island_audio_snapshot(audio);
    g_assert_cmpuint(state.output_revision, ==, 1);
    g_assert_cmpuint(state.input_mute_revision, ==, 0);

    island_audio_set_volume(audio, 2.0);
    WAIT_FOR(volume_is(audio, 1.0));
    state = island_audio_snapshot(audio);
    g_assert_cmpuint(state.output_revision, ==, 2);
    g_assert_cmpuint(state.input_mute_revision, ==, 0);

    island_audio_toggle_output_mute(audio);
    WAIT_FOR(output_is_muted(audio, !initial.output_muted));
    state = island_audio_snapshot(audio);
    g_assert_cmpuint(state.output_revision, ==, 3);
    g_assert_cmpuint(state.input_mute_revision, ==, 0);

    island_audio_toggle_input_mute(audio);
    WAIT_FOR(input_is_muted(audio, !initial.input_muted));
    state = island_audio_snapshot(audio);
    g_assert_cmpuint(state.output_revision, ==, 3);
    g_assert_cmpuint(state.input_mute_revision, ==, 1);

    island_audio_toggle_input_mute(audio);
    WAIT_FOR(input_is_muted(audio, initial.input_muted));
    g_assert_cmpuint(island_audio_snapshot(audio).input_mute_revision, ==, 2);
    island_audio_toggle_output_mute(audio);
    WAIT_FOR(output_is_muted(audio, initial.output_muted));
    g_assert_cmpuint(island_audio_snapshot(audio).output_revision, ==, 4);
    /* The public UI intentionally cannot restore amplification. */
    if (initial.output_volume <= 1.0) {
        island_audio_set_volume(audio, initial.output_volume);
        WAIT_FOR(volume_is(audio, initial.output_volume));
    }
    island_audio_free(audio);
}

static void test_volume_steps(void)
{
    if (!isolated_server_requested()) {
        g_test_skip("Set ISLAND_TEST_PULSE_SERVER and PULSE_SERVER to the same private unix:/tmp socket");
        return;
    }

    IslandAudio *audio = island_audio_new();
    WAIT_FOR(island_audio_snapshot(audio).has_output);
    const gboolean muted = island_audio_snapshot(audio).output_muted;
    island_audio_set_volume(audio, 0.4);
    WAIT_FOR(volume_is(audio, 0.4));

    /* No main loop dispatch between steps, as with a burst of scroll events. */
    island_audio_adjust_volume(audio, 0.05);
    island_audio_adjust_volume(audio, 0.05);
    island_audio_adjust_volume(audio, -0.05);
    island_audio_adjust_volume(audio, 0.05);
    WAIT_FOR(volume_is(audio, 0.5));
    island_audio_adjust_volume(audio, -2.0);
    island_audio_adjust_volume(audio, -0.05);
    WAIT_FOR(volume_is(audio, 0.0));
    island_audio_adjust_volume(audio, 2.0);
    island_audio_adjust_volume(audio, 0.05);
    WAIT_FOR(volume_is(audio, 1.0));
    g_assert_true(output_is_muted(audio, muted));
    island_audio_free(audio);
}

typedef struct {
    gboolean done;
    guint count;
    uint32_t client, monitor;
} SpectrumObserver;

static void observe_client(pa_context *context, const pa_client_info *info, int eol, void *data)
{
    (void)context;
    SpectrumObserver *observer = data;
    if (eol) {
        g_assert_cmpint(eol, >, 0);
        observer->done = TRUE;
    } else if (g_strcmp0(info->name, "Orbit") == 0) {
        g_assert_cmpuint(observer->client, ==, PA_INVALID_INDEX);
        observer->client = info->index;
    }
}

static void observe_sink(pa_context *context, const pa_sink_info *info, int eol, void *data)
{
    (void)context;
    SpectrumObserver *observer = data;
    if (eol) {
        g_assert_cmpint(eol, >, 0);
        observer->done = TRUE;
    } else {
        observer->monitor = info->monitor_source;
    }
}

static void queue_operation(pa_operation *operation)
{
    g_assert_nonnull(operation);
    pa_operation_unref(operation);
}

static void observe_server(pa_context *context, const pa_server_info *info, void *data)
{
    g_assert_nonnull(info);
    g_assert_nonnull(info->default_sink_name);
    g_assert_true(*info->default_sink_name != '\0');
    queue_operation(pa_context_get_sink_info_by_name(context, info->default_sink_name,
                                                      observe_sink, data));
}

static void observe_capture(pa_context *context, const pa_source_output_info *info, int eol,
                            void *data)
{
    (void)context;
    SpectrumObserver *observer = data;
    if (eol) {
        g_assert_cmpint(eol, >, 0);
        observer->done = TRUE;
    } else if (info->client == observer->client) {
        g_assert_cmpstr(info->name, ==, "island-playback-spectrum");
        g_assert_cmpuint(info->source, ==, observer->monitor);
        g_assert_cmpint(info->sample_spec.format, ==, PA_SAMPLE_FLOAT32NE);
        g_assert_cmpuint(info->sample_spec.channels, ==, 2);
        g_assert_cmpuint(info->sample_spec.rate, ==, 48000);
        observer->count++;
    }
}

static guint capture_count(pa_context *context, SpectrumObserver *observer)
{
    observer->count = 0;
    observer->done = FALSE;
    queue_operation(pa_context_get_source_output_info_list(context, observe_capture, observer));
    WAIT_FOR(observer->done);
    return observer->count;
}

static gboolean spectrum_has_signal(const IslandAudio *audio)
{
    IslandAudioSnapshot state = island_audio_snapshot(audio);
    gboolean has_signal = FALSE;
    for (gsize i = 0; i < G_N_ELEMENTS(state.spectrum); i++) {
        g_assert_true(isfinite(state.spectrum[i]));
        g_assert_cmpfloat(state.spectrum[i], >=, 0.0f);
        g_assert_cmpfloat(state.spectrum[i], <=, 1.0f);
        has_signal |= state.spectrum[i] > 0.025f;
    }
    return state.spectrum_available && has_signal;
}

static void test_isolated_spectrum(void)
{
    if (!isolated_server_requested()) {
        g_test_skip("Set ISLAND_TEST_PULSE_SERVER and PULSE_SERVER to the same private unix:/tmp socket");
        return;
    }

    pa_glib_mainloop *loop = pa_glib_mainloop_new(g_main_context_default());
    g_assert_nonnull(loop);
    pa_context *context = pa_context_new(pa_glib_mainloop_get_api(loop), "Island test observer");
    g_assert_nonnull(context);
    g_assert_cmpint(pa_context_connect(context, g_getenv("ISLAND_TEST_PULSE_SERVER"),
                                       PA_CONTEXT_NOAUTOSPAWN, NULL), >=, 0);
    WAIT_FOR(pa_context_get_state(context) == PA_CONTEXT_READY);

    IslandAudio *audio = island_audio_new();
    WAIT_FOR(island_audio_snapshot(audio).has_output);
    SpectrumObserver observer = {.client = PA_INVALID_INDEX, .monitor = PA_INVALID_INDEX};
    queue_operation(pa_context_get_client_info_list(context, observe_client, &observer));
    WAIT_FOR(observer.done);
    g_assert_cmpuint(observer.client, !=, PA_INVALID_INDEX);
    observer.done = FALSE;
    queue_operation(pa_context_get_server_info(context, observe_server, &observer));
    WAIT_FOR(observer.done);
    g_assert_cmpuint(observer.monitor, !=, PA_INVALID_INDEX);

    assert_spectrum_detached(island_audio_snapshot(audio));
    /* No server-side source output means the app has nothing it could read. */
    g_assert_cmpuint(capture_count(context, &observer), ==, 0);
    island_audio_set_spectrum_enabled(audio, TRUE);
    WAIT_FOR(island_audio_snapshot(audio).spectrum_available);
    g_assert_cmpuint(capture_count(context, &observer), ==, 1);
    if (g_strcmp0(g_getenv("ISLAND_EXPECT_TEST_SIGNAL"), "1") == 0)
        WAIT_FOR(spectrum_has_signal(audio));

    IslandAudioSnapshot before = island_audio_snapshot(audio);
    island_audio_set_spectrum_enabled(audio, TRUE);
    IslandAudioSnapshot after = island_audio_snapshot(audio);
    g_assert_true(after.spectrum_available);
    for (gsize i = 0; i < G_N_ELEMENTS(after.spectrum); i++)
        g_assert_cmpfloat(after.spectrum[i], ==, before.spectrum[i]);
    g_assert_cmpuint(capture_count(context, &observer), ==, 1);

    island_audio_set_spectrum_enabled(audio, FALSE);
    island_audio_set_spectrum_enabled(audio, FALSE);
    assert_spectrum_detached(island_audio_snapshot(audio));
    WAIT_FOR(capture_count(context, &observer) == 0);
    assert_spectrum_detached(island_audio_snapshot(audio));

    island_audio_free(audio);
    pa_context_disconnect(context);
    pa_context_unref(context);
    pa_glib_mainloop_free(loop);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/audio/no-server", test_no_server);
    g_test_add_func("/audio/isolated-server", test_isolated_server);
    g_test_add_func("/audio/isolated-volume-steps", test_volume_steps);
    g_test_add_func("/audio/isolated-spectrum", test_isolated_spectrum);
    return g_test_run();
}
