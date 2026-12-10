/* Integration test: synthetic machine -> full pipeline -> expected states. */
#include "vs/pipeline.h"
#include "vs/siggen.h"
#include "vtest.h"

static vs_pipeline_t p;
static float x[VS_WINDOW_LEN];

static vs_pipeline_out_t step(vs_siggen_t *g, const vs_machine_t *m, int64_t t)
{
    vs_pipeline_out_t o;
    vs_siggen_fill(g, m, x, VS_WINDOW_LEN, VS_SAMPLE_RATE_HZ);
    CHECK(vs_pipeline_process(&p, x, t, &o) == 0);
    return o;
}

static void test_sequence_and_commissioning(void)
{
    vs_siggen_t g;
    vs_siggen_init(&g, 5u);
    vs_pipeline_init(&p, NULL, NULL);
    const vs_machine_t m = {.shaft_hz = 29.5f, .a1 = 0.035f, .a2 = 0.007f, .noise_sd = 0.015f};
    for (int i = 0; i < 30; ++i) {
        const vs_pipeline_out_t o = step(&g, &m, i);
        CHECK(o.record.seq == (uint32_t)i);
        CHECK(o.publish); /* commissioning streams every window */
        if (i == 29) CHECK(o.state_changed && o.record.state == VS_STATE_NORMAL);
    }
}

static void test_imbalance_detected_by_level_detector(void)
{
    vs_siggen_t g;
    vs_siggen_init(&g, 6u);
    vs_pipeline_init(&p, NULL, NULL);
    vs_machine_t m = {.shaft_hz = 24.0f, .a1 = 0.03f, .a2 = 0.006f, .noise_sd = 0.012f};
    for (int i = 0; i < 30; ++i) step(&g, &m, i);
    m.fault = VS_FAULT_IMBALANCE;
    m.severity = 0.5f; /* 1x amplitude x3: shape still sinusoidal */
    vs_pipeline_out_t o = {0};
    for (int i = 0; i < 20; ++i) o = step(&g, &m, 100 + i);
    CHECK(o.record.state >= VS_STATE_WARNING);
}

static void test_bad_input(void)
{
    vs_pipeline_out_t o;
    CHECK(vs_pipeline_process(NULL, x, 0, &o) == -1);
    CHECK(vs_pipeline_process(&p, NULL, 0, &o) == -1);
}

int main(void)
{
    RUN(test_sequence_and_commissioning);
    RUN(test_imbalance_detected_by_level_detector);
    RUN(test_bad_input);
    return vtest_summary();
}
