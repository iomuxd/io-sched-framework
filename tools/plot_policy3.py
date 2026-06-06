#!/usr/bin/env python3
"""Plot Exp3 (schedulability / utilization bound) — tools/policy_bench3.sh output.

    python3 tools/plot_policy3.py policy6.csv out.png

The PREEMPTIVE textbook would have EDF schedulable to U=1 and RM only to
n(2^(1/n)-1) ≈ 0.76, i.e. EDF strictly better. This daemon is NON-PREEMPTIVE,
and the hardware INVERTS that: EDF collapses FIRST, at U≈0.6 (below even the RM
bound), while fixed-priority RM keeps its high-priority tasks safe past U=1. The
U axis is normalized by the MEASURED real capacity of this workload (≈63 req/s,
the saturation throughput of the 4 concurrent clients — not the single-client
~50), so U=1 means "offered = real capacity".

Left: aggregate deadline-miss% (mean over the 4 tasks) vs total utilization U.
Both schedulable below ≈0.6; then EDF's mean miss jumps to ~all-tasks (domino)
while RM's plateaus around half (it only sheds the low-priority tasks). Right:
per-task miss% at U=1.0 (offered = capacity) — EDF DOMINO (every task misses ≈
equally) vs RM GRACEFUL degradation (short-period/high-priority t1,t2 stay safe;
long-period t3,t4 absorb the overload). All tasks share one uniform-service
(CdS) device, periodic, deadline = period.
"""
import csv
import sys
from collections import defaultdict

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

src = sys.argv[1] if len(sys.argv) > 1 else "policy6.csv"
out = sys.argv[2] if len(sys.argv) > 2 else "3_schedulability.png"

rows = list(csv.DictReader(open(src)))

# aggregate (mean) miss% per (policy, U)
agg = defaultdict(list)
for r in rows:
    agg[(r["policy"], float(r["U"]))].append(float(r["miss_pct"] or 0))

def curve(pol):
    us = sorted({u for (p, u) in agg if p == pol})
    return us, [float(np.mean(agg[(pol, u)])) for u in us]

LABEL = {"priority": "Rate-Monotonic (fixed pri)", "edf": "EDF"}
COLOR = {"priority": "#e8590c", "edf": "#1c7ed6"}
n = 4
rm_bound = n * (2 ** (1.0 / n) - 1)        # ~0.757 for n=4

fig, (axl, axr) = plt.subplots(1, 2, figsize=(13, 5))

for pol in ("priority", "edf"):
    if any(p == pol for (p, _) in agg):
        us, ms = curve(pol)
        axl.plot(us, ms, "o-", color=COLOR[pol], label=LABEL[pol])
axl.axvline(1.0, color="#1c7ed6", ls=":", lw=1.2,
            label="U = 1 (preemptive EDF bound — not reached)")
axl.axvline(rm_bound, color="#e8590c", ls=":", lw=1.2,
            label=f"RM bound ≈ {rm_bound:.2f}")
axl.set_xlabel("total utilization  U = Σ Cᵢ·rateᵢ")
axl.set_ylabel("mean deadline-miss (%)")
axl.set_title("Schedulability: miss% vs utilization")
axl.set_ylim(-3, 103)
axl.legend(fontsize=9)
axl.grid(True, alpha=0.3)

# per-task miss% at U closest to 1.0 (offered = capacity) — cleanest split
us_all = sorted({float(r["U"]) for r in rows})
utgt = min(us_all, key=lambda u: abs(u - 1.0))
tasks = sorted({r["task"] for r in rows})
x = np.arange(len(tasks))
w = 0.38
for k, pol in enumerate(("priority", "edf")):
    vals = []
    for t in tasks:
        v = [float(r["miss_pct"] or 0) for r in rows
             if r["policy"] == pol and float(r["U"]) == utgt and r["task"] == t]
        vals.append(v[0] if v else 0.0)
    axr.bar(x + (k - 0.5) * w, vals, w, color=COLOR[pol], label=LABEL[pol])
axr.set_xticks(x)
axr.set_xticklabels([f"{t}\n(T{'↑' if t == tasks[-1] else ''})" for t in tasks])
axr.set_xlabel("task  (t1 = shortest period / highest RM priority → t4 = longest)")
axr.set_ylabel("deadline-miss (%)")
axr.set_title(f"At U = {utgt:g} (offered = capacity): EDF domino vs RM graceful")
axr.set_ylim(0, 125)                 # headroom band at top for a 1-row legend above the bars
axr.legend(fontsize=9, ncol=2, loc="upper center")
axr.grid(True, axis="y", alpha=0.3)

fig.suptitle("Exp3: NON-PREEMPTIVE schedulability — textbook inverted: EDF collapses "
             "first (U≈0.6), fixed-priority (RM) protects high-priority past U=1", fontsize=12)
fig.tight_layout(rect=(0, 0, 1, 0.96))
fig.savefig(out, dpi=120)
print("wrote", out)
