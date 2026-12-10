/**
 * @file telemetry.c
 * @brief JSON encoder and store-and-forward ring buffer.
 *
 * The JSON encoder uses snprintf against a caller-provided buffer: no heap,
 * no cJSON dependency, and the payload size is bounded and known at compile
 * time (~330 bytes), which lets us size MQTT buffers statically.
 */
#include "vs/telemetry.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Appends formatted text; tracks overflow in *ok. */
#define APPEND(...)                                                          \
    do {                                                                     \
        if (ok) {                                                            \
            const int n_ = snprintf(buf + used, len - used, __VA_ARGS__);    \
            if (n_ < 0 || (size_t)n_ >= len - used) {                        \
                ok = false;                                                  \
            } else {                                                         \
                used += (size_t)n_;                                          \
            }                                                                \
        }                                                                    \
    } while (0)

/* JSON has no NaN/Inf; emit null so the backend parser does not choke. */
static double finite_or_zero(float x, bool *is_null)
{
    *is_null = !isfinite(x);
    return *is_null ? 0.0 : (double)x;
}

int vs_record_to_json(const vs_record_t *r, const char *device_id, char *buf, size_t len)
{
    if (r == NULL || buf == NULL || len == 0u) {
        return -1;
    }
    buf[0] = '\0';
    size_t used = 0u;
    bool ok = true;
    bool nul;

    APPEND("{\"dev\":\"%s\",\"seq\":%" PRIu32 ",\"ts\":%" PRId64 ",\"state\":\"%s\"",
           device_id ? device_id : "", r->seq, r->timestamp_ms, vs_health_state_name(r->state));

    const float scalars[3] = {r->score, r->smoothed, r->threshold};
    const char *const keys[3] = {"score", "hidx", "thr"};
    for (size_t i = 0u; i < 3u; ++i) {
        const double v = finite_or_zero(scalars[i], &nul);
        if (nul) {
            APPEND(",\"%s\":null", keys[i]);
        } else {
            APPEND(",\"%s\":%.4f", keys[i], v);
        }
    }

    APPEND(",\"f\":{");
    for (size_t i = 0u; i < VS_NUM_FEATURES; ++i) {
        const double v = finite_or_zero(r->features.v[i], &nul);
        if (nul) {
            APPEND("%s\"%s\":null", i ? "," : "", vs_feature_name((vs_feature_index_t)i));
        } else {
            APPEND("%s\"%s\":%.4f", i ? "," : "", vs_feature_name((vs_feature_index_t)i), v);
        }
    }
    APPEND("}}");

    if (!ok) {
        buf[len - 1u] = '\0';
        return -1;
    }
    return (int)used;
}

void vs_sfq_init(vs_sfq_t *q)
{
    if (q != NULL) {
        memset(q, 0, sizeof(*q));
    }
}

bool vs_sfq_push(vs_sfq_t *q, const vs_record_t *r)
{
    if (q == NULL || r == NULL) {
        return false;
    }
    if (q->count == VS_SFQ_CAPACITY) {
        /* Overwrite the oldest: recent data is worth more during an outage. */
        q->items[q->head] = *r;
        q->head = (uint16_t)((q->head + 1u) % VS_SFQ_CAPACITY);
        q->dropped++;
        return false;
    }
    const uint16_t tail = (uint16_t)((q->head + q->count) % VS_SFQ_CAPACITY);
    q->items[tail] = *r;
    q->count++;
    return true;
}

const vs_record_t *vs_sfq_peek(const vs_sfq_t *q)
{
    return (q == NULL || q->count == 0u) ? NULL : &q->items[q->head];
}

bool vs_sfq_pop(vs_sfq_t *q)
{
    if (q == NULL || q->count == 0u) {
        return false;
    }
    q->head = (uint16_t)((q->head + 1u) % VS_SFQ_CAPACITY);
    q->count--;
    return true;
}
