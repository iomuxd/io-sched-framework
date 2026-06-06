#ifndef DEVICES_H
#define DEVICES_H

#include <stdint.h>

/* Hardware abstraction for the digital/analog peripherals.
 *
 * C/C++ boundary: the Arduino AVR core implements pinMode/digitalWrite/
 * analogRead in C, so the LED and CDS devices live here in pure C and can be
 * unit-reasoned without the Arduino C++ toolchain. The servo uses the Servo
 * C++ class and is therefore driven from the .ino sketch, not from this file. */

#ifdef __cplusplus
extern "C" {
#endif

/* Device IDs — mirror common/include/iosched/protocol.h and the daemon. */
#define DEV_LED    0x01
#define DEV_CDS    0x02
#define DEV_SERVO  0x03

/* Pin assignments. Matched to board A's physical wiring (servo D9, an LED on
 * D8); CDS reads A0 (floats if no photoresistor on this board — fine, the v1
 * baseline only needs a valid round-trip to measure scheduling). */
#define LED_PIN    8
#define CDS_PIN    A0
#define SERVO_PIN  9

/* LED: digital output. */
void     dev_led_init(void);
void     dev_led_write(uint16_t on);   /* nonzero = HIGH, 0 = LOW */

/* CDS photoresistor: 10-bit analog input (0–1023). */
void     dev_cds_init(void);
uint16_t dev_cds_read(void);

#ifdef __cplusplus
}
#endif

#endif /* DEVICES_H */
