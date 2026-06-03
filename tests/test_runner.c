/* Unit tests for the daemon's host-testable modules: request_queue,
 * device_registry, and the scheduling policies' select() logic. Pure C, no
 * serial/socket dependencies. Run via `make test`.
 *
 * Minimal harness: CHECK(cond) records a failure and keeps going so one run
 * reports every problem. main() returns non-zero if any check failed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "daemon/request_queue.h"
#include "daemon/scheduler.h"   /* policy factories declared here */
#include "daemon/device_registry.h"

static int g_checks = 0;
static int g_fails  = 0;

#define CHECK(cond) do {                                                    \
    g_checks++;                                                             \
    if (!(cond)) {                                                          \
        g_fails++;                                                          \
        fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                       \
} while (0)

/* Push a request with the given fields; returns the just-pushed node so the
 * caller can fix up arrive_ts (rq_push stamps it with the real clock). */
static rq_node_t *push_req(request_queue_t *q, uint8_t cid, uint8_t dev,
                           uint8_t pri, uint32_t deadline_ms) {
    io_request_t *r = calloc(1, sizeof(io_request_t) + 2);
    r->cid         = cid;
    r->dev         = dev;
    r->pri         = pri;
    r->deadline_ms = deadline_ms;
    r->payl_len    = 0;
    rq_push(q, r);
    return q->tail;
}

static void set_arrival_us(rq_node_t *n, uint32_t us) {
    n->req->arrive_ts.tv_sec  = us / 1000000u;
    n->req->arrive_ts.tv_nsec = (long)(us % 1000000u) * 1000L;
}

/* ---- request_queue ---- */
static void test_request_queue(void) {
    fprintf(stderr, "test_request_queue\n");
    request_queue_t q;
    rq_init(&q, 3);

    CHECK(rq_len(&q) == 0);
    CHECK(!rq_full(&q));

    rq_node_t *n1 = push_req(&q, 1, 0, 0, 0);
    push_req(&q, 2, 0, 0, 0);
    rq_node_t *n3 = push_req(&q, 3, 0, 0, 0);
    CHECK(rq_len(&q) == 3);
    CHECK(rq_full(&q));
    CHECK(rq_peek(&q) == n1);              /* head = oldest */

    /* fourth push must be rejected at capacity */
    io_request_t *extra = calloc(1, sizeof(io_request_t) + 2);
    CHECK(rq_push(&q, extra) == -1);
    free(extra);

    /* pop returns oldest, queue shrinks */
    io_request_t *p = rq_pop(&q);
    CHECK(p != NULL && p->cid == 1);
    free(p);
    CHECK(rq_len(&q) == 2);

    /* arbitrary removal of the tail node */
    rq_remove(&q, n3);
    free(n3->req);
    free(n3);
    CHECK(rq_len(&q) == 1);

    /* remove_by_cid frees matching requests */
    push_req(&q, 7, 0, 0, 0);
    push_req(&q, 7, 0, 0, 0);
    rq_remove_by_cid(&q, 7);
    CHECK(rq_len(&q) == 1);                /* only cid=2 remains */
    CHECK(rq_peek(&q)->req->cid == 2);

    rq_destroy(&q);
    CHECK(rq_len(&q) == 0);
}

/* ---- device_registry ---- */
static void test_device_registry(void) {
    fprintf(stderr, "test_device_registry\n");
    dev_registry_t reg;
    CHECK(dev_reg_init(&reg, 16) == 0);

    CHECK(dev_reg_add(&reg, 1, "led", 1000) == 0);
    CHECK(dev_reg_add(&reg, 1, "dup", 500) == -1);   /* duplicate rejected */
    CHECK(dev_reg_lookup(&reg, 2) == NULL);          /* unregistered */

    dev_entry_t *e = dev_reg_lookup(&reg, 1);
    CHECK(e != NULL && e->est_us == 1000);

    /* EMA: new = (actual + 7*old) / 8 = (2000 + 7000)/8 = 1125 */
    dev_reg_update(&reg, 1, 2000);
    CHECK(e->est_us == 1125);
    CHECK(e->sample_cnt == 1);

    dev_reg_destroy(&reg);
}

/* ---- policies ---- */
static void test_policy_fifo(void) {
    fprintf(stderr, "test_policy_fifo\n");
    request_queue_t q; rq_init(&q, 8);
    rq_node_t *first = push_req(&q, 1, 0, 0, 0);
    push_req(&q, 2, 0, 0, 0);
    sched_policy_t p = fifo_policy_create();
    CHECK(p.select(&q, p.ctx) == first);
    rq_destroy(&q);
}

static void test_policy_priority(void) {
    fprintf(stderr, "test_policy_priority\n");
    request_queue_t q; rq_init(&q, 8);
    push_req(&q, 1, 0, 10, 0);
    rq_node_t *hi = push_req(&q, 2, 0, 200, 0);
    push_req(&q, 3, 0, 50, 0);
    sched_policy_t p = priority_policy_create();
    CHECK(p.select(&q, p.ctx) == hi);
    rq_destroy(&q);
}

static void test_policy_sjf(void) {
    fprintf(stderr, "test_policy_sjf\n");
    dev_registry_t reg; dev_reg_init(&reg, 16);
    dev_reg_add(&reg, 1, "fast", 500);
    dev_reg_add(&reg, 2, "slow", 3000);

    request_queue_t q; rq_init(&q, 8);
    push_req(&q, 1, 2, 0, 0);              /* slow device */
    rq_node_t *fast = push_req(&q, 2, 1, 0, 0);  /* fast device */
    sched_policy_t p = sjf_policy_create(&reg);
    CHECK(p.select(&q, p.ctx) == fast);
    rq_destroy(&q);
    dev_reg_destroy(&reg);
}

static void test_policy_edf(void) {
    fprintf(stderr, "test_policy_edf\n");
    request_queue_t q; rq_init(&q, 8);
    rq_node_t *a = push_req(&q, 1, 0, 0, 100);   /* arrives 0, dl 100ms -> abs 100ms */
    rq_node_t *b = push_req(&q, 2, 0, 0, 20);    /* arrives 0, dl 20ms  -> abs 20ms  */
    rq_node_t *c = push_req(&q, 3, 0, 0, 0);     /* no deadline -> last */
    set_arrival_us(a, 0);
    set_arrival_us(b, 0);
    set_arrival_us(c, 0);
    sched_policy_t p = edf_policy_create();
    CHECK(p.select(&q, p.ctx) == b);             /* soonest deadline */
    (void)c;
    rq_destroy(&q);
}

static void test_policy_round_robin(void) {
    fprintf(stderr, "test_policy_round_robin\n");
    request_queue_t q; rq_init(&q, 8);
    push_req(&q, 1, 0, 0, 0);
    push_req(&q, 2, 0, 0, 0);
    push_req(&q, 3, 0, 0, 0);
    sched_policy_t p = rr_policy_create();

    /* first turn: lowest cid (1); then 2, then 3, then wrap to 1 */
    rq_node_t *s1 = p.select(&q, p.ctx);
    CHECK(s1->req->cid == 1);
    rq_node_t *s2 = p.select(&q, p.ctx);
    CHECK(s2->req->cid == 2);
    rq_node_t *s3 = p.select(&q, p.ctx);
    CHECK(s3->req->cid == 3);
    rq_node_t *s4 = p.select(&q, p.ctx);
    CHECK(s4->req->cid == 1);              /* wrapped */

    if (p.destroy) p.destroy(p.ctx);
    rq_destroy(&q);
}

int main(void) {
    test_request_queue();
    test_device_registry();
    test_policy_fifo();
    test_policy_priority();
    test_policy_sjf();
    test_policy_edf();
    test_policy_round_robin();

    fprintf(stderr, "\n%d checks, %d failed\n", g_checks, g_fails);
    if (g_fails == 0)
        fprintf(stderr, "ALL TESTS PASSED\n");
    return g_fails == 0 ? 0 : 1;
}
