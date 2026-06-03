#!/usr/bin/env python3
"""
bus_config.py — Raspberry Pi control plane for the deterministic field bus.

This is the part that makes the Pi REQUIRED. The bus nodes boot idle and wait
for a slot assignment; the Pi computes the TDMA schedule and pushes each node
its config over USB. This mirrors TSN's Centralised Network Configuration (CNC):
the Pi owns the control plane (schedule computation), the MCUs own the data
plane (real-time enforcement).

Schedule computation: data slots are assigned in EARLIEST-DEADLINE-FIRST order
(the same ordering the daemon's edf.c selector uses) — the tightest-deadline
stream gets the earliest data slot. The earliest-deadline node also owns slot 0
(the beacon). Slot 0 = beacon, slots 1..N = one data slot per node.

Usage:
    python3 tools/bus_config.py /dev/ttyACM0 /dev/ttyACM1
    python3 tools/bus_config.py /dev/ttyACM0 /dev/ttyACM1 --slotms 12 --monitor

Requires pyserial:  pip install pyserial
"""

import argparse
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial not found — install with: pip install pyserial")

# Per-node traffic profile (index = the order ports are given on the CLI).
# deadline_ms drives the EDF slot ordering; label/klass are descriptive.
STREAMS = [
    {"label": "control", "deadline_ms": 20,  "klass": "control"},
    {"label": "sensor",  "deadline_ms": 100, "klass": "telemetry"},
    {"label": "auxA",    "deadline_ms": 50,  "klass": "telemetry"},
    {"label": "auxB",    "deadline_ms": 75,  "klass": "telemetry"},
]


def compute_schedule(nports, slotms):
    """EDF slot assignment: sort nodes by deadline, assign data slots 1..N.
    Returns a list of per-node config dicts. Same deadline-ordering as edf.c."""
    nodes = [dict(STREAMS[i], port_index=i) for i in range(nports)]
    order = sorted(range(nports), key=lambda i: nodes[i]["deadline_ms"])
    nslots = nports + 1                      # slot 0 = beacon + N data slots
    sched = [None] * nports
    for data_slot, i in enumerate(order, start=1):
        sched[i] = {
            "id": i,
            "slot": data_slot,
            "nslots": nslots,
            "slotms": slotms,
            "coord": 1 if data_slot == 1 else 0,   # earliest-deadline = beacon
            "label": nodes[i]["label"],
            "deadline_ms": nodes[i]["deadline_ms"],
        }
    return sched


def cfg_line(c):
    return (f"CFG id={c['id']} slot={c['slot']} nslots={c['nslots']} "
            f"slotms={c['slotms']} coord={c['coord']}\n")


def main():
    ap = argparse.ArgumentParser(description="field bus control plane (Pi side)")
    ap.add_argument("ports", nargs="+", help="node serial devices in CLI order")
    ap.add_argument("--slotms", type=int, default=12, help="slot duration (ms)")
    ap.add_argument("--monitor", action="store_true",
                    help="stream telemetry after configuring")
    args = ap.parse_args()

    sched = compute_schedule(len(args.ports), args.slotms)

    print("Pi control plane — computed TDMA schedule (EDF data-slot ordering):")
    print(f"  slotframe = {sched[0]['nslots']} x {args.slotms} ms; "
          f"slot 0 = beacon")
    for port, c in zip(args.ports, sched):
        role = "coordinator" if c["coord"] else "node"
        print(f"  {port}: id={c['id']} {c['label']:<8} "
              f"deadline={c['deadline_ms']}ms -> data slot {c['slot']} ({role})")
    print()

    # open every port first so all nodes are reset together, then push config
    ser = []
    for port in args.ports:
        try:
            ser.append(serial.Serial(port, 115200, timeout=0.2))
        except serial.SerialException as e:
            sys.exit(f"cannot open {port}: {e}")

    print("waiting for nodes to boot...")
    time.sleep(2.2)                          # bootloader + setup() + RDY

    ok = True
    for s, port, c in zip(ser, args.ports, sched):
        s.reset_input_buffer()
        s.write(cfg_line(c).encode())
        s.flush()
        # read back the node's applied-config echo for confirmation
        applied = None
        t0 = time.time()
        while time.time() - t0 < 2.0:
            line = s.readline().decode("ascii", "replace").strip()
            if line.startswith("CFG,id="):
                applied = line
                break
        if applied:
            print(f"  {port}: configured -> {applied}")
        else:
            print(f"  {port}: NO confirmation (check wiring/port)")
            ok = False

    print("\n" + ("all nodes configured." if ok else "some nodes not confirmed."))

    if args.monitor:
        print("\n--- telemetry (Ctrl-C to stop) ---")
        try:
            while True:
                for s, port in zip(ser, args.ports):
                    line = s.readline().decode("ascii", "replace").strip()
                    if line:
                        print(f"[{port}] {line}")
        except KeyboardInterrupt:
            print("\nstopped.")
    else:
        print("run tools/bus_monitor.py to watch telemetry.")

    for s in ser:
        s.close()


if __name__ == "__main__":
    main()
