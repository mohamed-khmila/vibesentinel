/**
 * @file telemetry.h
 * @brief Telemetry record, JSON encoding and a store-and-forward queue.
 *
 * Industrial Wi-Fi is unreliable: an access point reboots, a metal door
 * closes, the broker is being upgraded. A node that simply drops readings
 * while offline loses exactly the data that explains a failure. Records are
 * therefore pushed into a fixed-capacity ring buffer and drained in order
 * once the MQTT session is back. When the buffer is full the *oldest* record
 * is overwritten and a drop counter is incremented, so the backend knows a
 * gap exists instead of silently receiving a time series with holes.
 *
 * Example: capacity 64, node offline for 2 h in NORMAL (one heartbeat every
 * 15 min = 8 records): nothing is lost. Offline for a day in ALARM (one record
 * every 2 s): the queue keeps the most recent 64 and reports dropped = 43136.
 */
#ifndef VS_TELEMETRY_H
#define VS_TELEMETRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vs/features.h"
#include "vs/health.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t seq;            /**< Monotonic sequence number (detects gaps). */
    int64_t timestamp_ms;    /**< Unix time in ms, or uptime if unsynced.   */
    vs_features_t features;
    float score;             /**< Raw autoencoder score.                    */
    float smoothed;          /**< Smoothed health index (1.0 = warning).    */
    float threshold;         /**< Effective autoencoder threshold.          */
    vs_health_state_t state;
} vs_record_t;

/**
 * @brief Encode a record as compact JSON.
 *
 * Example output (one line, wrapped here):
 *   {"dev":"vs-a1b2c3","seq":42,"ts":1765400000000,"state":"warning",
 *    "score":0.8123,"hidx":1.2011,"thr":1.2755,
 *    "f":{"rms":0.0412,"crest":5.1200,...}}
 *
 * @return Number of characters written (excluding NUL), or -1 if the buffer
 *         is too small. The output is always NUL-terminated when len > 0.
 */
int vs_record_to_json(const vs_record_t *r, const char *device_id, char *buf, size_t len);

/** Fixed-capacity, overwrite-oldest ring buffer of records. */
#define VS_SFQ_CAPACITY 64u

typedef struct {
    vs_record_t items[VS_SFQ_CAPACITY];
    uint16_t head;      /**< Index of the oldest element.  */
    uint16_t count;
    uint32_t dropped;   /**< Records overwritten while full. */
} vs_sfq_t;

void vs_sfq_init(vs_sfq_t *q);
/** Push a record; returns false if an old record had to be overwritten. */
bool vs_sfq_push(vs_sfq_t *q, const vs_record_t *r);
/** Peek at the oldest record without removing it (publish, then pop on ack). */
const vs_record_t *vs_sfq_peek(const vs_sfq_t *q);
/** Remove the oldest record. Returns false if empty. */
bool vs_sfq_pop(vs_sfq_t *q);
static inline uint16_t vs_sfq_count(const vs_sfq_t *q) { return q->count; }

#ifdef __cplusplus
}
#endif

#endif /* VS_TELEMETRY_H */
