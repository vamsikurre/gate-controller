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
