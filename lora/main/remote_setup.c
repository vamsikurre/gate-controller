/*
 * remote_setup.c — the remote's id/key in NVS, and the setup hotspot that sets them.
 * Runs only in the both-buttons window, so normal presses stay radio-only.
 * The page never shows the stored key: a pairing code can only overwrite it.
 */
#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "remote_setup.h"
#include "secrets.h"
#include "web_util.h"

#ifndef REMOTE_SETUP_PASS
#error "add REMOTE_SETUP_PASS to secrets.h (see secrets.example.h); not the relay page password, which a stolen remote would give away"
#endif
_Static_assert(sizeof REMOTE_SETUP_PASS - 1 >= 8 && sizeof REMOTE_SETUP_PASS - 1 <= 63,
               "REMOTE_SETUP_PASS must be 8-63 characters: the hotspot would be open");

static const char *TAG = "setup";

bool remote_creds_load(uint8_t *rid, uint8_t key[16])
{
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READONLY, &h) != ESP_OK) return false;
    uint8_t r = 0;
    size_t len = 16;
    bool ok = nvs_get_u8(h, "rid", &r) == ESP_OK && nvs_get_blob(h, "key", key, &len) == ESP_OK && len == 16 &&
              r >= 1 && r <= 16;
    nvs_close(h);
    if (ok) *rid = r;
    return ok;
}

bool remote_creds_save(uint8_t rid, const uint8_t key[16])
{
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_u8(h, "rid", rid) == ESP_OK && nvs_set_blob(h, "key", key, 16) == ESP_OK;
    nvs_erase_key(h, "set");
    nvs_erase_key(h, "nets");                        /* a re-paired remote gets its slot's list fresh */
    nvs_erase_key(h, "nhint");
    ok = ok && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

static uint32_t s_batt_mv;
static char s_tok[17];                   /* per-window form token: a page from elsewhere cannot post /save */
static volatile int64_t s_saved_at_us;   /* 0 until a code is saved */

static void send_page(httpd_req_t *req, const char *msg)
{
    uint8_t rid, key[16], fw[4] = { 0 };
    bool set = remote_creds_load(&rid, key);
    memset(key, 0, sizeof key);
    char fwhex[9], buf[1500];
    wu_fw_from_version(esp_app_get_description()->version, fw);
    wu_fw_hex(fw, fwhex);
    char state[40];
    if (set) snprintf(state, sizeof state, "Set up as remote %u", (unsigned)rid);
    else snprintf(state, sizeof state, "Not set up yet");
    snprintf(buf, sizeof buf,
             "<!doctype html><html><head><meta charset=utf-8>"
             "<meta name=viewport content='width=device-width,initial-scale=1'><title>Gate remote</title>"
             "<style>body{font-family:system-ui,sans-serif;margin:16px;max-width:520px}"
             "input{width:100%%;font-size:1.1em;padding:6px;box-sizing:border-box}button{font-size:1.1em;padding:6px 16px;margin-top:8px}"
             ".msg{padding:8px;border-radius:6px;background:#eef}</style></head><body>"
             "<h1>Gate remote</h1><p>%s &middot; battery %lu.%02lu V &middot; firmware <code>%s</code></p>%s%s%s"
             "<form method=post action=/save><input type=hidden name=t value=%s><label>Pairing code<br>"
             "<input type=text name=code autocomplete=off autocapitalize=off spellcheck=false placeholder='3-9f1c...'></label>"
             "<button>Save</button></form>"
             /* a scanned pairing QR opens http://192.168.4.1/#c=<code>: the fragment never leaves the phone */
             "<script>var m=location.hash.match(/c=([0-9]+-[0-9a-fA-F]{32})/);"
             "if(m)document.getElementsByName('code')[0].value=m[1]</script></body></html>",
             state, (unsigned long)(s_batt_mv / 1000), (unsigned long)((s_batt_mv % 1000) / 10), fwhex,
             msg ? "<p class=msg>" : "", msg ? msg : "", msg ? "</p>" : "", s_tok);
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Content-Security-Policy", "frame-ancestors 'none'");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, buf);
}

static esp_err_t root_get(httpd_req_t *req)
{
    send_page(req, NULL);
    return ESP_OK;
}

static esp_err_t save_post(httpd_req_t *req)
{
    char body[200], code[80];
    int len = 0;
    if (req->content_len < sizeof body) {
        while (len < (int)req->content_len) {
            int got = httpd_req_recv(req, body + len, req->content_len - len);
            if (got <= 0) { len = -1; break; }
            len += got;
        }
    } else {
        len = -1;
    }
    uint8_t rid, key[16];
    if (len <= 0) {
        send_page(req, "That code is not valid. Copy it again from the relay page.");
        return ESP_OK;
    }
    body[len] = 0;
    char tok[24];
    if (!wu_form_get(body, "t", tok, sizeof tok) || strcmp(tok, s_tok) != 0) {
        send_page(req, "This page expired. Try again.");
        return ESP_OK;
    }
    if (!wu_form_get(body, "code", code, sizeof code) || !wu_parse_pairing(code, &rid, key)) {
        send_page(req, "That code is not valid. Copy it again from the relay page.");
        return ESP_OK;
    }
    bool ok = remote_creds_save(rid, key);
    memset(key, 0, sizeof key);
    if (!ok) {
        send_page(req, "Could not save. Try again.");
        return ESP_OK;
    }
    char msg[120];
    snprintf(msg, sizeof msg, "Saved as remote %u. The remote will go to sleep &mdash; then press a button to test.", (unsigned)rid);
    send_page(req, msg);
    ESP_LOGI(TAG, "paired as remote %u", (unsigned)rid);
    s_saved_at_us = esp_timer_get_time();
    return ESP_OK;
}

void remote_setup_run(uint32_t window_ms, uint32_t batt_mv)
{
    s_batt_mv = batt_mv;
    s_saved_at_us = 0;
    uint8_t rnd[8];
    esp_fill_random(rnd, sizeof rnd);
    for (int i = 0; i < 8; i++) sprintf(s_tok + 2 * i, "%02x", rnd[i]);
    int64_t end_us = esp_timer_get_time() + (int64_t)window_ms * 1000;

    if (esp_netif_init() != ESP_OK || esp_event_loop_create_default() != ESP_OK) {
        ESP_LOGE(TAG, "netif init failed");
        vTaskDelay(pdMS_TO_TICKS(window_ms));
        return;
    }
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t ap = { 0 };
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    int n = snprintf((char *)ap.ap.ssid, sizeof ap.ap.ssid, "GateRemote-%02X%02X", mac[4], mac[5]);
    ap.ap.ssid_len = (uint8_t)n;
    strcpy((char *)ap.ap.password, REMOTE_SETUP_PASS);
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = 2;
    ap.ap.channel = 1;
    httpd_handle_t srv = NULL;
    if (esp_wifi_init(&init) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_AP) != ESP_OK ||
        esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK || esp_wifi_start() != ESP_OK) {
        ESP_LOGE(TAG, "hotspot failed");
    } else {
        httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
        hc.stack_size = 6144;
        if (httpd_start(&srv, &hc) == ESP_OK) {
            const httpd_uri_t get = { .uri = "/", .method = HTTP_GET, .handler = root_get };
            const httpd_uri_t post = { .uri = "/save", .method = HTTP_POST, .handler = save_post };
            httpd_register_uri_handler(srv, &get);
            httpd_register_uri_handler(srv, &post);
        }
        ESP_LOGI(TAG, "hotspot %s up, page at http://192.168.4.1/", (char *)ap.ap.ssid);
    }
    while (esp_timer_get_time() < end_us) {
        if (s_saved_at_us && esp_timer_get_time() - s_saved_at_us > 3000000) break;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (srv) httpd_stop(srv);
    esp_wifi_stop();
    esp_wifi_deinit();
    ESP_LOGI(TAG, "setup window over");
}
