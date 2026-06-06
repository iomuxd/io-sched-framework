#!/bin/bash
# run_exp2.sh <port> <policy> <bg_rate_hz> [dur_s] [urgent_rate_hz] [urgent_dl_ms]
# Exp2 — OPEN-LOOP OVERLOAD (the regime the closed-loop Exp1 cannot reach).
# An urgent stream (high pri, tight deadline, modest rate) runs against a
# background flood whose arrival RATE we dial up past the link's capacity.
# loadgen_open submits at a fixed rate regardless of completions, so the daemon
# queue genuinely overflows and deadlines genuinely miss. Compare how the urgent
# stream's miss% climbs with offered load across policies: FIFO/RR let it miss,
# priority/EDF protect it. On-hardware analog of the sim load sweeps.
set -u
PORT="${1:-/dev/ttyAMA0}"
POL="${2:-fifo}"
BG_RATE="${3:-30}"
DUR="${4:-8}"
URATE="${5:-5}"
UDL="${6:-100}"
NBG="${NBG:-1}"          # background CLIENTS (split BG_RATE across them). RR is
                        # per-client fair, so NBG=1 protects the urgent stream
                        # incidentally; NBG>=10 makes RR collapse like FIFO.

cd "$(dirname "$0")/.."
rm -f /tmp/io_scheduler.sock

echo "================  policy = $POL  bg = $BG_RATE Hz  ================"
./build/ioschedd "$PORT" "$POL" &
DPID=$!
sleep 2.5

# spawn CMD... — buffer each client's SUMMARY (stdout) to a temp file (printed
# together at the end) while its LIVE log (stderr) streams in real time.
SUMS=()
spawn() { local f; f="$(mktemp)"; SUMS+=("$f"); "$@" >"$f" & PIDS+=($!); }

PIDS=()
spawn ./build/examples/loadgen_open urgent 9 "$UDL" "$URATE" "$DUR" 0x02       # protected stream
PER=$(awk -v r="$BG_RATE" -v n="$NBG" 'BEGIN{printf "%.4f", r/n}')             # per-client bg rate
for i in $(seq 1 "$NBG"); do
    # spread the same-rate bg clients evenly across one period (phase offset) so
    # they don't phase-lock into synchronised bursts at low utilisation.
    off=$(awk -v i="$i" -v r="$BG_RATE" 'BEGIN{printf "%.1f", (i-1)*1000.0/r}')
    spawn ./build/examples/loadgen_open "bg$i" 0 0 "$PER" "$DUR" 0x02 0 "$off"
done

for p in "${PIDS[@]}"; do wait "$p"; done
cat "${SUMS[@]}"; rm -f "${SUMS[@]}"   # summaries grouped at the end, after all live logs
bash "$(dirname "$0")/_reset_actuators.sh"   # leave all actuators OFF/rest
sleep 0.3
kill -INT "$DPID" 2>/dev/null
wait "$DPID" 2>/dev/null
