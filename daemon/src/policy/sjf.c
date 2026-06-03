#include <stdint.h>

#include "daemon/scheduler.h"
#include "daemon/device_registry.h"

/* Fallback estimate (μs) for a device that is not in the registry, so an
 * unregistered device neither jumps the queue nor stalls forever. */
#define SJF_DEFAULT_EST_US 1000u

/* Expected service time of a request: the device's EMA-smoothed estimate, or a
 * neutral default when the device is unknown. */
static uint32_t est_us_of(const dev_registry_t *reg, uint8_t dev) {
    dev_entry_t *e = dev_reg_lookup(reg, dev);
    return e != NULL ? e->est_us : SJF_DEFAULT_EST_US;
}

/* Shortest Job First: pick the request whose device has the smallest expected
 * service time. Strict `<` keeps the earliest arrival among ties (FIFO).
 * Non-static so srtf.c can reuse it — see srtf.c for why the two coincide. */
rq_node_t *sjf_select(request_queue_t *q, void *ctx) {
    const dev_registry_t *reg = (const dev_registry_t *)ctx;
    if (reg == NULL)
        return q->head; /* no estimates available — degrade to FIFO */

    rq_node_t *best = NULL;
    uint32_t   best_est = 0;
    for (rq_node_t *n = q->head; n != NULL; n = n->next) {
        uint32_t est = est_us_of(reg, n->req->dev);
        if (best == NULL || est < best_est) {
            best     = n;
            best_est = est;
        }
    }
    return best;
}

/* Create an SJF policy. ctx is the shared device registry (read-only here). */
sched_policy_t sjf_policy_create(dev_registry_t *reg) {
    sched_policy_t p = {
        .id      = POLICY_SJF,
        .name    = "sjf",
        .init    = NULL,
        .destroy = NULL,
        .select  = sjf_select,
        .ctx     = reg,
    };
    return p;
}
