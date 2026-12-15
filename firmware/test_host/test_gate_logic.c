#include <stddef.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gate_logic.h"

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

static void test_autoclose_day_delay(void)
{
    autoclose_cfg_t c = AC;
    c.day_delay_min = 15;
    autoclose_state_t st = {0};
    assert(autoclose_delay(&c, 12 * 60) == 15 && autoclose_delay(&c, 23 * 60) == 5);
    assert(ac_run(&st, &c, 12 * 60, GATE_POS_OPEN, true, 179) == 0);   /* 14m55s by day */
    assert(autoclose_step(&st, &c, 12 * 60, GATE_POS_OPEN, true, 5));   /* 15m */
    st = (autoclose_state_t){0};
    assert(ac_run(&st, &c, 23 * 60, GATE_POS_OPEN, true, 60) == 1);     /* 5m by night */
    /* the stored blob from before day_delay_min existed is this long */
    assert(offsetof(autoclose_cfg_t, day_delay_min) == 8);
}

static void test_autoclose_unknown_position(void)
{
    autoclose_state_t st = {0};
    assert(ac_run(&st, &AC, 23 * 60, GATE_POS_UNKNOWN, true, 200) == 0);
}

/* Feed one level for ms milliseconds in 10 ms polls; returns how many moves were seen. */
static int cw_run(close_watch_t *w, int level, bool closed, bool idle, int ms)
{
    int moves = 0;
    for (int t = 0; t < ms; t += 10) moves += close_watch_step(w, level, closed, idle, 10);
    return moves;
}

static void test_close_watch_front_overshoot(void)
{
    close_watch_t w = { .level = 1 };
    cw_run(&w, 1, false, true, 5000);              /* partly open, switch free */
    assert(cw_run(&w, 0, false, true, 500) == 0);  /* arrives: magnet passes ... */
    assert(cw_run(&w, 1, true, true, 500) == 0);   /* ... overshoot frees it: no move */
    assert(cw_run(&w, 1, true, true, 60000) == 0); /* rests shut */
    assert(cw_run(&w, 0, true, true, 500) == 1);   /* button: rolls back past magnet */
}

static void test_close_watch_back_held(void)
{
    close_watch_t w = { .level = 0 };
    assert(cw_run(&w, 0, true, true, 60000) == 0); /* rests shut, switch held */
    assert(cw_run(&w, 1, true, true, 100) == 1);   /* button: leaves the switch */
}

static void test_close_watch_ignores(void)
{
    close_watch_t w = { .level = 1 };
    cw_run(&w, 1, true, true, 60000);
    assert(cw_run(&w, 0, true, true, 20) == 0);    /* 20 ms glitch */
    assert(cw_run(&w, 1, true, true, 3000) == 0);
    assert(cw_run(&w, 0, true, false, 500) == 0);  /* our own command moving it */
    cw_run(&w, 1, true, true, 3000);
    assert(cw_run(&w, 0, false, true, 500) == 0);  /* already known open */
}

static void test_close_watch_our_close_arrives(void)
{
    /* our CLOSE: the first sample on the magnet still reads moving; the latch then
     * goes Closed and the move ends inside the debounce. Not a move by the button. */
    close_watch_t w = { .level = 1 };
    cw_run(&w, 1, false, false, 9000);
    assert(close_watch_step(&w, 0, false, false, 10) == 0);
    assert(cw_run(&w, 0, true, true, 400) == 0);
    assert(cw_run(&w, 1, true, true, 500) == 0);   /* overshoot */
}

static void test_close_watch_learns_overshoot(void)
{
    close_watch_t w = { .level = 1 };
    cw_run(&w, 1, false, false, 9000);              /* our CLOSE travelling */
    close_watch_step(&w, 0, false, false, 10);       /* arrives on the magnet */
    cw_run(&w, 0, true, true, 400);
    cw_run(&w, 1, true, true, 1000);                 /* lets go: not yet sure */
    assert(!w.overshoots);
    cw_run(&w, 1, true, true, 1500);                 /* stays free while shut */
    assert(w.overshoots);
}

static void test_close_watch_no_overshoot(void)
{
    close_watch_t w = { .level = 1 };
    cw_run(&w, 1, false, false, 9000);
    close_watch_step(&w, 0, false, false, 10);
    cw_run(&w, 0, true, true, 60000);                /* back gate: stays held */
    assert(!w.overshoots);
    /* flutter on arrival, then held again: not an overshoot either */
    w = (close_watch_t){ .level = 1 };
    cw_run(&w, 1, false, false, 9000);
    close_watch_step(&w, 0, false, false, 10);
    cw_run(&w, 0, true, true, 200);
    cw_run(&w, 1, true, true, 100);
    cw_run(&w, 0, true, true, 60000);
    assert(!w.overshoots);
}

static void test_close_timeout_means_shut(void)
{
    assert(close_timeout_means_shut(true, false, 1, true));
    assert(!close_timeout_means_shut(false, false, 1, true));  /* back gate: real failure */
    assert(!close_timeout_means_shut(true, true, 1, true));    /* it moved past the magnet */
    assert(!close_timeout_means_shut(true, false, 0, true));   /* sitting on the magnet */
    assert(!close_timeout_means_shut(true, false, 1, false));  /* seen stopping mid-way */
}

int main(void)
{
    test_format_status_open_reached();
    test_format_status_closing_busy();
    test_format_status_truncates();
    test_reported_move_partial_wait_is_opening();
    test_autoclose_window();
    test_autoclose_after_delay();
    test_autoclose_partial_counts();
    test_autoclose_not_in_daytime_but_counts();
    test_autoclose_movement_restarts();
    test_autoclose_closed_resets();
    test_autoclose_gives_up();
    test_autoclose_off_or_no_clock();
    test_autoclose_day_delay();
    test_autoclose_unknown_position();
    test_close_watch_front_overshoot();
    test_close_watch_back_held();
    test_close_watch_ignores();
    test_close_watch_our_close_arrives();
    test_close_watch_learns_overshoot();
    test_close_watch_no_overshoot();
    test_close_timeout_means_shut();
    puts("OK");
    return 0;
}
