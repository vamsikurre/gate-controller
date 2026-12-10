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

int rm_batt_percent(uint32_t mv)
{
    static const uint16_t curve[][2] = {   /* mV, % */
        { 3300, 0 }, { 3610, 5 }, { 3690, 10 }, { 3730, 20 }, { 3770, 30 }, { 3800, 40 },
        { 3840, 50 }, { 3870, 60 }, { 3950, 70 }, { 4020, 80 }, { 4110, 90 }, { 4200, 100 },
    };
    const size_t n = sizeof curve / sizeof curve[0];
    if (mv <= curve[0][0]) return 0;
    for (size_t i = 1; i < n; i++) {
        if (mv <= curve[i][0]) {
            uint32_t x0 = curve[i - 1][0], x1 = curve[i][0], y0 = curve[i - 1][1], y1 = curve[i][1];
            return (int)(y0 + (y1 - y0) * (mv - x0) / (x1 - x0));
        }
    }
    return 100;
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

lr_cmd_t rm_cmd_for(bool open_btn, int presses)
{
    return !open_btn ? LR_CMD_CLOSE : presses >= 2 ? LR_CMD_PARTIAL : LR_CMD_OPEN;
}

bool rm_path_take(rm_path_t *chosen, rm_path_t from)
{
    if (*chosen == RM_PATH_NONE) *chosen = from;
    return *chosen == from;
}
