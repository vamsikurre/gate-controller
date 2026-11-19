/* LoRa gate remote: one firmware, two roles chosen at build time
 * (sdkconfig.remote1 / sdkconfig.remote2 / sdkconfig.relay). */
#include "sdkconfig.h"
#include "esp_log.h"

static const char *TAG = "lora";

void app_main(void)
{
#if CONFIG_LORA_ROLE_RELAY
    ESP_LOGI(TAG, "relay role: not yet implemented");
#else
    ESP_LOGI(TAG, "remote %d: not yet implemented", CONFIG_LORA_REMOTE_ID);
#endif
}
