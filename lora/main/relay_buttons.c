/*
 * relay_buttons.c — the relay's own OPEN / CLOSE buttons, front/back switch and LED.
 * Same wiring and press rules as a remote (remote_logic.c): OPEN, double-click OPEN =
 * partial, CLOSE; holding both = hotspot toggle, never a gate command. A held or stuck
 * button acts once. Pull-ups: an unwired board reads "not pressed".
 */
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "board.h"
#include "led.h"
#include "relay_buttons.h"
#include "remote_logic.h"

static const char *TAG = "buttons";

#define SAMPLE_MS  5
#define DCLICK_MS  400             /* the remote's default double-click window */
#define AP_REFRESH (-1)            /* LED queue item: just redraw the steady state */

static void (*s_send)(int gate, lr_cmd_t cmd);
static void (*s_both_hold)(void);
static QueueHandle_t s_led_q;
static volatile bool s_ap;

static bool pressed(int pin) { return gpio_get_level(pin) == 0; }
static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void led_task(void *arg)
{
    for (;;) {
        int o;
        xQueueReceive(s_led_q, &o, portMAX_DELAY);
        if (o != AP_REFRESH) led_play(rm_led_for(o));
        led_set(s_ap ? LED_CYAN : LED_OFF);
    }
}

static void wait_release(void)
{
    while (pressed(PIN_BTN_OPEN) || pressed(PIN_BTN_CLOSE)) vTaskDelay(pdMS_TO_TICKS(20));
    vTaskDelay(pdMS_TO_TICKS(50));   /* release bounce */
}

static void button_task(void *arg)
{
    bool s[1000 / SAMPLE_MS], o[1000 / SAMPLE_MS];
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
        bool op = pressed(PIN_BTN_OPEN), cl = pressed(PIN_BTN_CLOSE);
        if (!op && !cl) continue;
        vTaskDelay(pdMS_TO_TICKS(3 * SAMPLE_MS));                /* debounce: still down? */
        if (op ? !pressed(PIN_BTN_OPEN) : !pressed(PIN_BTN_CLOSE)) continue;

        bool open_btn = op;
        size_t n = rm_both_window_ms(open_btn, DCLICK_MS) / SAMPLE_MS, nd = DCLICK_MS / SAMPLE_MS;
        int other = open_btn ? PIN_BTN_CLOSE : PIN_BTN_OPEN;
        for (size_t i = 0; i < n; i++) {
            s[i] = pressed(PIN_BTN_OPEN);
            o[i] = pressed(other);
            vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
        }
        if (rm_both_pressed(o, n, 3)) {
            uint32_t t0 = now_ms();
            while (pressed(PIN_BTN_OPEN) && pressed(PIN_BTN_CLOSE) && now_ms() - t0 < FLASH_HOLD_MS) {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            if (now_ms() - t0 >= FLASH_HOLD_MS) s_both_hold();
            wait_release();
            continue;
        }
        int presses = open_btn ? rm_count_presses(s, nd < n ? nd : n, 3) : 1;
        lr_cmd_t cmd = rm_cmd_for(open_btn, presses);
        /* the switch: low = FRONT; pulled up so an unwired one reads BACK, like the remote */
        lr_gate_t gate = gpio_get_level(PIN_GATE_SEL) == 0 ? LR_GATE_FRONT : LR_GATE_BACK;
        ESP_LOGI(TAG, "%s gate cmd %d", gate == LR_GATE_FRONT ? "front" : "back", cmd);
        s_send(gate, cmd);
        wait_release();
    }
}

void relay_buttons_start(void (*send)(int gate, lr_cmd_t cmd), void (*both_hold)(void))
{
    s_send = send;
    s_both_hold = both_hold;
    led_init();
    gpio_config_t conf = {
        .pin_bit_mask = (1ULL << PIN_BTN_OPEN) | (1ULL << PIN_BTN_CLOSE) | (1ULL << PIN_GATE_SEL),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&conf);
    s_led_q = xQueueCreate(8, sizeof(int));
    xTaskCreate(led_task, "led", 3072, NULL, 4, NULL);
    xTaskCreate(button_task, "buttons", 4096, NULL, 4, NULL);
    relay_buttons_set_ap(s_ap);
}

void relay_buttons_result(lr_stage_t stage, lr_result_t res)
{
    (void)stage;
    int o = res;
    if (s_led_q) xQueueSend(s_led_q, &o, 0);
}

void relay_buttons_set_ap(bool on)
{
    s_ap = on;
    int o = AP_REFRESH;
    if (s_led_q) xQueueSend(s_led_q, &o, 0);
}
