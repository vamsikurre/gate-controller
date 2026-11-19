#include <RadioLib.h>
#include "EspHalS3.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/semphr.h"
#include "board.h"
#include "radio.h"

static const char *TAG = "radio";

static EspHalS3 *s_hal;
static SX1262 *s_radio;
static SemaphoreHandle_t s_dio1;

/* DIO1 fires on RX done (and TX done during transmit(), drained in radio_send). */
static void IRAM_ATTR on_dio1(void)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_dio1, &woken);
    if (woken) portYIELD_FROM_ISR();
}

bool radio_init(void)
{
    if (s_radio) return true;
    s_dio1 = xSemaphoreCreateBinary();
    s_hal = new EspHalS3(PIN_LORA_SCK, PIN_LORA_MISO, PIN_LORA_MOSI);
    s_radio = new SX1262(new Module(s_hal, PIN_LORA_NSS, PIN_LORA_DIO1, PIN_LORA_RST, PIN_LORA_BUSY));

    int st = s_radio->begin(LORA_FREQ_MHZ, LORA_BW_KHZ, LORA_SF, LORA_CR, LORA_SYNC,
                            LORA_POWER_DBM, LORA_PREAMBLE, LORA_TCXO_V, false);
    if (st != RADIOLIB_ERR_NONE) {
        ESP_LOGE(TAG, "SX1262 begin failed: %d", st);
        return false;
    }
    s_radio->setDio2AsRfSwitch(true);
    s_radio->setRfSwitchPins(PIN_LORA_RXEN, RADIOLIB_NC);
    s_radio->setCRC(2);
    s_radio->setPacketReceivedAction(on_dio1);
    st = s_radio->startReceive();
    if (st != RADIOLIB_ERR_NONE) {
        ESP_LOGE(TAG, "startReceive failed: %d", st);
        return false;
    }
    return true;
}

bool radio_send(const uint8_t *buf, size_t len)
{
    int st = s_radio->transmit(buf, len);
    xSemaphoreTake(s_dio1, 0);          /* drop the TX-done edge */
    s_radio->startReceive();
    if (st != RADIOLIB_ERR_NONE) {
        ESP_LOGW(TAG, "transmit failed: %d", st);
        return false;
    }
    return true;
}

int radio_recv(uint8_t *buf, size_t cap, uint32_t timeout_ms)
{
    if (xSemaphoreTake(s_dio1, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) return 0;
    size_t len = s_radio->getPacketLength();
    int st = (len == 0 || len > cap) ? RADIOLIB_ERR_PACKET_TOO_LONG : s_radio->readData(buf, len);
    s_radio->startReceive();
    if (st != RADIOLIB_ERR_NONE) {
        ESP_LOGD(TAG, "rx dropped: %d", st);
        return 0;
    }
    return (int)len;
}

void radio_sleep(void)
{
    if (s_radio) s_radio->sleep();
}

int radio_dio1_gpio(void)
{
    return PIN_LORA_DIO1;
}

float radio_rssi(void)
{
    return s_radio ? s_radio->getRSSI() : 0.0f;
}

float radio_snr(void)
{
    return s_radio ? s_radio->getSNR() : 0.0f;
}

bool radio_set_power(int dbm)
{
    return s_radio && s_radio->setOutputPower(dbm) == RADIOLIB_ERR_NONE;
}
