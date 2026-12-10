/**
 * @file pipeline.h
 * @brief The complete edge-analytics chain for one window, in one call.
 *
 *   samples --> features --> int8 autoencoder --> health fusion --> policy
 *   (256 g)     (8 floats)   (score)              (state, index)    (publish?
 *                                                                    next period)
 *
 * The firmware's analytics task and the host simulator both call exactly
 * this function, so what you see in `vs_sim` is what runs on the ESP32.
 */
#ifndef VS_PIPELINE_H
#define VS_PIPELINE_H

#include <stdbool.h>
#include <stdint.h>

#include "vs/autoencoder.h"
#include "vs/features.h"
#include "vs/health.h"
#include "vs/policy.h"
#include "vs/telemetry.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const vs_ae_model_t *model;
    vs_health_t health;
    vs_policy_t policy;
    uint32_t seq;
    uint32_t windows_in_state;
    float scratch[2u * VS_WINDOW_LEN];
} vs_pipeline_t;

typedef struct {
    vs_record_t record;     /**< Ready to encode / enqueue.          */
    bool state_changed;
    bool publish;           /**< Policy decision for this window.    */
    uint32_t next_period_ms;/**< When to start the next window.      */
} vs_pipeline_out_t;

/** @param model  NULL selects vs_default_model. */
void vs_pipeline_init(vs_pipeline_t *p, const vs_ae_model_t *model, const vs_health_cfg_t *cfg);

/** @return 0 on success, -1 on invalid input or model. */
int vs_pipeline_process(vs_pipeline_t *p, const float *samples, int64_t timestamp_ms,
                        vs_pipeline_out_t *out);

#ifdef __cplusplus
}
#endif

#endif /* VS_PIPELINE_H */
