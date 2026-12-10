/*
 * remote_net.c — the remote's Wi-Fi path: scan, join the strongest listed network, UDP to the relay.
 * Joining runs in its own task so the caller keeps polling LoRa meanwhile; the caller only
 * sends and receives once rnet_ready(). The same signed packets as on LoRa.
 */
#include "sdkconfig.h"
#if CONFIG_LORA_ROLE_REMOTE   /* relay builds never join as a remote */

#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "board.h"
#include "remote_net.h"

static const char *TAG = "rnet";

#define BIT_IP   BIT0
#define BIT_DISC BIT1
#define BIT_SCAN BIT2
#define BIT_STOP BIT3
#define BIT_DONE BIT4
#define SCAN_MAX 20

static rn_list_t s_l;               /* own copy: the caller may save a new list mid-press */
static EventGroupHandle_t s_ev;
static esp_netif_t *s_netif;
static volatile int s_sock = -1;
static volatile bool s_ready, s_failed;
static bool s_started;
static uint32_t s_t0, s_ready_ms;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT) xEventGroupSetBits(s_ev, BIT_IP);
    else if (id == WIFI_EVENT_STA_DISCONNECTED) xEventGroupSetBits(s_ev, BIT_DISC);
    else if (id == WIFI_EVENT_SCAN_DONE) xEventGroupSetBits(s_ev, BIT_SCAN);
}

/* Which of `bits` arrived before the join deadline; 0 on deadline or stop. */
static EventBits_t wait_bits(EventBits_t bits)
{
    uint32_t used = now_ms() - s_t0;
    if (used >= WIFI_JOIN_MS) return 0;
    EventBits_t b = xEventGroupWaitBits(s_ev, bits | BIT_STOP, pdFALSE, pdFALSE, pdMS_TO_TICKS(WIFI_JOIN_MS - used));
    return (b & BIT_STOP) ? 0 : (b & bits);
}

/* chans: bit n = channel n; 0 = all channels. */
static int scan(uint16_t chans, wifi_ap_record_t *rec)
{
    wifi_scan_config_t sc = { .channel_bitmap.ghz_2_channels = chans };
    xEventGroupClearBits(s_ev, BIT_SCAN);
    if (esp_wifi_scan_start(&sc, false) != ESP_OK) return 0;
    if (!wait_bits(BIT_SCAN)) {
        esp_wifi_scan_stop();
        return 0;
    }
    uint16_t n = SCAN_MAX;
    return esp_wifi_scan_get_ap_records(&n, rec) == ESP_OK ? n : 0;
}

static int rank(const wifi_ap_record_t *rec, int n, int order[RN_MAX])
{
    static rn_seen_t seen[SCAN_MAX];
    for (int i = 0; i < n; i++) {
        memcpy(seen[i].ssid, rec[i].ssid, sizeof seen[i].ssid);
        seen[i].rssi = rec[i].rssi;
    }
    return rn_rank(&s_l, seen, n, order);
}

static void hint_save(const rn_hint_t hint[RN_MAX], int i, const wifi_ap_record_t *ap)
{
    if (hint[i].ch == ap->primary && memcmp(hint[i].bssid, ap->bssid, 6) == 0) return;   /* spare the flash */
    rn_hint_t h[RN_MAX];
    memcpy(h, hint, sizeof h);
    memcpy(h[i].bssid, ap->bssid, 6);
    h[i].ch = ap->primary;
    nvs_handle_t nh;
    if (nvs_open("remote", NVS_READWRITE, &nh) != ESP_OK) return;
    if (nvs_set_blob(nh, "nhint", h, sizeof h) == ESP_OK) nvs_commit(nh);
    nvs_close(nh);
}

/* Station up with no flash writes. Here, not in rnet_start: Wi-Fi init takes a while and the
 * LoRa HELLO must not wait for it. */
static bool wifi_up(void)
{
    static bool handlers;
    esp_err_t e = esp_netif_init();                   /* both: ESP_ERR_INVALID_STATE if already done */
    if (e == ESP_OK || e == ESP_ERR_INVALID_STATE) e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
    if (!handlers) {
        handlers = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL) == ESP_OK &&
                   esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL) == ESP_OK;
        if (!handlers) return false;
    }
    s_netif = esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&init) != ESP_OK || esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
        esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK || esp_wifi_start() != ESP_OK) return false;
    esp_wifi_set_ps(WIFI_PS_NONE);                    /* latency matters more than current during a press */
    return true;
}

static void net_task(void *arg)
{
    static wifi_ap_record_t rec[SCAN_MAX];
    rn_hint_t hint[RN_MAX] = { 0 };
    if (!wifi_up()) {
        ESP_LOGE(TAG, "Wi-Fi start failed");
        s_failed = true;
        xEventGroupSetBits(s_ev, BIT_DONE);
        vTaskDelete(NULL);
    }
    nvs_handle_t nh;
    if (nvs_open("remote", NVS_READONLY, &nh) == ESP_OK) {
        size_t len = sizeof hint;
        if (nvs_get_blob(nh, "nhint", hint, &len) != ESP_OK || len != sizeof hint) memset(hint, 0, sizeof hint);
        nvs_close(nh);
    }
    uint16_t chans = 0;
    bool all_hinted = true;
    for (int i = 0; i < s_l.n; i++) {
        if (hint[i].ch >= 1 && hint[i].ch <= 13) chans |= (uint16_t)(1u << hint[i].ch);
        else all_hinted = false;
    }
    int order[RN_MAX], k = 0, n = 0;
    if (all_hinted) {
        n = scan(chans, rec);
        k = rank(rec, n, order);
    }
    if (k == 0) {                                     /* a network never joined, or not on its channel */
        n = scan(0, rec);
        k = rank(rec, n, order);
    }

    for (int i = 0; i < k && !s_ready; i++) {
        const rn_net_t *net = &s_l.net[order[i]];
        const wifi_ap_record_t *ap = NULL;            /* its strongest access point */
        for (int j = 0; j < n; j++) {
            if (strcmp((const char *)rec[j].ssid, net->ssid) == 0 && (!ap || rec[j].rssi > ap->rssi)) ap = &rec[j];
        }
        if (!ap) continue;
        wifi_config_t c = { 0 };
        memcpy(c.sta.ssid, net->ssid, strlen(net->ssid));
        memcpy(c.sta.password, net->pass, strlen(net->pass));
        c.sta.bssid_set = true;
        memcpy(c.sta.bssid, ap->bssid, 6);
        c.sta.channel = ap->primary;
        xEventGroupClearBits(s_ev, BIT_IP | BIT_DISC);
        if (esp_wifi_set_config(WIFI_IF_STA, &c) != ESP_OK || esp_wifi_connect() != ESP_OK) continue;
        EventBits_t b = wait_bits(BIT_IP | BIT_DISC);
        if (b & BIT_IP) {
            hint_save(hint, order[i], ap);
            int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (s < 0) break;
            s_sock = s;
            s_ready_ms = now_ms();
            s_ready = true;
            ESP_LOGI(TAG, "joined %s ch %d %d dBm in %lu ms", net->ssid, ap->primary, ap->rssi,
                     (unsigned long)(s_ready_ms - s_t0));
        } else if (!b) {
            break;                                    /* deadline or stop */
        } else {
            ESP_LOGW(TAG, "join %s failed", net->ssid);
        }
    }
    if (!s_ready) {
        ESP_LOGW(TAG, "no Wi-Fi (%d listed networks heard)", k);
        s_failed = true;
    }
    xEventGroupSetBits(s_ev, BIT_DONE);
    vTaskDelete(NULL);
}

void rnet_start(const rn_list_t *l)
{
    if (s_started) return;                            /* joining or joined: keep it */
    s_started = true;
    s_l = *l;
    s_ready = s_failed = false;
    s_t0 = now_ms();
    if (!s_ev) s_ev = xEventGroupCreate();
    if (!s_ev) {
        s_failed = true;
        return;
    }
    xEventGroupClearBits(s_ev, 0xff);
    if (xTaskCreate(net_task, "rnet", 4096, NULL, 5, NULL) != pdPASS) {
        s_failed = true;
        xEventGroupSetBits(s_ev, BIT_DONE);
    }
}

bool rnet_ready(void)
{
    return s_ready;
}

bool rnet_failed(void)
{
    return s_failed;
}

uint32_t rnet_ready_ms(void)
{
    return s_ready_ms;
}

static struct sockaddr_in relay_addr(void)
{
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(LR_UDP_PORT) };
    memcpy(&a.sin_addr.s_addr, s_l.relay_ip, 4);      /* a.b.c.d is network byte order */
    return a;
}

bool rnet_send(const uint8_t *buf, size_t len)
{
    if (!s_ready) return false;
    struct sockaddr_in a = relay_addr();
    return sendto(s_sock, buf, len, 0, (struct sockaddr *)&a, sizeof a) == (int)len;
}

int rnet_recv(uint8_t *buf, size_t cap)
{
    if (!s_ready) return 0;
    struct sockaddr_in want = relay_addr();
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        int n = recvfrom(s_sock, buf, cap, MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
        if (n <= 0) return 0;
        if (from.sin_addr.s_addr == want.sin_addr.s_addr && from.sin_port == want.sin_port) return n;
    }
}

void rnet_stop(void)
{
    if (!s_started) return;
    if (s_ev) {
        xEventGroupSetBits(s_ev, BIT_STOP);
        esp_wifi_scan_stop();
        xEventGroupWaitBits(s_ev, BIT_DONE, pdFALSE, pdFALSE, pdMS_TO_TICKS(WIFI_JOIN_MS));
    }
    s_ready = false;
    if (s_sock >= 0) close(s_sock);
    s_sock = -1;
    esp_wifi_stop();
    esp_wifi_deinit();
    if (s_netif) esp_netif_destroy_default_wifi(s_netif);
    s_netif = NULL;
    s_failed = false;
    s_started = false;
}

#endif /* CONFIG_LORA_ROLE_REMOTE */
