#ifndef IOSCHED_BUS_H
#define IOSCHED_BUS_H

/*
 * Single-wire deterministic field bus — canonical protocol definitions.
 *
 * This is the source of truth for the real-time bus that connects the
 * Arduino nodes. The firmware mirrors these constants in firmware/node/
 * because the Arduino build does not share this include path (same pattern
 * as protocol.h <-> firmware/devices.h).
 *
 * Physical layer: one open-drain wire + common ground (wired-AND). A node
 * pulls the line LOW (dominant) to send a 0 bit and releases it (recessive,
 * pulled HIGH by a resistor) for a 1 bit. No node ever drives HIGH, so two
 * nodes transmitting at once can never short — they collide non-destructively.
 * See docs/realtime-bus-design.md §4 and docs/wiring-guide.md.
 *
 * MAC layer: TDMA. Time is divided into fixed SLOTS grouped into a repeating
 * SLOTFRAME. The coordinator broadcasts a BEACON at slotframe start; every
 * node synchronises its local clock to it and transmits only in its assigned
 * slot, so the schedule is collision-free by construction.
 */

#include <stdint.h>

/* ---- Frame markers (shared with the legacy UART frame) -------------------- */
#define BUS_SOF        0xAA
#define BUS_EOF        0x55
#define BUS_FRAME_SIZE 8
#define BUS_CRC8_POLY  0x07   /* CRC-8-CCITT, same as the UART link */

/* ---- Node addressing ------------------------------------------------------ */
/* Two physical nodes in the reference build; the protocol allows up to 254. */
#define BUS_NODE_COORD   0x00   /* coordinator: emits the beacon, owns slot 0  */
#define BUS_NODE_BCAST   0xFF
#define BUS_MAX_NODES    8

/* ---- Frame kinds (the `klass` field) -------------------------------------- */
/* High nibble = kind, low nibble = traffic class / priority hint. */
#define BUS_KIND_BEACON   0x00   /* coordinator -> all: slotframe start + epoch */
#define BUS_KIND_DATA     0x10   /* periodic data (sensor/telemetry/control)    */
#define BUS_KIND_EVENT    0x20   /* aperiodic, high priority (e.g. IR command)  */
#define BUS_KIND_MASK     0xF0
#define BUS_CLASS_MASK    0x0F

/* Traffic classes, low nibble of `klass`. Lower value = tighter deadline. */
#define BUS_CLASS_EMERGENCY 0x00
#define BUS_CLASS_CONTROL   0x01
#define BUS_CLASS_TELEMETRY 0x02
#define BUS_CLASS_BULK      0x03

/*
 * Bus frame: 8 bytes, fixed. Reinterprets the legacy uart_frame_t layout for a
 * multidrop medium — `src` replaces the point-to-point `seq` position so the
 * sender is identifiable on the wire (useful for logging and the stretch-goal
 * arbitration mode; in pure TDMA the slot already implies the sender).
 *
 *   SOF | SRC | KLASS | SEQ | PAYLOAD[0] | PAYLOAD[1] | CRC | EOF
 *
 * CRC-8 is computed over bytes [src, klass, seq, payload0, payload1] (5 bytes),
 * exactly like the legacy frame's CRC over [seq, cmd, dev, payload].
 */
typedef struct __attribute__((packed)) {
    uint8_t  sof;        /* BUS_SOF                                   */
    uint8_t  src;        /* sender node id                            */
    uint8_t  klass;      /* kind (high nibble) | class (low nibble)   */
    uint8_t  seq;        /* per-sender sequence number                */
    uint16_t payload;    /* class-specific data                       */
    uint8_t  crc;        /* CRC-8 over src..payload (5 bytes)         */
    uint8_t  eof;        /* BUS_EOF                                   */
} bus_frame_t;

/* ---- Timing (reference values; tune SLOT on real hardware) ---------------- */
/*
 * The software bus runs at BUS_BITRATE bps, 8N1. One 8-byte frame therefore
 * occupies 8 * 10 = 80 bit-times on the wire. The slot must be long enough to
 * hold one frame plus a guard band for clock drift and line turnaround.
 *
 *   frame time @ 9600 bps = 80 / 9600 s = 8.33 ms
 *   slot      = 12 ms  (8.33 ms frame + ~3.67 ms guard)
 *   slotframe = BUS_SLOTS * slot
 */
#define BUS_BITRATE       9600u
#define BUS_BIT_US        (1000000u / BUS_BITRATE)   /* ~104 us               */
#define BUS_FRAME_BITS    (BUS_FRAME_SIZE * 10u)     /* 8N1 -> 10 bits/byte   */
#define BUS_FRAME_TX_US   (BUS_FRAME_BITS * BUS_BIT_US)  /* ~8333 us          */
#define BUS_SLOT_US       12000u                     /* per-slot duration     */
#define BUS_SLOTS         8u                         /* slots per slotframe   */
#define BUS_SLOTFRAME_US  (BUS_SLOTS * BUS_SLOT_US)  /* 96 ms                 */
#define BUS_GUARD_US      (BUS_SLOT_US - BUS_FRAME_TX_US)

/* CRC-8-CCITT over `len` bytes. Inline so both host tools and tests can use it
 * without a separate translation unit; the firmware keeps its own copy. */
static inline uint8_t bus_crc8(const uint8_t *data, uint8_t len) {
    uint8_t crc = 0x00;
    for (uint8_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ BUS_CRC8_POLY)
                               : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

#endif /* IOSCHED_BUS_H */
