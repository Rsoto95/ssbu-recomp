"""(2026-12-05) replays (replays.py and the lobby's /api/replay, /api/replays): a file is checked, kept once per match,
listed and served; uploads only from a game in the lobby. Runs a lobby on this PC (127.0.0.1 only).
py -3 tools/net/test_replays.py"""
import gzip
import json
import os
import shutil
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import replays as R  # noqa: E402
from test_ssbu_lobby import free_port, free_tcp_port  # noqa: E402

MATCH_SIZE = 706


def make(seed=0x1234567890abcdef, frames=600, names=(b"Ana", b"Beto"), kind=0, winner=1, nchecks=20, created=1796500000):
    mid = (seed ^ (seed >> 32)) & 0xffffffff | 1
    head = struct.pack(R.HEAD_FMT, b"SSBR", 1, 512, MATCH_SIZE, 16, seed, mid, created, kind, 0, 1, winner, 0, 2, 1, 3,
                       1234, 80, 0, 0, frames, nchecks, 0xc1 << 56 | (7 << 32) | 0x1, 0x2, 1, 2, b"\0" * 6, 0x69 << 56,
                       names[0], names[1], b"abcdef12")
    head += b"\0" * (512 - len(head))
    pads = b"".join(struct.pack("<Qhhhh", (f // 7) & 0xffff, f % 50, 0, 0, 0) + struct.pack("<Qhhhh", 0, -f % 30, 0, 0, 0) for f in range(1, frames + 1))
    checks = b"".join(struct.pack("<II", 30 * (i + 1), i * 7919) for i in range(nchecks))
    return head + bytes(MATCH_SIZE) + pads + checks


class StoreTest(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def test_parse(self):
        h = R.parse(make())
        self.assertEqual((h["names"], h["frames"], h["winner"], h["stocks"]), (("Ana", "Beto"), 600, 1, (0, 2)))
        for bad in (make()[:-1], b"XXXX" + make()[4:], make(frames=10)):
            with self.assertRaises(R.ReplayError):
                R.parse(bad)
        raw = bytearray(make())
        raw[24] ^= 1                                     # (the match id no longer the seed's)
        with self.assertRaises(R.ReplayError):
            R.parse(bytes(raw))

    def test_filters(self):
        """(2026-12-07) the Replays screen's filters: rival, either side's fighter, stage, days, result"""
        s = R.ReplayStore(self.d)
        ids = []
        for i, (nm, ch, st, won, age) in enumerate([((b"Ana", b"Beto"), ("mario", "fox"), "battle_field", 0, 0),
                                                    ((b"Beto", b"Ana"), ("fox", "mario"), "end", 0, 3),
                                                    ((b"Ana", b"Carla"), ("pzenigame", "fox"), "battle_field", 1, 40)]):
            rid, _ = s.add(gzip.compress(make(seed=0x1000 + i * 77, names=nm)), "x")
            with sqlite3.connect(os.path.join(self.d, "replays.db")) as db:
                db.execute("UPDATE replays SET chara1 = ?, chara2 = ?, stage = ?, winner = ?, created = ? WHERE id = ?",
                           (R._signed(0xc1 << 56 | R._hash40("ui_chara_" + ch[0])), R._signed(0xc1 << 56 | R._hash40("ui_chara_" + ch[1])),
                            R._signed(R._hash40("ui_stage_" + st)), won, time.time() - age * 86400, rid))
            ids.append(rid)
        a, b, c = ids
        L = lambda **k: [r["id"] for r in s.list(**k)]
        self.assertEqual(L(q="ana", fighter="mario"), [b, a])                 # Ana as Mario, on either side
        self.assertEqual(L(q="ana", ofighter="fox"), [c, b, a])               # Ana against a Fox (Beto's Fox in b)
        self.assertEqual(L(q="beto", ofighter="fox"), [])
        self.assertEqual(L(fighter="ptrainer"), [c])                          # the trainer panel = Squirtle's trainer
        self.assertEqual(L(stage="battle_field"), [c, a])
        self.assertEqual(L(days=7), [b, a])
        self.assertEqual(L(q="ana", result="won"), [a])                       # Ana won only the first
        self.assertEqual(L(q="ana", result="lost"), [c, b])
        self.assertEqual(L(q="ana", vs="beto"), [b, a])
        self.assertEqual(L(q="beto", vs="carla"), [])
        self.assertEqual(L(q="ana", fighter="mario", result="won", stage="battle_field", days=1), [a])

    def test_add_once_list_serve(self):
        s = R.ReplayStore(self.d)
        a, new = s.add(gzip.compress(make()), "1.2.3.4")
        self.assertTrue(new)
        self.assertEqual(s.add(gzip.compress(make()), "5.6.7.8"), (a, False))       # (the other fighter's file: the same match)
        b, _ = s.add(gzip.compress(make(seed=0xfedcba0987654321, names=(b"Carla", b"Dani"))), "1.2.3.4")
        self.assertEqual([r["id"] for r in s.list()], [b, a])
        self.assertEqual([r["id"] for r in s.list(q="carla")], [b])
        self.assertEqual([r["id"] for r in s.list(before=b)], [a])
        self.assertEqual(gzip.decompress(open(s.path(a), "rb").read()), make())
        line = s.tsv(s.list(q="ana")).split("\t")
        self.assertEqual(line[:8], [str(a), "1796500000", "600", "1", "0", "2", "Ana", "Beto"])
        with self.assertRaises(R.ReplayError):
            s.add(gzip.compress(make(seed=5, kind=1)), "x")                        # (a room's match: not kept)
        with self.assertRaises(R.ReplayError):
            s.add(b"not gzip", "x")

    def test_ladder_names(self):
        lp = os.path.join(self.d, "ladder.db")
        db = sqlite3.connect(lp)
        db.executescript("CREATE TABLE players (id BLOB, name TEXT); CREATE TABLE games (id INTEGER PRIMARY KEY, seed INTEGER, p1 BLOB, p2 BLOB);")
        seed = 0xf234567890abcdef
        db.execute("INSERT INTO players VALUES (?, ?), (?, ?)", (b"a", "AnaReal", b"b", "BetoReal"))
        db.execute("INSERT INTO games (seed, p1, p2) VALUES (?, ?, ?)", (seed - (1 << 64), b"a", b"b"))
        db.commit(), db.close()
        s = R.ReplayStore(os.path.join(self.d, "r"), ladder_db=lp)
        s.add(gzip.compress(make(seed=seed)), "x")
        self.assertEqual((s.list()[0]["name1"], s.list()[0]["name2"]), ("AnaReal", "BetoReal"))


class LobbyTest(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.port, self.sport = free_port(), free_tcp_port()
        self.p = subprocess.Popen([sys.executable, "-u", os.path.join(HERE, "ssbu_lobby.py"), "--bind", "127.0.0.1", "--port", str(self.port),
                                   "--stats", "0", "--status-port", str(self.sport), "--replays-dir", self.d],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", self.sport), 0.2).close()
                break
            except OSError:
                time.sleep(0.05)

    def tearDown(self):
        self.p.kill()
        self.p.communicate()
        shutil.rmtree(self.d, ignore_errors=True)

    def req(self, path, body=None, hdr=None):
        r = urllib.request.Request("http://127.0.0.1:%d%s" % (self.sport, path), data=body, method="POST" if body is not None else "GET", headers=hdr or {})
        try:
            with urllib.request.urlopen(r, timeout=5) as f:
                return f.status, f.read()
        except urllib.error.HTTPError as e:
            return e.code, e.read()

    def test_upload_list_get(self):
        code, out = self.req("/api/replay", gzip.compress(make()))
        self.assertEqual(code, 200, out)
        rid = json.loads(out)["id"]
        self.assertFalse(json.loads(self.req("/api/replay", gzip.compress(make()))[1])["new"])
        code, out = self.req("/api/replays?n=10")
        self.assertEqual((code, out.decode().split("\t")[0]), (200, str(rid)))
        code, out = self.req("/api/replay/%d.ssbr" % rid)
        self.assertEqual((code, gzip.decompress(out)), (200, make()))
        self.assertEqual(self.req("/api/replay/999.ssbr")[0], 404)
        self.assertEqual(self.req("/api/replay", b"junk")[0], 400)
        # through the proxy from an address with no game in the lobby: refused
        code, out = self.req("/api/replay", gzip.compress(make(seed=77)), {"X-Forwarded-For": "198.51.100.7"})
        self.assertEqual(code, 403, out)

    def test_suspect(self):
        """(2026-12-06) a replay that did not play as the fight did: marked, column 16 of the list"""
        rid = json.loads(self.req("/api/replay", gzip.compress(make()))[1])["id"]
        self.assertEqual(self.req("/api/replays?n=10")[1].decode().rstrip("\n").split("\t")[15], "0")
        self.assertEqual(self.req("/api/replay/%d/suspect" % rid, b"")[0], 200)
        self.assertEqual(self.req("/api/replays?n=10")[1].decode().rstrip("\n").split("\t")[15], "1")
        self.assertEqual(self.req("/api/replay/999/suspect", b"")[0], 404)
        self.assertEqual(self.req("/api/replay/%d/suspect" % rid, b"", {"X-Forwarded-For": "198.51.100.7"})[0], 403)


if __name__ == "__main__":
    unittest.main()
