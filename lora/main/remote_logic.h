/*
 * remote_logic.h — remote decisions, pure C (host-tested in lora/test_host).
 * LED patterns, battery thresholds, and counting OPEN presses for double-click.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "proto.h"

/* Colour bits: R=1, G=2, B=4; mixes for amber, cyan, purple. */
typedef enum {
    LED_OFF = 0, LED_R = 1, LED_G = 2, LED_B = 4,
    LED_AMBER = 3, LED_CYAN = 6, LED_PURPLE = 5,
} led_color_t;

typedef struct {
    led_color_t color;
    uint8_t     count;
    uint16_t    on_ms, off_ms;
} led_blink_t;

/* Outcomes that exist only on the remote, outside lr_result_t's range. */
#define RM_NO_REPLY    100   /* relay never answered                     */
#define RM_BATT_LOW    101   /* appended after any other pattern         */
#define RM_BATT_CUTOFF 102   /* battery too low to transmit              */
#define RM_NOT_SET_UP  103   /* no id/key stored: pair it from the relay */

/* Blink pattern for an lr_result_t or RM_* outcome (spec LED table). */
led_blink_t rm_led_for(int outcome);

typedef enum { RM_BATT_OK, RM_BATT_LOW_STATE, RM_BATT_CUTOFF_STATE } rm_batt_t;

/* < 1000 mV: no divider fitted / unreadable -> OK (never lock the remote out).
 * < 3300 mV: CUTOFF. < 3500 mV: LOW. Else OK. */
rm_batt_t rm_batt_classify(uint32_t mv);

/* Rough LiPo charge 0..100 % from a press-time reading: 0 at the 3.3 V cutoff, 100 at 4.2 V,
 * along a typical LiPo discharge curve (flat around 3.7-3.9 V, so the middle is coarse). */
int rm_batt_percent(uint32_t mv);

/* Presses in a sampled button trace (true = pressed). The trace starts with the
 * wake press already held, which counts as press 1. A level change counts only
 * once it holds for >= debounce samples. */
int rm_count_presses(const bool *pressed, size_t n, size_t debounce);

/* Per-remote settings delivered by the relay (in its replies) and stored on the remote. */
typedef struct {
    uint8_t  ver;          /* 1..255; 0 = never set */
    int8_t   tx_dbm;       /* 2..22 */
    uint16_t dclick_ms;    /* 200..1000: OPEN double-click window */
} rm_settings_t;

#define RM_SETTINGS_DEFAULT { 0, 20, 400 }    /* LORA_POWER_DBM, DOUBLE_CLICK_MS */

bool rm_settings_valid(const rm_settings_t *s);   /* ver 1..255, tx 2..22, dclick 200..1000 */

/* Both-buttons press: true once `other` (the button that did not wake us) is held
 * for >= debounce consecutive samples anywhere in the window. */
bool rm_both_pressed(const bool *other, size_t n, size_t debounce);

#define RM_BOTH_WAIT_MS 300   /* how long after a wake to watch for the second button, at least */
/* How long to sample after a button wake: the double-click window after OPEN, never shorter
 * than RM_BOTH_WAIT_MS, so a both-buttons press is caught even with a short window. */
uint32_t rm_both_window_ms(bool open_btn, uint32_t dclick_ms);

/* The gate command for a press: CLOSE button = CLOSE, OPEN twice or more = PARTIAL, else OPEN. */
lr_cmd_t rm_cmd_for(bool open_btn, int presses);

typedef enum { RM_PATH_NONE, RM_PATH_LORA, RM_PATH_UDP } rm_path_t;
/* First valid NONCE picks the path: true if `from` is (now) the chosen path, false if the other one won. */
bool rm_path_take(rm_path_t *chosen, rm_path_t from);
