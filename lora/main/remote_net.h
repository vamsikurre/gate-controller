/* remote_net.h — the remote's Wi-Fi path to the relay: join a listed network, then UDP. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "nets.h"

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
