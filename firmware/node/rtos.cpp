#include <Arduino.h>
#include "rtos.h"

#define MAX_TASKS 16

typedef struct {
    task_fn_t fn;
    uint16_t  period_ms;     /* 0 = sporadic                          */
    uint16_t  deadline_ms;   /* relative deadline                     */
    uint32_t  next_release;  /* next periodic release (ms)            */
    uint32_t  abs_deadline;  /* deadline of the pending job (ms)      */
    uint8_t   ready;         /* a job is waiting to run               */
    uint32_t  runs;
    uint32_t  misses;
} task_t;

static volatile uint32_t g_now_ms = 0;
static task_t            g_tasks[MAX_TASKS];
static int8_t            g_ntasks = 0;

/* Timer2 compare-match: 16 MHz / 64 / 250 = 1 kHz -> 1 ms tick. */
ISR(TIMER2_COMPA_vect) {
    g_now_ms++;
}

void rtos_init(void) {
    noInterrupts();
    TCCR2A = 0;
    TCCR2B = 0;
    TCNT2  = 0;
    OCR2A  = 249;                       /* (249+1) counts                     */
    TCCR2A |= (1 << WGM21);             /* CTC mode                            */
    TCCR2B |= (1 << CS22);              /* prescaler 64                        */
    TIMSK2 |= (1 << OCIE2A);            /* enable compare-match A interrupt    */
    interrupts();
}

uint32_t rtos_now_ms(void) {
    uint32_t ms;
    noInterrupts();
    ms = g_now_ms;
    interrupts();
    return ms;
}

void rtos_resync(uint32_t now_ms) {
    noInterrupts();
    g_now_ms = now_ms;
    interrupts();
}

int8_t rtos_add_task(task_fn_t fn, uint16_t period_ms, uint16_t deadline_ms) {
    if (g_ntasks >= MAX_TASKS) return -1;
    int8_t id = g_ntasks++;
    task_t *t = &g_tasks[id];
    t->fn           = fn;
    t->period_ms    = period_ms;
    t->deadline_ms  = deadline_ms;
    t->next_release = 0;
    t->abs_deadline = 0;
    t->ready        = 0;
    t->runs         = 0;
    t->misses       = 0;
    return id;
}

void rtos_trigger(int8_t id) {
    if (id < 0 || id >= g_ntasks) return;
    task_t *t = &g_tasks[id];
    if (!t->ready) {
        t->ready        = 1;
        t->abs_deadline = rtos_now_ms() + t->deadline_ms;
    }
}

uint32_t rtos_task_runs(int8_t id)   { return (id >= 0 && id < g_ntasks) ? g_tasks[id].runs   : 0; }
uint32_t rtos_task_misses(int8_t id) { return (id >= 0 && id < g_ntasks) ? g_tasks[id].misses : 0; }

void rtos_run(void) {
    for (;;) {
        uint32_t now = rtos_now_ms();

        /* release periodic tasks whose period boundary has passed */
        for (int8_t i = 0; i < g_ntasks; i++) {
            task_t *t = &g_tasks[i];
            if (t->period_ms == 0) continue;
            if (now >= t->next_release) {
                t->ready        = 1;
                t->abs_deadline = t->next_release + t->deadline_ms;
                /* advance; catch up if we fell behind (overrun) */
                do { t->next_release += t->period_ms; } while (now >= t->next_release);
            }
        }

        /* pick the ready task with the earliest absolute deadline (EDF) */
        int8_t best = -1;
        for (int8_t i = 0; i < g_ntasks; i++) {
            if (!g_tasks[i].ready) continue;
            if (best < 0 || g_tasks[i].abs_deadline < g_tasks[best].abs_deadline)
                best = i;
        }

        if (best < 0) continue;        /* idle */

        task_t *t = &g_tasks[best];
        t->ready = 0;
        t->fn();                       /* run to completion */
        t->runs++;
        if (rtos_now_ms() > t->abs_deadline) t->misses++;
    }
}
