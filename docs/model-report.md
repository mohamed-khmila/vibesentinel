# Model report (auto-generated)

Model `ae-8-12-4-12-8-v1`, produced by `tools/train_autoencoder.py`. Every number below is
computed with the **int8 integer inference path**, i.e. what the ESP32 actually runs.

- Training windows (healthy): 6000; validation windows (healthy): 2000
- Architecture: 8 -> 12 -> 4 -> 12 -> 8, ReLU hidden layers, linear output
- Parameters: 324 (~432 bytes of flash)
- 99.5th percentile of healthy scores: 0.8503
- Threshold (1.5 x p99.5): 1.2755
- Per-window false-positive rate on healthy validation data: 0.350%

Note that the health state machine (EWMA + 3-window confirmation) sits on top of
these per-window decisions, so the rate of false *alerts* is far lower than the
per-window rate above.

## Per-window detection rate on simulated faults

| Fault | Severity | Windows flagged | Median score |
|---|---:|---:|---:|
| imbalance | 0.10 | 0.0% | 0.036 |
| imbalance | 0.25 | 5.0% | 0.060 |
| imbalance | 0.50 | 57.8% | 2.136 |
| imbalance | 1.00 | 93.0% | 3.078 |
| bearing_outer_race | 0.10 | 7.0% | 0.360 |
| bearing_outer_race | 0.25 | 100.0% | 4.806 |
| bearing_outer_race | 0.50 | 100.0% | 12.088 |
| bearing_outer_race | 1.00 | 100.0% | 13.312 |
| looseness | 0.10 | 0.5% | 0.067 |
| looseness | 0.25 | 0.5% | 0.141 |
| looseness | 0.50 | 5.0% | 0.289 |
| looseness | 1.00 | 75.8% | 2.601 |

Severity 0.1 is deliberately at the edge of detectability: it shows where
the model's sensitivity ends instead of only advertising easy cases.
