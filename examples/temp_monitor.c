/* temp_monitor — polls the LM35 temperature sensor (DEV_TEMP, A1 on the node)
 * and converts the raw ADC reading into degrees Celsius. Demonstrates two
 * things the higher-level examples don't: (1) interpreting the response payload
 * into a physical unit (the library returns raw bytes; unit conversion is the
 * client's job), and (2) handling a device that may not be present
 * (ERR_UNKNOWN_DEV) gracefully.
 *
 * DEV_TEMP is a *remote* device: the request is forwarded over the single-wire
 * bus to the node, which does the analogRead(A1) and answers. Against firmware
 * that doesn't implement it this example reports "device not available" and
 * exits cleanly — the error-handling half of the demo. */
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include "iosched.h"

#define DEV_TEMP            0x06
#define ITERATIONS          15
#define DELAY_US            500000

/* IPC status codes (see docs/ipc-protocol-spec.md §5.6). */
#define IPC_OK              0x00
#define IPC_ERR_UNKNOWN_DEV 0x10

/* LM35: 10 mV/°C, 0 V at 0 °C (no offset), read through a 10-bit ADC on a
 * 5 V reference. raw -> volts -> °C. */
static float adc_to_celsius(uint16_t raw) {
    float volts = (float)raw * 5.0f / 1023.0f;
    return volts * 100.0f;
}

int main(void) {
    iosched_handle_t *h = io_connect("temp_monitor");
    if (h == NULL) {
        fprintf(stderr, "io_connect failed\n");
        return 1;
    }

    for (int i = 0; i < ITERATIONS; i++) {
        uint16_t raw = 0;
        int s = io_read(h, DEV_TEMP, &raw);

        if (s < 0) {
            fprintf(stderr, "transport error\n");
            io_disconnect(h);
            return 1;
        }
        if (s == IPC_ERR_UNKNOWN_DEV) {
            fprintf(stderr, "temperature sensor not available on this firmware\n");
            io_disconnect(h);
            return 0;
        }
        if (s != IPC_OK) {
            fprintf(stderr, "read failed: status=%#x\n", s);
            io_disconnect(h);
            return 1;
        }

        printf("[%2d] raw=%4u  %.1f C\n", i, raw, (double)adc_to_celsius(raw));
        usleep(DELAY_US);
    }

    io_disconnect(h);
    return 0;
}
