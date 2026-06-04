/*
 * gateway.ino — the unified two-tier node firmware.
 *
 * Tier 1 (scheduling, on the Pi): apps -> ioschedd picks order by policy ->
 *   issues one v1 UART request at a time over USB.
 * Tier 2 (this firmware): the COORDINATOR presents the v1 UART slave protocol
 *   to the daemon, but is really a GATEWAY onto the single-wire bus:
 *     - local device  (LED, servo on board A)  -> executed here, reply on USB
 *     - remote device (CdS on board B)          -> forwarded over the bus to the
 *       FOLLOWER, which executes it and answers; the coordinator relays the
 *       result back to the daemon on USB.
 *
 * The bus uses a half-duplex master/slave exchange (LIN-style): the coordinator
 * sends a CMD frame then listens; the follower is always listening, executes,
 * and sends a RESP frame. No TDMA/time-sync needed for request/response.
 *
 * Role is fixed at compile time: build with -DROLE_FOLLOWER for the follower
 * (board B); the default build is the coordinator/gateway (board A).
 *
 * Same v1 wire format as firmware/firmware.ino so the daemon is UNCHANGED:
 *   8 bytes: SOF(0xAA) SEQ CMD DEV PAYLOAD_LO PAYLOAD_HI CRC8 EOF(0x55)
 *   response reuses the frame with byte[2] = STATUS.
 */

#include <Arduino.h>
#include <Servo.h>

#include "softbus.h"          /* bus PHY (open-drain bit-bang) + crc8 */

/* ---- v1 UART protocol (USB side, daemon <-> coordinator) ------------------ */
#define UART_SOF        0xAA
#define UART_EOF        0x55
#define UART_FRAME_SIZE 8

#define CMD_READ        0x01
#define CMD_PING        0x03

#define STATUS_OK               0x00
#define STATUS_ERR_UNKNOWN_DEV  0x01
#define STATUS_ERR_DEV_TIMEOUT  0x04

#define DEV_LED         0x01      /* local on coordinator (D8)  */
#define DEV_CDS         0x02      /* remote on follower  (A0)   */
#define DEV_SERVO       0x03      /* local on coordinator (D9)  */

#define LED_PIN         8
#define SERVO_PIN       9
#define CDS_PIN         A0

/* ---- bus command/response framing (on top of bus_frame_t) ---------------- */
#define BUS_KIND_CMD    0x30
#define BUS_KIND_RESP   0x40
/* CMD payload  = (cmd<<14) | (dev<<11) | (val & 0x7FF)
 * RESP payload = value;  status carried in klass low nibble (0 = OK)         */

static uint8_t g_coord = 1;       /* 1 = coordinator/gateway, 0 = follower    */
static Servo   servo;

/* ===== shared v1 frame helpers (USB) ===================================== */

static bool v1_read(uint8_t *buf) {
    static uint8_t pos = 0;
    if (pos == 0) {
        while (Serial.available()) {
            uint8_t b = (uint8_t)Serial.read();
            if (b == UART_SOF) { buf[0] = b; pos = 1; break; }
        }
    }
    while (Serial.available() && pos > 0 && pos < UART_FRAME_SIZE)
        buf[pos++] = (uint8_t)Serial.read();
    if (pos < UART_FRAME_SIZE) return false;
    pos = 0;
    if (buf[7] != UART_EOF || softbus_crc8(buf + 1, 5) != buf[6]) return false;
    return true;
}

static void v1_reply(uint8_t seq, uint8_t dev, uint8_t status, uint16_t payload) {
    uint8_t buf[UART_FRAME_SIZE];
    buf[0] = UART_SOF;
    buf[1] = seq;
    buf[2] = status;                       /* byte[2] = STATUS on the reply   */
    buf[3] = dev;
    buf[4] = (uint8_t)(payload & 0xFF);
    buf[5] = (uint8_t)((payload >> 8) & 0xFF);
    buf[6] = softbus_crc8(buf + 1, 5);
    buf[7] = UART_EOF;
    Serial.write(buf, UART_FRAME_SIZE);
}

/* ===== coordinator: forward a remote request over the bus ================ */

/* Send CMD to the follower, wait for its RESP. Returns true on success and
 * writes the status + value. timeout covers the follower's processing. */
static bool bus_request(uint8_t seq, uint8_t cmd, uint8_t dev, uint16_t val,
                        uint8_t *out_status, uint16_t *out_val) {
    bus_frame_t f;
    f.src     = 0;
    f.klass   = BUS_KIND_CMD;
    f.seq     = seq;
    f.payload = (uint16_t)(((uint16_t)(cmd & 0x03) << 14) |
                           ((uint16_t)(dev & 0x07) << 11) |
                           (val & 0x07FF));
    softbus_send_frame(&f);                /* ~8.3 ms, then we listen         */

    /* The follower processes (~hundreds of us) then replies; give it room. */
    for (uint8_t tries = 0; tries < 3; tries++) {
        int8_t r = softbus_recv_frame(&f, 30000UL);   /* 30 ms window         */
        if (r == 1 && (f.klass & BUS_KIND_MASK) == BUS_KIND_RESP && f.seq == seq) {
            *out_status = f.klass & BUS_CLASS_MASK;
            *out_val    = f.payload;
            return true;
        }
        if (r == 0) break;                 /* idle line: follower not answering*/
    }
    return false;
}

static void coord_handle(const uint8_t *fr) {
    uint8_t  seq = fr[1];
    uint8_t  cmd = fr[2];
    uint8_t  dev = fr[3];
    uint16_t pay = (uint16_t)fr[4] | ((uint16_t)fr[5] << 8);

    if (cmd == CMD_PING) { v1_reply(seq, dev, STATUS_OK, 0); return; }

    switch (dev) {
        case DEV_LED:                      /* local actuator */
            digitalWrite(LED_PIN, pay ? HIGH : LOW);
            v1_reply(seq, dev, STATUS_OK, 0);
            break;
        case DEV_SERVO:                    /* local actuator */
            servo.write((int)(pay > 180 ? 180 : pay));
            v1_reply(seq, dev, STATUS_OK, 0);
            break;
        case DEV_CDS: {                    /* remote: goes over the bus */
            /* bus_request fills st/val on success; on failure they keep these
             * defaults, so a single reply path covers both outcomes. */
            uint8_t  st  = STATUS_ERR_DEV_TIMEOUT;
            uint16_t val = 0;
            bus_request(seq, cmd, dev, pay, &st, &val);
            v1_reply(seq, dev, st, val);
            break;
        }
        default:
            v1_reply(seq, dev, STATUS_ERR_UNKNOWN_DEV, 0);
            break;
    }
}

/* ===== follower: answer bus commands ===================================== */

static void follower_serve(void) {
    bus_frame_t f;
    int8_t r = softbus_recv_frame(&f, 200000UL);   /* 200 ms listen windows   */
    if (r != 1) return;
    if ((f.klass & BUS_KIND_MASK) != BUS_KIND_CMD) return;

    uint8_t  cmd = (f.payload >> 14) & 0x03;
    uint8_t  dev = (f.payload >> 11) & 0x07;
    uint8_t  status = STATUS_OK;
    uint16_t val = 0;

    if (cmd == CMD_READ && dev == DEV_CDS)
        val = (uint16_t)analogRead(CDS_PIN);
    else
        status = STATUS_ERR_UNKNOWN_DEV;

    bus_frame_t resp;
    resp.src     = 1;
    resp.klass   = (uint8_t)(BUS_KIND_RESP | (status & BUS_CLASS_MASK));
    resp.seq     = f.seq;
    resp.payload = val;
    softbus_send_frame(&resp);
}

void setup() {
    Serial.begin(115200);
    softbus_init();

    /* Role is fixed at compile time (see file header): -DROLE_FOLLOWER selects
     * the follower; the default build is the coordinator/gateway. */
#if defined(ROLE_FOLLOWER)
    g_coord = 0;
#else
    g_coord = 1;
#endif

    if (g_coord) {
        pinMode(LED_PIN, OUTPUT);
        servo.attach(SERVO_PIN);
    }
    /* follower: CDS_PIN is analog input by default; nothing to init */
}

void loop() {
    if (g_coord) {
        static uint8_t buf[UART_FRAME_SIZE];
        if (v1_read(buf)) coord_handle(buf);
    } else {
        follower_serve();
    }
}
