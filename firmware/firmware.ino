#include <Arduino.h>
#include <Servo.h>
#include <stdint.h>

#include "devices.h"

// Protocol constants — keep in sync with common/include/iosched/protocol.h
#define UART_SOF        0xAA
#define UART_EOF        0x55
#define UART_FRAME_SIZE 8
#define CRC8_POLY       0x07

#define CMD_READ    0x01
#define CMD_WRITE   0x02
#define CMD_PING    0x03
#define CMD_INFO    0x04

#define STATUS_OK               0x00
#define STATUS_ERR_UNKNOWN_DEV  0x01
#define STATUS_ERR_UNKNOWN_CMD  0x02
#define STATUS_ERR_CRC          0x03
#define STATUS_ERR_DEV_TIMEOUT  0x04

/* Device IDs and pin assignments live in devices.h. LED and CDS are handled
 * by the pure-C devices module; the servo (Servo C++ class) is driven here. */

static Servo servo;


static uint8_t crc8(const uint8_t *data, uint8_t len) {
    uint8_t crc = 0x00;
    for (uint8_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ CRC8_POLY)
                               : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

// Incremental frame reader. Accumulates bytes across loop iterations using
// internal pos state; returns true once a validated 8-byte frame is in buf.
// EOF or CRC mismatch silently drops the frame — daemon will retry.
static bool read_frame(uint8_t *buf) {
    static uint8_t pos = 0;

    if (pos == 0) {
        while (Serial.available()) {
            uint8_t b = (uint8_t)Serial.read();
            if (b == UART_SOF) {
                buf[0] = b;
                pos = 1;
                break;
            }
        }
    }

    while (Serial.available() && pos > 0 && pos < UART_FRAME_SIZE) {
        buf[pos++] = (uint8_t)Serial.read();
    }

    if (pos < UART_FRAME_SIZE) {
        return false;
    }

    pos = 0;
    if (buf[7] != UART_EOF || crc8(buf + 1, 5) != buf[6]) {
        return false;
    }
    return true;
}

static void send_response(uint8_t seq, uint8_t dev, uint8_t status, uint16_t payload) {
    uint8_t buf[UART_FRAME_SIZE];
    buf[0] = UART_SOF;
    buf[1] = seq;
    buf[2] = status;
    buf[3] = dev;
    buf[4] = (uint8_t)(payload & 0xFF);
    buf[5] = (uint8_t)((payload >> 8) & 0xFF);
    buf[6] = crc8(buf + 1, 5);
    buf[7] = UART_EOF;
    Serial.write(buf, UART_FRAME_SIZE);
}

static void handle_ping(const uint8_t *frame) {
    send_response(frame[1], frame[3], STATUS_OK, 0);
}

static void handle_write(const uint8_t *frame) {
    uint8_t  seq     = frame[1];
    uint8_t  dev     = frame[3];
    uint16_t payload = (uint16_t)frame[4] | ((uint16_t)frame[5] << 8);

    switch (dev) {
        case DEV_LED:
            dev_led_write(payload);
            send_response(seq, dev, STATUS_OK, 0);
            break;
        case DEV_SERVO:
            servo.write((int)(payload > 180 ? 180 : payload));
            send_response(seq, dev, STATUS_OK, 0);
            break;
        default:
            send_response(seq, dev, STATUS_ERR_UNKNOWN_DEV, 0);
            break;
    }
}

static void handle_read(const uint8_t *frame) {
    uint8_t seq = frame[1];
    uint8_t dev = frame[3];

    switch (dev) {
        case DEV_CDS:
            send_response(seq, dev, STATUS_OK, dev_cds_read());
            break;
        default:
            send_response(seq, dev, STATUS_ERR_UNKNOWN_DEV, 0);
            break;
    }
}

static void dispatch_frame(const uint8_t *frame) {
    uint8_t seq = frame[1];
    uint8_t cmd = frame[2];
    uint8_t dev = frame[3];

    switch (cmd) {
        case CMD_PING:
            handle_ping(frame);
            break;
        case CMD_WRITE:
            handle_write(frame);
            break;
        case CMD_READ:
            handle_read(frame);
            break;
        default:
            send_response(seq, dev, STATUS_ERR_UNKNOWN_CMD, 0);
            break;
    }
}

void setup() {
    Serial.begin(115200);
    dev_led_init();
    dev_cds_init();
    servo.attach(SERVO_PIN);
}

void loop() {
    static uint8_t buf[UART_FRAME_SIZE];
    if (read_frame(buf)) {
        dispatch_frame(buf);
    }
}
