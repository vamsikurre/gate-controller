/* LoRa gate remote: one firmware, two roles chosen at build time
 * (sdkconfig.remote1 / sdkconfig.remote2 / sdkconfig.relay). */
#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "radio.h"
#include "led.h"
#include "batt.h"

void relay_main(void);
void remote_main(void);

#if CONFIG_LORA_BENCH
static const char *TAG = "lora";

/* Range test: relay echoes, remote counts round trips. */
static void bench(void)
{
    if (!radio_init()) return;
    uint8_t buf[64];
#if CONFIG_LORA_ROLE_RELAY
    for (;;) {
        int n = radio_recv(buf, sizeof buf, 1000);
        if (n > 0) {
            ESP_LOGI(TAG, "rx %d B rssi %.1f dBm: %.*s", n, radio_rssi(), n, (const char *)buf);
            radio_send(buf, n);
        }
    }
#else
    led_init();
    for (unsigned i = 0;; i++) {
        int len = snprintf((char *)buf, sizeof buf, "bench %u", i);
        radio_send(buf, len);
        int n = radio_recv(buf, sizeof buf, 1500);
        if (n > 0) {
            led_play((led_blink_t){ LED_G, 1, 100, 0 });
            ESP_LOGI(TAG, "echo rssi %.1f dBm, batt %lu mV", radio_rssi(), (unsigned long)batt_mv());
        } else {
            ESP_LOGW(TAG, "no echo");
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
#endif
}
#endif

void app_main(void)
{
#if CONFIG_LORA_BENCH
    bench();
#elif CONFIG_LORA_ROLE_RELAY
    relay_main();
#else
    remote_main();
#endif
}
