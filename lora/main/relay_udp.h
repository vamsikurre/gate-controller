/* relay_udp.h — remotes' UDP path: the same signed packets as LoRa, on LR_UDP_PORT. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "proto.h"
#include "relay_logic.h"

typedef struct { uint8_t buf[LR_MAX_PKT]; uint8_t len; rl_path_t from; } udp_in_t;

void relay_udp_start(QueueHandle_t in_q);     /* task: recvfrom on LR_UDP_PORT, drops len > LR_MAX_PKT, posts udp_in_t */
bool relay_udp_send(const rl_path_t *to, const uint8_t *buf, size_t len);
