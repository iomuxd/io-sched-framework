/* temp_monitor — polls an analog temperature sensor and converts the raw ADC
 * reading into degrees Celsius. Demonstrates two things the higher-level
 * examples don't: (1) interpreting the response payload into a physical unit
 * (the library returns raw bytes; unit conversion is the client's job), and
 * (2) handling a device that may not be present (ERR_UNKNOWN_DEV) gracefully.
 *
 * Hardware note: assumes a TMP36-style sensor on DEV_TEMP. The reference
 * firmware only implements LED/CDS/SERVO, so against stock firmware this
 * example reports "device not available" and exits cleanly — which is the
 * point of the error-handling demo. Wire a TMP36 and add DEV_TEMP to
 * firmware/devices.{c,h} to see live readings. */
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include "iosched.h"

#define DEV_TEMP            0x04
#define ITERATIONS          15
#define DELAY_US            500000

/* IPC status codes (see docs/ipc-protocol-spec.md §5.6). */
#define IPC_OK              0x00
#define IPC_ERR_UNKNOWN_DEV 0x10

/* TMP36: 10 mV/°C with a 500 mV offset at 0 °C, read through a 10-bit ADC on a
 * 5 V reference. raw -> volts -> °C. */
static float adc_to_celsius(uint16_t raw) {
    float volts = (float)raw * 5.0f / 1023.0f;
    return (volts - 0.5f) * 100.0f;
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
