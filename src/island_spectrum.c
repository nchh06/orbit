#include "island_spectrum.h"

#include <fftw3.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { CHANNELS = 2, WINDOW_FRAMES = 4096, HOP_FRAMES = 1024,
       FFT_BINS = WINDOW_FRAMES / 2 + 1 };

typedef struct {
    unsigned first, end;
} Band;

struct IslandSpectrum {
    float ring[CHANNELS][WINDOW_FRAMES];
    float window[WINDOW_FRAMES];
    float levels[ISLAND_SPECTRUM_BANDS];
    Band bands[ISLAND_SPECTRUM_BANDS];
    unsigned write_at, until_fft;
    double power_scale, attack, release;
    float *fft_input;
    fftwf_complex *fft_output;
    fftwf_plan plan;
};

static void configure_bands(IslandSpectrum *spectrum, unsigned sample_rate)
{
    const double hz_per_bin = (double)sample_rate / WINDOW_FRAMES;
    const double high = fmin(16000.0, sample_rate * 0.5);
    double low_bin = 45.0 / hz_per_bin;
    for (unsigned band = 0; band < ISLAND_SPECTRUM_BANDS; band++) {
        double high_bin = (band + 1 == ISLAND_SPECTRUM_BANDS ? high :
            45.0 * pow(high / 45.0, (band + 1.0) / ISLAND_SPECTRUM_BANDS)) / hz_per_bin;
        unsigned first = (unsigned)ceil(low_bin);
        unsigned end = band + 1 == ISLAND_SPECTRUM_BANDS ?
                       (unsigned)high_bin + 1 : (unsigned)ceil(high_bin);
        if (first == end) {
            /* At high sample rates the lowest bands may be narrower than one bin. */
            first = (unsigned)(sqrt(low_bin * high_bin) + 0.5);
            if (!first)
                first = 1;
            end = first + 1;
        }
        spectrum->bands[band] = (Band){first, end};
        low_bin = high_bin;
    }
}

IslandSpectrum *island_spectrum_new(unsigned sample_rate)
{
    if (sample_rate < 8000 || sample_rate > 96000)
        return NULL;
    IslandSpectrum *spectrum = calloc(1, sizeof *spectrum);
    if (!spectrum)
        return NULL;
    spectrum->fft_input = fftwf_alloc_real(CHANNELS * WINDOW_FRAMES);
    spectrum->fft_output = fftwf_alloc_complex(CHANNELS * FFT_BINS);
    if (!spectrum->fft_input || !spectrum->fft_output) {
        island_spectrum_free(spectrum);
        return NULL;
    }
    int n = WINDOW_FRAMES;
    spectrum->plan = fftwf_plan_many_dft_r2c(1, &n, CHANNELS,
        spectrum->fft_input, NULL, 1, WINDOW_FRAMES,
        spectrum->fft_output, NULL, 1, FFT_BINS, FFTW_ESTIMATE);
    if (!spectrum->plan) {
        island_spectrum_free(spectrum);
        return NULL;
    }

    double window_energy = 0;
    const double radians = 2 * acos(-1.0) / WINDOW_FRAMES;
    for (unsigned i = 0; i < WINDOW_FRAMES; i++) {
        float weight = (float)(0.5 - 0.5 * cos(radians * i));
        spectrum->window[i] = weight;
        window_energy += (double)weight * weight;
    }
    /* One-sided band power, scaled to sine amplitude squared and averaged in stereo. */
    spectrum->power_scale = 2.0 / (CHANNELS * WINDOW_FRAMES * window_energy);
    double hop_seconds = (double)HOP_FRAMES / sample_rate;
    spectrum->attack = -expm1(-hop_seconds / 0.025);
    spectrum->release = -expm1(-hop_seconds / 0.180);
    configure_bands(spectrum, sample_rate);
    island_spectrum_reset(spectrum);
    return spectrum;
}

void island_spectrum_free(IslandSpectrum *spectrum)
{
    if (!spectrum)
        return;
    if (spectrum->plan)
        fftwf_destroy_plan(spectrum->plan);
    fftwf_free(spectrum->fft_input);
    fftwf_free(spectrum->fft_output);
    free(spectrum);
}

void island_spectrum_reset(IslandSpectrum *spectrum)
{
    if (!spectrum)
        return;
    /* All old ring samples will be overwritten before the next FFT. */
    spectrum->write_at = 0;
    spectrum->until_fft = WINDOW_FRAMES;
    memset(spectrum->levels, 0, sizeof spectrum->levels);
}

static double bin_power(const IslandSpectrum *spectrum, unsigned bin)
{
    double power = 0;
    for (unsigned ch = 0; ch < CHANNELS; ch++) {
        double real = spectrum->fft_output[ch * FFT_BINS + bin][0];
        double imag = spectrum->fft_output[ch * FFT_BINS + bin][1];
        power += real * real + imag * imag;
    }
    return bin == FFT_BINS - 1 ? power : 2.0 * power;
}

static void analyze(IslandSpectrum *spectrum)
{
    unsigned at = spectrum->write_at; /* The next write points to the oldest frame. */
    for (unsigned i = 0; i < WINDOW_FRAMES; i++) {
        for (unsigned ch = 0; ch < CHANNELS; ch++)
            spectrum->fft_input[ch * WINDOW_FRAMES + i] =
                spectrum->ring[ch][at] * spectrum->window[i];
        if (++at == WINDOW_FRAMES)
            at = 0;
    }
    fftwf_execute(spectrum->plan);
    for (unsigned band = 0; band < ISLAND_SPECTRUM_BANDS; band++) {
        double power = 0;
        Band bins = spectrum->bands[band];
        for (unsigned bin = bins.first; bin < bins.end; bin++)
            power += bin_power(spectrum, bin);
        power *= spectrum->power_scale;
        /* Map -60 dBFS through 0 dBFS to the display range, with a fixed floor. */
        double target = power > 1e-6 ? fmin(1.0, 1.0 + log10(power) / 6.0) : 0.0;
        double current = spectrum->levels[band];
        double alpha = target > current ? spectrum->attack : spectrum->release;
        double level = current + alpha * (target - current);
        spectrum->levels[band] = level < 1e-4 ? 0.0f : (float)level;
    }
}

static float sanitize(float sample)
{
    if (!isfinite(sample))
        return 0;
    return sample < -1.0f ? -1.0f : sample > 1.0f ? 1.0f : sample;
}

void island_spectrum_push(IslandSpectrum *spectrum, const float *pcm, size_t frames)
{
    if (!spectrum)
        return;
    for (size_t frame = 0; frame < frames; frame++) {
        unsigned at = spectrum->write_at;
        for (unsigned ch = 0; ch < CHANNELS; ch++)
            spectrum->ring[ch][at] = pcm ? sanitize(pcm[ch]) : 0.0f;
        if (pcm)
            pcm += CHANNELS;
        spectrum->write_at = at + 1 == WINDOW_FRAMES ? 0 : at + 1;
        if (--spectrum->until_fft == 0) {
            analyze(spectrum);
            spectrum->until_fft = HOP_FRAMES;
        }
    }
}

void island_spectrum_read(const IslandSpectrum *spectrum, float levels[ISLAND_SPECTRUM_BANDS])
{
    if (!levels)
        return;
    if (spectrum)
        memcpy(levels, spectrum->levels, sizeof spectrum->levels);
    else
        memset(levels, 0, ISLAND_SPECTRUM_BANDS * sizeof *levels);
}
