#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

// Frame makers
#define UART_SOF        0xAA
#define UART_EOF        0x55
#define UART_FRAME_SIZE 8

// CRC-8 polynomial
#define CRC8_POLY   0x07

// Command
#define CMD_READ    0x01
#define CMD_WRITE   0x02
#define CMD_PING    0x03
#define CMD_INFO    0x04

// Status
#define STATUS_OK               0x00
#define STATUS_ERR_UNKNOWN_DEV  0x01
#define STATUS_ERR_UNKNOWN_CMD  0x02
#define STATUS_ERR_CRC          0x03
#define STATUS_ERR_DEV_TIMEOUT  0x04

// Device IDs (the DEV field on the wire). Firmware mirrors these in
// firmware/devices.h since the Arduino sketch can't include this header.
//
// Two-tier note: IDs forwarded over the single-wire bus must fit the bus
// frame's 3-bit dev field (see gateway.ino bus_request), so every *remote*
// device ID must be <= 7. Local (coordinator) devices never touch the bus and
// have no such limit. Remote = {CDS, STEPPER, RELAY, TEMP} = {2,4,5,6} <= 7.
#define DEV_LED         0x01    /* local  on coordinator (D8)      */
#define DEV_CDS         0x02    /* remote on node        (A0)      */
#define DEV_SERVO       0x03    /* local  on coordinator (D9)      */
#define DEV_STEPPER     0x04    /* remote on node        (D4-D7)   */
#define DEV_RELAY       0x05    /* remote on node        (D10)     */
#define DEV_TEMP        0x06    /* remote on node        (A1, LM35)*/
#define DEV_LED_SLOW    0x08    /* local  on coordinator (D12)     */
#define DEV_BUZZER      0x09    /* local  on coordinator (D11)     */

/** UART frame: 8-byte fixed-size packet for serial communication */
typedef struct __attribute__((packed)) {
    /** Start of frame (UART_SOF: 0xAA) */
    uint8_t sof;
    /** Sequence number */
    uint8_t seq;
    /** Command code (CMD_READ, CMD_WRITE, ...) */
    uint8_t cmd;
    /** Target device ID */
    uint8_t dev;
    /** Command-specific data */
    uint16_t payload;
    /** CRC-8 checksum (over seq, cmd, dev, payload) */
    uint8_t crc;
    /** End of frame (UART_EOF: 0x55) */
    uint8_t eof;
} uart_frame_t;

#endif /* PROTOCOL_H */
