# Diagnostic AP

Each node runs its own Wi-Fi access point **at all times**, alongside the normal
connection to the house Wi-Fi (`WIFI_MODE_APSTA`). It exists for exactly one
situation: a node is sealed inside the gate box, it has dropped off RainMaker,
and there is no serial port to plug into.

Implementation: [`../firmware/main/app_diag.c`](../firmware/main/app_diag.c).

The same page is served on the house network too — see
[On the house network](#on-the-house-network) — so you only need the AP when
the node cannot reach Wi-Fi at all.

---

## Getting in

| | |
|---|---|
| SSID | `Front-Gate` / `Back-Gate` |
| Password | per node — see below |
| URL | **http://192.168.4.1/** |

The AP password is **per node and stored on the device**, not in this repo.
A node that has never had one set falls back to the bootstrap password
`gate-setup` (`DIAG_AP_PASS_BOOTSTRAP` in
[`app_diag.h`](../firmware/main/app_diag.h)) and says so in a red banner at the
top of the page.

**Set a real one on each node the first time you connect** — bottom of the page,
8–63 characters. It takes effect immediately, which kicks you off the AP; rejoin
with the new password. **Write it inside the box lid.** If it is lost the only
way back in is a USB cable or a reflash.

Your phone will warn that the network has no internet. Stay connected anyway —
Android in particular likes to bounce back to mobile data, so if the page won't
load, turn mobile data off for a minute.

The AP is up within a few seconds of boot and stays up whether or not the node
ever reaches the house Wi-Fi. That is the point: **a node that cannot connect to
anything can still be reached here.**

---

## What the page shows

**Gate** — the buttons come first: **Open · Close · Stop · Partial open**. They
go through the same `gate_command()` path as the RainMaker app, cooldown and
safety watchdog included, so the gate stays fully usable with no internet at
all. Below them:

| Field | Read it as |
|---|---|
| Status | same string the app shows: `Opening`, `Closed`, `Obstructed`… |
| Position | what the limit switches say right now |
| Obstruction | the `INFR` line |
| Controller | state machine: idle, relay energised, cooldown, partial-wait |
| Movement | what the node is waiting for after a command |
| Contact sensor reports | what Alexa is being told |
| Open / Close limit (GPIO 14 / 13) | raw pin levels, for when the position field looks wrong |

**Gate timing** — pulse duration (how long the relay is held, i.e. how long the
button is "pressed") and partial delay (how far the gate travels before the
partial-open sequence sends STOP). Saved on the device, so a tweak survives the
next power cut. Ranges are 100–2000 ms and 500–30000 ms.

**Night auto-close** — closes a gate someone forgot. **Off** until you tick
*Enabled* (set it on each gate separately). Settings: window (*From* / *Until*,
default 22:00–06:00, may cross midnight; the same time in both means all day) and
*Close after minutes open* (default 5, 1–120). Saved on the device; if the
saved settings are ever out of range, the gate falls back to the defaults (off).

- The gate counts as open when it is fully or partly open and nothing is moving it.
  Any move this node makes (app, page, LoRa remote) restarts the count. A move by
  the original remote or hand switch is not seen while it runs; the gate's
  position updates when it reaches an end switch.
- The count runs outside the window too: a gate left open since the evening
  closes as soon as the window starts.
- The clock comes from the internet (RainMaker's time sync, India time). Until the
  node has synced once since boot, the page shows *Clock: not set yet* and
  nothing auto-closes.
- The close goes through the gate controller as normal, so its obstruction
  safeguard still applies. If a close fails 3 times (obstruction or timeout),
  the page shows *gave up* and the gate is left open until the next window or
  until someone closes it. With an all-day window (*From* = *Until*) there is
  no next window, so it stays open until someone closes it.
- Each auto-close is in the log (`Auto-close at 23:05: …`) and the page shows
  the last one.

**Connection**

| Field | Read it as |
|---|---|
| Wi-Fi | associated with the house AP? |
| Configured SSID | what the node is *trying* to join — check for a typo or a renamed network |
| RSSI | signal at the gate box. Below −75 dBm is the usual culprit |
| IP | `0.0.0.0` means associated but no DHCP lease |
| RainMaker MQTT | the actual "is it online in the app" answer |
| MQTT watchdog | shown while MQTT is down: how long, and how long until the node reboots itself |
| Watchdog reboots | how many times it has rebooted itself without MQTT coming back |
| Last disconnect | how long ago |
| **Why** | the disconnect reason in words — "WRONG PASSWORD", "NETWORK NOT FOUND", "beacon lost — signal dropped out" — with the raw code after it |
| Disconnect count | climbing steadily = flapping link, not a one-off |

**Node** — uptime, last reset reason, free heap.

- Uptime resetting to near-zero every few minutes → the node is crash-looping.
- `Last reset: BROWNOUT` → power problem, see [WIRING.md](WIRING.md#2-power).
- `Last reset: PANIC` or a watchdog → firmware crash; the log should show it.
- Free heap trending toward zero across visits → leak.

### The MQTT stall watchdog

The failure this whole page was built to catch: Wi-Fi connected, IP fine, but
RainMaker offline — the node holds its address and esp-mqtt never recovers, so
the gate is dead in the app until someone power-cycles it. A reboot fixes it
every time.

So the node now does that itself. If the Wi-Fi link is up but MQTT has been
down for **10 minutes**, it logs `!!! MQTT STALL WATCHDOG !!!` and reboots.

Three guards on it:

- It never reboots mid-command. A reset with a relay energised would leave the
  gate controller holding an input, so it waits for the gate to be idle.
- It only fires while the Wi-Fi link is actually up. If Wi-Fi is down, that is
  an ordinary outage and a reboot fixes nothing.
- It gives up after **3 consecutive reboots**, so an ISP outage does not become
  an all-night reboot loop that discards the log each time. The count survives
  the reboot in NVS, so the worst case is three reboots over roughly half an
  hour and then it leaves the node alone.
- The count is only forgiven once a session has held for **5 minutes**. Clearing
  it the instant MQTT connects would let a flapping session rearm the watchdog
  every time and loop forever without ever reaching the cap.

If you see **Watchdog reboots** climbing on the status page, the node is
reaching the Wi-Fi but not the cloud, and the reboot is papering over
something. The log from before the last reboot is gone — it lives in RAM — so
catch it live if it happens again.

**Auto-refresh 5s** reloads the page on a timer — useful while watching the gate
travel. It is off by default because it would wipe a half-typed password; hit
**Stop auto-refresh** before filling in a form.

---

## On the house network

One HTTP server, both interfaces. While the node is connected to Wi-Fi the same
page is on the LAN, no AP needed:

| Node | URL |
|---|---|
| Front Gate | **http://front-gate.local/** |
| Back Gate | **http://back-gate.local/** |

The hostname is derived from the node name, so a third gate follows the same
pattern. It is also the DHCP hostname, so the router's client list says
`front-gate` instead of `espressif`, and the page shows both its IP and its
`.local` name under **This page on your Wi-Fi**.

`.local` resolution needs mDNS: fine on iOS, macOS and modern Android and
Windows. If it does not resolve on your device, use the IP.

There is no password on the LAN side — anyone already on your Wi-Fi can open
the gate from a browser. That is the same trust boundary as the RainMaker app
on a phone that is signed in, but worth knowing before you hand out the guest
Wi-Fi password.

### One-tap links

The status page lists **One-tap links** (Open, Close) of the form
`http://<ip>/go?c=open&k=<key>`. Save them as phone home-screen shortcuts and one
tap works the gate, no page in between.

- `k` is a random 32-hex key made on first boot and kept in NVS (`diag/link_key`),
  so a web page or link preview that guesses `/go?c=open` gets a 403.
- Requests carrying `Sec-Purpose` / `Purpose` (browser prefetch / prerender) are
  refused, so the browser guessing ahead cannot move the gate.
- The reply is a 303 to `/`, so reloading or restoring the tab does not repeat it.
- Anyone holding a link can work that gate from your LAN. If a link leaks, press
  **New link key** on the status page (it asks first): the old key stops working at
  once, for `/go` and `/status`. Then re-save your shortcuts and enter the new key on
  the LoRa relay page (Gates → link key → Save → Test); until then remote presses for
  that gate show red ×4.

### Machine-readable status

`http://<ip>/status?k=<key>` (same key as `/go`, read-only) returns one plain-text
line, used by the LoRa relay to follow a move to its end:

```
pos=<open|closed|partial|unknown> move=<opening|closing|none> result=<none|reached|stopped|timeout|obstructed> busy=<0|1>
```

- After a partial open the gate reads `pos=partial` (status *Stopped*), so night
  auto-close also closes a partly open gate.
- `move` covers only moves this node started. A move by the original remote or
  the hand switch is not tracked; `pos` updates when the gate reaches an end
  switch. (Some gates press their end switch only for a moment, so leaving a
  switch cannot be read as a move.)
- `result` is how the last move ended; it stays until the next move starts, so a
  short obstruction is not missed. `none` while a move is in progress.
- `busy=1` while the relay state machine is pulsing, cooling down or running a
  partial open (including its close-first phase): wait for `busy=0 move=none`.
- A wrong or missing key gets a 403.

---

## Fixing the Wi-Fi

**Scan APs** does a live scan from inside the box and gives you a dropdown of
everything it can hear, strongest first, with signal levels. Pick the network, type the password,
**Connect**. That is the fix for the common case: router replaced, SSID renamed,
password changed, or the node latched onto credentials from an old provisioning.

A hidden network won't be in the list — type its SSID into the **Force Wi-Fi**
form on the status page instead.

Either way the credentials are persisted, so they survive a reboot. Wait ~15 s
and reload the status page. If Wi-Fi shows connected but MQTT does not, reboot
once — RainMaker's MQTT backoff can run to several minutes and a reboot
short-circuits it.

The scan briefly interrupts the station link, which is harmless here.

| Everything else | Effect |
|---|---|
| **AP password** form | Sets this node's AP password (stored on the device). |
| **Hide SSID** | Stops the AP broadcasting its name. Off by default; see below. |
| **Log** | The console output — see [Log](#log). |
| **Reboot** | Restarts the node. |

---

## Log

Everything the serial console would have shown, without opening the box. The
firmware tees `ESP_LOG` output into a 6 KB RAM ring buffer from the first line
of `app_main()`, so the whole boot sequence is there, oldest first. The page
jumps to the newest line on load, and **Live view 3s** keeps it reloading while
you watch something happen.

Two things are *not* in it, because they never pass through `ESP_LOG`:

- **Bootloader and ROM output** — everything printed before the app starts.
- **Panic backtraces.** The panic handler writes straight to the UART. So a
  crash shows up as `Last reset: PANIC` on the status page with no backtrace
  behind it. If you ever need the backtrace from a sealed node, the fix is a
  core-dump partition written to flash and read back later — there is about
  360 KB unused at the end of the flash map for it. Not built; say so if a
  crash ever needs chasing.

The buffer is `LOG_BUF_SIZE` in
[`app_diag.c`](../firmware/main/app_diag.c) — roughly 60–80 lines. Raising it
costs the same number of bytes twice in RAM (the ring plus the snapshot the
page renders from).

---

## Wi-Fi disconnect reason codes

The page already spells these out in words; this is the fuller table.

| Code | Meaning | Usual fix |
|---|---|---|
| 2 | AUTH_EXPIRE | weak signal, or AP dropped the session |
| 15 | 4WAY_HANDSHAKE_TIMEOUT | **wrong password** |
| 201 | NO_AP_FOUND | wrong SSID, AP off, or out of range — hit Scan |
| 202 | AUTH_FAIL | wrong password / auth mismatch |
| 203 | ASSOC_FAIL | AP refused, often a client limit or MAC filter |
| 205 | CONNECTION_FAIL | generic; usually marginal signal |

---

## Notes

- **The AP password is the only thing standing between a stranger and the gate
  button.** The page has no second login: joining the AP is what authorises you.
  So do not leave a node on the bootstrap password, and do not reuse the
  password across nodes or with anything else.
- Open, Close, Stop, Partial, Reboot, Force Wi-Fi and AP-password changes are
  POSTs carrying a token that is regenerated every boot. A web page you happen
  to be browsing while joined to the AP therefore cannot fire off a gate command
  behind your back. Stale browser tabs kept open across a node reboot will get
  `403 bad token` — reload the page.
- Nearby AP names and log lines are HTML-escaped before they reach the page;
  an SSID is whatever a neighbour decided to broadcast.
- **Hiding the SSID is not a security measure.** The name still goes over the
  air in the probe exchange every time someone connects, and any scanner picks
  it up in seconds. The WPA2 password is the thing that guards the gate. What
  hiding does cost you is real: a hidden network has to be added by hand on a
  phone — type the SSID exactly, pick WPA2 — while standing at the gate. It is
  a toggle rather than a build-time setting so you can switch it back from the
  page on the house network instead of needing an OTA.
- A SoftAP has to share the radio with the station link. Expect a little extra
  latency while someone is connected to the AP; it does not affect relay timing.
- The provisioning manager resets the Wi-Fi mode to station-only at several
  points in its lifecycle. A 30 s timer re-applies `APSTA` if that happens, so
  the AP can be missing for up to half a minute after provisioning. Wait it out.
- The AP's channel follows the station connection once the node associates.
  That is normal ESP32 behaviour, not a bug.

## If even the AP is not there

Then the node is not running: no power, or it is stuck before
`diag_start()`. In order:

1. Check the 5 V rail at the relay board's barrel jack.
2. Check 12 V at the BH900 `12V`/`COM` terminals — no mains, no node.
3. Open the box and put a USB cable on it. `idf.py -p PORT monitor`.
