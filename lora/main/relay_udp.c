/*
 * relay_udp.c — UDP socket for remotes on Wi-Fi. Only receives and sends datagrams;
 * the radio task does all the protocol work, so nothing else touches nonce state.
 */
#include <string.h>
#include "esp_log.h"
#include "lwip/sockets.h"
#include "board.h"
#include "relay_udp.h"

static const char *TAG = "relay_udp";
static int s_sock = -1;
static QueueHandle_t s_q;

static void udp_task(void *arg)
{
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(LR_UDP_PORT),
                             .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (s_sock < 0 || bind(s_sock, (struct sockaddr *)&a, sizeof a) != 0) {
        ESP_LOGE(TAG, "socket/bind failed");
        if (s_sock >= 0) close(s_sock);
        s_sock = -1;
        vTaskDelete(NULL);
    }
    for (;;) {
        uint8_t buf[64];                         /* longer datagrams are cut, then dropped below */
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        int n = recvfrom(s_sock, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0 || n > LR_MAX_PKT) {
            if (n > 0) ESP_LOGD(TAG, "dropped %d-byte datagram", n);
            continue;
        }
        udp_in_t in = { .len = (uint8_t)n,
                        .from = { .udp = 1, .ip = from.sin_addr.s_addr, .port = from.sin_port } };
        memcpy(in.buf, buf, n);
        xQueueSend(s_q, &in, 0);                 /* full: drop, the remote retries */
    }
}

void relay_udp_start(QueueHandle_t in_q)
{
    s_q = in_q;
    xTaskCreate(udp_task, "udp", 3072, NULL, 5, NULL);
}

bool relay_udp_send(const rl_path_t *to, const uint8_t *buf, size_t len)
{
    if (s_sock < 0) return false;
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = to->port, .sin_addr.s_addr = to->ip };
    return sendto(s_sock, buf, len, 0, (struct sockaddr *)&a, sizeof a) == (int)len;
}
