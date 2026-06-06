#!/bin/bash
# policy_bench4.sh <port> [dur_s]
# Runs the realistic mixed-workload demo (run_exp4.sh) for every policy and
# emits a CSV: policy, control_ms, alarm_ms, telem_ms, bulk_ms, control_miss_pct.
#   control_ms = CONTROL (servo) client mean latency  — the one we care about
#   alarm_ms   = mean of the three EMERGENCY clients (relay, buzzer, LED)
#   telem_ms   = mean of the three TELEMETRY/STATUS clients (CdS, temp, slow LED)
#   bulk_ms    = BULK (stepper) client mean latency
#   control_miss_pct = % of CONTROL requests that missed their 120 ms deadline
# priority/EDF should pull control_ms (and alarm_ms) down vs FIFO/RR, which let
# the telemetry+bulk traffic delay the urgent control/emergency requests.
# (run_exp4 is open-loop now; loadgen_open prints the same avg=/miss= fields.)
set -u
PORT="${1:-/dev/ttyAMA0}"
DUR="${2:-8}"
HERE="$(dirname "$0")"

echo "policy,control_ms,alarm_ms,telem_ms,bulk_ms,control_miss_pct"
for pol in fifo priority edf rr sjf srtf; do
    out=$(bash "$HERE/run_exp4.sh" "$PORT" "$pol" "$DUR" 2>&1)
    ctl=$(printf '%s\n'   "$out" | grep -oP '^control\b.*\bavg=\s*\K[0-9.]+' | head -1)
    alarm=$(printf '%s\n' "$out" | grep -oP '^alarm.*\bavg=\s*\K[0-9.]+' \
                                 | awk '{s+=$1;n++}END{if(n)printf "%.2f",s/n}')
    telem=$(printf '%s\n' "$out" | grep -oP '^telem_.*\bavg=\s*\K[0-9.]+' \
                                 | awk '{s+=$1;n++}END{if(n)printf "%.2f",s/n}')
    bulk=$(printf '%s\n'  "$out" | grep -oP '^bulk\b.*\bavg=\s*\K[0-9.]+'    | head -1)
    cmiss=$(printf '%s\n' "$out" | grep -oP '^control\b.*miss=\d+/\d+ \(\K[0-9.]+' | head -1)
    echo "$pol,$ctl,$alarm,$telem,$bulk,$cmiss"
done
