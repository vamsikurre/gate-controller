"""Ask the relay for a NONCE over UDP, as a remote on Wi-Fi would. Never sends a CMD, so no gate moves.

usage: python -I udp_check.py <relay-ip> <rid>-<32 hex pairing code>
       python -I udp_check.py --selftest
"""
import hashlib, hmac, os, socket, sys, time

PORT = 47100   # LR_UDP_PORT in board.h


def mac(key, data):
    return hmac.new(key, data, hashlib.sha256).digest()[:8]


def hello(rid, key, chal):
    # [type=1][rid][chal8][batt_mv u16][sver][fw4][nver=0][mac8]
    body = bytes([1, rid]) + chal + (3700).to_bytes(2, "little") + bytes([0]) + bytes(4) + bytes([0])
    return body + mac(key, body)


def nonce_ok(pkt, rid, key, chal):
    return (len(pkt) == 26 and pkt[0] == 2 and pkt[1] == rid and pkt[2:10] == chal
            and hmac.compare_digest(pkt[18:], mac(key, pkt[:18])))


def selftest():
    key, chal = bytes(range(16)), bytes(range(8, 16))
    h = hello(3, key, chal)
    assert len(h) == 26 and h[0] == 1 and h[1] == 3 and h[17] == 0
    body = bytes([2, 3]) + chal + bytes(range(100, 108))
    n = body + mac(key, body)
    assert nonce_ok(n, 3, key, chal)
    bad = bytearray(n); bad[12] ^= 1
    assert not nonce_ok(bytes(bad), 3, key, chal)
    assert not nonce_ok(n, 3, key, bytes(8))
    print("selftest OK")


def main():
    if sys.argv[1:] == ["--selftest"]:
        return selftest()
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    rid_s, _, hexkey = sys.argv[2].partition("-")
    try:
        rid, key = int(rid_s), bytes.fromhex(hexkey)
    except ValueError:
        key = b""
    if len(key) != 16:
        print("bad pairing code: want <rid>-<32 hex chars>")
        sys.exit(2)
    chal = os.urandom(8)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(2)
    t0 = time.time()
    s.sendto(hello(rid, key, chal), (sys.argv[1], PORT))
    try:
        pkt, addr = s.recvfrom(64)
    except socket.timeout:
        pkt, addr = b"", None
    if addr and nonce_ok(pkt, rid, key, chal):
        print("OK: NONCE in %d ms from %s" % ((time.time() - t0) * 1000, addr[0]))
    else:
        print("NO ANSWER")
        sys.exit(1)


if __name__ == "__main__":
    main()
