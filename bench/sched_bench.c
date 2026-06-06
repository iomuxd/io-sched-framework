/* sched_bench — offline scheduling-policy benchmark.
 *
 * Drives the real policy implementations under daemon/src/policy and the
 * request_queue over
 * a synthetic workload on a virtual clock, so policy behaviour can be compared
 * without a daemon, serial port, or Arduino. A single-server, non-preemptive
 * model mirrors the daemon: one request is "executed" at a time, taking the
 * device's service time; the deadline check matches sched_dispatch (a request
 * whose elapsed wait already exceeds its deadline at selection time is dropped
 * as a miss rather than executed).
 *
 * Output: a human-readable table on stderr and CSV on stdout
 * (policy,served,missed,avg_wait_ms,avg_turn_ms,miss_pct,makespan_ms),
 * consumed by bench/plot.py.
 *
 * The workload is generated from a fixed RNG seed, so runs are reproducible
 * and every policy sees the identical request stream. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "daemon/request_queue.h"
#include "daemon/scheduler.h"
#include "daemon/device_registry.h"

#define N_REQUESTS   500
#define RNG_SEED     1337u
#define MEAN_GAP_US  800      /* inter-arrival mean — below mean service => load */
#define DEADLINE_FRAC 30      /* % of requests that carry a deadline */

/* Devices (IDs from iosched/protocol.h) and their true service times (μs); the
 * registry is seeded with the same values so SJF/SRTF have accurate estimates.
 * Policy factories are declared in daemon/scheduler.h. */
static const uint8_t  DEV_IDS[]   = { DEV_LED, DEV_CDS, DEV_SERVO };
static const uint32_t DEV_SVC_US[] = { 1000,    1500,    2000     };
#define N_DEVS (int)(sizeof(DEV_IDS) / sizeof(DEV_IDS[0]))

/* One synthetic request, pre-generated so every policy sees the same stream. */
typedef struct {
    uint32_t arrival_us;
    uint8_t  cid;
    uint8_t  dev;
    uint8_t  pri;
    uint32_t deadline_ms;   /* 0 = none */
} gen_req_t;

static uint32_t svc_us_of(uint8_t dev) {
    for (int i = 0; i < N_DEVS; i++)
        if (DEV_IDS[i] == dev) return DEV_SVC_US[i];
    return 1000;
}

static void gen_workload(gen_req_t *reqs, int n) {
    srand(RNG_SEED);
    uint32_t t = 0;
    for (int i = 0; i < n; i++) {
        t += (uint32_t)(rand() % (2 * MEAN_GAP_US));   /* uniform gap, mean = MEAN_GAP_US */
        reqs[i].arrival_us  = t;
        reqs[i].cid         = (uint8_t)(1 + rand() % 4);   /* 4 simulated clients */
        reqs[i].dev         = DEV_IDS[rand() % N_DEVS];
        reqs[i].pri         = (uint8_t)(rand() % 256);
        reqs[i].deadline_ms = (rand() % 100 < DEADLINE_FRAC)
                            ? (uint32_t)(5 + rand() % 16)  /* 5–20 ms */
                            : 0;
    }
}

static io_request_t *make_node_req(const gen_req_t *g, uint32_t req_id) {
    io_request_t *r = calloc(1, sizeof(io_request_t) + 2);
    if (r == NULL) { perror("calloc"); exit(1); }
    r->req_id      = req_id;
    r->cid         = g->cid;
    r->cmd         = 0x02;
    r->dev         = g->dev;
    r->pri         = g->pri;
    r->deadline_ms = g->deadline_ms;
    r->payl_len    = 0;
    return r;
}

/* Stamp a request's arrival timestamp from virtual-clock microseconds.
 * Applied *after* rq_push, which overwrites arrive_ts with the real monotonic
 * clock — we need the virtual epoch so EDF and the wait computation agree. */
static void set_virtual_arrival(io_request_t *r, uint32_t arrival_us) {
    r->arrive_ts.tv_sec  = arrival_us / 1000000u;
    r->arrive_ts.tv_nsec = (long)(arrival_us % 1000000u) * 1000L;
}

static uint32_t arrival_us_of(const io_request_t *r) {
    return (uint32_t)(r->arrive_ts.tv_sec * 1000000u
                    + r->arrive_ts.tv_nsec / 1000L);
}

typedef struct {
    uint32_t served;
    uint32_t missed;
    double   sum_wait_us;
    double   sum_turn_us;
    uint32_t makespan_us;
} result_t;

/* Simulate one policy over the workload on a virtual clock. */
static result_t simulate(sched_policy_t policy, const gen_req_t *reqs, int n) {
    request_queue_t q;
    rq_init(&q, n + 1);

    result_t res;
    memset(&res, 0, sizeof(res));

    int      next = 0;          /* index of next not-yet-arrived request */
    uint32_t now  = 0;
    uint32_t rid  = 1;

    while (next < n || q.len > 0) {
        /* Admit every request that has arrived by `now`. */
        while (next < n && reqs[next].arrival_us <= now) {
            rq_push(&q, make_node_req(&reqs[next], rid++));
            set_virtual_arrival(q.tail->req, reqs[next].arrival_us);
            next++;
        }
        if (q.len == 0) {                 /* idle: jump to the next arrival */
            now = reqs[next].arrival_us;
            continue;
        }

        rq_node_t *node = policy.select(&q, policy.ctx);
        io_request_t *r = node->req;
        uint32_t wait_us = now - arrival_us_of(r);

        if (r->deadline_ms != 0 && wait_us > r->deadline_ms * 1000u) {
            res.missed++;                 /* dropped before dispatch (ERR_DEADLINE) */
        } else {
            uint32_t svc = svc_us_of(r->dev);
            now += svc;
            res.served++;
            res.sum_wait_us += wait_us;
            res.sum_turn_us += (double)wait_us + svc;
        }
        rq_remove(&q, node);
        free(r);
        free(node);
    }

    res.makespan_us = now;
    if (policy.destroy) policy.destroy(policy.ctx);
    rq_destroy(&q);
    return res;
}

int main(void) {
    gen_req_t *reqs = malloc(sizeof(gen_req_t) * N_REQUESTS);
    if (reqs == NULL) { perror("malloc"); return 1; }
    gen_workload(reqs, N_REQUESTS);

    /* Shared registry for SJF/SRTF, seeded with the true service times. */
    dev_registry_t reg;
    dev_reg_init(&reg, 16);
    for (int i = 0; i < N_DEVS; i++)
        dev_reg_add(&reg, DEV_IDS[i], "dev", DEV_SVC_US[i]);

    struct { const char *name; sched_policy_t pol; } policies[] = {
        { "fifo",        fifo_policy_create()     },
        { "priority",    priority_policy_create() },
        { "sjf",         sjf_policy_create(&reg)  },
        { "srtf",        srtf_policy_create(&reg) },
        { "edf",         edf_policy_create()      },
        { "round_robin", rr_policy_create()       },
    };
    int np = (int)(sizeof(policies) / sizeof(policies[0]));

    fprintf(stderr, "workload: %d requests, mean gap %d us, %d%% with deadlines\n\n",
            N_REQUESTS, MEAN_GAP_US, DEADLINE_FRAC);
    fprintf(stderr, "%-12s %7s %7s %10s %10s %8s %10s\n",
            "policy", "served", "missed", "avgWait(ms)", "avgTurn(ms)",
            "miss%", "makespan");

    printf("policy,served,missed,avg_wait_ms,avg_turn_ms,miss_pct,makespan_ms\n");

    for (int i = 0; i < np; i++) {
        result_t r = simulate(policies[i].pol, reqs, N_REQUESTS);
        double avg_wait = r.served ? r.sum_wait_us / r.served / 1000.0 : 0.0;
        double avg_turn = r.served ? r.sum_turn_us / r.served / 1000.0 : 0.0;
        uint32_t total  = r.served + r.missed;
        double miss_pct = total ? 100.0 * r.missed / total : 0.0;
        double makespan = r.makespan_us / 1000.0;

        fprintf(stderr, "%-12s %7u %7u %10.2f %10.2f %7.1f%% %9.1f\n",
                policies[i].name, r.served, r.missed, avg_wait, avg_turn,
                miss_pct, makespan);
        printf("%s,%u,%u,%.3f,%.3f,%.2f,%.1f\n",
               policies[i].name, r.served, r.missed, avg_wait, avg_turn,
               miss_pct, makespan);
    }

    dev_reg_destroy(&reg);
    free(reqs);
    return 0;
}
