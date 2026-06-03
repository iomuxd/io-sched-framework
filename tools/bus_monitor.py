#!/usr/bin/env python3
"""
bus_monitor.py — Raspberry Pi side monitor for the deterministic field bus.

The Pi is NOT on the bus. It connects to each Arduino over USB and reads the
compact CSV telemetry the nodes stream (see firmware/node/node.ino):

    RX,<ms>,slot=<n>,src=<id>,kind=<hex>,val=<n>     a frame seen on the bus
    ST,<ms>,node=<id>,ctl_runs=<n>,ctl_miss=<n>,sns_miss=<n>   kernel stats

It aggregates per-node frame counts and deadline misses, prints a live summary,
and (optionally) logs every line to a CSV for bench/plot.py.

Usage:
    python3 tools/bus_monitor.py /dev/ttyACM0 [/dev/ttyACM1] [--log run.csv]

Requires pyserial:  pip install pyserial
"""

import argparse
import sys
import time
from collections import defaultdict

try:
    import serial  # pyserial
except ImportError:
    sys.exit("pyserial not found — install with: pip install pyserial")


def parse_kv(fields):
    """Parse ['k=v', ...] into a dict, leaving bare tokens under '_'."""
    out = {}
    for f in fields:
        if "=" in f:
            k, v = f.split("=", 1)
            out[k] = v
        else:
            out.setdefault("_", []).append(f)
    return out


class Stats:
    def __init__(self):
        self.frames = defaultdict(int)        # (src, kind) -> count
        self.ctl_miss = {}                    # node -> latest control miss count
        self.sns_miss = {}                    # node -> latest sensor miss count
        self.rx_total = 0
        self.start = time.time()

    def feed(self, line):
        parts = line.strip().split(",")
        if not parts:
            return
        tag = parts[0]
        kv = parse_kv(parts[1:])
        if tag == "RX":
            self.rx_total += 1
            src = kv.get("src", "?")
            kind = kv.get("kind", "?")
            self.frames[(src, kind)] += 1
        elif tag == "ST":
            node = kv.get("node", "?")
            if "ctl_miss" in kv:
                self.ctl_miss[node] = int(kv["ctl_miss"])
            if "sns_miss" in kv:
                self.sns_miss[node] = int(kv["sns_miss"])

    def render(self):
        dt = time.time() - self.start
        lines = []
        lines.append(f"=== bus monitor  (uptime {dt:6.1f}s) ===")
        lines.append(f"frames captured: {self.rx_total}  ({self.rx_total / dt:5.1f}/s)")
        if self.frames:
            lines.append("  by source/kind:")
            for (src, kind), n in sorted(self.frames.items()):
                lines.append(f"    src={src:<3} kind=0x{kind:<3} : {n}")
        lines.append("deadline misses (control / sensor):")
        nodes = sorted(set(self.ctl_miss) | set(self.sns_miss))
        for node in nodes:
            lines.append(f"    node {node}: control={self.ctl_miss.get(node, 0)}"
                         f"  sensor={self.sns_miss.get(node, 0)}")
        return "\n".join(lines)


def open_ports(paths):
    ports = []
    for p in paths:
        try:
            ports.append(serial.Serial(p, 115200, timeout=0.05))
        except serial.SerialException as e:
            sys.exit(f"cannot open {p}: {e}")
    return ports


def main():
    ap = argparse.ArgumentParser(description="field bus monitor (Pi side)")
    ap.add_argument("ports", nargs="+", help="serial devices, e.g. /dev/ttyACM0")
    ap.add_argument("--log", help="append every telemetry line to this CSV")
    ap.add_argument("--interval", type=float, default=1.0,
                    help="summary refresh seconds")
    args = ap.parse_args()

    ports = open_ports(args.ports)
    logf = open(args.log, "a") if args.log else None
    stats = Stats()
    last = 0.0

    print(f"monitoring {', '.join(args.ports)}  (Ctrl-C to stop)\n")
    try:
        while True:
            for port in ports:
                try:
                    raw = port.readline()
                except serial.SerialException:
                    continue
                if not raw:
                    continue
                line = raw.decode("ascii", "replace").strip()
                if not line:
                    continue
                if logf:
                    logf.write(line + "\n")
                stats.feed(line)
            now = time.time()
            if now - last >= args.interval:
                print("\033[2J\033[H", end="")   # clear screen
                print(stats.render())
                if logf:
                    logf.flush()                 # flush once per refresh, not per line
                last = now
    except KeyboardInterrupt:
        print("\n" + stats.render())
        print("\nstopped.")
    finally:
        if logf:
            logf.close()
        for port in ports:
            port.close()


if __name__ == "__main__":
    main()
