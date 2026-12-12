#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "board.h"
#include "relay_config.h"
#include "relay_logic.h"
#include "secrets.h"
#include "web_util.h"

static const char *TAG = "cfg";

#define SYNCED_EPOCH 1735689600   /* 2025-01-01: earlier means SNTP has not set the clock */

static SemaphoreHandle_t s_mx;
static nvs_handle_t s_nvs;
static relay_cfg_t s_cfg;
static rn_list_t s_nets;   /* outside s_cfg: task stacks hold copies of that; kept by cfg_reset */
static remote_rec_t s_rec[RELAY_MAX_REMOTES + 1];   /* index: rl_rec_index(rid); last = local id 0 */

/* Reset clears these. Remote keys and enable flags are deliberately NOT reset: a
 * remote revoked on the page (lost) must stay revoked, even though its old key is
 * still in secrets.h. */
static const char *const K_SETTINGS[] = { "ssid", "pass", "gip0", "gip1", "gkey0", "gkey1", "txdbm", "ppass" };

static void load_str(const char *key, char *out, size_t cap, const char *def)
{
    size_t len = cap;
    if (nvs_get_str(s_nvs, key, out, &len) != ESP_OK) {
        strncpy(out, def, cap - 1);
        out[cap - 1] = '\0';
    }
}

static bool nets_valid(const rn_list_t *l)
{
    if (l->n > RN_MAX) return false;
    for (int i = 0; i < l->n; i++)
        if (!wu_valid_ssid(l->net[i].ssid) || !wu_valid_wifi_pass(l->net[i].pass)) return false;
    return true;
}

static void load(void)
{
    load_str("ssid", s_cfg.wifi_ssid, sizeof s_cfg.wifi_ssid, WIFI_SSID);
    load_str("pass", s_cfg.wifi_pass, sizeof s_cfg.wifi_pass, WIFI_PASS);
    load_str("ppass", s_cfg.page_pass, sizeof s_cfg.page_pass, RELAY_PAGE_PASS);
    char k[16];
    for (int i = 0; i < 2; i++) {
        snprintf(k, sizeof k, "gip%d", i);
        load_str(k, s_cfg.gate_ip[i], sizeof s_cfg.gate_ip[i], GATE_IP[i]);
        snprintf(k, sizeof k, "gkey%d", i);
        load_str(k, s_cfg.gate_key[i], sizeof s_cfg.gate_key[i], GATE_KEY[i]);
    }
    for (int i = 0; i < RELAY_MAX_REMOTES; i++) {
        snprintf(k, sizeof k, "rkey%d", i);
        size_t len = LR_KEY_LEN;
        if (nvs_get_blob(s_nvs, k, s_cfg.rkey[i], &len) != ESP_OK || len != LR_KEY_LEN) {
            if (i < 2) memcpy(s_cfg.rkey[i], REMOTE_KEYS[i], LR_KEY_LEN);   /* 2-remote seeding */
            else memset(s_cfg.rkey[i], 0, LR_KEY_LEN);
        }
        snprintf(k, sizeof k, "ruse%d", i);
        uint8_t use;
        bool migrated = nvs_get_u8(s_nvs, k, &use) != ESP_OK;
        s_cfg.ruse[i] = migrated ? rl_slot_migrate(s_cfg.rkey[i]) : use != 0;
        snprintf(k, sizeof k, "rnm%d", i);
        load_str(k, s_cfg.rname[i], sizeof s_cfg.rname[i], "");
        if (s_cfg.ruse[i] && s_cfg.rname[i][0] == '\0') snprintf(s_cfg.rname[i], sizeof s_cfg.rname[i], "Remote %d", i + 1);
        snprintf(k, sizeof k, "ren%d", i);
        uint8_t en = 1;
        nvs_get_u8(s_nvs, k, &en);
        s_cfg.renabled[i] = en != 0;
    }
    for (int i = 0; i <= RELAY_MAX_REMOTES; i++) {
        snprintf(k, sizeof k, "rec%d", i);
        size_t len = sizeof s_rec[i];
        if (nvs_get_blob(s_nvs, k, &s_rec[i], &len) != ESP_OK || len != sizeof s_rec[i]) {
            memset(&s_rec[i], 0, sizeof s_rec[i]);
        }
        s_rec[i].last_uptime_s = -1;   /* from a previous boot: its uptime means nothing now */
    }
    for (int i = 0; i < RELAY_MAX_REMOTES; i++) {
        snprintf(k, sizeof k, "rset%d", i);
        size_t len = sizeof s_cfg.rset[i];
        rm_settings_t def = RM_SETTINGS_DEFAULT;
        if (nvs_get_blob(s_nvs, k, &s_cfg.rset[i], &len) != ESP_OK || len != sizeof s_cfg.rset[i] ||
            (s_cfg.rset[i].ver != 0 && !rm_settings_valid(&s_cfg.rset[i]))) {
            s_cfg.rset[i] = def;
        }
    }
    size_t nl = sizeof s_nets;
    if (nvs_get_blob(s_nvs, "nets", &s_nets, &nl) != ESP_OK || nl != sizeof s_nets || !nets_valid(&s_nets))
        memset(&s_nets, 0, sizeof s_nets);
    int8_t dbm = LORA_POWER_DBM;
    nvs_get_i8(s_nvs, "txdbm", &dbm);
    s_cfg.tx_dbm = dbm;
}

void cfg_init(void)
{
    s_mx = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(nvs_open("relay", NVS_READWRITE, &s_nvs));
    load();
}

void cfg_get(relay_cfg_t *out)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = s_cfg;
    xSemaphoreGive(s_mx);
}

/* Validate only what changes against `cur`: one bad value from secrets.h (e.g. a bench
 * key) must not block every other save, such as disabling a lost remote. */
static bool valid(const relay_cfg_t *c, const relay_cfg_t *cur)
{
#define CHANGED(f) (memcmp(&c->f, &cur->f, sizeof c->f) != 0)
    if (CHANGED(wifi_ssid) && !wu_valid_ssid(c->wifi_ssid)) return false;
    if (CHANGED(wifi_pass) && !wu_valid_wifi_pass(c->wifi_pass)) return false;
    if (CHANGED(tx_dbm) && !wu_valid_power(c->tx_dbm)) return false;
    if (CHANGED(page_pass) && !wu_valid_page_pass(c->page_pass)) return false;
    for (int i = 0; i < 2; i++) {
        if (CHANGED(gate_ip[i]) && !wu_valid_ip(c->gate_ip[i])) return false;
        if (CHANGED(gate_key[i]) && !wu_valid_link_key(c->gate_key[i])) return false;
    }
    for (int i = 0; i < RELAY_MAX_REMOTES; i++) {
        if (CHANGED(rset[i]) && c->rset[i].ver != 0 && !rm_settings_valid(&c->rset[i])) return false;
        if (c->ruse[i] && CHANGED(rname[i]) && !wu_valid_name(c->rname[i])) return false;
    }
    return true;
#undef CHANGED
}

bool cfg_set(const relay_cfg_t *in)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (!valid(in, &s_cfg)) {
        xSemaphoreGive(s_mx);
        return false;
    }
    nvs_set_str(s_nvs, "ssid", in->wifi_ssid);
    nvs_set_str(s_nvs, "pass", in->wifi_pass);
    nvs_set_str(s_nvs, "ppass", in->page_pass);
    char k[16];
    for (int i = 0; i < 2; i++) {
        snprintf(k, sizeof k, "gip%d", i);
        nvs_set_str(s_nvs, k, in->gate_ip[i]);
        snprintf(k, sizeof k, "gkey%d", i);
        nvs_set_str(s_nvs, k, in->gate_key[i]);
    }
    for (int i = 0; i < RELAY_MAX_REMOTES; i++) {
        snprintf(k, sizeof k, "rkey%d", i);
        nvs_set_blob(s_nvs, k, in->rkey[i], LR_KEY_LEN);
        snprintf(k, sizeof k, "ren%d", i);
        nvs_set_u8(s_nvs, k, in->renabled[i] ? 1 : 0);
        snprintf(k, sizeof k, "rset%d", i);
        nvs_set_blob(s_nvs, k, &in->rset[i], sizeof in->rset[i]);
        snprintf(k, sizeof k, "ruse%d", i);
        nvs_set_u8(s_nvs, k, in->ruse[i] ? 1 : 0);
        snprintf(k, sizeof k, "rnm%d", i);
        nvs_set_str(s_nvs, k, in->rname[i]);
    }
    nvs_set_i8(s_nvs, "txdbm", in->tx_dbm);
    esp_err_t e = nvs_commit(s_nvs);
    if (e == ESP_OK) s_cfg = *in;
    xSemaphoreGive(s_mx);
    if (e != ESP_OK) ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(e));
    return e == ESP_OK;
}

void cfg_nets_get(rn_list_t *out)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = s_nets;
    xSemaphoreGive(s_mx);
}

/* Caller holds s_mx. First version is random so a remote holding a list from before a relay wipe
 * is unlikely to match it by chance (as rset_post does). */
static bool nets_save(rn_list_t *l)
{
    l->ver = l->ver == 0 ? (uint8_t)(1 + esp_random() % 255) : l->ver >= 255 ? 1 : l->ver + 1;
    esp_err_t e = nvs_set_blob(s_nvs, "nets", l, sizeof *l);
    if (e == ESP_OK) e = nvs_commit(s_nvs);
    if (e == ESP_OK) s_nets = *l;
    else ESP_LOGE(TAG, "nets save failed: %s", esp_err_to_name(e));
    return e == ESP_OK;
}

bool cfg_nets_set(const rn_list_t *in)
{
    if (!nets_valid(in)) return false;
    rn_list_t l = *in;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    l.ver = s_nets.ver;
    memcpy(l.relay_ip, s_nets.relay_ip, 4);
    bool ok = nets_save(&l);
    xSemaphoreGive(s_mx);
    return ok;
}

void cfg_nets_relay_ip(const uint8_t ip[4])
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (memcmp(s_nets.relay_ip, ip, 4) != 0) {
        rn_list_t l = s_nets;
        memcpy(l.relay_ip, ip, 4);
        if (l.ver != 0) nets_save(&l);
        else memcpy(s_nets.relay_ip, ip, 4);   /* nothing to sync yet: no bump, persisted with the first list */
    }
    xSemaphoreGive(s_mx);
}

void cfg_nets_learn(const char *ssid, const char *pass)
{
    static rn_list_t l;   /* static (guarded by s_mx): called on the small sys_evt stack */
    xSemaphoreTake(s_mx, portMAX_DELAY);
    l = s_nets;
    if (rn_learn(&l, ssid, pass)) {
        nets_save(&l);
        ESP_LOGI(TAG, "network list: learned %s", ssid);
    } else if (s_nets.n >= RN_MAX) {
        ESP_LOGW(TAG, "network list full: %s not added", ssid);
    }
    xSemaphoreGive(s_mx);
}

void cfg_reset(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (size_t i = 0; i < sizeof K_SETTINGS / sizeof K_SETTINGS[0]; i++) nvs_erase_key(s_nvs, K_SETTINGS[i]);
    nvs_commit(s_nvs);
    load();
    xSemaphoreGive(s_mx);
    ESP_LOGW(TAG, "settings reset to secrets.h");
}

static void stamp(remote_rec_t *r)
{
    time_t now = time(NULL);
    r->seen = true;
    r->last_time = now >= SYNCED_EPOCH ? (int64_t)now : 0;
    r->last_uptime_s = esp_timer_get_time() / 1000000;
}

void rec_hello(int rid, uint16_t batt_mv, uint8_t sver, uint8_t nver, const uint8_t fw[4])
{
    int i = rl_rec_index(rid);
    if (i < 0 || rid == LOCAL_RID) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    remote_rec_t *r = &s_rec[i];
    stamp(r);
    r->batt_mv = batt_mv;
    r->sver = sver;
    r->nver = nver;
    memcpy(r->fw, fw, sizeof r->fw);
    r->result = 0;
    xSemaphoreGive(s_mx);
}

void rec_via(int rid, uint32_t via_ip, float rssi, float snr)
{
    int i = rl_rec_index(rid);
    if (i < 0) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_rec[i].via_ip = via_ip;
    s_rec[i].rssi = (int16_t)rssi;
    s_rec[i].snr = (int8_t)snr;
    xSemaphoreGive(s_mx);
}

void rec_cmd(int rid, uint8_t gate, uint8_t cmd)
{
    int i = rl_rec_index(rid);
    if (i < 0) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (rid == LOCAL_RID) { stamp(&s_rec[i]); s_rec[i].result = 0; }   /* no HELLO from local presses */
    s_rec[i].gate = gate;
    s_rec[i].cmd = cmd;
    xSemaphoreGive(s_mx);
}

void rec_result(int rid, uint8_t result)
{
    int i = rl_rec_index(rid);
    if (i < 0) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_rec[i].result = result;
    char k[16];
    snprintf(k, sizeof k, "rec%d", i);
    nvs_set_blob(s_nvs, k, &s_rec[i], sizeof s_rec[i]);
    nvs_commit(s_nvs);
    xSemaphoreGive(s_mx);
}

void rec_get(int rid, remote_rec_t *out)
{
    int i = rl_rec_index(rid);
    if (i < 0) { memset(out, 0, sizeof *out); return; }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = s_rec[i];
    xSemaphoreGive(s_mx);
}

void rec_clear(int rid)
{
    int i = rl_rec_index(rid);
    if (i < 0) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    memset(&s_rec[i], 0, sizeof s_rec[i]);
    char k[16];
    snprintf(k, sizeof k, "rec%d", i);
    nvs_set_blob(s_nvs, k, &s_rec[i], sizeof s_rec[i]);
    nvs_commit(s_nvs);
    xSemaphoreGive(s_mx);
}

void cfg_page_pass(char out[64])
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    memcpy(out, s_cfg.page_pass, 64);
    xSemaphoreGive(s_mx);
}
