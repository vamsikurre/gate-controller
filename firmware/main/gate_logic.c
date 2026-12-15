#include <stdio.h>
#include "gate_logic.h"

int gate_format_status(char *buf, size_t n, gate_position_t pos, gate_movement_t mv,
                       gate_move_result_t res, bool busy)
{
    static const char *const pos_s[] = { "unknown", "open", "closed", "partial" };
    static const char *const mv_s[]  = { "none", "opening", "closing" };
    static const char *const res_s[] = { "none", "reached", "stopped", "timeout", "obstructed" };
    return snprintf(buf, n, "pos=%s move=%s result=%s busy=%d\n",
                    pos_s[pos], mv_s[mv], res_s[res], busy ? 1 : 0);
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

uint16_t autoclose_delay(const autoclose_cfg_t *cfg, int now_min)
{
    return autoclose_in_window(now_min, cfg->start_min, cfg->end_min) ? cfg->delay_min
                                                                        : cfg->day_delay_min;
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
    uint16_t delay = autoclose_delay(cfg, now_min);
    if (delay == 0) {
        st->tries = 0;                      /* fresh tries next window */
        return false;
    }
    if (st->open_s >= (uint32_t)delay * 60 && st->tries < AUTOCLOSE_MAX_TRIES) {
        st->tries++;
        st->open_s = 0;
        return true;
    }
    return false;
}

bool close_watch_step(close_watch_t *w, int level, bool latched_closed, bool idle,
                      uint32_t dt_ms)
{
    if (level == w->level) {
        w->pend_ms = 0;
        if (w->stable_ms < CLOSE_WATCH_SETTLE_MS) {
            w->stable_ms += dt_ms;
            /* let go on arrival and stayed free while closed: it overshoots */
            if (w->stable_ms >= CLOSE_WATCH_SETTLE_MS && w->short_low && level == 1 &&
                latched_closed && idle) {
                w->overshoots = true;
            }
        }
        return false;
    }
    /* Judge the edge by the state at its first sample: while it debounces, the gate's
     * own arrival on the switch latches Closed and ends the move. */
    if (w->pend_ms == 0) {
        w->pend_moved = latched_closed && idle && w->stable_ms >= CLOSE_WATCH_SETTLE_MS;
        w->pend_short = w->level == 0 && level == 1 && latched_closed && idle &&
                        w->stable_ms < CLOSE_WATCH_SETTLE_MS;
    }
    w->pend_ms += dt_ms;
    if (w->pend_ms < CLOSE_WATCH_DEBOUNCE_MS) return false;
    bool moved = w->pend_moved;
    w->short_low = w->pend_short;
    w->level = level;
    w->stable_ms = w->pend_ms;
    w->pend_ms = 0;
    return moved;
}

bool close_timeout_means_shut(bool overshoots, bool switch_changed, int level, bool pos_unknown)
{
    /* pos_unknown: "partial" only because we restarted; a seen mid-way stop is real */
    return overshoots && !switch_changed && level == 1 && pos_unknown;
}
