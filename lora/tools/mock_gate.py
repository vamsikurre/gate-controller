"""Stand-in for a gate controller, so the LoRa relay can be tested on the bench.

Serves the same two endpoints as the gate firmware:
  GET /go?c=open|close|stop|partial&k=KEY  -> 303, body "ok" or "rejected"
  GET /status?k=KEY                        -> "pos=.. move=.. result=.. busy=0|1"
A move takes --travel seconds; --fail-move makes moves end in "timeout".

  python mock_gate.py --port 8080 --key test [--start closed] [--fail-move]

Point the relay's GATE_IP at this PC ("192.168.x.y:8080") and GATE_KEY at the key.
"""
import argparse
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

PULSE_S = 0.5      # gate firmware's relay pulse + "busy"
PARTIAL_S = 4.0    # gate firmware's partial-open delay


class Gate:
    def __init__(self, start, travel, fail):
        self.pos, self.move, self.result = start, "none", "none"
        self.busy_until = 0.0
        self.travel, self.fail = travel, fail
        self.lock = threading.Lock()
        self.gen = 0          # bumps on every new move, so old timers do nothing

    def status(self):
        with self.lock:
            busy = 1 if time.monotonic() < self.busy_until else 0
            return f"pos={self.pos} move={self.move} result={self.result} busy={busy}\n"

    def _finish(self, gen, end_pos, result):
        with self.lock:
            if gen != self.gen:
                return
            self.move, self.result = "none", result
            self.pos = end_pos
            print(f"[mock] move ended: pos={self.pos} result={self.result}")

    def command(self, c):
        with self.lock:
            moving = self.move != "none" or time.monotonic() < self.busy_until
            if moving and c != "stop":
                return False
            self.gen += 1
            gen = self.gen
            self.busy_until = time.monotonic() + PULSE_S
            if c == "stop":
                self.move, self.result = "none", "stopped"
                return True
            self.result = "none"
            if c == "partial":
                self.busy_until = time.monotonic() + PARTIAL_S + PULSE_S
                self.move, self.pos = "opening", "partial"
                threading.Timer(PARTIAL_S, self._finish, (gen, "partial", "stopped")).start()
                return True
            self.move = "opening" if c == "open" else "closing"
            self.pos = "partial"
            if self.fail:
                threading.Timer(self.travel, self._finish, (gen, "partial", "timeout")).start()
            else:
                threading.Timer(self.travel, self._finish,
                                (gen, "open" if c == "open" else "closed", "reached")).start()
            return True


def make_handler(gate, key):
    class H(BaseHTTPRequestHandler):
        def do_GET(self):
            u = urlparse(self.path)
            q = {k: v[0] for k, v in parse_qs(u.query).items()}
            if q.get("k") != key:
                self.send_response(403)
                self.end_headers()
                self.wfile.write(b"bad key")
                return
            if u.path == "/status":
                body = gate.status().encode()
                self.send_response(200)
                self.send_header("Content-Type", "text/plain")
                self.end_headers()
                self.wfile.write(body)
            elif u.path == "/go" and q.get("c") in ("open", "close", "stop", "partial"):
                ok = gate.command(q["c"])
                print(f"[mock] /go c={q['c']} -> {'ok' if ok else 'rejected'}")
                self.send_response(303)
                self.send_header("Location", "/")
                self.end_headers()
                self.wfile.write(b"ok" if ok else b"rejected")
            else:
                self.send_response(404)
                self.end_headers()

        def log_message(self, *a):
            pass

    return H


def selftest():
    """python mock_gate.py --selftest : checks the mock's own state machine."""
    g = Gate("closed", 0.2, False)
    assert g.status().startswith("pos=closed move=none result=none")
    assert g.command("open")
    assert "move=opening" in g.status()
    assert not g.command("open")             # busy/moving -> rejected
    time.sleep(0.7)
    assert g.status().startswith("pos=open move=none result=reached busy=0"), g.status()
    assert g.command("close")
    time.sleep(0.6)
    assert g.command("stop")
    assert "result=stopped" in g.status()
    f = Gate("closed", 0.2, True)
    f.command("open")
    time.sleep(0.7)
    assert "result=timeout" in f.status(), f.status()
    print("mock_gate selftest OK")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--key", default="0123456789abcdef0123456789abcdef")
    ap.add_argument("--start", choices=("open", "closed", "partial"), default="closed")
    ap.add_argument("--travel", type=float, default=8.0)
    ap.add_argument("--fail-move", action="store_true")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        selftest()
    else:
        g = Gate(a.start, a.travel, a.fail_move)
        print(f"[mock] gate on :{a.port} key={a.key} start={a.start}")
        ThreadingHTTPServer(("0.0.0.0", a.port), make_handler(g, a.key)).serve_forever()
