/*
 * relay_main.c — LoRa relay near the gates.
 *
 * Radio task: answers HELLO with a fresh nonce, checks each CMD's nonce, hands
 * fresh commands to that gate's task, and transmits whatever the gate tasks
 * queue. Gate tasks (one per gate): read /status, decide (rl_decide), call /go,
 * ACK the remote, then poll /status until the move ends and send FINAL to
 * every remote waiting on that gate.
 *
 * Local id 0 (LOCAL_RID): the relay's own case buttons (relay_buttons.c) and the
 * console `req <front|back> <open|close|partial>` run gate jobs as id 0; replies to
 * id 0 are logged and recorded instead of transmitted. The relay's LED shows every
 * reply, local or remote, with the remote's colours (a move's result once, however
 * many remotes wait on it), so a remote press is visible at the relay too.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_console.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "board.h"
#include "nets.h"
#include "proto.h"
#include "radio.h"
#include "relay_config.h"
#include "relay_buttons.h"
#include "relay_logic.h"
#include "relay_udp.h"
#include "relay_web.h"
#include "web_util.h"

static const char *TAG = "relay";

#define NUM_REMOTES RELAY_MAX_REMOTES

typedef struct {               /* radio task -> gate task */
    uint8_t rid, cmd;
    uint8_t nonce[LR_NONCE_LEN];
} gate_req_t;

typedef struct {               /* gate task -> radio task */
    uint8_t rid, stage, result;
    bool led;                  /* show on the relay's LED (false: same FINAL already shown) */
    uint8_t nonce[LR_NONCE_LEN];
} reply_t;

static QueueHandle_t s_gate_q[2];
static QueueHandle_t s_tx_q;
static rl_nonce_slot_t s_nonce[NUM_REMOTES];
static uint8_t s_ack_pkt[NUM_REMOTES][LR_MAX_PKT];   /* last ACK per remote, for retries */
static size_t s_ack_len[NUM_REMOTES];
static uint8_t s_ack_nonce[NUM_REMOTES][LR_NONCE_LEN];
static bool s_radio_ok;
static QueueHandle_t s_udp_q;
static rl_path_t s_path[NUM_REMOTES];                /* where each remote's last fresh CMD came from */
static uint8_t s_nets_nonce[NUM_REMOTES][LR_NONCE_LEN];   /* nonce whose reply already got its NETS */

static uint64_t now_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}

/* This remote's current key, or false if unknown or disabled on the page. */
static bool key_for(int rid, uint8_t out[LR_KEY_LEN])
{
    if (rid < 1 || rid > NUM_REMOTES) return false;
    relay_cfg_t c;
    cfg_get(&c);
    if (!c.ruse[rid - 1] || !c.renabled[rid - 1]) return false;
    memcpy(out, c.rkey[rid - 1], LR_KEY_LEN);
    return true;
}

/* ------------------------------------------------------------------ HTTP */

/* GET http://<ip><path>; no redirects. Fills body, returns HTTP status or -1. */
static int http_get(int gate, const char *path, char *body, size_t cap)
{
    relay_cfg_t rc;
    cfg_get(&rc);
    char url[160];
    snprintf(url, sizeof url, "http://%s%s", rc.gate_ip[gate], path);
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    int status = -1;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        esp_http_client_fetch_headers(c);
        status = esp_http_client_get_status_code(c);
        int n = esp_http_client_read(c, body, cap - 1);
        body[n > 0 ? n : 0] = '\0';
    }
    esp_http_client_cleanup(c);
    return status;
}

bool relay_gate_test(int gate, char *body, size_t cap)
{
    relay_cfg_t c;
    cfg_get(&c);
    char path[64];
    snprintf(path, sizeof path, "/status?k=%s", c.gate_key[gate]);
    return http_get(gate, path, body, cap) == 200;
}

static bool gate_status(int gate, gate_status_t *st)
{
    char body[96];
    return relay_gate_test(gate, body, sizeof body) && rl_parse_status(body, st);
}

/* 1 = accepted, 0 = rejected (busy), -1 = unreachable */
static int gate_go(int gate, rl_action_t act)
{
    static const char *const c[] = { [RL_ACT_OPEN] = "open", [RL_ACT_CLOSE] = "close",
                                     [RL_ACT_PARTIAL] = "partial", [RL_ACT_STOP] = "stop" };
    relay_cfg_t cfg;
    cfg_get(&cfg);
    char path[80], body[16];
    snprintf(path, sizeof path, "/go?c=%s&k=%s", c[act], cfg.gate_key[gate]);
    int status = http_get(gate, path, body, sizeof body);
    ESP_LOGI(TAG, "gate %d /go c=%s -> %d %s", gate, c[act], status, status == 303 ? body : "");
    if (status != 303) return -1;
    return strncmp(body, "ok", 2) == 0 ? 1 : 0;
}

/* ------------------------------------------------------------------ gate tasks */

static void queue_reply(const uint8_t *nonce, uint8_t rid, lr_stage_t stage, lr_result_t res, bool led)
{
    reply_t r = { .rid = rid, .stage = stage, .result = res, .led = led };
    memcpy(r.nonce, nonce, LR_NONCE_LEN);
    xQueueSend(s_tx_q, &r, portMAX_DELAY);
}

static void reply(const uint8_t *nonce, uint8_t rid, lr_stage_t stage, lr_result_t res)
{
    queue_reply(nonce, rid, stage, res, true);
}

static void gate_task(void *arg)
{
    int gate = (int)(intptr_t)arg;
    rl_job_t job = {0};

    for (;;) {
        gate_req_t req;
        TickType_t wait = job.active ? pdMS_TO_TICKS(RELAY_POLL_MS) : portMAX_DELAY;
        if (xQueueReceive(s_gate_q[gate], &req, wait) == pdTRUE) {
            if (rl_job_joins(&job, (lr_cmd_t)req.cmd)) {      /* same command already running */
                reply(req.nonce, req.rid, LR_STAGE_ACK, LR_RES_MOVING);
                rl_job_add(&job, req.rid, req.nonce, now_ms(), (lr_cmd_t)req.cmd);
                continue;
            }
            gate_status_t st;
            if (!gate_status(gate, &st)) {
                reply(req.nonce, req.rid, LR_STAGE_ACK, LR_RES_UNREACHABLE);
                continue;
            }
            lr_result_t imm = LR_RES_MOVING;
            rl_action_t act = rl_decide((lr_cmd_t)req.cmd, &st, &imm);
            if (act == RL_ACT_NONE && imm != LR_RES_MOVING) {
                reply(req.nonce, req.rid, LR_STAGE_FINAL, imm);       /* already there */
                continue;
            }
            if (act != RL_ACT_NONE) {
                int r = gate_go(gate, act);
                if (r < 0) { reply(req.nonce, req.rid, LR_STAGE_ACK, LR_RES_UNREACHABLE); continue; }
                if (r == 0) { reply(req.nonce, req.rid, LR_STAGE_ACK, LR_RES_BUSY); continue; }
            }
            reply(req.nonce, req.rid, LR_STAGE_ACK, LR_RES_MOVING);
            rl_job_add(&job, req.rid, req.nonce, now_ms(), (lr_cmd_t)req.cmd);
            continue;
        }

        /* poll the active job */
        gate_status_t st;
        lr_result_t fin;
        bool done = gate_status(gate, &st) && rl_final(&st, &fin);
        if (!done && now_ms() - job.started_ms >= RELAY_FINAL_TIMEOUT_MS) {
            fin = LR_RES_FAULT;
            done = true;
        }
        if (done) {
            ESP_LOGI(TAG, "gate %d move over: result %d, telling %d remote(s)", gate, fin, job.n);
            for (int i = 0; i < job.n; i++) {
                queue_reply(job.req[i].nonce, job.req[i].rid, LR_STAGE_FINAL, fin, i == 0);
            }
            job.active = false;
        }
    }
}

/* ------------------------------------------------------------------ radio task */

static void tx(const rl_path_t *to, const uint8_t *pkt, size_t n)
{
    if (to->udp) relay_udp_send(to, pkt, n);
    else if (s_radio_ok) radio_send(pkt, n);
}

static void send_reply(const reply_t *r)
{
    if (r->led) relay_buttons_result((lr_stage_t)r->stage, (lr_result_t)r->result);
    if (r->rid == LOCAL_RID) {
        ESP_LOGI(TAG, "[local] reply %s result %d", r->stage == LR_STAGE_ACK ? "ACK" : "FINAL", r->result);
        if (r->stage == LR_STAGE_FINAL || r->result != LR_RES_MOVING) rec_result(LOCAL_RID, r->result);
        return;
    }
    lr_msg_t m = { .type = LR_REPLY, .rid = r->rid, .stage = r->stage, .result = r->result };
    memcpy(m.nonce, r->nonce, LR_NONCE_LEN);
    if (r->stage == LR_STAGE_FINAL || r->result != LR_RES_MOVING) rec_result(r->rid, r->result);
    /* remote reported an older settings version in its HELLO: send the wanted ones */
    relay_cfg_t cfg;
    remote_rec_t rec;
    rn_list_t list;
    cfg_get(&cfg);
    cfg_nets_get(&list);
    rec_get(r->rid, &rec);
    const rm_settings_t *want = &cfg.rset[r->rid - 1];
    if (want->ver != 0 && want->ver != rec.sver) {
        m.sver = want->ver;
        m.s_tx_dbm = want->tx_dbm;
        m.s_dclick_ms = want->dclick_ms;
    }
    if (list.ver != 0 && list.ver != rec.nver) m.nver = list.ver;
    uint8_t key[LR_KEY_LEN];
    if (!key_for(r->rid, key)) return;          /* disabled meanwhile */
    uint8_t pkt[LR_MAX_PKT];
    size_t n = lr_encode(&m, key, pkt);
    /* keep the latest reply per remote (even with the radio down): a retried CMD with this nonce gets it again */
    int i = r->rid - 1;
    memcpy(s_ack_pkt[i], pkt, n);
    s_ack_len[i] = n;
    memcpy(s_ack_nonce[i], r->nonce, LR_NONCE_LEN);
    tx(&s_path[i], pkt, n);
    if (!m.nver || memcmp(s_nets_nonce[i], r->nonce, LR_NONCE_LEN) == 0) return;
    /* the remote was told a list follows: once per nonce, same path, after the reply */
    memcpy(s_nets_nonce[i], r->nonce, LR_NONCE_LEN);
    lr_nets_t parts[LR_NETS_PARTS_MAX];
    int np = rn_make_parts(&list, r->rid, r->nonce, key, parts);   /* 0: invalid list, send nothing */
    for (int k = 0; k < np; k++) {
        uint8_t buf[LR_NETS_MAX];
        tx(&s_path[i], buf, lr_nets_encode(&parts[k], key, buf));
    }
}

static void handle_packet(const uint8_t *buf, int len, const rl_path_t *from)
{
    int rid = lr_peek_rid(buf, len);
    uint8_t key[LR_KEY_LEN];
    lr_msg_t m;
    if (!key_for(rid, key) || lr_decode(buf, len, key, &m) != LR_OK) {
        ESP_LOGD(TAG, "dropped packet (rid %d)", rid);
        return;
    }
    rl_nonce_slot_t *slot = &s_nonce[rid - 1];

    if (m.type == LR_HELLO) {
        lr_msg_t r = { .type = LR_NONCE, .rid = (uint8_t)rid };
        memcpy(r.chal, m.chal, LR_NONCE_LEN);        /* binds this nonce to the remote's HELLO */
        uint8_t fresh[LR_NONCE_LEN];
        esp_fill_random(fresh, LR_NONCE_LEN);
        rl_hello_t h = rl_nonce_hello(slot, m.chal, fresh, now_ms(), r.nonce, from->udp != 0);
        if (h == RL_HELLO_IGNORE) return;
        /* only a new nonce is a new press: repeats and the losing path's late HELLO must not touch the card */
        if (h == RL_HELLO_NEW) rec_hello(rid, m.batt_mv, m.sver, m.nver, m.fw);
        uint8_t pkt[LR_MAX_PKT];
        tx(from, pkt, lr_encode(&r, key, pkt));      /* the NONCE goes back the way the HELLO came */
        return;
    }
    if (m.type != LR_CMD) return;

    rl_check_t chk = rl_nonce_check(slot, m.nonce, now_ms());
    rl_path_note(&s_path[rid - 1], chk, from);
    switch (chk) {
    case RL_FRESH: {
        ESP_LOGI(TAG, "remote %d: gate %d cmd %d", rid, m.gate, m.cmd);
        rec_cmd(rid, m.gate, m.cmd);
        rec_via(rid, from->udp ? from->ip : 0, from->udp ? 0 : radio_rssi(), from->udp ? 0 : radio_snr());
        gate_req_t g = { .rid = (uint8_t)rid, .cmd = m.cmd };
        memcpy(g.nonce, m.nonce, LR_NONCE_LEN);
        xQueueSend(s_gate_q[m.gate], &g, 0);
        break;
    }
    case RL_DUPLICATE:
        /* a retry: resend our reply if it is ready (gate task may still be on HTTP) */
        if (s_ack_len[rid - 1] && memcmp(s_ack_nonce[rid - 1], m.nonce, LR_NONCE_LEN) == 0) {
            tx(from, s_ack_pkt[rid - 1], s_ack_len[rid - 1]);
        }
        break;
    case RL_REJECT:
        ESP_LOGW(TAG, "remote %d: stale or unknown nonce, ignored", rid);
        break;
    }
}

static void radio_task(void *arg)
{
    uint8_t buf[LR_NETS_MAX];
    const rl_path_t lora = {0};
    for (;;) {
        if (s_radio_ok) {
            int n = radio_recv(buf, sizeof buf, 50);
            if (n > 0) handle_packet(buf, n, &lora);
        } else {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        udp_in_t u;
        while (xQueueReceive(s_udp_q, &u, 0) == pdTRUE) handle_packet(u.buf, u.len, &u.from);
        reply_t r;
        while (xQueueReceive(s_tx_q, &r, 0) == pdTRUE) send_reply(&r);
    }
}

/* ------------------------------------------------------------------ log page */

/* Every ESP log line is also kept in RAM for the page's /log, as the gate nodes do. */
static char s_log_mem[RELAY_LOG_SIZE];
static wu_ring_t s_log = { .buf = s_log_mem, .cap = sizeof s_log_mem };
static portMUX_TYPE s_log_lock = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_prev_vprintf;

static int log_tee(const char *fmt, va_list ap)
{
    char line[192];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(line, sizeof line, fmt, ap2);
    va_end(ap2);
    if (n > 0) {
        if (n > (int)sizeof line - 1) n = sizeof line - 1;   /* vsnprintf returns the untruncated length */
        portENTER_CRITICAL(&s_log_lock);
        wu_ring_write(&s_log, line, (size_t)n);
        portEXIT_CRITICAL(&s_log_lock);
    }
    return s_prev_vprintf ? s_prev_vprintf(fmt, ap) : n;
}

size_t relay_log_read(char *out, size_t cap)
{
    portENTER_CRITICAL(&s_log_lock);
    size_t n = wu_ring_read(&s_log, out, cap);
    portEXIT_CRITICAL(&s_log_lock);
    return n;
}

/* ------------------------------------------------------------------ Wi-Fi + console */

/* House Wi-Fi with a fallback hotspot: no IP for 60 s -> also run AP "LoRa-Relay"
 * (password = page password) so the page can fix the Wi-Fi settings. While the AP
 * is up the STA retries only every 30 s: a connect attempt scans channels and would
 * keep dropping phones on the AP. */
#define AP_SSID        "LoRa-Relay"
#define FALLBACK_US    (60LL * 1000 * 1000)
#define AP_RETRY_US    (30LL * 1000 * 1000)
#define AP_MANUAL_US   (10LL * 60 * 1000 * 1000)   /* both buttons held: hotspot for 10 min */

static volatile bool s_connected, s_ap_on;
static bool s_sntp_started;
static esp_timer_handle_t s_fallback_timer, s_retry_timer, s_manual_timer;
static volatile bool s_ap_manual;
static int64_t s_manual_end_us;

bool relay_wifi_connected(void) { return s_connected; }
bool relay_ap_active(void) { return s_ap_on; }
int relay_ap_manual_left_s(void)
{
    return s_ap_manual ? (int)((s_manual_end_us - esp_timer_get_time()) / 1000000) + 1 : 0;
}

static void ap_on(void)
{
    if (s_ap_on) return;
    wifi_config_t ap = {0};
    strcpy((char *)ap.ap.ssid, AP_SSID);
    ap.ap.ssid_len = strlen(AP_SSID);
    char pass[64];
    cfg_page_pass(pass);
    strncpy((char *)ap.ap.password, pass, sizeof ap.ap.password - 1);
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = 2;
    ap.ap.channel = 1;
    size_t pl = strlen(pass);
    memset(pass, 0, sizeof pass);
    if (pl < 8 || pl > 63) {
        ESP_LOGE(TAG, "page password must be 8-63 chars: no hotspot (it would be open)");
        return;
    }
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK || esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK) {
        ESP_LOGE(TAG, "hotspot setup failed");
        esp_wifi_set_mode(WIFI_MODE_STA);
        return;
    }
    s_ap_on = true;
    esp_timer_start_periodic(s_retry_timer, AP_RETRY_US);
    relay_buttons_set_ap(true);
    ESP_LOGW(TAG, "hotspot %s up, page at http://192.168.4.1/", AP_SSID);
}

static void ap_off(void)
{
    if (!s_ap_on) return;
    esp_timer_stop(s_retry_timer);
    esp_wifi_set_mode(WIFI_MODE_STA);
    s_ap_on = false;
    relay_buttons_set_ap(false);
    ESP_LOGI(TAG, "hotspot off");
}

static void fallback_cb(void *arg)
{
    if (!s_connected) { ESP_LOGW(TAG, "no house Wi-Fi for 60 s"); ap_on(); }
}

/* Buttons' hotspot ends: drop it unless the house Wi-Fi is down (then it stays as the fallback). */
static void manual_end(void)
{
    esp_timer_stop(s_manual_timer);
    s_ap_manual = false;
    if (s_connected) ap_off();
}

static void manual_cb(void *arg)
{
    ESP_LOGI(TAG, "buttons' hotspot: 10 min up");
    manual_end();
}

/* Both buttons held: hotspot on for 10 min, or off again early. */
static void relay_ap_toggle(void)
{
    if (s_ap_manual) {
        ESP_LOGI(TAG, "buttons' hotspot off (buttons)");
        manual_end();
        return;
    }
    ap_on();
    if (!s_ap_on) return;
    s_ap_manual = true;
    s_manual_end_us = esp_timer_get_time() + AP_MANUAL_US;
    esp_timer_start_once(s_manual_timer, AP_MANUAL_US);
    ESP_LOGI(TAG, "buttons' hotspot on for 10 min");
}

/* Join the strongest heard network of: the saved Wi-Fi, then the remotes' network list.
 * Async scan; SCAN_DONE picks. Only scans we start here are ours (the /scan page runs its own). */
static volatile bool s_picking;
static bool s_on_saved;
static int s_fails;       /* joins failed since the last pick: rescan every 3rd (a first auth often times out) */   /* the network joined is the saved Wi-Fi (learned into the list once it works) */

static void pick_start(void)
{
    if (s_picking) return;
    s_picking = esp_wifi_scan_start(NULL, false) == ESP_OK;
    if (!s_picking) esp_wifi_connect();          /* busy: try the current config as before */
}

static void pick_done(void)
{
    static wifi_ap_record_t recs[20];
    static rn_seen_t seen[20];
    static rn_list_t cand, nets;              /* static: runs on the small sys_evt stack */
    static relay_cfg_t c;
    static wifi_config_t wc;
    uint16_t n = sizeof recs / sizeof recs[0];
    if (esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) n = 0;
    for (int i = 0; i < n; i++) {
        strlcpy(seen[i].ssid, (const char *)recs[i].ssid, sizeof seen[i].ssid);
        seen[i].rssi = recs[i].rssi;
    }
    cfg_get(&c);
    cfg_nets_get(&nets);
    memset(&cand, 0, sizeof cand);
    strcpy(cand.net[0].ssid, c.wifi_ssid);      /* saved Wi-Fi first: wins ties */
    strcpy(cand.net[0].pass, c.wifi_pass);
    cand.n = 1;
    /* shortcut: a full list (8) plus a different saved Wi-Fi drops the list's last entry here */
    for (int i = 0; i < nets.n && cand.n < RN_MAX; i++)
        if (strcmp(nets.net[i].ssid, c.wifi_ssid) != 0) cand.net[cand.n++] = nets.net[i];
    int order[RN_MAX];
    int best = rn_rank(&cand, seen, n, order) > 0 ? order[0] : 0;   /* none heard (or hidden): saved Wi-Fi */
    memset(&wc, 0, sizeof wc);
    strncpy((char *)wc.sta.ssid, cand.net[best].ssid, sizeof wc.sta.ssid);
    strncpy((char *)wc.sta.password, cand.net[best].pass, sizeof wc.sta.password);
    s_on_saved = best == 0;
    ESP_LOGI(TAG, "Wi-Fi: joining %s%s", cand.net[best].ssid, best ? " (strongest listed)" : "");
    memset(&c, 0, sizeof c);
    memset(&cand, 0, sizeof cand);
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    memset(&wc, 0, sizeof wc);
    memset(&nets, 0, sizeof nets);
    esp_wifi_connect();
}

static void retry_cb(void *arg)
{
    if (!s_connected) pick_start();
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        pick_start();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        if (s_picking) { s_picking = false; pick_done(); }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        if (!s_ap_on) {
            if (++s_fails % 3) esp_wifi_connect();
            else pick_start();
            if (!esp_timer_is_active(s_fallback_timer)) esp_timer_start_once(s_fallback_timer, FALLBACK_US);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "Wi-Fi up: " IPSTR, IP2STR(&((ip_event_got_ip_t *)data)->ip_info.ip));
        s_connected = true;
        s_fails = 0;
        {
            esp_ip4_addr_t ip = ((ip_event_got_ip_t *)data)->ip_info.ip;
            uint8_t b[4] = { esp_ip4_addr1(&ip), esp_ip4_addr2(&ip), esp_ip4_addr3(&ip), esp_ip4_addr4(&ip) };
            cfg_nets_relay_ip(b);
        }
        if (s_on_saved) {
            static relay_cfg_t c;   /* static: sys_evt stack is small */
            cfg_get(&c);
            cfg_nets_learn(c.wifi_ssid, c.wifi_pass);   /* joined, so the password is proven */
            memset(&c, 0, sizeof c);
        }
        esp_timer_stop(s_fallback_timer);
        if (!s_ap_manual) ap_off();
        if (!s_sntp_started) {
            esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            esp_netif_sntp_init(&sc);
            s_sntp_started = true;
        }
    }
}

static void wifi_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);   /* pick_done sets the STA config on every retry: no flash writes */
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL);
    const esp_timer_create_args_t fa = { .callback = fallback_cb, .name = "wifi_fallback" };
    const esp_timer_create_args_t ra = { .callback = retry_cb, .name = "wifi_retry" };
    esp_timer_create(&fa, &s_fallback_timer);
    esp_timer_create(&ra, &s_retry_timer);
    const esp_timer_create_args_t ma = { .callback = manual_cb, .name = "wifi_manual_ap" };
    esp_timer_create(&ma, &s_manual_timer);

    relay_cfg_t c;
    cfg_get(&c);
    wifi_config_t wc = {0};
    strncpy((char *)wc.sta.ssid, c.wifi_ssid, sizeof wc.sta.ssid);
    strncpy((char *)wc.sta.password, c.wifi_pass, sizeof wc.sta.password);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    esp_wifi_set_ps(WIFI_PS_NONE);       /* mains powered: keep HTTP latency low */
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_timer_start_once(s_fallback_timer, FALLBACK_US);

    setenv("TZ", "IST-5:30", 1);
    tzset();
}

/* A local command (case buttons or console) as id 0, through the same gate queue as LoRa. */
static void local_cmd(int gate, lr_cmd_t cmd)
{
    rec_cmd(LOCAL_RID, (uint8_t)gate, (uint8_t)cmd);
    gate_req_t g = { .rid = LOCAL_RID, .cmd = (uint8_t)cmd };
    xQueueSend(s_gate_q[gate], &g, 0);
}

static int console_req(int argc, char **argv)
{
    static const char *const cmds[] = { "open", "close", "partial" };
    if (argc != 3) { printf("usage: req <front|back> <open|close|partial>\n"); return 1; }
    int gate = strcmp(argv[1], "back") == 0 ? LR_GATE_BACK : LR_GATE_FRONT;
    for (int c = 0; c < 3; c++) {
        if (strcmp(argv[2], cmds[c]) == 0) {
            local_cmd(gate, (lr_cmd_t)c);
            return 0;
        }
    }
    printf("unknown command\n");
    return 1;
}

static int console_config(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "reset") == 0) {
        cfg_reset();
        printf("settings back to secrets.h, rebooting\n");
        esp_restart();
    }
    printf("usage: config reset\n");
    return 1;
}

static void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t rc = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    rc.prompt = "relay>";
    esp_console_dev_usb_serial_jtag_config_t dc = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&dc, &rc, &repl));
    const esp_console_cmd_t cmd = { .command = "req", .help = "req <front|back> <open|close|partial>",
                                    .func = console_req };
    esp_console_cmd_register(&cmd);
    const esp_console_cmd_t cfgcmd = { .command = "config", .help = "config reset: back to secrets.h",
                                       .func = console_config };
    esp_console_cmd_register(&cfgcmd);
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

void relay_main(void)
{
    s_prev_vprintf = esp_log_set_vprintf(log_tee);
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    cfg_init();
    wifi_start();
    web_start();
    s_radio_ok = radio_init();
    if (!s_radio_ok) {
        ESP_LOGE(TAG, "radio init failed; console still works");
    } else {
        relay_cfg_t c;
        cfg_get(&c);
        if (!radio_set_power(c.tx_dbm)) ESP_LOGW(TAG, "TX power %d dBm not accepted", c.tx_dbm);
    }

    s_tx_q = xQueueCreate(8, sizeof(reply_t));
    for (int g = 0; g < 2; g++) {
        s_gate_q[g] = xQueueCreate(4, sizeof(gate_req_t));
        /* 8 KB: gate HTTP calls hold two relay_cfg_t copies (~1 KB each) under the http client */
        xTaskCreate(gate_task, g ? "gate_back" : "gate_front", 8192, (void *)(intptr_t)g, 5, NULL);
    }
    s_udp_q = xQueueCreate(8, sizeof(udp_in_t));
    relay_udp_start(s_udp_q);
    /* 8 KB: relay_cfg_t copies (~1.2 KB) + rn_list_t (~0.8 KB) + NETS parts (~1 KB) + a 255 B packet */
    xTaskCreate(radio_task, "radio", 8192, NULL, 6, NULL);
    relay_buttons_start(local_cmd, relay_ap_toggle);
    console_start();
}
