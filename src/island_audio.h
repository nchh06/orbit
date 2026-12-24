#ifndef ISLAND_AUDIO_H
#define ISLAND_AUDIO_H

#include <glib.h>

#include "island_spectrum.h"

typedef struct IslandAudio IslandAudio;

typedef struct {
    gboolean has_output, has_input;
    gboolean output_muted, input_muted;
    double output_volume; /* 1.0 is normal volume; an existing amplified level may exceed it. */
    gboolean has_input_volume;
    double input_volume;
    guint64 output_revision, input_mute_revision;
    guint64 output_route, input_route;
    gboolean spectrum_available;
    float spectrum[ISLAND_SPECTRUM_BANDS];
} IslandAudioSnapshot;

/* All calls run on the default GLib main context. */
IslandAudio *island_audio_new(void);
void island_audio_free(IslandAudio *audio);
/* One-shot PulseAudio/PipeWire playback metadata query. No audio capture. */
typedef void (*IslandStreamFunc)(guint32 pid, const char *app, const char *name, gpointer data);
void island_audio_query_streams(IslandAudio *audio, IslandStreamFunc visit, gpointer data);
void island_audio_cancel_streams(IslandAudio *audio);
IslandAudioSnapshot island_audio_snapshot(const IslandAudio *audio);

/* Controls affect only the default device reported by the audio server. */
void island_audio_set_volume(IslandAudio *audio, double fraction);
void island_audio_adjust_volume(IslandAudio *audio, double delta);
void island_audio_toggle_output_mute(IslandAudio *audio);
void island_audio_toggle_input_mute(IslandAudio *audio);

/* Optional: reads only the verified monitor of the default playback sink. */
void island_audio_set_spectrum_enabled(IslandAudio *audio, gboolean enabled);

#endif
