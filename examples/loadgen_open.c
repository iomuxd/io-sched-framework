/*
 * loadgen_open — OPEN-LOOP load generator for real-time policy experiments.
 *
 * Unlike loadgen (closed-loop: submit + wait, one request outstanding), this
 * fires requests at a FIXED arrival rate, independent of how fast the daemon
 * serves them. If the offered rate exceeds capacity the daemon's queue grows
 * and requests genuinely miss their deadlines — the overload regime the
 * closed-loop generator structurally cannot reach (there, a slow system just
 * throttles the client). This is what makes deadline-miss% a meaningful metric.
 *
 *   loadgen_open <label> <pri> <deadline_ms> <rate_hz> <dur_s> [dev_hex] [val] [phase_ms] [toggle]
 *
 * toggle=1 alternates the written value val,0,val,0,... each request (WRITE
 * devices only) so an actuator visibly BLINKS/BEEPS at rate/2 Hz instead of
 * latching solid on. Pick a slow rate (~2-4 Hz) for a watchable demo.
 *
 * phase_ms delays this client's start by that many ms — used to spread several
 * same-rate clients evenly across one period so they don't phase-lock into
 * synchronised bursts (which would queue up and look like overload at low
 * utilisation). Independent open-loop sources are not lockstep; this models that.
 *
 * Submission and completion are decoupled in one poll() loop: each iteration
 * submits any rate-due request and drains any response that has arrived,
 * matching it to its submit time by req_id (io_recv reports whichever response
 * came back, since the scheduler reorders them). After dur_s it stops
 * submitting and drains the backlog for a bounded grace; anything still
 * outstanding is counted lost (= missed, infinite latency).
 *
 * A miss is a request that either completed later than `deadline` OR never
 * came back in time (lost) — counted over everything SENT, not just completed,
 * so overload is not hidden. avg/p99 are over completed requests only.
 *
 * Examples:
 *   loadgen_open urgent 9 100 5  10 0x02         # 5 Hz urgent, tight 100ms dl
 *   loadgen_open bg     0 0   40 10 0x02         # 40 Hz background flood
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <poll.h>
#include "iosched.h"

#define CMD_READ   0x01
#define CMD_WRITE  0x02
#define DEV_CDS    0x02
#define DEV_TEMP   0x06

#define DRAIN_HARD_MS   4000.0   /* stop draining the backlog after this */
#define DRAIN_QUIET_MS  1500.0   /* ...or once no response has arrived for this */

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

static int dev_is_sensor(uint8_t dev) {
    return dev == DEV_CDS || dev == DEV_TEMP;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x < y) ? -1 : (x > y) ? 1 : 0;
}

int main(int argc, char *argv[]) {
    const char *label    = argc > 1 ? argv[1] : "open";
    int         pri      = argc > 2 ? atoi(argv[2]) : 0;
    uint32_t    deadline = argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 10) : 0;
    double      rate     = argc > 4 ? atof(argv[4]) : 10.0;   /* Hz   */
    double      dur      = argc > 5 ? atof(argv[5]) : 8.0;    /* secs */
    uint8_t     dev      = argc > 6 ? (uint8_t)strtoul(argv[6], NULL, 16) : DEV_CDS;
    uint16_t    val      = argc > 7 ? (uint16_t)strtoul(argv[7], NULL, 0) : 16;
    double      phase_ms = argc > 8 ? atof(argv[8]) : 0.0;
    int         toggle   = argc > 9 ? atoi(argv[9]) : 0;

    /* How long to keep draining the backlog after the submission window. The
     * env override lets the live demo (run_exp4) stop promptly instead of
     * holding actuators frozen-on through a long drain; measurement runs
     * (Exp5/6) keep the default. */
    double drain_hard = DRAIN_HARD_MS;
    const char *de = getenv("LOADGEN_DRAIN_MS");
    if (de != NULL) drain_hard = atof(de);
    const char *lv = getenv("LOADGEN_LIVE");     /* LOADGEN_LIVE=1: deadline clients only; =all: every client */
    int live     = (lv != NULL);
    int live_all = (lv != NULL && strcmp(lv, "all") == 0);

    uint8_t cmd = dev_is_sensor(dev) ? CMD_READ : CMD_WRITE;
    if (rate <= 0) rate = 1;
    double period = 1000.0 / rate;                 /* ms between submissions */
    long   nmax   = (long)(rate * dur) + 8;        /* submission cap         */

    double *t0   = calloc((size_t)nmax + 2, sizeof(double));  /* submit time by req_id */
    char   *done = calloc((size_t)nmax + 2, 1);              /* completed flag by req_id */
    double *lat  = calloc((size_t)nmax + 2, sizeof(double));  /* completed latency samples */
    if (t0 == NULL || done == NULL || lat == NULL) {
        fprintf(stderr, "%s: out of memory\n", label);
        return 1;
    }

    iosched_handle_t *h = io_connect(label);
    if (h == NULL) {
        fprintf(stderr, "%s: io_connect failed\n", label);
        return 1;
    }
    int fd = io_fd(h);

    if (phase_ms > 0) {                            /* stagger start to desync */
        struct timespec ts = { (time_t)(phase_ms / 1000.0),
                               (long)((phase_ms - 1000.0 * (long)(phase_ms / 1000.0)) * 1e6) };
        nanosleep(&ts, NULL);
    }

    double start = now_ms();
    double end   = start + dur * 1000.0;
    double next_submit = start;
    double last_progress = start;
    long sent = 0, completed = 0, outstanding = 0, qmax = 0;
    int  nlat = 0;

    for (;;) {
        double now = now_ms();
        int submitting = (now < end) && (sent < nmax);

        if (!submitting) {                         /* drain phase: bounded wait */
            if (outstanding == 0) break;
            if (now - last_progress > DRAIN_QUIET_MS) break;
            if (now - end > drain_hard) break;
        }

        int timeout_ms;
        if (submitting) {
            double d = next_submit - now;
            timeout_ms = d > 0 ? (int)d : 0;
        } else {
            timeout_ms = 100;
        }

        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, timeout_ms);
        now = now_ms();

        if (pr > 0 && (pfd.revents & POLLIN)) {     /* one response per iteration; */
            uint32_t rid;                            /* poll re-fires to drain more */
            uint8_t  st;
            uint16_t plen = 2;
            uint8_t  pl[2];
            if (io_recv(h, &rid, &st, pl, &plen) != 0) break;   /* transport error */
            if (rid >= 1 && rid <= (uint32_t)nmax && !done[rid]) {
                done[rid] = 1;
                double dt = now - t0[rid];
                lat[nlat++] = dt;
                completed++;
                outstanding--;
                last_progress = now;
                /* Stream only deadline-bearing clients (the ones worth watching) unless
                 * LOADGEN_LIVE=all; a no-deadline background flood would bury the result. */
                if (live && (live_all || deadline > 0))
                    fprintf(stderr, "  %-10s rid=%-4u pri=%d dev=0x%02x  lat=%7.2f ms%s\n",
                            label, rid, pri, dev, dt,
                            (deadline > 0 && dt > (double)deadline) ? "   << MISS" : "");
            }
        }

        if (submitting && now >= next_submit) {
            uint32_t rid;
            uint16_t cur = (toggle && (sent & 1)) ? 0 : val;   /* val,0,val,0,... */
            const void *payload  = (cmd == CMD_WRITE) ? (const void *)&cur : NULL;
            uint16_t    payl_len = (cmd == CMD_WRITE) ? sizeof(cur) : 0;
            if (io_submit(h, cmd, dev, (uint8_t)pri, deadline,
                          payload, payl_len, &rid) == 0) {
                if (rid <= (uint32_t)nmax) t0[rid] = now;
                sent++;
                outstanding++;
                if (outstanding > qmax) qmax = outstanding;
            }
            next_submit += period;
            if (next_submit < now) next_submit = now;   /* don't burst to catch up */
        }
    }

    io_disconnect(h);

    double sum = 0.0, p99 = 0.0;
    int late = 0;
    for (int i = 0; i < nlat; i++) {
        sum += lat[i];
        if (deadline > 0 && lat[i] > (double)deadline) late++;
    }
    if (nlat > 0) {
        qsort(lat, (size_t)nlat, sizeof(double), cmp_double);
        p99 = lat[(int)(0.99 * (nlat - 1))];
    }
    long lost = sent - completed;
    long miss = (deadline > 0) ? (late + lost) : 0;   /* late OR never-returned */
    double elapsed = (now_ms() - start) / 1000.0;
    double thru = elapsed > 0 ? completed / elapsed : 0.0;

    printf("%-10s pri=%-2d dl=%-4ums dev=0x%02x rate=%5.1fHz  sent=%-4ld done=%-4ld lost=%-3ld  "
           "avg=%7.2f p99=%8.2f ms  miss=%ld/%ld (%.0f%%)  qmax=%ld thru=%.1f/s\n",
           label, pri, deadline, dev, rate, sent, completed, lost,
           nlat ? sum / nlat : 0.0, p99,
           miss, sent, sent ? 100.0 * (double)miss / (double)sent : 0.0,
           qmax, thru);

    free(t0);
    free(done);
    free(lat);
    return 0;
}
