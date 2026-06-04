#!/bin/bash
# run_exp.sh <port> <policy> [iters] [nbulk]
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

PIDS=()
./build/examples/loadgen urgent 9 150 "$ITERS" & PIDS+=($!)
for i in $(seq 1 "$NBULK"); do
    ./build/examples/loadgen "bulk$i" 0 0 "$ITERS" & PIDS+=($!)
done

for p in "${PIDS[@]}"; do wait "$p"; done
sleep 0.3
kill -INT "$DPID" 2>/dev/null
wait "$DPID" 2>/dev/null
