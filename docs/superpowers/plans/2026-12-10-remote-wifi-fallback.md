# Remote Wi-Fi fallback Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A remote press reaches the relay over LoRa or, at the same time, over the building Wi-Fi (UDP), whichever answers first; the relay owns a list of up to 8 Wi-Fi networks and syncs it to each remote, encrypted, after a press.

**Architecture:** The same signed packets travel over both paths. On the relay a UDP listener task feeds the radio task, so `handle_packet` stays single-threaded; each remote's replies go on the path its last fresh CMD came from. On the remote a small transport module (`remote_net.c`) scans, joins and talks UDP; `exchange()` races the two paths and then keeps only the winner. The network list travels as new NETS packets (AES-128-CTR under a key derived from the pairing key), built and reassembled by a pure, host-tested module (`nets.c`).

**Tech Stack:** ESP-IDF 6.1.1 (C, FreeRTOS, esp_wifi, lwIP sockets, PSA crypto), RadioLib (SX1262), host tests with gcc (`lora/test_host/run.sh`), Python 3 for the per-floor check tool.

**Spec:** `docs/superpowers/specs/2026-12-10-remote-wifi-fallback-design.md`

## Global Constraints

- LoRa settings unchanged: SF9, BW 125 kHz, CR 4/7, preamble 8, 866 MHz.
- Command packets stay at most 26 B (`LR_MAX_PKT`); HELLO becomes 26 B, REPLY 25 B. NETS packets up to 255 B (`LR_NETS_MAX`).
- Remote timing unchanged on LoRa: `NONCE_WAIT_MS` 1500, `ACK_WAIT_MS` 2500, `MAX_TRIES` 3, `FINAL_WAIT_MS` 45000.
- Up to 8 networks (`RN_MAX`); the list version is a u8, bumped on every change, never 0 once set.
- Nonce lifetime: `RL_NONCE_TTL_MS` 10000 per issue, a repeated HELLO restarts it, never beyond `RL_NONCE_CAP_MS` 20000 after the first issue.
- UDP: HELLO resent every ~1 s, Wi-Fi join gives up after ~5 s, NONCE phase also ends after ~2 s with an IP and no answer, FINAL keepalive (identical CMD) every ~10 s, up to ~8 s extra awake to collect NETS after a final reply.
- The relay is the only holder of gate keys; remotes never talk to gates.
- Passwords are never shown back on the relay page and travel over LoRa only encrypted.
- A remote with no stored list skips Wi-Fi entirely and behaves exactly as today.
- Host tests: `sh lora/test_host/run.sh` (gcc `-std=c11 -Wall -Werror`). Firmware build: as in `docs/DEV_SETUP.md` (ESP-IDF 6.1.1, `build_relay` / remote build dirs).

## Review Focus

1. **A UDP datagram from anyone on the network.** Anything that fails the MAC is dropped silently, oversized datagrams (> 26 B) before decoding; a valid replayed HELLO or CMD from another machine cannot move a remote's reply path. Pinned by `test_path_only_fresh_cmd_moves` (Task 3) and the relay's length check (Task 5, Step 4).
2. **Relay LoRa radio failed to start.** UDP presses still get NONCE, ACK and FINAL. Pinned in Task 5 (store before send; bench step with `radio_init` forced false).
3. **List shrinks to zero networks, or a remote is re-paired.** An empty list is a valid list (version still bumped), the remote saves it and stops using Wi-Fi; re-pairing erases the remote's list and hints. Pinned by `test_nets_empty_list_roundtrip` (Task 2) and Task 6 Step 1.
4. **A NETS part lost or out of order, or parts from an older press.** Nothing is saved until every part for this nonce and version has verified; parts bound to another nonce are ignored. Pinned by `test_asm_*` (Task 2).
5. **Wi-Fi joins late (5-7 s in) after LoRa already won, or both NONCEs arrive.** The late path is ignored and the relay's repeat-HELLO hands back the same nonce, so a CMD can never run twice. Pinned by `test_hello_repeat_*` and `test_path_take_first_wins` (Task 3).

---

### Task 1: Protocol: version bytes in HELLO and REPLY, NETS packet, AES-CTR primitive

**Files:**
- Modify: `lora/main/proto.h`, `lora/main/proto.c`
- Modify: `lora/main/hmac_mbedtls.c` (target AES-CTR)
- Modify: `lora/test_host/fake_hmac.c` (host stand-in), `lora/test_host/test_proto.c`

**Interfaces:**
- Produces (in `proto.h`):
  - `lr_msg_t` gains `uint8_t nver;` (HELLO: list version the remote holds, 0 = none; REPLY: version the relay is about to send, 0 = none). Wire: HELLO `[...][fw4][nver][mac8]` = 26 B; REPLY `[...][dclick_ms u16][nver][mac8]` = 25 B.
  - `LR_NETS = 5` in `lr_type_t`; `#define LR_NETS_MAX 255`, `#define LR_NETS_HDR 13`, `#define LR_NETS_CT_MAX (LR_NETS_MAX - LR_NETS_HDR - LR_MAC_LEN)` (= 234), `#define LR_NETS_PARTS_MAX 4`.
  - `typedef struct { uint8_t rid; uint8_t nonce[LR_NONCE_LEN]; uint8_t ver, part, count; uint8_t ct[LR_NETS_CT_MAX]; size_t ct_len; } lr_nets_t;`
  - `size_t lr_nets_encode(const lr_nets_t *p, const uint8_t key[LR_KEY_LEN], uint8_t out[LR_NETS_MAX]);` wire `[LR_NETS][rid][nonce8][ver][part][count][ct...][mac8]`.
  - `lr_err_t lr_nets_decode(const uint8_t *buf, size_t len, const uint8_t key[LR_KEY_LEN], lr_nets_t *out);` LR_BAD_TYPE if not NETS, LR_BAD_LEN if `len < LR_NETS_HDR + 1 + LR_MAC_LEN` or `> LR_NETS_MAX`, LR_BAD_MAC, LR_BAD_FIELD unless `1 <= count <= LR_NETS_PARTS_MAX && part < count && ver != 0`.
  - `void lr_aes128_ctr(const uint8_t key[16], const uint8_t iv[16], uint8_t *buf, size_t len);` in place, big-endian 128-bit counter starting at `iv`. Target in `hmac_mbedtls.c`, host fake in `fake_hmac.c`.
- `lr_decode` keeps rejecting NETS bytes (LR_BAD_TYPE from `body_len`).

- [ ] **Step 1: Write the failing tests** in `test_proto.c` (register each in `main`):

```c
static void test_hello_reply_carry_nver(void)
{
    lr_msg_t h = { .type = LR_HELLO, .rid = 3, .batt_mv = 3900, .sver = 7, .nver = 42 };
    uint8_t b[LR_MAX_PKT]; lr_msg_t d;
    assert(lr_encode(&h, KEY, b) == 26);
    assert(lr_decode(b, 26, KEY, &d) == LR_OK && d.nver == 42);
    lr_msg_t r = { .type = LR_REPLY, .rid = 3, .stage = LR_STAGE_ACK, .result = LR_RES_MOVING, .nver = 9 };
    assert(lr_encode(&r, KEY, b) == 25);
    assert(lr_decode(b, 25, KEY, &d) == LR_OK && d.nver == 9);
}

static void test_nets_roundtrip_and_flips(void)
{
    lr_nets_t p = { .rid = 2, .ver = 5, .part = 1, .count = 2, .ct_len = 100 };
    memset(p.nonce, 0xA5, LR_NONCE_LEN);
    for (int i = 0; i < 100; i++) p.ct[i] = (uint8_t)i;
    uint8_t b[LR_NETS_MAX]; lr_nets_t d;
    size_t n = lr_nets_encode(&p, KEY, b);
    assert(n == LR_NETS_HDR + 100 + LR_MAC_LEN);
    assert(lr_nets_decode(b, n, KEY, &d) == LR_OK);
    assert(d.rid == 2 && d.ver == 5 && d.part == 1 && d.count == 2 && d.ct_len == 100);
    assert(memcmp(d.ct, p.ct, 100) == 0 && memcmp(d.nonce, p.nonce, LR_NONCE_LEN) == 0);
    for (size_t i = 0; i < n; i++) { b[i] ^= 1; assert(lr_nets_decode(b, n, KEY, &d) != LR_OK); b[i] ^= 1; }
    assert(lr_nets_decode(b, n, OTHER, &d) == LR_BAD_MAC);
    lr_msg_t m; assert(lr_decode(b, n, KEY, &m) != LR_OK);           /* not a command packet */
}

static void test_nets_bad_fields(void)
{
    lr_nets_t p = { .rid = 1, .ver = 1, .part = 2, .count = 2, .ct_len = 10 };
    uint8_t b[LR_NETS_MAX]; lr_nets_t d;
    assert(lr_nets_decode(b, lr_nets_encode(&p, KEY, b), KEY, &d) == LR_BAD_FIELD);   /* part >= count */
    p.part = 0; p.count = 5;
    assert(lr_nets_decode(b, lr_nets_encode(&p, KEY, b), KEY, &d) == LR_BAD_FIELD);   /* > 4 parts */
    p.count = 1; p.ver = 0;
    assert(lr_nets_decode(b, lr_nets_encode(&p, KEY, b), KEY, &d) == LR_BAD_FIELD);   /* ver 0 */
}

static void test_aes_ctr_roundtrip(void)
{
    uint8_t iv[16] = { 1 }, buf[40], orig[40];
    for (int i = 0; i < 40; i++) orig[i] = buf[i] = (uint8_t)(i * 7);
    lr_aes128_ctr(KEY, iv, buf, 40);
    assert(memcmp(buf, orig, 40) != 0);
    lr_aes128_ctr(KEY, iv, buf, 40);
    assert(memcmp(buf, orig, 40) == 0);
}
```

Also update the existing `test_each_packet_type_roundtrip` / length assertions that expect HELLO 25 B and REPLY 24 B to 26 and 25.

- [ ] **Step 2: Run and see them fail**

Run: `sh lora/test_host/run.sh`
Expected: compile errors (`nver`, `lr_nets_t`, `lr_aes128_ctr` undefined).

- [ ] **Step 3: Implement** the `proto.h` additions above; in `proto.c` extend `body_len` (HELLO `+1`, REPLY `+1`), `lr_encode`/`lr_decode` for `nver`, and add `lr_nets_encode`/`lr_nets_decode` (MAC = first 8 bytes of `lr_hmac_sha256(key, all preceding bytes)`, constant-time compare as in `lr_decode`). Update the wire-layout comment at the top of `proto.h`.
  - Host `lr_aes128_ctr` in `fake_hmac.c`: XOR each 32-byte block `j` with `lr_hmac_sha256(key, iv || j)`; mark it "not AES" like the MAC fake.
  - Target `lr_aes128_ctr` in `hmac_mbedtls.c`: PSA `PSA_KEY_TYPE_AES` + `PSA_ALG_CTR` (`psa_cipher_encrypt_setup`, `psa_cipher_set_iv`, `psa_cipher_update`, `psa_cipher_finish`), `fail()` on any error, plus a first-call self-test against NIST SP 800-38A F.5.1 (CTR-AES128 block 1: key `2b7e151628aed2a6abf7158809cf4f3c`, counter `f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff`, plaintext `6bc1bee22e409f96e93d7e117393172a`, ciphertext `874d6191b620e3261bef6864990db6ce`), as the HMAC self-test does.

- [ ] **Step 4: Run the tests**

Run: `sh lora/test_host/run.sh`
Expected: every test binary runs and exits 0.

- [ ] **Step 5: Commit**

```bash
git add lora/main/proto.h lora/main/proto.c lora/main/hmac_mbedtls.c lora/test_host/fake_hmac.c lora/test_host/test_proto.c
git commit -m "LoRa proto: list version in HELLO/REPLY, NETS packet, AES-CTR"
```

---

### Task 2: Network list module (`nets.c`): serialise, encrypt into parts, reassemble, rank

**Files:**
- Create: `lora/main/nets.h`, `lora/main/nets.c`
- Create: `lora/test_host/test_nets.c`
- Modify: `lora/test_host/run.sh` (add `../main/nets.c` to `SRCS`), `lora/main/CMakeLists.txt` (add `"nets.c"`)

**Interfaces:**
- Consumes: `lr_nets_t`, `LR_NETS_CT_MAX`, `LR_NETS_PARTS_MAX`, `lr_aes128_ctr`, `lr_hmac_sha256` (Task 1).
- Produces (`nets.h`):

```c
#define RN_MAX 8
typedef struct { char ssid[33]; char pass[64]; } rn_net_t;
typedef struct { uint8_t ver; uint8_t relay_ip[4]; uint8_t n; rn_net_t net[RN_MAX]; } rn_list_t;
typedef struct { uint8_t bssid[6]; uint8_t ch; } rn_hint_t;     /* per list index; ch 0 = unknown */
typedef struct { char ssid[33]; int8_t rssi; } rn_seen_t;        /* one scan result */

/* Plaintext: [relay_ip4][n] then per net [ssid_len][ssid][pass_len][pass]. Returns bytes, 0 if cap too small. */
size_t rn_serialize(const rn_list_t *l, uint8_t *out, size_t cap);
/* Inverse; false on any length overrun, n > RN_MAX, ssid_len 0 or > 32, pass_len > 63, trailing bytes. */
bool rn_parse(const uint8_t *in, size_t len, uint8_t ver, rn_list_t *out);
/* Encryption key: first 16 bytes of HMAC-SHA256(key, "nets"). */
void rn_key(const uint8_t key[16], uint8_t out[16]);
/* Encrypt the list into parts of up to LR_NETS_CT_MAX bytes; counter block = nonce8 || part || 0x00*7.
 * Returns the part count (1..LR_NETS_PARTS_MAX). */
int rn_make_parts(const rn_list_t *l, uint8_t rid, const uint8_t nonce[8], const uint8_t key[16],
                  lr_nets_t parts[LR_NETS_PARTS_MAX]);

typedef struct {
    uint8_t nonce[8], ver, count;
    uint8_t have;                               /* bit per part */
    size_t  len[LR_NETS_PARTS_MAX];
    uint8_t ct[LR_NETS_PARTS_MAX][LR_NETS_CT_MAX];
} rn_asm_t;
void rn_asm_start(rn_asm_t *a, const uint8_t nonce[8], uint8_t ver);
/* Takes a verified part. Ignores parts of another nonce or version, or whose count differs
 * from the first part's. Returns true once every part is in, decrypted and parsed into *out. */
bool rn_asm_add(rn_asm_t *a, const lr_nets_t *p, const uint8_t key[16], rn_list_t *out);

/* List indices of networks heard in the scan, strongest first (best RSSI per SSID). Returns the count. */
int rn_rank(const rn_list_t *l, const rn_seen_t *seen, int n_seen, int order[RN_MAX]);
```

- [ ] **Step 1: Write the failing tests** in `test_nets.c`, each with assertions:
  - `test_nets_roundtrip_one_part`: 3 networks with short names → `rn_make_parts` returns 1; `rn_asm_add` returns true and the list equals the input (ver, relay_ip, n, every ssid/pass).
  - `test_nets_worst_case_parts`: 8 networks, 32-byte SSIDs, 63-byte passwords → `rn_serialize` returns 781; `rn_make_parts` returns 4; reassembly feeding parts in order 3,1,0,2 returns true only on the 4th call.
  - `test_nets_encrypted`: the ciphertext of part 0 does not contain the password bytes (`memmem`-style scan for one password finds nothing).
  - `test_nets_empty_list_roundtrip`: `n = 0`, `ver = 7` → one part, reassembles to `n == 0 && ver == 7`.
  - `test_asm_missing_part`: 2-part list, only part 0 given → `rn_asm_add` false; `*out` untouched (compare against a sentinel-filled copy).
  - `test_asm_other_nonce_ignored`: part from nonce B fed to an assembler started for nonce A → false, `have == 0`.
  - `test_asm_duplicate_part`: part 0 given twice of a 2-part list → false both times.
  - `test_parse_rejects_overrun`: a serialised list with its last byte cut, and one with `ssid_len = 33` → `rn_parse` false.
  - `test_rank_strongest_first`: list `{A, B, C}`, scan `{B -70, X -40, A -60, B -55}` → returns 2, `order = {1, 0}` (B at -55 beats A at -60; X not in list; C not heard).

- [ ] **Step 2: Run and see them fail**

Run: `sh lora/test_host/run.sh`
Expected: `nets.h` not found.

- [ ] **Step 3: Implement** `nets.c` per the interfaces. `rn_make_parts` serialises into an 800-byte buffer, splits evenly-from-the-front into `LR_NETS_CT_MAX` chunks, encrypts each chunk with `rn_key` and its own counter block. `rn_asm_add` decrypts and parses only when `have` covers all `count` parts.

- [ ] **Step 4: Run the tests**

Run: `sh lora/test_host/run.sh`
Expected: all pass, including `test_nets.exe`.

- [ ] **Step 5: Commit**

```bash
git add lora/main/nets.h lora/main/nets.c lora/main/CMakeLists.txt lora/test_host/test_nets.c lora/test_host/run.sh
git commit -m "LoRa: network list module (encrypted NETS parts, reassembly, ranking)"
```

---

### Task 3: Pure decisions: repeat HELLO, reply path, path race

**Files:**
- Modify: `lora/main/relay_logic.h`, `lora/main/relay_logic.c`, `lora/test_host/test_relay_logic.c`
- Modify: `lora/main/remote_logic.h`, `lora/main/remote_logic.c`, `lora/test_host/test_remote_logic.c`

**Interfaces:**
- Produces (`relay_logic.h`):

```c
#define RL_NONCE_CAP_MS 20000
/* rl_nonce_slot_t gains: uint8_t chal[LR_NONCE_LEN]; uint64_t first_ms; uint8_t used_chal[LR_NONCE_LEN]; */
typedef enum { RL_HELLO_NEW, RL_HELLO_REPEAT, RL_HELLO_IGNORE } rl_hello_t;
/* Same chal as the live, unused nonce and under the cap: copy that nonce to out, restart its TTL -> REPEAT.
 * Same chal as the nonce a CMD already used -> IGNORE (out untouched).
 * Otherwise issue `fresh` (voids the old one), out = fresh -> NEW. */
rl_hello_t rl_nonce_hello(rl_nonce_slot_t *s, const uint8_t chal[LR_NONCE_LEN], const uint8_t fresh[LR_NONCE_LEN],
                          uint64_t now_ms, uint8_t out[LR_NONCE_LEN]);

typedef struct { uint8_t udp; uint32_t ip; uint16_t port; } rl_path_t;   /* udp 0 = LoRa; ip/port network order */
/* Record `from` as the remote's reply path only for a fresh CMD. */
void rl_path_note(rl_path_t *rec, rl_check_t chk, const rl_path_t *from);
```

  `rl_nonce_check` FRESH now also needs `now_ms - first_ms < RL_NONCE_CAP_MS`, and stores `used_chal = chal`. `rl_nonce_issue` keeps its signature, sets `first_ms = issued_ms` and leaves `chal` zero (local callers have none).
- Produces (`remote_logic.h`):

```c
typedef enum { RM_PATH_NONE, RM_PATH_LORA, RM_PATH_UDP } rm_path_t;
/* First valid NONCE picks the path: true if `from` is (now) the chosen path, false if the other one won. */
bool rm_path_take(rm_path_t *chosen, rm_path_t from);
```

- [ ] **Step 1: Write the failing tests**

```c
/* test_relay_logic.c */
static void test_hello_repeat_same_nonce(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t ch[8], f1[8], f2[8], out[8];
    nonce_of(ch, 1); nonce_of(f1, 2); nonce_of(f2, 3);
    assert(rl_nonce_hello(&s, ch, f1, 0, out) == RL_HELLO_NEW && memcmp(out, f1, 8) == 0);
    assert(rl_nonce_hello(&s, ch, f2, 6000, out) == RL_HELLO_REPEAT && memcmp(out, f1, 8) == 0);
    assert(rl_nonce_check(&s, f1, 15000) == RL_FRESH);          /* TTL restarted at 6000 */
}

static void test_hello_repeat_cap(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t ch[8], f1[8], f2[8], out[8];
    nonce_of(ch, 1); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, ch, f1, 0, out);
    rl_nonce_hello(&s, ch, f2, 9000, out);
    rl_nonce_hello(&s, ch, f2, 18000, out);
    assert(rl_nonce_check(&s, f1, 20000) == RL_REJECT);         /* 20 s cap from the first issue */
    assert(rl_nonce_hello(&s, ch, f2, 21000, out) == RL_HELLO_NEW && memcmp(out, f2, 8) == 0);
}

static void test_hello_after_use_ignored(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t ch[8], f1[8], f2[8], out[8];
    nonce_of(ch, 1); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, ch, f1, 0, out);
    assert(rl_nonce_check(&s, f1, 500) == RL_FRESH);
    nonce_of(out, 0x77);
    assert(rl_nonce_hello(&s, ch, f2, 900, out) == RL_HELLO_IGNORE && out[0] == 0x77);
    assert(rl_nonce_check(&s, f1, 950) == RL_DUPLICATE);        /* used nonce still answers retries */
}

static void test_hello_other_chal_new(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t c1[8], c2[8], f1[8], f2[8], out[8];
    nonce_of(c1, 1); nonce_of(c2, 9); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, c1, f1, 0, out);
    assert(rl_nonce_hello(&s, c2, f2, 100, out) == RL_HELLO_NEW);
    assert(rl_nonce_check(&s, f1, 200) == RL_REJECT);
}

static void test_path_only_fresh_cmd_moves(void)
{
    rl_path_t rec = { 0 }, udp = { 1, 0x0A01A8C0, 5000 };
    rl_path_note(&rec, RL_DUPLICATE, &udp); assert(rec.udp == 0);
    rl_path_note(&rec, RL_REJECT, &udp);    assert(rec.udp == 0);
    rl_path_note(&rec, RL_FRESH, &udp);     assert(rec.udp == 1 && rec.ip == udp.ip && rec.port == 5000);
}

/* test_remote_logic.c */
static void test_path_take_first_wins(void)
{
    rm_path_t c = RM_PATH_NONE;
    assert(rm_path_take(&c, RM_PATH_UDP) && c == RM_PATH_UDP);
    assert(!rm_path_take(&c, RM_PATH_LORA) && c == RM_PATH_UDP);
    assert(rm_path_take(&c, RM_PATH_UDP));
}
```

  Existing nonce tests must keep passing unchanged (`rl_nonce_issue` + `rl_nonce_check`).

- [ ] **Step 2: Run and see them fail**

Run: `sh lora/test_host/run.sh`
Expected: compile errors for the new names.

- [ ] **Step 3: Implement** the functions above in `relay_logic.c` and `remote_logic.c`.

- [ ] **Step 4: Run the tests**

Run: `sh lora/test_host/run.sh`
Expected: all pass.

- [ ] **Step 5: Commit**

```bash
git add lora/main/relay_logic.* lora/main/remote_logic.* lora/test_host/test_relay_logic.c lora/test_host/test_remote_logic.c
git commit -m "LoRa logic: repeat-HELLO nonce reuse, reply path on fresh CMD, path race"
```

---

### Task 4: Relay: network list storage and page

**Files:**
- Modify: `lora/main/relay_config.h`, `lora/main/relay_config.c`
- Modify: `lora/main/relay_web.c`
- Modify: `lora/main/relay_main.c` (relay IP into the list on `IP_EVENT_STA_GOT_IP`; `rec_hello` call)

**Interfaces:**
- Consumes: `rn_list_t`, `RN_MAX` (Task 2); `wu_valid_ssid`, `wu_valid_wifi_pass`, `wu_form_get`, `post_ok`, `flash`, `back_home` (existing).
- Produces (`relay_config.h`), list kept **outside** `relay_cfg_t` (its copies already sit on small task stacks):

```c
void cfg_nets_get(rn_list_t *out);                 /* consistent snapshot; ver 0 = never set */
/* Validates, bumps ver (first one random 1..255 as rset_post does, then +1, 255 -> 1), saves blob "nets". */
bool cfg_nets_set(const rn_list_t *in);
void cfg_nets_relay_ip(const uint8_t ip[4]);       /* bumps ver only if the IP changed and the list was ever set */
```

  `remote_rec_t` gains `uint8_t nver; uint32_t via_ip;` (0 = LoRa; network order). `rec_hello` becomes
  `void rec_hello(int rid, uint16_t batt_mv, uint8_t sver, uint8_t nver, const uint8_t fw[4], float rssi, float snr, uint32_t via_ip);`
  The record blob size changes: old records load as zeroed (existing `len != sizeof` path), acceptable.
- Page: new card "Wi-Fi networks for remotes" listing each SSID (escaped, no password), the list version, the relay's IP; a form POST `/nets` with `a=add` (`ssid`, `pass`: same SSID replaces it, empty pass keeps the stored one; full list → error flash), `a=del` (`i` index). Register `/nets`; raise `hc.max_uri_handlers` to 15. The remote card's signal line shows `Wi-Fi from a.b.c.d` when `via_ip != 0`, else the current RSSI/SNR text, and shows "list vN applied" when `rec.nver == list ver`.

- [ ] **Step 1: Implement** storage (`nets` blob, loaded in `load()`, not erased by `cfg_reset`, which keeps remote-facing data), the `/nets` handler, the card, and in `wifi_event` on GOT_IP call `cfg_nets_relay_ip` with the 4 address bytes. Update the existing `rec_hello` call in `handle_packet` to pass `m.nver` and `0` for now.

- [ ] **Step 2: Build the relay**

Run: build as in `docs/DEV_SETUP.md` §relay (`idf.py -B build_relay ... build`).
Expected: builds with no warnings.

- [ ] **Step 3: Bench check on the relay** (flash COM9): add two networks, replace one with an empty password (stored one kept), delete one, add a ninth on a full list (error). The page never shows a password; the version moves on every change; reboot: list and version survive; the relay IP shown matches the boot log.

- [ ] **Step 4: Commit**

```bash
git add lora/main/relay_config.* lora/main/relay_web.c lora/main/relay_main.c
git commit -m "Relay: Wi-Fi network list for remotes, on the page and in NVS"
```

---

### Task 5: Relay: UDP transport, reply paths, NETS after the reply

**Files:**
- Create: `lora/main/relay_udp.h`, `lora/main/relay_udp.c`
- Modify: `lora/main/relay_main.c`, `lora/main/board.h`, `lora/main/CMakeLists.txt`
- Create: `lora/tools/udp_check.py`

**Interfaces:**
- Consumes: `rl_nonce_hello`, `rl_path_t`, `rl_path_note` (Task 3); `rn_make_parts`, `cfg_nets_get` (Tasks 2, 4); `lr_nets_encode` (Task 1).
- Produces:
  - `board.h`: `#define LR_UDP_PORT 47100`.
  - `relay_udp.h`:

```c
typedef struct { uint8_t buf[LR_MAX_PKT]; uint8_t len; rl_path_t from; } udp_in_t;
void relay_udp_start(QueueHandle_t in_q);     /* task: recvfrom on LR_UDP_PORT, drops len > LR_MAX_PKT, posts udp_in_t */
bool relay_udp_send(const rl_path_t *to, const uint8_t *buf, size_t len);
```

  - `relay_main.c`: `static void tx(const rl_path_t *to, const uint8_t *pkt, size_t n)` (LoRa if `!to->udp` and `s_radio_ok`, else UDP); `handle_packet(const uint8_t *buf, int len, const rl_path_t *from)`; `static rl_path_t s_path[NUM_REMOTES]`.

Behaviour in `relay_main.c` (spec, Relay 2-5 and Network list sync 1-5):
  - HELLO: `rl_nonce_hello`; NEW or REPEAT → NONCE `tx` to `from`; IGNORE → nothing. `rec_hello(..., m.nver, ..., from->udp ? from->ip : 0)`; RSSI/SNR only for LoRa.
  - CMD: `rl_path_note(&s_path[rid-1], check, from)` after `rl_nonce_check`; DUPLICATE resends `s_ack_pkt` to **`from`**.
  - `send_reply`: build REPLY with `m.nver = list.ver` when `list.ver != 0 && list.ver != rec.nver`; encode, **store in `s_ack_pkt` first**, then `tx(&s_path[i], ...)` (no early return when the radio is down). After an ACK-stage or final reply that offered `nver`, once per nonce (`static uint8_t s_nets_nonce[NUM_REMOTES][8]`), `rn_make_parts` and `tx` each part on the same path.
  - `radio_task`: `uint8_t buf[LR_NETS_MAX]`; after each `radio_recv` slice, drain the UDP queue into `handle_packet`; LoRa packets come with `rl_path_t lora = {0}`.
  - `relay_udp_start` after `wifi_start()`; queue depth 8.
- `lora/tools/udp_check.py <relay-ip> <rid>-<32hex pairing code>`: sends a signed HELLO (same layout as `proto.h`, Python `hmac`, `nver` 0) to `LR_UDP_PORT` from a fresh socket, waits 2 s, prints `OK: NONCE in <ms> ms from <ip>` when a NONCE with a valid MAC echoing the challenge comes back, else `NO ANSWER` and exit 1. It never sends a CMD, so it cannot move a gate. `--selftest` (no network): its HELLO is 26 bytes with type 1 at offset 0, rid at 1 and `nver` 0 at offset 17; a NONCE it builds itself with the same key passes its own check, and the same NONCE with one bit flipped, or echoing a different challenge, fails.

- [ ] **Step 1: Implement** `relay_udp.c` (FreeRTOS task, lwIP `socket/bind/recvfrom/sendto`, 3 KB stack) and the `relay_main.c` changes above.

- [ ] **Step 2: Build the relay and run host tests**

Run: relay build; `sh lora/test_host/run.sh`
Expected: clean build; tests pass.

- [ ] **Step 3: Write `udp_check.py`, run its self-test**

Run: `python -I lora/tools/udp_check.py --selftest`
Expected: `selftest OK`.

- [ ] **Step 4: Bench check on the relay**
  - From the PC: `python -I lora/tools/udp_check.py 192.168.1.217 <remote 3's pairing code>` → `OK: NONCE ...`. Same with one byte of the key changed → `NO ANSWER`. A 40-byte junk datagram (`python -c` one-liner) → nothing in `/log` beyond a debug line, relay keeps working.
  - Press remote 3 over LoRa (firmware still old): opens as before, card shows LoRa RSSI. (An old remote sends a 25-byte HELLO, which the new relay rejects: flash the new remote firmware from Task 6 before relying on presses. Note this in the commit message.)
  - Temporarily force `s_radio_ok = false`: `udp_check.py` still gets a NONCE. Revert.

- [ ] **Step 5: Commit**

```bash
git add lora/main/relay_udp.* lora/main/relay_main.c lora/main/board.h lora/main/CMakeLists.txt lora/tools/udp_check.py
git commit -m "Relay: UDP path for remotes, replies on the fresh CMD's path, NETS sync"
```

---

### Task 6: Remote: Wi-Fi join, UDP, path race, NETS collection

**Files:**
- Create: `lora/main/remote_net.h`, `lora/main/remote_net.c`
- Modify: `lora/main/remote_main.c`, `lora/main/remote_setup.c`, `lora/main/board.h`, `lora/main/CMakeLists.txt`

**Interfaces:**
- Consumes: `rn_list_t`, `rn_hint_t`, `rn_seen_t`, `rn_rank`, `rn_asm_*` (Task 2); `rm_path_take` (Task 3); `lr_nets_decode`, `nver` (Task 1); `LR_UDP_PORT` (Task 5).
- Produces:
  - `board.h`: `UDP_HELLO_RESEND_MS 1000`, `WIFI_JOIN_MS 5000`, `UDP_NONCE_GRACE_MS 2000`, `UDP_KEEPALIVE_MS 10000`, `NETS_EXTRA_MS 8000`, `RX_SLICE_MS 20`.
  - `remote_net.h`:

```c
/* Start in the background: scan the hinted channels (wifi_scan_config_t.channel_bitmap; full scan if a
 * network has no hint or none was found), join the strongest listed network (rn_rank) by BSSID+channel,
 * next strongest on failure, all within WIFI_JOIN_MS. Saves the joined network's hint to NVS ("nhint"). */
void rnet_start(const rn_list_t *l);
bool rnet_ready(void);                           /* IP and UDP socket up */
bool rnet_failed(void);                          /* gave up: no network, join failed, or deadline */
uint32_t rnet_ready_ms(void);                    /* now_ms() when it became ready */
bool rnet_send(const uint8_t *buf, size_t len);  /* to relay_ip:LR_UDP_PORT */
int  rnet_recv(uint8_t *buf, size_t cap);        /* non-blocking; only from relay_ip:LR_UDP_PORT; 0 if none */
void rnet_stop(void);                            /* close socket, esp_wifi_stop + deinit; safe to call twice */
```

  - `remote_main.c`: `static rn_list_t s_nets;` loaded from NVS blob `"nets"` in `settings_load`; `static rm_path_t s_path;`; `static int xp_recv(uint8_t *buf, size_t cap, rm_path_t *from)` (one `RX_SLICE_MS` radio slice unless the radio is asleep, then `rnet_recv`).

Behaviour (spec, Remote 2-7, Network list sync 4):
  - `exchange()`: encode HELLO with `nver = s_nets.ver`; `rnet_start` if `s_nets.n > 0`; LoRa HELLO at 0, 1.5 s, 3 s (`NONCE_WAIT_MS` × `MAX_TRIES`, unchanged); UDP HELLO (same bytes) as soon as `rnet_ready()`, then every `UDP_HELLO_RESEND_MS`. The phase ends at the first NONCE echoing the challenge (`rm_path_take`), or when LoRa's tries are spent **and** (`rnet_failed()` or no list or `now - rnet_ready_ms() >= UDP_NONCE_GRACE_MS`). Winner LoRa → `rnet_stop()`; winner UDP → `radio_sleep()`. CMD and its `MAX_TRIES` retries only on `s_path`.
  - `wait_msg` takes packets via `xp_recv` from `s_path` only; NETS packets for the current nonce go to an `rn_asm_t` started when a REPLY with `nver != 0 && nver != s_nets.ver` arrives; on completion save blob `"nets"`, erase `"nhint"`, log `network list vN saved (K networks)`.
  - FINAL wait over UDP: resend the CMD bytes every `UDP_KEEPALIVE_MS`.
  - After a final result, if a list is expected and incomplete, keep receiving for up to `NETS_EXTRA_MS`, then go on (LED, sleep) whatever happened.
  - A new press while the gate moves runs a fresh `exchange()`: `rnet_start` while already ready keeps the connection; after `rnet_stop` it joins again; the radio is woken with `radio_init()` again if UDP had won (or keep it in standby instead of sleep: builder's choice, measure the current).
  - `go_to_sleep` calls `rnet_stop()`.
  - `remote_setup.c` `remote_creds_save`: also erase `"nets"` and `"nhint"` (a re-paired remote gets its slot's list fresh).

- [ ] **Step 1: Implement** `remote_net.c` and the `remote_main.c` / `remote_setup.c` changes.

- [ ] **Step 2: Build the remote and run host tests**

Run: remote build as in `docs/DEV_SETUP.md`; `sh lora/test_host/run.sh`
Expected: clean build; tests pass.

- [ ] **Step 3: Bench: first sync and list change** (relay and remote 3 on the apartment network, both new firmware). Add the apartment network on the relay page. Press remote 3 over LoRa → remote log `network list vN saved (1 networks)`; relay card shows `list vN applied` on the next press. Change the list, press once → new version saved.

- [ ] **Step 4: Bench: path race**
  - LoRa working: press → log shows LoRa won and Wi-Fi stopped; card shows LoRa RSSI.
  - Relay LoRa antenna removed: press → Wi-Fi wins, gate moves, card shows `Wi-Fi from <remote ip>`; FINAL colour arrives (keepalive covers a 20-40 s move).
  - Relay Wi-Fi down (unplug the AP): press behaves as today over LoRa; time from press to NONCE unchanged.
  - Remote with no list (fresh pairing): no Wi-Fi start in the log.

- [ ] **Step 5: Bench: brown-out check** (spec, Left to the builder): bench supply at 3.5 V then 3.4 V, press with the relay's antenna attached so both paths transmit together. No reset (`rst:` line) in the remote log. Only if it resets: delay the first UDP HELLO until `radio_send` of the LoRa HELLO has returned, and note it in the commit.

- [ ] **Step 6: Commit**

```bash
git add lora/main/remote_net.* lora/main/remote_main.c lora/main/remote_setup.c lora/main/board.h lora/main/CMakeLists.txt
git commit -m "Remote: race LoRa and Wi-Fi (UDP) to the relay, collect the network list"
```

---

### Task 7: Docs and in-place checks

**Files:**
- Modify: `docs/LORA_REMOTE.md`

- [ ] **Step 1: Document** in `docs/LORA_REMOTE.md`: the Wi-Fi fallback in a paragraph; the relay page's network card; DHCP reservation for the relay on the garage router; per-floor check with `udp_check.py` (run from a laptop or phone (Pydroid) on each floor's Wi-Fi, a floor that prints `NO ANSWER` stays off the list); lost remote → disable on the relay page and change the Wi-Fi passwords; firmware compatibility (relay and remotes must be updated together: the HELLO grew to 26 B).

- [ ] **Step 2: In place** (relay in the cellar): `udp_check.py` from every floor's network; then press from each floor (card shows which network address carried it), from the cellar and from the street (LoRa wins, same speed as today). Network choice: where two listed networks are heard, the remote log shows the stronger one joined.

- [ ] **Step 3: Battery**: after a day of normal use, compare remote 3's voltage drop with the readings already recorded (memory: ~7 mV/day, Dec 6-9).

- [ ] **Step 4: Commit**

```bash
git add docs/LORA_REMOTE.md
git commit -m "Docs: remote Wi-Fi fallback setup and per-floor check"
```
