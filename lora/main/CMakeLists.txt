idf_component_register(SRCS "app_main.c" "proto.c" "hmac_mbedtls.c"
                            "relay_logic.c" "remote_logic.c"
                            "radio.cpp" "led.c" "batt.c" "relay_main.c" "remote_main.c"
                            "web_util.c" "relay_config.c" "relay_web.c" "remote_setup.c" "relay_buttons.c"
                       INCLUDE_DIRS "."
                       REQUIRES mbedtls esp_driver_gpio esp_driver_spi esp_adc esp_timer esp_app_format
                                esp_wifi esp_netif esp_event esp_http_client esp_http_server nvs_flash console espressif__qrcode)
