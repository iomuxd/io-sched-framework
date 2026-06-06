#include <stdio.h>
#include <unistd.h>
#include "iosched.h"

#define DEV_SERVO  0x03
#define HOLD_US    500000

int main(void) {
    iosched_handle_t *h = io_connect("servo_demo");
    if (h == NULL) {
        fprintf(stderr, "io_connect failed\n");
        return 1;
    }

    static const uint16_t sweep[] = {0, 45, 90, 135, 180, 135, 90, 45, 0};
    int rc = 0;

    for (size_t i = 0; i < sizeof(sweep) / sizeof(sweep[0]); i++) {
        int s = io_write(h, DEV_SERVO, sweep[i]);
        if (s != 0) {
            fprintf(stderr, "servo write %u failed: status=%#x\n", sweep[i], s);
            rc = 1;
            break;
        }
        printf("angle=%u\n", sweep[i]);
        usleep(HOLD_US);
    }

    io_disconnect(h);
    if (rc == 0) printf("PASS\n");
    return rc;
}
