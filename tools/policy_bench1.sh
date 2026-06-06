#!/bin/bash
# policy_bench1.sh <port> [iters] [nbulk]
# Runs the urgent-vs-bulk experiment for every policy through the two-tier
# system and emits a CSV: policy, urgent_ms, bulk_ms, global_ms.
# (urgent = high-priority client latency, bulk = mean of the bulk clients,
#  global = daemon avg_turnaround over all requests.)
set -u
PORT="${1:-/dev/ttyACM0}"
ITERS="${2:-20}"
NBULK="${3:-4}"
HERE="$(dirname "$0")"

echo "policy,urgent_ms,bulk_ms,global_ms"
for pol in fifo priority edf rr sjf srtf; do
    out=$(bash "$HERE/run_exp1.sh" "$PORT" "$pol" "$ITERS" "$NBULK" 2>&1)
    urgent=$(printf '%s\n' "$out" | grep -oP '^urgent.*\bavg=\s*\K[0-9.]+' | head -1)
    bulk=$(printf '%s\n'   "$out" | grep -oP '^bulk.*\bavg=\s*\K[0-9.]+' \
                                  | awk '{s+=$1;n++}END{if(n)printf "%.2f",s/n}')
    glob=$(printf '%s\n'   "$out" | grep -oP 'avg_turnaround=\K[0-9.]+' | head -1)
    echo "$pol,$urgent,$bulk,$glob"
done
