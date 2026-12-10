idf_component_register(SRCS "app_main.c" "proto.c" "hmac_mbedtls.c"
                            "relay_logic.c" "remote_logic.c" "nets.c"
                            "radio.cpp" "led.c" "batt.c" "relay_main.c" "remote_main.c"
                            "web_util.c" "relay_config.c" "relay_web.c" "remote_setup.c" "relay_buttons.c" "relay_udp.c" "remote_net.c"
                       INCLUDE_DIRS "."
                       REQUIRES mbedtls esp_driver_gpio esp_driver_spi esp_adc esp_timer esp_app_format
                                esp_wifi esp_netif esp_event esp_http_client esp_http_server nvs_flash console espressif__qrcode)

# GCC 15 (IDF 6.x) warns that RadioLib's radio classes hide PhysicalLayer overloads; that
# is RadioLib's design, not a bug, and -Werror would stop the build on it.
idf_component_get_property(radiolib_lib RadioLib COMPONENT_LIB)
target_compile_options(${radiolib_lib} PRIVATE -Wno-overloaded-virtual)
set_source_files_properties(radio.cpp PROPERTIES COMPILE_OPTIONS -Wno-overloaded-virtual)
