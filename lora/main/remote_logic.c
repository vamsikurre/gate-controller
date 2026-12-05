#include "remote_logic.h"

led_blink_t rm_led_for(int outcome)
{
    switch (outcome) {
    case LR_RES_MOVING:      return (led_blink_t){ LED_G,      1, 150, 150 };
    case LR_RES_OPEN:        return (led_blink_t){ LED_G,      2, 150, 150 };
    case LR_RES_CLOSED:      return (led_blink_t){ LED_B,      2, 150, 150 };
    case LR_RES_STOPPED:     return (led_blink_t){ LED_CYAN,   2, 150, 150 };
    case LR_RES_BUSY:        return (led_blink_t){ LED_AMBER,  1, 300, 0 };
    case LR_RES_FAULT:       return (led_blink_t){ LED_AMBER,  3, 150, 150 };
    case LR_RES_UNREACHABLE: return (led_blink_t){ LED_R,      4, 80, 80 };
    case RM_BATT_LOW:        return (led_blink_t){ LED_PURPLE, 1, 300, 0 };
    case RM_BATT_CUTOFF:     return (led_blink_t){ LED_PURPLE, 3, 150, 150 };
    case RM_NOT_SET_UP:      return (led_blink_t){ LED_PURPLE, 2, 600, 300 };
    case RM_NO_REPLY:
    default:                 return (led_blink_t){ LED_R,      1, 2000, 0 };
    }
}

rm_batt_t rm_batt_classify(uint32_t mv)
{
    if (mv < 1000) return RM_BATT_OK;
    if (mv < 3300) return RM_BATT_CUTOFF_STATE;
    if (mv < 3500) return RM_BATT_LOW_STATE;
    return RM_BATT_OK;
}

int rm_count_presses(const bool *pressed, size_t n, size_t debounce)
{
    bool stable = true;     /* the wake press */
    int count = 1;
    size_t run = 0;         /* samples the opposite level has held */
    for (size_t i = 0; i < n; i++) {
        if (pressed[i] == stable) {
            run = 0;
            continue;
        }
        if (++run >= debounce) {
            stable = pressed[i];
            run = 0;
            if (stable) count++;
        }
    }
    return count;
}

bool rm_settings_valid(const rm_settings_t *s)
{
    return s->ver >= 1 && s->tx_dbm >= 2 && s->tx_dbm <= 22 && s->dclick_ms >= 200 && s->dclick_ms <= 1000;
}

uint32_t rm_both_window_ms(bool open_btn, uint32_t dclick_ms)
{
    return open_btn && dclick_ms > RM_BOTH_WAIT_MS ? dclick_ms : RM_BOTH_WAIT_MS;
}

bool rm_both_pressed(const bool *other, size_t n, size_t debounce)
{
    size_t run = 0;
    for (size_t i = 0; i < n; i++) {
        run = other[i] ? run + 1 : 0;
        if (run >= debounce) return true;
    }
    return false;
}
