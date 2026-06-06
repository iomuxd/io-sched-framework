#!/bin/bash
# run_exp4.sh <port> <policy> [dur_s]
# Exp4 — REALISTIC MIXED WORKLOAD / LIVE DEMO exercising ALL EIGHT devices.
# This is the watchable demo (not a controlled measurement — read clean numbers
# off Exp1/2/3). Open-loop: the actuators run at a SLOW rate with toggle so they
# physically BLINK / BEEP / SWEEP (val,0,val,0,...) instead of latching solid on,
# while a telemetry+bulk background flood creates the contention that separates
# the policies. Under priority/EDF the urgent CONTROL/EMERGENCY actuators stay
# crisp; under FIFO/RR the background delays them (laggy, irregular, deadline
# misses) — you can SEE and HEAR the policy difference.
#
#   CONTROL    servo    (D9,  local) pri 8, dl 120  4 Hz toggle  — sweeps 0<->90
#   EMERGENCY  relay    (D10, node ) pri 7, dl 120  3 Hz toggle  — clicks
#   EMERGENCY  buzzer   (D11, local) pri 7, dl 120  3 Hz toggle  — beeps
#   EMERGENCY  LED      (D8,  local) pri 7, dl 120  3 Hz toggle  — blinks
#   STATUS     LED_slow (D12, local) pri 4, --      2 Hz toggle  — heartbeat
#   TELEMETRY  CdS      (A0,  node ) pri 3, --     12 Hz         — background read
#   TELEMETRY  temp     (A1,  node ) pri 3, --     12 Hz         — background read
#   BULK       stepper  (D4-7,node ) pri 0, --      8 Hz         — background move
# ~47 Hz offered against this bus-bound mix's ~14 req/s capacity → DELIBERATELY
# overloaded: that is the whole point. Under priority/EDF the urgent CONTROL/
# EMERGENCY actuators stay crisp (served first) while BULK/telemetry are
# sacrificed; under FIFO/RR everything is laggy. You SEE and HEAR it: crisp
# sweep+beeps under priority, stuttering under FIFO.
#   We set LOADGEN_DRAIN_MS short so that at the END the clients stop promptly
# instead of holding the actuators frozen-on for the ~4 s backlog drain, then
# the teardown (_reset_actuators.sh) leaves every actuator OFF.
set -u
PORT="${1:-/dev/ttyAMA0}"
POL="${2:-fifo}"
DUR="${3:-8}"

cd "$(dirname "$0")/.."
rm -f /tmp/io_scheduler.sock

echo "================  policy = $POL  ================"
./build/ioschedd "$PORT" "$POL" &
DPID=$!
sleep 2.5

export LOADGEN_DRAIN_MS=500          # stop promptly at end (don't freeze actuators on)
# spawn CMD... — buffer each client's SUMMARY (stdout) to a temp file (printed
# together at the end) while its LIVE log (stderr) streams in real time.
SUMS=()
spawn() { local f; f="$(mktemp)"; SUMS+=("$f"); "$@" >"$f" & PIDS+=($!); }

#                    label  pri dl rate dur  dev  val ph tog
PIDS=()
# actuators: slow rate + toggle (last arg 1) so they visibly blink/beep/sweep
spawn ./build/examples/loadgen_open control 8 120  4 "$DUR" 0x03 90 0 1   # CONTROL   servo sweep
spawn ./build/examples/loadgen_open alarm   7 120  3 "$DUR" 0x05 1  0 1   # EMERGENCY relay click
spawn ./build/examples/loadgen_open alarmb  7 120  3 "$DUR" 0x09 1  0 1   # EMERGENCY buzzer beep
spawn ./build/examples/loadgen_open alarml  7 120  3 "$DUR" 0x01 1  0 1   # EMERGENCY LED blink
spawn ./build/examples/loadgen_open telem_s 4 0    2 "$DUR" 0x08 1  0 1   # STATUS    slow LED heartbeat
# background flood (no toggle): the contention that separates the policies
spawn ./build/examples/loadgen_open telem_l 3 0   12 "$DUR" 0x02         # TELEMETRY CdS  read
spawn ./build/examples/loadgen_open telem_t 3 0   12 "$DUR" 0x06         # TELEMETRY temp read
spawn ./build/examples/loadgen_open bulk    0 0    8 "$DUR" 0x04 16      # BULK      stepper move

for p in "${PIDS[@]}"; do wait "$p"; done
cat "${SUMS[@]}"; rm -f "${SUMS[@]}"   # summaries grouped at the end, after all live logs
bash "$(dirname "$0")/_reset_actuators.sh"   # leave all actuators OFF/rest
sleep 0.3
kill -INT "$DPID" 2>/dev/null
wait "$DPID" 2>/dev/null
