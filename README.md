# VibeSentinel

**Battery-friendly predictive-maintenance node for rotating machines: ESP32 + FreeRTOS firmware that listens to vibration, runs an int8 TinyML autoencoder on the device, and reports machine health over MQTT, with OTA updates that roll themselves back if they misbehave.**

[![CI](https://github.com/mohamed-khmila/vibesentinel/actions/workflows/ci.yml/badge.svg)](https://github.com/mohamed-khmila/vibesentinel/actions/workflows/ci.yml)
![C11](https://img.shields.io/badge/C-11-blue)
![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.3-red)
![Coverage](https://img.shields.io/badge/line%20coverage-91%25-brightgreen)
![License](https://img.shields.io/badge/license-MIT-lightgrey)

![Simulated bearing fault: the health index crosses the warning and then the alarm level as the defect grows](docs/img/bearing_timeline.png)

*Figure 1. Output of the host simulator: a virtual fan develops an outer-race bearing defect at window 70. The same C code that runs on the ESP32 raises a WARNING 20 windows later, at 17 % fault severity, and an ALARM at 27 %, with no false alerts during the 70 healthy windows before.*

This repository is one part of a small end-to-end IoT system:

| Repository | Layer | What it does |
|---|---|---|
| **vibesentinel** (this one) | Sensor node (ESP32, FreeRTOS, C) | Listens to vibration, runs a TinyML model on the device, publishes health over MQTT |
| [ironboot](https://github.com/mohamed-khmila/ironboot) | Bootloader (STM32, bare-metal C) | Verifies signed firmware and updates without bricking, even if power fails mid-update |
| [sentinel-gateway](https://github.com/mohamed-khmila/sentinel-gateway) | Edge gateway (Python, asyncio) | Collects what the fleet says, raises alerts, rolls out firmware in waves that halt on their own |

---

## Contents

1. [Why this project exists](#1-why-this-project-exists)
2. [What it does, in one paragraph](#2-what-it-does-in-one-paragraph)
3. [System architecture](#3-system-architecture)
4. [The analytics pipeline, step by step](#4-the-analytics-pipeline-step-by-step)
5. [Firmware design: tasks, timing and memory](#5-firmware-design-tasks-timing-and-memory)
6. [Connectivity, buffering and OTA](#6-connectivity-buffering-and-ota)
7. [Results](#7-results)
8. [Getting started](#8-getting-started)
9. [Hardware](#9-hardware)
10. [Testing strategy](#10-testing-strategy)
11. [Design decisions and trade-offs](#11-design-decisions-and-trade-offs)
12. [Limitations and future work](#12-limitations-and-future-work)
13. [Repository layout](#13-repository-layout)

---

## 1. Why this project exists

Most industrial machines fail slowly and then suddenly. A rolling-element bearing, for instance, may carry a small spall on its outer race for weeks; every time a ball rolls over the defect it produces a tiny mechanical impact. At first these impacts are invisible in the overall vibration *level*, but they change the *shape* of the signal: it becomes spiky (high kurtosis), its peaks grow relative to its average (high crest factor), and energy appears at the structural resonance of the housing. If someone is listening for those signatures, the bearing can be replaced during a planned stop. If nobody is listening, it seizes during a production run.

The obvious way to listen is to stream raw accelerometer data to the cloud and analyse it there. For a single sensor at 1 kHz that is 86 million samples a day, and on a battery-powered node it keeps the radio on almost continuously, which empties a typical battery pack in about three days (see the [power budget](docs/power-budget.md)). VibeSentinel takes the opposite approach, usually called *edge analytics*: the microcontroller does the listening and the thinking, and the network only carries conclusions such as "this fan has been normal for 15 minutes" or "this fan entered ALARM at 14:02".

The project is meant as a compact but complete example of how such a node is engineered end to end: signal processing, embedded machine learning, a real-time operating system, connectivity under unreliable networks, safe remote updates, and the testing discipline that makes all of it trustworthy without having a factory on your desk.

## 2. What it does, in one paragraph

Every measurement period the node records a 256-sample window at 1 kHz from an MPU-6050 accelerometer, condenses it into eight vibration features (RMS, crest factor, kurtosis, skewness and four spectral band-energy fractions from a 256-point FFT), and passes them through a 324-parameter int8 autoencoder trained only on healthy machines. The reconstruction error measures how *unfamiliar* the vibration shape is; a second detector compares the vibration *level* with a baseline learned on this particular machine during commissioning. The two are fused into a single health index, smoothed, and fed to a state machine with persistence and hysteresis (NORMAL, WARNING, ALARM). The state then drives everything else: how often to measure (every 60 s when healthy, every 2 s in alarm), how often to publish over MQTT, and how hard to try. Records survive network outages in a store-and-forward queue, and new firmware arrives over HTTPS into an A/B partition scheme that automatically reverts if the new image cannot prove it works.

## 3. System architecture

```mermaid
flowchart LR
    subgraph Node["ESP32 node (FreeRTOS)"]
        direction LR
        S["sampler task<br/>prio 6, core 1<br/>1 kHz gptimer + I2C"]
        A["analytics task<br/>prio 5, core 1<br/>features, int8 AE,<br/>health, policy"]
        U["uplink task<br/>prio 4, core 0<br/>JSON + MQTT"]
        Q[("store-and-forward<br/>queue (64 records)")]
        S -- "window (double buffer)" --> A
        A -- "publish?" --> Q
        Q --> U
        A -. "next period" .-> S
    end
    IMU["MPU-6050<br/>accelerometer"] -- "I2C 400 kHz" --> S
    U -- "MQTT QoS 1 over Wi-Fi" --> B[("MQTT broker")]
    B -- "cmd: OTA, recommission,<br/>demo fault" --> U
    B --> D["dashboard / historian"]
    OTA["HTTPS server<br/>(firmware image)"] -- "esp_https_ota" --> Node
```

The code is split into two layers with a hard boundary between them:

| Layer | Location | Depends on | Runs on |
|---|---|---|---|
| **`vs_core`**: features, autoencoder, health fusion, policy, telemetry, signal generator | `components/vs_core/` | the C standard library only | ESP32 **and** any PC |
| **Firmware glue**: tasks, I2C driver, Wi-Fi/MQTT, OTA, commands | `main/` | ESP-IDF, FreeRTOS | ESP32 |

That boundary is the most important design decision in the repository. Because every algorithm lives in portable C11, it can be unit tested with sanitizers on a laptop or in CI in under a second, and the host simulator exercises *exactly* the code that is flashed onto the device, rather than a Python re-implementation of it.

## 4. The analytics pipeline, step by step

```mermaid
flowchart LR
    W["256 samples<br/>(g)"] --> F["8 features<br/>features.c"]
    F --> Z["standardize + clip<br/>quantize to int8"]
    Z --> AE["int8 autoencoder<br/>8-12-4-12-8"]
    AE --> E["reconstruction<br/>error = score"]
    F -- "RMS" --> L["level vs.<br/>site baseline"]
    E --> H["health index =<br/>max(shape, level)"]
    L --> H
    H --> SM["EWMA + persistence<br/>+ hysteresis"]
    SM --> P["policy:<br/>period, publish?"]
```

### 4.1 Features: the vocabulary of vibration

Each feature was chosen because it reacts to a specific physical failure mode. A small example makes the idea concrete. Consider a pure sinusoidal vibration of amplitude 0.5 g, the textbook picture of a slightly unbalanced rotor. Theory says its RMS is 0.5/√2 ≈ 0.354 g, its crest factor is √2 ≈ 1.414, and its excess kurtosis is −1.5. The unit test `test_pure_sine_moments` checks exactly these numbers. Now take a realistic fan signal (1× and 2× running speed plus noise) and add periodic impacts from a bearing defect: in the unit test `test_bearing_impacts_raise_kurtosis_and_band3`, the kurtosis climbs from −0.82 to +0.85 and the share of energy in band 3 (250–496 Hz) jumps from 0.17 to 0.75, because each impact rings the housing at its 380 Hz resonance. The signal has changed *character*, not just loudness, and that is what shape features are for.

| Feature | Formula (window of N samples, mean removed) | Sensitive to |
|---|---|---|
| RMS | √(Σd²/N) | overall level: imbalance, misalignment |
| Crest factor | max\|d\| / RMS | isolated impacts |
| Excess kurtosis | m₄/m₂² − 3 | impulsiveness: early bearing damage |
| Skewness | m₃/m₂^1.5 | asymmetry: looseness, rubbing, clipping |
| Band 0..3 energy fraction | Hann-windowed FFT, bins 1–15, 16–31, 32–63, 64–127 (~4–59, 62–121, 125–246, 250–496 Hz) | where the energy sits: 1×/2× running speed vs. gear mesh vs. bearing resonances |

Implementation notes that matter on a microcontroller: moments use a two-pass algorithm with double accumulators, because the one-pass formula loses precision in single-precision arithmetic when a 1 g gravity offset sits on top of a 0.03 g vibration; the FFT is an in-place iterative radix-2 transform whose twiddle factors are advanced by recurrence (one `sinf`/`cosf` pair per stage instead of per butterfly); band energies are reported as *fractions* so that they describe the spectral shape independently of the level.

### 4.2 The TinyML autoencoder

In predictive maintenance we rarely have labelled examples of every failure, but we have plenty of data from healthy operation. An autoencoder is trained to squeeze healthy feature vectors through a narrow four-neuron bottleneck and reconstruct them. Anything it has never seen, such as the spiky signature of a damaged bearing, does not fit through the bottleneck, so its reconstruction error rises. The error is the anomaly score.

The training pipeline (`tools/train_autoencoder.py`) is deliberately self-contained, NumPy only:

1. Simulate 6 000 healthy windows from randomised machines (shaft speed 20–40 Hz, varied balance quality and noise floor) using the same signal model as the C generator.
2. Extract features with a NumPy mirror of `features.c`.
3. Train an 8-12-4-12-8 network with Adam.
4. Quantize: int8 weights and activations, int32 biases, one scale per tensor, in the spirit of TensorFlow Lite Micro.
5. Calibrate the threshold on 2 000 held-out healthy windows **using the integer inference path**, so the threshold matches what the device computes: 1.5 × the 99.5th percentile.
6. Emit `model_data.c`, a set of golden test vectors and a [model report](docs/model-report.md).

The C test `test_matches_python_reference` runs the device inference on the golden vectors and checks agreement with Python to 10⁻⁴. If anyone changes the quantization arithmetic on either side, CI fails. The whole model costs 432 bytes of flash and 288 multiply-accumulates per window.

### 4.3 Two detectors are better than one

During development the autoencoder alone turned out to be blind to imbalance at moderate severity: it was trained on a fleet whose normal vibration level varies by a factor of three, so "this fan vibrates twice as hard as last month" still looks healthy *in shape*. The fix mirrors field practice. During commissioning (the first 30 windows after installation) the node learns this machine's baseline RMS; afterwards a level detector reports `rms / (2 × baseline)`, i.e. a doubling of vibration counts as a warning. The health index is the larger of the two normalised detectors:

```
index = max( score / threshold ,  rms / (2 × baseline_rms) )      1.0 = warning, 3.0 = alarm
```

*Worked example:* threshold 1.28, baseline 0.030 g. A window with score 0.40 and RMS 0.075 g yields max(0.31, 1.25) = 1.25: the shape is healthy, but the level has grown by a factor of 2.5. That is the signature of imbalance, and it is caught (see Figure 2). Commissioning may also *raise* the score threshold to mean + 4σ of this site's scores if the machine is naturally rough, but it never lowers it below the factory value, so a machine that is already damaged at installation cannot teach the node that damage is normal.

### 4.4 From noisy scores to trustworthy alerts

Nobody wants to be paged because a forklift drove past. Three layers of judgement sit on top of the index:

- **EWMA smoothing** with α = 0.3.
- **Persistence**: escalating requires three consecutive windows in which *both* the raw index and its EWMA exceed the next level. Using the EWMA alone would let one huge spike drag the average up for several windows and satisfy the counter by itself. The unit test `test_single_spike_does_not_escalate` encodes this exact scenario, and it failed on the first implementation, which is how the rule came about.
- **Hysteresis**: leaving a state requires the smoothed index to drop below 70 % of its entry level, and the state steps down one level at a time (ALARM → WARNING → NORMAL), so the backend always sees a coherent story.

### 4.5 Adaptive duty cycling

The health state drives the measurement period and the reporting rule:

| State | Measure every | Publish | Rationale |
|---|---:|---|---|
| commissioning | 10 s | every window | the installer watches live |
| normal | 60 s | heartbeat every 15 windows, or on change | nothing new to say |
| warning | 10 s | every 3rd window, or on change | watch closely |
| alarm | 2 s | every window | information is now valuable |

Using typical datasheet currents, this brings the average draw in NORMAL state to about 1.7 mA, compared with roughly 40 mA for raw streaming, i.e. about 73 days instead of 3 on a 3 000 mAh pack. The arithmetic, its assumptions and its lessons are in [docs/power-budget.md](docs/power-budget.md). The headline lesson: report-by-exception saves milliamps, a faster model saves microamps.

## 5. Firmware design: tasks, timing and memory

| Task | Priority / core | Deadline | Responsibility |
|---|---|---|---|
| `sampler` | 6 / core 1 | hard: one sample per 1 ms | gptimer ISR notifies the task; the task reads 6 bytes over I2C at 400 kHz (~180 µs); vector magnitude makes it mounting-orientation independent |
| `analytics` | 5 / core 1 | soft: before the next window | `vs_pipeline_process()`; logs its own execution time |
| `uplink` | 4 / core 0 | none | drains the queue to MQTT; may block for seconds without harming sampling |

Some details an embedded reviewer will look for:

- **Interrupt discipline.** The timer ISR does one thing, `vTaskNotifyGiveFromISR`, and requests a context switch only if a higher-priority task was woken. No I2C traffic happens in interrupt context.
- **Power-management locks.** The gptimer holds a PM lock while enabled, which would prevent light sleep. It is therefore enabled only for the ~256 ms of acquisition and disabled between windows, letting automatic light sleep (`CONFIG_PM_ENABLE`, tickless idle) do its job.
- **Double buffering with a depth-1 queue.** The sampler writes into one buffer while analytics reads the other. Because the shortest period (2 s) is three orders of magnitude longer than the analytics time, a buffer is never rewritten while in use; if analytics ever fell behind, the window is dropped and logged rather than corrupted.
- **Missed samples** (I2C error or timeout) are replaced by sample-and-hold and counted, so a flaky wire degrades the data gracefully and visibly.
- **No dynamic allocation in the data path.** Sample buffers, the pipeline state (including the FFT scratch area) and the 64-record queue are static; RAM use is visible in the map file and cannot fragment over months of uptime.
- **Defensive configuration.** Stack canaries, task watchdog, `-Wall -Wextra -Werror` on all project code, and a core-dump partition so that a crash in the field leaves evidence behind.
- **Demo mode** (`CONFIG_VS_DEMO_MODE`, on by default) replaces the sensor with the on-device signal generator. The full pipeline, MQTT and OTA can then be exercised on a bare dev board or in the Wokwi simulator, and faults can be injected at run time over MQTT.

## 6. Connectivity, buffering and OTA

### MQTT topics

| Topic | Direction | Payload |
|---|---|---|
| `vibesentinel/<dev>/status` | node → broker | `online` / `offline` (retained; `offline` is the Last Will) |
| `vibesentinel/<dev>/telemetry` | node → broker | JSON record, QoS 1 |
| `vibesentinel/<dev>/event` | node → broker | state changes, OTA progress |
| `vibesentinel/<dev>/cmd` | broker → node | JSON commands |

A telemetry record looks like this:

```json
{"dev":"vs-a1b2c3","seq":412,"ts":1765400000000,"state":"warning",
 "score":0.8123,"hidx":1.2011,"thr":1.2755,
 "f":{"rms":0.0412,"crest":5.1200,"kurtosis":2.3100,"skewness":0.0800,
      "band0":0.6100,"band1":0.0900,"band2":0.0500,"band3":0.2500}}
```

The sequence number lets the backend detect gaps; the payload is built with `snprintf` into a fixed buffer (no cJSON in the data path), and NaN or infinite values are emitted as `null` because JSON has no representation for them.

### Store-and-forward

When the broker is unreachable, records accumulate in a 64-entry ring buffer. When it is full the *oldest* record is overwritten and a drop counter incremented, on the reasoning that during an outage the most recent data is the most valuable. As an illustration, a two-hour outage in NORMAL state produces eight heartbeats and loses nothing; a day-long outage in ALARM keeps the most recent 64 records.

### OTA with automatic rollback

```mermaid
sequenceDiagram
    participant Op as Operator
    participant N as Node (slot A)
    participant H as HTTPS server
    Op->>N: cmd {"ota":"https://.../vibesentinel.bin"}
    N->>H: GET image (TLS, CA bundle)
    H-->>N: stream into slot B, SHA-256 checked
    N->>N: set boot slot B, reboot
    Note over N: slot B boots as PENDING_VERIFY
    alt self-test passes within 90 s
        N->>N: sensor OK, MQTT up, pipeline ran a window
        N->>N: esp_ota_mark_app_valid_cancel_rollback()
        N-->>Op: event ota_confirmed
    else timeout, crash or watchdog reset
        N->>N: mark invalid, reboot
        Note over N: bootloader returns to slot A
    end
```

The flash layout (`partitions.csv`) drops the factory partition in favour of two equal 1.9 MB OTA slots plus a core-dump partition; the current image uses about half a slot. Non-HTTPS URLs are refused.

## 7. Results

All numbers below come from the committed code and can be regenerated with the commands in section 8.

**Model quality** (per window, integer inference path, from [docs/model-report.md](docs/model-report.md)):

| Fault | Severity 0.10 | 0.25 | 0.50 | 1.00 |
|---|---:|---:|---:|---:|
| Outer-race bearing defect | 7 % | **100 %** | 100 % | 100 % |
| Imbalance (autoencoder alone) | 0 % | 5 % | 58 % | 93 % |
| Looseness | 0.5 % | 0.5 % | 5 % | 76 % |

False-positive rate on healthy validation windows: 0.35 % per window, before the persistence and hysteresis layers.

**End-to-end simulation** (fault onset at window 70, severity ramping to 1.0 over 120 windows, seed 42):

| Scenario | First WARNING | First ALARM | Windows published |
|---|---|---|---|
| Bearing defect | 20 windows after onset (severity 0.17) | 31 windows after onset | 70 % |
| Imbalance | 42 windows after onset (severity 0.36) | not reached (index levels off at 2.4) | 32 % |
| Looseness | 111 windows after onset (severity 0.93) | not reached | 24 % |
| Healthy, 2 000 windows, 9 seeds | no false alert | — | 8 % |

![Simulated imbalance: detected by the site-baseline level detector](docs/img/imbalance_timeline.png)

*Figure 2. Imbalance is a change of level, not of shape. The autoencoder alone flags only 58 % of windows at severity 0.5, but the fused health index enters WARNING as soon as vibration has roughly doubled relative to the commissioning baseline.*

Reading these results honestly: the node is excellent at the failure it was primarily designed for (bearing damage, detected early and unambiguously), good at imbalance thanks to the level detector, and only reliable for looseness once it is severe. Section 12 discusses why and what would improve it.

**Firmware footprint** (ESP-IDF v5.3.2, `-Os`): application image ≈ 0.94 MB including Wi-Fi, TLS and MQTT stacks (50 % of an OTA slot free); static DRAM ≈ 45 KB of 180 KB.

## 8. Getting started

### 8.1 No hardware needed: tests and simulator

```bash
cmake -S host -B build-host -DVS_SANITIZE=ON
cmake --build build-host -j
ctest --test-dir build-host --output-on-failure        # 6 unit suites + 2 simulation checks

./build-host/vs_sim --scenario bearing                 # live ASCII timeline
./build-host/vs_sim --scenario imbalance --csv imb.csv --quiet
python3 tools/plot_sim.py imb.csv imbalance.png        # needs matplotlib
```

A fragment of the simulator output, as the bearing defect grows:

```
 win  sev   state          score  index   0         1.0                 3.0
  85  0.13  normal         1.065   0.73  =======   |                   |
  90  0.17  warning        1.993   1.37  ==========####                |    <- state change
  95  0.22  warning        2.461   2.02  ==========##########          |
 101  0.27  alarm          4.321   3.46  ==========####################!!!!!  <- state change
```

### 8.2 Retrain the model

```bash
pip install numpy
python3 tools/train_autoencoder.py           # rewrites model_data.c, golden vectors, report
python3 tools/train_autoencoder.py --check   # verify the committed files are up to date
```

### 8.3 Build and flash the firmware

Requires [ESP-IDF v5.3](https://docs.espressif.com/projects/esp-idf/en/v5.3.2/esp32/get-started/).

```bash
idf.py set-target esp32
idf.py menuconfig        # "VibeSentinel configuration": Wi-Fi, broker, demo mode, pins
idf.py build flash monitor
```

### 8.4 Try it in the Wokwi simulator

`diagram.json` and `wokwi.toml` describe an ESP32 DevKit with an MPU-6050. Build with `idf.py build`, then start the simulation from the Wokwi VS Code extension. The default Wi-Fi SSID `Wokwi-GUEST` connects without a password, and demo mode generates vibration on the device.

### 8.5 Talk to the node

```bash
# watch everything the node says
mosquitto_sub -h test.mosquitto.org -t 'vibesentinel/#' -v

# demo mode: give the virtual fan a bearing defect, then watch it go to ALARM
mosquitto_pub -h test.mosquitto.org -t vibesentinel/vs-a1b2c3/cmd \
  -m '{"demo_fault":"bearing","severity":0.4}'

# after replacing a bearing: learn the new baseline
mosquitto_pub -h test.mosquitto.org -t vibesentinel/vs-a1b2c3/cmd -m '{"recommission":true}'

# remote update
mosquitto_pub -h test.mosquitto.org -t vibesentinel/vs-a1b2c3/cmd \
  -m '{"ota":"https://example.com/vibesentinel.bin"}'
```

The public test broker is fine for a demo, but anyone can read and write those topics. A real deployment should use `mqtts://` with per-device credentials.

## 9. Hardware

| Part | Purpose | Approx. cost |
|---|---|---:|
| ESP32-DevKitC (ESP32-WROOM-32, 4 MB flash) | MCU, Wi-Fi | $6 |
| GY-521 MPU-6050 breakout | 3-axis accelerometer, ±4 g, 1 kHz | $3 |
| 18650 Li-ion cell + holder, or USB supply | power | $5 |
| M3 stud or strong magnet + rigid enclosure | mechanical coupling to the machine | $3 |

| MPU-6050 | ESP32 |
|---|---|
| VCC | 3V3 |
| GND | GND |
| SDA | GPIO 21 (configurable) |
| SCL | GPIO 22 (configurable) |

Mounting matters more than electronics: a sensor held by double-sided foam tape acts as a mechanical low-pass filter and will never see a 380 Hz bearing resonance. Stud mounting or a rare-earth magnet on a flat, clean surface close to the bearing housing is the norm.

## 10. Testing strategy

| Level | What | Where |
|---|---|---|
| Unit tests | 9 feature tests built on closed-form results (sine moments, FFT of impulse and cosine, Gaussian kurtosis), quantization rounding and saturation, health state machine edge cases (spikes, hysteresis, step-down order, NaN), policy, JSON exactness and overflow, queue order and overwrite | `host/tests/` |
| Cross-language | C inference vs. Python integer reference on golden vectors | `test_autoencoder.c` |
| Integration | full pipeline on synthetic machines; simulator with `--expect-alarm` / `--expect-normal` exit codes | `test_pipeline.c`, `vs_sim` |
| Robustness | AddressSanitizer + UndefinedBehaviorSanitizer on every test run | CI `host-tests` |
| Static analysis | cppcheck; `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror` on the core | CI `static-analysis` |
| Coverage | 91 % lines, 97 % functions of `vs_core` (gcovr) | CI `coverage` |
| Firmware build | demo and sensor variants with ESP-IDF v5.3.2 | CI `firmware` |

The test harness is a single 50-line header (`host/tests/vtest.h`). A heavier framework would have added nothing that the tests need.

## 11. Design decisions and trade-offs

- **Why a portable core instead of writing everything against ESP-IDF?** Testability and honesty. A simulator that runs a Python copy of the algorithm proves only that the Python works. Here `vs_sim` links the very object code that ships in the firmware.
- **Why an autoencoder instead of a classifier?** A classifier needs labelled failures for every machine type. An autoencoder needs only healthy data, which every plant has in abundance, and it flags *novel* faults it was never told about.
- **Why such a small network?** Because the features already do most of the work. Eight well-chosen features and 324 parameters are enough; a bigger model would add flash, RAM and calibration risk without a measurable gain on this data.
- **Why float requantization rather than a pure fixed-point multiplier?** The ESP32 has a hardware FPU, so one float multiply per output is cheap and much easier to audit. For a Cortex-M0 port it is a contained change in one function.
- **Why commissioning can only raise the threshold?** A safety argument. Lowering it on a machine that is already damaged would hide the damage.
- **Why overwrite the oldest record and not the newest?** During an outage the latest data describes the current state of the machine, which is what a technician needs on arrival.
- **Why HTTPS OTA with self-test rather than "flash and hope"?** A node bolted to a pump on a roof must never become a brick. The self-test proves three things a broken image typically cannot do: talk to its sensor, reach the broker, and run its own pipeline.

## 12. Limitations and future work

- **Synthetic data.** The model is trained and evaluated on a physics-inspired simulator, not on recordings of real failing machines. The natural next step is to validate on a public bearing dataset (for example the Case Western Reserve University bearing data) and on a real fan with a deliberately added imbalance mass.
- **Looseness detection is late.** Its signature (harmonics and clipping) overlaps with the variation the model accepts as normal across the fleet. Order-tracked features (harmonic amplitudes at multiples of the measured shaft speed) would separate it much earlier.
- **Single axis magnitude.** Using the vector magnitude makes installation easy but discards direction, which helps distinguish misalignment (axial) from imbalance (radial).
- **Radio idle cost dominates.** A deep-sleep variant that associates only to publish, or a BLE/LoRa radio, would extend battery life from months to years at the cost of command latency.
- **Security hardening.** Flash encryption, secure boot v2 and mutual-TLS MQTT are supported by the platform but not enabled in this demo configuration.

## 13. Repository layout

```
vibesentinel/
├── components/vs_core/          portable analytics library (C11, no ESP-IDF dependency)
│   ├── include/vs/              public headers, each with a design rationale
│   └── src/                     features, autoencoder, model_data (generated), health,
│                                policy, telemetry, siggen, pipeline
├── main/                        ESP-IDF application: tasks, MPU-6050 driver, Wi-Fi/MQTT,
│                                OTA + rollback, command handler, Kconfig
├── host/                        host build: unit tests (tests/) and simulator (sim/)
├── tools/                       train_autoencoder.py, plot_sim.py
├── docs/                        model report, power budget, figures
├── ci/                          sdkconfig fragments for CI firmware variants
├── partitions.csv               A/B OTA layout with core-dump partition
├── sdkconfig.defaults           rollback, power management, TLS bundle, diagnostics
├── diagram.json, wokwi.toml     Wokwi simulation
└── .github/workflows/ci.yml     tests, sanitizers, coverage, cppcheck, model, firmware
```

## License

MIT, see [LICENSE](LICENSE).
