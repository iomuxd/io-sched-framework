/* motor_driver — drives the servo as a positional "motor", demonstrating the
 * low-level async API (io_submit + io_wait) together with per-request priority
 * and deadline. Unlike led_controller/servo_demo (which use the blocking
 * io_write wrapper), this shows submitting a request, doing other work, then
 * waiting for completion — and how a tight deadline surfaces as ERR_DEADLINE. */
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include "iosched.h"

#define DEV_SERVO    0x03
#define CMD_WRITE    0x02
#define HIGH_PRI     200
#define DEADLINE_MS  200      /* request must dispatch within 200 ms or fail */
#define STEP_US      400000

/* IPC status codes the client cares about (see docs/ipc-protocol-spec.md). */
#define IPC_OK            0x00
#define IPC_ERR_DEADLINE  0x20

static const char *status_str(int s) {
    switch (s) {
        case IPC_OK:           return "ok";
        case IPC_ERR_DEADLINE: return "deadline-missed";
        default:               return "error";
    }
}

int main(void) {
    iosched_handle_t *h = io_connect("motor_driver");
    if (h == NULL) {
        fprintf(stderr, "io_connect failed\n");
        return 1;
    }

    static const uint16_t profile[] = {0, 60, 120, 180, 120, 60, 0};
    int rc = 0;

    for (size_t i = 0; i < sizeof(profile) / sizeof(profile[0]); i++) {
        uint16_t angle = profile[i];

        uint32_t req_id;
        if (io_submit(h, CMD_WRITE, DEV_SERVO, HIGH_PRI, DEADLINE_MS,
                      &angle, sizeof(angle), &req_id) < 0) {
            fprintf(stderr, "submit failed at angle=%u\n", angle);
            rc = 1;
            break;
        }

        /* In a real driver other work would happen here while the request is
         * in flight; we just block on the result. */
        uint8_t  status;
        uint16_t plen = 0;
        if (io_wait(h, req_id, &status, NULL, &plen) < 0) {
            fprintf(stderr, "wait failed at angle=%u (transport error)\n", angle);
            rc = 1;
            break;
        }

        printf("angle=%3u -> %s\n", angle, status_str(status));
        if (status != IPC_OK) { rc = 1; break; }

        usleep(STEP_US);
    }

    io_disconnect(h);
    if (rc == 0) printf("PASS\n");
    return rc;
}
