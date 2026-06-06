#!/usr/bin/env python3
"""Plot Exp4 (realistic mixed workload) — tools/policy_bench4.sh output.

    python3 tools/plot_policy4.py policy4.csv out.png

Grouped bars per policy for the four app roles' latency:
  CONTROL (servo), EMERGENCY (relay+buzzer+LED), TELEMETRY (CdS+temp+slow LED),
  BULK (stepper).
Eight different devices contend at once. priority/EDF pull the CONTROL and
EMERGENCY latency down; FIFO/RR let background telemetry+bulk delay them. This
is the qualitative "real workload" companion to the controlled Exp1-3.
"""
import csv
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

src = sys.argv[1] if len(sys.argv) > 1 else "policy4.csv"
out = sys.argv[2] if len(sys.argv) > 2 else "4_mixed.png"

rows = list(csv.DictReader(open(src)))
pol = [r["policy"] for r in rows]
control = [float(r["control_ms"] or 0) for r in rows]
alarm = [float(r["alarm_ms"] or 0) for r in rows]
telem = [float(r["telem_ms"] or 0) for r in rows]
bulk = [float(r["bulk_ms"] or 0) for r in rows]

x = np.arange(len(pol))
w = 0.2
fig, ax = plt.subplots(figsize=(11, 5))
ax.bar(x - 1.5 * w, control, w, label="CONTROL (servo)",            color="#e8590c")
ax.bar(x - 0.5 * w, alarm,   w, label="EMERGENCY (relay+buzzer+LED)", color="#f08c00")
ax.bar(x + 0.5 * w, telem,   w, label="TELEMETRY (CdS+temp+slow LED)", color="#1c7ed6")
ax.bar(x + 1.5 * w, bulk,    w, label="BULK (stepper)",             color="#adb5bd")
ax.set_xticks(x)
ax.set_xticklabels(pol)
ax.set_yscale("log")                 # latencies span ~2ms (protected) to ~3s (sacrificed bulk)
ax.set_ylim(top=ax.get_ylim()[1] * 15)   # headroom so the legend sits above the tall bars
ax.set_ylabel("mean latency (ms, log scale)")
ax.set_title("Exp4: mixed-workload LIVE DEMO (8 devices, open-loop) — priority/EDF keep "
             "CONTROL & EMERGENCY crisp,\nsacrificing BULK; FIFO/RR level everyone high")
ax.legend(ncol=2, fontsize=9, loc="upper left")
fig.tight_layout()
fig.savefig(out, dpi=120)
print("wrote", out)
