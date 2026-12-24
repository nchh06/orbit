#ifndef ISLAND_SPECTRUM_H
#define ISLAND_SPECTRUM_H

#include <stddef.h>

enum { ISLAND_SPECTRUM_BANDS = 24 };

typedef struct IslandSpectrum IslandSpectrum;

/* Stereo interleaved float PCM. No capture, I/O, or worker threads. */
IslandSpectrum *island_spectrum_new(unsigned sample_rate);
void island_spectrum_free(IslandSpectrum *spectrum);
void island_spectrum_reset(IslandSpectrum *spectrum);
/* NULL samples advance time as silence. */
void island_spectrum_push(IslandSpectrum *spectrum, const float *pcm, size_t frames);
void island_spectrum_read(const IslandSpectrum *spectrum,
                          float levels[ISLAND_SPECTRUM_BANDS]);

#endif
