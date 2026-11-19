/* led.h — remote's RGB LED (common cathode, GPIO high = on). */
#pragma once

#include "remote_logic.h"

void led_init(void);
void led_set(led_color_t c);     /* solid colour, LED_OFF to turn off */
void led_play(led_blink_t b);    /* blocking */
void led_off(void);
