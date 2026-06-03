#include "daemon/scheduler.h"

/* Priority scheduling: pick the request with the highest `pri` value.
 * Ties are broken by arrival order — the queue is kept oldest-first, so a
 * forward scan with strict `>` naturally keeps the earliest arrival among
 * requests of equal priority. */
static rq_node_t *priority_select(request_queue_t *q, void *ctx) {
    (void)ctx;

    rq_node_t *best = NULL;
    for (rq_node_t *n = q->head; n != NULL; n = n->next) {
        if (best == NULL || n->req->pri > best->req->pri)
            best = n;
    }
    return best;
}

/* Create a priority policy — stateless, no ctx needed. */
sched_policy_t priority_policy_create(void) {
    sched_policy_t p = {
        .id      = POLICY_PRI,
        .name    = "priority",
        .init    = NULL,
        .destroy = NULL,
        .select  = priority_select,
        .ctx     = NULL,
    };
    return p;
}
