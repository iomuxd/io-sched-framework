/*
 * node.ino — one node of the deterministic single-wire field bus.
 *
 * Every Arduino runs this same sketch. At boot the node waits for a CFG line
 * from the Raspberry Pi (the control plane) over USB; the Pi computes the TDMA
 * slot schedule and pushes each node its identity + slot assignment. Without
 * the Pi the node falls back to compiled defaults after a timeout (dev only) —
 * in the real system the Pi is required to configure the bus.
 *
 *   CFG id=<n> slot=<dataSlot> nslots=<n> slotms=<n> coord=<0|1>
 *
 * Slot model: slot 0 = BEACON (the coordinator transmits it; everyone else
 * listens and re-syncs their clock). Slots 1..nslots-1 are DATA slots, one per
 * node. A node transmits only in slot 0 (if coordinator) and in its own data
 * slot, so the schedule is collision-free.
 *
 * The node is a small real-time system (rtos.h): a Timer2-ticked EDF kernel
 * schedules local tasks (servo control loop, sensor sampling, button-driven
 * sporadic event) together with the TDMA bus communication on the open-drain
 * wire (softbus.cpp). It streams CSV telemetry back to the Pi over USB.
 *
 *   Timer map: Timer2 = kernel tick, Timer1 = Servo, Timer0 = micros() (softbus
 *   bit timing + jitter). Do not add a library that grabs Timer2 (e.g. IRremote)
 *   — that is why the sporadic trigger is a button, not the IR receiver.
 */

#include <Arduino.h>
#include <Servo.h>
#include <string.h>
#include <stdlib.h>

#include "node_bus.h"
#include "softbus.h"
#include "rtos.h"

/* fallback identity if the Pi never sends CFG (dev without control plane) */
#define DEFAULT_ID        BUS_NODE_COORD
#define CONFIG_TIMEOUT_MS 8000

/* runtime slot configuration — set by CFG from the Pi, or defaults */
static uint8_t  g_id       = DEFAULT_ID;
static uint8_t  g_coord    = 1;     /* owns slot 0 / emits the beacon       */
static uint8_t  g_data_slot= 1;     /* this node's TDMA data slot           */
static uint8_t  g_nslots   = 3;
static uint16_t g_slotms   = BUS_SLOT_MS;
#define SLOTFRAME_MS ((uint32_t)g_nslots * g_slotms)

/* pins */
#define SERVO_PIN  9
#define CDS_PIN    A0
#define BTN_PIN    4
#define MISS_LED   13

static Servo  servo;
static int8_t tid_control, tid_sensor, tid_button, tid_event, tid_report;

static volatile uint16_t g_sensor_val   = 0;
static volatile uint8_t  g_servo_pos    = 90;
static volatile uint8_t  g_event_pending = 0;
static uint8_t           g_tx_seq = 0;

/* ======= local tasks ====================================================== */

static void task_control(void) {
    static int8_t dir = 1;
    int p = g_servo_pos + dir;
    if (p >= 150) { p = 150; dir = -1; }
    if (p <= 30)  { p = 30;  dir =  1; }
    g_servo_pos = (uint8_t)p;
    servo.write(p);
}

static void task_sensor(void) {
    g_sensor_val = (uint16_t)analogRead(CDS_PIN);
}

static void task_button(void) {
    static uint8_t prev = HIGH;
    uint8_t now = digitalRead(BTN_PIN);
    if (prev == HIGH && now == LOW) rtos_trigger(tid_event);
    prev = now;
}

static void task_event(void) {
    g_event_pending = 1;
}

/* ======= bus / slot engine ================================================ */

static void send_beacon(void) {
    bus_frame_t f;
    f.src     = g_id;
    f.klass   = BUS_KIND_BEACON;
    f.seq     = g_tx_seq++;
    f.payload = (uint16_t)(rtos_now_ms() / SLOTFRAME_MS);
    softbus_send_frame(&f);
}

static void send_my_slot(void) {
    bus_frame_t f;
    f.src = g_id;
    f.seq = g_tx_seq++;
    if (g_event_pending) {
        g_event_pending = 0;
        f.klass   = BUS_KIND_EVENT | BUS_CLASS_EMERGENCY;
        f.payload = 0xE000;
    } else {
        f.klass   = BUS_KIND_DATA | BUS_CLASS_CONTROL;
        f.payload = g_coord ? g_servo_pos : g_sensor_val;
    }
    softbus_send_frame(&f);
}

static void recv_and_log(uint8_t slot) {
    bus_frame_t f;
    int8_t r = softbus_recv_frame(&f, (uint32_t)g_slotms * 1000UL - 1000UL);
    if (r == 1) {
        Serial.print("RX,");     Serial.print(rtos_now_ms());
        Serial.print(",slot=");  Serial.print(slot);
        Serial.print(",src=");   Serial.print(f.src);
        Serial.print(",kind=");  Serial.print(f.klass, HEX);
        Serial.print(",val=");   Serial.println(f.payload);
    }
}

/* runs often; acts once per slot transition (reads the clock directly so it
 * tolerates tick jitter). Slot 0 = beacon, my data slot = TX, else listen. */
static void task_bus(void) {
    static int8_t last_slot = -1;
    uint32_t now  = rtos_now_ms();
    uint8_t  slot = (uint8_t)((now / g_slotms) % g_nslots);
    if (slot == last_slot) return;
    last_slot = slot;

    if (slot == 0) {
        if (g_coord) {
            send_beacon();
        } else {
            bus_frame_t f;
            int8_t r = softbus_recv_frame(&f, (uint32_t)g_slotms * 1000UL);
            if (r == 1 && (f.klass & BUS_KIND_MASK) == BUS_KIND_BEACON)
                rtos_resync((now / SLOTFRAME_MS) * SLOTFRAME_MS);
        }
    } else if (slot == g_data_slot) {
        send_my_slot();
    } else {
        recv_and_log(slot);
    }
}

static void task_report(void) {
    Serial.print("ST,");        Serial.print(rtos_now_ms());
    Serial.print(",node=");      Serial.print(g_id);
    Serial.print(",slot=");      Serial.print(g_data_slot);
    Serial.print(",ctl_runs=");  Serial.print(rtos_task_runs(tid_control));
    Serial.print(",ctl_miss=");  Serial.print(rtos_task_misses(tid_control));
    Serial.print(",sns_miss=");  Serial.println(rtos_task_misses(tid_sensor));
    digitalWrite(MISS_LED, rtos_task_misses(tid_control) ? HIGH : LOW);
}

/* ======= boot-time configuration from the Pi ============================== */

static int cfg_int(const char *s, const char *key, int def) {
    const char *p = strstr(s, key);
    return p ? atoi(p + strlen(key)) : def;
}

/* Read a line from USB. Returns 1 if a CFG line was applied, 0 on timeout. */
static int wait_for_config(uint32_t timeout_ms) {
    char    buf[80];
    uint8_t pos = 0;
    uint32_t t0 = millis();

    Serial.println("RDY,awaiting CFG from Pi...");
    while (millis() - t0 < timeout_ms) {
        while (Serial.available()) {
            char c = (char)Serial.read();
            if (c == '\n' || c == '\r') {
                buf[pos] = '\0';
                if (strncmp(buf, "CFG", 3) == 0) {
                    g_id        = (uint8_t)cfg_int(buf, "id=",     g_id);
                    g_data_slot = (uint8_t)cfg_int(buf, "slot=",   g_data_slot);
                    g_nslots    = (uint8_t)cfg_int(buf, "nslots=", g_nslots);
                    g_slotms    = (uint16_t)cfg_int(buf, "slotms=", g_slotms);
                    g_coord     = (uint8_t)cfg_int(buf, "coord=",  g_coord);
                    return 1;
                }
                pos = 0;            /* not a CFG line — start over */
            } else if (pos < sizeof(buf) - 1) {
                buf[pos++] = c;
            }
        }
    }
    return 0;
}

/* ======= setup / loop ===================================================== */

void setup() {
    Serial.begin(115200);
    pinMode(BTN_PIN, INPUT_PULLUP);
    pinMode(MISS_LED, OUTPUT);
    servo.attach(SERVO_PIN);
    softbus_init();

    /* control plane: the Pi pushes the slot schedule. Fall back to compiled
     * defaults if no CFG arrives (development without the Pi). */
    if (!wait_for_config(CONFIG_TIMEOUT_MS)) {
        g_id        = DEFAULT_ID;
        g_coord     = (g_id == BUS_NODE_COORD);
        g_data_slot = (g_id == BUS_NODE_COORD) ? 1 : (uint8_t)(g_id + 1);
    }
    Serial.print("CFG,id=");     Serial.print(g_id);
    Serial.print(",coord=");      Serial.print(g_coord);
    Serial.print(",slot=");       Serial.print(g_data_slot);
    Serial.print(",nslots=");     Serial.print(g_nslots);
    Serial.print(",slotms=");     Serial.println(g_slotms);

    rtos_init();
    tid_control = rtos_add_task(task_control, 20,  20);
    tid_sensor  = rtos_add_task(task_sensor, 100, 100);
    tid_button  = rtos_add_task(task_button,   5,   5);
    tid_event   = rtos_add_task(task_event,    0,  25);
    tid_report  = rtos_add_task(task_report, 500, 500);
    rtos_add_task(task_bus, 2, g_slotms);   /* deadline tracks configured slot */

    rtos_run();
}

void loop() { /* unused — rtos_run() owns the CPU */ }
