/* Unit tests for features.c: each test encodes a piece of signal-processing
 * theory with a known closed-form answer. */
#include <math.h>
#include <string.h>

#include "vs/features.h"
#include "vs/siggen.h"
#include "vtest.h"

#define PI 3.14159265358979323846
static float x[VS_WINDOW_LEN];
static float scratch[2 * VS_WINDOW_LEN];

static void test_fft_impulse_is_flat(void)
{
    float re[16] = {1.0f}, im[16] = {0};
    CHECK(vs_fft_radix2(re, im, 16) == 0);
    for (int k = 0; k < 16; ++k) {
        CHECK_NEAR(re[k], 1.0, 1e-6);
        CHECK_NEAR(im[k], 0.0, 1e-6);
    }
}

static void test_fft_cosine_lands_in_its_bin(void)
{
    enum { N = 64, K = 5 };
    float re[N], im[N];
    for (int i = 0; i < N; ++i) {
        re[i] = (float)cos(2 * PI * K * i / N);
        im[i] = 0.0f;
    }
    CHECK(vs_fft_radix2(re, im, N) == 0);
    for (int k = 0; k < N; ++k) {
        const double mag = hypot(re[k], im[k]);
        CHECK_NEAR(mag, (k == K || k == N - K) ? N / 2.0 : 0.0, 1e-3);
    }
}

static void test_fft_rejects_non_power_of_two(void)
{
    float re[12] = {0}, im[12] = {0};
    CHECK(vs_fft_radix2(re, im, 12) == -1);
    CHECK(vs_fft_radix2(re, im, 1) == -1);
    CHECK(vs_fft_radix2(NULL, im, 8) == -1);
}

static void test_pure_sine_moments(void)
{
    /* 10 full cycles in the window, amplitude 0.5 g, on top of 1 g gravity.
     * Theory: RMS = A/sqrt(2), crest = sqrt(2), excess kurtosis = -1.5. */
    const double A = 0.5;
    for (int i = 0; i < (int)VS_WINDOW_LEN; ++i) {
        x[i] = (float)(1.0 + A * sin(2 * PI * 10.0 * i / VS_WINDOW_LEN));
    }
    vs_features_t f;
    CHECK(vs_features_compute(x, scratch, &f) == 0);
    CHECK_NEAR(f.v[VS_F_RMS], A / sqrt(2.0), 1e-4);
    CHECK_NEAR(f.v[VS_F_CREST], sqrt(2.0), 1e-3);
    CHECK_NEAR(f.v[VS_F_KURTOSIS], -1.5, 1e-3);
    CHECK_NEAR(f.v[VS_F_SKEWNESS], 0.0, 1e-3);
    /* Bin 10 (39 Hz) belongs to band 0; the Hann window leaks only into
     * neighbouring bins, which are in the same band. */
    CHECK(f.v[VS_F_BAND0] > 0.99f);
    double sum = 0;
    for (int b = 0; b < 4; ++b) sum += f.v[VS_F_BAND0 + b];
    CHECK_NEAR(sum, 1.0, 1e-5);
}

static void test_high_frequency_goes_to_band3(void)
{
    for (int i = 0; i < (int)VS_WINDOW_LEN; ++i) {
        x[i] = (float)(0.2 * sin(2 * PI * 96.0 * i / VS_WINDOW_LEN)); /* 375 Hz */
    }
    vs_features_t f;
    CHECK(vs_features_compute(x, scratch, &f) == 0);
    CHECK(f.v[VS_F_BAND3] > 0.99f);
}

static void test_flat_signal_is_safe(void)
{
    for (int i = 0; i < (int)VS_WINDOW_LEN; ++i) x[i] = 1.0f;
    vs_features_t f;
    CHECK(vs_features_compute(x, scratch, &f) == 0);
    CHECK_NEAR(f.v[VS_F_RMS], 0.0, 1e-9);
    for (int i = 0; i < VS_NUM_FEATURES; ++i) CHECK(isfinite(f.v[i]));
}

static void test_gaussian_noise_has_zero_excess_kurtosis(void)
{
    vs_siggen_t g;
    vs_siggen_init(&g, 1234u);
    vs_machine_t m = {.shaft_hz = 25, .a1 = 0, .a2 = 0, .noise_sd = 0.05f};
    double k = 0, s = 0;
    const int reps = 40;
    for (int r = 0; r < reps; ++r) {
        vs_siggen_fill(&g, &m, x, VS_WINDOW_LEN, VS_SAMPLE_RATE_HZ);
        vs_features_t f;
        vs_features_compute(x, scratch, &f);
        k += f.v[VS_F_KURTOSIS];
        s += f.v[VS_F_SKEWNESS];
    }
    CHECK_NEAR(k / reps, 0.0, 0.2);
    CHECK_NEAR(s / reps, 0.0, 0.1);
}

static void test_bearing_impacts_raise_kurtosis_and_band3(void)
{
    vs_siggen_t g;
    vs_features_t healthy, faulty;
    vs_machine_t m = {.shaft_hz = 30, .a1 = 0.04f, .a2 = 0.008f, .noise_sd = 0.02f};
    vs_siggen_init(&g, 99u);
    vs_siggen_fill(&g, &m, x, VS_WINDOW_LEN, VS_SAMPLE_RATE_HZ);
    vs_features_compute(x, scratch, &healthy);
    m.fault = VS_FAULT_BEARING_OUTER;
    m.severity = 0.6f;
    vs_siggen_fill(&g, &m, x, VS_WINDOW_LEN, VS_SAMPLE_RATE_HZ);
    vs_features_compute(x, scratch, &faulty);
    CHECK(faulty.v[VS_F_KURTOSIS] > healthy.v[VS_F_KURTOSIS] + 1.0f);
    CHECK(faulty.v[VS_F_CREST] > healthy.v[VS_F_CREST]);
    /* White noise alone puts ~1/6 of the AC energy in band 3 (it spans half the
     * bins but competes with the strong 1x tone); ringing impacts at 380 Hz
     * must make band 3 dominant. */
    CHECK(faulty.v[VS_F_BAND3] > 3.0f * healthy.v[VS_F_BAND3]);
    CHECK(faulty.v[VS_F_BAND3] > 0.5f);
}

static void test_null_arguments(void)
{
    vs_features_t f;
    CHECK(vs_features_compute(NULL, scratch, &f) == -1);
    CHECK(vs_features_compute(x, NULL, &f) == -1);
    CHECK(vs_features_compute(x, scratch, NULL) == -1);
    CHECK(strcmp(vs_feature_name(VS_F_KURTOSIS), "kurtosis") == 0);
    CHECK(strcmp(vs_feature_name((vs_feature_index_t)99), "?") == 0);
}

int main(void)
{
    RUN(test_fft_impulse_is_flat);
    RUN(test_fft_cosine_lands_in_its_bin);
    RUN(test_fft_rejects_non_power_of_two);
    RUN(test_pure_sine_moments);
    RUN(test_high_frequency_goes_to_band3);
    RUN(test_flat_signal_is_safe);
    RUN(test_gaussian_noise_has_zero_excess_kurtosis);
    RUN(test_bearing_impacts_raise_kurtosis_and_band3);
    RUN(test_null_arguments);
    return vtest_summary();
}
