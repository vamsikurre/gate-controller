# Remote Wi-Fi fallback: design

Date: 2026-12-10

## Why

The relay belongs at the cellar entrance: that is where the remotes are used (inside the
cellar, and on the street when arriving). From there LoRa cannot reach the apartment, and
the owner wants the same remote to open the gates from the apartment too. The apartment
network (192.168.1.x) routes to the garage network (192.168.2.x): checked on 2026-12-10,
a PC at 192.168.1.20 reached both gate controllers.

## Goals

- A press from any floor opens or closes the gate, the same way it does over LoRa,
  in about 2-3 s from press to gate moving. Each floor has its own Wi-Fi network, so a
  remote stores several networks and joins the strongest one it can hear.
- Presses in the cellar or on the street behave as they do now: same speed, same result
  colours.
- Security as strong as LoRa: the same signed messages, nonces and replay protection.

## Non-goals

- Opening from outside the home networks (internet, cloud). The RainMaker app already
  covers that.
- The remote talking to the gate controllers directly. Only the relay holds the gate keys.
- Over-the-air updates for remotes.

## Anti-goals (a failure even if it works)

- Cellar presses get slower, or a press runs the gate twice.
- Battery life drops noticeably at a few presses a day.
- The relay's web page becomes unusable while a remote waits for a result.

## Constraints

- Remotes: XIAO ESP32S3 + Wio-SX1262, battery 702030 LiPo, deep sleep between presses.
  Remote1 and remote 3 have a 2.4 GHz antenna on the XIAO's U.FL. The remote already
  brings Wi-Fi up for its setup hotspot (`remote_setup.c`).
- Packets (`proto.h`) are transport-agnostic: HMAC over every field, 26 bytes max
  (`LR_MAX_PKT`) for the command packets; receive buffers grow for NETS.
- The relay keeps **one** live nonce per remote (`rl_nonce_issue` voids the older one).
- The relay's `handle_packet` and the reply path run in the radio task; a second task
  calling them would race.
- The relay's HTTP server handles one request at a time.
- Peak current: Wi-Fi TX (~350 mA) and LoRa TX at 22 dBm (~120 mA) can overlap on one
  small LiPo with a protection board.

## Approaches

1. **UDP carrying the existing packets (chosen).** Same bytes as LoRa, one small UDP
   datagram each way. The relay feeds them into the existing handler. No connection
   setup, so it fits the time budget.
2. **HTTP POST to the relay.** Rejected: a connection per step adds latency, and a remote
   waiting up to 45 s for FINAL would block the single-request web server.
3. **Remote calls the gate controllers.** Rejected by the owner: the relay stays the only
   holder of gate keys and the only place gate logic runs.

Timing, decided by the owner: **try both paths at once** (not Wi-Fi only after LoRa gives
up). Wi-Fi starts joining the moment the remote wakes; the first path to answer the HELLO
carries the rest of the press.

## Design

### Remote

1. **Network list, owned by the relay** (owner's decision): up to 8 Wi-Fi networks and
   the relay's own IP address, delivered to the remote by the relay (see Network list
   sync) and stored in the remote's NVS. Nothing is typed into the remote; its setup
   page is unchanged. A remote with no list skips Wi-Fi entirely and behaves exactly as
   today.
2. **On wake with a command:** send the LoRa HELLO as now, and in the background pick and
   join a network:
   - Scan **only the channels** the stored networks were last seen on (saved per network
     after each successful join), so the scan takes ~100-300 ms instead of ~1.5 s for all
     13 channels. Networks never joined yet, or not found on their saved channel, fall
     back to a full scan.
   - Join the **strongest stored network** the scan found, using its BSSID and channel
     (fast connect). If the join fails, try the next strongest, within the overall
     Wi-Fi deadline.
   - After a successful join, save that network's BSSID and channel.
   One HELLO (same challenge, same bytes) goes out on each path: on LoRa at once, and on
   UDP as soon as the station has an IP.
3. **Path choice:** the first valid NONCE for this challenge, from either path, picks the
   path. The other path is dropped at once: Wi-Fi stopped if LoRa won, the SX1262 put to
   sleep if Wi-Fi won. CMD, its retries and the FINAL wait use only the chosen path.
   A later NONCE from the losing path is ignored.
4. **HELLO retries and deadline:** LoRa keeps its 3 tries of `NONCE_WAIT_MS`. UDP resends
   the same HELLO bytes every ~1 s while waiting. The NONCE phase ends when LoRa's tries are
   spent and either Wi-Fi has failed to join (give up after ~5 s) or UDP has had ~2 s with
   an IP and no answer.
5. **Waiting for FINAL over UDP:** every ~10 s resend the identical CMD bytes. The relay
   treats it as a duplicate and resends its latest reply for that nonce (see Relay 4),
   which both keeps any NAT mapping between the networks open and recovers a lost FINAL.
6. **A new press while the gate moves** (the existing STOP behaviour in `run()`): a fresh
   exchange, racing both paths again.
7. Results, LED colours, settings delivery (`settings_take`) and the battery reading stay
   as they are, whichever path is used.

### Relay

1. **UDP listener** on a fixed port (`LR_UDP_PORT`, a constant in `board.h`). A small task
   receives datagrams and posts `{bytes, sender address}` to a queue that the radio task
   drains, so `handle_packet` stays single-threaded. Datagrams longer than `LR_MAX_PKT`
   are dropped before decoding.
2. **Per-remote return path** (builder's call, after review): set **only by a fresh CMD**
   (`RL_FRESH`): LoRa, or UDP plus the sender's address and port. ACKs and FINALs go on
   that recorded path; FINALs to several remotes waiting on one gate each go on their
   own. A HELLO is answered on the path it came in on and never changes the record, so
   a late UDP HELLO (Wi-Fi lost the race) cannot pull the replies away from LoRa, and a
   HELLO or CMD replayed from another machine on the network cannot redirect a FINAL.
3. **Repeat HELLO, same challenge:** if a HELLO carries the same challenge as the one that
   issued the remote's live nonce, and that nonce is still unused, send the **same**
   nonce again (on the path this HELLO came from) instead of issuing a new one, and
   restart its lifetime, capped at 20 s from the first issue (builder's call: a Wi-Fi
   path that joins late, ~5-7 s in, still has time for its CMD retries; the cap bounds
   how long one nonce lives). If that nonce is already used, ignore the HELLO: the
   remote has moved on. A different challenge issues a fresh nonce as today. Covered by
   host tests in `test_relay_logic.c`.
4. **Duplicate CMD** (existing `RL_DUPLICATE`): resend the stored latest reply for that
   nonce (`s_ack_pkt`) **to where the duplicate came from** (it does not change the
   recorded path). A replayed duplicate only earns the replayer a copy of a signed
   reply; the remote's own keepalive duplicate keeps its route open and recovers a lost
   FINAL. After FINAL, the stored reply is the FINAL.
5. **Radio down:** `send_reply` currently returns before storing the reply when the LoRa
   radio failed to start. Store first, then send on the path: UDP replies must keep
   working without the radio.
6. **Network list on the relay page:** a card with up to 8 networks (SSID + password
   each: add, replace, remove). Passwords are never shown back; re-entering an SSID with
   an empty password keeps its stored one. Stored in the relay's NVS with a list version
   (u8, bumped on every change, never 0 once set). The relay's own IP address is part of
   the list: if it changes, the version is bumped too.
7. **Page:** the remote's card shows how its last press arrived ("LoRa -89 dBm / 7 dB SNR"
   or "Wi-Fi from 192.168.1.20"), since UDP has no RSSI; the sender's address shows
   which floor's network carried it. The page shows the relay's own IP address, for the
   remote's setup page.

### Network list sync (relay to remote)

Decided by the owner: the relay holds the list and syncs it over LoRa, the same way it
already delivers TX power and double-click time.

1. **Version check:** HELLO gains one byte, the remote's list version (HELLO is 25 B, so
   it becomes 26, the current maximum). REPLY gains one byte (24 to 25 B): the version
   the relay is about to send, or 0 for none. When the remote's version differs from the
   relay's, the relay sends the list after its REPLY.
2. **NETS packets:** a new type, relay to remote, longer than the 26-byte command
   packets (LoRa allows 255). Layout: `[type][rid][nonce8][ver][part][count]`
   `[ciphertext...][mac8]`. The nonce is the press's nonce, so a NETS packet is bound to
   one exchange and cannot be replayed into another. Typical names and passwords fit 8
   networks in one ~210-byte packet (~1.5 s at SF9); the worst case (8 maximum-length
   passwords) is about 4 packets (~6 s).
3. **Encrypted:** the command packets are signed but readable; passwords must not be.
   Payload encrypted with AES-128-CTR under a key derived from the remote's pairing key
   (`HMAC(key, "nets")`, so the signing key is not reused for encryption), counter block
   = nonce + part number, so no counter block repeats under one key. MAC over the whole
   packet as for the other types.
4. **When:** sent on the path the press used (LoRa, or UDP if Wi-Fi won), after the
   REPLY. The remote, seeing a REPLY version different from its own, stays awake to
   collect all parts (during the FINAL wait if the gate is moving, or up to ~8 s
   extra if the reply was final). It saves the list only once all parts have arrived
   and verified. Missing parts: nothing saved; the next press reports the old version and
   the relay sends again.
5. **Never delays opening:** the CMD and its ACK go first; the list follows.
6. **First sync:** a new remote has no list, so its first press after pairing gets the
   list over LoRa (the relay is in LoRa range during pairing).

### Network (owner's tasks, documented in `docs/LORA_REMOTE.md`)

- Reserve the relay's IP on the garage router (DHCP reservation), as the gates already
  have. The remotes store that address.
- **Every floor's network must route to the garage network.** The owner confirms the
  whole building is one network; measured so far only from the apartment network
  (192.168.1.x). For each floor, confirm once, after the relay is in
  the cellar, that a UDP datagram from that network reaches the relay and the answer
  comes back (a small PC or phone-runnable script in `lora/tools/`). A floor whose
  network cannot reach the relay is left off the remote's list.

## Security decisions

- **A stolen remote gives away the stored Wi-Fi passwords** (NVS is not encrypted).
  Owner's decision: accept it. If a remote is lost, disable it on the relay page and
  change the Wi-Fi passwords. No flash encryption, no separate SSID for remotes.
- Passwords travel over LoRa only encrypted (see Network list sync).

## Left to the builder

- The UDP port number, the exact retry intervals, and the Wi-Fi join timeout, within the
  numbers above.
- Whether the remote's Wi-Fi uses DHCP or a static IP. Start with DHCP plus fast connect;
  measure the join time.
- How to keep a simultaneous Wi-Fi and LoRa transmit from browning out the remote at low
  battery: measure first (press at ~3.5 V), then, only if needed, delay the UDP HELLO
  until the LoRa HELLO has left the radio.
- Code layout: a small transport layer on each side, so `exchange()` and `handle_packet`
  keep their current shape.

## Testing

- Host tests: repeat-HELLO nonce reuse (lifetime restart and 20 s cap, used nonce
  ignored), duplicate CMD resend, return path set only by a fresh CMD, path choice
  (first NONCE wins, a late one is ignored), NETS encode/decode round trip (encryption,
  MAC, parts out of order, a missing part saves nothing).
- On the bench: change the list on the relay page, press once, check the remote's log
  shows the new version saved and the relay card shows it applied.
- On the bench: relay and remotes on the apartment network. Press with LoRa working
  (expect LoRa to win, and Wi-Fi to stop), with the relay's LoRa antenna removed (expect
  Wi-Fi to win), and with the relay's Wi-Fi down (expect LoRa as today).
- In place: press from each floor with the relay in the cellar (check which network the
  remote joined, in its log or on the relay page); press from the cellar.
- Network choice: two stored networks in range, check the stronger one is joined.
- Battery: compare the voltage drop over a day of normal use with the readings already
  recorded for remote 3.
