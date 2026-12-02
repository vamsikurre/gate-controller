"""Drive one gate through open/close/partial and record status, raw limits and camera frames.
Usage: gate_trace.py <gate_ip> <cam_ip> <cam_user> <cam_pw> <out_dir>"""
import os, re, sys, threading, time, urllib.request, urllib.error

IP, CAM, CU, CP, OUT = sys.argv[1:6]
BASE = f"http://{IP}"
os.makedirs(OUT, exist_ok=True)


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


op = urllib.request.build_opener(NoRedirect)


def get(path):
    try:
        with op.open(BASE + path, timeout=5) as r:
            return r.status, r.read().decode(errors="replace")
    except urllib.error.HTTPError as e:
        return e.code, ""
    except Exception as e:
        return -1, str(e)


KEY = re.search(r"/go\?c=open&amp;k=([0-9a-f]+)", get("/")[1]).group(1)
T0 = time.time()
stop = False
log = open(os.path.join(OUT, "trace.txt"), "w")


def out(s):
    line = f"{time.time() - T0:6.1f}s {time.strftime('%H:%M:%S')} {s}"
    print(line, flush=True)
    log.write(line + "\n")


def sample():
    _, html = get("/")
    cells = dict(re.findall(r"<tr><td>([^<]+)</td><td>(.*?)</td></tr>", html))
    strip = lambda s: re.sub(r"<[^>]+>", "", s or "").strip()
    st = strip(cells.get("Status"))
    o = "L" if "LOW" in strip(cells.get("Open limit (GPIO 14)")) else "H"
    c = "L" if "LOW" in strip(cells.get("Close limit (GPIO 13)")) else "H"
    _, s2 = get(f"/status?k={KEY}")
    return f"status='{st}' openSW={o} closeSW={c} | {s2.strip()}"


def sampler():
    last = None
    while not stop:
        s = sample()
        if s != last:
            out(s)
            last = s
        time.sleep(0.4)


cam_pw = urllib.request.HTTPPasswordMgrWithDefaultRealm()
cam_pw.add_password(None, f"http://{CAM}/", CU, CP)
cam = urllib.request.build_opener(urllib.request.HTTPDigestAuthHandler(cam_pw))


def snap(tag):
    try:
        data = cam.open(f"http://{CAM}/onvifsnapshot/media_service/snapshot?channel=1&subtype=1", timeout=8).read()
        fn = f"{time.time() - T0:05.1f}_{tag}.jpg"
        open(os.path.join(OUT, fn), "wb").write(data)
        out(f"[camera] {fn}")
    except Exception as e:
        out(f"[camera] failed {e}")


def step(cmd, seconds):
    out(f">>> /go c={cmd}")
    code, _ = get(f"/go?c={cmd}&k={KEY}")
    out(f"    -> HTTP {code}")
    t = time.time()
    snap(f"{cmd}_start")
    while time.time() - t < seconds:
        time.sleep(4)
        snap(cmd)


th = threading.Thread(target=sampler, daemon=True)
th.start()
time.sleep(2)
snap("before")
try:
    step("open", 32)
    step("close", 32)
    step("partial", 40)
    step("close", 32)
finally:
    s = sample()
    if "pos=closed" not in s and "closeSW=L" not in s:
        out("final: not confirmed closed by switch (see camera)")
    stop = True
    time.sleep(1)
    snap("after")
    log.close()
