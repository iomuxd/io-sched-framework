#!/bin/bash
# record_exp2.sh [port] — Experiment 2 (open-loop overload), one policy at a time.
# Flow per policy: clean screen shows "실험 2 / 정책" → [Enter] runs it (live log,
# watch "<< MISS") → output stays → [Enter] clears → next policy.
set -u
PORT="${1:-/dev/ttyAMA0}"
cd "$(dirname "$0")/.."

run_step() {
    label="$1"; shift
    clear
    echo "================  실험 2 — 과부하  |  $label  ================"
    read -r
    "$@"
    read -r
}

run_step "정책: fifo"              env LOADGEN_LIVE=all LOADGEN_DRAIN_MS=500        bash tools/run_exp2.sh "$PORT" fifo     70 8
run_step "정책: priority"          env LOADGEN_LIVE=all LOADGEN_DRAIN_MS=500        bash tools/run_exp2.sh "$PORT" priority 70 8
run_step "정책: edf"               env LOADGEN_LIVE=all LOADGEN_DRAIN_MS=500        bash tools/run_exp2.sh "$PORT" edf      70 8
run_step "정책: rr (배경 12클라)"  env LOADGEN_LIVE=all LOADGEN_DRAIN_MS=500 NBG=12 bash tools/run_exp2.sh "$PORT" rr       70 8
clear
echo "실험 2 끝."
