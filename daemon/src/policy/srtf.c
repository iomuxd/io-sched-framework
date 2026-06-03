#include "daemon/scheduler.h"
#include "daemon/device_registry.h"

/* sjf.c exposes its selector for reuse here. */
rq_node_t *sjf_select(request_queue_t *q, void *ctx);

/* Shortest Remaining Time First.
 *
 * SRTF is the preemptive variant of SJF: whenever a shorter job becomes ready,
 * it preempts the running one. In this framework a dispatch is a single,
 * indivisible UART round-trip — there is no partially-served request to
 * preempt, so "remaining time" always equals the full expected service time.
 * SRTF therefore reduces to re-running SJF on the whole queue at every dispatch,
 * which select() already does. Rather than copy SJF's scan and risk the two
 * drifting apart, SRTF reuses sjf_select directly; the selection is identical
 * by construction. The policy is kept distinct so it can be benchmarked
 * separately and so a future chunked/streaming transport could give it real
 * preemptive semantics.
 *
 * ctx is the shared device registry (read-only), same as SJF. */
sched_policy_t srtf_policy_create(dev_registry_t *reg) {
    sched_policy_t p = {
        .id      = POLICY_SRTF,
        .name    = "srtf",
        .init    = NULL,
        .destroy = NULL,
        .select  = sjf_select,
        .ctx     = reg,
    };
    return p;
}
