#!/bin/bash
# _reset_actuators.sh — return every actuator to a safe OFF/rest state.
# Sourced by the run_exp*.sh teardown WHILE the daemon is still up (it routes
# the one-shot writes through the same policy path). Without this an experiment
# that energised the relay/buzzer/LEDs would leave them latched on after exit.
#   relay  0x05 -> 0 (de-energise the coil)   buzzer   0x09 -> 0 (silence)
#   LED    0x01 -> 0 (off)                     slow LED 0x08 -> 0 (off)
#   servo  0x03 -> 0 (rest angle)
set -u
cd "$(dirname "$0")/.."
for spec in "0x05 0" "0x09 0" "0x01 0" "0x08 0" "0x03 0"; do
    set -- $spec
    ./build/examples/loadgen reset 0 0 1 "$1" "$2" >/dev/null 2>&1
done
