#!/bin/bash
# run_exp3.sh <port> <policy> <U> [dur_s] [cap_hz]
# Exp3 — SCHEDULABILITY / utilization bound (Liu & Layland, on real hardware).
# Builds 4 PERIODIC tasks (open-loop, uniform CdS service C~=20ms, deadline =
# period) whose total utilization U = sum(C*rate_i) equals arg3 times the
# measured link capacity (~50 req/s). Priorities are RATE-MONOTONIC (shortest
# period = highest priority), so the SAME task set runs as:
#   policy=priority -> Rate-Monotonic fixed priority
#   policy=edf      -> Earliest-Deadline-First
# Textbook (PREEMPTIVE) theory: EDF meets all deadlines up to U=1; RM only up to
# about n(2^(1/n)-1) (~0.76 for n=4). BUT this daemon is NON-PREEMPTIVE (a
# request blocks the link ~20ms once dispatched), and EDF's U=1 optimality needs
# preemption. So what the hardware actually shows is the preemption caveat: EDF
# does NOT reach U=1 — it loses its edge and DOMINO-collapses early (all tasks
# miss together once overloaded), while fixed-priority RM degrades GRACEFULLY
# (short-period/high-priority tasks stay safe to well past U=1; long-period ones
# are shed first). This is the project's own motivation for static TDMA.
set -u
PORT="${1:-/dev/ttyAMA0}"
POL="${2:-edf}"
U="${3:-0.9}"
DUR="${4:-6}"
CAP="${5:-63}"   # MEASURED saturation throughput of this 4-task workload (req/s):
                 # both priority and EDF deliver ~63-64/s deep in overload. Used
                 # to normalize U = offered_rate / CAP so U=1 means "offered =
                 # real capacity". (Single-client probe gave ~50, but 4 queued
                 # clients pipeline the link to ~63 — must use the real workload.)

cd "$(dirname "$0")/.."
rm -f /tmp/io_scheduler.sock

# 4 tasks: relative rate weights, and RM priority by rate rank (desc).
W=(4 3 2 1)
PRI=(9 7 5 3)
WSUM=10

echo "================  policy = $POL  U = $U  ================"
./build/ioschedd "$PORT" "$POL" &
DPID=$!
sleep 2.5

# spawn CMD... — buffer each client's SUMMARY (stdout) to a temp file (printed
# together at the end) while its LIVE log (stderr) streams in real time.
SUMS=()
spawn() { local f; f="$(mktemp)"; SUMS+=("$f"); "$@" >"$f" & PIDS+=($!); }

R=$(awk -v u="$U" -v c="$CAP" 'BEGIN{printf "%.4f", u*c}')   # total offered rate (Hz)
PIDS=()
for i in 0 1 2 3; do
    rate=$(awk -v r="$R" -v w="${W[$i]}" -v s="$WSUM" 'BEGIN{printf "%.4f", r*w/s}')
    dl=$(awk -v rt="$rate" 'BEGIN{printf "%d", 1000.0/rt + 0.5}')   # deadline = period
    spawn ./build/examples/loadgen_open "t$((i+1))" "${PRI[$i]}" "$dl" "$rate" "$DUR" 0x02
done

for p in "${PIDS[@]}"; do wait "$p"; done
cat "${SUMS[@]}"; rm -f "${SUMS[@]}"   # summaries grouped at the end, after all live logs
bash "$(dirname "$0")/_reset_actuators.sh"   # leave all actuators OFF/rest
sleep 0.3
kill -INT "$DPID" 2>/dev/null
wait "$DPID" 2>/dev/null
