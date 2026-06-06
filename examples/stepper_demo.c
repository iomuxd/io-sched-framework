/* stepper_demo — drives the 28BYJ-48 stepper (DEV_STEPPER, D4-D7 on the node
 * via a ULN2003). DEV_STEPPER is a *remote* device forwarded over the bus.
 *
 * Encoding (matches gateway.ino): the 11-bit bus value carries the move as
 * bit10 = direction (1 = reverse) and bits0-9 = step count. v1 is BLOCKING on
 * the node, so each request is capped at STEP_CHUNK steps to stay inside the
 * bus response window; a larger rotation is just many requests in a row.
 * (v2 would hand the move to the node's EDF RTOS — see unified-device-plan §4.)
 *
 *   stepper_demo [degrees]      # default 90; rotates +deg then -deg
 *
 * The 28BYJ-48 has ~4096 half-steps per output revolution, so each STEP_CHUNK
 * (16 half-steps) is only ~1.4° — that's why a few chunks barely move. To get a
 * visible sweep we issue (degrees/1.4) chunks; the per-request cap is unchanged. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include "iosched.h"

#define DEV_STEPPER   0x04
#define STEP_DIR_BIT  0x0400        /* bit10 of the 11-bit value = reverse */
#define STEP_COUNT_MASK 0x03FF      /* bits0-9 = step count */
#define STEP_CHUNK    16            /* half-steps per request (node caps at 16) */
#define HALFSTEPS_REV 4096          /* 28BYJ-48 half-steps per output revolution */
#define SETTLE_US     2000          /* small gap between requests (rest paced by bus) */

static int move(iosched_handle_t *h, int reverse, uint16_t steps) {
    uint16_t val = (reverse ? STEP_DIR_BIT : 0) | (steps & STEP_COUNT_MASK);
    int s = io_write(h, DEV_STEPPER, val);
    if (s != 0) fprintf(stderr, "stepper move failed: status=%#x\n", s);
    return s;
}

int main(int argc, char *argv[]) {
    int degrees = argc > 1 ? atoi(argv[1]) : 90;
    if (degrees <= 0) degrees = 90;
    /* chunks needed to sweep `degrees` at STEP_CHUNK half-steps each */
    int chunks = (degrees * HALFSTEPS_REV) / (360 * STEP_CHUNK);
    if (chunks < 1) chunks = 1;

    iosched_handle_t *h = io_connect("stepper_demo");
    if (h == NULL) {
        fprintf(stderr, "io_connect failed\n");
        return 1;
    }

    int rc = 0;
    for (int dir = 0; dir <= 1 && rc == 0; dir++) {
        printf("rotating %s ~%d deg (%d chunks x %d half-steps)\n",
               dir ? "reverse" : "forward", degrees, chunks, STEP_CHUNK);
        for (int i = 0; i < chunks; i++) {
            if (move(h, dir, STEP_CHUNK) != 0) { rc = 1; break; }
            usleep(SETTLE_US);
        }
    }

    io_disconnect(h);
    if (rc == 0) printf("PASS\n");
    return rc;
}
