/**
 * @file autoencoder.h
 * @brief Int8-quantized dense autoencoder: the TinyML anomaly detector.
 *
 * Why an autoencoder? In predictive maintenance we almost never have labelled
 * examples of every failure on every machine, but we have plenty of data from
 * healthy operation. An autoencoder is trained to compress and reconstruct
 * *healthy* feature vectors through a narrow bottleneck. When the machine
 * starts to behave in a way it has never seen, for instance a bearing that
 * begins to click, the reconstruction error rises. That error is the
 * anomaly score.
 *
 * Example: a healthy window might standardize to x = [0.1, -0.3, 0.2, ...]
 * and reconstruct to x' = [0.12, -0.25, 0.18, ...], an MSE of ~0.002. A
 * window with bearing impacts has kurtosis 6 standard deviations above the
 * training mean; the bottleneck cannot represent that, x' stays close to the
 * healthy manifold and the MSE jumps to ~5.
 *
 * Quantization scheme (deliberately simple and documented, close to the
 * TensorFlow Lite Micro convention):
 *  - weights: int8, symmetric, one scale per layer        w_real = w_q * s_w
 *  - activations: int8, symmetric, one scale per tensor   a_real = a_q * s_a
 *  - biases: int32 at scale s_in * s_w, so they add straight into the
 *    int32 accumulator
 *  - requantization uses one float multiply per output (the ESP32 has an FPU;
 *    a pure fixed-point multiplier is a drop-in change for Cortex-M0 parts).
 *
 * The weights are produced by tools/train_autoencoder.py and emitted as
 * model_data.c. The Python script runs the *same* integer arithmetic to
 * generate golden test vectors, so host tests prove that C and Python agree.
 */
#ifndef VS_AUTOENCODER_H
#define VS_AUTOENCODER_H

#include <stdint.h>

#include "vs/features.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Upper bound on any layer width; sizes the stack buffers in inference. */
#define VS_AE_MAX_WIDTH 16u
/** Upper bound on the number of layers. */
#define VS_AE_MAX_LAYERS 8u

/** One quantized fully-connected layer. */
typedef struct {
    uint8_t in_dim;
    uint8_t out_dim;
    uint8_t relu;          /**< 1: ReLU activation, 0: linear.               */
    const int8_t *w;       /**< out_dim x in_dim, row-major.                 */
    const int32_t *b;      /**< out_dim biases at scale in_scale * w_scale.  */
    float w_scale;         /**< Real value of one weight LSB.                */
    float out_scale;       /**< Real value of one output activation LSB.     */
} vs_qdense_t;

/** A complete model: standardization, layers and decision threshold. */
typedef struct {
    float feat_mean[VS_NUM_FEATURES];
    float feat_std[VS_NUM_FEATURES];
    float in_scale;        /**< Real value of one input LSB (std units).     */
    float clip;            /**< Standardized inputs are clipped to +/-clip.  */
    uint8_t num_layers;
    const vs_qdense_t *layers;
    float threshold;       /**< Score above which a window is anomalous.     */
    const char *version;   /**< Model identifier, reported in telemetry.     */
} vs_ae_model_t;

/** The model compiled into the firmware (generated file model_data.c). */
extern const vs_ae_model_t vs_default_model;

/**
 * @brief Run the autoencoder on one feature vector.
 *
 * @param m      Model.
 * @param f      Raw (unstandardized) features.
 * @param score  Out: mean squared reconstruction error in standardized units.
 * @return 0 on success, -1 on invalid model or arguments.
 */
int vs_ae_score(const vs_ae_model_t *m, const vs_features_t *f, float *score);

/** Round half away from zero and saturate to int8, as in the Python model. */
int8_t vs_ae_quantize(float real, float scale);

#ifdef __cplusplus
}
#endif

#endif /* VS_AUTOENCODER_H */
