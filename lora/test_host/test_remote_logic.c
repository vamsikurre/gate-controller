#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "remote_logic.h"

static void blink_is(int outcome, led_color_t c, int count, int on, int off)
{
    led_blink_t b = rm_led_for(outcome);
    assert(b.color == c && b.count == count && b.on_ms == on && b.off_ms == off);
}

static void test_led_table(void)
{
    blink_is(LR_RES_MOVING,      LED_G,      1, 150, 150);
    blink_is(LR_RES_OPEN,        LED_G,      2, 150, 150);
    blink_is(LR_RES_CLOSED,      LED_B,      2, 150, 150);
    blink_is(LR_RES_STOPPED,     LED_CYAN,   2, 150, 150);
    blink_is(LR_RES_BUSY,        LED_AMBER,  1, 300, 0);
    blink_is(LR_RES_FAULT,       LED_AMBER,  3, 150, 150);
    blink_is(LR_RES_UNREACHABLE, LED_R,      4, 80, 80);
    blink_is(RM_NO_REPLY,        LED_R,      1, 2000, 0);
    blink_is(RM_BATT_LOW,        LED_PURPLE, 1, 300, 0);
    blink_is(RM_BATT_CUTOFF,     LED_PURPLE, 3, 150, 150);

    const int distinct[] = { LR_RES_MOVING, LR_RES_OPEN, LR_RES_CLOSED, LR_RES_STOPPED,
                             LR_RES_BUSY, LR_RES_FAULT, LR_RES_UNREACHABLE, RM_NO_REPLY };
    for (int i = 0; i < 8; i++) {
        for (int j = i + 1; j < 8; j++) {
            led_blink_t a = rm_led_for(distinct[i]), b = rm_led_for(distinct[j]);
            assert(!(a.color == b.color && a.count == b.count && a.on_ms == b.on_ms));
        }
    }
}

static void test_batt_unknown_is_ok(void)
{
    assert(rm_batt_classify(0) == RM_BATT_OK);
    assert(rm_batt_classify(999) == RM_BATT_OK);
}

static void test_batt_thresholds(void)
{
    assert(rm_batt_classify(1000) == RM_BATT_CUTOFF_STATE);
    assert(rm_batt_classify(3299) == RM_BATT_CUTOFF_STATE);
    assert(rm_batt_classify(3300) == RM_BATT_LOW_STATE);
    assert(rm_batt_classify(3499) == RM_BATT_LOW_STATE);
    assert(rm_batt_classify(3500) == RM_BATT_OK);
    assert(rm_batt_classify(4200) == RM_BATT_OK);
}

/* Build a sample run: segments of (level, count). */
static size_t samples(bool *out, const int *seg, int nseg)
{
    size_t n = 0;
    for (int i = 0; i < nseg; i += 2) {
        for (int k = 0; k < seg[i + 1]; k++) out[n++] = seg[i] != 0;
    }
    return n;
}

static void test_presses_single(void)
{
    bool s[64];
    const int seg[] = { 1, 20, 0, 20 };
    size_t n = samples(s, seg, 4);
    assert(rm_count_presses(s, n, 3) == 1);
}

static void test_presses_double(void)
{
    bool s[64];
    const int seg[] = { 1, 10, 0, 10, 1, 10 };
    size_t n = samples(s, seg, 6);
    assert(rm_count_presses(s, n, 3) == 2);
}

static void test_presses_bounce_ignored(void)
{
    bool s[64];
    const int seg[] = { 1, 10, 0, 1, 1, 10 };
    size_t n = samples(s, seg, 6);
    assert(rm_count_presses(s, n, 3) == 1);
}

int main(void)
{
    test_led_table();
    test_batt_unknown_is_ok();
    test_batt_thresholds();
    test_presses_single();
    test_presses_double();
    test_presses_bounce_ignored();
    puts("test_remote_logic OK");
    return 0;
}
