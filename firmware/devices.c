#include <Arduino.h>

#include "devices.h"

/* LED — simple digital output on LED_PIN. */
void dev_led_init(void) {
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, LOW);
}

void dev_led_write(uint16_t on) {
    digitalWrite(LED_PIN, on ? HIGH : LOW);
}

/* CDS photoresistor — analog input. analogRead() returns a 10-bit value
 * (0–1023); the analog pins default to input, so no explicit pinMode is
 * required, but we keep an init hook for symmetry and future setup. */
void dev_cds_init(void) {
    pinMode(CDS_PIN, INPUT);
}

uint16_t dev_cds_read(void) {
    return (uint16_t)analogRead(CDS_PIN);
}
