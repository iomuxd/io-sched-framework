#!/usr/bin/env python3
"""Plot scheduling-policy benchmark results.

Reads the CSV emitted by sched_bench (header:
  policy,served,missed,avg_wait_ms,avg_turn_ms,miss_pct,makespan_ms)
from a file argument or stdin, and writes a grouped bar chart comparing the
policies on the three key metrics.

Usage:
    ./build/bench/sched_bench | python3 bench/plot.py -o bench/results.png
    python3 bench/plot.py results.csv          # read from file, show window
"""
import argparse
import csv
import sys


def read_rows(path):
    f = open(path) if path else sys.stdin
    try:
        return list(csv.DictReader(f))
    finally:
        if path:
            f.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("csv", nargs="?", help="CSV file (default: stdin)")
    ap.add_argument("-o", "--out", help="output image path (default: show window)")
    args = ap.parse_args()

    rows = read_rows(args.csv)
    if not rows:
        sys.exit("no data on input")

    try:
        import matplotlib
        if args.out:
            matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        sys.exit("matplotlib is required: pip install matplotlib")

    policies = [r["policy"] for r in rows]
    metrics = [
        ("avg_wait_ms", "Avg wait (ms)"),
        ("avg_turn_ms", "Avg turnaround (ms)"),
        ("miss_pct",    "Deadline miss (%)"),
    ]

    fig, axes = plt.subplots(1, len(metrics), figsize=(4 * len(metrics), 4.5))
    for ax, (key, label) in zip(axes, metrics):
        values = [float(r[key]) for r in rows]
        ax.bar(policies, values, color="#4C72B0")
        ax.set_title(label)
        ax.set_ylabel(label)
        ax.tick_params(axis="x", rotation=45)
        for i, v in enumerate(values):
            ax.text(i, v, f"{v:.1f}", ha="center", va="bottom", fontsize=8)

    fig.suptitle("Scheduling policy comparison")
    fig.tight_layout()

    if args.out:
        fig.savefig(args.out, dpi=120)
        print(f"wrote {args.out}")
    else:
        plt.show()


if __name__ == "__main__":
    main()
