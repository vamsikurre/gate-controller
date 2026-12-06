#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "web_util.h"

static int b64val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* Decode standard base64 (with '=' padding). Returns length or -1. */
static int b64decode(const char *in, char *out, size_t cap)
{
    size_t len = strlen(in), n = 0;
    if (len == 0 || len % 4) return -1;
    for (size_t i = 0; i < len; i += 4) {
        int v[4];
        for (int j = 0; j < 4; j++) {
            char c = in[i + j];
            if (c == '=' && i + 4 == len && j >= 2) { v[j] = -2; continue; }
            v[j] = b64val(c);
            if (v[j] < 0) return -1;
        }
        if (v[2] == -2 && v[3] != -2) return -1;
        uint32_t w = (uint32_t)v[0] << 18 | (uint32_t)v[1] << 12 |
                     (uint32_t)(v[2] < 0 ? 0 : v[2]) << 6 | (uint32_t)(v[3] < 0 ? 0 : v[3]);
        int bytes = v[2] == -2 ? 1 : v[3] == -2 ? 2 : 3;
        for (int j = 0; j < bytes; j++) {
            if (n + 1 >= cap) return -1;
            out[n++] = (char)(w >> (16 - 8 * j));
        }
    }
    out[n] = '\0';
    return (int)n;
}

bool wu_secret_eq(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    unsigned diff = (unsigned)(la ^ lb);
    for (size_t i = 0; i < la && i < lb; i++) diff |= (unsigned)(a[i] ^ b[i]);
    return diff == 0;
}

bool wu_auth_ok(const char *authorization, const char *password)
{
    if (!authorization || strncmp(authorization, "Basic ", 6) != 0) return false;
    char dec[160];
    if (b64decode(authorization + 6, dec, sizeof dec) < 0) return false;
    const char *colon = strchr(dec, ':');
    if (!colon) return false;
    return wu_secret_eq(colon + 1, password);
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool wu_form_get(const char *body, const char *key, char *out, size_t cap)
{
    size_t klen = strlen(key);
    const char *p = body;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *v = p + klen + 1;
            size_t n = 0;
            while (*v && *v != '&') {
                char c = *v;
                if (c == '+') {
                    c = ' ';
                    v++;
                } else if (c == '%') {
                    int hi = hexval(v[1]), lo = hi < 0 ? -1 : hexval(v[2]);
                    if (lo < 0) return false;
                    c = (char)(hi << 4 | lo);
                    v += 3;
                } else {
                    v++;
                }
                if (n + 1 >= cap) return false;
                out[n++] = c;
            }
            out[n] = '\0';
            return true;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return false;
}

/* Parse an unsigned decimal of 1..digits digits; returns end pointer or NULL. */
static const char *parse_uint(const char *s, int digits, long *out)
{
    long v = 0;
    int n = 0;
    while (isdigit((unsigned char)s[n]) && n < digits) v = v * 10 + (s[n++] - '0');
    if (n == 0 || isdigit((unsigned char)s[n])) return NULL;
    *out = v;
    return s + n;
}

bool wu_valid_ip(const char *s)
{
    long v;
    for (int i = 0; i < 4; i++) {
        s = parse_uint(s, 3, &v);
        if (!s || v > 255) return false;
        if (i < 3 && *s++ != '.') return false;
    }
    if (*s == '\0') return true;
    if (*s++ != ':') return false;
    s = parse_uint(s, 5, &v);
    return s && *s == '\0' && v >= 1 && v <= 65535;
}

static bool all_hex(const char *s, size_t len)
{
    if (strlen(s) != len) return false;
    for (size_t i = 0; i < len; i++) {
        if (hexval(s[i]) < 0) return false;
    }
    return true;
}

bool wu_valid_link_key(const char *s)
{
    return all_hex(s, 32);
}

bool wu_parse_key(const char *s, uint8_t out[16])
{
    if (!all_hex(s, 32)) return false;
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)(hexval(s[2 * i]) << 4 | hexval(s[2 * i + 1]));
    return true;
}

void wu_key_hex(const uint8_t key[16], char out[33])
{
    for (int i = 0; i < 16; i++) sprintf(out + 2 * i, "%02x", key[i]);
    out[32] = '\0';
}

void wu_key_c_array(const uint8_t key[16], char *out, size_t cap)
{
    size_t n = (size_t)snprintf(out, cap, "{ ");
    for (int i = 0; i < 16 && n < cap; i++) {
        n += (size_t)snprintf(out + n, cap - n, "0x%02x%s", key[i], i < 15 ? ", " : " }");
    }
}

bool wu_valid_ssid(const char *s)
{
    size_t n = strlen(s);
    return n >= 1 && n <= 32;
}

bool wu_valid_wifi_pass(const char *s)
{
    size_t n = strlen(s);
    return n == 0 || (n >= 8 && n <= 63);
}

bool wu_valid_page_pass(const char *s)
{
    size_t n = strlen(s);
    if (n < 8 || n > 63) return false;
    for (; *s; s++)
        if (*s < 0x20 || *s > 0x7e) return false;   /* browsers disagree on non-ASCII Basic auth */
    return true;
}

bool wu_valid_power(int dbm)
{
    return dbm >= 2 && dbm <= 22;
}

size_t wu_html_escape(const char *in, char *out, size_t cap)
{
    size_t full = 0, n = 0;
    for (; *in; in++) {
        const char *rep;
        char one[2] = { *in, '\0' };
        switch (*in) {
        case '&':  rep = "&amp;";  break;
        case '<':  rep = "&lt;";   break;
        case '>':  rep = "&gt;";   break;
        case '"':  rep = "&quot;"; break;
        case '\'': rep = "&#39;";  break;
        default:   rep = one;      break;
        }
        size_t r = strlen(rep);
        if (n + r < cap) {
            memcpy(out + n, rep, r);
            n += r;
        }
        full += r;
    }
    if (cap) out[n < cap ? n : cap - 1] = '\0';
    return full;
}

void wu_ago(int64_t then_s, int64_t now_s, char *out, size_t cap)
{
    int64_t d = now_s - then_s;
    if (d < 60) snprintf(out, cap, "just now");
    else if (d < 3600) snprintf(out, cap, "%d min ago", (int)(d / 60));
    else if (d < 86400) snprintf(out, cap, "%d h ago", (int)(d / 3600));
    else snprintf(out, cap, "%d day%s ago", (int)(d / 86400), d / 86400 == 1 ? "" : "s");
}

bool wu_fw_from_version(const char *ver, uint8_t out[4])
{
    const char *g = strstr(ver, "-g");
    const char *p = g ? g + 2 : ver;
    size_t n = 0;
    while (n < 8 && hexval(p[n]) >= 0) n++;
    if (n < 7) return false;
    memset(out, 0, 4);
    for (size_t i = 0; i < n; i++) out[i / 2] |= (uint8_t)(hexval(p[i]) << (i % 2 ? 0 : 4));
    return true;
}

void wu_fw_hex(const uint8_t fw[4], char out[9])
{
    if (!(fw[0] | fw[1] | fw[2] | fw[3])) {
        strcpy(out, "unknown");
        return;
    }
    for (int i = 0; i < 4; i++) sprintf(out + 2 * i, "%02x", fw[i]);
}

bool wu_parse_pairing(const char *s, uint8_t *rid, uint8_t key[16])
{
    while (isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) n--;
    char buf[WU_PAIRING_LEN];
    if (n >= sizeof buf) return false;
    memcpy(buf, s, n);
    buf[n] = '\0';
    char *dash = strchr(buf, '-');
    if (!dash || dash == buf || dash - buf > 2 || buf[0] == '0') return false;
    int v = 0;
    for (char *p = buf; p < dash; p++) {
        if (!isdigit((unsigned char)*p)) return false;
        v = v * 10 + (*p - '0');
    }
    if (v < 1 || v > 16 || !wu_parse_key(dash + 1, key)) return false;
    *rid = (uint8_t)v;
    return true;
}

void wu_pairing_code(uint8_t rid, const uint8_t key[16], char out[WU_PAIRING_LEN])
{
    char hex[33];
    wu_key_hex(key, hex);
    snprintf(out, WU_PAIRING_LEN, "%u-%s", (unsigned)rid, hex);
}

bool wu_valid_name(const char *s)
{
    size_t n = strlen(s);
    if (n < 1 || n > 24) return false;
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) return false;
    }
    return true;
}

void wu_ring_write(wu_ring_t *r, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        r->buf[r->head++] = s[i];
        if (r->head == r->cap) { r->head = 0; r->wrapped = true; }
    }
}

size_t wu_ring_read(const wu_ring_t *r, char *out, size_t cap)
{
    size_t total = r->wrapped ? r->cap : r->head;
    size_t skip = total > cap ? total - cap : 0, n = total - skip;
    size_t from = ((r->wrapped ? r->head : 0) + skip) % r->cap;   /* oldest byte wanted */
    size_t first = r->cap - from < n ? r->cap - from : n;           /* two memcpys: callers hold a spinlock */
    memcpy(out, r->buf + from, first);
    memcpy(out + first, r->buf, n - first);
    return n;
}

size_t wu_svg_row(const bool *dark, int n, int y, char *out, size_t cap)
{
    size_t len = 0;
    out[0] = '\0';
    for (int x = 0; x < n;) {
        if (!dark[x]) { x++; continue; }
        int run = 1;
        while (x + run < n && dark[x + run]) run++;
        int w = snprintf(out + len, cap - len, "M%d,%dh%dv1h-%dz", x, y, run, run);
        if (w < 0 || (size_t)w >= cap - len) { out[len] = '\0'; break; }   /* full: keep whole runs only */
        len += (size_t)w;
        x += run;
    }
    return len;
}
