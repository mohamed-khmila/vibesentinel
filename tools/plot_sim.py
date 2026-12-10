#!/usr/bin/env python3
"""Plot a vs_sim CSV: fault severity, health index and state over time.

    ./build-host/vs_sim --scenario bearing --csv bearing.csv --quiet
    python3 tools/plot_sim.py bearing.csv docs/img/bearing_timeline.png
"""
import csv
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

COLORS = {"commissioning": "#9e9e9e", "normal": "#2e7d32", "warning": "#f9a825", "alarm": "#c62828"}


def main(src: str, dst: str) -> None:
    rows = list(csv.DictReader(open(src)))
    w = [int(r["window"]) for r in rows]
    sev = [float(r["severity"]) for r in rows]
    idx = [float(r["health_index"]) for r in rows]
    states = [r["state"] for r in rows]

    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(10, 5.5), sharex=True,
                                   gridspec_kw={"height_ratios": [3, 1]})
    ax1.plot(w, idx, color="#1565c0", lw=1.8, label="smoothed health index")
    ax1.axhline(1.0, color=COLORS["warning"], ls="--", lw=1, label="warning level (1.0)")
    ax1.axhline(3.0, color=COLORS["alarm"], ls="--", lw=1, label="alarm level (3.0)")
    ax1.set_ylabel("health index")
    ax1.set_ylim(bottom=0)
    ax1b = ax1.twinx()
    ax1b.fill_between(w, sev, color="#6a1b9a", alpha=0.12, label="injected fault severity")
    ax1b.set_ylim(0, 1.05)
    ax1b.set_ylabel("fault severity")
    h1, l1 = ax1.get_legend_handles_labels()
    h2, l2 = ax1b.get_legend_handles_labels()
    ax1.legend(h1 + h2, l1 + l2, loc="upper left", fontsize=8, frameon=False)
    ax1.set_title("VibeSentinel host simulation: the real firmware pipeline watching a degrading machine")

    for i, s in enumerate(states):
        ax2.axvspan(w[i] - 0.5, w[i] + 0.5, color=COLORS.get(s, "#000"), lw=0)
    ax2.set_yticks([])
    ax2.set_xlabel("window")
    ax2.set_ylabel("state")
    handles = [plt.Rectangle((0, 0), 1, 1, color=c) for c in COLORS.values()]
    ax2.legend(handles, COLORS.keys(), ncol=4, fontsize=8, loc="upper center",
               bbox_to_anchor=(0.5, -0.45), frameon=False)
    fig.tight_layout()
    fig.savefig(dst, dpi=130)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
