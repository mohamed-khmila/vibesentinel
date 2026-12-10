/**
 * @file siggen.h
 * @brief Physics-inspired synthetic vibration generator with fault injection.
 *
 * Used in three places: the host simulator (sim/), the unit tests, and the
 * firmware's "demo mode" (no accelerometer attached, e.g. in Wokwi). The
 * Python training script implements the same equations in NumPy, so the
 * model is trained on the same family of signals the simulator produces.
 *
 * Healthy machine, shaft speed f_r (Hz):
 *   x(t) = g + A1 sin(2 pi f_r t + p1) + A2 sin(2 pi 2 f_r t + p2) + n(t)
 *
 * Faults, each scaled by a severity s in [0, 1]:
 *  - IMBALANCE: the 1x component grows, A1 -> A1 (1 + 4 s). Classic heavy
 *    spot on a fan rotor.
 *  - BEARING_OUTER: impacts at the ball-pass frequency of the outer race,
 *    BPFO = 3.58 f_r, each one ringing a structural resonance at 380 Hz and
 *    decaying with tau = 3 ms. These spikes raise kurtosis and crest factor
 *    and move energy into band 3, typically long before the RMS changes.
 *  - LOOSENESS: harmonics 3x..6x appear and positive half-cycles are
 *    truncated (the part lifts off its mount), which skews the signal.
 */
#ifndef VS_SIGGEN_H
#define VS_SIGGEN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VS_FAULT_NONE = 0,
    VS_FAULT_IMBALANCE,
    VS_FAULT_BEARING_OUTER,
    VS_FAULT_LOOSENESS,
} vs_fault_t;

typedef struct {
    float shaft_hz;   /**< Rotation frequency f_r.                       */
    float a1;         /**< 1x amplitude (g).                             */
    float a2;         /**< 2x amplitude (g).                             */
    float noise_sd;   /**< Gaussian noise standard deviation (g).        */
    vs_fault_t fault;
    float severity;   /**< 0 = healthy, 1 = severe.                      */
} vs_machine_t;

typedef struct {
    uint32_t rng;     /**< xorshift32 state, never 0.                    */
    double t;         /**< Continuous time (s) across windows.           */
    float p1, p2;     /**< Phases.                                       */
} vs_siggen_t;

void vs_siggen_init(vs_siggen_t *g, uint32_t seed);

/** Fill n samples at fs Hz, continuing in time from the previous call. */
void vs_siggen_fill(vs_siggen_t *g, const vs_machine_t *m, float *out, size_t n, float fs);

/** Uniform float in [0, 1). Exposed for tests and the simulator. */
float vs_siggen_uniform(vs_siggen_t *g);

const char *vs_fault_name(vs_fault_t f);

#ifdef __cplusplus
}
#endif

#endif /* VS_SIGGEN_H */
