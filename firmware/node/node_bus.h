#ifndef NODE_BUS_H
#define NODE_BUS_H

/*
 * Mirror of common/include/iosched/bus.h for the Arduino build. Keep these
 * constants in sync with the canonical header (the Arduino sketch does not share
 * the project include path, same as devices.h <-> protocol.h).
 *
 * Deliberate divergence: slot timing here is in MILLISECONDS (BUS_SLOT_MS, to
 * match the firmware's rtos_now_ms() clock); the canonical bus.h uses
 * MICROSECONDS (BUS_SLOT_US = 12000). Same physical values, different units.
 */

#include <stdint.h>

#define BUS_SOF        0xAA
#define BUS_EOF        0x55
#define BUS_FRAME_SIZE 8
#define BUS_CRC8_POLY  0x07

#define BUS_NODE_COORD 0x00
#define BUS_NODE_BCAST 0xFF

#define BUS_KIND_BEACON 0x00
#define BUS_KIND_DATA   0x10
#define BUS_KIND_EVENT  0x20
#define BUS_KIND_MASK   0xF0
#define BUS_CLASS_MASK  0x0F

#define BUS_CLASS_EMERGENCY 0x00
#define BUS_CLASS_CONTROL   0x01
#define BUS_CLASS_TELEMETRY 0x02
#define BUS_CLASS_BULK      0x03

/* 8-byte fixed frame: SOF|SRC|KLASS|SEQ|PAYLOAD(2)|CRC|EOF.
 * packed to match the canonical bus.h definition (the firmware never memcpy's
 * this to the wire — it serialises field-by-field — but keep the types identical
 * to the mirror so the two cannot silently diverge). */
typedef struct __attribute__((packed)) {
    uint8_t  sof;
    uint8_t  src;
    uint8_t  klass;
    uint8_t  seq;
    uint16_t payload;
    uint8_t  crc;
    uint8_t  eof;
} bus_frame_t;

/* ---- Timing. TUNE ON HARDWARE. -------------------------------------------
 * 9600 bps is conservative for a software bit-bang on a 16 MHz AVR. If frames
 * come through corrupted, lower BUS_BITRATE (raise BUS_BIT_US) first. */
#define BUS_BITRATE      9600UL
#define BUS_BIT_US       (1000000UL / BUS_BITRATE)   /* ~104 us */
#define BUS_SLOT_MS      12U                          /* per-slot duration  */
#define BUS_SLOTS        8U                           /* slots / slotframe  */
/* default slotframe; node.ino recomputes the live value from the Pi-pushed
 * g_nslots * g_slotms at runtime, so this constant is informational only. */
#define BUS_SLOTFRAME_MS (BUS_SLOT_MS * BUS_SLOTS)    /* 96 ms */

/* The physical bus pin (open-drain wire). D2 = INT0-capable; chosen so the
 * stretch-goal arbitration mode can use the external interrupt later. */
#define BUS_PIN 2

#endif /* NODE_BUS_H */
