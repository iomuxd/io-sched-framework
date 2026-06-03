#ifndef SOFTBUS_H
#define SOFTBUS_H

/*
 * softbus — single-wire, half-duplex software UART over the open-drain bus.
 *
 * Why software (not the hardware USART): the ATmega328P's one USART is wired to
 * USB (the monitor link to the Pi), and it is push-pull — it cannot share a
 * wired-AND line. So the bus is bit-banged on a GPIO configured open-drain:
 *   recessive (logical 1): pin = INPUT_PULLUP   -> line pulled HIGH
 *   dominant  (logical 0): pin = OUTPUT, LOW     -> line pulled LOW
 * No node ever drives HIGH, so simultaneous transmits can never short.
 *
 * Timing model: because the MAC is TDMA and nodes are time-synced, both TX and
 * RX happen at known slot times. We therefore use BLOCKING, micros()-timed
 * bit-bang routines rather than an async RX interrupt — simpler and far more
 * robust to get right than interrupt-driven sampling. A whole 8-byte frame is
 * ~8.3 ms, which fits inside one 12 ms slot dedicated to that transfer.
 *
 * Frame format: 8N1 per byte (start=0, 8 data LSB-first, stop=1), 8 bytes total
 * laid out as bus_frame_t. CRC-8 over bytes [src,klass,seq,payload_lo,payload_hi].
 */

#include <stdint.h>
#include "node_bus.h"

void    softbus_init(void);

/* Transmit one frame (blocking, ~8.3 ms @ 9600 bps). Fills sof/eof/crc. */
void    softbus_send_frame(bus_frame_t *f);

/* Receive one frame. Waits up to `timeout_us` for a start bit, then clocks in
 * the rest. Returns 1 = valid frame, 0 = timed out (line idle), -1 = framing
 * or CRC error. */
int8_t  softbus_recv_frame(bus_frame_t *f, uint32_t timeout_us);

uint8_t softbus_crc8(const uint8_t *data, uint8_t len);

#endif /* SOFTBUS_H */
