/*
 * loadgen — synthetic client load generator for policy experiments.
 *
 * Fires `iters` SYNCHRONOUS requests (submit + wait, one outstanding at a time)
 * at a fixed priority and deadline, and reports per-request turnaround plus the
 * deadline-miss rate.
 *
 * Run several instances concurrently with different priorities/deadlines/devices
 * to create scheduling contention. The daemon's policy then decides whose
 * requests go first — compare a client's latency/miss-rate across policies.
 *
 *   loadgen <label> <pri> <deadline_ms> <iters> [dev_hex] [val]
 *
 * dev defaults to DEV_CDS (a sensor READ, ~uniform short service time). Sensors
 * (CDS/TEMP) issue CMD_READ; any other dev issues CMD_WRITE with `val` — e.g.
 * dev=0x04 (stepper) gives a LONGER service time, so SJF/SRTF have jobs of
 * different lengths to reorder (Exp2). `val` defaults to 16 (a small stepper
 * move / nonzero actuator write).
 *
 * Deadline-miss = a request whose client-observed turnaround exceeded `deadline`
 * (only counted when deadline > 0). This is the metric for the EDF-vs-priority
 * deadline-inversion experiment (Exp3).
 *
 * Examples:
 *   loadgen urgent 9 150 60                # Exp1: urgent vs bulk (CDS)
 *   loadgen long   0 0   60 0x04 16        # Exp2: long (stepper) job stream
 *   loadgen tight  1 80  60 0x02           # Exp3: low-pri, tight-deadline
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "iosched.h"

#define CMD_READ   0x01
#define CMD_WRITE  0x02
#define DEV_CDS    0x02
#define DEV_TEMP   0x06

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

/* Sensors are read; everything else is written. Keeps the call site simple. */
static int dev_is_sensor(uint8_t dev) {
    return dev == DEV_CDS || dev == DEV_TEMP;
}

int main(int argc, char *argv[]) {
    const char *label    = argc > 1 ? argv[1] : "load";
    int         pri      = argc > 2 ? atoi(argv[2]) : 0;
    uint32_t    deadline = argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 10) : 0;
    int         iters    = argc > 4 ? atoi(argv[4]) : 50;
    uint8_t     dev      = argc > 5 ? (uint8_t)strtoul(argv[5], NULL, 16) : DEV_CDS;
    uint16_t    val      = argc > 6 ? (uint16_t)strtoul(argv[6], NULL, 0) : 16;

    uint8_t cmd = dev_is_sensor(dev) ? CMD_READ : CMD_WRITE;
    const char *lv = getenv("LOADGEN_LIVE");     /* LOADGEN_LIVE=1: deadline clients only; =all: every client */
    int live     = (lv != NULL);
    int live_all = (lv != NULL && strcmp(lv, "all") == 0);

    iosched_handle_t *h = io_connect(label);
    if (h == NULL) {
        fprintf(stderr, "%s: io_connect failed\n", label);
        return 1;
    }

    double sum = 0.0, mx = 0.0, mn = 1e9;
    int ok = 0, miss = 0;
    for (int i = 0; i < iters; i++) {
        uint32_t rid;
        const void *payload  = (cmd == CMD_WRITE) ? (const void *)&val : NULL;
        uint16_t    payl_len = (cmd == CMD_WRITE) ? sizeof(val) : 0;

        double t0 = now_ms();
        if (io_submit(h, cmd, dev, (uint8_t)pri, deadline,
                      payload, payl_len, &rid) != 0)
            continue;
        uint8_t  st;
        uint16_t rval = 0;
        uint16_t len = sizeof(rval);
        if (io_wait(h, rid, &st, &rval, &len) != 0)
            continue;
        double dt = now_ms() - t0;
        sum += dt;
        if (dt > mx) mx = dt;
        if (dt < mn) mn = dt;
        int late = (deadline > 0 && dt > (double)deadline);
        if (late) miss++;
        ok++;
        /* stream only deadline-bearing clients (unless =all) so bulk floods don't bury the result */
        if (live && (live_all || deadline > 0))
            fprintf(stderr, "  %-10s #%-3d pri=%d dev=0x%02x  lat=%6.2f ms%s\n",
                    label, i + 1, pri, dev, dt, late ? "   << MISS" : "");
    }
    io_disconnect(h);

    /* miss=... is always printed (=0 when no deadline) so the bench scripts can
     * grep a uniform format. */
    printf("%-10s pri=%-2d dl=%-4ums dev=0x%02x  n=%-3d  avg=%7.2f ms  "
           "min=%6.2f  max=%7.2f  miss=%d/%d (%.0f%%)\n",
           label, pri, deadline, dev, ok,
           ok ? sum / ok : 0.0, ok ? mn : 0.0, mx,
           miss, ok, ok ? 100.0 * miss / ok : 0.0);
    return 0;
}
