#include <stdio.h>
#include <string.h>
#include <signal.h>
#include "daemon/serial.h"
#include "daemon/scheduler.h"
#include "daemon/client_handler.h"
#include "daemon/device_registry.h"

/* Default = the Pi's GPIO UART (gateway mode: coordinator on D0/D1 via a
 * 3.3/5V level shifter). Pass an explicit port for USB-serial instead, e.g.
 * /dev/ttyACM0 (genuine Uno) or /dev/ttyUSB0 (CH340 clone). */
#define DEFAULT_SERIAL_PORT "/dev/serial0"
#define DEFAULT_BAUDRATE    115200
#define DEFAULT_QUEUE_CAP   64
#define DEV_REG_CAP         16

/* Device IDs (DEV_LED/DEV_CDS/DEV_SERVO) come from iosched/protocol.h; the
 * registry seeds the EMA with the initial estimates below and sched_dispatch
 * refines them from the measured UART round-trip on every transaction.
 * Policy factories are declared in daemon/scheduler.h. */

static volatile sig_atomic_t g_running = 1;

static void handle_signal(int sig) {
    (void)sig;
    g_running = 0;
}

/* Resolve a policy name (case-sensitive) to its vtable. Unknown names fall
 * back to FIFO with a warning. SJF/SRTF receive the shared registry as ctx. */
static sched_policy_t select_policy(const char *name, dev_registry_t *reg) {
    if (name == NULL || strcmp(name, "fifo") == 0)
        return fifo_policy_create();
    if (strcmp(name, "priority") == 0)
        return priority_policy_create();
    if (strcmp(name, "edf") == 0)
        return edf_policy_create();
    if (strcmp(name, "rr") == 0 || strcmp(name, "round_robin") == 0)
        return rr_policy_create();
    if (strcmp(name, "sjf") == 0)
        return sjf_policy_create(reg);
    if (strcmp(name, "srtf") == 0)
        return srtf_policy_create(reg);

    fprintf(stderr, "ioschedd: unknown policy '%s', falling back to fifo\n", name);
    return fifo_policy_create();
}

int main(int argc, char *argv[]) {
    const char *port    = argc > 1 ? argv[1] : DEFAULT_SERIAL_PORT;
    const char *pol_arg = argc > 2 ? argv[2] : NULL;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT,  handle_signal);
    signal(SIGTERM, handle_signal);

    serial_ctx_t serial;
    if (serial_open(&serial, port, DEFAULT_BAUDRATE) < 0) {
        fprintf(stderr, "ioschedd: failed to open serial port: %s\n", port);
        return 1;
    }

    /* Device registry: seeds SJF/SRTF estimates and absorbs EMA updates. */
    dev_registry_t reg;
    if (dev_reg_init(&reg, DEV_REG_CAP) < 0) {
        fprintf(stderr, "ioschedd: failed to initialize device registry\n");
        serial_close(&serial);
        return 1;
    }
    /* Local (coordinator) devices: USB round-trip only. */
    dev_reg_add(&reg, DEV_LED,      "led",      1000);
    dev_reg_add(&reg, DEV_SERVO,    "servo",    2000);
    dev_reg_add(&reg, DEV_LED_SLOW, "led_slow", 1000);
    dev_reg_add(&reg, DEV_BUZZER,   "buzzer",   1000);
    /* Remote (node) devices: pay the extra single-wire bus round-trip, so
     * their service-time estimates start higher. Stepper blocks on the node
     * while it moves, so it is the slowest. */
    dev_reg_add(&reg, DEV_CDS,      "cds",      1500);
    dev_reg_add(&reg, DEV_TEMP,     "temp",     1500);
    dev_reg_add(&reg, DEV_RELAY,    "relay",    1500);
    dev_reg_add(&reg, DEV_STEPPER,  "stepper",  40000);

    sched_policy_t policy = select_policy(pol_arg, &reg);

    scheduler_t sched;
    if (sched_init(&sched, policy, &serial, DEFAULT_QUEUE_CAP) < 0) {
        fprintf(stderr, "ioschedd: failed to initialize scheduler\n");
        dev_reg_destroy(&reg);
        serial_close(&serial);
        return 1;
    }
    sched_set_registry(&sched, &reg);

    client_handler_t ch;
    if (ch_init(&ch, &sched) < 0) {
        fprintf(stderr, "ioschedd: failed to initialize client handler\n");
        sched_destroy(&sched);
        dev_reg_destroy(&reg);
        serial_close(&serial);
        return 1;
    }

    sched_set_response_sink(&sched, ch_response_sink, &ch);

    fprintf(stderr, "ioschedd: started on %s, policy=%s\n", port, policy.name);

    while (g_running) {
        if (ch_poll(&ch) < 0)
            break;
        sched_dispatch(&sched);
    }

    /* On shutdown print the scheduling metrics — this is the measurement that
     * lets us compare policies under identical load. avg_turnaround is the mean
     * time a request spent from arrival to completion (queueing + service). */
    double avg_ms = sched.total_reqs
                  ? (double)sched.total_wait_us / sched.total_reqs / 1000.0 : 0.0;
    fprintf(stderr,
            "\nioschedd: policy=%s  reqs=%u  avg_turnaround=%.3f ms  total=%llu us\n",
            policy.name, sched.total_reqs, avg_ms,
            (unsigned long long)sched.total_wait_us);

    ch_destroy(&ch);
    sched_destroy(&sched);
    dev_reg_destroy(&reg);
    serial_close(&serial);

    return 0;
}
