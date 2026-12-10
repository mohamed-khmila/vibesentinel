/**
 * @file health.c
 * @brief Commissioning, detector fusion, smoothing and hysteresis.
 *
 *            index > 1, confirmed           index > A, confirmed
 *   NORMAL ---------------------> WARNING ---------------------> ALARM
 *      ^                           |   ^                           |
 *      +---- smoothed < E ---------+   +---- smoothed < E * A -----+
 *
 *   A = alarm_ratio, E = exit_ratio (< 1). NORMAL may jump straight to
 *   ALARM if the alarm level is confirmed. De-escalation is one level at a
 *   time so the backend always sees ALARM -> WARNING -> NORMAL.
 */
#include "vs/health.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

vs_health_cfg_t vs_health_default_cfg(float factory_threshold)
{
    vs_health_cfg_t c = {
        .factory_threshold = factory_threshold,
        .commission_windows = 30u,
        .commission_k = 4.0f,
        .rms_ratio_warn = 2.0f,
        .ewma_alpha = 0.3f,
        .alarm_ratio = 3.0f,
        .exit_ratio = 0.7f,
        .confirm = 3u,
    };
    return c;
}

void vs_health_init(vs_health_t *h, const vs_health_cfg_t *cfg)
{
    if (h == NULL || cfg == NULL) {
        return;
    }
    memset(h, 0, sizeof(*h));
    h->cfg = *cfg;
    if (h->cfg.ewma_alpha <= 0.0f || h->cfg.ewma_alpha > 1.0f) {
        h->cfg.ewma_alpha = 0.3f;
    }
    if (h->cfg.confirm == 0u) {
        h->cfg.confirm = 1u;
    }
    if (h->cfg.rms_ratio_warn <= 1.0f) {
        h->cfg.rms_ratio_warn = 2.0f;
    }
    h->threshold = cfg->factory_threshold;
    h->state = (cfg->commission_windows > 0u) ? VS_STATE_COMMISSIONING : VS_STATE_NORMAL;
}

static void finish_commissioning(vs_health_t *h)
{
    const double var = (h->n_seen > 1u) ? h->c_m2 / (double)(h->n_seen - 1u) : 0.0;
    const float site = (float)(h->c_mean + (double)h->cfg.commission_k * sqrt(var));
    /* Only ever *raise* the threshold: commissioning on an already damaged
     * machine must not teach the node that damage is normal. The factory
     * threshold is the floor. */
    h->threshold = (site > h->cfg.factory_threshold) ? site : h->cfg.factory_threshold;
    h->baseline_rms = (float)(h->c_rms_sum / (double)h->n_seen);
    h->smoothed = 0.0f;
}

static float health_index(const vs_health_t *h, float score, float rms)
{
    const float shape = (h->threshold > 0.0f) ? score / h->threshold : 0.0f;
    if (h->baseline_rms <= 1e-6f) {
        return shape; /* no level reference (commissioning disabled) */
    }
    const float level = rms / (h->cfg.rms_ratio_warn * h->baseline_rms);
    return (shape > level) ? shape : level;
}

static vs_health_state_t target_level(const vs_health_t *h, float s)
{
    if (s > h->cfg.alarm_ratio) {
        return VS_STATE_ALARM;
    }
    if (s > 1.0f) {
        return VS_STATE_WARNING;
    }
    return VS_STATE_NORMAL;
}

bool vs_health_update(vs_health_t *h, float score, float rms)
{
    if (h == NULL || !isfinite(score) || score < 0.0f || !isfinite(rms) || rms < 0.0f) {
        return false; /* a NaN is a sensor/firmware fault, not a machine fault */
    }

    if (h->state == VS_STATE_COMMISSIONING) {
        h->n_seen++;
        const double d = (double)score - h->c_mean;
        h->c_mean += d / (double)h->n_seen;
        h->c_m2 += d * ((double)score - h->c_mean);
        h->c_rms_sum += (double)rms;
        if (h->n_seen >= h->cfg.commission_windows) {
            finish_commissioning(h);
            h->state = VS_STATE_NORMAL;
            h->transitions++;
            return true;
        }
        return false;
    }

    h->index = health_index(h, score, rms);
    h->smoothed = h->cfg.ewma_alpha * h->index + (1.0f - h->cfg.ewma_alpha) * h->smoothed;
    const vs_health_state_t prev = h->state;
    /* Escalation requires BOTH the raw index and its EWMA above the next
     * level. The EWMA alone would let one huge spike drag the average up for
     * several windows and satisfy the persistence counter on its own; the
     * raw index alone would react to every noisy window. */
    const vs_health_state_t t_raw = target_level(h, h->index);
    const vs_health_state_t t_avg = target_level(h, h->smoothed);
    const vs_health_state_t target = (t_raw < t_avg) ? t_raw : t_avg;

    if (target > h->state) {
        if (++h->up_count >= h->cfg.confirm) {
            h->state = target;
            h->up_count = 0u;
        }
    } else {
        h->up_count = 0u;
        if (h->state == VS_STATE_ALARM && h->smoothed < h->cfg.exit_ratio * h->cfg.alarm_ratio) {
            h->state = VS_STATE_WARNING;
        } else if (h->state == VS_STATE_WARNING && h->smoothed < h->cfg.exit_ratio) {
            h->state = VS_STATE_NORMAL;
        }
    }

    if (h->state != prev) {
        h->transitions++;
        return true;
    }
    return false;
}

const char *vs_health_state_name(vs_health_state_t s)
{
    switch (s) {
    case VS_STATE_COMMISSIONING: return "commissioning";
    case VS_STATE_NORMAL:        return "normal";
    case VS_STATE_WARNING:       return "warning";
    case VS_STATE_ALARM:         return "alarm";
    default:                     return "unknown";
    }
}
