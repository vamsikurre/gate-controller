#include <assert.h>
#include <stdio.h>
#include <string.h>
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

static void test_format_status_open_reached(void)
{
    char b[96];
    int n = gate_format_status(b, sizeof b, GATE_POS_OPEN, GATE_MOVE_NONE, GATE_RESULT_REACHED, false);
    assert(strcmp(b, "pos=open move=none result=reached busy=0\n") == 0);
    assert(n == (int)strlen(b));
}

static void test_format_status_closing_busy(void)
{
    char b[96];
    gate_format_status(b, sizeof b, GATE_POS_PARTIAL, GATE_MOVE_CLOSING, GATE_RESULT_NONE, true);
    assert(strcmp(b, "pos=partial move=closing result=none busy=1\n") == 0);
}

static void test_format_status_truncates(void)
{
    char b[8];
    int n = gate_format_status(b, sizeof b, GATE_POS_CLOSED, GATE_MOVE_NONE, GATE_RESULT_STOPPED, false);
    assert(n == (int)strlen("pos=closed move=none result=stopped busy=0\n"));
    assert(strlen(b) == 7);
}

static void test_last_end_consumed_while_firmware_moves(void)
{
    /* our own move from CLOSED, stopped mid-travel: no phantom external move after */
    gate_position_t e = GATE_POS_CLOSED;
    e = gate_track_last_end(e, GATE_POS_PARTIAL, GATE_MOVE_OPENING, true);
    assert(e == GATE_POS_PARTIAL);
    e = gate_track_last_end(e, GATE_POS_PARTIAL, GATE_MOVE_NONE, false);   /* stopped, idle */
    assert(gate_external_move(e, GATE_POS_PARTIAL, 5000, GATE_MOVE_NONE, false) == GATE_MOVE_NONE);
}

static void test_last_end_rearmed_at_an_end(void)
{
    gate_position_t e = GATE_POS_PARTIAL;
    e = gate_track_last_end(e, GATE_POS_OPEN, GATE_MOVE_NONE, false);
    assert(e == GATE_POS_OPEN);
    e = gate_track_last_end(e, GATE_POS_PARTIAL, GATE_MOVE_NONE, false);  /* external departure */
    assert(e == GATE_POS_OPEN);
}

static void test_reported_move_partial_wait_is_opening(void)
{
    assert(gate_reported_move(GATE_MOVE_NONE, GATE_STATE_PARTIAL_WAIT) == GATE_MOVE_OPENING);
    assert(gate_reported_move(GATE_MOVE_NONE, GATE_STATE_IDLE) == GATE_MOVE_NONE);
    assert(gate_reported_move(GATE_MOVE_CLOSING, GATE_STATE_PULSING) == GATE_MOVE_CLOSING);
}

int main(void)
{
    test_external_move_from_closed();
    test_external_move_from_open();
    test_external_move_needs_debounce();
    test_external_move_ignored_when_tracking();
    test_external_move_ignored_when_busy();
    test_external_move_unknown_start();
    test_format_status_open_reached();
    test_format_status_closing_busy();
    test_format_status_truncates();
    test_last_end_consumed_while_firmware_moves();
    test_last_end_rearmed_at_an_end();
    test_reported_move_partial_wait_is_opening();
    puts("OK");
    return 0;
}
