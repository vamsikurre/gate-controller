/* radio.h — SX1262 behind a small C API (RadioLib inside radio.cpp). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool  radio_init(void);                                       /* begin + board.h LoRa settings, then RX */
bool  radio_send(const uint8_t *buf, size_t len);             /* blocking TX, back to RX */
int   radio_recv(uint8_t *buf, size_t cap, uint32_t timeout_ms); /* bytes, 0 on timeout/CRC error */
void  radio_sleep(void);                                      /* SX1262 sleep before deep sleep */
int   radio_dio1_gpio(void);                                  /* for light-sleep wake */
float radio_rssi(void);                                       /* of the last received packet */
float radio_snr(void);                                        /* of the last received packet */
bool  radio_set_power(int dbm);                               /* TX power, after radio_init */

#ifdef __cplusplus
}
#endif
