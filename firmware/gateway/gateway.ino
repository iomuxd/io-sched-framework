/*
 * gateway.ino — the unified two-tier node firmware.
 *
 * Tier 1 (scheduling, on the Pi): apps -> ioschedd picks order by policy ->
 *   issues one v1 UART request at a time over USB.
 * Tier 2 (this firmware): the COORDINATOR presents the v1 UART slave protocol
 *   to the daemon, but is really a GATEWAY onto the single-wire bus:
 *     - local device  (LED, servo on board A)  -> executed here, reply on USB
 *     - remote device (CdS on board B)          -> forwarded over the bus to the
 *       NODE, which executes it and answers; the coordinator relays the
 *       result back to the daemon on USB.
 *
 * The bus uses a half-duplex master/slave exchange (LIN-style): the coordinator
 * sends a CMD frame then listens; the node is always listening, executes,
 * and sends a RESP frame. No TDMA/time-sync needed for request/response.
 *
 * Role is fixed at compile time: build with -DROLE_NODE for the node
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
#define CMD_WRITE       0x02
#define CMD_PING        0x03

#define STATUS_OK               0x00
#define STATUS_ERR_UNKNOWN_DEV  0x01
#define STATUS_ERR_DEV_TIMEOUT  0x04

/* DEV_* mirror of common/include/iosched/protocol.h (Arduino can't include it).
 * Remote devices are forwarded over the bus, which carries dev in 3 bits, so
 * every remote ID must be <= 7. Local IDs are unconstrained. */
#define DEV_LED         0x01      /* local  on coordinator (D8)      */
#define DEV_CDS         0x02      /* remote on node        (A0)      */
#define DEV_SERVO       0x03      /* local  on coordinator (D9)      */
#define DEV_STEPPER     0x04      /* remote on node        (D4-D7)   */
#define DEV_RELAY       0x05      /* remote on node        (D10)     */
#define DEV_TEMP        0x06      /* remote on node        (A1, LM35)*/
#define DEV_LED_SLOW    0x08      /* local  on coordinator (D12)     */
#define DEV_BUZZER      0x09      /* local  on coordinator (D11)     */

/* ---- pin map (mirrors docs/wiring-guide.md / unified-device-plan §1) ----- */
#define LED_PIN         8         /* coordinator: fast LED           */
#define SERVO_PIN       9         /* coordinator: servo signal       */
#define RELAY_PIN       10        /* node: relay module IN           */
#define BUZZER_PIN      11        /* coordinator: active buzzer +    */
#define LED_SLOW_PIN    12        /* coordinator: slow LED           */
#define CDS_PIN         A0        /* node: CdS divider               */
#define TEMP_PIN        A1        /* node: LM35 Vout                 */
static const uint8_t STEP_PINS[4] = {4, 5, 6, 7};  /* node: ULN2003 IN1-IN4 */

/* Stepper (28BYJ-48 over ULN2003). v1 is BLOCKING, so a request must finish
 * inside the bus response window: cap the steps moved per request. Larger
 * rotations are driven by the daemon issuing repeated requests. (v2 would push
 * this onto the node's EDF RTOS as an async task — see unified-device-plan §4.)
 * Bus val (11 bits) encodes the move as: bit10 = direction, bits0-9 = steps. */
#define STEP_DIR_BIT    0x0400
#define STEP_COUNT_MASK 0x03FF
#define STEP_MAX        16
#define STEP_DELAY_MS   2

/* Coordinator's per-try bus receive window (see bus_request). It must cover the
 * worst-case node processing — the BLOCKING stepper move — plus the CMD/RESP
 * frame transfers (~8 ms each). Enforce that coupling at compile time so
 * STEP_MAX/STEP_DELAY_MS and the window can't silently drift apart and make a
 * healthy node look dead. */
#define BUS_RECV_WINDOW_US 60000UL
static_assert((unsigned long)STEP_MAX * STEP_DELAY_MS * 1000UL + 20000UL
              <= BUS_RECV_WINDOW_US,
              "stepper blocking move + frame overhead exceeds bus recv window");

/* ---- bus command/response framing (on top of bus_frame_t) ---------------- */
#define BUS_KIND_CMD    0x30
#define BUS_KIND_RESP   0x40
/* CMD payload  = (cmd<<14) | (dev<<11) | (val & 0x7FF)
 * RESP payload = value;  status carried in klass low nibble (0 = OK)         */

static uint8_t g_coord = 1;       /* 1 = coordinator/gateway, 0 = node    */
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

/* Send CMD to the node, wait for its RESP. Returns true on success and
 * writes the status + value. timeout covers the node's processing. */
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

    /* The node processes then replies. The window must cover the WORST-CASE
     * node processing time, because softbus_recv_frame returns idle (r==0)
     * when the window elapses with the line quiet, and we break on idle. A
     * fast device (CdS/temp/relay) replies in <1 ms; the BLOCKING stepper move
     * holds the line quiet for STEP_MAX*STEP_DELAY_MS (~32 ms) before its RESP,
     * so 30 ms would expire mid-move and look like a dead node. 60 ms covers
     * the stepper with margin and is harmless for fast devices (recv returns as
     * soon as the frame arrives). */
    for (uint8_t tries = 0; tries < 3; tries++) {
        int8_t r = softbus_recv_frame(&f, BUS_RECV_WINDOW_US);  /* see define   */
        if (r == 1 && (f.klass & BUS_KIND_MASK) == BUS_KIND_RESP && f.seq == seq) {
            *out_status = f.klass & BUS_CLASS_MASK;
            *out_val    = f.payload;
            return true;
        }
        if (r == 0) break;                 /* idle line: node not answering*/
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
        /* ---- local actuators/sensors (executed here, no bus) ------------- */
        case DEV_LED:
            digitalWrite(LED_PIN, pay ? HIGH : LOW);
            v1_reply(seq, dev, STATUS_OK, 0);
            break;
        case DEV_SERVO:
            servo.write((int)(pay > 180 ? 180 : pay));
            v1_reply(seq, dev, STATUS_OK, 0);
            break;
        case DEV_LED_SLOW:
            digitalWrite(LED_SLOW_PIN, pay ? HIGH : LOW);
            v1_reply(seq, dev, STATUS_OK, 0);
            break;
        case DEV_BUZZER:
            digitalWrite(BUZZER_PIN, pay ? HIGH : LOW);
            v1_reply(seq, dev, STATUS_OK, 0);
            break;

        /* ---- remote devices: forward over the single-wire bus ------------ */
        case DEV_CDS:
        case DEV_TEMP:
        case DEV_RELAY:
        case DEV_STEPPER: {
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

/* ===== node: device execution ========================================= */

/* Half-step sequence for the 28BYJ-48 over a ULN2003 (IN1..IN4 on STEP_PINS).
 * Each nibble bit p drives STEP_PINS[p]; phase persists across calls so
 * consecutive moves continue smoothly. Coils are de-energised after the move
 * (the 28BYJ-48 overheats if left holding). */
static void stepper_move(uint8_t dir, uint16_t steps) {
    static const uint8_t SEQ[8] = {
        0x1, 0x3, 0x2, 0x6, 0x4, 0xC, 0x8, 0x9
    };
    static int phase = 0;
    if (steps > STEP_MAX) steps = STEP_MAX;       /* v1 blocking cap */
    for (uint16_t i = 0; i < steps; i++) {
        phase = (phase + (dir ? -1 : 1)) & 0x07;
        uint8_t m = SEQ[phase];
        for (uint8_t p = 0; p < 4; p++)
            digitalWrite(STEP_PINS[p], (m >> p) & 1);
        delay(STEP_DELAY_MS);
    }
    for (uint8_t p = 0; p < 4; p++)
        digitalWrite(STEP_PINS[p], LOW);          /* de-energise */
}

/* ===== node: answer bus commands ===================================== */

static void node_serve(void) {
    bus_frame_t f;
    int8_t r = softbus_recv_frame(&f, 200000UL);   /* 200 ms listen windows   */
    if (r != 1) return;
    if ((f.klass & BUS_KIND_MASK) != BUS_KIND_CMD) return;

    uint8_t  cmd = (f.payload >> 14) & 0x03;
    uint8_t  dev = (f.payload >> 11) & 0x07;
    uint16_t arg = f.payload & 0x07FF;             /* 11-bit command value    */
    uint8_t  status = STATUS_OK;
    uint16_t val = 0;

    if (cmd == CMD_READ && dev == DEV_CDS)
        val = (uint16_t)analogRead(CDS_PIN);
    else if (cmd == CMD_READ && dev == DEV_TEMP)
        val = (uint16_t)analogRead(TEMP_PIN);
    else if (cmd == CMD_WRITE && dev == DEV_RELAY)
        digitalWrite(RELAY_PIN, arg ? HIGH : LOW);
    else if (cmd == CMD_WRITE && dev == DEV_STEPPER)
        stepper_move((arg & STEP_DIR_BIT) ? 1 : 0, arg & STEP_COUNT_MASK);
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

    /* Role is fixed at compile time (see file header): -DROLE_NODE selects
     * the node; the default build is the coordinator/gateway. */
#if defined(ROLE_NODE)
    g_coord = 0;
#else
    g_coord = 1;
#endif

    if (g_coord) {
        pinMode(LED_PIN, OUTPUT);
        pinMode(LED_SLOW_PIN, OUTPUT);
        pinMode(BUZZER_PIN, OUTPUT);
        servo.attach(SERVO_PIN);
    } else {
        for (uint8_t p = 0; p < 4; p++) {
            pinMode(STEP_PINS[p], OUTPUT);
            digitalWrite(STEP_PINS[p], LOW);
        }
        pinMode(RELAY_PIN, OUTPUT);
        digitalWrite(RELAY_PIN, LOW);
        /* CDS_PIN (A0) / TEMP_PIN (A1) are analog inputs by default */
    }
}

void loop() {
    if (g_coord) {
        static uint8_t buf[UART_FRAME_SIZE];
        if (v1_read(buf)) coord_handle(buf);
    } else {
        node_serve();
    }
}
