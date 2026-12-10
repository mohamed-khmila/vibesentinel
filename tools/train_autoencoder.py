#!/usr/bin/env python3
"""Train, quantize and export the VibeSentinel anomaly-detection autoencoder.

This script is the "factory" half of the TinyML pipeline:

1. Simulate thousands of healthy vibration windows across a range of machines
   (shaft speeds 20-40 Hz, different balance quality and noise floors).
2. Extract the same eight features the firmware computes (features.c).
3. Train a small 8-6-3-6-8 dense autoencoder in plain NumPy (no TensorFlow:
   the network is tiny and a self-contained script is easier to audit).
4. Quantize it to int8 (weights, activations) with int32 biases.
5. Calibrate an anomaly threshold on held-out healthy data, *using the integer
   inference path*, so the threshold matches what the device will compute.
6. Evaluate detection rates on simulated faults at several severities.
7. Emit ``components/vs_core/src/model_data.c`` plus golden test vectors
   ``host/tests/golden_vectors.h`` and a metrics report ``docs/model-report.md``.

Run:  python3 tools/train_autoencoder.py            (deterministic, seed 7)
      python3 tools/train_autoencoder.py --check    (CI: fail if outputs drift)
"""
from __future__ import annotations

import argparse
import datetime as _dt
import pathlib
import sys

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parents[1]
FS = 1000.0
N = 256
NUM_FEATURES = 8
FEATURE_NAMES = ["rms", "crest", "kurtosis", "skewness", "band0", "band1", "band2", "band3"]
BANDS = [(1, 15), (16, 31), (32, 63), (64, 127)]
LAYERS = [8, 12, 4, 12, 8]
CLIP = 8.0
MODEL_VERSION = "ae-8-12-4-12-8-v1"

FAULTS = ["none", "imbalance", "bearing_outer_race", "looseness"]


# --------------------------------------------------------------------------
# Signal model: NumPy mirror of components/vs_core/src/siggen.c
# --------------------------------------------------------------------------
def random_machine(rng: np.random.Generator) -> dict:
    a1 = rng.uniform(0.02, 0.06)
    return dict(
        shaft_hz=rng.uniform(20.0, 40.0),
        a1=a1,
        a2=a1 * rng.uniform(0.1, 0.3),
        noise_sd=rng.uniform(0.01, 0.03),
    )


def synth_window(rng: np.random.Generator, m: dict, fault: str = "none", severity: float = 0.0) -> np.ndarray:
    t0 = rng.uniform(0.0, 100.0)
    t = t0 + np.arange(N) / FS
    w = 2.0 * np.pi * m["shaft_hz"]
    p1, p2 = rng.uniform(0, 2 * np.pi, 2)
    s = float(np.clip(severity, 0.0, 1.0))
    a1 = m["a1"] * (1.0 + 4.0 * s) if fault == "imbalance" else m["a1"]
    x = a1 * np.sin(w * t + p1) + m["a2"] * np.sin(2 * w * t + p2)
    if fault == "looseness" and s > 0:
        for h in range(3, 7):
            x += 0.6 * s * m["a1"] * np.sin(h * w * t + h * p1)
        x = np.minimum(x, m["a1"] * (1.0 - 0.7 * s))
    if fault == "bearing_outer_race" and s > 0:
        period = 1.0 / (3.58 * m["shaft_hz"])
        since = np.mod(t, period)
        x += 0.8 * s * np.exp(-since / 0.003) * np.sin(2 * np.pi * 380.0 * since)
    return (1.0 + x + m["noise_sd"] * rng.standard_normal(N)).astype(np.float32)


# --------------------------------------------------------------------------
# Features: NumPy mirror of components/vs_core/src/features.c
# --------------------------------------------------------------------------
_HANN = (0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / (N - 1))).astype(np.float64)


def features(x: np.ndarray) -> np.ndarray:
    x = x.astype(np.float64)
    d = x - x.mean()
    m2, m3, m4 = (d**2).mean(), (d**3).mean(), (d**4).mean()
    rms = np.sqrt(m2)
    if m2 < 1e-12:
        return np.array([rms, 0, 0, 0, 0, 0, 0, 0], dtype=np.float64)
    spec = np.fft.fft(d * _HANN)
    p = np.abs(spec) ** 2
    band = np.array([p[lo : hi + 1].sum() for lo, hi in BANDS])
    frac = band / band.sum() if band.sum() > 0 else np.zeros(4)
    return np.concatenate([[rms, np.abs(d).max() / rms, m4 / m2**2 - 3.0, m3 / m2**1.5], frac])


def dataset(rng, n, fault="none", severity=0.0):
    return np.stack([features(synth_window(rng, random_machine(rng), fault, severity)) for _ in range(n)])


# --------------------------------------------------------------------------
# Float autoencoder trained with Adam
# --------------------------------------------------------------------------
class AE:
    def __init__(self, rng):
        self.W = [rng.normal(0, np.sqrt(2.0 / i), (o, i)) for i, o in zip(LAYERS[:-1], LAYERS[1:])]
        self.b = [np.zeros(o) for o in LAYERS[1:]]

    def forward(self, x):
        acts = [x]
        for l, (W, b) in enumerate(zip(self.W, self.b)):
            z = acts[-1] @ W.T + b
            acts.append(np.maximum(z, 0) if l < len(self.W) - 1 else z)
        return acts

    def train(self, X, epochs, lr, rng, batch=128):
        mW = [np.zeros_like(w) for w in self.W]; vW = [np.zeros_like(w) for w in self.W]
        mb = [np.zeros_like(b) for b in self.b]; vb = [np.zeros_like(b) for b in self.b]
        b1, b2, eps, step = 0.9, 0.999, 1e-8, 0
        for ep in range(epochs):
            idx = rng.permutation(len(X))
            for k in range(0, len(X), batch):
                xb = X[idx[k : k + batch]]
                acts = self.forward(xb)
                grad = 2.0 * (acts[-1] - xb) / xb.size
                step += 1
                for l in reversed(range(len(self.W))):
                    if l < len(self.W) - 1:
                        grad = grad * (acts[l + 1] > 0)
                    gW = grad.T @ acts[l]
                    gb = grad.sum(0)
                    grad = grad @ self.W[l]
                    for P, G, M, V in ((self.W, gW, mW, vW), (self.b, gb, mb, vb)):
                        M[l] = b1 * M[l] + (1 - b1) * G
                        V[l] = b2 * V[l] + (1 - b2) * G * G
                        mh = M[l] / (1 - b1**step)
                        vh = V[l] / (1 - b2**step)
                        P[l] -= lr * mh / (np.sqrt(vh) + eps)
            if ep % 100 == 0 or ep == epochs - 1:
                loss = ((self.forward(X)[-1] - X) ** 2).mean()
                print(f"  epoch {ep:4d}  loss {loss:.5f}")


# --------------------------------------------------------------------------
# Integer reference: must match components/vs_core/src/autoencoder.c exactly
# --------------------------------------------------------------------------
def q8(real, scale):
    q = np.asarray(real, dtype=np.float32) / np.float32(scale)
    q = np.where(q >= 0, np.floor(q + np.float32(0.5)), -np.floor(-q + np.float32(0.5)))
    return np.clip(q, -127, 127).astype(np.int32)


class QModel:
    def __init__(self, ae: AE, mean, std, calib):
        self.mean = mean.astype(np.float32)
        self.std = std.astype(np.float32)
        self.in_scale = np.float32(CLIP / 127.0)
        acts = ae.forward(np.clip((calib - mean) / std, -CLIP, CLIP))
        self.layers = []
        in_scale = self.in_scale
        for l, (W, b) in enumerate(zip(ae.W, ae.b)):
            w_scale = np.float32(np.abs(W).max() / 127.0)
            out_scale = np.float32(max(np.percentile(np.abs(acts[l + 1]), 99.9), 1e-3) / 127.0)
            wq = q8(W, w_scale)
            bq = np.round(b / (float(in_scale) * float(w_scale))).astype(np.int64)
            self.layers.append(dict(w=wq, b=bq, w_scale=w_scale, out_scale=out_scale, relu=int(l < len(ae.W) - 1)))
            in_scale = out_scale
        self.threshold = None

    def score(self, F):
        z = np.clip(((F.astype(np.float32) - self.mean) / self.std).astype(np.float32), -CLIP, CLIP)
        a = q8(z, self.in_scale)
        in_scale = self.in_scale
        for L in self.layers:
            acc = a @ L["w"].T + L["b"]
            real = acc.astype(np.float32) * np.float32(in_scale * L["w_scale"])
            if L["relu"]:
                real = np.maximum(real, 0)
            a = q8(real, L["out_scale"])
            in_scale = L["out_scale"]
        rec = a.astype(np.float32) * np.float32(in_scale)
        return ((z - rec) ** 2).mean(axis=1)


# --------------------------------------------------------------------------
# Code generation
# --------------------------------------------------------------------------
def c_floats(v):
    return ", ".join(f"{float(x):.9g}f" for x in v)


def emit_model_c(q: QModel) -> str:
    out = [
        "/* AUTO-GENERATED by tools/train_autoencoder.py -- do not edit by hand. */",
        f"/* Model {MODEL_VERSION}; regenerate with: python3 tools/train_autoencoder.py */",
        '#include "vs/autoencoder.h"', "",
    ]
    for i, L in enumerate(q.layers):
        out.append(f"static const int8_t k_w{i}[] = {{{', '.join(str(int(x)) for x in L['w'].ravel())}}};")
        out.append(f"static const int32_t k_b{i}[] = {{{', '.join(str(int(x)) for x in L['b'])}}};")
    out += ["", "static const vs_qdense_t k_layers[] = {"]
    for i, L in enumerate(q.layers):
        o, n = L["w"].shape
        out.append(
            f"    {{.in_dim = {n}u, .out_dim = {o}u, .relu = {L['relu']}u, .w = k_w{i}, .b = k_b{i}, "
            f".w_scale = {float(L['w_scale']):.9g}f, .out_scale = {float(L['out_scale']):.9g}f}},"
        )
    out += [
        "};", "",
        "const vs_ae_model_t vs_default_model = {",
        f"    .feat_mean = {{{c_floats(q.mean)}}},",
        f"    .feat_std = {{{c_floats(q.std)}}},",
        f"    .in_scale = {float(q.in_scale):.9g}f,",
        f"    .clip = {CLIP:.1f}f,",
        f"    .num_layers = {len(q.layers)}u,",
        "    .layers = k_layers,",
        f"    .threshold = {float(q.threshold):.9g}f,",
        f'    .version = "{MODEL_VERSION}",',
        "};", "",
    ]
    return "\n".join(out)


def emit_golden_h(F, scores) -> str:
    rows = ",\n".join(f"    {{{{{c_floats(f)}}}}}" for f in F)
    return "\n".join([
        "/* AUTO-GENERATED by tools/train_autoencoder.py: Python integer reference */",
        "#ifndef GOLDEN_VECTORS_H", "#define GOLDEN_VECTORS_H", '#include "vs/features.h"',
        f"#define GOLDEN_COUNT {len(F)}u",
        f"static const vs_features_t k_golden_in[GOLDEN_COUNT] = {{\n{rows}\n}};",
        f"static const float k_golden_score[GOLDEN_COUNT] = {{{c_floats(scores)}}};",
        "#endif", "",
    ])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--epochs", type=int, default=600)
    ap.add_argument("--check", action="store_true", help="fail if generated files differ from the repo")
    ap.add_argument("--out-dir", type=pathlib.Path, default=ROOT,
                    help="write generated files under this root instead of the repo (CI smoke test)")
    args = ap.parse_args()
    rng = np.random.default_rng(args.seed)

    print("[1/6] simulating healthy machines")
    X_train = dataset(rng, 6000)
    X_val = dataset(rng, 2000)
    mean, std = X_train.mean(0), X_train.std(0) + 1e-9

    print("[2/6] training float autoencoder")
    ae = AE(rng)
    ae.train(np.clip((X_train - mean) / std, -CLIP, CLIP), args.epochs, 3e-3, rng)

    print("[3/6] quantizing to int8")
    q = QModel(ae, mean, std, X_train[:2000])

    print("[4/6] calibrating threshold on held-out healthy data (integer path)")
    val_scores = q.score(X_val)
    p995 = float(np.percentile(val_scores, 99.5))
    q.threshold = np.float32(1.5 * p995)
    fpr = float((val_scores > q.threshold).mean())
    print(f"  p99.5 = {p995:.4f}  threshold = {q.threshold:.4f}  window FPR = {fpr:.4%}")

    print("[5/6] evaluating fault detection")
    eval_rng = np.random.default_rng(args.seed + 1000)
    rows = []
    for fault in FAULTS[1:]:
        for sev in (0.1, 0.25, 0.5, 1.0):
            s = q.score(dataset(eval_rng, 400, fault, sev))
            rows.append((fault, sev, float((s > q.threshold).mean()), float(np.median(s))))
            print(f"  {fault:20s} severity {sev:4.2f}: detected {rows[-1][2]:6.1%}  median score {rows[-1][3]:8.3f}")

    print("[6/6] writing generated files")
    gold_rng = np.random.default_rng(args.seed + 2000)
    G = np.vstack([dataset(gold_rng, 4), dataset(gold_rng, 2, "bearing_outer_race", 0.6),
                   dataset(gold_rng, 1, "imbalance", 0.8), dataset(gold_rng, 1, "looseness", 0.8)]).astype(np.float32)
    out = args.out_dir.resolve()
    outputs = {
        out / "components/vs_core/src/model_data.c": emit_model_c(q),
        out / "host/tests/golden_vectors.h": emit_golden_h(G, q.score(G)),
        out / "docs/model-report.md": report(q, p995, fpr, rows, len(X_train), len(X_val)),
    }
    drift = []
    for path, text in outputs.items():
        if args.check:
            if not path.exists() or path.read_text() != text:
                drift.append(path)
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
            print(f"  wrote {path}")
    if drift:
        print("Generated files are out of date:", *[str(p) for p in drift], sep="\n  ")
        return 1
    return 0


def report(q, p995, fpr, rows, n_train, n_val) -> str:
    lines = [
        "# Model report (auto-generated)",
        "",
        f"Model `{MODEL_VERSION}`, produced by `tools/train_autoencoder.py`. Every number below is",
        "computed with the **int8 integer inference path**, i.e. what the ESP32 actually runs.",
        "",
        f"- Training windows (healthy): {n_train}; validation windows (healthy): {n_val}",
        f"- Architecture: {' -> '.join(map(str, LAYERS))}, ReLU hidden layers, linear output",
        f"- Parameters: {sum(L['w'].size + L['b'].size for L in q.layers)} "
        f"(~{sum(L['w'].size for L in q.layers) + 4 * sum(L['b'].size for L in q.layers)} bytes of flash)",
        f"- 99.5th percentile of healthy scores: {p995:.4f}",
        f"- Threshold (1.5 x p99.5): {float(q.threshold):.4f}",
        f"- Per-window false-positive rate on healthy validation data: {fpr:.3%}",
        "",
        "Note that the health state machine (EWMA + 3-window confirmation) sits on top of",
        "these per-window decisions, so the rate of false *alerts* is far lower than the",
        "per-window rate above.",
        "",
        "## Per-window detection rate on simulated faults",
        "",
        "| Fault | Severity | Windows flagged | Median score |",
        "|---|---:|---:|---:|",
    ]
    lines += [f"| {f} | {s:.2f} | {d:.1%} | {m:.3f} |" for f, s, d, m in rows]
    lines += ["", "Severity 0.1 is deliberately at the edge of detectability: it shows where",
              "the model's sensitivity ends instead of only advertising easy cases.", ""]
    return "\n".join(lines)


if __name__ == "__main__":
    sys.exit(main())
