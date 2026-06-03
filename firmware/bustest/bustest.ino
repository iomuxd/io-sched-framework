/*
 * bustest.ino — standalone diagnostic for the open-drain single-wire bus.
 *
 * Proves the PHYSICAL bus + bit-bang timing work, in isolation from the RTOS,
 * TDMA, and peripherals. Flash one board as SENDER, the other as RECEIVER, then
 * swap roles to test the other direction. If frames arrive with "ok", the wire
 * and bitrate are good and you can move on to the full node sketch.
 *
 * Wiring (see docs/wiring-guide.md): both boards' D2 tied together, GND tied
 * together, one 10k pull-up from the bus wire to 5V.
 *
 * Tuning: if RECEIVER prints "BAD" / garbage, lower BITRATE (e.g. 4800, 2400)
 * on BOTH boards. Slower = more robust for a software bit-bang.
 *
 *   arduino-cli compile --fqbn arduino:avr:uno firmware/bustest
 *   arduino-cli upload  --fqbn arduino:avr:uno -p /dev/ttyACM0 firmware/bustest
 */

#include <Arduino.h>

#define ROLE_SENDER    0
#define ROLE_RECEIVER  1
#define ROLE           ROLE_RECEIVER /* <-- set per board, then re-flash */

#define BITRATE   9600UL
#define BIT_US    (1000000UL / BITRATE)
#define BUS_PIN   2
#define SOF       0xAA
#define EOF_      0x55
#define FRAME_SZ  8
#define CRC_POLY  0x07

static inline void drive_low(void) { pinMode(BUS_PIN, OUTPUT); digitalWrite(BUS_PIN, LOW); }
static inline void release(void)   { pinMode(BUS_PIN, INPUT_PULLUP); }
static inline uint8_t rd(void)     { return (uint8_t)digitalRead(BUS_PIN); }

static uint8_t crc8(const uint8_t *d, uint8_t n) {
    uint8_t c = 0;
    for (uint8_t i = 0; i < n; i++) {
        c ^= d[i];
        for (uint8_t b = 0; b < 8; b++)
            c = (c & 0x80) ? (uint8_t)((c << 1) ^ CRC_POLY) : (uint8_t)(c << 1);
    }
    return c;
}

static void tx_byte(uint8_t b) {
    drive_low(); delayMicroseconds(BIT_US);              /* start */
    for (uint8_t i = 0; i < 8; i++) {
        if (b & 1) release(); else drive_low();
        delayMicroseconds(BIT_US);
        b >>= 1;
    }
    release(); delayMicroseconds(BIT_US);                /* stop */
}

static int8_t rx_byte(uint8_t *out, uint32_t timeout_us) {
    uint32_t t0 = micros();
    while (rd() == HIGH) if ((micros() - t0) > timeout_us) return 0;
    delayMicroseconds(BIT_US + BIT_US / 2);
    uint8_t b = 0;
    for (uint8_t i = 0; i < 8; i++) {
        if (rd() == HIGH) b |= (uint8_t)(1u << i);
        delayMicroseconds(BIT_US);
    }
    *out = b;
    return 1;
}

void setup() {
    Serial.begin(115200);
    release();
    Serial.print("bustest ready, role=");
    Serial.print(ROLE == ROLE_SENDER ? "SENDER" : "RECEIVER");
    Serial.print(", bitrate="); Serial.println(BITRATE);
}

#if ROLE == ROLE_SENDER
void loop() {
    static uint16_t n = 0;
    uint8_t f[FRAME_SZ];
    f[0] = SOF; f[1] = 0x01; f[2] = 0x10; f[3] = (uint8_t)n;
    f[4] = (uint8_t)(n & 0xFF); f[5] = (uint8_t)(n >> 8);
    f[6] = crc8(f + 1, 5); f[7] = EOF_;
    for (uint8_t i = 0; i < FRAME_SZ; i++) tx_byte(f[i]);
    Serial.print("TX #"); Serial.println(n);
    n++;
    delay(500);
}
#else  /* RECEIVER */
void loop() {
    uint8_t f[FRAME_SZ];
    if (!rx_byte(&f[0], 1000000UL)) return;          /* wait for a start bit */
    int8_t ok = 1;
    for (uint8_t i = 1; i < FRAME_SZ && ok; i++)
        ok = rx_byte(&f[i], 20UL * BIT_US);
    if (!ok) { Serial.println("RX timeout mid-frame"); return; }

    bool good = (f[0] == SOF && f[7] == EOF_ && crc8(f + 1, 5) == f[6]);
    uint16_t val = (uint16_t)f[4] | ((uint16_t)f[5] << 8);
    Serial.print(good ? "ok   val=" : "BAD  raw=");
    if (good) Serial.println(val);
    else {
        for (uint8_t i = 0; i < FRAME_SZ; i++) { Serial.print(f[i], HEX); Serial.print(' '); }
        Serial.println();
    }
}
#endif
