#!/usr/bin/env python3
"""Plot the field-bus load sweep produced by `bus_sim sweep`.

Reads the CSV (header:
  util,<pol>_miss,<pol>_sd,...,<pol>_max,...,theory_wcrt)
from a file or stdin and draws two panels vs offered bus load, one line per
policy (mean over the seeds, with a +/-1 std band on the miss panel):
  (1) observed worst-case response of the critical control stream (log axis),
      against the deadline and the analytical 2*frame bound;
  (2) critical-class deadline-miss rate.

Usage:
  ./build/sim/bus_sim sweep | python3 sim/plot_sweep.py -o sim/sweep.png
  python3 sim/plot_sweep.py sweep.csv            # read file, show window
"""
import argparse
import csv
import sys

STYLE = {
    "fifo": ("#C44E52", "o", "FIFO"),
    "rr":   ("#DD8452", "^", "round-robin"),
    "pri":  ("#55A868", "v", "priority"),
    "edf":  ("#4C72B0", "s", "EDF"),
}


def read_rows(path):
    f = open(path) if path else sys.stdin
    try:
        return [r for r in csv.DictReader(f) if r.get("util")]
    finally:
        if path:
            f.close()


def col(rows, key):
    return [float(r[key]) for r in rows]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("csv", nargs="?", help="CSV file (default: stdin)")
    ap.add_argument("-o", "--out", help="output image (default: show window)")
    ap.add_argument("--deadline", type=float, default=20.0,
                    help="control deadline in ms (reference line)")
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

    cols = rows[0].keys()
    pols = [p for p in STYLE if f"{p}_miss" in cols]
    pols += [c[:-5] for c in cols
             if c.endswith("_miss") and c[:-5] not in pols]

    util = col(rows, "util")
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11, 4.5))

    for p in pols:
        color, marker, label = STYLE.get(p, ("#888", "x", p))
        # panel 1: observed worst-case response
        ax1.plot(util, col(rows, f"{p}_max"), marker + "-",
                 color=color, label=label, markersize=5)
        # panel 2: mean miss% with +/-1 std band
        mean = col(rows, f"{p}_miss")
        ax2.plot(util, mean, marker + "-", color=color, label=label, markersize=5)
        if f"{p}_sd" in cols:
            sd = col(rows, f"{p}_sd")
            lo = [m - s for m, s in zip(mean, sd)]
            hi = [m + s for m, s in zip(mean, sd)]
            ax2.fill_between(util, lo, hi, color=color, alpha=0.18)

    ax1.axhline(args.deadline, ls="--", color="#333",
                label=f"deadline ({args.deadline:.0f} ms)")
    if "theory_wcrt" in cols:
        ax1.axhline(col(rows, "theory_wcrt")[0], ls=":", color="#000",
                    label="theory: 2x frame")
    ax1.set_yscale("log")
    ax1.set_title("Critical stream — worst-case response")
    ax1.set_xlabel("offered bus load (%)")
    ax1.set_ylabel("worst-case response (ms, log)")
    ax1.legend(fontsize=8)
    ax1.grid(alpha=0.3, which="both")

    ax2.set_title("Critical stream — deadline-miss rate (mean +/- std)")
    ax2.set_xlabel("offered bus load (%)")
    ax2.set_ylabel("deadline misses (%)")
    ax2.legend(fontsize=8)
    ax2.grid(alpha=0.3)

    fig.suptitle("Single-wire bus: deadline-/priority-aware scheduling "
                 "protects critical traffic")
    fig.tight_layout()

    if args.out:
        fig.savefig(args.out, dpi=120)
        print(f"wrote {args.out}")
    else:
        plt.show()


if __name__ == "__main__":
    main()
