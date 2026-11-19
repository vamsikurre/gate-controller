#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "board.h"
#include "led.h"

void led_init(void)
{
    gpio_config_t conf = {
        .pin_bit_mask = (1ULL << PIN_LED_R) | (1ULL << PIN_LED_G) | (1ULL << PIN_LED_B),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&conf);
    led_off();
}

void led_set(led_color_t c)
{
    gpio_set_level(PIN_LED_R, (c & LED_R) != 0);
    gpio_set_level(PIN_LED_G, (c & LED_G) != 0);
    gpio_set_level(PIN_LED_B, (c & LED_B) != 0);
}

void led_off(void)
{
    led_set(LED_OFF);
}

void led_play(led_blink_t b)
{
    for (int i = 0; i < b.count; i++) {
        led_set(b.color);
        vTaskDelay(pdMS_TO_TICKS(b.on_ms));
        led_off();
        vTaskDelay(pdMS_TO_TICKS(b.off_ms ? b.off_ms : 200));
    }
}
