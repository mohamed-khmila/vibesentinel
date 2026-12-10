/**
 * @file pipeline.c
 * @brief Glue between the analytics stages; holds no algorithm of its own.
 */
#include "vs/pipeline.h"

#include <stddef.h>
#include <string.h>

void vs_pipeline_init(vs_pipeline_t *p, const vs_ae_model_t *model, const vs_health_cfg_t *cfg)
{
    if (p == NULL) {
        return;
    }
    memset(p, 0, sizeof(*p));
    p->model = (model != NULL) ? model : &vs_default_model;
    const vs_health_cfg_t def = vs_health_default_cfg(p->model->threshold);
    vs_health_init(&p->health, (cfg != NULL) ? cfg : &def);
    p->policy = vs_policy_default();
}

int vs_pipeline_process(vs_pipeline_t *p, const float *samples, int64_t timestamp_ms,
                        vs_pipeline_out_t *out)
{
    if (p == NULL || samples == NULL || out == NULL) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    vs_record_t *r = &out->record;

    if (vs_features_compute(samples, p->scratch, &r->features) != 0) {
        return -1;
    }
    if (vs_ae_score(p->model, &r->features, &r->score) != 0) {
        return -1;
    }

    out->state_changed = vs_health_update(&p->health, r->score, r->features.v[VS_F_RMS]);
    if (out->state_changed) {
        p->windows_in_state = 0u;
    }

    r->seq = p->seq++;
    r->timestamp_ms = timestamp_ms;
    r->smoothed = p->health.smoothed;
    r->threshold = p->health.threshold;
    r->state = p->health.state;

    out->publish = vs_policy_should_publish(&p->policy, r->state, out->state_changed,
                                            p->windows_in_state);
    out->next_period_ms = vs_policy_period_ms(&p->policy, r->state);
    p->windows_in_state++;
    return 0;
}
