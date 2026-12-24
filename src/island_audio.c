#include "island_audio.h"

#include <math.h>
#include <pulse/glib-mainloop.h>
#include <pulse/pulseaudio.h>

#define FIRST_RETRY_MS 250u
#define MAX_RETRY_MS 4000u
#define VOLUME_CONFIRM_US (250 * G_TIME_SPAN_MILLISECOND)
#define SPECTRUM_RATE 48000u
#define SPECTRUM_FRAME_BYTES (2u * sizeof(float))
#define SPECTRUM_MAX_READ (SPECTRUM_RATE * SPECTRUM_FRAME_BYTES)

typedef struct {
    gboolean present, muted;
    guint32 index, monitor_index;
    pa_cvolume volume;
} DeviceState;

typedef struct {
    IslandAudio *audio;
    gboolean output, dirty;
    char *name;
    DeviceState state, reply;
    guint64 revision, route;
    pa_operation *query, *mute_write, *volume_write;
    pa_volume_t volume_target;
    gint64 volume_confirm_until;
} Device;

struct IslandAudio {
    pa_glib_mainloop *loop;
    pa_context *context;
    pa_operation *subscription, *defaults_query;
    pa_operation *streams_query;
    IslandStreamFunc stream_visit;
    gpointer stream_data;
    gboolean subscribed, defaults_dirty;
    guint retry_source, retry_ms;
    Device output, input;
    IslandSpectrum *spectrum;
    gboolean spectrum_enabled, spectrum_attempted, spectrum_available;
    guint32 spectrum_sink, spectrum_source;
    guint64 spectrum_generation, spectrum_target_generation;
    char *spectrum_source_name;
    pa_operation *spectrum_query, *spectrum_uncork;
    pa_stream *spectrum_stream;
};

static void refresh_defaults(IslandAudio *audio);
static void refresh_device(Device *device);
static gboolean reconnect(gpointer data);

static void finish_operation(pa_operation **slot)
{
    g_clear_pointer(slot, pa_operation_unref);
}

static void cancel_operation(pa_operation **slot)
{
    if (*slot)
        pa_operation_cancel(*slot);
    finish_operation(slot);
}

static void stop_spectrum(IslandAudio *audio)
{
    audio->spectrum_generation++;
    audio->spectrum_available = FALSE;
    cancel_operation(&audio->spectrum_query);
    cancel_operation(&audio->spectrum_uncork);
    pa_stream *stream = g_steal_pointer(&audio->spectrum_stream);
    if (stream) {
        pa_stream_set_read_callback(stream, NULL, NULL);
        pa_stream_set_moved_callback(stream, NULL, NULL);
        pa_stream_set_state_callback(stream, NULL, NULL);
        pa_stream_disconnect(stream);
        pa_stream_unref(stream);
    }
    g_clear_pointer(&audio->spectrum_source_name, g_free);
    if (audio->spectrum)
        island_spectrum_reset(audio->spectrum);
}

static void reset_spectrum_target(IslandAudio *audio)
{
    stop_spectrum(audio);
    audio->spectrum_attempted = FALSE;
}

static void forget_device_state(Device *device)
{
    cancel_operation(&device->query);
    cancel_operation(&device->mute_write);
    cancel_operation(&device->volume_write);
    device->volume_confirm_until = 0;
    device->state = (DeviceState){0};
    device->reply = (DeviceState){0};
}

static void select_device(Device *device, const char *name)
{
    if (name && !*name)
        name = NULL;
    if (g_strcmp0(device->name, name) != 0) {
        if (name)
            device->route++;
        forget_device_state(device);
        g_free(device->name);
        device->name = g_strdup(name);
        device->dirty = name != NULL;
    } else if (name && !device->state.present) {
        device->dirty = TRUE;
    }
}

static void forget_connection_state(IslandAudio *audio)
{
    reset_spectrum_target(audio);
    audio->subscribed = FALSE;
    audio->defaults_dirty = FALSE;
    cancel_operation(&audio->subscription);
    cancel_operation(&audio->defaults_query);
    island_audio_cancel_streams(audio);
    select_device(&audio->output, NULL);
    select_device(&audio->input, NULL);
}

static void retry_later(IslandAudio *audio)
{
    forget_connection_state(audio);
    if (!audio->retry_source) {
        audio->retry_source = g_timeout_add(audio->retry_ms, reconnect, audio);
        audio->retry_ms = MIN(audio->retry_ms * 2u, MAX_RETRY_MS);
    }
}

static void destroy_context(IslandAudio *audio)
{
    forget_connection_state(audio);
    pa_context *context = g_steal_pointer(&audio->context);
    if (context) {
        pa_context_set_state_callback(context, NULL, NULL);
        pa_context_set_subscribe_callback(context, NULL, NULL);
        pa_context_disconnect(context);
        pa_context_unref(context);
    }
}

static gboolean can_query(const IslandAudio *audio)
{
    return audio->subscribed && audio->context &&
           pa_context_get_state(audio->context) == PA_CONTEXT_READY;
}

void island_audio_cancel_streams(IslandAudio *audio)
{
    if (!audio)
        return;
    cancel_operation(&audio->streams_query);
    audio->stream_visit = NULL;
    audio->stream_data = NULL;
}

static void stream_info(pa_context *context, const pa_sink_input_info *info, int eol,
                        void *data)
{
    IslandAudio *audio = data;
    if (audio->context != context || !audio->streams_query)
        return;
    if (eol) {
        finish_operation(&audio->streams_query);
        audio->stream_visit(0, NULL, NULL, audio->stream_data);
        return;
    }
    if (!info || info->corked || !info->proplist)
        return;
    const char *pid = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_ID);
    guint64 value;
    if (pid && g_ascii_string_to_unsigned(pid, 10, 2, G_MAXINT, &value, NULL))
        audio->stream_visit(value, pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME),
                            pa_proplist_gets(info->proplist, PA_PROP_MEDIA_NAME), audio->stream_data);
}

void island_audio_query_streams(IslandAudio *audio, IslandStreamFunc visit, gpointer data)
{
    if (audio && can_query(audio)) {
        island_audio_cancel_streams(audio);
        audio->stream_visit = visit;
        audio->stream_data = data;
        audio->streams_query = pa_context_get_sink_input_info_list(audio->context, stream_info, audio);
        if (audio->streams_query)
            return;
    }
    visit(0, NULL, NULL, data);
}

static gboolean checking_defaults(const IslandAudio *audio)
{
    return audio->defaults_dirty || audio->defaults_query;
}

static const pa_sample_spec spectrum_format = {
    .format = PA_SAMPLE_FLOAT32NE, .rate = SPECTRUM_RATE, .channels = 2,
};

static gboolean spectrum_target_current(const IslandAudio *audio)
{
    const DeviceState *sink = &audio->output.state;
    return audio->spectrum_enabled && audio->spectrum &&
           audio->spectrum_target_generation == audio->spectrum_generation &&
           audio->output.name && sink->present && sink->index == audio->spectrum_sink &&
           sink->monitor_index == audio->spectrum_source &&
           !checking_defaults(audio) && can_query(audio);
}

static gboolean spectrum_stream_verified(const IslandAudio *audio, pa_stream *stream)
{
    if (!spectrum_target_current(audio) || !audio->spectrum_source_name ||
        pa_stream_get_state(stream) != PA_STREAM_READY ||
        pa_stream_get_device_index(stream) != audio->spectrum_source ||
        g_strcmp0(pa_stream_get_device_name(stream), audio->spectrum_source_name) != 0)
        return FALSE;
    const pa_sample_spec *format = pa_stream_get_sample_spec(stream);
    return format && pa_sample_spec_equal(format, &spectrum_format);
}

static void spectrum_read(pa_stream *stream, size_t remaining, void *data)
{
    IslandAudio *audio = data;
    if (stream != audio->spectrum_stream)
        return;
    if (!audio->spectrum_available || !spectrum_stream_verified(audio, stream) ||
        remaining > SPECTRUM_MAX_READ) {
        stop_spectrum(audio);
        return;
    }

    while (remaining) {
        const void *pcm;
        size_t bytes;
        if (pa_stream_peek(stream, &pcm, &bytes) < 0) {
            stop_spectrum(audio);
            return;
        }
        if (!bytes)
            return;
        gboolean valid = bytes <= SPECTRUM_MAX_READ && bytes % SPECTRUM_FRAME_BYTES == 0;
        if (valid)
            island_spectrum_push(audio->spectrum, pcm, bytes / SPECTRUM_FRAME_BYTES);
        if (pa_stream_drop(stream) < 0 || !valid) {
            stop_spectrum(audio);
            return;
        }
        remaining -= MIN(remaining, bytes);
    }
}

static void spectrum_uncorked(pa_stream *stream, int success, void *data)
{
    IslandAudio *audio = data;
    if (stream != audio->spectrum_stream || !audio->spectrum_uncork)
        return;
    finish_operation(&audio->spectrum_uncork);
    if (!success || !spectrum_stream_verified(audio, stream)) {
        stop_spectrum(audio);
        return;
    }
    audio->spectrum_available = TRUE;
    pa_stream_set_read_callback(stream, spectrum_read, audio);
    spectrum_read(stream, pa_stream_readable_size(stream), audio);
}

static void spectrum_moved(pa_stream *stream, void *data)
{
    IslandAudio *audio = data;
    if (stream == audio->spectrum_stream && !spectrum_stream_verified(audio, stream))
        stop_spectrum(audio);
}

static void spectrum_stream_changed(pa_stream *stream, void *data)
{
    IslandAudio *audio = data;
    if (stream != audio->spectrum_stream)
        return;
    switch (pa_stream_get_state(stream)) {
    case PA_STREAM_READY:
        if (spectrum_stream_verified(audio, stream)) {
            audio->spectrum_uncork = pa_stream_cork(stream, 0, spectrum_uncorked, audio);
            if (audio->spectrum_uncork)
                break;
        }
        G_GNUC_FALLTHROUGH;
    case PA_STREAM_FAILED:
    case PA_STREAM_TERMINATED:
        stop_spectrum(audio);
        break;
    default:
        break;
    }
}

static void monitor_received(pa_context *context, const pa_source_info *info, int eol,
                             void *data)
{
    IslandAudio *audio = data;
    if (context != audio->context || !audio->spectrum_query)
        return;
    if (!eol) {
        if (spectrum_target_current(audio) && info && info->index == audio->spectrum_source &&
            info->monitor_of_sink == audio->spectrum_sink && info->name && *info->name) {
            g_free(audio->spectrum_source_name);
            audio->spectrum_source_name = g_strdup(info->name);
        }
        return;
    }
    finish_operation(&audio->spectrum_query);
    if (eol < 0 || !spectrum_target_current(audio) || !audio->spectrum_source_name) {
        stop_spectrum(audio);
        return;
    }

    const pa_buffer_attr buffer = {
        .maxlength = SPECTRUM_RATE * SPECTRUM_FRAME_BYTES / 5,
        .tlength = UINT32_MAX, .prebuf = UINT32_MAX, .minreq = UINT32_MAX,
        .fragsize = SPECTRUM_RATE * SPECTRUM_FRAME_BYTES / 50,
    };
    pa_stream *stream = pa_stream_new(context, "island-playback-spectrum", &spectrum_format, NULL);
    if (!stream) {
        stop_spectrum(audio);
        return;
    }
    audio->spectrum_stream = stream;
    pa_stream_set_state_callback(stream, spectrum_stream_changed, audio);
    pa_stream_set_moved_callback(stream, spectrum_moved, audio);
    if (pa_stream_connect_record(stream, audio->spectrum_source_name, &buffer,
             PA_STREAM_DONT_MOVE | PA_STREAM_START_CORKED | PA_STREAM_ADJUST_LATENCY) < 0 &&
        stream == audio->spectrum_stream)
        stop_spectrum(audio);
}

static void refresh_spectrum(IslandAudio *audio)
{
    const Device *output = &audio->output;
    if (!audio->spectrum_enabled || !audio->spectrum || audio->spectrum_attempted ||
        !output->name || !output->state.present || output->state.monitor_index == PA_INVALID_INDEX ||
        output->dirty || output->query || checking_defaults(audio) || !can_query(audio))
        return;

    /* Do not busy-loop on failures or on stream-induced sink/source changes.
     * A confirmed new target, defaults reconciliation, or explicit opt-in retries. */
    audio->spectrum_attempted = TRUE;
    audio->spectrum_target_generation = audio->spectrum_generation;
    audio->spectrum_sink = output->state.index;
    audio->spectrum_source = output->state.monitor_index;
    audio->spectrum_query = pa_context_get_source_info_by_index(audio->context,
        audio->spectrum_source, monitor_received, audio);
    if (!audio->spectrum_query)
        stop_spectrum(audio);
}

static pa_volume_t normalized_volume(const DeviceState *state)
{
    return pa_cvolume_valid(&state->volume) ? pa_cvolume_max(&state->volume) :
           PA_VOLUME_INVALID;
}

static void commit_device(Device *device, DeviceState state)
{
    const DeviceState *old = &device->state;
    if (device->output && (!state.present || old->index != state.index ||
        normalized_volume(&state) == device->volume_target))
        device->volume_confirm_until = 0;
    if (device->output && (old->present != state.present ||
        (old->present && (old->index != state.index || old->monitor_index != state.monitor_index))))
        reset_spectrum_target(device->audio);
    if (old->present && state.present && old->index == state.index &&
        (old->muted != state.muted || (device->output &&
         normalized_volume(old) != normalized_volume(&state))))
        device->revision++;
    device->state = state;
}

static void finish_device_query(Device *device, int eol)
{
    finish_operation(&device->query);
    if (!checking_defaults(device->audio))
        commit_device(device, eol > 0 ? device->reply : (DeviceState){0});
    else
        device->dirty = TRUE;
    refresh_device(device);
    if (device->output)
        refresh_spectrum(device->audio);
}

static void sink_received(pa_context *context, const pa_sink_info *info, int eol,
                          void *data)
{
    Device *device = data;
    if (context != device->audio->context || !device->query)
        return;
    if (eol) {
        finish_device_query(device, eol);
    } else if (info && info->index != PA_INVALID_INDEX &&
               g_strcmp0(info->name, device->name) == 0) {
        device->reply = (DeviceState){
            .present = TRUE, .muted = info->mute != 0,
            .index = info->index, .monitor_index = info->monitor_source, .volume = info->volume,
        };
    }
}

static void source_received(pa_context *context, const pa_source_info *info, int eol,
                            void *data)
{
    Device *device = data;
    if (context != device->audio->context || !device->query)
        return;
    if (eol) {
        finish_device_query(device, eol);
    } else if (info && info->index != PA_INVALID_INDEX &&
               g_strcmp0(info->name, device->name) == 0) {
        device->reply = (DeviceState){
            .present = TRUE, .muted = info->mute != 0, .index = info->index, .volume = info->volume,
        };
    }
}

static void refresh_device(Device *device)
{
    IslandAudio *audio = device->audio;
    if (!device->dirty || !device->name || device->query ||
        checking_defaults(audio) || !can_query(audio))
        return;
    device->dirty = FALSE;
    device->reply = (DeviceState){0};
    device->query = device->output ?
        pa_context_get_sink_info_by_name(audio->context, device->name,
                                         sink_received, device) :
        pa_context_get_source_info_by_name(audio->context, device->name,
                                           source_received, device);
}

static void defaults_received(pa_context *context, const pa_server_info *info, void *data)
{
    IslandAudio *audio = data;
    if (context != audio->context || !audio->defaults_query)
        return;
    finish_operation(&audio->defaults_query);
    /* A topology event during this request makes its names potentially stale. */
    if (audio->defaults_dirty) {
        refresh_defaults(audio);
    } else if (info) {
        audio->retry_ms = FIRST_RETRY_MS;
        select_device(&audio->output, info->default_sink_name);
        select_device(&audio->input, info->default_source_name);
        refresh_device(&audio->output);
        refresh_device(&audio->input);
    } else {
        retry_later(audio);
    }
}

static void refresh_defaults(IslandAudio *audio)
{
    audio->defaults_dirty = TRUE;
    if (!can_query(audio) || audio->defaults_query)
        return;
    if (audio->spectrum_enabled) {
        reset_spectrum_target(audio);
        audio->output.dirty = TRUE;
    }
    /* Device replies requested before this check may describe a prior default. */
    Device *devices[] = {&audio->output, &audio->input};
    for (gsize i = 0; i < G_N_ELEMENTS(devices); i++) {
        if (devices[i]->query) {
            cancel_operation(&devices[i]->query);
            devices[i]->dirty = TRUE;
        }
    }
    audio->defaults_dirty = FALSE;
    audio->defaults_query = pa_context_get_server_info(audio->context, defaults_received, audio);
    if (!audio->defaults_query)
        retry_later(audio);
}

static void server_event(pa_context *context, pa_subscription_event_type_t event,
                         uint32_t index, void *data)
{
    IslandAudio *audio = data;
    if (context != audio->context || !can_query(audio))
        return;

    Device *device;
    switch (event & PA_SUBSCRIPTION_EVENT_FACILITY_MASK) {
    case PA_SUBSCRIPTION_EVENT_SERVER:
        refresh_defaults(audio);
        return;
    case PA_SUBSCRIPTION_EVENT_SINK:
        device = &audio->output;
        break;
    case PA_SUBSCRIPTION_EVENT_SOURCE:
        device = &audio->input;
        break;
    default:
        return;
    }

    gboolean selected = device->state.present && device->state.index == index;
    switch (event & PA_SUBSCRIPTION_EVENT_TYPE_MASK) {
    case PA_SUBSCRIPTION_EVENT_REMOVE:
        if (selected)
            forget_device_state(device);
        /* Fall through: a topology change may change the server's default. */
        G_GNUC_FALLTHROUGH;
    case PA_SUBSCRIPTION_EVENT_NEW:
        refresh_defaults(audio);
        break;
    case PA_SUBSCRIPTION_EVENT_CHANGE:
        if (device->name && (selected || !device->state.present)) {
            device->dirty = TRUE;
            refresh_device(device);
        }
        break;
    }
}

static void subscribed(pa_context *context, int success, void *data)
{
    IslandAudio *audio = data;
    if (context != audio->context || !audio->subscription)
        return;
    finish_operation(&audio->subscription);
    if (success) {
        audio->subscribed = TRUE;
        refresh_defaults(audio);
    } else {
        retry_later(audio);
    }
}

static void context_changed(pa_context *context, void *data)
{
    IslandAudio *audio = data;
    if (context != audio->context)
        return;
    switch (pa_context_get_state(context)) {
    case PA_CONTEXT_READY:
        pa_context_set_subscribe_callback(context, server_event, audio);
        audio->subscription = pa_context_subscribe(context,
            PA_SUBSCRIPTION_MASK_SERVER | PA_SUBSCRIPTION_MASK_SINK |
            PA_SUBSCRIPTION_MASK_SOURCE, subscribed, audio);
        if (!audio->subscription)
            retry_later(audio);
        break;
    case PA_CONTEXT_FAILED:
    case PA_CONTEXT_TERMINATED:
        retry_later(audio);
        break;
    default:
        break;
    }
}

static gboolean reconnect(gpointer data)
{
    IslandAudio *audio = data;
    audio->retry_source = 0;
    destroy_context(audio);
    audio->context = pa_context_new(pa_glib_mainloop_get_api(audio->loop), "Orbit");
    if (audio->context) {
        pa_context_set_state_callback(audio->context, context_changed, audio);
        if (pa_context_connect(audio->context, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) >= 0)
            return G_SOURCE_REMOVE;
    }
    retry_later(audio);
    return G_SOURCE_REMOVE;
}

IslandAudio *island_audio_new(void)
{
    IslandAudio *audio = g_new0(IslandAudio, 1);
    audio->output = (Device){.audio = audio, .output = TRUE};
    audio->input.audio = audio;
    audio->retry_ms = FIRST_RETRY_MS;
    audio->loop = pa_glib_mainloop_new(g_main_context_default());
    if (audio->loop)
        reconnect(audio);
    return audio;
}

void island_audio_free(IslandAudio *audio)
{
    if (!audio)
        return;
    if (audio->retry_source)
        g_source_remove(audio->retry_source);
    destroy_context(audio);
    g_clear_pointer(&audio->spectrum, island_spectrum_free);
    g_clear_pointer(&audio->loop, pa_glib_mainloop_free);
    g_free(audio);
}

IslandAudioSnapshot island_audio_snapshot(const IslandAudio *audio)
{
    if (!audio)
        return (IslandAudioSnapshot){0};
    const DeviceState *output = &audio->output.state;
    const DeviceState *input = &audio->input.state;
    pa_volume_t level = normalized_volume(output);
    pa_volume_t mic = normalized_volume(input);
    IslandAudioSnapshot snapshot = {
        .has_output = output->present && level != PA_VOLUME_INVALID,
        .has_input = input->present,
        .has_input_volume = input->present && mic != PA_VOLUME_INVALID,
        .input_volume = mic == PA_VOLUME_INVALID ? 0 : (double)mic / PA_VOLUME_NORM,
        .output_muted = output->muted, .input_muted = input->muted,
        .output_volume = level == PA_VOLUME_INVALID ? 0 : (double)level / PA_VOLUME_NORM,
        .output_revision = audio->output.revision,
        .input_mute_revision = audio->input.revision,
        .output_route = audio->output.route,
        .input_route = audio->input.route,
        .spectrum_available = audio->spectrum_available,
    };
    if (snapshot.spectrum_available)
        island_spectrum_read(audio->spectrum, snapshot.spectrum);
    return snapshot;
}

void island_audio_set_spectrum_enabled(IslandAudio *audio, gboolean enabled)
{
    enabled = !!enabled;
    if (!audio || audio->spectrum_enabled == enabled)
        return;
    audio->spectrum_enabled = enabled;
    if (enabled) {
        audio->spectrum = island_spectrum_new(SPECTRUM_RATE);
        refresh_spectrum(audio);
    } else {
        reset_spectrum_target(audio);
        g_clear_pointer(&audio->spectrum, island_spectrum_free);
    }
}

static gboolean can_write(const Device *device)
{
    return device->name && device->state.present &&
           !checking_defaults(device->audio) && can_query(device->audio);
}

static void refresh_after_write(pa_context *context, Device *device, pa_operation **slot)
{
    if (context == device->audio->context && *slot) {
        finish_operation(slot);
        device->dirty = TRUE;
        refresh_device(device);
    }
}

static void volume_written(pa_context *context, int success, void *data)
{
    Device *device = data;
    if (!success && context == device->audio->context && device->volume_write)
        device->volume_confirm_until = 0;
    refresh_after_write(context, device, &device->volume_write);
}

static void mute_written(pa_context *context, int success, void *data)
{
    (void)success;
    Device *device = data;
    refresh_after_write(context, device, &device->mute_write);
}

void island_audio_set_volume(IslandAudio *audio, double fraction)
{
    if (!audio || !isfinite(fraction) || !can_write(&audio->output))
        return;
    Device *output = &audio->output;
    pa_cvolume volume = output->state.volume;
    if (!pa_cvolume_valid(&volume))
        return;
    pa_volume_t target = (pa_volume_t)(CLAMP(fraction, 0.0, 1.0) * PA_VOLUME_NORM + 0.5);
    if (!pa_cvolume_scale(&volume, target))
        return;
    cancel_operation(&output->volume_write);
    output->volume_write = pa_context_set_sink_volume_by_index(audio->context,
        output->state.index, &volume, volume_written, output);
    output->volume_target = target;
    output->volume_confirm_until = output->volume_write
        ? g_get_monotonic_time() + VOLUME_CONFIRM_US : 0;
}

void island_audio_adjust_volume(IslandAudio *audio, double delta)
{
    if (!audio || !isfinite(delta) || delta == 0 || !can_write(&audio->output))
        return;
    Device *output = &audio->output;
    const pa_volume_t current = normalized_volume(&output->state);
    if (current == PA_VOLUME_INVALID)
        return;
    /* Wheel events can arrive before the last write is reflected by the server. */
    const pa_volume_t base = g_get_monotonic_time() < output->volume_confirm_until
        ? output->volume_target : current;
    if ((base >= PA_VOLUME_NORM && delta > 0) || (base == 0 && delta < 0))
        return;
    island_audio_set_volume(audio, (double)base / PA_VOLUME_NORM + delta);
}

static void toggle_mute(Device *device)
{
    if (!can_write(device) || device->mute_write)
        return;
    pa_context *context = device->audio->context;
    guint32 index = device->state.index;
    gboolean mute = !device->state.muted;
    device->mute_write = device->output ?
        pa_context_set_sink_mute_by_index(context, index, mute, mute_written, device) :
        pa_context_set_source_mute_by_index(context, index, mute, mute_written, device);
}

void island_audio_toggle_output_mute(IslandAudio *audio)
{
    if (audio)
        toggle_mute(&audio->output);
}

void island_audio_toggle_input_mute(IslandAudio *audio)
{
    if (audio)
        toggle_mute(&audio->input);
}
