/* relay_toggle — switches the relay module (DEV_RELAY, D10 on the node) on and
 * off a few times. DEV_RELAY is a *remote* device: each write is forwarded over
 * the single-wire bus to the node, which drives the relay IN pin. */
#include <stdio.h>
#include <unistd.h>
#include "iosched.h"

#define DEV_RELAY 0x05
#define CYCLES    4
#define DELAY_US  600000

int main(void) {
    iosched_handle_t *h = io_connect("relay_toggle");
    if (h == NULL) {
        fprintf(stderr, "io_connect failed\n");
        return 1;
    }

    int rc = 0;
    for (int i = 0; i < CYCLES; i++) {
        int s = io_write(h, DEV_RELAY, 1);
        if (s != 0) { fprintf(stderr, "relay ON failed: status=%#x\n", s); rc = 1; break; }
        usleep(DELAY_US);
        s = io_write(h, DEV_RELAY, 0);
        if (s != 0) { fprintf(stderr, "relay OFF failed: status=%#x\n", s); rc = 1; break; }
        usleep(DELAY_US);
    }

    io_disconnect(h);
    if (rc == 0) printf("PASS\n");
    return rc;
}
