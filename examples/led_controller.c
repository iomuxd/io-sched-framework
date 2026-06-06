#include <stdio.h>
#include <unistd.h>
#include "iosched.h"

#define DEV_LED  0x01
#define BLINKS   5
#define DELAY_US 300000

int main(void) {
    iosched_handle_t *h = io_connect("led_controller");
    if (h == NULL) {
        fprintf(stderr, "io_connect failed\n");
        return 1;
    }

    int rc = 0;
    for (int i = 0; i < BLINKS; i++) {
        int s = io_write(h, DEV_LED, 1);
        if (s != 0) { fprintf(stderr, "write ON failed: status=%#x\n", s); rc = 1; break; }
        usleep(DELAY_US);
        s = io_write(h, DEV_LED, 0);
        if (s != 0) { fprintf(stderr, "write OFF failed: status=%#x\n", s); rc = 1; break; }
        usleep(DELAY_US);
    }

    io_disconnect(h);
    if (rc == 0) printf("PASS\n");
    return rc;
}
