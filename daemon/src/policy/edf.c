#include <stdint.h>

#include "daemon/scheduler.h"

/* Absolute deadline of a request, expressed in nanoseconds on the monotonic
 * clock: arrival timestamp + relative deadline. Requests with deadline_ms == 0
 * carry no deadline and sort last (INT64_MAX), so they are only chosen when no
 * deadlined request is waiting. */
static int64_t abs_deadline_ns(const io_request_t *req) {
    if (req->deadline_ms == 0)
        return INT64_MAX;

    int64_t ns = (int64_t)req->arrive_ts.tv_sec * 1000000000LL
               + (int64_t)req->arrive_ts.tv_nsec
               + (int64_t)req->deadline_ms * 1000000LL;
    return ns;
}

/* Earliest Deadline First: pick the request whose absolute deadline is soonest.
 * Strict `<` keeps the earliest arrival among equal deadlines (FIFO tiebreak),
 * including the all-no-deadline case where it degrades to plain FIFO. */
static rq_node_t *edf_select(request_queue_t *q, void *ctx) {
    (void)ctx;

    rq_node_t *best = NULL;
    int64_t    best_dl = 0;
    for (rq_node_t *n = q->head; n != NULL; n = n->next) {
        int64_t dl = abs_deadline_ns(n->req);
        if (best == NULL || dl < best_dl) {
            best    = n;
            best_dl = dl;
        }
    }
    return best;
}

/* Create an EDF policy — stateless, no ctx needed. */
sched_policy_t edf_policy_create(void) {
    sched_policy_t p = {
        .id      = POLICY_EDF,
        .name    = "edf",
        .init    = NULL,
        .destroy = NULL,
        .select  = edf_select,
        .ctx     = NULL,
    };
    return p;
}
