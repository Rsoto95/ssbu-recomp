"""(2026-12-05) the servers' defences against the internet: size caps, slow or malformed clients, floods, amplification,
forged log lines. Runs a lobby and a nex server on this PC (127.0.0.1 only). py -3 tools/net/test_security.py"""
import json
import os
import socket
import struct
import subprocess
import sys
import time
import unittest
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ratelimit  # noqa: E402
import ssbu_lobby as L  # noqa: E402
from test_ssbu_lobby import free_port, free_tcp_port  # noqa: E402


class RateLimitTest(unittest.TestCase):
    def test_bucket(self):
        t = [0.0]
        b = ratelimit.Bucket(rate=1, burst=3, max_keys=2, now=lambda: t[0])
        self.assertEqual([b.allow("a") for _ in range(4)], [True, True, True, False])
        t[0] += 1.0
        self.assertTrue(b.allow("a"))
        self.assertFalse(b.allow("a"))
        b.allow("b"), b.allow("c")
        self.assertEqual(len(b.keys), 2)                 # (the least recently used went)
        self.assertFalse(b.allow("x", cost=4))           # (more than the burst: never)

    def test_in_use(self):
        u = ratelimit.InUse(per_key=2, total=3)
        self.assertEqual([u.take("a"), u.take("a"), u.take("a"), u.take("b"), u.take("c")], [True, True, False, True, False])
        u.give("a")
        self.assertTrue(u.take("c"))

    def test_names(self):
        self.assertEqual(L.text(b"Kaine\nMay 01 ssbu python3: x joined\0junk"), "KaineMay 01 ssbu python3: x joined")
        self.assertEqual(L.text("a‮b\x1b[31m".encode()), "ab[31m")
        s = set()
        self.assertTrue(ratelimit.capped_add(s, 1, 2))
        self.assertFalse(ratelimit.capped_add(s, 1, 2))
        ratelimit.capped_add(s, 2, 2), ratelimit.capped_add(s, 3, 2)
        self.assertLessEqual(len(s), 2)


class LobbyHttpTest(unittest.TestCase):
    def setUp(self):
        self.port, self.sport = free_port(), free_tcp_port()
        self.p = subprocess.Popen([sys.executable, "-u", os.path.join(HERE, "ssbu_lobby.py"), "--bind", "127.0.0.1", "--port", str(self.port),
                                   "--stats", "0", "--status-port", str(self.sport)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", self.sport), 0.2).close()
                break
            except OSError:
                time.sleep(0.05)

    def tearDown(self):
        self.p.kill()
        self.p.wait()
        self.p.stdout.close()

    def raw(self, data, wait=3.0):
        s = socket.create_connection(("127.0.0.1", self.sport), 5)
        s.settimeout(wait)
        s.sendall(data)
        out = b""
        try:
            while True:
                k = s.recv(4096)
                if not k:
                    break
                out += k
        except socket.timeout:
            out += b"<timeout>"
        s.close()
        return out

    def test_negative_length(self):
        t = time.monotonic()
        out = self.raw(b"POST /api/nonce HTTP/1.1\r\nHost: x\r\nContent-Length: -1\r\nConnection: close\r\n\r\n")
        self.assertIn(b"400", out.split(b"\r\n", 1)[0])
        self.assertLess(time.monotonic() - t, 2.5)

    def test_slow_client_dropped(self):
        t = time.monotonic()
        out = self.raw(b"GET /status HTTP/1.1\r\n", wait=15)      # (never ends its header)
        self.assertNotIn(b"<timeout>", out)
        self.assertLess(time.monotonic() - t, 13)

    def test_rate_limit_behind_proxy(self):
        """a proxy on this machine forwards the caller's address: past the burst it gets 429"""
        codes = []
        for _ in range(26):
            req = urllib.request.Request("http://127.0.0.1:%d/api/nonce" % self.sport, data=b"{}", method="POST",
                                         headers={"Content-Type": "application/json", "X-Forwarded-For": "203.0.113.9"})
            try:
                with urllib.request.urlopen(req, timeout=5) as r:
                    codes.append(r.status)
            except urllib.error.HTTPError as e:
                codes.append(e.code)
                e.close()
        self.assertNotIn(429, codes[:20])
        self.assertIn(429, codes[20:])
        try:                                           # (this machine itself: never limited)
            urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:%d/api/nonce" % self.sport, data=b"{}", method="POST"), timeout=5).close()
            code = 200
        except urllib.error.HTTPError as e:
            code = e.code
            e.close()
        self.assertNotEqual(code, 429)

    def test_stream_auth_not_through_proxy(self):
        req = urllib.request.Request("http://127.0.0.1:%d/api/stream_auth" % self.sport, data=json.dumps({"action": "publish"}).encode(),
                                     method="POST", headers={"X-Forwarded-For": "203.0.113.9"})
        try:
            urllib.request.urlopen(req, timeout=5).close()
            code = 200
        except urllib.error.HTTPError as e:
            code = e.code
            e.close()
        self.assertNotEqual(code, 200)


class NexServerTest(unittest.TestCase):
    def setUp(self):
        self.port = free_tcp_port()
        self.p = subprocess.Popen([sys.executable, "-u", os.path.join(HERE, "nex_server.py"), "--bind", "127.0.0.1", "--port", str(self.port),
                                   "--lobby-notify", ""], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", self.port), 0.2).close()
                break
            except OSError:
                time.sleep(0.05)
        time.sleep(0.3)

    def tearDown(self):
        self.p.kill()
        self.p.wait()
        self.p.stdout.close()

    def closed_soon(self, s, limit=5.0):
        s.settimeout(limit)
        try:
            while s.recv(4096):
                pass
            return True
        except (socket.timeout, ConnectionError, OSError) as e:
            return not isinstance(e, socket.timeout)

    def test_endless_header(self):
        s = socket.create_connection(("127.0.0.1", self.port), 5)
        try:
            for _ in range(10):
                s.sendall(b"X-Pad: " + b"a" * 4000 + b"\r\n")
        except OSError:
            pass
        self.assertTrue(self.closed_soon(s))
        s.close()

    def test_huge_frame(self):
        s = socket.create_connection(("127.0.0.1", self.port), 5)
        s.sendall(b"GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n")
        s.settimeout(5)
        self.assertIn(b"101", s.recv(4096))
        s.sendall(bytes((0x82, 0xff)) + (1 << 62).to_bytes(8, "big") + b"\0\0\0\0" + b"x" * 1000)
        self.assertTrue(self.closed_soon(s))
        s.close()

    def test_connections_per_address(self):
        held = [socket.create_connection(("127.0.0.1", self.port), 5) for _ in range(16)]
        extra = socket.create_connection(("127.0.0.1", self.port), 5)
        self.assertTrue(self.closed_soon(extra, 3))      # (the 17th from one address is closed at once)
        for s in held + [extra]:
            s.close()

    def test_no_amplification(self):
        """STATUS? replies to one address: at most about 12 KB at once, then 4 KB a second, whatever is asked"""
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        u.settimeout(0.3)
        sent = got = 0
        for _ in range(400):
            q = b"STATUS?" + bytes((2,)) + struct.pack("<Q", 1)
            u.sendto(q, ("127.0.0.1", 39599))
            sent += len(q)
        t = time.monotonic()
        while time.monotonic() - t < 1.5:
            try:
                got += len(u.recvfrom(4096)[0])
            except socket.timeout:
                break
        u.close()
        self.assertGreater(got, 0)
        self.assertLessEqual(got, 12000 + 4000 * 2)


class AccountTest(unittest.TestCase):
    """(phase 2) accounts: a forged source makes none; a PC id alone takes no account away from its home"""
    def setUp(self):
        import tempfile
        import ladder as LD
        self.dir = tempfile.mkdtemp()
        self.ld = LD.Ladder(os.path.join(self.dir, "l.db"), open_signup=True)

    def tearDown(self):
        self.ld.db.close()

    def test_far_from_home(self):
        import ladder as LD
        pid, key, machine = os.urandom(16), os.urandom(32), os.urandom(16)
        acc, name = self.ld.identify(pid, "Kaine", key=key, machine=machine, ip="198.51.100.20")
        self.assertEqual(acc, pid)
        n2 = os.urandom(8)
        got, why = self.ld.identify(pid, "Kaine", n2, LD.join_proof(key, n2), machine=machine, ip="198.51.100.20")
        self.assertEqual(got, pid)
        thief, tkey = os.urandom(16), os.urandom(32)
        got, why = self.ld.identify(thief, "x", key=tkey, machine=machine, ip="203.0.113.7")
        self.assertIsNone(got)
        self.assertEqual(why, "a new game far from home")
        again, akey = os.urandom(16), os.urandom(32)        # (a reinstall at home, another address of the same /24)
        got, why = self.ld.identify(again, "Kaine", key=akey, machine=machine, ip="198.51.100.77")
        self.assertEqual(got, pid)

    def test_no_account_from_a_forged_join(self):
        import hashlib
        import hmac as H
        port = free_port()
        sport = free_tcp_port()
        db = os.path.join(self.dir, "lobby.db")
        p = subprocess.Popen([sys.executable, "-u", os.path.join(HERE, "ssbu_lobby.py"), "--bind", "127.0.0.1", "--port", str(port), "--stats", "0",
                              "--status-port", str(sport), "--ladder-db", db, "--ladder-open"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        try:
            time.sleep(1.0)
            from test_ladder import RankedFake
            lob = ("127.0.0.1", port)
            f = RankedFake(lob, "Forged")
            blk = b"LD\1" + f.pid + H.new(f.key, f.nonce, hashlib.sha256).digest() + b"\1" + f.key + b"\0"
            f.tx(L.JOIN, f.nonce + f.code.ljust(32, b"\0") + b"Forged".ljust(32, b"\0") + f.build.ljust(40, b"\0")
                 + struct.pack(">IHB", 0x7F000001, f.s.getsockname()[1], 1) + b"MS" + f.mods + blk)
            b = f.rx(L.WELCOME)
            self.assertEqual(b[33:43], b"signing up")
            time.sleep(0.5)                                  # (no PING: a forged source never answers)
            import sqlite3
            c = sqlite3.connect(db)
            self.assertEqual(c.execute("SELECT COUNT(*) FROM players").fetchone()[0], 0)
            c.close()
            g = RankedFake(lob, "Real")                      # (a real game answers: its account is made)
            self.assertEqual(g.join_ld()[0], L.LD_RANKED)
        finally:
            p.kill()
            p.wait()
            p.stdout.close()


if __name__ == "__main__":
    unittest.main()
