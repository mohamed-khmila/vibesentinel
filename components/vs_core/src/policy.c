/**
 * @file policy.c
 * @brief Default duty-cycle table and the report-by-exception rule.
 */
#include "vs/policy.h"

#include <stddef.h>

vs_policy_t vs_policy_default(void)
{
    vs_policy_t p = {
        .by_state = {
            [VS_STATE_COMMISSIONING] = {.measure_period_ms = 10000u, .publish_every = 1u},
            [VS_STATE_NORMAL]        = {.measure_period_ms = 60000u, .publish_every = 15u},
            [VS_STATE_WARNING]       = {.measure_period_ms = 10000u, .publish_every = 3u},
            [VS_STATE_ALARM]         = {.measure_period_ms = 2000u,  .publish_every = 1u},
        },
    };
    return p;
}

static const vs_policy_entry_t *entry(const vs_policy_t *p, vs_health_state_t s)
{
    if (p == NULL || (unsigned)s > (unsigned)VS_STATE_ALARM) {
        return NULL;
    }
    return &p->by_state[s];
}

bool vs_policy_should_publish(const vs_policy_t *p, vs_health_state_t state,
                              bool state_changed, uint32_t window_index)
{
    const vs_policy_entry_t *e = entry(p, state);
    if (e == NULL) {
        return true; /* unknown state: fail loud, not silent */
    }
    if (state_changed) {
        return true;
    }
    const uint16_t every = (e->publish_every == 0u) ? 1u : e->publish_every;
    return (window_index % every) == 0u;
}

uint32_t vs_policy_period_ms(const vs_policy_t *p, vs_health_state_t state)
{
    const vs_policy_entry_t *e = entry(p, state);
    return (e == NULL || e->measure_period_ms == 0u) ? 1000u : e->measure_period_ms;
}
