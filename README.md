# io-sched-framework

A two-tier embedded I/O framework. On the **Raspberry Pi**, a central daemon
(`ioschedd`) multiplexes Arduino hardware access for many client apps and picks
dispatch order with a pluggable **scheduling policy** (FIFO, Priority, SJF,
SRTF, EDF, Round-Robin). The policy is chosen once at daemon startup — it is
**not** runtime-swappable. On the **Arduino** side, a coordinator board acts as
a gateway: it executes local devices itself, or forwards remote-device requests
over a single-wire deterministic field bus to a node board.

```
apps ──(Unix socket, IPC)──> ioschedd ──(USB, UART v1)──> COORDINATOR Arduino
                              (Tier 1:                     ├─ local devices (LED, servo)
                               policy                      └─(single-wire TDMA/LIN bus)─> NODE Arduino
                               scheduling)                                                 (remote devices, e.g. CdS)
```

The Pi is the control/scheduling plane and is **not** electrically on the field
bus — it talks to the Arduinos only over USB. Reference hardware is 2 Arduino
Uno + 1 Raspberry Pi, no RS-485: the bus is a single open-drain wire on D2 with
a common ground and one 10k pull-up, software bit-banged at 9600 8N1.

## How it evolved

- **v1** — central daemon multiplexes *one* Arduino over a point-to-point USB
  UART link for multiple client apps; a scheduling policy picks dispatch order.
- **v2** — a distributed, deterministic single-wire **TDMA field bus**: several
  Arduino nodes share one open-drain wire; the Pi computes and pushes each
  node's TDMA slot schedule.
- **Unified two-tier (current)** — apps → daemon (Tier 1: policy scheduling) →
  v1 UART over USB → coordinator Arduino (gateway) → either a local device or a
  remote device reached over the field bus → result back.

## Build

The build is driven by a single top-level **Makefile** (GNU make, C11). There is
no CMake; `compile_flags.txt` exists only for editor/LSP tooling.

```sh
make          # daemon (build/ioschedd), client library, examples
make sim      # build + run the policy simulator (no hardware)
make sweep    # load sweep #1 -> build/sim/sweep.csv (+ sim/sweep.png if matplotlib)
make sweep2   # load sweep #2 -> build/sim/sweep2.csv (+ sim/sweep2.png)
make bench    # offline policy benchmark (links the real policy code)
make test     # build + run unit tests
make clean    # remove build/
```

Everything lands under `build/`. The Arduino sketches are flashed separately
with `arduino-cli` (see the per-sketch headers and `docs/wiring-guide.md`).

### Running the daemon

```sh
./build/ioschedd <serial_port> <policy>
# e.g.
./build/ioschedd /dev/serial0 priority
```

`<serial_port>` defaults to `/dev/serial0` (the Pi's GPIO UART to the coordinator
via a 3.3/5V level shifter — see `docs/wiring-guide.md` §3-b; pass `/dev/ttyACM0`
or `/dev/ttyUSB0` instead for a USB-serial link); `<policy>` is one of
`fifo | priority | sjf | srtf | edf | rr` (defaults to `fifo`; an unknown name
falls back to FIFO). On `SIGINT`/`SIGTERM` the daemon prints its scheduling
metrics — request count and average turnaround time — which is how policies are
compared under identical load. `SRTF == SJF` by design in this setting (uniform
per-request service time).

## Directory layout

```
io-sched-framework/
├── Makefile                          # the only build system
├── compile_flags.txt                 # editor/LSP flags (not a build system)
│
├── common/include/iosched/           # shared wire definitions (all packed structs)
│   ├── types.h                       # IPC messages, status codes, policy ids
│   ├── protocol.h                    # UART v1 8-byte frame, CMD_*/STATUS_*/DEV_*
│   └── bus.h                         # single-wire TDMA bus frame + timing
│
├── daemon/                           # ioschedd — Tier-1 scheduler (builds to build/ioschedd)
│   ├── include/daemon/               # scheduler, request_queue, serial,
│   │                                 #   client_handler, device_registry headers
│   └── src/
│       ├── main.c                    # entry point, policy selection from argv, signals
│       ├── scheduler.c               # dispatch hub: queue + policy vtable + serial + metrics
│       ├── request_queue.c           # intrusive doubly-linked request queue
│       ├── client_handler.c          # Unix socket server, 16-client table, response routing
│       ├── serial.c                  # UART 115200 8N1 (termios), CRC-8, seq matching
│       ├── device_registry.c         # per-device EMA duration estimates (SJF/SRTF input)
│       └── policy/                   # all six implemented:
│           ├── fifo.c   priority.c
│           ├── sjf.c    srtf.c
│           └── edf.c    round_robin.c
│
├── libiosched/                       # client library (build/libiosched.a)
│   ├── include/iosched.h             # io_connect/io_submit/io_wait/io_read/io_write/...
│   └── src/iosched.c
│
├── examples/                         # sample client apps (link libiosched.a)
│   ├── led_controller.c  servo_demo.c    motor_driver.c
│   ├── temp_monitor.c    light_monitor.c
│   └── loadgen.c                     # synthetic load generator for the policy experiment
│
├── firmware/                         # Arduino sketches (flashed with arduino-cli)
│   ├── firmware.ino + devices.c/.h   # v1 UART slave: LED D8, SERVO D9, CdS A0
│   ├── node/                         # autonomous TDMA node: Timer2-ticked EDF RTOS
│   │   ├── node.ino  rtos.cpp/.h     #   multiplexing the full device superset, plus the
│   │   ├── softbus.cpp/.h            #   TDMA slot engine + beacon time-sync; configured by
│   │   └── node_bus.h                #   tools/bus_config.py (compiled defaults after 8 s)
│   ├── gateway/                      # the two-tier gateway (role fixed at compile time)
│   │   ├── gateway.ino               #   default = coordinator; -DROLE_NODE = node
│   │   ├── softbus.cpp/.h            #   COPY of node/softbus that disables IRQs around the
│   │   └── node_bus.h                #   bit-timing windows (no Timer2 here) — see note below
│   └── bustest/bustest.ino           # standalone bus-PHY diagnostic (ROLE_SENDER/RECEIVER)
│
├── sim/                              # bus_sim.c links the REAL daemon policy code
│   ├── bus_sim.c  plot_sweep.py      #   load sweeps -> sweep.png / sweep2.png
│
├── tools/                            # Raspberry Pi control plane + experiment harness
│   ├── bus_config.py                 #   computes the TDMA schedule (EDF) and pushes CFG
│   ├── bus_monitor.py                #   aggregates per-node telemetry from USB
│   ├── run_exp1..4.sh policy_bench1..4.sh  # 4 on-hardware policy experiments
│   └── plot_policy1..4.py            #   -> docs/img/{1_priority,2_overload,3_schedulability,4_mixed}.png
│
├── bench/  sched_bench.c  plot.py    # offline policy benchmark
├── tests/  test_runner.c             # unit tests (make test)
└── docs/                             # specs and design notes (Korean)
```

## Device pin maps

| Sketch | Local devices and pins |
| --- | --- |
| `firmware.ino` (v1 slave) | LED D8, SERVO D9, CdS A0 |
| `gateway.ino` (coordinator) | LED D8, SERVO D9; remote `DEV_CDS` forwarded to node (A0) |
| `node.ino` (TDMA node, full superset) | button D3, stepper (ULN2003) D4–D7, LED_FAST D8, SERVO D9, RELAY D10, BUZZER (active) D11, LED_SLOW D12, MISS_LED D13, CdS A0, TEMP (LM35) A1; bus on D2 |

One firmware drives the whole superset; attach any subset to either board —
unpopulated pins just toggle harmlessly. D0/D1 are the USB UART and D2 is
reserved for the field bus.

## Protocol layers

There are three protocols, each with its own spec under `docs/`.

1. **IPC** (`common/include/iosched/types.h`, spec `docs/ipc-protocol-spec.md`
   v0.3) — apps ↔ daemon over a Unix stream socket at
   `/tmp/io_scheduler.sock`. Variable-length, length-prefixed messages
   (`IPC_CONNECT`, `IPC_IO_REQUEST`, `IPC_IO_RESPONSE`, …); responses are routed
   back to the originating client by `(cid, req_id)`. Unchanged across the
   pivots.

2. **UART v1** (`common/include/iosched/protocol.h`, spec
   `docs/uart-protocol-spec.md` v0.2) — daemon ↔ Arduino over USB. Fixed 8-byte
   frame `SOF(0xAA) | SEQ | CMD | DEV | PAYLOAD(2B) | CRC-8 | EOF(0x55)`,
   CRC-8-CCITT (poly 0x07). Used by both `firmware.ino` and the USB side of
   `gateway.ino`, so the daemon is identical whether it talks to a v1 slave or
   the two-tier gateway.

3. **Single-wire field bus** (`common/include/iosched/bus.h`, design notes
   `docs/realtime-bus-design.md`) — Arduino ↔ Arduino over one open-drain wire.
   Fixed 8-byte frame `SOF | SRC | KLASS | SEQ | PAYLOAD(2B) | CRC-8 | EOF`. The
   `node/` firmware runs it as collision-free **TDMA** (beacon + slotframe,
   time-synced); the `gateway/` firmware runs a simpler half-duplex LIN-style
   request/response and adds two local frame kinds (`BUS_KIND_CMD`,
   `BUS_KIND_RESP`) on top of the `bus.h` definitions.

## Two-tier gateway

`firmware/gateway/gateway.ino` is one sketch with a compile-time role:

- **Coordinator** (default build, board A) — presents the v1 UART slave protocol
  to the daemon over USB. Local requests (LED D8, servo D9) are executed in
  place. A remote request (`DEV_CDS`) is forwarded over the bus to the node,
  which executes it; the coordinator relays the result back to the daemon.
- **Node** (`-DROLE_NODE`, board B) — always listening on the bus;
  executes the forwarded request (CdS on A0) and replies.

`gateway/softbus.cpp` is a deliberate fork of `node/softbus.cpp`: because the
gateway has no Timer2 kernel tick, it disables interrupts around the bit-timing
windows for jitter-free framing under back-to-back load. The two copies must be
kept in sync **except** for that IRQ difference (the node version must leave its
Timer2 ISR running to keep the TDMA slot clock).

## Simulation and the policy experiment

- **Simulator** (`make sim` / `sweep` / `sweep2`) — `sim/bus_sim.c` links the
  *real* daemon policy selectors, so the simulation runs the exact scheduling
  code the daemon does. The load sweep shows static **priority** staying flat
  (robust) while EDF and others collapse under overload; `plot_sweep.py`
  renders `sim/sweep.png` and `sim/sweep2.png`.
- **On-hardware experiments** (`tools/policy_bench1..4.sh` → `run_exp1..4.sh` +
  `examples/loadgen.c` closed-loop / `loadgen_open.c` open-loop) — four experiments
  through the full two-tier system, `plot_policy1..4.py` → `docs/img/N_*.png`:
  (1) priority cuts an urgent client's latency ~2.4× (SJF==SRTF under uniform
  service); (2) open-loop overload — FIFO/RR miss deadlines, priority/EDF hold;
  (3) non-preemptive schedulability, EDF vs Rate-Monotonic; (4) an 8-device live demo.

## Documentation

Specs and design notes live in `docs/` and are written in **Korean**:

- `ipc-protocol-spec.md` (v0.3) — IPC messages, binary formats, status codes
- `uart-protocol-spec.md` (v0.2) — UART v1 frame, CRC polynomial, timeouts, retry
- `realtime-bus-design.md` (v0.3) — single-wire TDMA bus design (PHY, MAC, framing)
- `wiring-guide.md` — board wiring, the bus pull-up, role assignment
- `presentation-notes.md` — topic and results summary

## Conventions

- Module prefixes: `sched_*`, `rq_*`, `ch_*`, `serial_*`, `dev_reg_*`.
- Policy factories: `<policy>_policy_create()` returning a `sched_policy_t` vtable.
- Error handling: return `0` on success, `-1` on error; no exceptions.
- All wire structs use `__attribute__((packed))`.
- Korean docs stay in Korean; code identifiers and comments stay in English.

