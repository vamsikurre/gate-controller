/*
 * relay_web.c — config page: remotes (last use, battery, signal, keys, enable),
 * gates (IP, link key, test), Wi-Fi, TX power, page password, reboot, reset.
 *
 * Every URL needs HTTP Basic auth (any user, the page password: RELAY_PAGE_PASS until changed). Every POST needs
 * the per-boot token `t` from the page's forms (CSRF). POSTs answer 303 to "/"
 * except "new key", whose reply is the only place the key is ever shown.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_wifi.h"
#include "qrcode.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "relay_config.h"
#include "relay_logic.h"
#include "relay_web.h"
#include "remote_logic.h"
#include "web_util.h"

static const char *TAG = "web";

#define SYNCED_EPOCH 1735689600
#define BODY_MAX     512

static char s_token[17];
static char s_flash[192];          /* one-shot message for the next page view (already escaped) */
static bool s_flash_err;

static void no_framing(httpd_req_t *req);

static const char *const GATE_NAME[] = { "front", "back" };
static const char *const CMD_NAME[] = { "OPEN", "CLOSE", "PARTIAL" };
static const char *const RES_NAME[] = { "-", "moving", "busy", "gate unreachable", "open", "closed", "stopped", "fault" };

/* ------------------------------------------------------------------ helpers */

static void flash(bool err, const char *fmt, ...)
{
    char raw[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(raw, sizeof raw, fmt, ap);
    va_end(ap);
    wu_html_escape(raw, s_flash, sizeof s_flash);
    s_flash_err = err;
}

static void out(httpd_req_t *req, const char *fmt, ...)
{
    char buf[640];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n >= (int)sizeof buf) ESP_LOGE(TAG, "page chunk truncated (%d bytes): %.40s", n, fmt);
    httpd_resp_sendstr_chunk(req, buf);
}

static const char *esc(const char *in, char *buf, size_t cap)
{
    wu_html_escape(in, buf, cap);
    return buf;
}

static bool authed(httpd_req_t *req)
{
    char hdr[200] = {0};
    size_t len = httpd_req_get_hdr_value_len(req, "Authorization");
    if (len > 0 && len < sizeof hdr &&
        httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof hdr) == ESP_OK) {
        char pass[64];
        cfg_page_pass(pass);
        bool ok = wu_auth_ok(hdr, pass);
        memset(pass, 0, sizeof pass);
        if (ok) return true;
    }
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"LoRa Relay\"");
    httpd_resp_sendstr(req, "password required");
    return false;
}

/* Authenticated POST with a valid token: body read into buf. */
static bool post_ok(httpd_req_t *req, char *buf, size_t cap)
{
    if (!authed(req)) return false;
    if (req->content_len >= cap) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "too long");
        return false;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, buf + got, req->content_len - got);
        if (n <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "read failed");
            return false;
        }
        got += n;
    }
    buf[got] = '\0';
    char t[sizeof s_token];
    if (!wu_form_get(buf, "t", t, sizeof t) || strcmp(t, s_token) != 0) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "stale page: reload and try again");
        return false;
    }
    return true;
}

static esp_err_t back_home(httpd_req_t *req)
{
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    no_framing(req);
    return httpd_resp_sendstr(req, "");
}

static int form_int(const char *body, const char *key, int lo, int hi, int fallback)
{
    char v[8];
    if (!wu_form_get(body, key, v, sizeof v) || v[0] == '\0') return fallback;
    for (const char *p = v; *p; p++) {
        if ((*p < '0' || *p > '9') && !(p == v && *p == '-')) return fallback;
    }
    int n = atoi(v);
    return n < lo || n > hi ? fallback : n;
}

static void no_framing(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Content-Security-Policy", "frame-ancestors 'none'");
}

static void page_start(httpd_req_t *req, const char *title)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    no_framing(req);
    char esc_title[64];
    out(req, "<!doctype html><html><head><meta charset=utf-8>"
             "<meta name=viewport content='width=device-width,initial-scale=1'><title>%s</title>",
        esc(title, esc_title, sizeof esc_title));
    /* constant head: sent as-is, never through out()'s buffer */
    httpd_resp_sendstr_chunk(req, "<style>"
             "body{font-family:system-ui,sans-serif;margin:16px;max-width:760px;color:#222;background:#fafafa}"
             "h1{font-size:1.3em}h2{font-size:1.05em;margin-top:1.4em;border-bottom:1px solid #ccc}"
             ".card{background:#fff;border:1px solid #ddd;border-radius:8px;padding:10px;margin:8px 0}"
             ".muted{color:#777}.low{color:#b00;font-weight:bold}.ok{color:#070}"
             ".msg{padding:8px;border-radius:6px;background:#e8f4e8}.err{background:#fbe3e3}"
             "input[type=text],input[type=password],input[type=number]{width:12em}"
             "form{display:inline-block;margin:4px 6px 4px 0}button{padding:4px 10px}"
             "code{word-break:break-all}.tw{overflow-x:auto}"
             "table{border-collapse:collapse;background:#fff;width:100%}"
             "th,td{border:1px solid #ddd;padding:5px 7px;text-align:left;vertical-align:top;font-size:.92em}"
             "th{background:#f0f0f0}</style></head><body>");
}

static void hidden_token(httpd_req_t *req)
{
    out(req, "<input type=hidden name=t value='%s'>", s_token);
}

/* ------------------------------------------------------------------ GET / */

/* "05 Dec 17:26<br>2 h ago", "3 min ago (since boot)" or "before last reboot". */
static void when_text(const remote_rec_t *r, time_t now, int64_t up, char *when, size_t cap)
{
    char ago[24];
    if (r->last_time) {
        struct tm tm;
        time_t t = (time_t)r->last_time;
        localtime_r(&t, &tm);
        strftime(when, cap, "%d %b %H:%M", &tm);
        if (now >= SYNCED_EPOCH) {
            wu_ago(r->last_time, now, ago, sizeof ago);
            strncat(when, "<br><span class=muted>", cap - strlen(when) - 1);
            strncat(when, ago, cap - strlen(when) - 1);
            strncat(when, "</span>", cap - strlen(when) - 1);
        }
    } else if (r->last_uptime_s >= 0 && r->last_uptime_s <= up) {
        wu_ago(r->last_uptime_s, up, ago, sizeof ago);
        snprintf(when, cap, "%s (since boot)", ago);
    } else {
        snprintf(when, cap, "before last reboot");
    }
}

/* The relay's own buttons (and console): last local press, shown once used. */
static void local_row(httpd_req_t *req, time_t now, int64_t up)
{
    remote_rec_t r;
    rec_get(LOCAL_RID, &r);
    if (!r.seen) return;
    char when[96];
    when_text(&r, now, up, when, sizeof when);
    out(req, "<tr><td><b>Relay buttons</b></td><td><span class=muted>on the relay</span></td><td class=muted>USB</td>"
             "<td>%s<br>%s %s &rarr; %s</td><td colspan=2></td></tr>", when,
        GATE_NAME[r.gate & 1], CMD_NAME[r.cmd < 3 ? r.cmd : 0], RES_NAME[r.result < 8 ? r.result : 0]);
}

/* One row of the remotes table: everything heard from the remote on its last press. */
static void remote_row(httpd_req_t *req, int rid, const relay_cfg_t *c, time_t now, int64_t up)
{
    remote_rec_t r;
    rec_get(rid, &r);
    char en[24 * 6 + 1];
    out(req, "<tr><td><b>%s</b> <span class=muted>#%d</span></td><td>%s</td>", esc(c->rname[rid - 1], en, sizeof en), rid,
        c->renabled[rid - 1] ? "<span class=ok>enabled</span>" : "<span class=low>DISABLED</span>");
    if (!r.seen) {
        out(req, "<td colspan=4 class=muted>not heard from yet</td></tr>");
        return;
    }
    char when[96];
    when_text(&r, now, up, when, sizeof when);
    if (r.batt_mv < 1000) {
        out(req, "<td class=muted>no reading</td>");
    } else {
        rm_batt_t b = rm_batt_classify(r.batt_mv);
        out(req, "<td><b%s>%d%%</b> <span class=muted>%u.%02u V</span>%s</td>",
            b == RM_BATT_OK ? "" : " class=low", rm_batt_percent(r.batt_mv), r.batt_mv / 1000, (r.batt_mv % 1000) / 10,
            b == RM_BATT_CUTOFF_STATE ? " <span class=low>CUTOFF</span>" : b == RM_BATT_LOW_STATE ? " <span class=low>LOW</span>" : "");
    }
    out(req, "<td>%s<br>%s %s &rarr; %s</td>", when,
        GATE_NAME[r.gate & 1], CMD_NAME[r.cmd < 3 ? r.cmd : 0], RES_NAME[r.result < 8 ? r.result : 0]);
    if (r.via_ip) out(req, "<td>Wi-Fi from %u.%u.%u.%u</td>", r.via_ip & 255, (r.via_ip >> 8) & 255, (r.via_ip >> 16) & 255, r.via_ip >> 24);
    else out(req, "<td>%d dBm<br><span class=muted>%d dB SNR</span></td>", r.rssi, r.snr);
    uint8_t mine[4] = { 0 };
    char fwhex[9];
    wu_fw_hex(r.fw, fwhex);
    bool known = wu_fw_from_version(esp_app_get_description()->version, mine) && (r.fw[0] | r.fw[1] | r.fw[2] | r.fw[3]);
    out(req, "<td><code>%s</code>%s</td></tr>", fwhex,
        !known ? "" : memcmp(mine, r.fw, 4) == 0 ? "<br><span class=ok>same as relay</span>"
                                                 : "<br><span class=low>differs</span>");
}

/* A remote's controls: enable, keys, name and radio settings. */
static void remote_card(httpd_req_t *req, int rid, const relay_cfg_t *c)
{
    remote_rec_t r;
    rec_get(rid, &r);
    char en[24 * 6 + 1];
    out(req, "<div class=card><b>%s</b> <span class=muted>#%d</span><br>", esc(c->rname[rid - 1], en, sizeof en), rid);
    out(req, "<form method=post action=/remote>");
    hidden_token(req);
    out(req, "<input type=hidden name=r value=%d><input type=hidden name=a value=%s>"
             "<button>%s</button></form>", rid, c->renabled[rid - 1] ? "disable" : "enable",
        c->renabled[rid - 1] ? "Disable" : "Enable");
    out(req, "<form method=post action=/remote onsubmit=\"return confirm('This remote stops working until it is paired again with the new code. Continue?')\">");
    hidden_token(req);
    out(req, "<input type=hidden name=r value=%d><input type=hidden name=a value=newkey><button>New key</button></form>", rid);
    out(req, "<form method=post action=/remote>");
    hidden_token(req);
    out(req, "<input type=hidden name=r value=%d><input type=hidden name=a value=setkey>"
             "<input type=text name=k placeholder='%d-&lt;32 hex&gt;' maxlength=40> <button>Set key</button></form>", rid, rid);
    out(req, "<form method=post action=/remote>");
    hidden_token(req);
    out(req, "<input type=hidden name=r value=%d><input type=hidden name=a value=rename>"
             "<input type=text name=n value='%s' maxlength=24> <button>Rename</button></form>", rid, en);
    out(req, "<form method=post action=/remote onsubmit=\"return confirm('Remove this remote? It stops working and its number is freed.')\">");
    hidden_token(req);
    out(req, "<input type=hidden name=r value=%d><input type=hidden name=a value=remove><button>Remove</button></form>", rid);

    const rm_settings_t *w = &c->rset[rid - 1];
    const char *state = w->ver == 0 ? (r.sver != 0 ? "<span class=muted>not set here; the remote holds earlier settings</span>"
                                                    : "<span class=muted>not set: remote uses its defaults (20 dBm, 400 ms)</span>")
                      : r.sver == w->ver ? "<span class=ok>applied &#10003;</span>"
                      : "<span class=low>pending</span> <span class=muted>(applies after the remote's next press)</span>";
    rn_list_t nl;
    cfg_nets_get(&nl);
    if (nl.ver != 0 && r.nver == nl.ver) out(req, "<br><span class=ok>list v%u applied &#10003;</span>", nl.ver);
    out(req, "<br><form method=post action=/rset>");
    hidden_token(req);
    out(req, "<input type=hidden name=r value=%d>Remote TX <input type=number name=dbm min=2 max=22 value=%d> dBm "
             "double-click <input type=number name=dc min=200 max=1000 step=50 value=%u> ms "
             "<button>Save</button></form> %s</div>", rid, w->tx_dbm, w->dclick_ms, state);
}

static esp_err_t root_get(httpd_req_t *req)
{
    if (!authed(req)) return ESP_OK;
    relay_cfg_t c;
    cfg_get(&c);
    time_t now = time(NULL);
    int64_t up = esp_timer_get_time() / 1000000;
    char e1[160], e2[80];

    page_start(req, "LoRa Relay");
    char clock[40] = "clock not synced yet";
    if (now >= SYNCED_EPOCH) {
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(clock, sizeof clock, "%d %b %Y %H:%M", &tm);
    }
    char ver[64], hs[64] = "";
    int left = relay_ap_manual_left_s();
    if (left > 0) snprintf(hs, sizeof hs, " &middot; hotspot LoRa-Relay on (buttons, %d min left)", (left + 59) / 60);
    out(req, "<h1>LoRa Relay</h1><p class=muted>firmware <code>%s</code> &middot; %s &middot; %s%s &middot; <a href=/log>Log</a></p>",
        esc(esp_app_get_description()->version, ver, sizeof ver), clock,
        relay_wifi_connected() ? "house Wi-Fi connected"
        : relay_ap_active() ? "no house Wi-Fi: running hotspot LoRa-Relay" : "connecting to Wi-Fi...", hs);
    if (s_flash[0]) {
        out(req, "<p class='msg%s'>%s</p>", s_flash_err ? " err" : "", s_flash);
        s_flash[0] = '\0';
    }

    out(req, "<h2>Remotes</h2>");
    int shown = 0;
    out(req, "<div class=tw><table><tr><th>Remote</th><th>Status</th><th>Battery</th>"
             "<th>Last used</th><th>Signal</th><th>Firmware</th></tr>");
    local_row(req, now, up);
    for (int rid = 1; rid <= RELAY_MAX_REMOTES; rid++) {
        if (c.ruse[rid - 1]) { remote_row(req, rid, &c, now, up); shown++; }
    }
    if (!shown) out(req, "<tr><td colspan=6 class=muted>No remotes yet.</td></tr>");
    out(req, "</table></div><p class=muted>From each remote's last press: a sleeping remote can't be asked.</p>");
    for (int rid = 1; rid <= RELAY_MAX_REMOTES; rid++)
        if (c.ruse[rid - 1]) remote_card(req, rid, &c);
    out(req, "<div class=card><form method=post action=/remote>");
    hidden_token(req);
    out(req, "<input type=hidden name=a value=add>Add remote: <input type=text name=n placeholder='name, e.g. Amma' maxlength=24 required> "
             "<button>Add</button></form></div>");

    rn_list_t nl;
    cfg_nets_get(&nl);
    out(req, "<h2>Wi-Fi networks for remotes</h2><div class=card>");
    if (nl.ver == 0) out(req, "<span class=muted>No list yet: remotes only use LoRa.</span><br>");
    else out(req, "<span class=muted>List version %u &middot; relay at %u.%u.%u.%u</span><br>", nl.ver,
             nl.relay_ip[0], nl.relay_ip[1], nl.relay_ip[2], nl.relay_ip[3]);
    for (int i = 0; i < nl.n; i++) {
        out(req, "<form method=post action=/nets>");
        hidden_token(req);
        out(req, "%s <input type=hidden name=a value=del><input type=hidden name=i value=%d><button>Remove</button></form><br>",
            esc(nl.net[i].ssid, e1, sizeof e1), i);
    }
    out(req, "<form method=post action=/nets>");
    hidden_token(req);
    out(req, "<input type=hidden name=a value=add>SSID <input type=text name=ssid maxlength=32 required> "
             "password <input type=password name=pass placeholder='(empty keeps the stored one)' maxlength=63> "
             "<button>Add</button></form><br><span class=muted>Up to %d networks. Same SSID replaces it. "
             "Remotes try these over Wi-Fi when LoRa gets no answer. Passwords are never shown.</span></div>", RN_MAX);

    out(req, "<h2>Gates</h2>");
    for (int g = 0; g < 2; g++) {
        out(req, "<div class=card><b>%s gate</b><br><form method=post action=/gate>", GATE_NAME[g]);
        hidden_token(req);
        out(req, "<input type=hidden name=g value=%d>IP <input type=text name=ip value='%s'> "
                 "link key <input type=password name=key placeholder='(unchanged)' maxlength=32> "
                 "<button>Save</button></form>", g, esc(c.gate_ip[g], e1, sizeof e1));
        out(req, "<form method=post action=/gatetest>");
        hidden_token(req);
        out(req, "<input type=hidden name=g value=%d><button>Test</button></form></div>", g);
    }

    out(req, "<h2>Wi-Fi</h2><div class=card><form method=post action=/wifi>");
    hidden_token(req);
    out(req, "SSID <input type=text name=ssid value='%s' maxlength=32> "
             "password <input type=password name=pass placeholder='(unchanged)' maxlength=63> "
             "<button>Save</button></form> <a href=/scan>Scan for networks</a><br><span class=muted>Applies after reboot. The relay joins the strongest of this and the "
             "networks for remotes; once joined, this one is added to that list. If the relay "
             "cannot join for 60 s it runs hotspot LoRa-Relay (page password) at http://192.168.4.1/</span></div>",
        esc(c.wifi_ssid, e2, sizeof e2));

    out(req, "<h2>Radio</h2><div class=card><form method=post action=/radio>");
    hidden_token(req);
    out(req, "Relay TX power <input type=number name=dbm min=2 max=22 value=%d> dBm "
             "<button>Save</button></form><br><span class=muted>Applies after reboot. Remotes keep their own power.</span></div>",
        c.tx_dbm);

    out(req, "<h2>Page password</h2><div class=card><form method=post action=/pass autocomplete=off>");
    hidden_token(req);
    out(req, "current <input type=password name=cur maxlength=63 required> "
             "new <input type=password name=new minlength=8 maxlength=63 required> "
             "again <input type=password name=new2 minlength=8 maxlength=63 required> "
             "<button>Change</button></form><br><span class=muted>8-63 characters (no accents). Also the "
             "LoRa-Relay hotspot's Wi-Fi password. Your browser asks for the new one right after. "
             "Forgotten: <code>config reset</code> on the USB console, or reflash.</span></div>");

    out(req, "<h2>System</h2><div class=card><form method=post action=/reboot>");
    hidden_token(req);
    out(req, "<button>Reboot</button></form><form method=post action=/reset "
             "onsubmit=\"return confirm('Put Wi-Fi, gates, TX power and the page password back to the firmware defaults and reboot?')\">");
    hidden_token(req);
    out(req, "<input type=hidden name=c value=1><button>Reset to defaults</button></form><br>"
             "<span class=muted>Reset keeps remote keys and enabled/disabled, so a revoked remote stays revoked.</span></div>");
    out(req, "</body></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

/* ------------------------------------------------------------------ POSTs */

/* A new pairing code waits here for one GET /pair, so a reload or Back on that page can
 * never resubmit the form (adding a second remote, or re-keying the one just paired). */
static char s_pair_code[WU_PAIRING_LEN], s_pair_name[25];

static esp_err_t show_pairing(httpd_req_t *req, int rid, const char *name, const uint8_t key[16])
{
    wu_pairing_code((uint8_t)rid, key, s_pair_code);
    snprintf(s_pair_name, sizeof s_pair_name, "%s", name);
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/pair");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    no_framing(req);
    return httpd_resp_sendstr(req, "");
}

/* QR of the pairing link as an SVG; esp_qrcode's callback has no context, so the request
 * rides in a static (httpd serves one request at a time). */
static httpd_req_t *s_qr_req;

static void qr_svg(esp_qrcode_handle_t q)
{
    int n = esp_qrcode_get_size(q);
    out(s_qr_req, "<svg viewBox='-4 -4 %d %d' width=260 height=260 shape-rendering=crispEdges "
                  "style='background:#fff;display:block'><path d='", n + 8, n + 8);
    bool row[177];
    char d[600];
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) row[x] = esp_qrcode_get_module(q, x, y);
        if (wu_svg_row(row, n, y, d, sizeof d)) out(s_qr_req, "%s", d);
    }
    out(s_qr_req, "'/></svg>");
}

/* The pairing code page: the only place a key is ever shown, and only once. */
static esp_err_t pair_get(httpd_req_t *req)
{
    if (!authed(req)) return ESP_OK;
    if (!s_pair_code[0]) {
        flash(true, "That pairing code was already shown. Press New key for a fresh one.");
        return back_home(req);
    }
    char en[24 * 6 + 1];   /* every byte may become &quot; */
    page_start(req, "Pairing code");
    out(req, "<h1>Pairing code for %s</h1><div class=card>", esc(s_pair_name, en, sizeof en));
    /* The remote's page reads the code from the link's #fragment: never sent over the air. */
    char link[64];
    snprintf(link, sizeof link, "http://192.168.4.1/#c=%s", s_pair_code);
    esp_log_level_set("QRCODE", ESP_LOG_WARN);   /* it logs the encoded text at INFO: the key */
    esp_qrcode_config_t qc = ESP_QRCODE_CONFIG_DEFAULT();
    qc.display_func = qr_svg;
    qc.max_qrcode_version = 6;
    qc.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
    s_qr_req = req;
    if (esp_qrcode_generate(&qc, link) != ESP_OK) out(req, "<p class=low>QR code failed: use the code below.</p>");
    memset(link, 0, sizeof link);
    out(req, "<p class=muted>Scan with the phone's camera <b>after</b> joining the remote's Wi-Fi.</p>");
    out(req, "<p><input type=text id=pc value='%s' readonly style='width:22em'> "
             "<button onclick=\"var e=document.getElementById('pc');e.select();document.execCommand('copy')\">Copy</button></p>", s_pair_code);
    memset(s_pair_code, 0, sizeof s_pair_code);
    out(req, "<p class=low>Shown only this once.</p>"
             "<ol><li>On the remote, hold OPEN and CLOSE together until the light turns cyan.</li>"
             "<li>On your phone, join Wi-Fi GateRemote-XXXX.</li>"
             "<li>Scan the QR code with the camera, or open http://192.168.4.1 and paste the code. Tap Save.</li></ol>"
             "<p><a href=/>Back to the relay page</a></p></div></body></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t remote_post(httpd_req_t *req)
{
    char body[BODY_MAX], a[12], k[48], n[64];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    if (!wu_form_get(body, "a", a, sizeof a)) {
        flash(true, "Bad request.");
        return back_home(req);
    }
    relay_cfg_t c;
    cfg_get(&c);
    if (!strcmp(a, "add")) {
        if (!wu_form_get(body, "n", n, sizeof n) || !wu_valid_name(n)) {
            flash(true, "Name must be 1-24 characters.");
            return back_home(req);
        }
        int i = rl_slot_lowest_free(c.ruse, RELAY_MAX_REMOTES);
        if (i < 0) {
            flash(true, "All %d remote slots are in use.", RELAY_MAX_REMOTES);
            return back_home(req);
        }
        rm_settings_t def = RM_SETTINGS_DEFAULT;
        uint8_t key[16];
        esp_fill_random(key, sizeof key);
        memcpy(c.rkey[i], key, 16);
        c.ruse[i] = c.renabled[i] = true;
        strcpy(c.rname[i], n);
        c.rset[i] = def;
        if (!cfg_set(&c)) {
            flash(true, "Could not save.");
            return back_home(req);
        }
        rec_clear(i + 1);
        ESP_LOGW(TAG, "remote %d added", i + 1);
        return show_pairing(req, i + 1, n, key);
    }
    int rid = form_int(body, "r", 1, RELAY_MAX_REMOTES, 0);
    if (!rid || !c.ruse[rid - 1]) {
        flash(true, "Bad request.");
        return back_home(req);
    }
    const char *nm = c.rname[rid - 1];
    if (!strcmp(a, "enable") || !strcmp(a, "disable")) {
        c.renabled[rid - 1] = !strcmp(a, "enable");
        bool ok = cfg_set(&c);
        flash(!ok, ok ? "%s %sd." : "Could not save.", nm, a);
        return back_home(req);
    }
    if (!strcmp(a, "rename")) {
        if (!wu_form_get(body, "n", n, sizeof n) || !wu_valid_name(n)) {
            flash(true, "Name must be 1-24 characters.");
            return back_home(req);
        }
        strcpy(c.rname[rid - 1], n);
        bool ok = cfg_set(&c);
        flash(!ok, ok ? "Renamed to %s." : "Could not save.", n);
        return back_home(req);
    }
    if (!strcmp(a, "remove")) {
        char was[25];
        strcpy(was, nm);
        rm_settings_t def = RM_SETTINGS_DEFAULT;
        memset(c.rkey[rid - 1], 0, 16);
        c.ruse[rid - 1] = false;
        c.renabled[rid - 1] = true;
        c.rname[rid - 1][0] = 0;
        c.rset[rid - 1] = def;
        bool ok = cfg_set(&c);
        if (ok) rec_clear(rid);
        flash(!ok, ok ? "%s removed." : "Could not save.", was);
        return back_home(req);
    }
    if (!strcmp(a, "setkey")) {
        uint8_t key[16], got;
        if (!wu_form_get(body, "k", k, sizeof k) || !wu_parse_pairing(k, &got, key) || got != rid) {
            flash(true, "Enter this remote's pairing code: %d- followed by 32 hex characters.", rid);
            return back_home(req);
        }
        memcpy(c.rkey[rid - 1], key, 16);
        bool ok = cfg_set(&c);
        flash(!ok, ok ? "%s key set." : "Could not save.", nm);
        return back_home(req);
    }
    if (!strcmp(a, "newkey")) {
        uint8_t key[16];
        esp_fill_random(key, sizeof key);
        memcpy(c.rkey[rid - 1], key, 16);
        if (!cfg_set(&c)) {
            flash(true, "Could not save.");
            return back_home(req);
        }
        ESP_LOGW(TAG, "remote %d: new key issued", rid);
        return show_pairing(req, rid, c.rname[rid - 1], key);
    }
    flash(true, "Unknown action.");
    return back_home(req);
}

static esp_err_t rset_post(httpd_req_t *req)
{
    char body[BODY_MAX];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    int rid = form_int(body, "r", 1, RELAY_MAX_REMOTES, 0);
    int dbm = form_int(body, "dbm", 2, 22, 0);
    int dc = form_int(body, "dc", 200, 1000, 0);
    if (!rid || !dbm || !dc) {
        flash(true, "Remote TX power must be 2-22 dBm and double-click 200-1000 ms.");
        return back_home(req);
    }
    relay_cfg_t c;
    cfg_get(&c);
    if (!c.ruse[rid - 1]) {
        flash(true, "Bad request.");
        return back_home(req);
    }
    rm_settings_t *w = &c.rset[rid - 1];
    /* new version, picked up on the remote's next press. The first one is random so a remote
     * still holding settings from before a relay wipe is unlikely to match it by chance. */
    w->ver = w->ver == 0 ? (uint8_t)(1 + esp_random() % 255) : w->ver >= 255 ? 1 : w->ver + 1;
    w->tx_dbm = (int8_t)dbm;
    w->dclick_ms = (uint16_t)dc;
    bool ok = cfg_set(&c);
    flash(!ok, ok ? "Remote %d settings saved (v%u): sent with its next press." : "Could not save.", rid, w->ver);
    return back_home(req);
}

static esp_err_t nets_post(httpd_req_t *req)
{
    char body[BODY_MAX], a[8], ssid[40], pass[72];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    rn_list_t l;
    cfg_nets_get(&l);
    if (!wu_form_get(body, "a", a, sizeof a)) a[0] = '\0';
    if (strcmp(a, "del") == 0) {
        int i = form_int(body, "i", 0, RN_MAX - 1, -1);
        if (i < 0 || i >= l.n) {
            flash(true, "Bad request.");
            return back_home(req);
        }
        memmove(&l.net[i], &l.net[i + 1], (l.n - i - 1) * sizeof l.net[0]);
        memset(&l.net[--l.n], 0, sizeof l.net[0]);
    } else if (strcmp(a, "add") == 0) {
        if (!wu_form_get(body, "ssid", ssid, sizeof ssid) || !wu_valid_ssid(ssid)) {
            flash(true, "SSID must be 1-32 characters.");
            return back_home(req);
        }
        bool got = wu_form_get(body, "pass", pass, sizeof pass);
        if (!got) pass[0] = '\0';
        /* a field that is present but too long or badly encoded must not pass as empty */
        if ((!got && strstr(body, "pass=")) || (pass[0] && !wu_valid_wifi_pass(pass))) {
            flash(true, "Wi-Fi password must be 8-63 characters.");
            return back_home(req);
        }
        int i = 0;
        while (i < l.n && strcmp(l.net[i].ssid, ssid) != 0) i++;
        bool fresh = i == l.n;
        if (fresh && l.n >= RN_MAX) {
            flash(true, "The list is full (%d networks): remove one first.", RN_MAX);
            return back_home(req);
        }
        if (fresh) l.n++;
        strcpy(l.net[i].ssid, ssid);
        if (fresh || pass[0]) strcpy(l.net[i].pass, pass);   /* replacing with an empty password keeps the stored one */
    } else {
        flash(true, "Bad request.");
        return back_home(req);
    }
    bool ok = cfg_nets_set(&l);
    flash(!ok, ok ? "Network list saved: remotes pick it up with their next press." : "Could not save.");
    return back_home(req);
}

static esp_err_t gate_post(httpd_req_t *req)
{
    char body[BODY_MAX], ip[40], key[40];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    int g = form_int(body, "g", 0, 1, -1);
    relay_cfg_t c;
    cfg_get(&c);
    if (g < 0 || !wu_form_get(body, "ip", ip, sizeof ip) || !wu_valid_ip(ip)) {
        flash(true, "Gate IP must look like 192.168.2.13 (optionally :port).");
        return back_home(req);
    }
    if (!wu_form_get(body, "key", key, sizeof key)) key[0] = '\0';
    if (!key[0] && strcmp(ip, c.gate_ip[g]) != 0) {
        /* never send the stored key to a new address the user didn't pair it with */
        flash(true, "Changing the IP needs the gate's link key entered again.");
        return back_home(req);
    }
    if (key[0] && !wu_valid_link_key(key)) {
        flash(true, "Link key must be the 32 hex characters from the gate's status page.");
        return back_home(req);
    }
    strcpy(c.gate_ip[g], ip);
    if (key[0]) strcpy(c.gate_key[g], key);
    bool ok = cfg_set(&c);
    flash(!ok, ok ? "%s gate saved." : "Could not save.", GATE_NAME[g]);
    return back_home(req);
}

static esp_err_t gatetest_post(httpd_req_t *req)
{
    char body[BODY_MAX], st[96];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    int g = form_int(body, "g", 0, 1, -1);
    if (g < 0) return back_home(req);
    if (relay_gate_test(g, st, sizeof st)) {
        st[strcspn(st, "\r\n")] = '\0';
        flash(false, "%s gate OK: %s", GATE_NAME[g], st);
    } else {
        flash(true, "%s gate did not answer /status (check IP, link key, gate firmware, Wi-Fi).", GATE_NAME[g]);
    }
    return back_home(req);
}

static esp_err_t wifi_post(httpd_req_t *req)
{
    char body[BODY_MAX], ssid[40], pass[72];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    relay_cfg_t c;
    cfg_get(&c);
    if (!wu_form_get(body, "ssid", ssid, sizeof ssid) || !wu_valid_ssid(ssid)) {
        flash(true, "SSID must be 1-32 characters.");
        return back_home(req);
    }
    if (!wu_form_get(body, "pass", pass, sizeof pass)) pass[0] = '\0';
    if (pass[0] && !wu_valid_wifi_pass(pass)) {
        flash(true, "Wi-Fi password must be 8-63 characters.");
        return back_home(req);
    }
    strcpy(c.wifi_ssid, ssid);
    if (pass[0]) strcpy(c.wifi_pass, pass);
    bool ok = cfg_set(&c);
    flash(!ok, ok ? "Wi-Fi saved. Reboot to apply." : "Could not save.");
    return back_home(req);
}

/* Change the page password: the current one again (a left-open tab can't lock the owner
 * out), the new one twice. The browser's saved login goes stale, so "/" asks again. */
static esp_err_t pass_post(httpd_req_t *req)
{
    char body[3 * 64 * 3 + 64], cur[64], np[64], np2[64], stored[64];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    bool got = wu_form_get(body, "cur", cur, sizeof cur) && wu_form_get(body, "new", np, sizeof np) &&
               wu_form_get(body, "new2", np2, sizeof np2);
    cfg_page_pass(stored);
    bool cur_ok = got && wu_secret_eq(cur, stored);
    bool ok = false;
    if (!got) {
        flash(true, "Fill in all three password fields.");
    } else if (!cur_ok) {
        flash(true, "Current password is wrong: nothing changed.");
    } else if (strcmp(np, np2) != 0) {
        flash(true, "The two new passwords differ: nothing changed.");
    } else if (!wu_valid_page_pass(np)) {
        flash(true, "New password must be 8-63 characters, no accents or emoji.");
    } else {
        relay_cfg_t c;
        cfg_get(&c);
        strcpy(c.page_pass, np);
        ok = cfg_set(&c);
        memset(c.page_pass, 0, sizeof c.page_pass);
        flash(!ok, ok ? "Page password changed. The hotspot uses it the next time it starts." : "Could not save.");
        if (ok) ESP_LOGW(TAG, "page password changed");
    }
    memset(stored, 0, sizeof stored);
    memset(cur, 0, sizeof cur);
    memset(np, 0, sizeof np);
    memset(np2, 0, sizeof np2);
    memset(body, 0, sizeof body);
    return back_home(req);
}

static int by_rssi_desc(const void *a, const void *b)
{
    return ((const wifi_ap_record_t *)b)->rssi - ((const wifi_ap_record_t *)a)->rssi;
}

/* Networks the relay can see: pick one, type its password, Save (same POST as the Wi-Fi card). */
static esp_err_t scan_get(httpd_req_t *req)
{
    if (!authed(req)) return ESP_OK;
    static wifi_ap_record_t recs[20];   /* httpd runs one request at a time */
    uint16_t n = 0;
    /* on the hotspot the STA keeps retrying the saved network, and a connect in progress
     * refuses scans: cancel it (the 30 s retry timer reconnects) */
    if (!relay_wifi_connected() && relay_ap_active()) esp_wifi_disconnect();
    esp_err_t e = esp_wifi_scan_start(NULL, true);   /* blocking, ~2 s; briefly pauses the house link */
    if (e == ESP_OK) {
        n = sizeof recs / sizeof recs[0];
        if (esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) n = 0;
        qsort(recs, n, sizeof recs[0], by_rssi_desc);
    }
    page_start(req, "Wi-Fi networks");
    out(req, "<h1>Wi-Fi networks</h1><div class=card>");
    if (e != ESP_OK) {
        out(req, "<p class=low>Scan failed (Wi-Fi busy connecting). Try again in a few seconds.</p>");
    } else if (n == 0) {
        out(req, "<p>No networks found.</p>");
    } else {
        out(req, "<form method=post action=/wifi>");
        hidden_token(req);
        out(req, "<select name=ssid>");
        char e1[33 * 6];
        for (uint16_t i = 0; i < n; i++) {
            const char *ssid = (const char *)recs[i].ssid;
            if (!ssid[0]) continue;                                   /* hidden */
            bool dup = false;
            for (uint16_t j = 0; j < i && !dup; j++) dup = strcmp(ssid, (const char *)recs[j].ssid) == 0;
            if (dup) continue;                                        /* weaker copy of a mesh/extender */
            esc(ssid, e1, sizeof e1);
            out(req, "<option value='%s'>%s (%d dBm%s)</option>", e1, e1, recs[i].rssi,
                recs[i].authmode == WIFI_AUTH_OPEN ? ", open" : "");
        }
        out(req, "</select> <input type=password name=pass placeholder='password' maxlength=63> "
                 "<button>Save</button></form><p class=muted>Strongest first. Applies after Reboot.</p>");
    }
    out(req, "<p><a href=/scan>Scan again</a> &middot; <a href=/>Back</a></p></div></body></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

/* The relay's recent log, oldest first; ?auto=1 refreshes every 3 s. */
static esp_err_t log_get(httpd_req_t *req)
{
    if (!authed(req)) return ESP_OK;
    static char snap[RELAY_LOG_SIZE];   /* httpd runs one request at a time */
    size_t total = relay_log_read(snap, sizeof snap);
    char q[16];
    bool live = httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK && strstr(q, "auto=1");
    page_start(req, "Relay log");
    if (live) httpd_resp_sendstr_chunk(req, "<meta http-equiv=refresh content=3>");
    out(req, "<h1>Relay log</h1><p><a href=/>Back</a> &middot; <a href=/log>Refresh</a> &middot; <a href='%s'>%s</a></p>"
             "<p class=muted>Oldest first, newest at the bottom: the last %d bytes since boot.</p>"
             "<pre style='white-space:pre-wrap;font-size:.8em'>",
        live ? "/log" : "/log?auto=1", live ? "Stop live view" : "Live view (3 s)", RELAY_LOG_SIZE);
    /* log lines quote SSIDs and names: escape in slices (bytes >= 0x80 pass through whole) */
    char slice[96], e[96 * 6 + 1];
    for (size_t off = 0; off < total; off += sizeof slice - 1) {
        size_t n = total - off < sizeof slice - 1 ? total - off : sizeof slice - 1;
        memcpy(slice, snap + off, n);
        slice[n] = '\0';
        httpd_resp_sendstr_chunk(req, esc(slice, e, sizeof e));
    }
    httpd_resp_sendstr_chunk(req, "</pre><script>window.scrollTo(0,document.body.scrollHeight)</script></body></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t radio_post(httpd_req_t *req)
{
    char body[BODY_MAX];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    int dbm = form_int(body, "dbm", 2, 22, 0);
    if (!dbm) {
        flash(true, "TX power must be 2-22 dBm.");
        return back_home(req);
    }
    relay_cfg_t c;
    cfg_get(&c);
    c.tx_dbm = (int8_t)dbm;
    bool ok = cfg_set(&c);
    flash(!ok, ok ? "TX power saved. Reboot to apply." : "Could not save.");
    return back_home(req);
}

static void restart_cb(void *arg)
{
    esp_restart();
}

static esp_err_t reboot_soon(httpd_req_t *req, const char *what)
{
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = { .callback = restart_cb, .name = "reboot" };
    if (!t) esp_timer_create(&a, &t);
    esp_timer_start_once(t, 800 * 1000);
    page_start(req, "Rebooting");
    out(req, "<h1>%s</h1><p>Back in about 10 seconds: <a href=/>reload</a>.</p></body></html>", what);
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t reboot_post(httpd_req_t *req)
{
    char body[BODY_MAX];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    return reboot_soon(req, "Rebooting");
}

static esp_err_t reset_post(httpd_req_t *req)
{
    char body[BODY_MAX], conf[4];
    if (!post_ok(req, body, sizeof body)) return ESP_OK;
    if (!wu_form_get(body, "c", conf, sizeof conf) || strcmp(conf, "1") != 0) return back_home(req);
    cfg_reset();
    return reboot_soon(req, "Settings reset to firmware defaults; rebooting");
}

/* ------------------------------------------------------------------ start */

void web_start(void)
{
    uint8_t rnd[8];
    esp_fill_random(rnd, sizeof rnd);
    for (int i = 0; i < 8; i++) sprintf(s_token + 2 * i, "%02x", rnd[i]);

    httpd_handle_t srv = NULL;
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.max_uri_handlers = 15;
    hc.stack_size = 8192;
    hc.lru_purge_enable = true;
    if (httpd_start(&srv, &hc) != ESP_OK) {
        ESP_LOGE(TAG, "web server failed to start");
        return;
    }
    const httpd_uri_t uris[] = {
        { .uri = "/",         .method = HTTP_GET,  .handler = root_get },
        { .uri = "/pair",     .method = HTTP_GET,  .handler = pair_get },
        { .uri = "/scan",     .method = HTTP_GET,  .handler = scan_get },
        { .uri = "/log",      .method = HTTP_GET,  .handler = log_get },
        { .uri = "/remote",   .method = HTTP_POST, .handler = remote_post },
        { .uri = "/rset",     .method = HTTP_POST, .handler = rset_post },
        { .uri = "/nets",     .method = HTTP_POST, .handler = nets_post },
        { .uri = "/gate",     .method = HTTP_POST, .handler = gate_post },
        { .uri = "/gatetest", .method = HTTP_POST, .handler = gatetest_post },
        { .uri = "/wifi",     .method = HTTP_POST, .handler = wifi_post },
        { .uri = "/radio",    .method = HTTP_POST, .handler = radio_post },
        { .uri = "/pass",     .method = HTTP_POST, .handler = pass_post },
        { .uri = "/reboot",   .method = HTTP_POST, .handler = reboot_post },
        { .uri = "/reset",    .method = HTTP_POST, .handler = reset_post },
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) httpd_register_uri_handler(srv, &uris[i]);
    ESP_LOGI(TAG, "config page up");
}
