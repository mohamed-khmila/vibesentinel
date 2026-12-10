/* Unit tests for the health state machine: commissioning, fusion, smoothing,
 * persistence and hysteresis. Scores are expressed relative to a threshold
 * of 1.0 to keep the arithmetic readable. */
#include <math.h>

#include "vs/health.h"
#include "vtest.h"

static vs_health_t h;

static void commission(float score, float rms)
{
    vs_health_cfg_t c = vs_health_default_cfg(1.0f);
    c.commission_windows = 10;
    vs_health_init(&h, &c);
    for (int i = 0; i < 9; ++i) CHECK(!vs_health_update(&h, score, rms));
    CHECK(vs_health_update(&h, score, rms)); /* 10th window ends commissioning */
    CHECK(h.state == VS_STATE_NORMAL);
}

static void test_commissioning_learns_baseline(void)
{
    commission(0.2f, 0.03f);
    CHECK_NEAR(h.baseline_rms, 0.03, 1e-6);
    CHECK_NEAR(h.threshold, 1.0, 1e-6); /* site is quiet: factory floor kept */
}

static void test_rough_site_raises_threshold(void)
{
    vs_health_cfg_t c = vs_health_default_cfg(1.0f);
    c.commission_windows = 4;
    vs_health_init(&h, &c);
    const float s[4] = {0.8f, 1.2f, 0.8f, 1.2f}; /* mean 1.0, sd 0.2309 */
    for (int i = 0; i < 4; ++i) vs_health_update(&h, s[i], 0.03f);
    CHECK_NEAR(h.threshold, 1.0 + 4.0 * 0.23094, 1e-3);
}

static void test_single_spike_does_not_escalate(void)
{
    commission(0.2f, 0.03f);
    vs_health_update(&h, 20.0f, 0.03f); /* forklift drives by */
    for (int i = 0; i < 20; ++i) vs_health_update(&h, 0.2f, 0.03f);
    CHECK(h.state == VS_STATE_NORMAL);
}

static void test_persistent_fault_escalates_to_alarm(void)
{
    commission(0.2f, 0.03f);
    int windows_to_warning = -1, windows_to_alarm = -1;
    for (int i = 0; i < 40; ++i) {
        vs_health_update(&h, 6.0f, 0.03f);
        if (windows_to_warning < 0 && h.state >= VS_STATE_WARNING) windows_to_warning = i + 1;
        if (windows_to_alarm < 0 && h.state == VS_STATE_ALARM) windows_to_alarm = i + 1;
    }
    CHECK(windows_to_warning > 0 && windows_to_warning <= 4);
    CHECK(windows_to_alarm > 0 && windows_to_alarm <= 8);
}

static void test_level_growth_triggers_warning(void)
{
    /* Imbalance: shape is fine (score low) but RMS is 2.5x the baseline. */
    commission(0.2f, 0.03f);
    for (int i = 0; i < 20; ++i) vs_health_update(&h, 0.2f, 0.075f);
    CHECK(h.state == VS_STATE_WARNING);
    CHECK_NEAR(h.index, 1.25, 1e-4);
}

static void test_hysteresis_prevents_flapping(void)
{
    commission(0.2f, 0.03f);
    for (int i = 0; i < 20; ++i) vs_health_update(&h, 1.5f, 0.03f);
    CHECK(h.state == VS_STATE_WARNING);
    const unsigned t0 = h.transitions;
    /* Hover just below the warning level: above the 0.7 exit level. */
    for (int i = 0; i < 50; ++i) vs_health_update(&h, 0.9f, 0.03f);
    CHECK(h.state == VS_STATE_WARNING);
    CHECK(h.transitions == t0);
    for (int i = 0; i < 30; ++i) vs_health_update(&h, 0.2f, 0.03f);
    CHECK(h.state == VS_STATE_NORMAL);
}

static void test_alarm_steps_down_one_level_at_a_time(void)
{
    commission(0.2f, 0.03f);
    for (int i = 0; i < 30; ++i) vs_health_update(&h, 10.0f, 0.03f);
    CHECK(h.state == VS_STATE_ALARM);
    vs_health_state_t seen[3] = {VS_STATE_ALARM};
    int n = 1;
    for (int i = 0; i < 60 && n < 3; ++i) {
        if (vs_health_update(&h, 0.0f, 0.03f)) seen[n++] = h.state;
    }
    CHECK(n == 3);
    CHECK(seen[1] == VS_STATE_WARNING);
    CHECK(seen[2] == VS_STATE_NORMAL);
}

static void test_invalid_inputs_are_ignored(void)
{
    commission(0.2f, 0.03f);
    const float before = h.smoothed;
    CHECK(!vs_health_update(&h, NAN, 0.03f));
    CHECK(!vs_health_update(&h, 1.0f, INFINITY));
    CHECK(!vs_health_update(&h, -1.0f, 0.03f));
    CHECK(h.smoothed == before);
}

int main(void)
{
    RUN(test_commissioning_learns_baseline);
    RUN(test_rough_site_raises_threshold);
    RUN(test_single_spike_does_not_escalate);
    RUN(test_persistent_fault_escalates_to_alarm);
    RUN(test_level_growth_triggers_warning);
    RUN(test_hysteresis_prevents_flapping);
    RUN(test_alarm_steps_down_one_level_at_a_time);
    RUN(test_invalid_inputs_are_ignored);
    return vtest_summary();
}
