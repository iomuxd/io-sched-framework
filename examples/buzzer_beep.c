/* buzzer_beep — beeps the active buzzer (DEV_BUZZER, D11 on the coordinator).
 * An active buzzer makes its own tone, so a plain digitalWrite HIGH/LOW gates
 * it on and off — no PWM needed. DEV_BUZZER is a local coordinator device. */
#include <stdio.h>
#include <unistd.h>
#include "iosched.h"

#define DEV_BUZZER 0x09
#define BEEPS      3
#define ON_US      150000
#define OFF_US     250000

int main(void) {
    iosched_handle_t *h = io_connect("buzzer_beep");
    if (h == NULL) {
        fprintf(stderr, "io_connect failed\n");
        return 1;
    }

    int rc = 0;
    for (int i = 0; i < BEEPS; i++) {
        int s = io_write(h, DEV_BUZZER, 1);
        if (s != 0) { fprintf(stderr, "buzzer ON failed: status=%#x\n", s); rc = 1; break; }
        usleep(ON_US);
        s = io_write(h, DEV_BUZZER, 0);
        if (s != 0) { fprintf(stderr, "buzzer OFF failed: status=%#x\n", s); rc = 1; break; }
        usleep(OFF_US);
    }

    io_disconnect(h);
    if (rc == 0) printf("PASS\n");
    return rc;
}
