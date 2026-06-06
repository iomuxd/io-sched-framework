/*
 * bus_sim — host-side discrete-event simulation of the single-wire field bus.
 *
 * Validates the project's central claim WITHOUT hardware: on a shared medium
 * under load, deadline-/priority-aware scheduling bounds the worst-case latency
 * of critical traffic, while arrival-order (FIFO) and source-fair (round-robin)
 * scheduling do not.
 *
 * It drives the simulation with the PROJECT'S OWN policy code — the same
 * daemon/src/policy/*.c selectors that run the real scheduler, linked here
 * unchanged (see Makefile CORE_OBJS). Each queued bus frame is an io_request_t;
 * the medium serves one frame at a time and is NON-PREEMPTIBLE (a frame in the
 * air cannot be interrupted — the real constraint). When the medium frees, the
 * policy's select() chooses the next frame.
 *
 * Mapping task -> io_request_t fields:
 *   cid          = source/task id      (round-robin fairness key)
 *   pri          = 200 - traffic class (priority: higher = more urgent)
 *   deadline_ms  = relative deadline   (EDF)
 *   arrive_ts    = release time        (overwritten after rq_push, which stamps
 *                                       wall-clock — we restore virtual time)
 * SJF/SRTF select by per-device service estimate; every bus frame is a fixed
 * 8 bytes, so with no estimates they degrade to FIFO — shown empirically.
 *
 * Deterministic (fixed-seed LCG): every policy sees the IDENTICAL job stream.
 *
 *   ./bus_sim          single operating point — all six policies, per-class
 *   ./bus_sim sweep    load sweep — CSV of util vs critical miss/latency
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

#include <iosched/bus.h>
#include <daemon/request_queue.h>
#include <daemon/scheduler.h>
#include <daemon/device_registry.h>

#define MAX_PENDING 200000
#define MAX_TASKS   8

typedef struct {
    const char *name;
    uint8_t     cid;             /* source id (also array index)           */
    int         periodic;        /* 1 = periodic, 0 = aperiodic            */
    int64_t     period_us;       /* periodic: period; aperiodic: mean gap  */
    int64_t     deadline_us;     /* relative deadline                      */
    uint8_t     klass;           /* BUS_CLASS_*                            */
} task_t;

typedef struct {
    long    jobs;
    int64_t max_resp;
    int64_t sum_resp;
    long    misses;
} stat_t;

/* ---- deterministic PRNG (LCG) for aperiodic inter-arrival ----------------- */
static uint32_t rng_state;
static void     rng_seed(uint32_t s) { rng_state = s; }
static uint32_t rng_next(void) {
    rng_state = rng_state * 1103515245u + 12345u;
    return rng_state >> 16;
}
static int64_t aperiodic_gap(int64_t mean) {   /* uniform [mean/2, 3*mean/2] */
    return mean / 2 + (int64_t)(rng_next() % (uint32_t)mean);
}

static double task_util(const task_t *t) {
    return (double)BUS_FRAME_TX_US / (double)t->period_us;
}
static int is_critical(uint8_t klass) {
    return klass == BUS_CLASS_CONTROL || klass == BUS_CLASS_EMERGENCY;
}

/* ---- policy construction (fresh state per run) ---------------------------- */
static sched_policy_t make_policy(uint8_t id) {
    switch (id) {
        case POLICY_FIFO: return fifo_policy_create();
        case POLICY_PRI:  return priority_policy_create();
        case POLICY_EDF:  return edf_policy_create();
        case POLICY_RR:   return rr_policy_create();
        case POLICY_SJF:  return sjf_policy_create(NULL);   /* no estimates */
        case POLICY_SRTF: return srtf_policy_create(NULL);
        default:          return fifo_policy_create();
    }
}

static int64_t ts_to_us(const struct timespec *t) {
    return (int64_t)t->tv_sec * 1000000LL + (int64_t)t->tv_nsec / 1000LL;
}

/* release all jobs with next_release <= upto, in strict release-time order so
 * the queue stays oldest-first (FIFO faithfulness). */
static void release_due(request_queue_t *q, const task_t *tasks, int n,
                        int64_t *next_release, int64_t upto, int64_t horizon) {
    for (;;) {
        int tmin = -1;
        for (int t = 0; t < n; t++)
            if (next_release[t] <= upto && next_release[t] < horizon &&
                (tmin < 0 || next_release[t] < next_release[tmin]))
                tmin = t;
        if (tmin < 0) break;

        int64_t rel = next_release[tmin];
        io_request_t *r = (io_request_t *)calloc(1, sizeof(io_request_t));
        if (r) {
            r->cid         = tasks[tmin].cid;
            r->dev         = tasks[tmin].cid;
            r->pri         = (uint8_t)(200 - tasks[tmin].klass);
            r->deadline_ms = (uint32_t)(tasks[tmin].deadline_us / 1000);
            if (rq_push(q, r) == 0) {
                /* rq_push stamped wall-clock; restore virtual release time */
                q->tail->req->arrive_ts.tv_sec  = rel / 1000000LL;
                q->tail->req->arrive_ts.tv_nsec = (rel % 1000000LL) * 1000LL;
            } else {
                free(r);
            }
        }
        next_release[tmin] += tasks[tmin].periodic
            ? tasks[tmin].period_us
            : aperiodic_gap(tasks[tmin].period_us);
    }
}

static void simulate(uint8_t polid, const task_t *tasks, int ntasks,
                     int64_t horizon, uint32_t seed, stat_t *st) {
    int64_t        next_release[MAX_TASKS];
    request_queue_t q;
    sched_policy_t  pol = make_policy(polid);

    rq_init(&q, MAX_PENDING);
    memset(st, 0, sizeof(stat_t) * ntasks);
    rng_seed(seed);
    for (int t = 0; t < ntasks; t++)
        next_release[t] = tasks[t].periodic ? 0 : aperiodic_gap(tasks[t].period_us);

    int64_t now = 0, medium_free_at = 0;

    while (now < horizon) {
        int64_t soonest = horizon;
        for (int t = 0; t < ntasks; t++)
            if (next_release[t] < soonest) soonest = next_release[t];

        if (q.len == 0) { now = soonest; release_due(&q, tasks, ntasks, next_release, now, horizon); continue; }

        int64_t start = now > medium_free_at ? now : medium_free_at;
        if (soonest < start) { now = soonest; release_due(&q, tasks, ntasks, next_release, now, horizon); continue; }

        release_due(&q, tasks, ntasks, next_release, start, horizon);

        rq_node_t *node = pol.select(&q, pol.ctx);
        if (!node) { now = start; continue; }

        int     task   = node->req->cid;
        int64_t rel    = ts_to_us(&node->req->arrive_ts);
        int64_t dl     = rel + (int64_t)node->req->deadline_ms * 1000LL;
        int64_t finish = start + BUS_FRAME_TX_US;
        int64_t resp   = finish - rel;

        stat_t *s = &st[task];
        s->jobs++;
        s->sum_resp += resp;
        if (resp > s->max_resp) s->max_resp = resp;
        if (finish > dl) s->misses++;

        rq_remove(&q, node);
        free(node->req);
        free(node);
        medium_free_at = finish;
        now = finish;
    }

    if (pol.destroy) pol.destroy(pol.ctx);
    rq_destroy(&q);
}

/* aggregate critical-class miss% and worst-case response (ms) */
static void crit_agg(const task_t *tk, const stat_t *st, int n,
                     double *miss_pct, double *max_ms) {
    long cj = 0, cm = 0; int64_t mx = 0;
    for (int t = 0; t < n; t++) {
        if (!is_critical(tk[t].klass)) continue;
        cj += st[t].jobs; cm += st[t].misses;
        if (st[t].max_resp > mx) mx = st[t].max_resp;
    }
    if (miss_pct) *miss_pct = cj ? 100.0 * cm / cj : 0.0;
    if (max_ms)   *max_ms   = mx / 1000.0;
}

/* ===== mode 1: single operating point, all six policies =================== */

static const uint8_t ALL_POLICIES[] = {
    POLICY_FIFO, POLICY_PRI, POLICY_SJF, POLICY_SRTF, POLICY_EDF, POLICY_RR
};
static const char *ALL_NAMES[] = { "fifo", "priority", "sjf", "srtf", "edf", "round_robin" };
#define NPOL ((int)(sizeof(ALL_POLICIES) / sizeof(ALL_POLICIES[0])))

static void run_point(void) {
    static const task_t TASKS[] = {
        { "control",   0, 1,  20000,  20000, BUS_CLASS_CONTROL   },
        { "telemetry", 1, 1,  50000,  50000, BUS_CLASS_TELEMETRY },
        { "sensor",    2, 1, 100000, 100000, BUS_CLASS_BULK      },
        { "emergency", 3, 0, 300000,  25000, BUS_CLASS_EMERGENCY },
    };
    const int    N  = (int)(sizeof(TASKS) / sizeof(TASKS[0]));
    const int64_t HZ = 10000000LL;

    printf("Single-wire field bus — all policies at one operating point\n");
    printf("  bitrate %u bps, frame %.2f ms, horizon %.0f s\n\n",
           BUS_BITRATE, BUS_FRAME_TX_US / 1000.0, HZ / 1e6);

    double util = 0.0;
    printf("Task set:\n  %-10s %-9s %-9s %-10s\n", "name", "period", "deadline", "kind");
    for (int t = 0; t < N; t++) {
        printf("  %-10s %5lld ms  %5lld ms  %-10s\n", TASKS[t].name,
               (long long)(TASKS[t].period_us / 1000),
               (long long)(TASKS[t].deadline_us / 1000),
               TASKS[t].periodic ? "periodic" : "sporadic");
        util += task_util(&TASKS[t]);
    }
    printf("  offered bus load ~ %.1f %%\n\n", util * 100.0);

    printf("Deadline misses by class (10 s run):\n");
    printf("  %-12s | %8s %8s %8s %8s | %8s  %s\n",
           "policy", "control", "telem", "sensor", "emerg", "critMax", "note");
    printf("  ------------------------------------------------------------------------\n");
    for (int p = 0; p < NPOL; p++) {
        stat_t st[MAX_TASKS];
        simulate(ALL_POLICIES[p], TASKS, N, HZ, 0xC0FFEE, st);
        double cmax; crit_agg(TASKS, st, N, NULL, &cmax);
        printf("  %-12s | %8ld %8ld %8ld %8ld | %6.1fms\n",
               ALL_NAMES[p], st[0].misses, st[1].misses, st[2].misses, st[3].misses,
               cmax);
    }
    printf("\n  critMax = worst-case response of critical classes (control+emergency)\n");
    printf("  note: sjf/srtf match fifo — fixed 8-byte frames have no job-length\n");
    printf("        variance for them to exploit (they degrade to FIFO).\n");
}

/* ===== mode 2: load sweep, CSV (four distinct policies) =================== */

static const uint8_t SWEEP_POLICIES[] = { POLICY_FIFO, POLICY_PRI, POLICY_RR, POLICY_EDF };
#define NSWEEP ((int)(sizeof(SWEEP_POLICIES) / sizeof(SWEEP_POLICIES[0])))
static const char *SWEEP_NAMES[] = { "fifo", "pri", "rr", "edf" };

/* Shared sweep engine. The first n_crit tasks are the (fixed) critical streams;
 * the remaining tasks are best-effort bulk sources whose period is swept to
 * raise the offered load. Runs NSEED seeds per point and prints the CSV. */
static void sweep_emit(task_t *tasks, int N, int n_crit, double base_util) {
    const int64_t HZ    = 60000000LL;   /* 60 s per run                    */
    const int     NSEED = 16;           /* independent runs per data point */
    const int     NBULK = N - n_crit;

    double frame_ms = BUS_FRAME_TX_US / 1000.0;
    double wcrt_ms  = 2.0 * frame_ms;   /* non-preemptive bound for the most
                                         * urgent critical stream under EDF  */
    double dmin = 1e18;                 /* tightest critical deadline (ms)   */
    for (int t = 0; t < n_crit; t++) {
        double d = tasks[t].deadline_us / 1000.0;
        if (d < dmin) dmin = d;
    }

    fprintf(stderr,
        "  %d critical stream(s) + %d bursty bulk sources\n"
        "  base critical load = %.1f%%, frame = %.2f ms, horizon = %.0f s, "
        "seeds = %d\n"
        "  THEORY (non-preemptive): tightest critical stream worst-case = "
        "2 x frame = %.2f ms\n    vs tightest deadline %.0f ms -> %s "
        "(holds only if that stream is the one prioritised)\n\n",
        n_crit, NBULK, base_util * 100.0, frame_ms, HZ / 1e6, NSEED,
        wcrt_ms, dmin, wcrt_ms <= dmin ? "FEASIBLE" : "INFEASIBLE");

    printf("util");
    for (int p = 0; p < NSWEEP; p++) printf(",%s_miss,%s_sd", SWEEP_NAMES[p], SWEEP_NAMES[p]);
    for (int p = 0; p < NSWEEP; p++) printf(",%s_max", SWEEP_NAMES[p]);
    printf(",theory_wcrt\n");

    for (int pct = (int)(base_util * 100) + 3; pct <= 98; pct += 3) {
        double target = pct / 100.0;
        double bulk_u = target - base_util;
        if (bulk_u < 0.01) bulk_u = 0.01;
        int64_t each = (int64_t)(BUS_FRAME_TX_US / (bulk_u / NBULK));
        for (int b = n_crit; b < N; b++) tasks[b].period_us = each;
        double util = base_util + (double)NBULK * task_util(&tasks[n_crit]);

        double miss_mean[NSWEEP], miss_sd[NSWEEP], max_obs[NSWEEP];
        for (int p = 0; p < NSWEEP; p++) {
            double sum = 0, sumsq = 0, mx = 0;
            for (int s = 0; s < NSEED; s++) {
                stat_t st[MAX_TASKS];
                uint32_t seed = 0xC0FFEEu + (uint32_t)s * 0x9E3779B1u;
                simulate(SWEEP_POLICIES[p], tasks, N, HZ, seed, st);
                double m, mxs; crit_agg(tasks, st, N, &m, &mxs);
                sum += m; sumsq += m * m;
                if (mxs > mx) mx = mxs;
            }
            double mean = sum / NSEED;
            double var  = sumsq / NSEED - mean * mean;
            miss_mean[p] = mean;
            miss_sd[p]   = var > 0 ? sqrt(var) : 0.0;
            max_obs[p]   = mx;
        }

        printf("%.1f", util * 100.0);
        for (int p = 0; p < NSWEEP; p++) printf(",%.2f,%.2f", miss_mean[p], miss_sd[p]);
        for (int p = 0; p < NSWEEP; p++) printf(",%.1f", max_obs[p]);
        printf(",%.2f\n", wcrt_ms);
    }
}

/* Scenario 1: ONE critical stream + best-effort bulk. Static priority gives it
 * absolute precedence, so it never misses; EDF holds too in the schedulable
 * region but domino-collapses near saturation (~96% util: ~68% miss). Priority
 * looks ideal, but only because nothing competes with the protected class. */
static void run_sweep(void) {
    fprintf(stderr, "load sweep #1: single critical class\n");
    task_t tasks[1 + 4];
    tasks[0] = (task_t){ "control", 0, 1, 25000, 20000, BUS_CLASS_CONTROL };
    for (int b = 0; b < 4; b++)
        tasks[1 + b] = (task_t){ "bulk", (uint8_t)(1 + b), 0, 0, 250000, BUS_CLASS_BULK };
    sweep_emit(tasks, 5, 1, task_util(&tasks[0]));
}

/* Scenario 2: TWO critical streams. `aux` has HIGHER static priority but a
 * LOOSER deadline than the tight `control` loop — a static ranking that does
 * not match urgency. Priority then sacrifices `control`; EDF, ordering by
 * actual deadline, protects it. This is where priority is NOT the flat line. */
static void run_sweep2(void) {
    fprintf(stderr, "load sweep #2: two critical classes "
                    "(static priority misranks urgency)\n");
    task_t tasks[2 + 4];
    /* control: tight 18 ms deadline, class CONTROL -> static pri 199 (lower) */
    tasks[0] = (task_t){ "control", 0, 1, 30000, 18000, BUS_CLASS_CONTROL };
    /* aux: looser 30 ms deadline, class EMERGENCY -> static pri 200 (higher!) */
    tasks[1] = (task_t){ "aux",     1, 1, 30000, 30000, BUS_CLASS_EMERGENCY };
    for (int b = 0; b < 4; b++)
        tasks[2 + b] = (task_t){ "bulk", (uint8_t)(2 + b), 0, 0, 250000, BUS_CLASS_BULK };
    sweep_emit(tasks, 6, 2, task_util(&tasks[0]) + task_util(&tasks[1]));
}

int main(int argc, char **argv) {
    if      (argc > 1 && strcmp(argv[1], "sweep2") == 0) run_sweep2();
    else if (argc > 1 && strcmp(argv[1], "sweep")  == 0) run_sweep();
    else                                                 run_point();
    return 0;
}
