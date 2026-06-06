/*
 * node.ino — one node of the deterministic single-wire field bus.
 *
 * Every Arduino runs this same sketch. At boot the node waits for a CFG line
 * from the Raspberry Pi (the control plane) over USB; the Pi computes the TDMA
 * slot schedule and pushes each node its identity + slot assignment. Without
 * the Pi the node falls back to compiled defaults after a timeout (dev only).
 *
 *   CFG id=<n> slot=<dataSlot> nslots=<n> slotms=<n> coord=<0|1>
 *
 * The node is a small real-time system (rtos.h): a Timer2-ticked EDF kernel
 * MULTIPLEXES many local devices, each a task with its own period/deadline —
 * servo, stepper, two LEDs, relay, buzzer (actuators) and CdS + temperature
 * (sensors) — together with the TDMA bus communication on the open-drain wire.
 * This is the framework's premise made concrete: one MCU scheduling many I/O
 * devices, plus a shared bus scheduled across nodes.
 *
 * One firmware drives the full device superset; attach any subset to either
 * board — unpopulated pins just toggle harmlessly.
 *
 *   Timer map: Timer2 = kernel tick, Timer1 = Servo, Timer0 = micros() (softbus
 *   bit timing). Everything else is plain GPIO/analogRead, so no timer conflict.
 *   The buzzer is an ACTIVE buzzer (on/off) — tone()/passive buzzers would grab
 *   Timer2.
 */

#include <Arduino.h>
#include <Servo.h>
#include <string.h>
#include <stdlib.h>

#include "node_bus.h"
#include "softbus.h"
#include "rtos.h"

#define DEFAULT_ID        BUS_NODE_COORD
#define CONFIG_TIMEOUT_MS 8000

/* runtime slot configuration — set by CFG from the Pi, or defaults */
static uint8_t  g_id        = DEFAULT_ID;
static uint8_t  g_coord     = 1;
static uint8_t  g_data_slot = 1;
static uint8_t  g_nslots    = 3;
static uint16_t g_slotms    = BUS_SLOT_MS;
#define SLOTFRAME_MS ((uint32_t)g_nslots * g_slotms)

/* ---- device pin map (superset; D0/D1=USB, D2=bus reserved) ---------------- */
#define BTN_PIN     3                 /* tact switch -> sporadic event        */
#define STEP_IN1    4                 /* ULN2003 -> 28BYJ-48 stepper          */
#define STEP_IN2    5
#define STEP_IN3    6
#define STEP_IN4    7
#define LED_FAST    8                 /* blinks fast                          */
#define SERVO_PIN   9                 /* Timer1                               */
#define RELAY_PIN   10                /* relay module (audible click)         */
#define BUZZER_PIN  11                /* ACTIVE buzzer (on/off)               */
#define LED_SLOW    12                /* blinks slow                          */
#define MISS_LED    13                /* on-board: lights on a deadline miss  */
#define CDS_PIN     A0                /* light sensor                         */
#define TEMP_PIN    A1                /* LM35 / thermistor                    */

static Servo servo;

/* task ids */
static int8_t tid_servo, tid_step, tid_ledf, tid_leds, tid_relay,
              tid_cds, tid_temp, tid_button, tid_event, tid_report;

/* shared device state (single-threaded cooperative kernel => no locks) */
static volatile uint8_t  g_servo_pos = 90;
static volatile uint16_t g_step      = 0;
static volatile uint16_t g_cds       = 0;
static volatile uint16_t g_temp      = 0;
static volatile uint8_t  g_event_pending = 0;
static uint32_t          g_buzz_off_ms   = 0;
static uint8_t           g_tx_seq = 0;

/* ======= actuator tasks =================================================== */

/* servo control loop — tight deadline, EDF runs it first among ready tasks */
static void task_servo(void) {
    static int8_t dir = 1;
    int p = g_servo_pos + dir;
    if (p >= 150) { p = 150; dir = -1; }
    if (p <= 30)  { p = 30;  dir =  1; }
    g_servo_pos = (uint8_t)p;
    servo.write(p);
}

/* stepper: advance one full-step per invocation (ULN2003 4-phase) */
static void task_step(void) {
    static const uint8_t SEQ[4] = { 0b1100, 0b0110, 0b0011, 0b1001 };
    uint8_t ph = SEQ[g_step & 3];
    digitalWrite(STEP_IN1, (ph >> 3) & 1);
    digitalWrite(STEP_IN2, (ph >> 2) & 1);
    digitalWrite(STEP_IN3, (ph >> 1) & 1);
    digitalWrite(STEP_IN4, (ph >> 0) & 1);
    g_step++;
}

static void task_led_fast(void) { static uint8_t s; s ^= 1; digitalWrite(LED_FAST, s); }
static void task_led_slow(void) { static uint8_t s; s ^= 1; digitalWrite(LED_SLOW, s); }
static void task_relay(void)    { static uint8_t s; s ^= 1; digitalWrite(RELAY_PIN, s); }

/* ======= sensor tasks ===================================================== */

static void task_cds(void)  { g_cds  = (uint16_t)analogRead(CDS_PIN); }
static void task_temp(void) { g_temp = (uint16_t)analogRead(TEMP_PIN); }

/* ======= sporadic event (button -> emergency + buzzer beep) =============== */

static void task_button(void) {
    static uint8_t prev = HIGH;
    uint8_t now = digitalRead(BTN_PIN);
    if (prev == HIGH && now == LOW) rtos_trigger(tid_event);
    prev = now;
    /* turn the beep off once its window elapses (no blocking) */
    if (g_buzz_off_ms && rtos_now_ms() >= g_buzz_off_ms) {
        digitalWrite(BUZZER_PIN, LOW);
        g_buzz_off_ms = 0;
    }
}

static void task_event(void) {
    g_event_pending = 1;
    digitalWrite(BUZZER_PIN, HIGH);          /* short audible beep */
    g_buzz_off_ms = rtos_now_ms() + 120;
}

/* ======= bus / slot engine ================================================ */

static void send_beacon(void) {
    bus_frame_t f;
    f.src = g_id; f.klass = BUS_KIND_BEACON; f.seq = g_tx_seq++;
    f.payload = (uint16_t)(rtos_now_ms() / SLOTFRAME_MS);
    softbus_send_frame(&f);
}

/* report a rotating device value on the bus, tagged with a small device id in
 * the payload high nibble (value in the low 12 bits). Shows multi-device
 * telemetry traversing the shared bus, not just one stream. */
static void send_my_slot(void) {
    static uint8_t rot = 0;
    uint16_t val; uint8_t devid;
    switch (rot++ & 3) {
        case 0: devid = 0; val = g_servo_pos; break;   /* actuator: servo  */
        case 1: devid = 1; val = g_step;      break;   /* actuator: stepper*/
        case 2: devid = 2; val = g_cds;       break;   /* sensor: light    */
        default:devid = 3; val = g_temp;      break;   /* sensor: temp     */
    }
    bus_frame_t f;
    f.src = g_id; f.seq = g_tx_seq++;
    if (g_event_pending) {
        g_event_pending = 0;
        f.klass = BUS_KIND_EVENT | BUS_CLASS_EMERGENCY;
        f.payload = 0xE000;
    } else {
        f.klass = BUS_KIND_DATA | BUS_CLASS_CONTROL;
        f.payload = (uint16_t)(((uint16_t)devid << 12) | (val & 0x0FFF));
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
        Serial.print(",dev=");   Serial.print((f.payload >> 12) & 0x0F);
        Serial.print(",val=");   Serial.println(f.payload & 0x0FFF);
    }
}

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

/* telemetry: all multiplexed device states + kernel miss counts */
static void task_report(void) {
    Serial.print("ST,");        Serial.print(rtos_now_ms());
    Serial.print(",node=");      Serial.print(g_id);
    Serial.print(",servo=");     Serial.print(g_servo_pos);
    Serial.print(",step=");      Serial.print(g_step);
    Serial.print(",cds=");       Serial.print(g_cds);
    Serial.print(",temp=");      Serial.print(g_temp);
    Serial.print(",servo_runs=");Serial.print(rtos_task_runs(tid_servo));
    Serial.print(",servo_miss=");Serial.println(rtos_task_misses(tid_servo));
    digitalWrite(MISS_LED, rtos_task_misses(tid_servo) ? HIGH : LOW);
}

/* ======= boot-time configuration from the Pi ============================== */

static int cfg_int(const char *s, const char *key, int def) {
    const char *p = strstr(s, key);
    return p ? atoi(p + strlen(key)) : def;
}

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
                    g_id        = (uint8_t)cfg_int(buf, "id=",      g_id);
                    g_data_slot = (uint8_t)cfg_int(buf, "slot=",    g_data_slot);
                    g_nslots    = (uint8_t)cfg_int(buf, "nslots=",  g_nslots);
                    g_slotms    = (uint16_t)cfg_int(buf, "slotms=", g_slotms);
                    g_coord     = (uint8_t)cfg_int(buf, "coord=",   g_coord);
                    return 1;
                }
                pos = 0;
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
    pinMode(STEP_IN1, OUTPUT); pinMode(STEP_IN2, OUTPUT);
    pinMode(STEP_IN3, OUTPUT); pinMode(STEP_IN4, OUTPUT);
    pinMode(LED_FAST, OUTPUT); pinMode(LED_SLOW, OUTPUT);
    pinMode(RELAY_PIN, OUTPUT); pinMode(BUZZER_PIN, OUTPUT);
    pinMode(MISS_LED, OUTPUT);
    servo.attach(SERVO_PIN);
    softbus_init();

    if (!wait_for_config(CONFIG_TIMEOUT_MS)) {
        g_id        = DEFAULT_ID;
        g_coord     = (g_id == BUS_NODE_COORD);
        g_data_slot = (g_id == BUS_NODE_COORD) ? 1 : (uint8_t)(g_id + 1);
    }
    Serial.print("CFG,id=");  Serial.print(g_id);
    Serial.print(",coord=");   Serial.print(g_coord);
    Serial.print(",slot=");    Serial.print(g_data_slot);
    Serial.print(",nslots=");  Serial.print(g_nslots);
    Serial.print(",slotms=");  Serial.println(g_slotms);

    rtos_init();
    /* device tasks: (fn, period_ms, deadline_ms) — each its own rate          */
    tid_servo  = rtos_add_task(task_servo,    20,  20);   /* fast actuator     */
    tid_step   = rtos_add_task(task_step,     10,  10);   /* stepper           */
    tid_ledf   = rtos_add_task(task_led_fast, 80,  80);   /* fast blink        */
    tid_leds   = rtos_add_task(task_led_slow,300, 300);   /* slow blink        */
    tid_relay  = rtos_add_task(task_relay,  1500,1500);   /* relay click       */
    tid_cds    = rtos_add_task(task_cds,     100, 100);   /* light sensor      */
    tid_temp   = rtos_add_task(task_temp,    250, 250);   /* temp sensor       */
    tid_button = rtos_add_task(task_button,    5,   5);   /* event + buzzer-off*/
    tid_event  = rtos_add_task(task_event,     0,  25);   /* sporadic emergency*/
    tid_report = rtos_add_task(task_report,  500, 500);   /* telemetry         */
    rtos_add_task(task_bus, 2, g_slotms);                 /* TDMA slot engine  */

    rtos_run();
}

void loop() { /* unused — rtos_run() owns the CPU */ }
