#include <stdio.h>
#include <unistd.h>
#include "iosched.h"

#define DEV_CDS    0x02
#define ITERATIONS 20
#define DELAY_US   200000

int main(void) {
    iosched_handle_t *h = io_connect("light_monitor");
    if (h == NULL) {
        fprintf(stderr, "io_connect failed\n");
        return 1;
    }

    for (int i = 0; i < ITERATIONS; i++) {
        uint16_t value = 0;
        int s = io_read(h, DEV_CDS, &value);
        if (s != 0) {
            fprintf(stderr, "read failed: status=%#x\n", s);
            io_disconnect(h);
            return 1;
        }
        printf("[%2d] cds=%4u\n", i, value);
        usleep(DELAY_US);
    }

    io_disconnect(h);
    return 0;
}
