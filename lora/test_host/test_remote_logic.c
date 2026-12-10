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

/* LiPo voltage -> rough charge %: 0 at the 3.3 V cutoff, 100 at 4.2 V, interpolated, clamped. */
static void test_batt_percent(void)
{
    assert(rm_batt_percent(4250) == 100);
    assert(rm_batt_percent(4200) == 100);
    assert(rm_batt_percent(3840) == 50);
    assert(rm_batt_percent(3760) > 20 && rm_batt_percent(3760) < 35);   /* bench board: 3.76 V */
    assert(rm_batt_percent(3300) == 0);
    assert(rm_batt_percent(3000) == 0);
    for (uint32_t mv = 3300; mv < 4200; mv += 10) assert(rm_batt_percent(mv) <= rm_batt_percent(mv + 10));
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

static void test_settings_valid(void)
{
    rm_settings_t a = { 1, 20, 400 }, b = { 255, 2, 200 }, c = { 255, 22, 1000 };
    assert(rm_settings_valid(&a) && rm_settings_valid(&b) && rm_settings_valid(&c));
}

static void test_settings_out_of_range_ignored(void)
{
    const rm_settings_t bad[] = { { 0, 20, 400 }, { 1, 1, 400 }, { 1, 23, 400 }, { 1, -3, 400 },
                                  { 1, 20, 199 }, { 1, 20, 1001 } };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) assert(!rm_settings_valid(&bad[i]));
}

/* The second button is watched for at least RM_BOTH_WAIT_MS, even with a short double-click window. */
static void test_cmd_for(void)
{
    assert(rm_cmd_for(false, 1) == LR_CMD_CLOSE);
    assert(rm_cmd_for(true, 1) == LR_CMD_OPEN);
    assert(rm_cmd_for(true, 2) == LR_CMD_PARTIAL);
    assert(rm_cmd_for(true, 3) == LR_CMD_PARTIAL);
}

static void test_both_window(void)
{
    assert(rm_both_window_ms(true, 200) == RM_BOTH_WAIT_MS);
    assert(rm_both_window_ms(true, 400) == 400);
    assert(rm_both_window_ms(true, 1000) == 1000);
    assert(rm_both_window_ms(false, 1000) == RM_BOTH_WAIT_MS);
}

static void test_both_pressed(void)
{
    bool late[60] = { 0 };
    for (int i = 50; i < 60; i++) late[i] = true;   /* second button at 250 ms (5 ms samples) */
    assert(rm_both_pressed(late, 60, 3));
    bool blip[60] = { 0 };
    blip[10] = true;                                  /* 5 ms bounce */
    assert(!rm_both_pressed(blip, 60, 3));
    blink_is(RM_NOT_SET_UP, LED_PURPLE, 2, 600, 300);
}

static void test_path_take_first_wins(void)
{
    rm_path_t c = RM_PATH_NONE;
    assert(rm_path_take(&c, RM_PATH_UDP) && c == RM_PATH_UDP);
    assert(!rm_path_take(&c, RM_PATH_LORA) && c == RM_PATH_UDP);
    assert(rm_path_take(&c, RM_PATH_UDP));
}

int main(void)
{
    test_path_take_first_wins();
    test_led_table();
    test_batt_unknown_is_ok();
    test_batt_thresholds();
    test_batt_percent();
    test_presses_single();
    test_presses_double();
    test_presses_bounce_ignored();
    test_settings_valid();
    test_settings_out_of_range_ignored();
    test_both_pressed();
    test_both_window();
    test_cmd_for();
    puts("test_remote_logic OK");
    return 0;
}
