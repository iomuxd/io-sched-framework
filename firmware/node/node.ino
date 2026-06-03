/*
 * node.ino — one node of the deterministic single-wire field bus.
 *
 * Each Arduino runs this same sketch; set NODE_ID per board before flashing.
 * The node is a small real-time system (see rtos.h): a Timer2-ticked EDF kernel
 * schedules local tasks (servo control loop, sensor sampling, a button-driven
 * sporadic event) together with the TDMA bus communication. The bus is the
 * open-drain single wire driven by softbus.cpp.
 *
 * MAC: a 3-slot TDMA slotframe (matched to 2 nodes):
 *     slot 0  BEACON     coordinator broadcasts; follower re-syncs its clock
 *     slot 1  COORD data coordinator -> bus;      follower listens (optional)
 *     slot 2  FOLLOWER   follower -> bus;          coordinator captures + logs
 *
 * Telemetry: each node streams compact CSV lines over USB (hardware Serial) to
 * the Raspberry Pi, which is NOT on the bus — it only monitors and computes the
 * offline schedule (see daemon/Pi-side tooling).
 *
 *   Timer map: Timer2 = kernel tick, Timer1 = Servo, Timer0 = micros() (softbus
 *   bit timing + jitter measurement). Do not add a library that grabs Timer2.
 *   (This is why the sporadic trigger is a button, not the IR receiver — the
 *   IRremote library contends for Timer2.)
 */

#include <Arduino.h>
#include <Servo.h>

#include "node_bus.h"
#include "softbus.h"
#include "rtos.h"

/* ======= per-board configuration =========================================
 * Flash board A with NODE_ID 0 (coordinator), board B with NODE_ID 1.       */
#define NODE_ID  BUS_NODE_COORD      /* 0 = coordinator, 1 = follower         */

/* slot map */
#define SLOT_BEACON    0
#define SLOT_COORD     1
#define SLOT_FOLLOWER  2
#define NSLOTS         3
#define SLOTFRAME_MS   (NSLOTS * BUS_SLOT_MS)

/* pins */
#define SERVO_PIN  9
#define CDS_PIN    A0
#define BTN_PIN    4                 /* sporadic event source (INPUT_PULLUP)  */
#define MISS_LED   13                /* lights on a local deadline miss       */

static Servo  servo;
static int8_t tid_control, tid_sensor, tid_button, tid_event;

/* shared state between tasks (single-threaded cooperative kernel => no locks) */
static volatile uint16_t g_sensor_val = 0;
static volatile uint8_t  g_servo_pos  = 90;
static volatile uint8_t  g_event_pending = 0;   /* queued EVENT to transmit   */
static uint8_t           g_tx_seq = 0;

/* ======= local tasks ====================================================== */

/* control loop: nudge the servo. Tight deadline -> the kernel runs it first
 * among ready tasks (EDF). Kept trivial so it never blocks. */
static void task_control(void) {
    static int8_t dir = 1;
    int p = g_servo_pos + dir;
    if (p >= 150) { p = 150; dir = -1; }
    if (p <= 30)  { p = 30;  dir =  1; }
    g_servo_pos = (uint8_t)p;
    servo.write(p);
}

/* sensor sampling: loose deadline. */
static void task_sensor(void) {
    g_sensor_val = (uint16_t)analogRead(CDS_PIN);
}

/* button poll: on a press edge, release the sporadic emergency task. */
static void task_button(void) {
    static uint8_t prev = HIGH;
    uint8_t now = digitalRead(BTN_PIN);
    if (prev == HIGH && now == LOW)          /* falling edge = press */
        rtos_trigger(tid_event);
    prev = now;
}

/* sporadic emergency: just queue an EVENT frame for the next TX slot. Bounded
 * bus latency is one slotframe (a property of TDMA, discussed in the report). */
static void task_event(void) {
    g_event_pending = 1;
}

/* ======= bus / slot engine ================================================ */

static void send_beacon(void) {
    bus_frame_t f;
    f.src     = NODE_ID;
    f.klass   = BUS_KIND_BEACON;
    f.seq     = g_tx_seq++;
    f.payload = (uint16_t)(rtos_now_ms() / SLOTFRAME_MS);   /* epoch counter */
    softbus_send_frame(&f);
}

/* transmit this node's slot: an EVENT takes priority over routine DATA. */
static void send_my_slot(void) {
    bus_frame_t f;
    f.src = NODE_ID;
    f.seq = g_tx_seq++;
    if (g_event_pending) {
        g_event_pending = 0;
        f.klass   = BUS_KIND_EVENT | BUS_CLASS_EMERGENCY;
        f.payload = 0xE000;                       /* event marker */
    } else {
        f.klass   = BUS_KIND_DATA | BUS_CLASS_CONTROL;
        f.payload = (NODE_ID == BUS_NODE_COORD) ? g_servo_pos : g_sensor_val;
    }
    softbus_send_frame(&f);
}

/* capture a frame from the bus and forward it to the Pi as a CSV log line. */
static void recv_and_log(uint8_t slot) {
    bus_frame_t f;
    int8_t r = softbus_recv_frame(&f, (uint32_t)BUS_SLOT_MS * 1000UL - 1000UL);
    if (r == 1) {
        Serial.print("RX,");  Serial.print(rtos_now_ms());
        Serial.print(",slot="); Serial.print(slot);
        Serial.print(",src="); Serial.print(f.src);
        Serial.print(",kind="); Serial.print(f.klass, HEX);
        Serial.print(",val="); Serial.println(f.payload);
    }
    /* r == 0 (idle) or r == -1 (crc/framing) are silently ignored */
}

/* runs frequently; acts once per slot transition. Decoupled from the slot
 * boundary phase by reading the clock directly, so it tolerates tick jitter. */
static void task_bus(void) {
    static int8_t last_slot = -1;
    uint32_t now  = rtos_now_ms();
    uint8_t  slot = (uint8_t)((now / BUS_SLOT_MS) % NSLOTS);
    if (slot == last_slot) return;
    last_slot = slot;

    if (NODE_ID == BUS_NODE_COORD) {
        switch (slot) {
            case SLOT_BEACON:   send_beacon();        break;
            case SLOT_COORD:    send_my_slot();       break;
            case SLOT_FOLLOWER: recv_and_log(slot);   break;
        }
    } else { /* follower */
        switch (slot) {
            case SLOT_BEACON: {
                /* listen for the beacon and snap our clock to slot-0 start
                 * (coarse time sync; jitter <= a couple of ms). */
                bus_frame_t f;
                int8_t r = softbus_recv_frame(&f, (uint32_t)BUS_SLOT_MS * 1000UL);
                if (r == 1 && (f.klass & BUS_KIND_MASK) == BUS_KIND_BEACON)
                    rtos_resync((now / SLOTFRAME_MS) * SLOTFRAME_MS);
                break;
            }
            case SLOT_COORD:    recv_and_log(slot);   break;
            case SLOT_FOLLOWER: send_my_slot();       break;
        }
    }
}

/* periodic telemetry of local kernel stats to the Pi (deadline-miss tracking) */
static void task_report(void) {
    Serial.print("ST,");   Serial.print(rtos_now_ms());
    Serial.print(",node="); Serial.print(NODE_ID);
    Serial.print(",ctl_runs="); Serial.print(rtos_task_runs(tid_control));
    Serial.print(",ctl_miss="); Serial.print(rtos_task_misses(tid_control));
    Serial.print(",sns_miss="); Serial.println(rtos_task_misses(tid_sensor));
    digitalWrite(MISS_LED, rtos_task_misses(tid_control) ? HIGH : LOW);
}
static int8_t tid_report;

/* ======= setup / loop ===================================================== */

void setup() {
    Serial.begin(115200);
    pinMode(BTN_PIN, INPUT_PULLUP);
    pinMode(MISS_LED, OUTPUT);
    servo.attach(SERVO_PIN);
    softbus_init();
    rtos_init();

    /* register tasks: (fn, period_ms, deadline_ms). 0 period = sporadic. */
    tid_control = rtos_add_task(task_control, 20,  20);
    tid_sensor  = rtos_add_task(task_sensor, 100, 100);
    tid_button  = rtos_add_task(task_button,   5,   5);
    tid_event   = rtos_add_task(task_event,    0,  25);   /* sporadic, tight  */
    tid_report  = rtos_add_task(task_report, 500, 500);
    /* bus engine polled often; deadline = slot so it sorts ahead when due */
    rtos_add_task(task_bus, 2, BUS_SLOT_MS);

    rtos_run();   /* never returns */
}

void loop() { /* unused — rtos_run() owns the CPU */ }
