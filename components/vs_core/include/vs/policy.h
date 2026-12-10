/**
 * @file policy.h
 * @brief Adaptive duty cycling: spend energy where the information is.
 *
 * A battery-powered vibration node spends most of its energy on two things:
 * the radio (tens of mA for hundreds of ms per publish) and staying awake to
 * sample. A machine that has been healthy for a month is unlikely to fail in
 * the next minute, so measuring every second is wasteful; a machine that just
 * entered WARNING deserves close attention. The policy below maps the health
 * state to a measurement period and a reporting rule:
 *
 *   state           measure every   publish
 *   commissioning        10 s       every window (installer watches live)
 *   normal               60 s       heartbeat every 15 windows, or on change
 *   warning              10 s       every 3rd window, or on change
 *   alarm                 2 s       every window
 *
 * See docs/power-budget.md for the battery-life arithmetic behind these
 * numbers. The policy is a pure function so it can be unit tested and tuned
 * without hardware.
 */
#ifndef VS_POLICY_H
#define VS_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#include "vs/health.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t measure_period_ms; /**< Time between the starts of two windows. */
    uint16_t publish_every;     /**< Publish every N-th window (1 = always). */
} vs_policy_entry_t;

typedef struct {
    vs_policy_entry_t by_state[4]; /**< Indexed by vs_health_state_t.       */
} vs_policy_t;

vs_policy_t vs_policy_default(void);

/**
 * @brief Decide whether the current window should be published.
 *
 * @param p              Policy table.
 * @param state          Health state after processing the window.
 * @param state_changed  True if this window caused a state transition.
 * @param window_index   Windows since the current state was entered (0-based).
 */
bool vs_policy_should_publish(const vs_policy_t *p, vs_health_state_t state,
                              bool state_changed, uint32_t window_index);

/** Measurement period for the given state, in milliseconds. */
uint32_t vs_policy_period_ms(const vs_policy_t *p, vs_health_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* VS_POLICY_H */
