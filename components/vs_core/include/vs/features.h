/**
 * @file features.h
 * @brief Time- and frequency-domain vibration features computed on one window.
 *
 * A rotating machine "speaks" through its vibration. A healthy bearing produces
 * a low, smooth, roughly Gaussian signal; a pitted outer race produces short,
 * sharp impacts that raise the kurtosis and crest factor long before the RMS
 * level changes; an unbalanced shaft pushes energy into the low band at the
 * rotation frequency. The eight features below are the classic condition
 * monitoring "vocabulary" and are cheap enough to compute on a microcontroller
 * in well under a millisecond for a 256-sample window.
 *
 * This module is hardware independent: it takes a buffer of samples (in g)
 * and returns a fixed-size feature vector. It is unit tested on the host.
 */
#ifndef VS_FEATURES_H
#define VS_FEATURES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Number of samples per analysis window. Must be a power of two (FFT). */
#define VS_WINDOW_LEN 256u

/** Sampling frequency in Hz assumed by the band edges below. */
#define VS_SAMPLE_RATE_HZ 1000u

/** Number of spectral bands; edges are defined in features.c. */
#define VS_NUM_BANDS 4u

/** Index of each feature inside vs_features_t::v. */
typedef enum {
    VS_F_RMS = 0,      /**< Root mean square of the AC component (g).        */
    VS_F_CREST,        /**< Peak / RMS: sensitive to isolated impacts.        */
    VS_F_KURTOSIS,     /**< Excess kurtosis: 0 for Gaussian, >0 for spiky.    */
    VS_F_SKEWNESS,     /**< Asymmetry: rubbing or clipping skews the signal. */
    VS_F_BAND0,        /**< Fraction of spectral energy in band 0.           */
    VS_F_BAND1,
    VS_F_BAND2,
    VS_F_BAND3,
    VS_NUM_FEATURES
} vs_feature_index_t;

/** Feature vector for one window. */
typedef struct {
    float v[VS_NUM_FEATURES];
} vs_features_t;

/**
 * @brief Compute the feature vector of one window.
 *
 * @param samples  Input samples (g), length VS_WINDOW_LEN. Not modified.
 * @param scratch  Work area of 2 * VS_WINDOW_LEN floats (FFT real + imag).
 *                 Passing it in keeps the function free of static state and
 *                 stack-hungry locals, which matters on a 4 KB task stack.
 * @param out      Resulting features.
 * @return 0 on success, -1 on invalid arguments.
 */
int vs_features_compute(const float *samples, float *scratch, vs_features_t *out);

/**
 * @brief In-place iterative radix-2 complex FFT.
 * @param re,im  Real and imaginary arrays of length n.
 * @param n      Transform length, power of two, >= 2.
 * @return 0 on success, -1 if n is not a power of two.
 */
int vs_fft_radix2(float *re, float *im, size_t n);

/** Human-readable feature name, for logs and JSON. */
const char *vs_feature_name(vs_feature_index_t idx);

#ifdef __cplusplus
}
#endif

#endif /* VS_FEATURES_H */
