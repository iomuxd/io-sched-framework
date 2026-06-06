#!/bin/bash
# policy_bench3.sh <port> [dur_s]       (override points with: US="0.6 0.75 ..." )
# Sweeps total utilization U for Rate-Monotonic (priority) vs EDF and emits
# per-task rows: policy, U, task, rate_hz, period_ms, miss_pct, p99_ms.
# Expect EDF schedulable to U~=1 while RM misses earlier (~0.76 for n=4), and at
# overload the split: EDF domino (all tasks miss) vs RM graceful (t1/t2 safe,
# t3/t4 miss). priority == RM here because run_exp3 assigns priorities by rate.
set -u
PORT="${1:-/dev/ttyAMA0}"
DUR="${2:-6}"
US=(${US:-0.6 0.75 0.9 1.0 1.1 1.25})
CAP="${CAP:-63}"        # measured real capacity of the 4-task workload (req/s)
HERE="$(dirname "$0")"

echo "policy,U,task,rate_hz,period_ms,miss_pct,p99_ms"
for pol in priority edf; do
    for u in "${US[@]}"; do
        out=$(bash "$HERE/run_exp3.sh" "$PORT" "$pol" "$u" "$DUR" "$CAP" 2>&1)
        while IFS= read -r line; do
            case "$line" in
              t[0-9]*)
                task=$(printf '%s' "$line" | awk '{print $1}')
                rate=$(printf '%s' "$line" | grep -oP 'rate=\s*\K[0-9.]+')
                dl=$(printf '%s'   "$line" | grep -oP '\bdl=\K[0-9]+')
                miss=$(printf '%s' "$line" | grep -oP 'miss=\d+/\d+ \(\K[0-9.]+')
                p99=$(printf '%s'  "$line" | grep -oP 'p99=\s*\K[0-9.]+')
                echo "$pol,$u,$task,$rate,$dl,$miss,$p99"
                ;;
            esac
        done <<< "$out"
    done
done
