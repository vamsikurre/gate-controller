/*
 * EspHalS3.h — RadioLib hardware layer for ESP-IDF on the ESP32-S3.
 *
 * RadioLib's own examples/NonArduino/ESP-IDF/EspHal.h drives the classic
 * ESP32's SPI registers directly (DPORT, HSPI matrix), which do not exist on
 * the S3. This keeps its GPIO/timing parts and does SPI through the portable
 * spi_master driver instead. NSS is driven by RadioLib as a GPIO.
 */
#pragma once

#include <RadioLib.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define LOW  (0x0)
#define HIGH (0x1)
#define INPUT  (0x01)
#define OUTPUT (0x03)
#define RISING  (0x01)
#define FALLING (0x02)

class EspHalS3 : public RadioLibHal {
public:
    EspHalS3(int8_t sck, int8_t miso, int8_t mosi)
        : RadioLibHal(INPUT, OUTPUT, LOW, HIGH, RISING, FALLING),
          spiSCK(sck), spiMISO(miso), spiMOSI(mosi) {}

    void init() override { spiBegin(); }
    void term() override { spiEnd(); }

    void pinMode(uint32_t pin, uint32_t mode) override {
        if (pin == RADIOLIB_NC) return;
        gpio_config_t conf = {};
        conf.pin_bit_mask = 1ULL << pin;
        conf.mode = mode == OUTPUT ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT;
        conf.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&conf);
    }

    void digitalWrite(uint32_t pin, uint32_t value) override {
        if (pin == RADIOLIB_NC) return;
        gpio_set_level((gpio_num_t)pin, value);
    }

    uint32_t digitalRead(uint32_t pin) override {
        if (pin == RADIOLIB_NC) return 0;
        return gpio_get_level((gpio_num_t)pin);
    }

    void attachInterrupt(uint32_t interruptNum, void (*interruptCb)(void), uint32_t mode) override {
        if (interruptNum == RADIOLIB_NC) return;
        gpio_install_isr_service(ESP_INTR_FLAG_IRAM);   /* ESP_ERR_INVALID_STATE if already: fine */
        gpio_set_intr_type((gpio_num_t)interruptNum, mode == RISING ? GPIO_INTR_POSEDGE : GPIO_INTR_NEGEDGE);
        gpio_isr_handler_add((gpio_num_t)interruptNum, (gpio_isr_t)(void *)interruptCb, NULL);
    }

    void detachInterrupt(uint32_t interruptNum) override {
        if (interruptNum == RADIOLIB_NC) return;
        gpio_isr_handler_remove((gpio_num_t)interruptNum);
        gpio_set_intr_type((gpio_num_t)interruptNum, GPIO_INTR_DISABLE);
    }

    void delay(unsigned long ms) override { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); }

    void delayMicroseconds(unsigned long us) override {
        int64_t end = esp_timer_get_time() + (int64_t)us;
        while (esp_timer_get_time() < end) {}
    }

    unsigned long millis() override { return (unsigned long)(esp_timer_get_time() / 1000ULL); }
    unsigned long micros() override { return (unsigned long)esp_timer_get_time(); }

    long pulseIn(uint32_t pin, uint32_t state, unsigned long timeout) override {
        if (pin == RADIOLIB_NC) return 0;
        this->pinMode(pin, INPUT);
        unsigned long start = this->micros();
        while (this->digitalRead(pin) == state) {
            if (this->micros() - start > timeout) return 0;
        }
        return this->micros() - start;
    }

    void spiBegin() {
        if (dev) return;
        spi_bus_config_t bus = {};
        bus.mosi_io_num = spiMOSI;
        bus.miso_io_num = spiMISO;
        bus.sclk_io_num = spiSCK;
        bus.quadwp_io_num = -1;
        bus.quadhd_io_num = -1;
        bus.max_transfer_sz = 300;
        ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
        spi_device_interface_config_t cfg = {};
        cfg.clock_speed_hz = 2 * 1000 * 1000;
        cfg.mode = 0;
        cfg.spics_io_num = -1;          /* RadioLib toggles NSS itself */
        cfg.queue_size = 1;
        ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &cfg, &dev));
    }

    void spiBeginTransaction() override {}

    void spiTransfer(uint8_t *out, size_t len, uint8_t *in) override {
        spi_transaction_t t = {};
        t.length = len * 8;
        t.tx_buffer = out;
        t.rx_buffer = in;
        spi_device_polling_transmit(dev, &t);
    }

    void spiEndTransaction() override {}

    void spiEnd() {
        if (!dev) return;
        spi_bus_remove_device(dev);
        spi_bus_free(SPI2_HOST);
        dev = nullptr;
    }

private:
    int8_t spiSCK, spiMISO, spiMOSI;
    spi_device_handle_t dev = nullptr;
};
