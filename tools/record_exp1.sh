#!/bin/bash
# record_exp1.sh [port] — Experiment 1 (priority), recorded one policy at a time.
# Flow per policy: clean screen shows "실험 1 / 정책" → [Enter] runs it (live log)
# → after it finishes, output stays for review → [Enter] clears → next policy.
set -u
PORT="${1:-/dev/ttyAMA0}"
cd "$(dirname "$0")/.."

# run_step "<정책 라벨>" <command...>
run_step() {
    label="$1"; shift
    clear
    echo "================  실험 1 — 우선순위  |  $label  ================"
    read -r
    "$@"
    read -r
}

run_step "정책: fifo"     env LOADGEN_LIVE=all bash tools/run_exp1.sh "$PORT" fifo 20
run_step "정책: priority" env LOADGEN_LIVE=all bash tools/run_exp1.sh "$PORT" priority 20
clear
echo "실험 1 끝."
