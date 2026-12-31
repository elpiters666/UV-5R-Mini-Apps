// SOFT TNC by OK1CDJ, https://github.com/ok1cdj/UV-5R-Mini-TNC (licence and credits: LICENSE.md)
// The phone's side of SOFT TNC: one Bluetooth LE link with the KISS service of https://github.com/hessu/aprs-specs (BLE-KISS-API.md),
// bytes in and bytes out. Nothing here waits but BLE_Stop.
#ifndef SOFTTNC_BLE_H
#define SOFTTNC_BLE_H

#include <stdbool.h>
#include <stdint.h>

bool     BLE_Start(void);                // takes the scratch RAM; false: no Bluetooth, or another app has it
void     BLE_Stop(void);                 // up to 250 ms, so that the phone hears of it
void     BLE_Tick(bool hold);            // hold: answers to the phone go out, the stream waits
bool     BLE_Listening(void);            // a phone is connected and wants the frames
bool     BLE_Put(const uint8_t *d, unsigned n);   // a whole KISS frame, or nothing of it if there is no room (counted) or nobody listens
unsigned BLE_Get(uint8_t *d, unsigned most);      // what the phone wrote
bool     BLE_Broken(void);               // true once after bytes of the phone were lost, or a new link: what was under way is not whole
bool     BLE_Ask(unsigned ms, unsigned latency);  // the connection interval wanted, 15 to 1500 ms, and the events we may skip; false: not possible
unsigned BLE_Interval(void);             // the link's, ms; 0: no link
unsigned BLE_Latency(void);
uint32_t BLE_Dropped(void);              // frames without room, and pieces of the phone's that were lost

#endif
