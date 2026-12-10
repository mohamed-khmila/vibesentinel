/* Unit tests for the int8 autoencoder. The golden vectors were produced by the
 * Python integer reference in tools/train_autoencoder.py: if these pass, the
 * device computes the same scores the threshold was calibrated on. */
#include <math.h>
#include <string.h>

#include "golden_vectors.h"
#include "vs/autoencoder.h"
#include "vs/siggen.h"
#include "vtest.h"

static void test_quantize_rounds_half_away_and_saturates(void)
{
    CHECK(vs_ae_quantize(0.5f, 1.0f) == 1);
    CHECK(vs_ae_quantize(-0.5f, 1.0f) == -1);
    CHECK(vs_ae_quantize(0.49f, 1.0f) == 0);
    CHECK(vs_ae_quantize(1000.0f, 1.0f) == 127);
    CHECK(vs_ae_quantize(-1000.0f, 1.0f) == -127);
}

static void test_matches_python_reference(void)
{
    for (unsigned i = 0; i < GOLDEN_COUNT; ++i) {
        float s = -1.0f;
        CHECK(vs_ae_score(&vs_default_model, &k_golden_in[i], &s) == 0);
        CHECK_NEAR(s, k_golden_score[i], 1e-4 + 1e-4 * k_golden_score[i]);
    }
}

static void test_golden_faults_exceed_threshold(void)
{
    /* Golden vectors 4..7 are faulty windows (see the training script). */
    for (unsigned i = 4; i < GOLDEN_COUNT; ++i) {
        float s;
        vs_ae_score(&vs_default_model, &k_golden_in[i], &s);
        CHECK(s > vs_default_model.threshold);
    }
}

static void test_extreme_input_is_clipped_not_wrapped(void)
{
    vs_features_t f = k_golden_in[0];
    float normal, extreme;
    vs_ae_score(&vs_default_model, &f, &normal);
    f.v[VS_F_KURTOSIS] = 1e6f; /* would wrap around without clipping */
    vs_ae_score(&vs_default_model, &f, &extreme);
    CHECK(isfinite(extreme));
    CHECK(extreme > normal);
}

static void test_rejects_invalid_model(void)
{
    vs_ae_model_t bad = vs_default_model;
    float s;
    bad.num_layers = 0;
    CHECK(vs_ae_score(&bad, &k_golden_in[0], &s) == -1);
    bad = vs_default_model;
    bad.in_scale = 0.0f;
    CHECK(vs_ae_score(&bad, &k_golden_in[0], &s) == -1);
    CHECK(vs_ae_score(NULL, &k_golden_in[0], &s) == -1);
    CHECK(vs_ae_score(&vs_default_model, NULL, &s) == -1);
}

static void test_model_metadata(void)
{
    CHECK(vs_default_model.version != NULL && strlen(vs_default_model.version) > 0);
    CHECK(vs_default_model.threshold > 0.0f);
}

int main(void)
{
    RUN(test_quantize_rounds_half_away_and_saturates);
    RUN(test_matches_python_reference);
    RUN(test_golden_faults_exceed_threshold);
    RUN(test_extreme_input_is_clipped_not_wrapped);
    RUN(test_rejects_invalid_model);
    RUN(test_model_metadata);
    return vtest_summary();
}
