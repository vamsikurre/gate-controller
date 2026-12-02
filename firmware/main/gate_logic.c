#include <stdio.h>
#include "gate_logic.h"

gate_movement_t gate_external_move(gate_position_t last_end, gate_position_t raw,
                                   uint32_t partial_ms, gate_movement_t tracking, bool busy)
{
    if (raw != GATE_POS_PARTIAL || partial_ms < EXT_MOVE_DEBOUNCE_MS ||
        tracking != GATE_MOVE_NONE || busy) {
        return GATE_MOVE_NONE;
    }
    if (last_end == GATE_POS_CLOSED) return GATE_MOVE_OPENING;
    if (last_end == GATE_POS_OPEN)   return GATE_MOVE_CLOSING;
    return GATE_MOVE_NONE;
}

int gate_format_status(char *buf, size_t n, gate_position_t pos, gate_movement_t mv,
                       gate_move_result_t res, bool busy)
{
    static const char *const pos_s[] = { "unknown", "open", "closed", "partial" };
    static const char *const mv_s[]  = { "none", "opening", "closing" };
    static const char *const res_s[] = { "none", "reached", "stopped", "timeout", "obstructed" };
    return snprintf(buf, n, "pos=%s move=%s result=%s busy=%d\n",
                    pos_s[pos], mv_s[mv], res_s[res], busy ? 1 : 0);
}

gate_position_t gate_track_last_end(gate_position_t last_end, gate_position_t raw,
                                    gate_movement_t tracking, bool busy)
{
    if (tracking != GATE_MOVE_NONE || busy) return GATE_POS_PARTIAL;
    if (raw == GATE_POS_OPEN || raw == GATE_POS_CLOSED) return raw;
    return last_end;
}

gate_movement_t gate_reported_move(gate_movement_t tracking, gate_state_t state)
{
    if (tracking == GATE_MOVE_NONE && state == GATE_STATE_PARTIAL_WAIT) return GATE_MOVE_OPENING;
    return tracking;
}

bool autoclose_in_window(int now_min, int start_min, int end_min)
{
    if (start_min == end_min) return true;
    if (start_min < end_min) return now_min >= start_min && now_min < end_min;
    return now_min >= start_min || now_min < end_min;     /* crosses midnight */
}

bool autoclose_step(autoclose_state_t *st, const autoclose_cfg_t *cfg, int now_min,
                    gate_position_t pos, bool still, uint32_t tick_s)
{
    if (pos == GATE_POS_CLOSED) {           /* closed: spell over */
        st->open_s = 0;
        st->tries = 0;
        return false;
    }
    if (!still || pos == GATE_POS_UNKNOWN) {   /* in use, or both switches on (fault) */
        st->open_s = 0;
        return false;
    }
    st->open_s += tick_s;
    if (!cfg->enabled || now_min < 0) return false;
    if (!autoclose_in_window(now_min, cfg->start_min, cfg->end_min)) {
        st->tries = 0;                      /* fresh tries next window */
        return false;
    }
    if (st->open_s >= (uint32_t)cfg->delay_min * 60 && st->tries < AUTOCLOSE_MAX_TRIES) {
        st->tries++;
        st->open_s = 0;
        return true;
    }
    return false;
}
