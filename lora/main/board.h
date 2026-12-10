/*
 * board.h — XIAO ESP32S3 + Wio-SX1262 kit pins and LoRa settings.
 *
 * LoRa pins: verified against Meshtastic's variant for this kit
 * (variants/esp32s3/seeed_xiao_s3/variant.h): SPI 7/8/9, CS 41, RST 42,
 * BUSY 40, DIO1 39, RXEN 38, DIO2 as RF switch, TCXO 1.8 V.
 * D8-D10 (GPIO7-9) carry that SPI bus, so they are not free.
 */
#pragma once

/* SX1262 on the B2B connector */
#define PIN_LORA_SCK   7
#define PIN_LORA_MISO  8
#define PIN_LORA_MOSI  9
#define PIN_LORA_NSS   41
#define PIN_LORA_RST   42
#define PIN_LORA_BUSY  40
#define PIN_LORA_DIO1  39
#define PIN_LORA_RXEN  38

/* LoRa link (India 865-867 MHz licence-free band) */
#define LORA_FREQ_MHZ   866.0f
#define LORA_BW_KHZ     125.0f
#define LORA_SF         9
#define LORA_CR         7          /* 4/7 */
#define LORA_SYNC       0x12       /* private network */
#define LORA_POWER_DBM  20
#define LORA_PREAMBLE   8
#define LORA_TCXO_V     1.8f

/* Remote controls (buttons and switch to GND, internal pull-ups) */
#define PIN_BTN_OPEN    1          /* D0 */
#define PIN_BTN_CLOSE   2          /* D1 */
#define PIN_GATE_SEL    3          /* D2: low = FRONT gate */
#define PIN_BATT_ADC    4          /* D3: 220k/220k divider from BAT+, ADC1 ch3 */
#define PIN_LED_R       5          /* D4 */
#define PIN_LED_G       6          /* D5 */
#define PIN_LED_B       43         /* D6 (UART0 TX: faint blink at every wake, before any code runs; keep the dim blue here) */

/* Timing (spec / plan Global Constraints) */
#define DOUBLE_CLICK_MS      400
#define NONCE_WAIT_MS        1500  /* per HELLO try                          */
#define ACK_WAIT_MS          2500  /* per CMD try; covers relay /status + /go */
#define MAX_TRIES            3
#define FINAL_WAIT_MS        45000
#define RELAY_POLL_MS        1000
#define RELAY_FINAL_TIMEOUT_MS 40000
#define HTTP_TIMEOUT_MS      3000
#define FLASH_HOLD_MS        3000
#define FLASH_AWAKE_MS       120000
#define LR_UDP_PORT          47100   /* remotes send the same signed packets here over Wi-Fi */
/* Remote Wi-Fi path, raced against LoRa (spec: Remote 2-5, Network list sync 4) */
#define UDP_HELLO_RESEND_MS  1000
#define WIFI_JOIN_MS         5000    /* scan + join + DHCP, from rnet_start      */
#define UDP_NONCE_GRACE_MS   2000    /* how long UDP may wait for a NONCE once up */
#define UDP_KEEPALIVE_MS     10000   /* CMD resend while waiting for FINAL        */
#define NETS_EXTRA_MS        8000    /* stay awake for list parts after a final   */
#define RX_SLICE_MS          20
