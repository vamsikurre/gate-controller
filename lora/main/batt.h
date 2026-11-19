/* batt.h — LiPo voltage through the 220k/220k divider on D3. */
#pragma once

#include <stdint.h>

uint32_t batt_mv(void);   /* battery mV (divider x2), median of 5; ~0 if no divider fitted */
