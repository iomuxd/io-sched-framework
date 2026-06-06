#!/usr/bin/env python3
"""Plot Exp2 (open-loop overload sweep) — tools/policy_bench2.sh output.

    python3 tools/plot_policy2.py policy5.csv out.png

One line per policy. Left: the urgent stream's deadline-miss% vs the background
OFFERED rate (Hz). Right: its p99 turnaround. Because loadgen_open submits at a
fixed rate regardless of completions, past the link's capacity (~50 req/s here)
the daemon queue genuinely overflows: FIFO lets the urgent stream miss its 100ms
deadline (miss% climbs, p99 blows up), while priority/EDF order by urgency and
hold it near 0. RR also holds here — but only because the background is a single
client, so RR's per-client fairness hands the urgent client ~half the bandwidth
(it would collapse if the background were split across many clients). This is
the on-hardware analog of sim/plot_sweep's load sweep — the regime the
closed-loop Exp1 cannot reach.
"""
import csv
import sys
from collections import defaultdict

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

src = sys.argv[1] if len(sys.argv) > 1 else "policy5.csv"
out = sys.argv[2] if len(sys.argv) > 2 else "2_overload.png"

rows = list(csv.DictReader(open(src)))
miss = defaultdict(list)
p99 = defaultdict(list)
rate = defaultdict(list)
for r in rows:
    pol = r["policy"]
    rate[pol].append(float(r["bg_rate"]))
    miss[pol].append(float(r["urgent_miss_pct"] or 0))
    p99[pol].append(float(r["urgent_p99_ms"] or 0))

STYLE = {
    "fifo":     ("#e8590c", "o-"),
    "priority": ("#2f9e44", "s-"),
    "edf":      ("#1c7ed6", "^-"),
    "rr":       ("#adb5bd", "d-"),
}
order = [p for p in ("fifo", "priority", "edf", "rr") if p in rate]

fig, (axm, axp) = plt.subplots(1, 2, figsize=(12, 5))
for pol in order:
    color, ls = STYLE.get(pol, ("#000000", "o-"))
    axm.plot(rate[pol], miss[pol], ls, color=color, label=pol)
    axp.plot(rate[pol], p99[pol], ls, color=color, label=pol)

axm.set_xlabel("background offered rate (Hz)")
axm.set_ylabel("urgent deadline-miss (%)")
axm.set_title("Urgent miss% vs offered load")
axm.set_ylim(-5, 105)
axm.legend()
axm.grid(True, alpha=0.3)

axp.set_xlabel("background offered rate (Hz)")
axp.set_ylabel("urgent p99 turnaround (ms)")
axp.set_title("Urgent p99 latency vs offered load")
axp.axhline(100, color="#868e96", ls=":", lw=1, label="100ms deadline")
axp.legend()
axp.grid(True, alpha=0.3)

fig.suptitle("Exp2: OPEN-LOOP overload — urgent stream (pri9, 100ms dl, 5Hz) vs background flood",
             fontsize=12)
fig.tight_layout(rect=(0, 0, 1, 0.96))
fig.savefig(out, dpi=120)
print("wrote", out)
