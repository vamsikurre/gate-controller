/*
 * remote_main.c — handheld remote. One button press = one pass, then deep sleep.
 *
 *   wake on OPEN/CLOSE -> (OPEN: count presses for 400 ms, double = partial)
 *   -> battery check -> (both held 3 s: stay awake for flashing) -> read gate switch
 *   -> HELLO(challenge) on LoRa and, once joined, UDP -> first NONCE picks the path
 *   -> CMD signed over the nonce -> ACK, on that path only
 *   -> while moving: wait for FINAL, and a new press sends a new command (stop)
 *   -> a newer Wi-Fi network list follows the reply in NETS parts: collect and save it
 *   -> LED -> low-battery blink -> deep sleep
 */
#include "sdkconfig.h"
#if CONFIG_LORA_ROLE_REMOTE   /* relay builds have no remote id */

#include <string.h>
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "batt.h"
#include "board.h"
#include "led.h"
#include "proto.h"
#include "radio.h"
#include "remote_logic.h"
#include "remote_net.h"
#include "remote_setup.h"
#include "nvs.h"
#include "esp_app_desc.h"
#include "web_util.h"
#include "nvs_flash.h"

static const char *TAG = "remote";

/* This remote's id and key, from the setup page (remote_setup.c); not set up = never transmit. */
static uint8_t s_rid;
static uint8_t s_key[LR_KEY_LEN];
#define RID s_rid
#define KEY s_key
#define SAMPLE_MS 5
#define STUCK_WAKE_S 60

/* Settings the relay delivered in an earlier reply (TX power, double-click window). */
static rm_settings_t s_set = RM_SETTINGS_DEFAULT;
/* Wi-Fi networks and relay address the relay delivered (n = 0: never use Wi-Fi). */
static rn_list_t s_nets;
static rm_path_t s_path;          /* this exchange's path, picked by the first NONCE */
static bool s_radio_off;          /* SX1262 asleep because UDP won */
static uint8_t s_cmd[LR_MAX_PKT]; /* this exchange's CMD, resent as the UDP keepalive */
static size_t s_cmd_len;
static rn_asm_t s_asm;            /* a list on its way for this press */
static bool s_asm_on;

static void settings_load(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READONLY, &h) != ESP_OK) return;
    rm_settings_t got;
    size_t len = sizeof got;
    if (nvs_get_blob(h, "set", &got, &len) == ESP_OK && len == sizeof got && rm_settings_valid(&got)) s_set = got;
    len = sizeof s_nets;
    if (nvs_get_blob(h, "nets", &s_nets, &len) != ESP_OK || len != sizeof s_nets || s_nets.n > RN_MAX)
        memset(&s_nets, 0, sizeof s_nets);
    nvs_close(h);
}

/* A verified reply may carry newer settings: keep them for the next press. */
static void settings_take(const lr_msg_t *r)
{
    if (r->sver == 0 || r->sver == s_set.ver) return;
    rm_settings_t got = { r->sver, r->s_tx_dbm, r->s_dclick_ms };
    if (!rm_settings_valid(&got)) {
        ESP_LOGW(TAG, "ignored out-of-range settings v%u", r->sver);
        return;
    }
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "set", &got, sizeof got) == ESP_OK && nvs_commit(h) == ESP_OK) {
        ESP_LOGI(TAG, "settings v%u saved: %d dBm, double-click %u ms", got.ver, got.tx_dbm, got.dclick_ms);
        s_set = got;
    }
    nvs_close(h);
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static bool pressed(int pin)
{
    return gpio_get_level(pin) == 0;
}

static void buttons_init(void)
{
    rtc_gpio_deinit(PIN_BTN_OPEN);
    rtc_gpio_deinit(PIN_BTN_CLOSE);
    gpio_config_t conf = {
        .pin_bit_mask = (1ULL << PIN_BTN_OPEN) | (1ULL << PIN_BTN_CLOSE),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&conf);
}

/* Pull-up only while reading, so the switch draws nothing the rest of the time. */
static lr_gate_t read_gate(void)
{
    gpio_reset_pin(PIN_GATE_SEL);
    gpio_set_direction(PIN_GATE_SEL, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PIN_GATE_SEL, GPIO_PULLUP_ONLY);
    vTaskDelay(pdMS_TO_TICKS(2));
    int level = gpio_get_level(PIN_GATE_SEL);
    gpio_set_pull_mode(PIN_GATE_SEL, GPIO_FLOATING);
    return level == 0 ? LR_GATE_FRONT : LR_GATE_BACK;
}

/* SX1262 control pins are held through deep sleep (NSS high keeps it asleep,
 * RXEN low keeps the LNA off); released here before the radio is used. */
static void radio_pins_release(void)
{
    gpio_hold_dis(PIN_LORA_NSS);
    gpio_hold_dis(PIN_LORA_RXEN);
    gpio_deep_sleep_hold_dis();
}

static void radio_pins_hold(void)
{
    gpio_set_direction(PIN_LORA_NSS, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_LORA_NSS, 1);
    gpio_set_direction(PIN_LORA_RXEN, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_LORA_RXEN, 0);
    gpio_hold_en(PIN_LORA_NSS);
    gpio_hold_en(PIN_LORA_RXEN);
    gpio_deep_sleep_hold_en();
}

static void go_to_sleep(void)
{
    rnet_stop();
    radio_sleep();
    led_off();
    for (int i = 0; i < 300 && (pressed(PIN_BTN_OPEN) || pressed(PIN_BTN_CLOSE)); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    /* A button still held (stuck, or pressed in a pocket) would wake us at once,
     * over and over: wake only on the free button, plus a timer to re-check. */
    uint64_t mask = 0;
    const int pins[] = { PIN_BTN_OPEN, PIN_BTN_CLOSE };
    for (int i = 0; i < 2; i++) {
        bool held = pressed(pins[i]);
        rtc_gpio_init(pins[i]);
        rtc_gpio_set_direction(pins[i], RTC_GPIO_MODE_INPUT_ONLY);
        rtc_gpio_pullup_en(pins[i]);
        rtc_gpio_pulldown_dis(pins[i]);
        if (!held) mask |= 1ULL << pins[i];
    }
    if (mask != ((1ULL << PIN_BTN_OPEN) | (1ULL << PIN_BTN_CLOSE))) {
        ESP_LOGW(TAG, "button held: timer wake in %d s", STUCK_WAKE_S);
        esp_sleep_enable_timer_wakeup((uint64_t)STUCK_WAKE_S * 1000000);
    }
    if (mask) esp_sleep_enable_ext1_wakeup(mask, ESP_EXT1_WAKEUP_ANY_LOW);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);   /* keep the pull-ups */
    radio_pins_hold();
    ESP_LOGI(TAG, "deep sleep");
    esp_deep_sleep_start();
}

/* A verified NETS part for the list this press expects; save the list once complete. */
static void nets_take(const uint8_t *buf, int n)
{
    static rn_list_t got;
    lr_nets_t p;
    if (!s_asm_on || lr_nets_decode(buf, n, KEY, &p) != LR_OK || !rn_asm_add(&s_asm, &p, KEY, &got)) return;
    s_asm_on = false;
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, "nhint");                      /* hints are per list index */
    if (nvs_set_blob(h, "nets", &got, sizeof got) == ESP_OK && nvs_commit(h) == ESP_OK) {
        ESP_LOGI(TAG, "network list v%u saved (%u networks)", got.ver, got.n);
        s_nets = got;
    }
    nvs_close(h);
}

static void xp_send(const uint8_t *buf, size_t len)
{
    if (s_path == RM_PATH_UDP) rnet_send(buf, len);
    else radio_send(buf, len);
}

/* One RX_SLICE_MS radio slice (unless the radio sleeps), then whatever UDP has. */
static int xp_recv(uint8_t *buf, size_t cap, rm_path_t *from)
{
    if (!s_radio_off) {
        int n = radio_recv(buf, cap, RX_SLICE_MS);
        if (n > 0) {
            *from = RM_PATH_LORA;
            return n;
        }
    } else {
        vTaskDelay(pdMS_TO_TICKS(RX_SLICE_MS));
    }
    *from = RM_PATH_UDP;
    return rnet_recv(buf, cap);
}

/* Wait for a valid packet of `type` for this remote. match: its nonce (replies)
 * or chal (NONCE) must equal this, or NULL for any. stage: required reply stage,
 * or -1. Ignores everything else. If watch_buttons, returns early with *press set
 * to the button pressed (after both were seen released), and over UDP resends the CMD as a
 * keepalive. Packets come from s_path only; with no path yet, the first match picks it.
 * NETS parts are collected on the way. */
static bool wait_msg(uint8_t type, const uint8_t *match, int stage, uint32_t ms, lr_msg_t *out,
                     bool watch_buttons, int *press)
{
    uint32_t start = now_ms();
    uint32_t kept = start;
    bool released = false;
    uint8_t buf[LR_NETS_MAX];
    for (;;) {
        uint32_t used = now_ms() - start;
        if (used >= ms) return false;
        if (watch_buttons) {
            bool o = pressed(PIN_BTN_OPEN), c = pressed(PIN_BTN_CLOSE);
            if (!o && !c) released = true;
            else if (released) { *press = o ? PIN_BTN_OPEN : PIN_BTN_CLOSE; return false; }
            /* the relay answers a duplicate CMD with its latest reply: recovers a lost FINAL, keeps NAT open */
            if (s_path == RM_PATH_UDP && now_ms() - kept >= UDP_KEEPALIVE_MS) {
                rnet_send(s_cmd, s_cmd_len);
                kept = now_ms();
            }
        }
        rm_path_t from;
        int n = xp_recv(buf, sizeof buf, &from);
        if (n <= 0 || lr_peek_rid(buf, n) != RID) continue;
        if (buf[0] == LR_NETS) {
            if (from == s_path) nets_take(buf, n);
            continue;
        }
        lr_msg_t m;
        if (lr_decode(buf, n, KEY, &m) != LR_OK || m.type != type) continue;
        if (match && memcmp(type == LR_NONCE ? m.chal : m.nonce, match, LR_NONCE_LEN) != 0) continue;
        if (stage >= 0 && m.stage != stage) continue;
        if (!rm_path_take(&s_path, from)) continue;   /* the losing path's late NONCE */
        if (m.type == LR_REPLY && m.nver != 0 && m.nver != s_nets.ver &&
            !(s_asm_on && s_asm.ver == m.nver && memcmp(s_asm.nonce, m.nonce, LR_NONCE_LEN) == 0)) {
            rn_asm_start(&s_asm, m.nonce, m.nver);   /* the relay sends the list after this reply */
            s_asm_on = true;
        }
        *out = m;
        return true;
    }
}

/* HELLO/NONCE/CMD/ACK, one round, LoRa and UDP racing for the NONCE. Retries resend identical
 * bytes; a lost-ACK command is never re-issued under a new nonce (it could run twice). */
static bool exchange(lr_gate_t gate, lr_cmd_t cmd, uint16_t batt_mv, lr_msg_t *reply)
{
    lr_msg_t h = { .type = LR_HELLO, .rid = RID, .batt_mv = batt_mv, .sver = s_set.ver, .nver = s_nets.ver };
    wu_fw_from_version(esp_app_get_description()->version, h.fw);   /* stays 0 if not a git build */
    esp_fill_random(h.chal, LR_NONCE_LEN);
    uint8_t hello[LR_MAX_PKT];
    size_t hello_len = lr_encode(&h, KEY, hello);

    s_path = RM_PATH_NONE;
    if (s_nets.n > 0) rnet_start(&s_nets);
    s_radio_off = false;   /* radio_send wakes a sleeping SX1262; its warm sleep kept every setting */

    /* LoRa HELLO at 0, 1.5, 3 s; UDP HELLO once joined, then every second. Ends at the first NONCE,
     * or when LoRa's tries are spent and Wi-Fi failed, is absent, or had its grace with an IP. */
    lr_msg_t nm;
    uint32_t t0 = now_ms(), udp_next = 0;
    int tries = 0;
    for (;;) {
        uint32_t t = now_ms() - t0;
        if (tries < MAX_TRIES && t >= (uint32_t)tries * NONCE_WAIT_MS) {
            radio_send(hello, hello_len);
            tries++;
        }
        if (rnet_ready() && now_ms() >= udp_next) {
            rnet_send(hello, hello_len);
            udp_next = now_ms() + UDP_HELLO_RESEND_MS;
        }
        bool udp_spent = s_nets.n == 0 || rnet_failed() ||
                         (rnet_ready() && now_ms() - rnet_ready_ms() >= UDP_NONCE_GRACE_MS);
        if (t >= MAX_TRIES * NONCE_WAIT_MS && udp_spent) return false;
        if (wait_msg(LR_NONCE, h.chal, -1, RX_SLICE_MS, &nm, false, NULL)) break;
    }
    if (s_path == RM_PATH_LORA) {
        ESP_LOGI(TAG, "path: LoRa");
    } else {
        wifi_ap_record_t ap = { 0 };
        esp_wifi_sta_get_ap_info(&ap);
        ESP_LOGI(TAG, "path: Wi-Fi %s %d dBm", (char *)ap.ssid, ap.rssi);
        radio_sleep();
        s_radio_off = true;
    }

    lr_msg_t c = { .type = LR_CMD, .rid = RID, .gate = gate, .cmd = cmd };
    memcpy(c.nonce, nm.nonce, LR_NONCE_LEN);
    s_cmd_len = lr_encode(&c, KEY, s_cmd);
    for (int t = 0; t < MAX_TRIES; t++) {
        xp_send(s_cmd, s_cmd_len);
        if (s_path == RM_PATH_LORA) {
            rnet_stop();   /* after the CMD is out, so Wi-Fi teardown never delays it */
            if (t == 0) ESP_LOGI(TAG, "Wi-Fi stopped (LoRa won)");
        }
        if (wait_msg(LR_REPLY, nm.nonce, -1, ACK_WAIT_MS, reply, false, NULL)) return true;
    }
    return false;
}

static int run(lr_gate_t gate, lr_cmd_t cmd, uint16_t batt_mv)
{
    for (;;) {
        lr_msg_t r;
        if (!exchange(gate, cmd, batt_mv, &r)) return RM_NO_REPLY;
        settings_take(&r);
        if (r.stage == LR_STAGE_FINAL || r.result != LR_RES_MOVING) return r.result;

        led_play(rm_led_for(LR_RES_MOVING));
        /* ponytail: CPU stays awake (~30 mA) for up to 45 s while waiting; auto light
         * sleep with DIO1 wake would cut that, add it if battery life falls short. */
        lr_msg_t f;
        int press = -1;
        if (wait_msg(LR_REPLY, r.nonce, LR_STAGE_FINAL, FINAL_WAIT_MS, &f, true, &press)) {
            settings_take(&f);
            return f.result;
        }
        if (press < 0) return RM_NO_REPLY;
        /* a new press while the gate moves: the relay turns the opposite button into STOP */
        cmd = press == PIN_BTN_OPEN ? LR_CMD_OPEN : LR_CMD_CLOSE;
        ESP_LOGI(TAG, "new press while moving: cmd %d", cmd);
    }
}

void remote_main(void)
{
    led_init();                                         /* first: blue sits on UART0 TX, which glows until driven low */
    settings_load();
    radio_pins_release();
    buttons_init();
    uint64_t woke = esp_sleep_get_ext1_wakeup_status();
    uint32_t causes = esp_sleep_get_wakeup_causes();   /* BIT(esp_sleep_wakeup_cause_t) */
    bool by_button = (causes & BIT(ESP_SLEEP_WAKEUP_EXT1)) != 0;
    bool open_btn = (woke & (1ULL << PIN_BTN_OPEN)) != 0;

    /* Sample first thing after wake: OPEN presses for the double-click (happening now), and
     * the other button, so a both-buttons press never sends a command. */
    int presses = 1;
    bool both = false;
    if (by_button) {
        bool s[1000 / SAMPLE_MS], o[1000 / SAMPLE_MS];  /* longest allowed window */
        size_t n = rm_both_window_ms(open_btn, s_set.dclick_ms) / SAMPLE_MS;
        size_t nd = s_set.dclick_ms / SAMPLE_MS;          /* presses count only inside the double-click window */
        int other = open_btn ? PIN_BTN_CLOSE : PIN_BTN_OPEN;
        for (size_t i = 0; i < n; i++) {
            s[i] = pressed(PIN_BTN_OPEN);
            o[i] = pressed(other);
            vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
        }
        if (open_btn) presses = rm_count_presses(s, nd < n ? nd : n, 3);
        both = rm_both_pressed(o, n, 3);
    }
    bool set_up = remote_creds_load(&s_rid, s_key);

    if (!by_button) {                                   /* power-on, reset, flash, stuck-button timer */
        if (set_up) ESP_LOGI(TAG, "remote %d ready", RID);
        else ESP_LOGW(TAG, "not set up: hold both buttons and pair from the relay page");
        if (!(causes & BIT(ESP_SLEEP_WAKEUP_TIMER)))
            led_play(rm_led_for(set_up ? LR_RES_MOVING : RM_NOT_SET_UP));
        go_to_sleep();
    }

    uint32_t mv = batt_mv();                            /* before any TX load */
    rm_batt_t batt = rm_batt_classify(mv);
    if (batt == RM_BATT_CUTOFF_STATE) {
        led_play(rm_led_for(RM_BATT_CUTOFF));
        go_to_sleep();
    }

    if (both) {                                         /* setup / flash attempt: never a gate command */
        uint32_t t0 = now_ms();
        while (pressed(PIN_BTN_OPEN) && pressed(PIN_BTN_CLOSE) && now_ms() - t0 < FLASH_HOLD_MS) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (now_ms() - t0 >= FLASH_HOLD_MS) {
            ESP_LOGI(TAG, "setup + flash mode: awake for %d s", FLASH_AWAKE_MS / 1000);
            led_set(LED_CYAN);
            remote_setup_run(FLASH_AWAKE_MS, mv);
        }
        go_to_sleep();
    }

    if (!set_up) {
        led_play(rm_led_for(RM_NOT_SET_UP));
        go_to_sleep();
    }

    lr_cmd_t cmd = rm_cmd_for(open_btn, presses);
    lr_gate_t gate = read_gate();
    ESP_LOGI(TAG, "gate %s cmd %d", gate == LR_GATE_FRONT ? "front" : "back", cmd);

    int outcome = RM_NO_REPLY;
    if (radio_init()) {
        radio_set_power(s_set.tx_dbm);
        outcome = run(gate, cmd, mv > 65535 ? 65535 : (uint16_t)mv);
        /* a list still on its way after the final result: give it a few more seconds */
        lr_msg_t x;
        for (uint32_t t0 = now_ms(); s_asm_on && now_ms() - t0 < NETS_EXTRA_MS;)
            wait_msg(LR_NETS, NULL, -1, RX_SLICE_MS, &x, false, NULL);
    }
    led_play(rm_led_for(outcome));
    if (batt == RM_BATT_LOW_STATE) led_play(rm_led_for(RM_BATT_LOW));
    go_to_sleep();
}

#endif /* CONFIG_LORA_ROLE_REMOTE */
