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
void wu_key_c_array(const uint8_t key[16], char *out, size_t cap);   /* "{ 0x1a, 0x2b, ... }" */
bool wu_valid_ssid(const char *s);       /* 1..32 bytes */
bool wu_valid_wifi_pass(const char *s);  /* "" or 8..63 bytes */
bool wu_valid_power(int dbm);            /* 2..22 */

/* Escape & < > " ' . Always terminated; returns the full escaped length. */
size_t wu_html_escape(const char *in, char *out, size_t cap);

/* "just now" (< 60 s, or then in the future), "N min ago", "N h ago", "N day(s) ago". */
void wu_ago(int64_t then_s, int64_t now_s, char *out, size_t cap);
