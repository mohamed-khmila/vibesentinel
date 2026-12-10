/**
 * @file health.h
 * @brief Fuses two detectors and turns their noisy output into a trustworthy
 *        health state.
 *
 * Two complementary detectors
 * ---------------------------
 *  - The **autoencoder score** answers "does this vibration have a *shape* I
 *    have never seen on a healthy machine?" It is excellent at impacts
 *    (bearing defects) and new harmonics, but it was trained on a fleet of
 *    machines whose normal vibration *level* varies by a factor of three, so
 *    on its own it cannot tell that *this* fan now shakes twice as hard as it
 *    did last month.
 *  - The **site baseline** answers exactly that question. During
 *    commissioning the node learns the RMS level of this machine; afterwards
 *    it reports rms / baseline. Field practice (e.g. the familiar "6 dB rule")
 *    treats a doubling of the vibration level as worth a look.
 *
 * Both are normalized so that 1.0 means "at the warning level", and the
 * health index is the larger of the two:
 *
 *     index = max(score / threshold, rms / (rms_ratio_warn * baseline_rms))
 *
 * Example: threshold 1.28, baseline RMS 0.030 g, rms_ratio_warn 2.
 *   A window with score 0.40 and RMS 0.075 g gives max(0.31, 1.25) = 1.25:
 *   the shape is healthy, but the level has grown 2.5x (imbalance).
 *
 * Judgement layers on top of the index
 * ------------------------------------
 *  1. **Commissioning.** For the first N windows the node learns the site
 *     baseline RMS and the site score distribution, and raises the score
 *     threshold to mean + k * std if this machine is naturally rougher than
 *     the fleet. It never lowers it below the factory value.
 *  2. **EWMA smoothing.** s_t = a * x_t + (1 - a) * s_{t-1}. With a = 0.3 a
 *     single spike decays quickly, while a persistent fault crosses the
 *     warning level within 2-3 windows.
 *  3. **Hysteresis and persistence.** Escalation needs `confirm` consecutive
 *     windows in which both the raw index and its EWMA are above the next
 *     level (so one huge spike cannot escalate on its own); de-escalation
 *     needs the smoothed index to
 *     fall below exit_ratio times the current level. No flapping.
 */
#ifndef VS_HEALTH_H
#define VS_HEALTH_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VS_STATE_COMMISSIONING = 0, /**< Learning this machine's baseline.     */
    VS_STATE_NORMAL,
    VS_STATE_WARNING,           /**< Health index above 1.                 */
    VS_STATE_ALARM,             /**< Health index above alarm_ratio.       */
} vs_health_state_t;

typedef struct {
    float factory_threshold;     /**< Autoencoder threshold from the model. */
    uint16_t commission_windows; /**< Windows used to learn the site.       */
    float commission_k;          /**< Site threshold = mean + k * std.      */
    float rms_ratio_warn;        /**< RMS growth that counts as warning.    */
    float ewma_alpha;            /**< Smoothing factor in (0, 1].           */
    float alarm_ratio;           /**< ALARM entry level of the index.       */
    float exit_ratio;            /**< Exit level = exit_ratio * entry.      */
    uint8_t confirm;             /**< Consecutive windows to escalate.      */
} vs_health_cfg_t;

typedef struct {
    vs_health_cfg_t cfg;
    vs_health_state_t state;
    float threshold;      /**< Effective score threshold after commissioning. */
    float baseline_rms;   /**< Site RMS learned during commissioning (g).     */
    float index;          /**< Latest raw health index.                       */
    float smoothed;       /**< EWMA of the health index.                      */
    uint16_t n_seen;      /**< Windows seen during commissioning.             */
    double c_mean;        /**< Welford running mean of the score.             */
    double c_m2;          /**< Welford running sum of squared deviations.     */
    double c_rms_sum;     /**< Sum of RMS during commissioning.               */
    uint8_t up_count;     /**< Consecutive windows above the next level.      */
    uint32_t transitions; /**< Total state changes, for telemetry.            */
} vs_health_t;

/** Sensible defaults for a 256-sample, ~1 window/minute deployment. */
vs_health_cfg_t vs_health_default_cfg(float factory_threshold);

void vs_health_init(vs_health_t *h, const vs_health_cfg_t *cfg);

/**
 * @brief Feed one window.
 * @param score  Autoencoder reconstruction error.
 * @param rms    Window RMS (g), feature VS_F_RMS.
 * @return true if the state changed on this window (report-by-exception hook).
 */
bool vs_health_update(vs_health_t *h, float score, float rms);

const char *vs_health_state_name(vs_health_state_t s);

#ifdef __cplusplus
}
#endif

#endif /* VS_HEALTH_H */
