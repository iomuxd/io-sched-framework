#include <Arduino.h>
#include "softbus.h"

/*
 * NOTE: this is a copy of firmware/node/softbus.cpp that DELIBERATELY diverges:
 * tx_byte/rx_byte disable interrupts around the bit-timing windows. The gateway
 * build has no Timer2 kernel tick, so killing IRQs there gives jitter-free bit
 * timing; firmware/node/'s copy must NOT do this — it needs the Timer2 ISR live
 * to keep its TDMA slot clock. Keep the two in sync EXCEPT for that IRQ delta.
 * (Arduino compiles only sources in the sketch dir, hence the copy rather than
 * a shared file.)
 */

/* --- line primitives (open-drain) ----------------------------------------- */
static inline void bus_drive_low(void) { pinMode(BUS_PIN, OUTPUT); digitalWrite(BUS_PIN, LOW); }
static inline void bus_release(void)   { pinMode(BUS_PIN, INPUT_PULLUP); }   /* recessive HIGH */
static inline uint8_t bus_read(void)   { return (uint8_t)digitalRead(BUS_PIN); }

uint8_t softbus_crc8(const uint8_t *data, uint8_t len) {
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

void softbus_init(void) {
    bus_release();   /* idle = recessive (line held HIGH by the pull-up) */
}

/* --- byte-level bit-bang --------------------------------------------------- */
/* 8N1, LSB first. delayMicroseconds is accurate enough at 9600 bps (~104 us). */
static void tx_byte(uint8_t b) {
    /* Interrupts OFF for the whole byte: this firmware has no Timer2 kernel
     * tick, and the daemon is quiescent on USB while a frame is in flight, so
     * disabling IRQs gives jitter-free bit timing (the USART RX ISR would
     * otherwise steal ~us mid-bit and corrupt frames under back-to-back load). */
    noInterrupts();
    bus_drive_low();                 /* start bit (0) */
    delayMicroseconds(BUS_BIT_US);
    for (uint8_t i = 0; i < 8; i++) {
        if (b & 0x01) bus_release(); /* data bit 1 = recessive */
        else          bus_drive_low();/* data bit 0 = dominant  */
        delayMicroseconds(BUS_BIT_US);
        b >>= 1;
    }
    bus_release();                   /* stop bit (1) */
    delayMicroseconds(BUS_BIT_US);
    interrupts();
}

/* Wait for a start-bit falling edge, then sample 8 data bits at mid-bit.
 * Returns 1 on success, 0 on timeout. */
static int8_t rx_byte(uint8_t *out, uint32_t timeout_us) {
    uint32_t t0 = micros();
    while (bus_read() == HIGH) {                 /* idle high; wait for start */
        if ((micros() - t0) > timeout_us) return 0;
    }
    /* Start edge seen — IRQs off for the sampling so bit centres don't drift
     * (the wait above keeps IRQs on so micros() works for the timeout). */
    noInterrupts();
    /* move to the middle of the first DATA bit (1.5 bit periods from the edge) */
    delayMicroseconds(BUS_BIT_US + BUS_BIT_US / 2);
    uint8_t b = 0;
    for (uint8_t i = 0; i < 8; i++) {
        if (bus_read() == HIGH) b |= (uint8_t)(1u << i);
        delayMicroseconds(BUS_BIT_US);
    }
    interrupts();
    /* we are now around the stop bit; no need to verify it strictly */
    *out = b;
    return 1;
}

void softbus_send_frame(bus_frame_t *f) {
    uint8_t buf[BUS_FRAME_SIZE];
    f->sof = BUS_SOF;
    f->eof = BUS_EOF;
    buf[0] = f->sof;
    buf[1] = f->src;
    buf[2] = f->klass;
    buf[3] = f->seq;
    buf[4] = (uint8_t)(f->payload & 0xFF);
    buf[5] = (uint8_t)((f->payload >> 8) & 0xFF);
    f->crc = softbus_crc8(buf + 1, 5);
    buf[6] = f->crc;
    buf[7] = f->eof;

    /* tx_byte() disables interrupts around each byte's bit timing: this build
     * has no Timer2 tick to keep alive, and the daemon is quiescent on USB
     * mid-frame, so jitter-free timing is worth the brief IRQ-off window.
     * See the file-top NOTE on the deliberate divergence from node/softbus.cpp. */
    for (uint8_t i = 0; i < BUS_FRAME_SIZE; i++) tx_byte(buf[i]);
}

int8_t softbus_recv_frame(bus_frame_t *f, uint32_t timeout_us) {
    uint8_t buf[BUS_FRAME_SIZE];

    /* The first byte uses the caller's timeout (line may be idle). Once a frame
     * has started, the remaining bytes must arrive back-to-back, so give them a
     * tight per-byte timeout (~2 byte times). rx_byte() keeps IRQs on only while
     * waiting for the start edge (so micros() runs), then disables them across
     * the bit sampling — see the file-top NOTE. */
    int8_t ok = rx_byte(&buf[0], timeout_us);
    if (ok) {
        for (uint8_t i = 1; i < BUS_FRAME_SIZE && ok; i++)
            ok = rx_byte(&buf[i], 20UL * BUS_BIT_US);
    }

    if (!ok) return 0;               /* timeout */
    if (buf[0] != BUS_SOF || buf[7] != BUS_EOF) return -1;
    if (softbus_crc8(buf + 1, 5) != buf[6])     return -1;

    f->sof     = buf[0];
    f->src     = buf[1];
    f->klass   = buf[2];
    f->seq     = buf[3];
    f->payload = (uint16_t)buf[4] | ((uint16_t)buf[5] << 8);
    f->crc     = buf[6];
    f->eof     = buf[7];
    return 1;
}
