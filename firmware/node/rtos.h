#ifndef RTOS_H
#define RTOS_H

/*
 * rtos — a minimal time-triggered cooperative real-time kernel for the node.
 *
 * Model (see docs/realtime-bus-design.md §6.2): a Timer2 ISR ticks every 1 ms
 * and maintains the clock. Periodic tasks are RELEASED when their next period
 * boundary passes; the main loop then runs the READY task with the EARLIEST
 * ABSOLUTE DEADLINE (EDF) to completion (run-to-completion — no preemption).
 *
 * This makes the node itself a small scheduler — the project's theme applied at
 * the bare-metal level. The contract every task must honour: be short and never
 * block (split long work into a state machine), because the scheduler cannot
 * preempt it. The one sanctioned long operation is a bus frame transfer, which
 * runs inside the node's own TDMA slot.
 *
 * Timer budget on the ATmega328P: Timer2 = this 1 ms tick, Timer0 = micros()
 * (used by softbus bit timing + jitter measurement), Timer1 = Servo library.
 */

#include <stdint.h>

typedef void (*task_fn_t)(void);

/* Register a task. period_ms == 0 => sporadic (released only via rtos_trigger).
 * deadline_ms is the relative deadline. Returns the task id, or -1 if full. */
int8_t   rtos_add_task(task_fn_t fn, uint16_t period_ms, uint16_t deadline_ms);

/* Release a sporadic task now (e.g. from an IR-command poll). */
void     rtos_trigger(int8_t id);

void     rtos_init(void);          /* configure Timer2 for the 1 ms tick     */
void     rtos_run(void);           /* scheduler loop — never returns          */
uint32_t rtos_now_ms(void);        /* monotonic ms since rtos_init            */

/* Force the millisecond clock to `now_ms`. Used by a non-coordinator node to
 * align its slot phase to the coordinator's beacon (time sync / drift correction). */
void     rtos_resync(uint32_t now_ms);

/* Per-task bookkeeping for telemetry / the bus monitor. */
uint32_t rtos_task_runs(int8_t id);
uint32_t rtos_task_misses(int8_t id);

#endif /* RTOS_H */
