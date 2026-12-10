# Power budget: why adaptive duty cycling matters

This note works through the arithmetic behind the policy table in
`components/vs_core/include/vs/policy.h`. The aim is not a precise battery-life
promise (that requires measurement with a power profiler on the real board) but
an *order-of-magnitude* argument that shows which design choices matter and
which do not.

## Assumed current draw

The figures below are typical values of the kind found in the ESP32 and
MPU-6050 datasheets. They are **assumptions for the model, not measurements**;
the board's regulator and LEDs often add more.

| Activity | Current | Duration per event |
|---|---:|---:|
| Idle in light sleep, Wi-Fi associated (DTIM 3 modem sleep) | ~1.5 mA | continuous |
| Acquisition: CPU at 80 MHz + MPU-6050 at 1 kHz | ~30 mA | 256 ms per window |
| Analytics (features + int8 autoencoder) | ~40 mA | < 1 ms per window |
| MQTT publish over an already-open TLS/TCP session | ~120 mA | ~0.5 s per publish |

## Three strategies compared

**A. Naive streaming.** Stay awake and stream raw 1 kHz data to the cloud.
The radio is effectively always on: about 40 mA on average. On a 3000 mAh
battery pack that is 3000 / 40 = **75 hours, about three days**.

**B. Edge analytics, fixed 10 s period, publish every window.**

    I = 1.5 + (0.256 s x 30 mA) / 10 s + (0.5 s x 120 mA) / 10 s
      = 1.5 + 0.77 + 6.0  = 8.3 mA    ->  3000 / 8.3 = 363 h, about 15 days

Notice that the radio term (6.0 mA) dwarfs the sampling term (0.77 mA): the
expensive part is *talking*, not *listening*.

**C. VibeSentinel policy in NORMAL state** (window every 60 s, heartbeat every
15th window, i.e. every 15 minutes):

    I = 1.5 + (0.256 x 30) / 60 + (0.5 x 120) / 900
      = 1.5 + 0.128 + 0.067 = 1.70 mA  ->  3000 / 1.70 = 1765 h, about 73 days

The node now spends most of its budget simply staying associated with the
access point. That points to the next optimisation (see below).

## What happens when the machine degrades?

In WARNING (window every 10 s, publish every 3rd) the average rises to about
`1.5 + 0.77 + 2.0 = 4.3 mA`; in ALARM (every 2 s, publish every window) to
roughly `1.5 + 3.8 + 30 = 35 mA`. That is intentional: energy is spent exactly
when the information is valuable, and an ALARM state is expected to last hours,
not months, before a technician intervenes.

## Lessons for the design

1. **Report by exception beats faster processors.** Halving analytics time
   saves microamps; halving the number of publishes saves milliamps.
2. **The int8 model is not about energy.** Its 288 multiply-accumulates cost
   ~0.01 % of the budget. It is int8 because that keeps RAM and flash tiny and
   the arithmetic bit-exact with the Python reference.
3. **The next win is the radio's idle cost.** Replacing the always-associated
   Wi-Fi with deep sleep plus a fresh connection (~1 s at ~120 mA) only for
   publishes would cut the idle term from 1.5 mA to ~10 uA, at the cost of
   higher latency for commands such as OTA. A BLE or LoRa variant is the
   natural evolution for battery-only installations.
