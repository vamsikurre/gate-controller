#include <assert.h>
#include <stdio.h>
#include "gate_logic.h"

static void test_external_move_from_closed(void)
{
    assert(gate_external_move(GATE_POS_CLOSED, GATE_POS_PARTIAL, 300, GATE_MOVE_NONE, false) == GATE_MOVE_OPENING);
}

static void test_external_move_from_open(void)
{
    assert(gate_external_move(GATE_POS_OPEN, GATE_POS_PARTIAL, 300, GATE_MOVE_NONE, false) == GATE_MOVE_CLOSING);
}

static void test_external_move_needs_debounce(void)
{
    assert(gate_external_move(GATE_POS_OPEN, GATE_POS_PARTIAL, 299, GATE_MOVE_NONE, false) == GATE_MOVE_NONE);
}

static void test_external_move_ignored_when_tracking(void)
{
    assert(gate_external_move(GATE_POS_OPEN, GATE_POS_PARTIAL, 1000, GATE_MOVE_CLOSING, false) == GATE_MOVE_NONE);
}

static void test_external_move_ignored_when_busy(void)
{
    assert(gate_external_move(GATE_POS_CLOSED, GATE_POS_PARTIAL, 1000, GATE_MOVE_NONE, true) == GATE_MOVE_NONE);
}

static void test_external_move_unknown_start(void)
{
    assert(gate_external_move(GATE_POS_UNKNOWN, GATE_POS_PARTIAL, 1000, GATE_MOVE_NONE, false) == GATE_MOVE_NONE);
    assert(gate_external_move(GATE_POS_PARTIAL, GATE_POS_PARTIAL, 1000, GATE_MOVE_NONE, false) == GATE_MOVE_NONE);
}

int main(void)
{
    test_external_move_from_closed();
    test_external_move_from_open();
    test_external_move_needs_debounce();
    test_external_move_ignored_when_tracking();
    test_external_move_ignored_when_busy();
    test_external_move_unknown_start();
    puts("OK");
    return 0;
}
