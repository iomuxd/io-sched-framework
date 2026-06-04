/*
 * loadgen — synthetic client load generator for policy experiments.
 *
 * Fires `iters` SYNCHRONOUS requests (submit + wait, one outstanding at a time)
 * at a fixed priority and deadline, and reports per-request turnaround.
 *
 * Run several instances concurrently with different priorities/deadlines to
 * create scheduling contention on the single Arduino. The daemon's policy then
 * decides whose requests go first — compare a high-priority client's latency
 * across policies (fifo vs priority vs edf ...).
 *
 *   loadgen <label> <pri> <deadline_ms> <iters>
 *
 * Example: one urgent client against four bulk clients
 *   loadgen urgent 9 20 60 &
 *   loadgen bulk1  0  0  60 &  loadgen bulk2 0 0 60 &  ...
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include "iosched.h"

#define CMD_READ 0x01
#define DEV_CDS  0x02

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

int main(int argc, char *argv[]) {
    const char *label    = argc > 1 ? argv[1] : "load";
    int         pri      = argc > 2 ? atoi(argv[2]) : 0;
    uint32_t    deadline = argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 10) : 0;
    int         iters    = argc > 4 ? atoi(argv[4]) : 50;

    iosched_handle_t *h = io_connect(label);
    if (h == NULL) {
        fprintf(stderr, "%s: io_connect failed\n", label);
        return 1;
    }

    double sum = 0.0, mx = 0.0, mn = 1e9;
    int ok = 0;
    for (int i = 0; i < iters; i++) {
        uint32_t rid;
        double t0 = now_ms();
        if (io_submit(h, CMD_READ, DEV_CDS, (uint8_t)pri, deadline,
                      NULL, 0, &rid) != 0)
            continue;
        uint8_t  st;
        uint16_t val = 0;
        uint16_t len = sizeof(val);
        if (io_wait(h, rid, &st, &val, &len) != 0)
            continue;
        double dt = now_ms() - t0;
        sum += dt;
        if (dt > mx) mx = dt;
        if (dt < mn) mn = dt;
        ok++;
    }
    io_disconnect(h);

    printf("%-8s pri=%-2d dl=%-4ums  n=%-3d  avg=%7.2f ms  min=%6.2f  max=%7.2f\n",
           label, pri, deadline, ok,
           ok ? sum / ok : 0.0, ok ? mn : 0.0, mx);
    return 0;
}
