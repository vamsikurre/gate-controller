"""Live feature test on one gate: /status, /go, move tracking, night auto-close.
Moves the gate. Always leaves it closed with auto-close off at defaults."""
import re, sys, time, urllib.request, urllib.error, urllib.parse, datetime

IP = sys.argv[1]
BASE = f"http://{IP}"


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


opener = urllib.request.build_opener(NoRedirect)


def req(path, data=None, headers=None):
    r = urllib.request.Request(BASE + path, data=data, headers=headers or {})
    try:
        with opener.open(r, timeout=10) as resp:
            return resp.status, resp.read().decode(errors="replace")
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode(errors="replace")


def page():
    return req("/")[1]


html = page()
KEY = re.search(r"/go\?c=open&amp;k=([0-9a-f]+)", html).group(1)
results = []


def check(name, ok, detail=""):
    results.append((name, ok))
    print(f"{'PASS' if ok else 'FAIL'}  {name}  {detail}", flush=True)


def status():
    code, body = req(f"/status?k={KEY}")
    return dict(kv.split("=") for kv in body.split()) if code == 200 else None


def wait_idle(timeout, want_pos=None):
    """Poll until busy=0 move=none (and pos==want_pos if given). Returns last status and seen moves."""
    t0, seen, st = time.time(), set(), None
    while time.time() - t0 < timeout:
        st = status()
        if st:
            seen.add(st["move"])
            if st["busy"] == "0" and st["move"] == "none" and (want_pos is None or st["pos"] == want_pos):
                if want_pos or time.time() - t0 > 3:
                    return st, seen, time.time() - t0
        time.sleep(1)
    return st, seen, time.time() - t0


def go(c):
    return req(f"/go?c={c}&k={KEY}")[0]


def autoclose(on, start, end, delay):
    tok = re.search(r"name=t value='([0-9a-f]+)'", page()).group(1)
    f = {"t": tok, "start": start, "end": end, "delay": str(delay)}
    if on:
        f["on"] = "1"
    code, body = req("/autoclose", urllib.parse.urlencode(f).encode(),
                     {"Content-Type": "application/x-www-form-urlencoded",
                      "Origin": BASE, "Referer": BASE + "/"})
    return code, re.sub(r"<[^>]+>", " ", body)


try:
    # --- /status and key checks (no movement) ---
    st = status()
    check("/status with key", st is not None, str(st))
    check("/status bad key -> 403", req("/status?k=00")[0] == 403)
    check("/go bad key -> 403", req("/go?c=open&k=00")[0] == 403)
    check("/go prefetch refused", req(f"/go?c=open&k={KEY}", headers={"Sec-Purpose": "prefetch"})[0] != 303)
    time.sleep(2)
    check("prefetch did not move gate", status()["move"] == "none")
    if st["pos"] != "closed":
        print("gate not closed at start; closing first")
        go("close"); wait_idle(120, "closed")

    # --- /go open, tracked to the end ---
    check("/go open -> 303", go("open") == 303)
    st, seen, dt = wait_idle(120, "open")
    check("open tracked to end", st and st["pos"] == "open" and st["result"] == "reached" and "opening" in seen,
          f"{st} moves={sorted(seen)} {dt:.0f}s")

    # --- /go close ---
    check("/go close -> 303", go("close") == 303)
    st, seen, dt = wait_idle(120, "closed")
    check("close tracked to end", st and st["pos"] == "closed" and st["result"] == "reached" and "closing" in seen,
          f"{st} moves={sorted(seen)} {dt:.0f}s")

    # --- night auto-close: window around now, 1 minute ---
    now = datetime.datetime.now()
    a = (now - datetime.timedelta(minutes=5)).strftime("%H:%M")
    b = (now + datetime.timedelta(minutes=30)).strftime("%H:%M")
    code, body = autoclose(True, a, b, 1)
    check("save auto-close on", code == 200 and "Saved" in body, body.strip()[:120])
    check("bad input rejected", "Rejected" in autoclose(True, "25:00", b, 1)[1])
    code, body = autoclose(True, a, b, 1)   # the rejected save did not change it; re-save to be sure
    check("page shows active", "<b>active</b>" in page())
    go("open")
    st, _, _ = wait_idle(120, "open")
    t_open = time.time()
    print(f"open at {time.strftime('%H:%M:%S')}, waiting for auto-close (1 min + up to 5 s tick)", flush=True)
    st, seen, dt = wait_idle(180, "closed")
    took = time.time() - t_open
    check("auto-closed after ~1 min", st and st["pos"] == "closed" and 55 <= took <= 120, f"{took:.0f}s after open, {st}")
    check("page shows last auto-close", "Last auto-close" in page())
finally:
    s = status()
    if s and s["pos"] != "closed":
        print("cleanup: closing gate")
        go("close"); wait_idle(120, "closed")
    code, body = autoclose(False, "22:00", "06:00", 5)
    print("cleanup: auto-close restored to off, 22:00-06:00, 5 min:", code, "Saved" in body)
    print("final status:", status())

print(f"\n{sum(ok for _, ok in results)}/{len(results)} passed")
