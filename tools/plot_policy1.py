#!/usr/bin/env python3
"""Plot the hardware policy experiment (tools/policy_bench1.sh output).

    python3 tools/plot_policy1.py policy.csv out.png

Left panel: an urgent client's latency vs the bulk clients', per policy — the
priority/EDF policies jump the urgent request ahead so its latency collapses
while bulk is unaffected. Right panel: global mean turnaround per policy.
All requests traverse the full two-tier path: app -> daemon (policy) -> bus
-> remote node -> back.
"""
import csv
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

src = sys.argv[1] if len(sys.argv) > 1 else "policy.csv"
out = sys.argv[2] if len(sys.argv) > 2 else "1_priority.png"

rows = list(csv.DictReader(open(src)))
pol = [r["policy"] for r in rows]
urgent = [float(r["urgent_ms"]) for r in rows]
bulk = [float(r["bulk_ms"]) for r in rows]
glob = [float(r["global_ms"]) for r in rows]

fav = [p in ("priority", "edf") for p in pol]          # the policies that win
x = np.arange(len(pol))
w = 0.38

fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12, 4.6))

b1 = ax1.bar(x - w / 2, urgent, w, label="urgent client (pri=9, deadline 150 ms)",
             color="#e8590c")
b2 = ax1.bar(x + w / 2, bulk, w, label="bulk clients (pri=0)", color="#ced4da")
ax1.bar_label(b1, fmt="%.0f", padding=2, fontsize=8)
ax1.set_xticks(x)
ax1.set_xticklabels(pol)
ax1.set_ylabel("mean latency (ms)")
ax1.set_title("Urgent vs bulk client latency, by scheduling policy")
ax1.legend(loc="upper right", fontsize=9)
ax1.margins(y=0.18)

bars = ax2.bar(x, glob, color=["#1c7ed6" if f else "#ced4da" for f in fav])
ax2.bar_label(bars, fmt="%.0f", padding=2, fontsize=8)
ax2.set_xticks(x)
ax2.set_xticklabels(pol)
ax2.set_ylabel("global mean turnaround (ms)")
ax2.set_title("Overall mean turnaround (all requests)")
ax2.margins(y=0.18)

fig.suptitle("Scheduling policy on real hardware — app → daemon → single-wire bus → remote node",
             fontsize=12, y=1.02)
fig.tight_layout()
fig.savefig(out, dpi=130, bbox_inches="tight")
print("wrote", out)
