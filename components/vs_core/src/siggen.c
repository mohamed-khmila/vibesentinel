/**
 * @file siggen.c
 * @brief Synthetic vibration generator (see siggen.h for the model).
 */
#include "vs/siggen.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define VS_GRAVITY_G 1.0f
#define VS_BPFO_RATIO 3.58f
#define VS_RESONANCE_HZ 380.0f
#define VS_IMPACT_TAU_S 0.003f

static uint32_t xorshift32(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

float vs_siggen_uniform(vs_siggen_t *g)
{
    return (float)(xorshift32(&g->rng) >> 8) * (1.0f / 16777216.0f);
}

/* Box-Muller; one of the pair is discarded for simplicity. */
static float gaussian(vs_siggen_t *g)
{
    float u1 = vs_siggen_uniform(g);
    if (u1 < 1e-7f) {
        u1 = 1e-7f;
    }
    const float u2 = vs_siggen_uniform(g);
    return sqrtf(-2.0f * logf(u1)) * cosf(2.0f * (float)M_PI * u2);
}

void vs_siggen_init(vs_siggen_t *g, uint32_t seed)
{
    g->rng = seed ? seed : 0x9E3779B9u;
    g->t = 0.0;
    g->p1 = 2.0f * (float)M_PI * vs_siggen_uniform(g);
    g->p2 = 2.0f * (float)M_PI * vs_siggen_uniform(g);
}

void vs_siggen_fill(vs_siggen_t *g, const vs_machine_t *m, float *out, size_t n, float fs)
{
    const double dt = 1.0 / (double)fs;
    float s = m->severity;
    if (s < 0.0f) {
        s = 0.0f;
    } else if (s > 1.0f) {
        s = 1.0f;
    }
    const float w = 2.0f * (float)M_PI * m->shaft_hz;
    float a1 = m->a1;
    if (m->fault == VS_FAULT_IMBALANCE) {
        a1 *= 1.0f + 4.0f * s;
    }
    const double bpfo_period = 1.0 / ((double)VS_BPFO_RATIO * (double)m->shaft_hz);

    for (size_t i = 0u; i < n; ++i) {
        const double t = g->t;
        const float tf = (float)fmod(t, 1000.0); /* keep sinf arguments small */
        float x = a1 * sinf(w * tf + g->p1) + m->a2 * sinf(2.0f * w * tf + g->p2);

        if (m->fault == VS_FAULT_LOOSENESS && s > 0.0f) {
            for (int h = 3; h <= 6; ++h) {
                x += 0.6f * s * m->a1 * sinf((float)h * w * tf + (float)h * g->p1);
            }
            const float cap = m->a1 * (1.0f - 0.7f * s);
            if (x > cap) {
                x = cap; /* the foot lifts and the upward motion is truncated */
            }
        }

        if (m->fault == VS_FAULT_BEARING_OUTER && s > 0.0f) {
            /* Time since the most recent ball pass, then a ringing impact. */
            const double since = fmod(t, bpfo_period);
            const float env = expf(-(float)since / VS_IMPACT_TAU_S);
            x += 0.8f * s * env * sinf(2.0f * (float)M_PI * VS_RESONANCE_HZ * (float)since);
        }

        out[i] = VS_GRAVITY_G + x + m->noise_sd * gaussian(g);
        g->t = t + dt;
    }
}

const char *vs_fault_name(vs_fault_t f)
{
    switch (f) {
    case VS_FAULT_NONE:          return "none";
    case VS_FAULT_IMBALANCE:     return "imbalance";
    case VS_FAULT_BEARING_OUTER: return "bearing_outer_race";
    case VS_FAULT_LOOSENESS:     return "looseness";
    default:                     return "?";
    }
}
