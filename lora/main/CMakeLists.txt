idf_component_register(SRCS "app_main.c" "proto.c" "hmac_mbedtls.c"
                       INCLUDE_DIRS "."
                       REQUIRES mbedtls)
