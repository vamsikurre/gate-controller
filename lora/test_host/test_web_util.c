#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "web_util.h"

static void test_auth_ok(void)
{
    assert(wu_auth_ok("Basic YWRtaW46c2VjcmV0MTIz", "secret123"));          /* admin:secret123 */
    assert(!wu_auth_ok("Basic YWRtaW46c2VjcmV0MTIz", "secret124"));
    assert(wu_auth_ok("Basic eDphOmI=", "a:b"));                            /* x:a:b */
}

static void test_auth_malformed(void)
{
    assert(!wu_auth_ok(NULL, "secret123"));
    assert(!wu_auth_ok("", "secret123"));
    assert(!wu_auth_ok("Bearer YWRtaW46c2VjcmV0MTIz", "secret123"));
    assert(!wu_auth_ok("Basic", "secret123"));
    assert(!wu_auth_ok("Basic !!!", "secret123"));
    assert(!wu_auth_ok("Basic YWRtaW4=", "admin"));                         /* "admin", no colon */
}

static void test_url_decode_and_overflow(void)
{
    char v[16];
    assert(wu_form_get("ssid=My%20Home+Net&x=1", "ssid", v, sizeof v) && strcmp(v, "My Home Net") == 0);
    assert(wu_form_get("ssid=My%20Home+Net&x=1", "x", v, sizeof v) && strcmp(v, "1") == 0);
    assert(!wu_form_get("ssid=a", "pass", v, sizeof v));
    assert(!wu_form_get("ssid=0123456789abcdef", "ssid", v, sizeof v));     /* 16 chars, cap 16 */
    assert(!wu_form_get("ssid=a%zzb", "ssid", v, sizeof v));
    assert(!wu_form_get("xssid=a", "ssid", v, sizeof v));                   /* whole-key match */
    assert(wu_form_get("pass=&ssid=a", "pass", v, sizeof v) && v[0] == '\0');
}

static void test_validators(void)
{
    assert(wu_valid_ip("192.168.2.13"));
    assert(wu_valid_ip("192.168.2.13:8080"));
    assert(!wu_valid_ip("256.1.1.1"));
    assert(!wu_valid_ip("1.2.3"));
    assert(!wu_valid_ip("1.2.3.4:0"));
    assert(!wu_valid_ip("1.2.3.4:"));
    assert(!wu_valid_ip("1.2.3.4:65536"));
    assert(!wu_valid_ip("1.2.3.4 "));
    assert(wu_valid_link_key("0123456789abcdefABCDEF0123456789"));
    assert(!wu_valid_link_key("0123456789abcdef0123456789abcde"));
    assert(!wu_valid_link_key("0123456789abcdef0123456789abcdeg"));
    assert(!wu_valid_ssid(""));
    assert(wu_valid_ssid("12345678901234567890123456789012"));
    assert(!wu_valid_ssid("123456789012345678901234567890123"));
    assert(wu_valid_wifi_pass(""));
    assert(!wu_valid_wifi_pass("1234567"));
    assert(wu_secret_eq("abc", "abc"));
    assert(!wu_secret_eq("abc", "abd"));
    assert(!wu_secret_eq("abc", "abcd"));
    assert(!wu_valid_page_pass(""));
    assert(!wu_valid_page_pass("1234567"));
    assert(wu_valid_page_pass("a b:c~!12"));
    assert(wu_valid_page_pass("123456789012345678901234567890123456789012345678901234567890123"));
    assert(!wu_valid_page_pass("1234567890123456789012345678901234567890123456789012345678901234"));
    assert(!wu_valid_page_pass("12345678	"));
    assert(!wu_valid_page_pass("12345678é"));
    assert(wu_valid_wifi_pass("123456789012345678901234567890123456789012345678901234567890123"));
    assert(!wu_valid_wifi_pass("1234567890123456789012345678901234567890123456789012345678901234"));
    assert(!wu_valid_power(1) && wu_valid_power(2) && wu_valid_power(22) && !wu_valid_power(23));
}

static void test_parse_key_rejects(void)
{
    uint8_t k[16];
    assert(wu_parse_key("00112233445566778899aabbccddeeff", k) && k[0] == 0x00 && k[15] == 0xff);
    assert(wu_parse_key("00112233445566778899AABBCCDDEEFF", k) && k[10] == 0xaa);
    assert(!wu_parse_key("0x00112233445566778899aabbccddee", k));
    assert(!wu_parse_key("00 112233445566778899aabbccddeef", k));
    assert(!wu_parse_key("00,112233445566778899aabbccddeef", k));
    assert(!wu_parse_key("00112233445566778899aabbccddeef", k));
    assert(!wu_parse_key("00112233445566778899aabbccddeeff0", k));
}

static void test_key_formats(void)
{
    const uint8_t k[16] = { 0x00, 0x1a, 0xff, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0x0f };
    char hex[33], arr[120];
    wu_key_hex(k, hex);
    assert(strcmp(hex, "001aff030405060708090a0b0c0d0e0f") == 0);
    wu_key_c_array(k, arr, sizeof arr);
    assert(strcmp(arr, "{ 0x00, 0x1a, 0xff, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f }") == 0);
}

static void test_html_escape(void)
{
    char out[64];
    size_t n = wu_html_escape("<script>\"a\"&'b'", out, sizeof out);
    assert(strcmp(out, "&lt;script&gt;&quot;a&quot;&amp;&#39;b&#39;") == 0);
    assert(n == strlen(out));
    char small[6];
    n = wu_html_escape("<<<", small, sizeof small);
    assert(n == 12 && strlen(small) <= 5);
}

static void test_ago_edges(void)
{
    char b[32];
    wu_ago(1000, 900, b, sizeof b);   assert(strcmp(b, "just now") == 0);
    wu_ago(1000, 1059, b, sizeof b);  assert(strcmp(b, "just now") == 0);
    wu_ago(1000, 1300, b, sizeof b);  assert(strcmp(b, "5 min ago") == 0);
    wu_ago(0, 3 * 3600, b, sizeof b); assert(strcmp(b, "3 h ago") == 0);
    wu_ago(0, 2 * 86400, b, sizeof b); assert(strcmp(b, "2 days ago") == 0);
    wu_ago(0, 86400, b, sizeof b);    assert(strcmp(b, "1 day ago") == 0);
}

static void test_fw_hash_from_version(void)
{
    uint8_t h[4];
    char hex[9];
    assert(wu_fw_from_version("64da11a-dirty", h));                   /* git describe, no tags */
    assert(h[0] == 0x64 && h[1] == 0xda && h[2] == 0x11 && h[3] == 0xa0);  /* 7 hex: last nibble 0 */
    wu_fw_hex(h, hex);
    assert(strcmp(hex, "64da11a0") == 0);
    assert(wu_fw_from_version("v1.2-14-g0ed21a7f", h) && h[0] == 0x0e && h[3] == 0x7f);  /* tagged */
    assert(wu_fw_from_version("e006c98", h) && h[0] == 0xe0);
    assert(!wu_fw_from_version("1", h));                              /* too short */
    assert(!wu_fw_from_version("", h));
    assert(!wu_fw_from_version("v1.0", h));
    const uint8_t z[4] = { 0 };
    wu_fw_hex(z, hex);
    assert(strcmp(hex, "unknown") == 0);
}

static void test_pairing_code(void)
{
    uint8_t rid, k[16];
    assert(wu_parse_pairing("3-000102030405060708090a0b0c0d0e0f", &rid, k) && rid == 3 && k[15] == 0x0f);
    assert(wu_parse_pairing("  16-000102030405060708090A0B0C0D0E0F\r\n", &rid, k) && rid == 16);
    assert(!wu_parse_pairing("0-000102030405060708090a0b0c0d0e0f", &rid, k));
    assert(!wu_parse_pairing("17-000102030405060708090a0b0c0d0e0f", &rid, k));
    assert(!wu_parse_pairing("03-000102030405060708090a0b0c0d0e0f", &rid, k));
    assert(!wu_parse_pairing("3-000102030405060708090a0b0c0d0e0", &rid, k));
    assert(!wu_parse_pairing("3-000102030405060708090a0b0c0d0e0f0", &rid, k));
    assert(!wu_parse_pairing("3-00010203040506070809xa0b0c0d0e0f", &rid, k));
    assert(!wu_parse_pairing("3 000102030405060708090a0b0c0d0e0f", &rid, k));
    assert(!wu_parse_pairing("", &rid, k));
    char code[WU_PAIRING_LEN];
    wu_pairing_code(12, k, code);
    uint8_t r2, k2[16];
    assert(wu_parse_pairing(code, &r2, k2) && r2 == 12 && memcmp(k, k2, 16) == 0);
}

static void test_valid_name(void)
{
    assert(wu_valid_name("Amma") && wu_valid_name("Ravi's car <2> & \"x\"") && wu_valid_name("\xe0\xb0\x85\xe0\xb0\xae\xe0\xb1\x8d\xe0\xb0\xae"));
    assert(wu_valid_name("123456789012345678901234"));
    assert(!wu_valid_name("") && !wu_valid_name("1234567890123456789012345") && !wu_valid_name("a\tb"));
}

/* Log ring: keeps the newest bytes, reads oldest first. */
static void test_ring(void)
{
    char mem[8], out[16];
    wu_ring_t r = { .buf = mem, .cap = sizeof mem };
    assert(wu_ring_read(&r, out, sizeof out) == 0);
    wu_ring_write(&r, "abc", 3);
    assert(wu_ring_read(&r, out, sizeof out) == 3 && memcmp(out, "abc", 3) == 0);
    wu_ring_write(&r, "defghij", 7);                     /* 10 bytes into 8: wraps */
    assert(wu_ring_read(&r, out, sizeof out) == 8 && memcmp(out, "cdefghij", 8) == 0);
    assert(wu_ring_read(&r, out, 4) == 4 && memcmp(out, "ghij", 4) == 0);   /* newest that fit */
    wu_ring_write(&r, "0123456789AB", 12);               /* longer than the ring */
    assert(wu_ring_read(&r, out, sizeof out) == 8 && memcmp(out, "456789AB", 8) == 0);
}

/* QR row -> SVG path runs: one "M x,y h len v1 h-len z" per run of dark modules. */
static void test_svg_row(void)
{
    char out[128];
    const bool row[] = { true, true, false, true, false, false, true };
    assert(wu_svg_row(row, 7, 3, out, sizeof out) == strlen(out));
    assert(strcmp(out, "M0,3h2v1h-2zM3,3h1v1h-1zM6,3h1v1h-1z") == 0);
    const bool none[] = { false, false };
    assert(wu_svg_row(none, 2, 0, out, sizeof out) == 0 && out[0] == '\0');
    const bool all[] = { true, true, true };
    wu_svg_row(all, 3, 10, out, sizeof out);
    assert(strcmp(out, "M0,10h3v1h-3z") == 0);
}

int main(void)
{
    test_svg_row();
    test_ring();
    test_auth_ok();
    test_auth_malformed();
    test_url_decode_and_overflow();
    test_validators();
    test_parse_key_rejects();
    test_key_formats();
    test_html_escape();
    test_ago_edges();
    test_fw_hash_from_version();
    test_pairing_code();
    test_valid_name();
    puts("test_web_util OK");
    return 0;
}
