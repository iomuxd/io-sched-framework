#!/bin/bash
# record_exp4.sh [port] — Experiment 4 (8-device LIVE DEMO), one policy at a time.
# *** FILM THE HARDWARE *** — servo sweep, buzzer beep, LED blink, relay click.
# Flow per policy: clean screen shows "실험 4 / 정책" → [Enter] runs it (devices
# move, live log) → output stays → [Enter] clears → next policy. dur=15 s.
set -u
PORT="${1:-/dev/ttyAMA0}"
cd "$(dirname "$0")/.."

run_step() {
    label="$1"; shift
    clear
    echo "================  실험 4 — 라이브 데모  |  $label  ================"
    read -r
    "$@"
    read -r
}

for pol in fifo priority edf rr sjf srtf; do
    run_step "정책: $pol" env LOADGEN_LIVE=all bash tools/run_exp4.sh "$PORT" "$pol" 15
done
clear
echo "실험 4 끝. (액추에이터 OFF 완료)"
