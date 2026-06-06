#!/bin/bash
# run_exp1.sh <port> <policy> [iters] [nbulk]
# Starts ioschedd with the given policy, fires one urgent client (pri=9, tight
# deadline) against N bulk clients (pri=0), waits for them, then SIGINTs the
# daemon so it prints its scheduling metrics. Compare the urgent client's avg
# latency across policies.
set -u
PORT="${1:-/dev/ttyACM0}"
POL="${2:-fifo}"
ITERS="${3:-40}"
NBULK="${4:-4}"

cd "$(dirname "$0")/.."
rm -f /tmp/io_scheduler.sock

echo "================  policy = $POL  ================"
./build/ioschedd "$PORT" "$POL" &
DPID=$!
sleep 2.5   # let the daemon reset + the Arduino bootloader finish

# spawn CMD... — run a client with its SUMMARY (stdout) buffered to a temp file
# (all printed together at the end) while its LIVE log (stderr) streams live.
SUMS=()
spawn() { local f; f="$(mktemp)"; SUMS+=("$f"); "$@" >"$f" & PIDS+=($!); }

PIDS=()
spawn ./build/examples/loadgen urgent 9 150 "$ITERS"
for i in $(seq 1 "$NBULK"); do
    spawn ./build/examples/loadgen "bulk$i" 0 0 "$ITERS"
done

for p in "${PIDS[@]}"; do wait "$p"; done
cat "${SUMS[@]}"; rm -f "${SUMS[@]}"   # summaries grouped at the end, after all live logs
bash "$(dirname "$0")/_reset_actuators.sh"   # leave all actuators OFF/rest
sleep 0.3
kill -INT "$DPID" 2>/dev/null
wait "$DPID" 2>/dev/null
