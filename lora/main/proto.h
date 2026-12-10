/*
 * proto.h — LoRa remote <-> relay packets. Pure C, host-testable.
 *
 * Wire layout (MAC = first LR_MAC_LEN bytes of HMAC-SHA256(key, all preceding bytes)):
 *   HELLO [type][rid][chal8][batt_mv u16][sver][fw4][nver][mac8] 26 B  remote -> relay: "give me a nonce"
 *         fw = first 8 hex digits of the remote's firmware commit (0 if unknown)
 *         nver = Wi-Fi network list version the remote holds (0 = none)
 *   NONCE [type][rid][chal8][nonce8][mac8]         26 B  relay  -> remote, echoes the challenge
 *   CMD   [type][rid][gate][cmd][nonce8][mac8]     20 B  remote -> relay, valid once, 10 s
 *   REPLY [type][rid][stage][result][nonce8][sver][tx_dbm][dclick_ms u16][nver][mac8]
 *                                                  25 B  relay  -> remote, bound to the nonce
 *         nver = list version the relay is about to send (0 = none)
 *   NETS  [type][rid][nonce8][ver][part][count][ct...][mac8]  <= 255 B  relay -> remote, Wi-Fi list
 *         ct = AES-128-CTR slice of the list, iv chosen by the caller
 * u16 fields little endian. sver in HELLO = remote's settings version; in REPLY
 * the settings block applies when sver != 0 (range-checked by the remote).
 * The type byte is inside the MAC, so one kind of packet cannot pass as another.
 * chal is the remote's fresh random challenge: a replayed old NONCE (and the old
 * replies bound to it) cannot fool a remote, which only accepts its own challenge.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define LR_KEY_LEN   16
#define LR_NONCE_LEN 8
#define LR_MAC_LEN   8
#define LR_MAX_PKT   26
#define LR_NETS_MAX  255
#define LR_NETS_HDR  13      /* type, rid, nonce8, ver, part, count */
#define LR_NETS_CT_MAX (LR_NETS_MAX - LR_NETS_HDR - LR_MAC_LEN)
#define LR_NETS_PARTS_MAX 4

typedef enum { LR_HELLO = 1, LR_NONCE = 2, LR_CMD = 3, LR_REPLY = 4, LR_NETS = 5 } lr_type_t;
typedef enum { LR_GATE_FRONT = 0, LR_GATE_BACK = 1 } lr_gate_t;
typedef enum { LR_CMD_OPEN = 0, LR_CMD_CLOSE = 1, LR_CMD_PARTIAL = 2 } lr_cmd_t;
typedef enum { LR_STAGE_ACK = 0, LR_STAGE_FINAL = 1 } lr_stage_t;
typedef enum {
    LR_RES_MOVING = 1,     /* relay reached the gate, it is moving          */
    LR_RES_BUSY,           /* gate refused (state machine busy)             */
    LR_RES_UNREACHABLE,    /* relay could not reach the gate over Wi-Fi     */
    LR_RES_OPEN,           /* final: fully open                             */
    LR_RES_CLOSED,         /* final: fully closed                           */
    LR_RES_STOPPED,        /* final: stopped / partial open done            */
    LR_RES_FAULT,          /* final: timeout or obstruction                 */
} lr_result_t;
typedef enum { LR_OK = 0, LR_BAD_LEN, LR_BAD_TYPE, LR_BAD_FIELD, LR_BAD_MAC } lr_err_t;

typedef struct {
    uint8_t type, rid, gate, cmd, stage, result;
    uint8_t nonce[LR_NONCE_LEN];
    uint8_t chal[LR_NONCE_LEN];      /* HELLO and NONCE only */
    uint16_t batt_mv;                /* HELLO */
    uint8_t sver;                    /* HELLO: current; REPLY: offered (0 = none) */
    uint8_t fw[4];                   /* HELLO: firmware commit hash prefix */
    int8_t s_tx_dbm;                 /* REPLY settings block */
    uint16_t s_dclick_ms;
    uint8_t nver;                    /* HELLO: list held (0 = none); REPLY: list about to be sent */
} lr_msg_t;

typedef struct {
    uint8_t rid;
    uint8_t nonce[LR_NONCE_LEN];
    uint8_t ver, part, count;
    uint8_t ct[LR_NETS_CT_MAX];
    size_t ct_len;
} lr_nets_t;

/* NETS is longer than lr_msg_t packets, so it has its own pair; lr_decode rejects it (LR_BAD_TYPE). */
size_t lr_nets_encode(const lr_nets_t *p, const uint8_t key[LR_KEY_LEN], uint8_t out[LR_NETS_MAX]);
lr_err_t lr_nets_decode(const uint8_t *buf, size_t len, const uint8_t key[LR_KEY_LEN], lr_nets_t *out);

/* Serialise m (fields are not validated) and append its MAC. Returns the length. */
size_t lr_encode(const lr_msg_t *m, const uint8_t key[LR_KEY_LEN], uint8_t out[LR_MAX_PKT]);

/* Check length, type, MAC (constant time), then field ranges. *out valid only on LR_OK. */
lr_err_t lr_decode(const uint8_t *buf, size_t len, const uint8_t key[LR_KEY_LEN], lr_msg_t *out);

/* Remote id of a packet, to pick the key before decoding; -1 if too short. */
int lr_peek_rid(const uint8_t *buf, size_t len);

/* Provided by hmac_mbedtls.c on target, by test_host/fake_hmac.c on the PC. */
void lr_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t len, uint8_t out[32]);

/* AES-128-CTR in place, big-endian 128-bit counter starting at iv. Target: hmac_mbedtls.c; PC: fake_hmac.c. */
void lr_aes128_ctr(const uint8_t key[16], const uint8_t iv[16], uint8_t *buf, size_t len);
