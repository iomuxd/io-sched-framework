#!/bin/bash
# policy_bench2.sh <port> [dur_s]      (override rates with: RATES="10 20 .." ...)
# Sweeps the background arrival RATE (open-loop, run_exp2.sh) for the four
# load-sweep policies and emits a CSV:
#   policy, bg_rate, urgent_miss_pct, urgent_p99_ms, urgent_avg_ms, thru
# The urgent stream is fixed (pri 9, 100 ms deadline, 5 Hz); only the background
# flood rate changes. priority/EDF should hold urgent miss% near 0 well past the
# rate where FIFO/RR collapse — the hardware version of the sim's load sweep.
set -u
PORT="${1:-/dev/ttyAMA0}"
DUR="${2:-8}"
RATES=(${RATES:-10 20 30 40 50 60 70 80})
HERE="$(dirname "$0")"

echo "policy,bg_rate,urgent_miss_pct,urgent_p99_ms,urgent_avg_ms,thru"
for pol in fifo priority edf rr; do
    for r in "${RATES[@]}"; do
        out=$(bash "$HERE/run_exp2.sh" "$PORT" "$pol" "$r" "$DUR" 2>&1)
        line=$(printf '%s\n' "$out" | grep -E '^urgent' | head -1)
        miss=$(printf '%s\n' "$line" | grep -oP 'miss=\d+/\d+ \(\K[0-9.]+')
        p99=$(printf '%s\n'  "$line" | grep -oP 'p99=\s*\K[0-9.]+')
        avg=$(printf '%s\n'  "$line" | grep -oP '\bavg=\s*\K[0-9.]+')
        thru=$(printf '%s\n' "$line" | grep -oP 'thru=\K[0-9.]+')
        echo "$pol,$r,$miss,$p99,$avg,$thru"
    done
done
