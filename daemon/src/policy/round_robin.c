#include <stdint.h>
#include <stdlib.h>

#include "daemon/scheduler.h"

/* Round-robin state carried across select() calls via policy ctx. */
typedef struct {
    uint8_t last_cid;  /* cid served on the previous turn */
    uint8_t has_last;  /* 0 until the first request is served */
} rr_state_t;

/* Round-robin across clients: each turn serves the oldest request from the
 * next client (by cid) in cyclic order after the one served last. Because the
 * queue is kept oldest-first, the first node seen for a given cid is that
 * client's oldest pending request. */
static rq_node_t *rr_select(request_queue_t *q, void *ctx) {
    rr_state_t *st = (rr_state_t *)ctx;

    rq_node_t *next    = NULL;  /* smallest cid strictly greater than last_cid */
    rq_node_t *overall = NULL;  /* smallest cid overall (wrap-around target)   */

    for (rq_node_t *n = q->head; n != NULL; n = n->next) {
        uint8_t cid = n->req->cid;

        if (overall == NULL || cid < overall->req->cid)
            overall = n;

        if (st != NULL && st->has_last && cid > st->last_cid) {
            if (next == NULL || cid < next->req->cid)
                next = n;
        }
    }

    rq_node_t *chosen = next != NULL ? next : overall;
    if (chosen != NULL && st != NULL) {
        st->last_cid = chosen->req->cid;
        st->has_last = 1;
    }
    return chosen;
}

static void rr_destroy(void *ctx) {
    free(ctx);
}

/* Create a round-robin policy. State is heap-allocated and freed by destroy.
 * If allocation fails, ctx is NULL and select() degrades to picking the
 * lowest-cid client each time (still progresses, just not fairly). */
sched_policy_t rr_policy_create(void) {
    rr_state_t *st = calloc(1, sizeof(*st));
    sched_policy_t p = {
        .id      = POLICY_RR,
        .name    = "round_robin",
        .init    = NULL,
        .destroy = rr_destroy,
        .select  = rr_select,
        .ctx     = st,
    };
    return p;
}
