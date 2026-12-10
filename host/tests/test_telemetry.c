/* Unit tests for JSON encoding and the store-and-forward queue. */
#include <math.h>
#include <string.h>

#include "vs/telemetry.h"
#include "vtest.h"

static vs_record_t make(uint32_t seq)
{
    vs_record_t r;
    memset(&r, 0, sizeof(r));
    r.seq = seq;
    r.timestamp_ms = 1765400000000LL + seq;
    r.state = VS_STATE_WARNING;
    r.score = 0.8123f;
    r.smoothed = 1.2011f;
    r.threshold = 1.2755f;
    for (int i = 0; i < VS_NUM_FEATURES; ++i) r.features.v[i] = 0.125f * (float)i;
    return r;
}

static void test_json_exact(void)
{
    char buf[512];
    const vs_record_t r = make(42);
    const int n = vs_record_to_json(&r, "vs-01", buf, sizeof(buf));
    const char *expected =
        "{\"dev\":\"vs-01\",\"seq\":42,\"ts\":1765400000042,\"state\":\"warning\","
        "\"score\":0.8123,\"hidx\":1.2011,\"thr\":1.2755,"
        "\"f\":{\"rms\":0.0000,\"crest\":0.1250,\"kurtosis\":0.2500,\"skewness\":0.3750,"
        "\"band0\":0.5000,\"band1\":0.6250,\"band2\":0.7500,\"band3\":0.8750}}";
    CHECK(strcmp(buf, expected) == 0);
    CHECK(n == (int)strlen(expected));
}

static void test_json_nan_becomes_null(void)
{
    char buf[512];
    vs_record_t r = make(1);
    r.score = NAN;
    r.features.v[VS_F_KURTOSIS] = INFINITY;
    CHECK(vs_record_to_json(&r, "d", buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, "\"score\":null") != NULL);
    CHECK(strstr(buf, "\"kurtosis\":null") != NULL);
}

static void test_json_overflow_is_reported(void)
{
    char buf[40];
    const vs_record_t r = make(1);
    CHECK(vs_record_to_json(&r, "d", buf, sizeof(buf)) == -1);
    CHECK(strlen(buf) < sizeof(buf)); /* still terminated */
}

static void test_queue_is_fifo(void)
{
    static vs_sfq_t q;
    vs_sfq_init(&q);
    CHECK(vs_sfq_peek(&q) == NULL);
    for (uint32_t i = 0; i < 10; ++i) CHECK(vs_sfq_push(&q, &(vs_record_t){.seq = i}));
    for (uint32_t i = 0; i < 10; ++i) {
        CHECK(vs_sfq_peek(&q)->seq == i);
        CHECK(vs_sfq_pop(&q));
    }
    CHECK(!vs_sfq_pop(&q));
}

static void test_queue_overwrites_oldest_and_counts_drops(void)
{
    static vs_sfq_t q;
    vs_sfq_init(&q);
    const uint32_t total = VS_SFQ_CAPACITY + 7u;
    for (uint32_t i = 0; i < total; ++i) vs_sfq_push(&q, &(vs_record_t){.seq = i});
    CHECK(vs_sfq_count(&q) == VS_SFQ_CAPACITY);
    CHECK(q.dropped == 7u);
    CHECK(vs_sfq_peek(&q)->seq == 7u); /* oldest surviving record */
    uint32_t last = 0;
    while (vs_sfq_count(&q)) {
        last = vs_sfq_peek(&q)->seq;
        vs_sfq_pop(&q);
    }
    CHECK(last == total - 1u);
}

int main(void)
{
    RUN(test_json_exact);
    RUN(test_json_nan_becomes_null);
    RUN(test_json_overflow_is_reported);
    RUN(test_queue_is_fifo);
    RUN(test_queue_overwrites_oldest_and_counts_drops);
    return vtest_summary();
}
