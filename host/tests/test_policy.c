/* Unit tests for the adaptive duty-cycle policy. */
#include "vs/policy.h"
#include "vtest.h"

static void test_periods_shrink_as_health_worsens(void)
{
    const vs_policy_t p = vs_policy_default();
    CHECK(vs_policy_period_ms(&p, VS_STATE_NORMAL) > vs_policy_period_ms(&p, VS_STATE_WARNING));
    CHECK(vs_policy_period_ms(&p, VS_STATE_WARNING) > vs_policy_period_ms(&p, VS_STATE_ALARM));
}

static void test_normal_publishes_heartbeat_only(void)
{
    const vs_policy_t p = vs_policy_default();
    int published = 0;
    for (unsigned i = 0; i < 150; ++i) published += vs_policy_should_publish(&p, VS_STATE_NORMAL, false, i);
    CHECK(published == 10); /* one heartbeat every 15 windows */
}

static void test_state_change_always_publishes(void)
{
    const vs_policy_t p = vs_policy_default();
    CHECK(vs_policy_should_publish(&p, VS_STATE_NORMAL, true, 7));
    CHECK(vs_policy_should_publish(&p, VS_STATE_WARNING, true, 1));
}

static void test_alarm_publishes_every_window(void)
{
    const vs_policy_t p = vs_policy_default();
    for (unsigned i = 0; i < 20; ++i) CHECK(vs_policy_should_publish(&p, VS_STATE_ALARM, false, i));
}

static void test_defensive_defaults(void)
{
    vs_policy_t p = vs_policy_default();
    p.by_state[VS_STATE_WARNING].publish_every = 0; /* misconfiguration */
    CHECK(vs_policy_should_publish(&p, VS_STATE_WARNING, false, 5));
    CHECK(vs_policy_should_publish(&p, (vs_health_state_t)42, false, 5));
    CHECK(vs_policy_period_ms(NULL, VS_STATE_NORMAL) == 1000u);
}

int main(void)
{
    RUN(test_periods_shrink_as_health_worsens);
    RUN(test_normal_publishes_heartbeat_only);
    RUN(test_state_change_always_publishes);
    RUN(test_alarm_publishes_every_window);
    RUN(test_defensive_defaults);
    return vtest_summary();
}
