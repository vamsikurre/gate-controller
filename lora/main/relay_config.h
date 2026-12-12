/*
 * relay_config.h — relay settings and per-remote records, kept in NVS.
 * First boot (or a missing key) takes values from secrets.h; after that the
 * stored values win. cfg_reset() puts Wi-Fi, gates, TX power and the page password back to secrets.h;
 * remote keys, names, in-use and enable flags and records are kept (revocation stays revoked).
 * A removed remote is saved as an unused slot with a zero key, never erased: an erased
 * key would fall back to REMOTE_KEYS and bring slot 1 or 2 back.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "nets.h"
#include "proto.h"
#include "remote_logic.h"

#define RELAY_MAX_REMOTES 16   /* remote ids 1..16 */
#define LOCAL_RID 0            /* relay buttons and console: records in rec_*(0), never a remote slot */

typedef struct {
    char    wifi_ssid[33], wifi_pass[64];
    char    gate_ip[2][40], gate_key[2][33];
    char    page_pass[64];                     /* page login and hotspot key */
    uint8_t rkey[RELAY_MAX_REMOTES][LR_KEY_LEN];
    bool    renabled[RELAY_MAX_REMOTES];
    bool    ruse[RELAY_MAX_REMOTES];           /* slot holds a paired remote */
    char    rname[RELAY_MAX_REMOTES][25];      /* 1..24 bytes when in use */
    int8_t  tx_dbm;
    rm_settings_t rset[RELAY_MAX_REMOTES];   /* wanted per-remote settings; ver 0 = never set */
} relay_cfg_t;

typedef struct {
    bool     seen;
    int64_t  last_time;       /* unix seconds; 0 if the clock was not synced */
    int64_t  last_uptime_s;   /* esp_timer seconds at that moment */
    uint16_t batt_mv;
    int16_t  rssi;            /* dBm */
    int8_t   snr;             /* dB */
    uint8_t  gate, cmd, result;   /* result 0 = none yet */
    uint8_t  sver;            /* settings version the remote reported */
    uint8_t  fw[4];           /* firmware commit prefix the remote reported */
    uint8_t  nver;            /* network list version the remote reported */
    uint32_t via_ip;          /* sender IP (network order) if the last HELLO came over Wi-Fi, else 0 */
} remote_rec_t;

void cfg_init(void);                   /* nvs_flash_init() first */
void cfg_get(relay_cfg_t *out);        /* consistent snapshot */
bool cfg_set(const relay_cfg_t *in);   /* validates every field; false = nothing saved */
void cfg_nets_get(rn_list_t *out);                 /* consistent snapshot; ver 0 = never set */
bool cfg_nets_set(const rn_list_t *in);            /* validates, bumps ver, saves; false = nothing saved */
void cfg_nets_relay_ip(const uint8_t ip[4]);
void cfg_nets_learn(const char *ssid, const char *pass);  /* add/update a network the relay joined (rn_learn) */       /* bumps ver only if the IP changed and the list was ever set */
void cfg_reset(void);                  /* erase settings (not records); caller reboots */

void rec_hello(int rid, uint16_t batt_mv, uint8_t sver, uint8_t nver, const uint8_t fw[4]);
void rec_via(int rid, uint32_t via_ip, float rssi, float snr);   /* how the press arrived: via_ip 0 = LoRa */
void rec_cmd(int rid, uint8_t gate, uint8_t cmd);
void rec_result(int rid, uint8_t result);   /* also persists the record */
void rec_get(int rid, remote_rec_t *out);
void rec_clear(int rid);                    /* forget a removed remote's record (persisted) */

void cfg_page_pass(char out[64]);        /* stored page password, else RELAY_PAGE_PASS */

/* relay_main.c */
bool relay_gate_test(int gate, char *body, size_t cap);   /* GET /status; true on HTTP 200 */
bool relay_wifi_connected(void);
bool relay_ap_active(void);
int relay_ap_manual_left_s(void);
#define RELAY_LOG_SIZE 6144
size_t relay_log_read(char *out, size_t cap);   /* recent ESP log, oldest first (relay_main.c) */   /* > 0 while the buttons' hotspot is on: seconds left */
