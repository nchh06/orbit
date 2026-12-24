#include "island_spectrum.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { RATE = 48000, TEST_FRAMES = 12288 };

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static void tone(float *pcm, size_t frames, unsigned rate, double hz, float right)
{
    double step = 2.0 * acos(-1.0) * hz / rate;
    for (size_t i = 0; i < frames; i++) {
        float sample = (float)(0.6 * sin(step * i));
        pcm[2 * i] = sample;
        pcm[2 * i + 1] = sample * right;
    }
}

static unsigned peak_band(const float levels[ISLAND_SPECTRUM_BANDS])
{
    unsigned peak = 0;
    for (unsigned i = 0; i < ISLAND_SPECTRUM_BANDS; i++) {
        CHECK(isfinite(levels[i]));
        CHECK(levels[i] >= 0.0f && levels[i] <= 1.0f);
        if (levels[i] > levels[peak])
            peak = i;
    }
    return peak;
}

static void check_zero(const IslandSpectrum *spectrum)
{
    float levels[ISLAND_SPECTRUM_BANDS];
    island_spectrum_read(spectrum, levels);
    for (unsigned i = 0; i < ISLAND_SPECTRUM_BANDS; i++)
        CHECK(levels[i] == 0);
}

static float push_tone(IslandSpectrum *spectrum, float *pcm, unsigned rate,
                       double hz, float right, unsigned expected_band,
                       float levels[ISLAND_SPECTRUM_BANDS])
{
    island_spectrum_reset(spectrum);
    tone(pcm, TEST_FRAMES, rate, hz, right);
    island_spectrum_push(spectrum, pcm, TEST_FRAMES);
    island_spectrum_read(spectrum, levels);
    CHECK(peak_band(levels) == expected_band);
    CHECK(levels[expected_band] > 0.85f);
    return levels[expected_band];
}

static void test_bands_and_stereo(float *pcm)
{
    IslandSpectrum *spectrum = island_spectrum_new(RATE);
    CHECK(spectrum != NULL);
    float low[ISLAND_SPECTRUM_BANDS], high[ISLAND_SPECTRUM_BANDS];
    float anti[ISLAND_SPECTRUM_BANDS];
    float low_peak = push_tone(spectrum, pcm, RATE, 375, 1, 8, low);
    float high_peak = push_tone(spectrum, pcm, RATE, 7500, 1, 20, high);
    CHECK(low[20] < 0.10f);
    CHECK(high[8] < 0.10f);
    CHECK(fabsf(low_peak - high_peak) < 0.02f);

    push_tone(spectrum, pcm, RATE, 375, -1, 8, anti);
    for (unsigned i = 0; i < ISLAND_SPECTRUM_BANDS; i++)
        CHECK(fabsf(low[i] - anti[i]) < 1e-5f);
    island_spectrum_free(spectrum);

    spectrum = island_spectrum_new(16000);
    CHECK(spectrum != NULL);
    push_tone(spectrum, pcm, 16000, 7200, 1, 23, high);
    island_spectrum_free(spectrum);
}

static void test_decay_and_reset(float *pcm)
{
    IslandSpectrum *spectrum = island_spectrum_new(RATE);
    CHECK(spectrum != NULL);
    check_zero(spectrum);

    float levels[ISLAND_SPECTRUM_BANDS];
    tone(pcm, TEST_FRAMES, RATE, 375, 1);
    island_spectrum_push(spectrum, pcm, 4095);
    check_zero(spectrum);
    island_spectrum_push(spectrum, pcm + 2 * 4095, 1);
    island_spectrum_read(spectrum, levels);
    float first = levels[8];
    CHECK(first > 0.40f);
    island_spectrum_push(spectrum, pcm + 2 * 4096, TEST_FRAMES - 4096);
    island_spectrum_read(spectrum, levels);
    float steady = levels[8];
    CHECK(steady > first && steady > 0.85f);

    island_spectrum_push(spectrum, NULL, 4096);
    island_spectrum_read(spectrum, levels);
    float decaying = levels[8];
    CHECK(decaying > 0.1f && decaying < steady);
    island_spectrum_push(spectrum, NULL, 1024);
    island_spectrum_read(spectrum, levels);
    CHECK(levels[8] > 0 && levels[8] < decaying);
    CHECK(decaying - levels[8] < first);
    island_spectrum_push(spectrum, NULL, 2 * RATE);
    check_zero(spectrum);

    island_spectrum_push(spectrum, pcm, TEST_FRAMES);
    island_spectrum_read(spectrum, levels);
    CHECK(levels[8] > 0.85f);
    island_spectrum_reset(spectrum);
    check_zero(spectrum);
    island_spectrum_push(spectrum, NULL, 8192);
    check_zero(spectrum);
    island_spectrum_free(spectrum);
}

static void test_chunks_and_sanitizing(float *pcm)
{
    IslandSpectrum *whole = island_spectrum_new(RATE);
    IslandSpectrum *chunked = island_spectrum_new(RATE);
    CHECK(whole && chunked);
    tone(pcm, TEST_FRAMES, RATE, 1500, 1);
    pcm[331] = NAN;
    pcm[884] = -INFINITY;
    pcm[2048] = INFINITY;
    pcm[7833] = 12.0f;
    pcm[9033] = -8.0f;

    island_spectrum_push(whole, pcm, TEST_FRAMES);
    float first[ISLAND_SPECTRUM_BANDS], second[ISLAND_SPECTRUM_BANDS];
    island_spectrum_read(whole, first);
    CHECK(first[peak_band(first)] > 0.85f);

    pcm[331] = pcm[884] = pcm[2048] = 0.0f;
    pcm[7833] = 1.0f;
    pcm[9033] = -1.0f;
    for (size_t start = 0; start < TEST_FRAMES;) {
        size_t frames = 1 + (start * 17 + 137) % 1203;
        if (frames > TEST_FRAMES - start)
            frames = TEST_FRAMES - start;
        island_spectrum_push(chunked, pcm + 2 * start, frames);
        start += frames;
    }
    island_spectrum_read(chunked, second);
    for (unsigned i = 0; i < ISLAND_SPECTRUM_BANDS; i++)
        CHECK(fabsf(first[i] - second[i]) < 1e-6f);

    island_spectrum_free(whole);
    island_spectrum_free(chunked);
}

int main(void)
{
    CHECK(island_spectrum_new(0) == NULL);
    CHECK(island_spectrum_new(192000) == NULL);
    float *pcm = malloc(sizeof *pcm * TEST_FRAMES * 2);
    CHECK(pcm != NULL);
    test_bands_and_stereo(pcm);
    puts("PASS bands, Nyquist, stereo anti-phase");
    test_decay_and_reset(pcm);
    puts("PASS attack, decay, silence, reset");
    test_chunks_and_sanitizing(pcm);
    puts("PASS chunk boundaries and sample sanitization");
    free(pcm);
    return EXIT_SUCCESS;
}
