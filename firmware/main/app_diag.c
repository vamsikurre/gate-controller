/*
 * app_diag.c — Always-on diagnostic Wi-Fi AP + web page
 *
 * Why this exists
 * ---------------
 * The two gate nodes are sealed inside the gate-controller box. When one
 * stops showing up in RainMaker there is no USB port to plug into and no
 * way to see what the ESP32 is doing. This module keeps a SoftAP alive in
 * parallel with the normal station connection (WIFI_MODE_APSTA), so you can
 * stand at the gate, join its own Wi-Fi ("Front-Gate"), open
 * http://192.168.4.1/ and:
 *
 *   - see Wi-Fi state, RSSI, IP, last disconnect reason, MQTT state
 *   - read the last few KB of ESP_LOG output
 *   - scan for nearby APs (is the house Wi-Fi even reachable from the box?)
 *   - re-enter Wi-Fi credentials and force a reconnect
 *   - open / close / stop the gate while the cloud is down
 *   - reboot the node
 *
 * Security
 * --------
 * Joining the AP is what authorises you, so the AP password is the only
 * secret that matters:
 *   - it is per-node and lives in NVS, never in this repo. The compile-time
 *     DIAG_AP_PASS_BOOTSTRAP only gets you in the first time.
 *   - state-changing requests are POST and carry a per-boot CSRF token, so a
 *     web page you happen to be browsing cannot actuate the gate behind your
 *     back while your phone is joined to the AP.
 *   - every non-literal string rendered into the page is HTML-escaped; SSIDs
 *     of nearby APs are attacker-chosen text.
 *
 * The provisioning manager forces WIFI_MODE_STA at several points in its
 * lifecycle, which would silently kill the AP. Rather than chase every one
 * of those code paths, a 30s timer just re-applies APSTA if the mode has
 * drifted. Self-healing, and it survives SDK updates.
 */

#include <string.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>

#include <esp_log.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_event.h>
#include <esp_timer.h>
#include <esp_system.h>
#include <esp_app_desc.h>
#include <esp_random.h>
#include <esp_mac.h>
#include <esp_http_server.h>
#include <driver/gpio.h>
#include <nvs.h>
#include <mdns.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_rmaker_common_events.h>

#include "app_diag.h"
#include "app_gate.h"
#include "app_priv.h"
#include "gate_logic.h"

static const char *TAG = "app_diag";

#define DIAG_NVS_NS        "diag"
#define DIAG_NVS_PASS_KEY  "ap_pass"
#define DIAG_NVS_PULSE_KEY "pulse_ms"
#define DIAG_NVS_PART_KEY  "partial_ms"
#define DIAG_NVS_HIDE_KEY  "ap_hidden"
#define DIAG_NVS_LINK_KEY  "link_key"
#define DIAG_NVS_MQTTRB_KEY "mqtt_reboots"
#define DIAG_NVS_AC_KEY    "autoclose"   /* blob: autoclose_cfg_t */

/* If Wi-Fi is up but RainMaker's MQTT session has been down this long, reboot.
 * Observed in the field: the node keeps its IP, esp-mqtt never recovers, and
 * the gate sits offline until someone power-cycles it. A reboot fixes it, so
 * do that automatically instead of waiting for someone to notice. */
#define MQTT_STALL_REBOOT_S     (10 * 60)
/* Stop after this many, so an ISP outage does not turn into an all-night
 * reboot loop that throws away the log each time. */
#define MQTT_STALL_MAX_REBOOTS  3
/* How long a session has to hold before the streak is forgiven. Resetting on
 * connect alone would let a flapping session rearm the watchdog every time and
 * loop forever without ever reaching the cap. */
#define MQTT_STABLE_S           (5 * 60)

static void diag_apply_ap_config(void);
static int64_t mqtt_down_secs(void);

/* Slug of the node name, used two ways: the mDNS/DHCP hostname ("Front Gate"
 * -> front-gate) and the AP SSID ("Front Gate" -> Front-Gate). Runs of
 * anything that is not alphanumeric collapse to a single dash, and no dash is
 * left dangling at either end. */
static char s_hostname[32];

/* What this node is: "Front Gate" / "Back Gate". Drives the AP SSID, the page
 * title and the heading, so you always know which gate you are looking at. */
static char s_node_name[32] = "Gate";
static char s_node_esc[96]  = "Gate";

static void slugify(const char *in, char *out, size_t n, bool lower)
{
    size_t o = 0;
    for (const char *p = in; *p && o < n - 1; p++) {
        char c = *p;
        if (lower && c >= 'A' && c <= 'Z') {
            c += 32;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            out[o++] = c;
        } else if (o > 0 && out[o - 1] != '-') {
            out[o++] = '-';         /* one dash per run of separators */
        }
    }
    while (o > 0 && out[o - 1] == '-') {
        o--;                        /* no trailing dash */
    }
    out[o] = 0;
}

/* ---------------------------------------------------------------
 * Log ring buffer
 * ---------------------------------------------------------------
 * esp_log_set_vprintf() lets us tee every log line into RAM. We keep a
 * fixed circular buffer; when it wraps, the oldest bytes are overwritten
 * and /log serves the two halves in order.
 * --------------------------------------------------------------- */
#define LOG_BUF_SIZE 6144

static char s_log_buf[LOG_BUF_SIZE];
static size_t s_log_head;          /* next write position */
static bool   s_log_wrapped;
static portMUX_TYPE s_log_lock = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_prev_vprintf;

static int diag_vprintf(const char *fmt, va_list ap)
{
    char line[192];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(line, sizeof(line), fmt, ap2);
    va_end(ap2);

    if (n > 0) {
        if (n > (int)sizeof(line) - 1) {
            n = sizeof(line) - 1;   /* vsnprintf returns the untruncated length */
        }
        portENTER_CRITICAL(&s_log_lock);
        for (int i = 0; i < n; i++) {
            s_log_buf[s_log_head++] = line[i];
            if (s_log_head >= LOG_BUF_SIZE) {
                s_log_head = 0;
                s_log_wrapped = true;
            }
        }
        portEXIT_CRITICAL(&s_log_lock);
    }

    return s_prev_vprintf ? s_prev_vprintf(fmt, ap) : n;
}

void diag_log_init(void)
{
    s_prev_vprintf = esp_log_set_vprintf(diag_vprintf);
}

/* ---------------------------------------------------------------
 * Connectivity bookkeeping
 * --------------------------------------------------------------- */
static bool     s_mqtt_connected;
static int64_t  s_mqtt_down_since_us;   /* 0 = connected */
static uint8_t  s_mqtt_reboots;         /* consecutive watchdog reboots */
static int64_t  s_mqtt_up_since_us;     /* when the current session connected */
static uint32_t s_disconnect_count;
static uint8_t  s_last_disconnect_reason;
static int64_t  s_last_disconnect_us;
static int64_t  s_last_got_ip_us;

static void diag_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = (wifi_event_sta_disconnected_t *)data;
        s_last_disconnect_reason = e ? e->reason : 0;
        s_last_disconnect_us = esp_timer_get_time();
        s_disconnect_count++;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_last_got_ip_us = esp_timer_get_time();
    } else if (base == RMAKER_COMMON_EVENT) {
        if (id == RMAKER_MQTT_EVENT_CONNECTED) {
            s_mqtt_connected = true;
            s_mqtt_down_since_us = 0;
            s_mqtt_up_since_us = esp_timer_get_time();
            /* The streak is cleared by diag_tick once this session has held
             * for MQTT_STABLE_S, not here - see MQTT_STABLE_S. */
        } else if (id == RMAKER_MQTT_EVENT_DISCONNECTED) {
            s_mqtt_connected = false;
            s_mqtt_down_since_us = esp_timer_get_time();
        }
    }
}

/* ---------------------------------------------------------------
 * Small helpers
 * --------------------------------------------------------------- */

/* HTML-escape into a caller buffer. Nearby-AP SSIDs and log lines are not
 * ours to trust, and they land straight in the page. Truncates rather than
 * emitting a half-written entity. */
static void html_escape(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 6 < n; p++) {
        const char *ent = NULL;
        switch (*p) {
        case '<':  ent = "&lt;";   break;
        case '>':  ent = "&gt;";   break;
        case '&':  ent = "&amp;";  break;
        case '"':  ent = "&quot;"; break;
        case '\'': ent = "&#39;";  break;
        default: break;
        }
        if (ent) {
            size_t l = strlen(ent);
            memcpy(out + o, ent, l);
            o += l;
        } else {
            out[o++] = (char)*p;
        }
    }
    out[o] = '\0';
}

static void fmt_ago(char *buf, size_t len, int64_t stamp_us)
{
    if (stamp_us == 0) {
        snprintf(buf, len, "never");
        return;
    }
    long long s = (esp_timer_get_time() - stamp_us) / 1000000;
    snprintf(buf, len, "%lld:%02lld:%02lld ago", s / 3600, (s / 60) % 60, s % 60);
}

/* Decode application/x-www-form-urlencoded in place. */
static void urldecode(char *s)
{
    char *w = s;
    for (char *r = s; *r; r++) {
        if (*r == '+') {
            *w++ = ' ';
        } else if (*r == '%' && r[1] && r[2]) {
            char hex[3] = { r[1], r[2], 0 };
            *w++ = (char)strtol(hex, NULL, 16);
            r += 2;
        } else {
            *w++ = *r;
        }
    }
    *w = '\0';
}

/* Why the station link dropped. The bare code is useless at the gate;
 * these are the ones that actually show up in the field. */
static const char *wifi_reason_str(uint8_t reason)
{
    switch (reason) {
    case 0:   return "no disconnect yet";
    case 1:   return "unspecified";
    case 2:   return "auth expired - weak signal, or the AP dropped us";
    case 3:   return "we de-authenticated";
    case 4:   return "association expired - AP timed the session out";
    case 5:   return "AP is full (too many clients)";
    case 6:
    case 7:   return "AP does not think we are associated";
    case 8:   return "AP asked us to leave";
    case 15:  return "WRONG PASSWORD (4-way handshake timed out)";
    case 16:  return "group key update timed out";
    case 23:  return "802.1X auth failed";
    case 24:  return "cipher suite rejected - AP security mismatch";
    case 200: return "beacon lost - signal dropped out";
    case 201: return "NETWORK NOT FOUND - wrong SSID, AP off, or out of range";
    case 202: return "AUTH FAILED - usually the wrong password";
    case 203: return "association refused by the AP";
    case 204: return "handshake timed out";
    case 205: return "connection failed - usually marginal signal";
    case 206: return "AP reset its clock";
    case 207: return "roaming to another AP";
    default:  return "see the ESP-IDF reason code table";
    }
}

static const char *gate_state_str(void)
{
    switch (gate_get_state()) {
    case GATE_STATE_IDLE:         return "idle, ready";
    case GATE_STATE_PULSING:      return "relay energised";
    case GATE_STATE_COOLDOWN:     return "cooldown (rejecting commands)";
    case GATE_STATE_PARTIAL_WAIT: return "partial open, waiting to auto-stop";
    default:                      return "unknown";
    }
}

static const char *gate_move_str(void)
{
    switch (gate_get_movement()) {
    case GATE_MOVE_OPENING: return "opening, waiting for the open limit";
    case GATE_MOVE_CLOSING: return "closing, waiting for the closed limit";
    default:                return "not tracking movement";
    }
}

/* Opt-in auto-refresh: handy while watching the gate travel or the log tick
 * over, but it would wipe a half-typed password, so it is never on by default. */
static bool wants_auto_refresh(httpd_req_t *req)
{
    char query[64] = {0}, flag[8] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        return false;
    }
    return httpd_query_key_value(query, "auto", flag, sizeof(flag)) == ESP_OK;
}

static const char *reset_reason_str(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "power-on";
    case ESP_RST_EXT:       return "external pin";
    case ESP_RST_SW:        return "software restart";
    case ESP_RST_PANIC:     return "PANIC / exception";
    case ESP_RST_INT_WDT:   return "interrupt watchdog";
    case ESP_RST_TASK_WDT:  return "task watchdog";
    case ESP_RST_WDT:       return "other watchdog";
    case ESP_RST_BROWNOUT:  return "BROWNOUT (check power supply)";
    case ESP_RST_DEEPSLEEP: return "deep sleep wake";
    default:                return "unknown";
    }
}

/* ---------------------------------------------------------------
 * AP password — per node, stored in NVS, set from the page
 * --------------------------------------------------------------- */
static char s_ap_pass[DIAG_AP_PASS_MAX + 1];
static bool s_ap_pass_is_bootstrap = true;

static void ap_pass_load(void)
{
    strlcpy(s_ap_pass, DIAG_AP_PASS_BOOTSTRAP, sizeof(s_ap_pass));
    s_ap_pass_is_bootstrap = true;

    nvs_handle_t h;
    if (nvs_open(DIAG_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    char stored[sizeof(s_ap_pass)];
    size_t len = sizeof(stored);
    if (nvs_get_str(h, DIAG_NVS_PASS_KEY, stored, &len) == ESP_OK &&
        strlen(stored) >= DIAG_AP_PASS_MIN) {
        strlcpy(s_ap_pass, stored, sizeof(s_ap_pass));
        s_ap_pass_is_bootstrap = false;
    }
    nvs_close(h);
}

static esp_err_t ap_pass_save(const char *pass)
{
    size_t len = strlen(pass);
    if (len < DIAG_AP_PASS_MIN || len > DIAG_AP_PASS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(DIAG_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, DIAG_NVS_PASS_KEY, pass);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err == ESP_OK) {
        strlcpy(s_ap_pass, pass, sizeof(s_ap_pass));
        s_ap_pass_is_bootstrap = false;
    }
    return err;
}

/* ---------------------------------------------------------------
 * SSID visibility
 * ---------------------------------------------------------------
 * Hiding the SSID stops the beacon carrying it. Worth being clear that this
 * is not a security control: the name still goes over the air in probe
 * exchanges every time someone connects, and any scanner picks it up. The
 * WPA2 password is what actually guards the gate.
 *
 * It is a toggle rather than a constant because a hidden network has to be
 * typed in by hand on a phone, at the gate, possibly in the rain - and
 * undoing a hardcoded one would mean an OTA to a node you just made harder
 * to reach. From here it can be switched back from the LAN page.
 * --------------------------------------------------------------- */
static bool s_ap_hidden = false;    /* visible until someone turns it off */

static void ap_hidden_load(void)
{
    nvs_handle_t h;
    if (nvs_open(DIAG_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t v = 0;
        if (nvs_get_u8(h, DIAG_NVS_HIDE_KEY, &v) == ESP_OK) {
            s_ap_hidden = v ? true : false;
        }
        nvs_close(h);
    }
}

static esp_err_t ap_hidden_save(bool hidden)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(DIAG_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(h, DIAG_NVS_HIDE_KEY, hidden ? 1 : 0);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err == ESP_OK) {
        s_ap_hidden = hidden;
    }
    return err;
}

/* ---------------------------------------------------------------
 * Direct-link key
 * ---------------------------------------------------------------
 * GET /go?c=open&k=<key> lets a phone home-screen shortcut work the gate in
 * one tap. A bare GET would let any web page or link preview fire it, so the
 * link carries a random per-node key (made once, kept in NVS). It adds no
 * reach beyond the LAN page, which already has the buttons without a login.
 * The page's "New link key" button (POST /linkkey) rotates it if a link leaks.
 * --------------------------------------------------------------- */
static char s_link_key[33];

/* A fresh random key, saved to NVS before anyone sees it: false (and `out` empty) if it
 * could not be saved, so a key that dies on reboot is never handed out. */
static bool link_key_new(nvs_handle_t h, char out[33])
{
    uint8_t raw[16];
    esp_fill_random(raw, sizeof(raw));
    for (size_t i = 0; i < sizeof(raw); i++) {
        snprintf(out + i * 2, 3, "%02x", raw[i]);
    }
    if (nvs_set_str(h, DIAG_NVS_LINK_KEY, out) != ESP_OK || nvs_commit(h) != ESP_OK) {
        out[0] = '\0';
        return false;
    }
    return true;
}

static void link_key_load(void)
{
    nvs_handle_t h;
    size_t n = sizeof(s_link_key);
    if (nvs_open(DIAG_NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;    /* key stays empty, /go rejects everything */
    }
    if (nvs_get_str(h, DIAG_NVS_LINK_KEY, s_link_key, &n) != ESP_OK ||
        strlen(s_link_key) != 32) {
        link_key_new(h, s_link_key);
    }
    nvs_close(h);
}

/* ---------------------------------------------------------------
 * Gate timing — mirrors what we pushed into app_gate, persisted here so
 * a tweak survives the next power cut. app_gate owns the real values and
 * clamps them; these are only what we last set and what we show.
 * --------------------------------------------------------------- */
static uint32_t s_pulse_ms   = DEFAULT_PULSE_OPEN_MS;
static uint32_t s_partial_ms = DEFAULT_PARTIAL_DELAY_MS;

static void tuning_load(void)
{
    nvs_handle_t h;
    if (nvs_open(DIAG_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, DIAG_NVS_PULSE_KEY, &s_pulse_ms);
        nvs_get_u32(h, DIAG_NVS_PART_KEY, &s_partial_ms);
        nvs_close(h);
    }
    gate_set_pulse_duration(s_pulse_ms);
    gate_set_partial_delay(s_partial_ms);
}

static esp_err_t tuning_save(uint32_t pulse_ms, uint32_t partial_ms)
{
    if (pulse_ms < 100 || pulse_ms > 2000 || partial_ms < 500 || partial_ms > 30000) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(DIAG_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u32(h, DIAG_NVS_PULSE_KEY, pulse_ms);
    if (err == ESP_OK) {
        err = nvs_set_u32(h, DIAG_NVS_PART_KEY, partial_ms);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err == ESP_OK) {
        s_pulse_ms = pulse_ms;
        s_partial_ms = partial_ms;
        gate_set_pulse_duration(pulse_ms);
        gate_set_partial_delay(partial_ms);
    }
    return err;
}

/* ---------------------------------------------------------------
 * Night auto-close
 * ---------------------------------------------------------------
 * A gate left open (fully or partly) and still for delay_min inside the
 * window (or day_delay_min outside it, if set) gets a CLOSE. The clock is RainMaker's SNTP time in its timezone;
 * until it is set nothing is closed. The controller's own obstruction
 * safeguard still guards the move, and after AUTOCLOSE_MAX_TRIES failed
 * closes it leaves the gate alone until the next window (all-day window:
 * until someone closes it).
 * Off until switched on from the page: a gate that moves by itself is a
 * per-gate decision.
 * --------------------------------------------------------------- */
#define AUTOCLOSE_TICK_S 5

static autoclose_cfg_t s_ac_cfg = { false, 22 * 60, 6 * 60, 5, 0 };
static autoclose_state_t s_ac;
static time_t s_ac_last;            /* wall time of the last auto-close, 0 = none */

/* Also guards the stored copy: a bad blob (delay 0) would close the gate after 5 s. */
static bool autoclose_cfg_valid(const autoclose_cfg_t *c)
{
    return c->start_min < 24 * 60 && c->end_min < 24 * 60 &&
           c->delay_min >= 1 && c->delay_min <= 120 && c->day_delay_min <= 120;
}

static void autoclose_load(void)
{
    nvs_handle_t h;
    if (nvs_open(DIAG_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        autoclose_cfg_t c = {0};
        size_t n = sizeof(c);
        /* a blob saved before day_delay_min existed is shorter; it keeps day closing off */
        if (nvs_get_blob(h, DIAG_NVS_AC_KEY, &c, &n) == ESP_OK &&
            (n == sizeof(c) || n == offsetof(autoclose_cfg_t, day_delay_min)) &&
            autoclose_cfg_valid(&c)) {
            s_ac_cfg = c;
        }
        nvs_close(h);
    }
}

static esp_err_t autoclose_save(const autoclose_cfg_t *c)
{
    if (!autoclose_cfg_valid(c)) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(DIAG_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(h, DIAG_NVS_AC_KEY, c, sizeof(*c));
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err == ESP_OK) {
        s_ac_cfg = *c;
        s_ac = (autoclose_state_t){0};      /* new rules, fresh count and tries */
    }
    return err;
}

/* Local minutes after midnight, or -1 while SNTP has not set the clock. */
static int local_minutes(struct tm *out)
{
    time_t now = time(NULL);
    if (now < 1700000000) {                 /* before 2023: never synced */
        return -1;
    }
    struct tm t;
    localtime_r(&now, &t);
    if (out) {
        *out = t;
    }
    return t.tm_hour * 60 + t.tm_min;
}

static void autoclose_tick(void *arg)
{
    bool still = gate_get_state() == GATE_STATE_IDLE &&
                 gate_get_movement() == GATE_MOVE_NONE && !gate_is_obstructed();
    gate_position_t pos = gate_get_position();
    int now = local_minutes(NULL);
    if (!autoclose_step(&s_ac, &s_ac_cfg, now, pos, still, AUTOCLOSE_TICK_S)) {
        return;
    }
    esp_err_t err = gate_command(GATE_CMD_CLOSE);
    s_ac_last = time(NULL);
    ESP_LOGW(TAG, "Auto-close at %02d:%02d: gate %s for %u min, CLOSE (try %u of %d) -> %s",
             now / 60, now % 60, gate_get_position_string(), autoclose_delay(&s_ac_cfg, now),
             s_ac.tries, AUTOCLOSE_MAX_TRIES, esp_err_to_name(err));
}

static void fmt_hhmm(char *out, size_t n, int min)
{
    snprintf(out, n, "%02d:%02d", min / 60, min % 60);
}

/* "22:30" (from <input type=time>, URL-encoded) -> minutes, -1 if bad. */
static int parse_hhmm(char *v)
{
    urldecode(v);
    int h, m;
    if (sscanf(v, "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59) {
        return -1;
    }
    return h * 60 + m;
}

/* ---------------------------------------------------------------
 * CSRF token — regenerated every boot, never persisted
 * --------------------------------------------------------------- */
static char s_token[33];

static void token_init(void)
{
    uint8_t raw[16];
    esp_fill_random(raw, sizeof(raw));
    for (size_t i = 0; i < sizeof(raw); i++) {
        snprintf(s_token + i * 2, 3, "%02x", raw[i]);
    }
}

/* Read a form body, then confirm it carries our token. */
static bool body_ok(httpd_req_t *req, char *buf, size_t n)
{
    int len = req->content_len < (int)n - 1 ? req->content_len : (int)n - 1;
    int off = 0;
    while (off < len) {
        int r = httpd_req_recv(req, buf + off, len - off);
        if (r <= 0) {
            return false;
        }
        off += r;
    }
    buf[off] = '\0';

    char t[sizeof(s_token)] = {0};
    if (httpd_query_key_value(buf, "t", t, sizeof(t)) != ESP_OK ||
        strcmp(t, s_token) != 0) {
        ESP_LOGW(TAG, "Rejected %s: bad or missing CSRF token", req->uri);
        return false;
    }
    return true;
}

/* ---------------------------------------------------------------
 * HTTP handlers
 * --------------------------------------------------------------- */
#define CHUNK(req, ...) do { \
        char _b[320]; \
        snprintf(_b, sizeof(_b), __VA_ARGS__); \
        httpd_resp_sendstr_chunk(req, _b); \
    } while (0)

#define CHUNK_BIG(req, ...) do {         char _b[640];         snprintf(_b, sizeof(_b), __VA_ARGS__);         httpd_resp_sendstr_chunk(req, _b);     } while (0)

/* An inline POST form rendered as a button, carrying the CSRF token.
 * `extra` holds any additional hidden inputs (or ""). */
#define POST_BTN(req, action, extra, label) \
    CHUNK(req, "<form method=post action='%s' style='display:inline'>" \
               "<input type=hidden name=t value='%s'>%s<button>%s</button></form>", \
          action, s_token, extra, label)

static const char *PAGE_HEAD =
    "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
    /* Empty icon: stops the browser asking for /favicon.ico, which the server
     * has nothing to answer with and logs a 404 warning for. */
    "<link rel=icon href='data:,'><style>"
    "body{font:15px/1.5 system-ui,sans-serif;margin:0;padding:16px;max-width:640px}"
    "table{border-collapse:collapse;width:100%}td{padding:3px 6px;border-bottom:1px solid #ddd}"
    "td:first-child{color:#666;width:45%}"
    "a.btn,button{display:inline-block;padding:9px 14px;margin:3px 3px 3px 0;border:1px solid #888;"
    "border-radius:6px;background:#f4f4f4;text-decoration:none;color:#000;font:inherit;cursor:pointer}"
    "input{padding:8px;width:100%;box-sizing:border-box;margin:3px 0}"
    "h2{margin:0 0 12px;font-size:22px}h2 a{color:inherit;text-decoration:none}"
    "h3{margin:22px 0 6px}pre{background:#111;color:#0f0;padding:8px;overflow:auto;font-size:12px}"
    ".cmds button{padding:14px 20px;font-size:16px;font-weight:600}"
    ".warn{background:#fee;border:1px solid #c00;padding:8px;border-radius:6px}"
    "</style>";

/* Every page opens the same way: which gate am I looking at. */
static void send_page_head(httpd_req_t *req)
{
    httpd_resp_sendstr_chunk(req, PAGE_HEAD);
    CHUNK(req, "<title>%s</title><h2><a href='/'>%s</a></h2>", s_node_esc, s_node_esc);
}

static esp_err_t root_get(httpd_req_t *req)
{
    wifi_ap_record_t ap;
    bool connected = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);
    wifi_config_t cfg = {0};
    esp_wifi_get_config(WIFI_IF_STA, &cfg);

    esp_netif_ip_info_t ip = {0};
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta) {
        esp_netif_get_ip_info(sta, &ip);
    }

    long long up = esp_timer_get_time() / 1000000;
    char ago_dis[32], ago_ip[32], esc[200];
    fmt_ago(ago_dis, sizeof(ago_dis), s_last_disconnect_us);
    fmt_ago(ago_ip, sizeof(ago_ip), s_last_got_ip_us);

    bool auto_refresh = wants_auto_refresh(req);

    send_page_head(req);
    if (auto_refresh) {
        httpd_resp_sendstr_chunk(req, "<meta http-equiv=refresh content=5>");
    }

    httpd_resp_sendstr_chunk(req, "<p class=cmds>");
    POST_BTN(req, "/cmd", "<input type=hidden name=c value=open>", "Open");
    POST_BTN(req, "/cmd", "<input type=hidden name=c value=close>", "Close");
    POST_BTN(req, "/cmd", "<input type=hidden name=c value=stop>", "Stop");
    POST_BTN(req, "/cmd", "<input type=hidden name=c value=partial>", "Partial open");
    httpd_resp_sendstr_chunk(req, "</p><table>");
    html_escape(gate_get_status_string(), esc, sizeof(esc));
    CHUNK(req, "<tr><td>Status</td><td><b>%s</b></td></tr>", esc);
    CHUNK(req, "<tr><td>Position (limit switches)</td><td>%s</td></tr>", gate_get_position_string());
    CHUNK(req, "<tr><td>Obstruction</td><td>%s</td></tr>",
          gate_is_obstructed() ? "<b>ACTIVE</b>" : "clear");
    CHUNK(req, "<tr><td>Controller</td><td>%s</td></tr>", gate_state_str());
    CHUNK(req, "<tr><td>Movement</td><td>%s</td></tr>", gate_move_str());
    CHUNK(req, "<tr><td>Contact sensor reports</td><td>%s</td></tr>",
          gate_is_contact_open() ? "open" : "closed");
    CHUNK(req, "<tr><td>Open limit (GPIO %d)</td><td>%s</td></tr>", GPIO_LIMIT_OPEN,
          gpio_get_level(GPIO_LIMIT_OPEN) ? "HIGH (not at limit)" : "LOW (at limit)");
    CHUNK(req, "<tr><td>Close limit (GPIO %d)</td><td>%s</td></tr>", GPIO_LIMIT_CLOSE,
          gpio_get_level(GPIO_LIMIT_CLOSE) ? "HIGH (not at limit)" : "LOW (at limit)");
    httpd_resp_sendstr_chunk(req, "</table>");


    if (s_ap_pass_is_bootstrap) {
        httpd_resp_sendstr_chunk(req,
            "<p class=warn><b>This node still uses the bootstrap AP password.</b> "
            "It is published in the source repo, so anyone nearby who has read it "
            "can open the gate. Set a real one further down this page.</p>");
    }

    httpd_resp_sendstr_chunk(req, "<h3>Connection</h3><table>");
    CHUNK(req, "<tr><td>Wi-Fi</td><td><b>%s</b></td></tr>", connected ? "connected" : "NOT CONNECTED");
    html_escape((char *)cfg.sta.ssid, esc, sizeof(esc));
    CHUNK(req, "<tr><td>Configured SSID</td><td>%s</td></tr>", esc);
    if (connected) {
        CHUNK(req, "<tr><td>RSSI</td><td>%d dBm (%s)</td></tr>", ap.rssi,
              ap.rssi > -60 ? "good" : ap.rssi > -75 ? "weak" : "very weak");
        CHUNK(req, "<tr><td>Channel</td><td>%d</td></tr>", ap.primary);
    }
    CHUNK(req, "<tr><td>IP</td><td>" IPSTR "</td></tr>", IP2STR(&ip.ip));
    if (ip.ip.addr) {
        CHUNK(req, "<tr><td>This page on your Wi-Fi</td>"
                   "<td><a href='http://" IPSTR "/'>" IPSTR "</a><br>"
                   "<a href='http://%s.local/'>%s.local</a></td></tr>",
              IP2STR(&ip.ip), IP2STR(&ip.ip), s_hostname, s_hostname);
        if (s_link_key[0]) {
            CHUNK_BIG(req, "<tr><td>One-tap links (save as home-screen shortcuts; "
                       "anyone with one can work the gate)</td><td>"
                       "<a href='http://" IPSTR "/go?c=open&amp;k=%s'>Open</a> &middot; "
                       "<a href='http://" IPSTR "/go?c=close&amp;k=%s'>Close</a></td></tr>",
                  IP2STR(&ip.ip), s_link_key, IP2STR(&ip.ip), s_link_key);
            CHUNK_BIG(req, "<tr><td>Link key</td><td><form method=post action='/linkkey' style='display:inline' "
                       "onsubmit=\"return confirm('Old one-tap links and the LoRa relay stop working until "
                       "you give them the new key. Continue?')\"><input type=hidden name=t value='%s'>"
                       "<button>New link key</button></form></td></tr>", s_token);
        }
    }
    CHUNK(req, "<tr><td>RainMaker MQTT</td><td><b>%s</b></td></tr>",
          s_mqtt_connected ? "connected" : "NOT CONNECTED");
    if (!s_mqtt_connected) {
        long long down = mqtt_down_secs();
        if (s_mqtt_reboots >= MQTT_STALL_MAX_REBOOTS) {
            CHUNK(req, "<tr><td>MQTT watchdog</td><td>down %llds, gave up after %d reboots"
                       "</td></tr>", down, s_mqtt_reboots);
        } else {
            CHUNK(req, "<tr><td>MQTT watchdog</td><td>down %llds, reboots in %llds</td></tr>",
                  down, (long long)MQTT_STALL_REBOOT_S - down);
        }
    }
    if (s_mqtt_reboots) {
        CHUNK(req, "<tr><td>Watchdog reboots</td><td>%d since MQTT last worked</td></tr>",
              s_mqtt_reboots);
    }
    CHUNK(req, "<tr><td>Got IP</td><td>%s</td></tr>", ago_ip);
    CHUNK(req, "<tr><td>Last disconnect</td><td>%s</td></tr>", ago_dis);
    CHUNK(req, "<tr><td>Why</td><td><b>%s</b> (reason %d)</td></tr>",
          wifi_reason_str(s_last_disconnect_reason), s_last_disconnect_reason);
    CHUNK(req, "<tr><td>Disconnect count</td><td>%lu</td></tr>", (unsigned long)s_disconnect_count);
    httpd_resp_sendstr_chunk(req, "</table>");

    const esp_app_desc_t *app = esp_app_get_description();
    httpd_resp_sendstr_chunk(req, "<h3>Node</h3><table>");
    CHUNK(req, "<tr><td>Firmware</td><td><b>%s</b><br>%s %s</td></tr>",
          app->version, app->date, app->time);
    CHUNK(req, "<tr><td>Uptime</td><td>%lldh %lldm %llds</td></tr>", up / 3600, (up / 60) % 60, up % 60);
    CHUNK(req, "<tr><td>Last reset</td><td>%s</td></tr>", reset_reason_str());
    CHUNK(req, "<tr><td>Free heap</td><td>%lu B (min %lu B)</td></tr>",
          (unsigned long)esp_get_free_heap_size(), (unsigned long)esp_get_minimum_free_heap_size());
    httpd_resp_sendstr_chunk(req, "</table>");

    httpd_resp_sendstr_chunk(req, "<h3>Gate timing</h3>"
        "<p>Pulse = how long a relay is held, i.e. how long the button is "
        "\"pressed\". Partial delay = how far the gate travels before the partial-open "
        "sequence sends STOP. Saved on the device.</p><form method=post action=/tune>");
    CHUNK(req, "<input type=hidden name=t value='%s'>", s_token);
    CHUNK(req, "<label>Pulse ms (100-2000)<input name=pulse type=number min=100 max=2000 "
               "value=%lu></label>", (unsigned long)s_pulse_ms);
    CHUNK(req, "<label>Partial delay ms (500-30000)<input name=partial type=number min=500 "
               "max=30000 value=%lu></label>", (unsigned long)s_partial_ms);
    httpd_resp_sendstr_chunk(req, "<button type=submit>Save timing</button></form>");

    {
        struct tm t;
        char a[8], b[8];
        int now = local_minutes(&t);
        fmt_hhmm(a, sizeof(a), s_ac_cfg.start_min);
        fmt_hhmm(b, sizeof(b), s_ac_cfg.end_min);
        httpd_resp_sendstr_chunk(req, "<h3>Auto-close</h3>"
            "<p>Closes the gate if it is left open (fully or partly) and nobody moves it "
            "for the set time: one time inside the window (night), another outside it "
            "(day; 0 = never closes by day). Start = end means all day. The gate "
            "controller's obstruction safeguard still applies; after 3 failed closes "
            "it gives up until the next window (all day: until someone closes the "
            "gate).</p><table>");
        if (now < 0) {
            httpd_resp_sendstr_chunk(req, "<tr><td>Clock</td><td><b>not set yet</b> "
                "(comes from the internet; auto-close waits for it)</td></tr>");
        } else {
            CHUNK(req, "<tr><td>Clock</td><td>%02d:%02d</td></tr>", t.tm_hour, t.tm_min);
        }
        const char *st = !s_ac_cfg.enabled ? "off" :
                         now < 0 ? "waiting for clock" :
                         autoclose_delay(&s_ac_cfg, now) == 0 ?
                             "armed, outside the window" :
                         s_ac.tries >= AUTOCLOSE_MAX_TRIES ? "<b>gave up</b> (close failed 3 times)" :
                             "<b>active</b>";
        CHUNK(req, "<tr><td>Auto-close</td><td>%s</td></tr>", st);
        if (s_ac_cfg.enabled && now >= 0 && autoclose_delay(&s_ac_cfg, now)) {
            CHUNK(req, "<tr><td>Closes after</td><td>%u min (%s)</td></tr>",
                  autoclose_delay(&s_ac_cfg, now),
                  autoclose_in_window(now, s_ac_cfg.start_min, s_ac_cfg.end_min) ?
                      "night" : "day");
        }
        if (s_ac.open_s && s_ac_cfg.enabled) {
            CHUNK(req, "<tr><td>Open and still for</td><td>%lum %lus</td></tr>",
                  (unsigned long)(s_ac.open_s / 60), (unsigned long)(s_ac.open_s % 60));
        }
        if (s_ac_last) {
            struct tm lt;
            localtime_r(&s_ac_last, &lt);
            CHUNK(req, "<tr><td>Last auto-close</td><td>%04d-%02d-%02d %02d:%02d</td></tr>",
                  lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
        }
        httpd_resp_sendstr_chunk(req, "</table><form method=post action=/autoclose>");
        CHUNK(req, "<input type=hidden name=t value='%s'>", s_token);
        CHUNK(req, "<label><input type=checkbox name=on value=1 style='width:auto'%s> "
                   "Enabled</label>", s_ac_cfg.enabled ? " checked" : "");
        CHUNK(req, "<label>From<input name=start type=time required value='%s'></label>"
                   "<label>Until<input name=end type=time required value='%s'></label>", a, b);
        CHUNK(req, "<label>Night: close after minutes open (1-120)<input name=delay "
                   "type=number min=1 max=120 required value=%u></label>", s_ac_cfg.delay_min);
        CHUNK(req, "<label>Day (outside the window): close after minutes open (0 = never, "
                   "0-120)<input name=day type=number min=0 max=120 required value=%u></label>",
              s_ac_cfg.day_delay_min);
        httpd_resp_sendstr_chunk(req, "<button type=submit>Save auto-close</button></form>");
    }

    httpd_resp_sendstr_chunk(req, "<h3>Force Wi-Fi</h3>"
        "<p><a href='/scan'>Pick from the networks this node can see</a>, or type a "
        "hidden SSID here:</p><form method=post action=/wifi>");
    CHUNK(req, "<input type=hidden name=t value='%s'>", s_token);
    httpd_resp_sendstr_chunk(req,
        "<input name=ssid placeholder='SSID' required>"
        "<input name=pass type=password placeholder='password'>"
        "<button type=submit>Save &amp; reconnect</button></form>");

    httpd_resp_sendstr_chunk(req, "<h3>AP password</h3>"
        "<p>Per node, stored on the device. Write it inside the gate box lid.</p>"
        "<form method=post action=/appass>");
    CHUNK(req, "<input type=hidden name=t value='%s'>", s_token);
    CHUNK(req, "<input name=pass type=password placeholder='new password (%d-%d chars)' required>"
               "<button type=submit>Change</button></form>",
          DIAG_AP_PASS_MIN, DIAG_AP_PASS_MAX);

    CHUNK(req, "<p>SSID is <b>%s</b>. Hiding it is not a security measure - the name "
               "still goes over the air whenever someone connects - and a hidden network "
               "has to be added by hand on a phone.</p>",
          s_ap_hidden ? "hidden" : "visible");
    POST_BTN(req, "/aphide", "", s_ap_hidden ? "Make SSID visible" : "Hide SSID");

    CHUNK(req, "<p><a class=btn href='/'>Refresh</a>"
               "<a class=btn href='%s'>%s</a>"
               "<a class=btn href='/scan'>Scan APs</a><a class=btn href='/log'>Log</a>",
          auto_refresh ? "/" : "/?auto=1",
          auto_refresh ? "Stop auto-refresh" : "Auto-refresh 5s");
    POST_BTN(req, "/reboot", "", "Reboot");
    httpd_resp_sendstr_chunk(req, "</p>");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

/* Run c, then 303 back to "/" so a reload or restored tab never repeats it. */
static esp_err_t run_cmd_and_redirect(httpd_req_t *req, const char *c)
{
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (!strcmp(c, "open"))         err = gate_command(GATE_CMD_OPEN);
    else if (!strcmp(c, "close"))   err = gate_command(GATE_CMD_CLOSE);
    else if (!strcmp(c, "stop"))    err = gate_command(GATE_CMD_STOP);
    else if (!strcmp(c, "partial")) err = gate_command(GATE_CMD_PARTIAL_OPEN);

    /* Not req->uri: on /go it carries the link key, and the log is served at /log. */
    ESP_LOGI(TAG, "Local command '%s' via %s -> %s", c,
             strncmp(req->uri, "/go", 3) == 0 ? "/go" : "/cmd", esp_err_to_name(err));
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_sendstr(req, err == ESP_OK ? "ok" : "rejected");
    return ESP_OK;
}

static esp_err_t cmd_post(httpd_req_t *req)
{
    char body[128], c[16] = {0};
    if (!body_ok(req, body, sizeof(body))) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
        return ESP_FAIL;
    }
    httpd_query_key_value(body, "c", c, sizeof(c));
    return run_cmd_and_redirect(req, c);
}

static esp_err_t go_get(httpd_req_t *req)
{
    /* Chrome prerenders and prefetches likely URLs; those carry one of these.
     * A speculative load must never move the gate. */
    if (httpd_req_get_hdr_value_len(req, "Sec-Purpose") > 0 ||
        httpd_req_get_hdr_value_len(req, "Purpose") > 0) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "no prefetch");
        return ESP_FAIL;
    }
    char q[96] = {0}, c[16] = {0}, k[sizeof(s_link_key)] = {0};
    httpd_req_get_url_query_str(req, q, sizeof(q));
    httpd_query_key_value(q, "c", c, sizeof(c));
    httpd_query_key_value(q, "k", k, sizeof(k));
    if (!s_link_key[0] || strcmp(k, s_link_key) != 0) {
        ESP_LOGW(TAG, "Rejected /go: bad or missing key");
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad key");
        return ESP_FAIL;
    }
    return run_cmd_and_redirect(req, c);
}

/* Machine-readable gate state for the LoRa relay. Same key and prefetch guard
 * as /go; read-only. Body format: gate_format_status() in gate_logic.h. */
static esp_err_t status_get(httpd_req_t *req)
{
    if (httpd_req_get_hdr_value_len(req, "Sec-Purpose") > 0 ||
        httpd_req_get_hdr_value_len(req, "Purpose") > 0) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "no prefetch");
        return ESP_FAIL;
    }
    char q[96] = {0}, k[sizeof(s_link_key)] = {0};
    httpd_req_get_url_query_str(req, q, sizeof(q));
    httpd_query_key_value(q, "k", k, sizeof(k));
    if (!s_link_key[0] || strcmp(k, s_link_key) != 0) {
        ESP_LOGW(TAG, "Rejected /status: bad or missing key");
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad key");
        return ESP_FAIL;
    }
    char body[80];
    gate_state_t state = gate_get_state();
    gate_format_status(body, sizeof(body), gate_get_position(),
                       gate_reported_move(gate_get_movement(), state),
                       gate_get_move_result(), state != GATE_STATE_IDLE);
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t wifi_post(httpd_req_t *req)
{
    char body[320];
    if (!body_ok(req, body, sizeof(body))) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
        return ESP_FAIL;
    }

    char ssid[64] = {0}, pass[80] = {0};
    if (httpd_query_key_value(body, "ssid", ssid, sizeof(ssid)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ssid required");
        return ESP_FAIL;
    }
    httpd_query_key_value(body, "pass", pass, sizeof(pass));
    urldecode(ssid);
    urldecode(pass);

    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, pass, sizeof(cfg.sta.password));

    ESP_LOGW(TAG, "Local AP set new STA credentials, SSID '%s'", ssid);
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err == ESP_OK) {
        esp_wifi_disconnect();
        esp_wifi_connect();
    }

    char esc_ssid[160], esc_err[64];
    html_escape(ssid, esc_ssid, sizeof(esc_ssid));
    html_escape(err == ESP_OK ? "Saved." : esp_err_to_name(err), esc_err, sizeof(esc_err));

    send_page_head(req);
    CHUNK(req, "<p>%s</p><p>Reconnecting to <b>%s</b>.</p>", esc_err, esc_ssid);
    httpd_resp_sendstr_chunk(req,
        "<p>Give it 15s, then check the status page. If it sticks, reboot the node.</p>"
        "<p><a class=btn href='/'>Status</a></p>");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static void reapply_ap_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(700));
    diag_apply_ap_config();
    vTaskDelete(NULL);
}

static esp_err_t appass_post(httpd_req_t *req)
{
    char body[160], pass[DIAG_AP_PASS_MAX + 2] = {0};
    if (!body_ok(req, body, sizeof(body))) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
        return ESP_FAIL;
    }
    httpd_query_key_value(body, "pass", pass, sizeof(pass));
    urldecode(pass);

    esp_err_t err = ap_pass_save(pass);
    /* Don't leave the new secret sitting in the log ring buffer. */
    memset(body, 0, sizeof(body));

    send_page_head(req);
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "Diagnostic AP password changed from the local page");
        httpd_resp_sendstr_chunk(req,
            "<p>Changed. The AP restarts with the new password — rejoin with it.</p>"
            "<p><b>Write it inside the box lid.</b> If it is lost, the only way back "
            "in is a USB cable or a firmware reflash.</p>");
        /* Deferred: re-arming the AP drops every client, this one included,
         * so let the response flush first. */
        xTaskCreate(reapply_ap_task, "diag_reap", 2560, NULL, 5, NULL);
    } else if (err == ESP_ERR_INVALID_ARG) {
        CHUNK(req, "<p>Rejected: password must be %d-%d characters.</p>"
                   "<p><a class=btn href='/'>Back</a></p>", DIAG_AP_PASS_MIN, DIAG_AP_PASS_MAX);
    } else {
        CHUNK(req, "<p>Failed: %s</p><p><a class=btn href='/'>Back</a></p>", esp_err_to_name(err));
    }
    memset(pass, 0, sizeof(pass));
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static int by_rssi_desc(const void *a, const void *b)
{
    return ((const wifi_ap_record_t *)b)->rssi - ((const wifi_ap_record_t *)a)->rssi;
}

static esp_err_t aphide_post(httpd_req_t *req)
{
    char body[96];
    if (!body_ok(req, body, sizeof(body))) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
        return ESP_FAIL;
    }

    esp_err_t err = ap_hidden_save(!s_ap_hidden);

    send_page_head(req);
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "AP SSID is now %s", s_ap_hidden ? "hidden" : "visible");
        CHUNK(req, "<p>SSID is now <b>%s</b>.</p>", s_ap_hidden ? "hidden" : "visible");
        if (s_ap_hidden) {
            CHUNK(req, "<p class=warn>To join from a phone from now on you have to add the "
                       "network by hand and type <b>%s</b> exactly, with WPA2 security. "
                       "This page on the house network still works either way.</p>", s_node_esc);
        }
        httpd_resp_sendstr_chunk(req, "<p>The AP restarts, so you will be dropped. "
                                      "<a class=btn href='/'>Back</a></p>");
        xTaskCreate(reapply_ap_task, "diag_reap", 2560, NULL, 5, NULL);
    } else {
        CHUNK(req, "<p>Failed: %s</p><p><a class=btn href='/'>Back</a></p>", esp_err_to_name(err));
    }
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static esp_err_t tune_post(httpd_req_t *req)
{
    char body[160], pulse[12] = {0}, partial[12] = {0};
    if (!body_ok(req, body, sizeof(body))) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
        return ESP_FAIL;
    }
    httpd_query_key_value(body, "pulse", pulse, sizeof(pulse));
    httpd_query_key_value(body, "partial", partial, sizeof(partial));

    esp_err_t err = tuning_save(strtoul(pulse, NULL, 10), strtoul(partial, NULL, 10));

    send_page_head(req);
    if (err == ESP_OK) {
        CHUNK(req, "<p>Saved: pulse %lu ms, partial delay %lu ms.</p>",
              (unsigned long)s_pulse_ms, (unsigned long)s_partial_ms);
    } else if (err == ESP_ERR_INVALID_ARG) {
        httpd_resp_sendstr_chunk(req, "<p>Rejected: out of range.</p>");
    } else {
        CHUNK(req, "<p>Failed: %s</p>", esp_err_to_name(err));
    }
    httpd_resp_sendstr_chunk(req, "<p><a class=btn href='/'>Back</a></p>");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static esp_err_t autoclose_post(httpd_req_t *req)
{
    char body[200], on[4] = {0}, start[16] = {0}, end[16] = {0}, delay[8] = {0}, day[8] = {0};
    if (!body_ok(req, body, sizeof(body))) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
        return ESP_FAIL;
    }
    httpd_query_key_value(body, "on", on, sizeof(on));
    httpd_query_key_value(body, "start", start, sizeof(start));
    httpd_query_key_value(body, "end", end, sizeof(end));
    httpd_query_key_value(body, "delay", delay, sizeof(delay));
    httpd_query_key_value(body, "day", day, sizeof(day));   /* missing = 0, day closing off */

    int a = parse_hhmm(start), b = parse_hhmm(end);
    long d = strtol(delay, NULL, 10), dd = strtol(day, NULL, 10);
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (a >= 0 && b >= 0 && d >= 1 && d <= 120 && dd >= 0 && dd <= 120) {
        autoclose_cfg_t c = { on[0] == '1', (uint16_t)a, (uint16_t)b, (uint16_t)d, (uint16_t)dd };
        err = autoclose_save(&c);
    }

    send_page_head(req);
    if (err == ESP_OK) {
        char sa[8], sb[8];
        fmt_hhmm(sa, sizeof(sa), s_ac_cfg.start_min);
        fmt_hhmm(sb, sizeof(sb), s_ac_cfg.end_min);
        ESP_LOGI(TAG, "Auto-close %s, %s-%s after %u min, else after %u min",
                 s_ac_cfg.enabled ? "ON" : "off", sa, sb, s_ac_cfg.delay_min,
                 s_ac_cfg.day_delay_min);
        CHUNK(req, "<p>Saved: auto-close <b>%s</b>, %s to %s after %u min open, "
                   "otherwise after %u min (0 = never).</p>",
              s_ac_cfg.enabled ? "on" : "off", sa, sb, s_ac_cfg.delay_min,
              s_ac_cfg.day_delay_min);
    } else if (err == ESP_ERR_INVALID_ARG) {
        httpd_resp_sendstr_chunk(req, "<p>Rejected: times must be HH:MM, night minutes 1-120, day 0-120.</p>");
    } else {
        CHUNK(req, "<p>Failed: %s</p>", esp_err_to_name(err));
    }
    httpd_resp_sendstr_chunk(req, "<p><a class=btn href='/'>Back</a></p>");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static esp_err_t scan_get(httpd_req_t *req)
{
    uint16_t n = 0;
    static wifi_ap_record_t recs[20];
    char esc[200];

    send_page_head(req);
    /* Blocking scan. Briefly interrupts the STA link, which is fine here. */
    if (esp_wifi_scan_start(NULL, true) == ESP_OK) {
        n = sizeof(recs) / sizeof(recs[0]);
        esp_wifi_scan_get_ap_records(&n, recs);
        qsort(recs, n, sizeof(recs[0]), by_rssi_desc);   /* strongest first */
    }
    CHUNK(req, "<h3>%u networks visible from the gate box</h3>", n);
    if (n == 0) {
        httpd_resp_sendstr_chunk(req,
            "<p>Nothing at all. Either the scan failed, or the box is out of range of "
            "everything - which is the answer you were looking for.</p>"
            "<p><a class=btn href='/scan'>Scan again</a><a class=btn href='/'>Back</a></p>");
        httpd_resp_sendstr_chunk(req, NULL);
        return ESP_OK;
    }

    /* Pick one, type the password, connect. Same POST target as the manual
     * form on the status page. */
    httpd_resp_sendstr_chunk(req, "<form method=post action=/wifi>");
    CHUNK(req, "<input type=hidden name=t value='%s'>", s_token);
    httpd_resp_sendstr_chunk(req, "<select name=ssid>");
    for (uint16_t i = 0; i < n; i++) {
        if (recs[i].ssid[0] == 0) {
            continue;           /* hidden SSID, nothing to select */
        }
        /* SSIDs are whatever the neighbours decided to broadcast. */
        html_escape((char *)recs[i].ssid, esc, sizeof(esc));
        CHUNK_BIG(req, "<option value='%s'>%s  (%d dBm)</option>", esc, esc, recs[i].rssi);
    }
    httpd_resp_sendstr_chunk(req,
        "</select><input name=pass type=password placeholder='password'>"
        "<button type=submit>Connect</button></form>");

    httpd_resp_sendstr_chunk(req, "<table>");
    for (uint16_t i = 0; i < n; i++) {
        html_escape((char *)recs[i].ssid, esc, sizeof(esc));
        CHUNK(req, "<tr><td>%s</td><td>%d dBm, ch %d</td></tr>",
              recs[i].ssid[0] ? esc : "(hidden)", recs[i].rssi, recs[i].primary);
    }
    httpd_resp_sendstr_chunk(req, "</table>"
        "<p><a class=btn href='/scan'>Scan again</a><a class=btn href='/'>Back</a></p>");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static esp_err_t log_get(httpd_req_t *req)
{
    /* Snapshot under lock so a concurrent log write can't tear the read. */
    static char snap[LOG_BUF_SIZE + 1];
    size_t head, total;

    portENTER_CRITICAL(&s_log_lock);
    head = s_log_head;
    total = s_log_wrapped ? LOG_BUF_SIZE : head;
    if (s_log_wrapped) {
        memcpy(snap, s_log_buf + head, LOG_BUF_SIZE - head);
        memcpy(snap + LOG_BUF_SIZE - head, s_log_buf, head);
    } else {
        memcpy(snap, s_log_buf, head);
    }
    portEXIT_CRITICAL(&s_log_lock);
    snap[total] = '\0';

    bool auto_refresh = wants_auto_refresh(req);

    send_page_head(req);
    if (auto_refresh) {
        httpd_resp_sendstr_chunk(req, "<meta http-equiv=refresh content=3>");
    }
    CHUNK(req, "<p><a class=btn href='/'>Back</a><a class=btn href='/log'>Refresh</a>"
               "<a class=btn href='%s'>%s</a></p>"
               "<p>Oldest first, newest at the bottom. Holds the last %d bytes.</p><pre>",
          auto_refresh ? "/log" : "/log?auto=1",
          auto_refresh ? "Stop live view" : "Live view 3s",
          LOG_BUF_SIZE);
    /* Log lines quote SSIDs and other outside text, so escape on the way out.
     * Escaped in slices to keep the stack buffer small; bytes >= 0x80 pass
     * through untouched, so UTF-8 split across slices still reassembles. */
    char slice[128], esc[sizeof(slice) * 6 + 1];
    for (size_t off = 0; off < total; off += sizeof(slice) - 1) {
        size_t n = total - off < sizeof(slice) - 1 ? total - off : sizeof(slice) - 1;
        memcpy(slice, snap + off, n);
        slice[n] = '\0';
        html_escape(slice, esc, sizeof(esc));
        httpd_resp_sendstr_chunk(req, esc);
    }
    httpd_resp_sendstr_chunk(req, "</pre>"
        "<script>var p=document.querySelector('pre');p.scrollTop=p.scrollHeight;"
        "window.scrollTo(0,document.body.scrollHeight);</script>");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static void reboot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

/* "New link key": the old key stops working at once (/go and /status). */
static esp_err_t linkkey_post(httpd_req_t *req)
{
    char body[64], k[sizeof(s_link_key)];
    if (!body_ok(req, body, sizeof(body))) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
        return ESP_FAIL;
    }
    nvs_handle_t h;
    bool ok = nvs_open(DIAG_NVS_NS, NVS_READWRITE, &h) == ESP_OK;
    if (ok) {
        ok = link_key_new(h, k);
        nvs_close(h);
    }
    if (ok) {
        memcpy(s_link_key, k, sizeof(s_link_key));    /* /go and /status run in this httpd task too */
        ESP_LOGW(TAG, "Link key rotated from the local page");
    }
    memset(k, 0, sizeof(k));
    send_page_head(req);
    httpd_resp_sendstr_chunk(req, ok
        ? "<p>New link key made; the old one no longer works.</p>"
          "<p>Copy the new one-tap links from the status page, and enter the new key "
          "(the part after <code>k=</code>) on the LoRa relay page under Gates, then press Test.</p>"
          "<p><a class=btn href='/'>Back</a></p>"
        : "<p>Could not save a new key: the old one still works.</p><p><a class=btn href='/'>Back</a></p>");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static esp_err_t reboot_post(httpd_req_t *req)
{
    char body[64];
    if (!body_ok(req, body, sizeof(body))) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
        return ESP_FAIL;
    }
    httpd_resp_sendstr(req, "Rebooting. Rejoin the AP in ~20s.");
    xTaskCreate(reboot_task, "diag_reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

/* ---------------------------------------------------------------
 * AP + server bring-up, and the APSTA reconciler
 * --------------------------------------------------------------- */
static wifi_config_t s_ap_cfg;
static httpd_handle_t s_httpd;

static void diag_apply_ap_config(void)
{
    strlcpy((char *)s_ap_cfg.ap.password, s_ap_pass, sizeof(s_ap_cfg.ap.password));
    s_ap_cfg.ap.ssid_hidden = s_ap_hidden ? 1 : 0;
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &s_ap_cfg);
}

static void ensure_ap(void)
{
    wifi_mode_t mode;
    if (esp_wifi_get_mode(&mode) != ESP_OK || mode == WIFI_MODE_APSTA) {
        return;
    }
    ESP_LOGW(TAG, "Wi-Fi mode drifted to %d, restoring diagnostic AP", mode);
    diag_apply_ap_config();
}

/* Seconds RainMaker's MQTT session has been down, 0 when it is up. */
static int64_t mqtt_down_secs(void)
{
    if (s_mqtt_connected || s_mqtt_down_since_us == 0) {
        return 0;
    }
    return (esp_timer_get_time() - s_mqtt_down_since_us) / 1000000;
}

static void mqtt_stall_watchdog(void)
{
    if (mqtt_down_secs() < MQTT_STALL_REBOOT_S) {
        return;
    }
    if (s_mqtt_reboots >= MQTT_STALL_MAX_REBOOTS) {
        return;         /* rebooting is not helping; stop churning the log */
    }

    /* Only while the Wi-Fi link is actually up - if it is down, this is an
     * ordinary outage and a reboot fixes nothing. */
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return;
    }

    /* Never mid-command: a reset with a relay energised would leave the gate
     * controller holding an input. Wait for the next tick instead. */
    if (gate_get_state() != GATE_STATE_IDLE || gate_get_movement() != GATE_MOVE_NONE) {
        ESP_LOGW(TAG, "MQTT stalled but the gate is busy - deferring reboot");
        return;
    }

    s_mqtt_reboots++;
    nvs_handle_t h;
    if (nvs_open(DIAG_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, DIAG_NVS_MQTTRB_KEY, s_mqtt_reboots);
        nvs_commit(h);
        nvs_close(h);
    }

    ESP_LOGE(TAG, "!!! MQTT STALL WATCHDOG !!! Wi-Fi up (RSSI %d) but RainMaker "
                  "down for %llds. Rebooting (%d of %d).",
             ap.rssi, mqtt_down_secs(), s_mqtt_reboots, MQTT_STALL_MAX_REBOOTS);
    vTaskDelay(pdMS_TO_TICKS(200));     /* let the log line reach the UART */
    esp_restart();
}

/* Forgive the reboot streak only once a session has proved it can hold. */
static void mqtt_streak_review(void)
{
    if (!s_mqtt_connected || s_mqtt_reboots == 0 || s_mqtt_up_since_us == 0) {
        return;
    }
    if ((esp_timer_get_time() - s_mqtt_up_since_us) / 1000000 < MQTT_STABLE_S) {
        return;
    }
    ESP_LOGI(TAG, "MQTT stable for %ds, clearing watchdog reboot streak (was %d)",
             MQTT_STABLE_S, s_mqtt_reboots);
    s_mqtt_reboots = 0;
    nvs_handle_t h;
    if (nvs_open(DIAG_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, DIAG_NVS_MQTTRB_KEY, 0);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void diag_tick(void *arg)
{
    ensure_ap();
    mqtt_streak_review();
    mqtt_stall_watchdog();
}

void diag_start(const char *name)
{
    if (s_httpd) {
        return;
    }

    /* The AP netif only exists if the SDK created it during provisioning. */
    if (!esp_netif_get_handle_from_ifkey("WIFI_AP_DEF")) {
        esp_netif_create_default_wifi_ap();
    }

    strlcpy(s_node_name, name ? name : "Gate", sizeof(s_node_name));
    html_escape(s_node_name, s_node_esc, sizeof(s_node_esc));

    s_mqtt_down_since_us = esp_timer_get_time();
    nvs_handle_t nh;
    if (nvs_open(DIAG_NVS_NS, NVS_READONLY, &nh) == ESP_OK) {
        nvs_get_u8(nh, DIAG_NVS_MQTTRB_KEY, &s_mqtt_reboots);
        nvs_close(nh);
    }

    ap_pass_load();
    ap_hidden_load();
    link_key_load();
    tuning_load();
    autoclose_load();
    token_init();

    slugify(s_node_name, (char *)s_ap_cfg.ap.ssid, sizeof(s_ap_cfg.ap.ssid), false);
    if (s_ap_cfg.ap.ssid[0] == 0) {
        strlcpy((char *)s_ap_cfg.ap.ssid, "Gate", sizeof(s_ap_cfg.ap.ssid));
    }
    s_ap_cfg.ap.ssid_len = strlen((char *)s_ap_cfg.ap.ssid);
    s_ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    s_ap_cfg.ap.max_connection = 2;
    s_ap_cfg.ap.channel = 1;    /* follows the STA channel once connected */
    diag_apply_ap_config();

    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, diag_event_handler, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, diag_event_handler, NULL);
    esp_event_handler_register(RMAKER_COMMON_EVENT, ESP_EVENT_ANY_ID, diag_event_handler, NULL);

    httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
    hcfg.lru_purge_enable = true;
    hcfg.max_uri_handlers = 13;
    /* esp_http_server reserves 3 more sockets on top of this, so the default 7
     * lays claim to the whole lwIP pool and leaves nothing for MQTT or the OTA
     * download - which is exactly how an OTA fails with ESP_ERR_HTTP_CONNECT.
     * One phone on a diagnostic page does not need more than this. */
    hcfg.max_open_sockets = 3;
    if (httpd_start(&s_httpd, &hcfg) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start diagnostic HTTP server");
        return;
    }

    static const httpd_uri_t uris[] = {
        { .uri = "/",       .method = HTTP_GET,  .handler = root_get },
        { .uri = "/scan",   .method = HTTP_GET,  .handler = scan_get },
        { .uri = "/log",    .method = HTTP_GET,  .handler = log_get },
        { .uri = "/cmd",    .method = HTTP_POST, .handler = cmd_post },
        { .uri = "/go",     .method = HTTP_GET,  .handler = go_get },
        { .uri = "/status", .method = HTTP_GET,  .handler = status_get },
        { .uri = "/wifi",   .method = HTTP_POST, .handler = wifi_post },
        { .uri = "/appass", .method = HTTP_POST, .handler = appass_post },
        { .uri = "/tune",   .method = HTTP_POST, .handler = tune_post },
        { .uri = "/autoclose", .method = HTTP_POST, .handler = autoclose_post },
        { .uri = "/aphide", .method = HTTP_POST, .handler = aphide_post },
        { .uri = "/reboot", .method = HTTP_POST, .handler = reboot_post },
        { .uri = "/linkkey", .method = HTTP_POST, .handler = linkkey_post },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_httpd, &uris[i]);
    }

    /* Same server, both interfaces: httpd binds INADDR_ANY, so the page is
     * already reachable on the house network once the node has an IP. These
     * just make it findable without hunting for the IP. */
    slugify(s_node_name, s_hostname, sizeof(s_hostname), true);
    if (s_hostname[0] == 0) {
        strlcpy(s_hostname, "gate-node", sizeof(s_hostname));
    }
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta) {
        esp_netif_set_hostname(sta, s_hostname);
    }
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(s_hostname);
        mdns_instance_name_set(name ? name : "Gate Node");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    } else {
        ESP_LOGW(TAG, "mDNS init failed; page is still on the node's IP");
    }

    /* ponytail: 30s poll instead of hooking every SDK path that resets the
     * Wi-Fi mode. Upgrade to event hooks only if AP downtime ever matters. */
    const esp_timer_create_args_t targs = {
        .callback = diag_tick,
        .name = "diag_tick",
    };
    esp_timer_handle_t t;
    if (esp_timer_create(&targs, &t) == ESP_OK) {
        esp_timer_start_periodic(t, 30 * 1000000ULL);
    }
    const esp_timer_create_args_t acargs = {
        .callback = autoclose_tick,
        .name = "autoclose",
    };
    if (esp_timer_create(&acargs, &t) == ESP_OK) {
        esp_timer_start_periodic(t, AUTOCLOSE_TICK_S * 1000000ULL);
    }

    ESP_LOGI(TAG, "Diagnostic AP up: SSID '%s' -> http://%s/ (password: %s)",
             (char *)s_ap_cfg.ap.ssid, DIAG_AP_IP,
             s_ap_pass_is_bootstrap ? "BOOTSTRAP DEFAULT - change it" : "per-node, set on this device");
    ESP_LOGI(TAG, "Same page on the house network: http://%s.local/", s_hostname);
}
