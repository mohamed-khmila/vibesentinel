/**
 * @file features.c
 * @brief Implementation of the window feature extractor.
 *
 * Design notes
 * ------------
 * - Moments are computed in two passes (mean first, then central moments).
 *   A one-pass formula is tempting but suffers catastrophic cancellation in
 *   single precision when the sensor has a large DC offset (gravity = 1 g).
 * - The mean is removed before the FFT, so band energies describe vibration,
 *   not the orientation of the sensor.
 * - Band energies are reported as *fractions* of total AC energy. This makes
 *   them independent of the overall level, which is already captured by RMS,
 *   and keeps the autoencoder inputs well conditioned.
 */
#include "vs/features.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Band edges in FFT bins. With fs = 1000 Hz and N = 256 a bin is 3.906 Hz.
 *   band 0:   bins 1..15   ->   ~4 ..  59 Hz  (unbalance, misalignment, 1x/2x)
 *   band 1:   bins 16..31  ->  ~62 .. 121 Hz  (looseness, harmonics)
 *   band 2:   bins 32..63  -> ~125 .. 246 Hz  (gear mesh, blade pass)
 *   band 3:   bins 64..127 -> ~250 .. 496 Hz  (bearing defect resonances)
 * Bin 0 (DC) is excluded, bin N/2 (Nyquist) is ignored. */
static const uint16_t k_band_lo[VS_NUM_BANDS] = {1u, 16u, 32u, 64u};
static const uint16_t k_band_hi[VS_NUM_BANDS] = {15u, 31u, 63u, 127u};

static const char *const k_names[VS_NUM_FEATURES] = {
    "rms", "crest", "kurtosis", "skewness", "band0", "band1", "band2", "band3",
};

const char *vs_feature_name(vs_feature_index_t idx)
{
    return ((unsigned)idx < VS_NUM_FEATURES) ? k_names[idx] : "?";
}

static int is_pow2(size_t n) { return n >= 2u && (n & (n - 1u)) == 0u; }

int vs_fft_radix2(float *re, float *im, size_t n)
{
    if (re == NULL || im == NULL || !is_pow2(n)) {
        return -1;
    }

    /* Bit-reversal permutation. */
    for (size_t i = 1u, j = 0u; i < n; ++i) {
        size_t bit = n >> 1u;
        for (; (j & bit) != 0u; bit >>= 1u) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }

    /* Danielson-Lanczos butterflies. The twiddle factor is advanced with a
     * trigonometric recurrence, so sinf/cosf are evaluated once per stage
     * rather than once per butterfly. */
    for (size_t len = 2u; len <= n; len <<= 1u) {
        const float ang = -2.0f * (float)M_PI / (float)len;
        const float wr_step = cosf(ang);
        const float wi_step = sinf(ang);
        for (size_t i = 0u; i < n; i += len) {
            float wr = 1.0f;
            float wi = 0.0f;
            for (size_t k = 0u; k < len / 2u; ++k) {
                const size_t a = i + k;
                const size_t b = a + len / 2u;
                const float tr = re[b] * wr - im[b] * wi;
                const float ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
                const float nwr = wr * wr_step - wi * wi_step;
                wi = wr * wi_step + wi * wr_step;
                wr = nwr;
            }
        }
    }
    return 0;
}

int vs_features_compute(const float *samples, float *scratch, vs_features_t *out)
{
    if (samples == NULL || scratch == NULL || out == NULL) {
        return -1;
    }
    const size_t n = VS_WINDOW_LEN;
    memset(out, 0, sizeof(*out));

    /* Pass 1: mean (DC offset, typically gravity). */
    double sum = 0.0;
    for (size_t i = 0u; i < n; ++i) {
        sum += samples[i];
    }
    const float mean = (float)(sum / (double)n);

    /* Pass 2: central moments and peak. Accumulate in double: on the ESP32
     * this costs a few microseconds and removes any doubt about precision. */
    double m2 = 0.0, m3 = 0.0, m4 = 0.0;
    float peak = 0.0f;
    for (size_t i = 0u; i < n; ++i) {
        const double d = (double)samples[i] - (double)mean;
        const double d2 = d * d;
        m2 += d2;
        m3 += d2 * d;
        m4 += d2 * d2;
        const float ad = fabsf((float)d);
        if (ad > peak) {
            peak = ad;
        }
    }
    m2 /= (double)n;
    m3 /= (double)n;
    m4 /= (double)n;

    const float rms = (float)sqrt(m2);
    out->v[VS_F_RMS] = rms;

    /* Guard against a perfectly flat signal (sensor unplugged, saturation).
     * Shape features are undefined there; report neutral values. */
    if (m2 < 1e-12) {
        out->v[VS_F_CREST] = 0.0f;
        out->v[VS_F_KURTOSIS] = 0.0f;
        out->v[VS_F_SKEWNESS] = 0.0f;
        return 0;
    }
    out->v[VS_F_CREST] = peak / rms;
    out->v[VS_F_KURTOSIS] = (float)(m4 / (m2 * m2) - 3.0);
    out->v[VS_F_SKEWNESS] = (float)(m3 / (m2 * sqrt(m2)));

    /* Spectrum of the AC component with a Hann window to limit leakage. */
    float *re = scratch;
    float *im = scratch + n;
    for (size_t i = 0u; i < n; ++i) {
        const float w = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * (float)i / (float)(n - 1u));
        re[i] = (samples[i] - mean) * w;
        im[i] = 0.0f;
    }
    (void)vs_fft_radix2(re, im, n);

    double band[VS_NUM_BANDS] = {0};
    double total = 0.0;
    for (size_t b = 0u; b < VS_NUM_BANDS; ++b) {
        for (size_t k = k_band_lo[b]; k <= k_band_hi[b]; ++k) {
            const double p = (double)re[k] * re[k] + (double)im[k] * im[k];
            band[b] += p;
        }
        total += band[b];
    }
    for (size_t b = 0u; b < VS_NUM_BANDS; ++b) {
        out->v[VS_F_BAND0 + b] = (total > 0.0) ? (float)(band[b] / total) : 0.0f;
    }
    return 0;
}
