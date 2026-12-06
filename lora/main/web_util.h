/*
 * web_util.h — pure helpers for the relay's config page (host-tested).
 * Basic auth, form decoding, input validation, HTML escaping, key formatting.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* "Basic base64(user:pass)", any user; the password is everything after the first ':'. */
bool wu_auth_ok(const char *authorization, const char *password);

/* Value of `key` in an x-www-form-urlencoded body, url-decoded (%xx, '+').
 * false if missing, malformed, or it would not fit in cap (never truncates). */
bool wu_form_get(const char *body, const char *key, char *out, size_t cap);

bool wu_valid_ip(const char *s);         /* a.b.c.d (each 0-255), optional :port 1-65535 */
bool wu_valid_link_key(const char *s);   /* exactly 32 hex chars */
bool wu_parse_key(const char *s, uint8_t out[16]);   /* exactly 32 hex chars, either case */
void wu_key_hex(const uint8_t key[16], char out[33]);
#define WU_PAIRING_LEN 37   /* up to 3 rid digits (uint8_t) + "-" + 32 hex + NUL */
/* Pairing code "<rid>-<32 hex>", rid 1..16 without leading zeros; surrounding whitespace ignored. */
bool wu_parse_pairing(const char *s, uint8_t *rid, uint8_t key[16]);
void wu_pairing_code(uint8_t rid, const uint8_t key[16], char out[WU_PAIRING_LEN]);
bool wu_valid_name(const char *s);       /* remote name: 1..24 bytes, no control chars */
void wu_key_c_array(const uint8_t key[16], char *out, size_t cap);   /* "{ 0x1a, 0x2b, ... }" */
bool wu_valid_ssid(const char *s);       /* 1..32 bytes */
bool wu_valid_wifi_pass(const char *s);  /* "" or 8..63 bytes */
bool wu_secret_eq(const char *a, const char *b);   /* equal strings; time independent of where they differ */
bool wu_valid_page_pass(const char *s);  /* 8..63 printable ASCII: WPA2 hotspot key and Basic auth */
bool wu_valid_power(int dbm);            /* 2..22 */

/* Escape & < > " ' . Always terminated; returns the full escaped length. */
size_t wu_html_escape(const char *in, char *out, size_t cap);

/* Firmware commit hash prefix from an ESP-IDF version string (`git describe`):
 * "64da11a-dirty" or "v1.2-14-g0ed21a7f" -> first up to 8 hex digits as 4 bytes.
 * false if no run of >= 7 hex digits is found. */
bool wu_fw_from_version(const char *ver, uint8_t out[4]);
void wu_fw_hex(const uint8_t fw[4], char out[9]);   /* "64da11a0", or "unknown" if all zero */

/* "just now" (< 60 s, or then in the future), "N min ago", "N h ago", "N day(s) ago". */
void wu_ago(int64_t then_s, int64_t now_s, char *out, size_t cap);

/* Byte ring for the log page: keeps the newest cap bytes. Caller locks. */
typedef struct { char *buf; size_t cap, head; bool wrapped; } wu_ring_t;
void wu_ring_write(wu_ring_t *r, const char *s, size_t n);
/* Copies the contents oldest first (the newest `cap` bytes if out is smaller); returns bytes. */
size_t wu_ring_read(const wu_ring_t *r, char *out, size_t cap);

/* One QR row as SVG path data: "M x,y h len v1 h-len z" per run of dark modules (n of them).
 * Returns strlen(out); "" for an all-light row. */
size_t wu_svg_row(const bool *dark, int n, int y, char *out, size_t cap);
