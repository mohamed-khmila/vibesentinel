/**
 * @file autoencoder.c
 * @brief Integer inference for the quantized autoencoder.
 *
 * The whole forward pass uses two ping-pong buffers of VS_AE_MAX_WIDTH int8
 * values on the stack (32 bytes) and no heap. For the 8-12-4-12-8 network that
 * ships by default this is 8*12 + 12*4 + 4*12 + 12*8 = 288 multiply-accumulates,
 * i.e. a few microseconds on a 240 MHz Xtensa core. Inference cost is
 * negligible next to the radio; the design priority is therefore clarity and
 * bit-exact agreement with the Python reference, not raw speed.
 */
#include "vs/autoencoder.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

int8_t vs_ae_quantize(float real, float scale)
{
    float q = real / scale;
    q = (q >= 0.0f) ? floorf(q + 0.5f) : -floorf(-q + 0.5f);
    if (q > 127.0f) {
        q = 127.0f;
    } else if (q < -127.0f) {
        q = -127.0f; /* symmetric range: -128 is never produced */
    }
    return (int8_t)q;
}

static int model_is_valid(const vs_ae_model_t *m)
{
    if (m == NULL || m->layers == NULL || m->num_layers == 0u ||
        m->num_layers > VS_AE_MAX_LAYERS || m->in_scale <= 0.0f) {
        return 0;
    }
    if (m->layers[0].in_dim != VS_NUM_FEATURES ||
        m->layers[m->num_layers - 1u].out_dim != VS_NUM_FEATURES) {
        return 0;
    }
    for (size_t l = 0u; l < m->num_layers; ++l) {
        const vs_qdense_t *L = &m->layers[l];
        if (L->w == NULL || L->b == NULL || L->in_dim > VS_AE_MAX_WIDTH ||
            L->out_dim > VS_AE_MAX_WIDTH || L->w_scale <= 0.0f || L->out_scale <= 0.0f) {
            return 0;
        }
        if (l > 0u && m->layers[l - 1u].out_dim != L->in_dim) {
            return 0;
        }
    }
    return 1;
}

int vs_ae_score(const vs_ae_model_t *m, const vs_features_t *f, float *score)
{
    if (f == NULL || score == NULL || !model_is_valid(m)) {
        return -1;
    }

    float x_std[VS_NUM_FEATURES];
    int8_t buf_a[VS_AE_MAX_WIDTH];
    int8_t buf_b[VS_AE_MAX_WIDTH];
    int8_t *in = buf_a;
    int8_t *out = buf_b;

    /* 1. Standardize, clip and quantize the input. Clipping matters: a
     *    kurtosis of 40 must not overflow int8 and wrap to a "normal" value. */
    for (size_t i = 0u; i < VS_NUM_FEATURES; ++i) {
        const float sd = (m->feat_std[i] > 1e-9f) ? m->feat_std[i] : 1.0f;
        float z = (f->v[i] - m->feat_mean[i]) / sd;
        if (z > m->clip) {
            z = m->clip;
        } else if (z < -m->clip) {
            z = -m->clip;
        }
        x_std[i] = z;
        in[i] = vs_ae_quantize(z, m->in_scale);
    }

    /* 2. Forward pass in int8 x int8 -> int32. */
    float in_scale = m->in_scale;
    for (size_t l = 0u; l < m->num_layers; ++l) {
        const vs_qdense_t *L = &m->layers[l];
        const float acc_scale = in_scale * L->w_scale;
        for (size_t o = 0u; o < L->out_dim; ++o) {
            int32_t acc = L->b[o];
            const int8_t *row = &L->w[o * L->in_dim];
            for (size_t i = 0u; i < L->in_dim; ++i) {
                acc += (int32_t)row[i] * (int32_t)in[i];
            }
            float real = (float)acc * acc_scale;
            if (L->relu && real < 0.0f) {
                real = 0.0f;
            }
            out[o] = vs_ae_quantize(real, L->out_scale);
        }
        in_scale = L->out_scale;
        int8_t *t = in;
        in = out;
        out = t;
    }

    /* 3. Reconstruction error in standardized units. */
    float se = 0.0f;
    for (size_t i = 0u; i < VS_NUM_FEATURES; ++i) {
        const float d = x_std[i] - (float)in[i] * in_scale;
        se += d * d;
    }
    *score = se / (float)VS_NUM_FEATURES;
    return 0;
}
