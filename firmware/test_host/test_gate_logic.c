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

static void test_autoclose_window(void)
{
    assert(autoclose_in_window(23 * 60, 22 * 60, 6 * 60));      /* crosses midnight */
    assert(autoclose_in_window(2 * 60, 22 * 60, 6 * 60));
    assert(!autoclose_in_window(6 * 60, 22 * 60, 6 * 60));      /* end is exclusive */
    assert(!autoclose_in_window(12 * 60, 22 * 60, 6 * 60));
    assert(autoclose_in_window(13 * 60, 9 * 60, 17 * 60));      /* same day */
    assert(!autoclose_in_window(8 * 60, 9 * 60, 17 * 60));
    assert(autoclose_in_window(0, 300, 300));                   /* start == end: all day */
}

static const autoclose_cfg_t AC = { true, 22 * 60, 6 * 60, 5 };

/* Run n ticks of 5 s; returns how many closes were asked for. */
static int ac_run(autoclose_state_t *st, const autoclose_cfg_t *c, int now, gate_position_t pos,
                  bool still, int n)
{
    int closes = 0;
    for (int i = 0; i < n; i++) closes += autoclose_step(st, c, now, pos, still, 5);
    return closes;
}

static void test_autoclose_after_delay(void)
{
    autoclose_state_t st = {0};
    assert(ac_run(&st, &AC, 23 * 60, GATE_POS_OPEN, true, 59) == 0);   /* 4m55s */
    assert(autoclose_step(&st, &AC, 23 * 60, GATE_POS_OPEN, true, 5)); /* 5m */
    assert(st.tries == 1 && st.open_s == 0);
}

static void test_autoclose_partial_counts(void)
{
    autoclose_state_t st = {0};
    assert(ac_run(&st, &AC, 23 * 60, GATE_POS_PARTIAL, true, 60) == 1);
}

static void test_autoclose_not_in_daytime_but_counts(void)
{
    autoclose_state_t st = {0};
    assert(ac_run(&st, &AC, 21 * 60, GATE_POS_OPEN, true, 200) == 0);
    /* left open all evening: closes as soon as the window opens */
    assert(autoclose_step(&st, &AC, 22 * 60, GATE_POS_OPEN, true, 5));
}

static void test_autoclose_movement_restarts(void)
{
    autoclose_state_t st = {0};
    ac_run(&st, &AC, 23 * 60, GATE_POS_OPEN, true, 50);
    autoclose_step(&st, &AC, 23 * 60, GATE_POS_PARTIAL, false, 5);     /* someone moved it */
    assert(st.open_s == 0);
    assert(ac_run(&st, &AC, 23 * 60, GATE_POS_OPEN, true, 59) == 0);
}

static void test_autoclose_closed_resets(void)
{
    autoclose_state_t st = { 200, 2 };
    assert(!autoclose_step(&st, &AC, 23 * 60, GATE_POS_CLOSED, true, 5));
    assert(st.open_s == 0 && st.tries == 0);
}

static void test_autoclose_gives_up(void)
{
    autoclose_state_t st = {0};
    /* obstruction keeps reversing it open: three tries, then it stays open */
    assert(ac_run(&st, &AC, 23 * 60, GATE_POS_OPEN, true, 60 * 10) == AUTOCLOSE_MAX_TRIES);
    /* next night it tries again */
    ac_run(&st, &AC, 12 * 60, GATE_POS_OPEN, true, 1);
    assert(ac_run(&st, &AC, 23 * 60, GATE_POS_OPEN, true, 1) == 1);
}

static void test_autoclose_off_or_no_clock(void)
{
    autoclose_cfg_t off = AC;
    off.enabled = false;
    autoclose_state_t st = {0};
    assert(ac_run(&st, &off, 23 * 60, GATE_POS_OPEN, true, 200) == 0);
    st = (autoclose_state_t){0};
    assert(ac_run(&st, &AC, -1, GATE_POS_OPEN, true, 200) == 0);
}

static void test_autoclose_unknown_position(void)
{
    autoclose_state_t st = {0};
    assert(ac_run(&st, &AC, 23 * 60, GATE_POS_UNKNOWN, true, 200) == 0);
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
    test_autoclose_window();
    test_autoclose_after_delay();
    test_autoclose_partial_counts();
    test_autoclose_not_in_daytime_but_counts();
    test_autoclose_movement_restarts();
    test_autoclose_closed_resets();
    test_autoclose_gives_up();
    test_autoclose_off_or_no_clock();
    test_autoclose_unknown_position();
    puts("OK");
    return 0;
}
