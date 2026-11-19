/*
 * remote_main.c — handheld remote. One button press = one pass, then deep sleep.
 *
 *   wake on OPEN/CLOSE -> battery check -> (both held 3 s: stay awake for flashing)
 *   -> HELLO -> (OPEN: count presses for 400 ms, double = partial) -> read gate switch
 *   -> NONCE -> CMD signed over the nonce -> ACK -> (moving: wait for FINAL) -> LED
 *   -> low-battery blink -> deep sleep
 */
#include "sdkconfig.h"
#if CONFIG_LORA_ROLE_REMOTE   /* relay builds have no remote id */

#include <string.h>
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "batt.h"
#include "board.h"
#include "led.h"
#include "proto.h"
#include "radio.h"
#include "remote_logic.h"
#include "secrets.h"

static const char *TAG = "remote";

#define RID CONFIG_LORA_REMOTE_ID
#define KEY (REMOTE_KEYS[RID - 1])
#define SAMPLE_MS 5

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

static void go_to_sleep(void)
{
    radio_sleep();
    led_off();
    /* a still-held button would wake us straight away */
    for (int i = 0; i < 300 && (pressed(PIN_BTN_OPEN) || pressed(PIN_BTN_CLOSE)); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    const int pins[] = { PIN_BTN_OPEN, PIN_BTN_CLOSE };
    for (int i = 0; i < 2; i++) {
        rtc_gpio_init(pins[i]);
        rtc_gpio_set_direction(pins[i], RTC_GPIO_MODE_INPUT_ONLY);
        rtc_gpio_pullup_en(pins[i]);
        rtc_gpio_pulldown_dis(pins[i]);
    }
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);   /* keep the pull-ups */
    esp_sleep_enable_ext1_wakeup((1ULL << PIN_BTN_OPEN) | (1ULL << PIN_BTN_CLOSE), ESP_EXT1_WAKEUP_ANY_LOW);
    ESP_LOGI(TAG, "deep sleep");
    esp_deep_sleep_start();
}

/* Wait for a valid packet of `type` for this remote. nonce: must match, or NULL for any.
 * stage: required stage for replies, or -1 for any. Ignores everything else. */
static bool wait_msg(uint8_t type, const uint8_t *nonce, int stage, uint32_t ms, lr_msg_t *out)
{
    uint32_t start = now_ms();
    uint8_t buf[LR_MAX_PKT + 8];
    for (;;) {
        uint32_t used = now_ms() - start;
        if (used >= ms) return false;
        int n = radio_recv(buf, sizeof buf, ms - used);
        if (n <= 0 || lr_peek_rid(buf, n) != RID) continue;
        lr_msg_t m;
        if (lr_decode(buf, n, KEY, &m) != LR_OK || m.type != type) continue;
        if (nonce && memcmp(m.nonce, nonce, LR_NONCE_LEN) != 0) continue;
        if (stage >= 0 && m.stage != stage) continue;
        *out = m;
        return true;
    }
}

/* HELLO/NONCE/CMD/ACK. Returns the ACK (or immediate FINAL) reply, or false. */
static bool exchange(lr_gate_t gate, lr_cmd_t cmd, bool hello_sent, lr_msg_t *reply)
{
    uint8_t hello[LR_MAX_PKT];
    lr_msg_t h = { .type = LR_HELLO, .rid = RID };
    size_t hello_len = lr_encode(&h, KEY, hello);

    for (int round = 0; round < 2; round++) {          /* round 2: nonce expired, start over once */
        lr_msg_t nm;
        bool got = false;
        for (int t = 0; t < MAX_TRIES && !got; t++) {
            if (!hello_sent) radio_send(hello, hello_len);
            hello_sent = false;
            got = wait_msg(LR_NONCE, NULL, -1, NONCE_WAIT_MS, &nm);
        }
        if (!got) return false;

        lr_msg_t c = { .type = LR_CMD, .rid = RID, .gate = gate, .cmd = cmd };
        memcpy(c.nonce, nm.nonce, LR_NONCE_LEN);
        uint8_t pkt[LR_MAX_PKT];
        size_t len = lr_encode(&c, KEY, pkt);
        for (int t = 0; t < MAX_TRIES; t++) {           /* identical bytes each time */
            radio_send(pkt, len);
            if (wait_msg(LR_REPLY, nm.nonce, -1, ACK_WAIT_MS, reply)) return true;
        }
    }
    return false;
}

static int run(lr_gate_t gate, lr_cmd_t cmd, bool hello_sent)
{
    lr_msg_t r;
    if (!exchange(gate, cmd, hello_sent, &r)) return RM_NO_REPLY;
    if (r.stage == LR_STAGE_FINAL || r.result != LR_RES_MOVING) return r.result;

    led_play(rm_led_for(LR_RES_MOVING));
    /* ponytail: CPU stays awake (~30 mA) for up to 45 s while waiting; auto light
     * sleep with DIO1 wake would cut that, add it if battery life falls short. */
    lr_msg_t f;
    if (!wait_msg(LR_REPLY, r.nonce, LR_STAGE_FINAL, FINAL_WAIT_MS, &f)) return RM_NO_REPLY;
    return f.result;
}

void remote_main(void)
{
    led_init();
    uint64_t woke = esp_sleep_get_ext1_wakeup_status();
    bool by_button = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1;
    buttons_init();

    if (!by_button) {                                   /* power-on / reset / flash */
        ESP_LOGI(TAG, "remote %d ready", RID);
        led_play(rm_led_for(LR_RES_MOVING));
        go_to_sleep();
    }

    rm_batt_t batt = rm_batt_classify(batt_mv());       /* before any TX load */
    if (batt == RM_BATT_CUTOFF_STATE) {
        led_play(rm_led_for(RM_BATT_CUTOFF));
        go_to_sleep();
    }

    if (pressed(PIN_BTN_OPEN) && pressed(PIN_BTN_CLOSE)) {
        uint32_t t0 = now_ms();
        while (pressed(PIN_BTN_OPEN) && pressed(PIN_BTN_CLOSE) && now_ms() - t0 < FLASH_HOLD_MS) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (now_ms() - t0 >= FLASH_HOLD_MS) {
            ESP_LOGI(TAG, "flash mode: awake for %d s", FLASH_AWAKE_MS / 1000);
            led_set(LED_CYAN);
            vTaskDelay(pdMS_TO_TICKS(FLASH_AWAKE_MS));
            go_to_sleep();
        }
    }

    bool open_btn = (woke & (1ULL << PIN_BTN_OPEN)) != 0;
    lr_cmd_t cmd = open_btn ? LR_CMD_OPEN : LR_CMD_CLOSE;

    if (!radio_init()) {
        led_play(rm_led_for(RM_NO_REPLY));
        go_to_sleep();
    }

    /* HELLO first, so the nonce round trip overlaps the double-click window */
    uint8_t hello[LR_MAX_PKT];
    lr_msg_t h = { .type = LR_HELLO, .rid = RID };
    radio_send(hello, lr_encode(&h, KEY, hello));

    if (open_btn) {
        bool s[DOUBLE_CLICK_MS / SAMPLE_MS];
        for (size_t i = 0; i < sizeof s; i++) {
            s[i] = pressed(PIN_BTN_OPEN);
            vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
        }
        if (rm_count_presses(s, sizeof s, 3) >= 2) cmd = LR_CMD_PARTIAL;
    }
    lr_gate_t gate = read_gate();
    ESP_LOGI(TAG, "gate %s cmd %d", gate == LR_GATE_FRONT ? "front" : "back", cmd);

    int outcome = run(gate, cmd, true);
    led_play(rm_led_for(outcome));
    if (batt == RM_BATT_LOW_STATE) led_play(rm_led_for(RM_BATT_LOW));
    go_to_sleep();
}

#endif /* CONFIG_LORA_ROLE_REMOTE */
