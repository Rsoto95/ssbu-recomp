#!/usr/bin/env python3
"""Tournaments through ssbu_lobby.py over UDP (lobby 1.7): four games with accounts make a tournament, sign up, the
organizer moves a seed and starts it, and the whole double elimination is played through the protocol: stage strikes,
bans and picks by whoever's turn it is, ready at the set-up (the loser of a game confirms after the winner's fighter),
the rollback search pairs each set's two players only (the side-0 player hosts), both games' RESULTs count a game; a
disputed game is played again. Also: the bracket text in chunks (TOURNEY_DOC), only the organizer may start, a game
without an account is refused, /tournaments.json and /tournament/<id>.json (names only).
    python -m unittest tools/net/test_tournament_lobby.py        (standard library only)"""
import hashlib
import hmac
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ssbu_lobby as L  # noqa: E402
from test_ladder import RankedFake  # noqa: E402
from test_ssbu_lobby import Fake, free_port, free_tcp_port  # noqa: E402


class TFake(RankedFake):
    seq = 0

    def __init__(self, lobby, name):
        super().__init__(lobby, name)
        self.s.settimeout(0.02)                                     # (many short looks: do not wait 0.2 s on each empty read)

    def t(self, op, tid=0, args=b"", have=0):
        """a TOURNEY op (a new seq for anything but a look)"""
        if op != L.T_LOOK:
            self.seq += 1
        self.tx(L.TOURNEY, struct.pack(">QHBII", self.cookie, self.seq, op, tid, have) + args)

    def view(self, tid=0, op=L.T_LOOK, args=b"", wait=0.25):
        """send op, then the newest TOURNEY_STATE: (acknowledged seq, {key: [rest of the line]} with 't' a list of lines)"""
        self.t(op, tid, args)
        last, end = None, time.time() + wait
        while time.time() < end or last is None:
            try:
                last = self.rx(L.TOURNEY_STATE, max(0.05, end - time.time()) if last is None else 0.05)
            except AssertionError:
                if last is None and time.time() > end + 2:
                    raise
        ack = struct.unpack_from(">H", last)[0]
        out = {"t": []}
        for line in last[2:].decode().split("\n"):
            k, _, rest = line.partition(" ")
            if k == "t":
                out["t"].append(rest.split(" ", 5))
            elif k == "an":                                          # (2026-12-08) the banners: [id, tid, when, style, signed, art, [texts]]
                w = rest.split(" ", 6)
                out.setdefault("an", []).append(w[:6] + [w[6].split("\x1f")])
            elif k:
                out[k] = rest.split(" ") if k not in ("err", "opp") else [rest]
        return ack, out

    def doc(self, tid, secs=1.0):
        """the newest bracket text, from its TOURNEY_DOC chunks (older versions may still be queued: the newest complete one wins)"""
        self.t(L.T_LOOK, tid)
        vers, end = {}, time.time() + secs
        while time.time() < end:
            try:
                b = self.rx(L.TOURNEY_DOC, 0.1)
            except AssertionError:
                continue
            t, ver, i, cnt = struct.unpack_from(">IIBB", b)
            if t == tid:
                vers.setdefault(ver, [cnt, {}])[1][i] = b[10:]
        done = [v for v, (cnt, parts) in vers.items() if len(parts) == cnt]
        assert done, "no complete bracket"
        cnt, parts = vers[max(done)]
        return b"".join(parts[i] for i in range(cnt)).decode()


class TournamentLobbyTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.db = os.path.join(self.dir.name, "ladder.db")
        self.port, self.sport = free_port(), free_tcp_port()
        self.proc = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "ssbu_lobby.py"), "--ladder-db", self.db, "--ladder-open",
                                      "--bind", "127.0.0.1", "--port", str(self.port), "--stats", "0", "--status-port", str(self.sport)],
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.lines = []
        self.reader = threading.Thread(target=lambda: self.lines.extend(iter(self.proc.stdout.readline, "")), daemon=True)
        self.reader.start()
        deadline = time.time() + 10
        while time.time() < deadline and not any("status endpoint" in l for l in self.lines):
            time.sleep(0.05)
        self.lob = ("127.0.0.1", self.port)

    def tearDown(self):
        self.proc.terminate()
        self.proc.wait(5)
        self.reader.join(2)
        self.proc.stdout.close()
        if os.environ.get("LOBBY_LOG"):
            print("".join(self.lines))
        self.dir.cleanup()

    def fake(self, name):
        f = TFake(self.lob, name)
        self.addCleanup(f.s.close)
        st = f.join_ld()
        self.assertEqual((st[0], st[-1]), (L.LD_RANKED, name))
        return f

    def get(self, path):
        with urllib.request.urlopen("http://127.0.0.1:%d%s" % (self.sport, path), timeout=3) as r:
            return r.read()

    def test_a_whole_tournament(self):
        names = ["Rober", "napky", "Fredy", "Luis"]
        fs = [self.fake(n) for n in names]
        org = fs[0]
        create = b"Viernes".ljust(32, b"\0") + bytes((3, 3, 3, 2, 3))
        ack, v = org.view(0, L.T_CREATE, create)
        self.assertEqual(ack, org.seq)
        self.assertNotIn("err", v)
        tid = int(v["t"][0][0])
        self.assertEqual(v["t"][0][5], "Viernes")
        for f in fs:
            _, v = f.view(tid, L.T_SIGNUP)
            self.assertNotIn("err", v, f.name)
        _, v = fs[1].view(tid, L.T_START)
        self.assertIn("only the organizer", v["err"][0])
        doc = org.doc(tid)                                      # (no ratings yet: a random order)
        luis = next(int(l.split(" ")[1]) for l in doc.split("\n") if l.startswith("E ") and l.endswith(" Luis"))
        _, v = org.view(tid, L.T_MOVE, bytes((luis, 0)))        # (Luis to seed 1)
        doc = org.doc(tid)
        self.assertIn("E 0 0 - Luis", doc)
        _, v = org.view(tid, L.T_START)
        self.assertNotIn("err", v)
        self.assertEqual(v["t"][0][1], "running")
        doc = org.doc(tid)
        self.assertEqual(sum(1 for l in doc.split("\n") if l.startswith("S ")), 3 + 2 + 2)   # (4 players: W 2+1, L 1+1, G 2)
        played, disputed, guard, searches = 0, False, 0, 100
        while guard < 400:
            guard += 1
            vs = [f.view(tid, wait=0.05)[1] for f in fs]
            if all(v["t"][0][1] == "done" for v in vs if v["t"]):
                break
            acted = False
            for f, v in zip(fs, vs):
                me = v.get("me")
                if not me or me[1] == "-1":
                    continue
                phase, turn = v["phase"][0], v["phase"][1]
                if phase in ("strike", "ban", "pick") and turn == "1":
                    free = [s for s in v["pool"] if s not in v.get("struck", [])]
                    sid = int(me[1])
                    f.view(tid, L.T_STAGE, struct.pack(">HB", sid, len(free[0])) + free[0].encode())
                    acted = True
                elif phase == "chars" and v["ready"][0] == "0":
                    first = v["first"][0]
                    if first == "2" and v["ready"][1] == "0":
                        continue                                    # (the winner of the last game picks first)
                    f.view(tid, L.T_READY, struct.pack(">QB", 0xc100000000000001, 1 if first == "2" else 0))
                    acted = True
            if acted:
                continue
            ready = [(f, v) for f, v in zip(fs, vs) if v.get("go") == ["1"]]
            if len(ready) >= 2:
                f0, v0 = ready[0]
                sid = v0["me"][1]
                pair = [(f, v) for f, v in ready if v["me"][1] == sid]
                self.assertEqual(len(pair), 2)
                (h, hv), (g, gv) = sorted(pair, key=lambda x: x[1]["me"][4] != "1")      # (the host first: "me <entrant> <set> set <side> <host>")
                searches += 1                                       # (a new id for every search, as the game does)
                h.match(L.KIND_ROLLBACK, searches)
                g.match(L.KIND_ROLLBACK, searches)
                st_h, st_g = h.until(L.MS_MATCHED), g.until(L.MS_MATCHED)
                self.assertEqual((st_h[2], st_h[4], st_g[2], st_g[4]), (L.ROLE_HOST, g.ip, L.ROLE_JOIN, h.ip))
                h.tx(L.RB, struct.pack(">QI", h.cookie, g.ip) + b"x")         # (the two games start the match: the lobby relays it)
                g.tx(L.RB, struct.pack(">QI", g.cookie, h.ip) + b"x")
                time.sleep(0.1)
                _, v = h.view(tid)
                self.assertEqual((v["phase"][0], v["go"]), ("playing", ["0"]))   # (a game pressing start again is not paired now)
                seed = 0x5000 + searches                            # (every match has its own seed)
                win = played % 2                                    # (alternate winners: sets go to game 3)
                stocks = (2, 0) if win == 0 else (0, 1)
                if not disputed:                                    # one game whose two reports disagree: not counted
                    disputed = True
                    h.result(seed, g.ip, 0, stocks)
                    g.result(seed, h.ip, 1, (stocks[1], stocks[0]))
                    time.sleep(0.2)
                    _, v = h.view(tid)
                    self.assertIn("the game was cut (the two games disagree)", v["err"][0])      # (2.9: the players choose, or the staff decides)
                    self.assertEqual(v["phase"][0], "cut")
                    self.assertEqual(v["cut"][1:6], ["0", "-1", "-1", "0", "0"])
                    self.assertEqual(v["score"][:2], ["0", "0"])
                    _, ov = org.view(tid)
                    self.assertTrue(any(x[1] == sid for x in ov.get("rv_all", [])) or "rv" in ov, ov)
                    org.view(tid, L.T_DECIDE, struct.pack(">Hb", int(sid), -1))   # (played again)
                    _, v = h.view(tid)
                    self.assertEqual(v["phase"][0], "chars")
                    for x in (h, g):
                        x.match(0, 0)
                    continue
                h.result(seed, g.ip, 0, stocks)
                g.result(seed, h.ip, 1, stocks)
                played += 1
                for x in (h, g):
                    x.match(0, 0)                                   # (the search is over)
                time.sleep(0.1)
        _, v = org.view(tid)
        self.assertEqual(v["t"][0][1], "done", "".join(self.lines[-30:]))
        self.assertTrue(disputed)
        self.assertGreaterEqual(played, 2 * 6)                      # (6 sets at least, each 2 or 3 games)
        places = {}
        for f in fs:
            _, v = f.view(tid)
            self.assertEqual(v["me"][2], "done")
            places[f.name] = int(v["me"][3])
        self.assertEqual(sorted(places.values()), [1, 2, 3, 4])
        lst = json.loads(self.get("/tournaments.json"))
        self.assertEqual([(t["id"], t["state"]) for t in lst], [(tid, "done")])
        t = json.loads(self.get("/tournament/%d.json" % tid))
        self.assertEqual(sorted(s["name"] for s in t["standings"]), sorted(names))
        self.assertEqual(t["entrants"][0]["name"], "Luis")
        body = self.get("/tournament/%d.json" % tid).decode()
        for f in fs:
            self.assertNotIn(f.pid.hex(), body)
        self.assertIn(b"<title>SSBU torneos</title>", self.get("/tournament/%d" % tid))

    def to_playing(self, a, b, tid, sid_seed):
        """both players of a 2-player tournament through the stage strikes and the fighters, paired, the game on"""
        for _ in range(60):
            acted = False
            for f in (a, b):
                _, v = f.view(tid)
                if "phase" not in v:
                    continue
                phase, turn = v["phase"][0], v["phase"][1]
                if phase in ("strike", "ban", "pick") and turn == "1":
                    free = [s for s in v["pool"] if s not in v.get("struck", [])]
                    f.view(tid, L.T_STAGE, struct.pack(">HB", int(v["me"][1]), len(free[0])) + free[0].encode())
                    acted = True
                elif phase == "chars" and v["ready"][0] == "0":
                    f.view(tid, L.T_READY, struct.pack(">QB", 0xc100000000000001, 1))
                    acted = True
            if not acted:
                break
        _, va = a.view(tid)
        _, vb = b.view(tid)
        self.assertEqual((va["go"], vb["go"]), (["1"], ["1"]))
        h, g = (a, b) if va["me"][4] == "1" else (b, a)
        h.match(L.KIND_ROLLBACK, sid_seed)
        g.match(L.KIND_ROLLBACK, sid_seed)
        h.until(L.MS_MATCHED), g.until(L.MS_MATCHED)
        h.tx(L.RB, struct.pack(">QI", h.cookie, g.ip) + b"x")
        g.tx(L.RB, struct.pack(">QI", g.cookie, h.ip) + b"x")
        time.sleep(0.2)
        _, v = h.view(tid)
        self.assertEqual(v["phase"][0], "playing")
        return h, g

    def test_disconnect_clock(self):
        """(2.6) a game cut by a disconnection: the player whose game went silent too gets a clock; back, the game is played again"""
        a, b = self.fake("Rober"), self.fake("napky")
        _, v = a.view(0, L.T_CREATE, b"DC".ljust(32, b"\0") + bytes((3, 3, 3, 2, 3)))
        tid = int(v["t"][0][0])
        a.view(tid, L.T_SIGNUP)
        b.view(tid, L.T_SIGNUP)
        a.view(tid, L.T_START)
        h, g = self.to_playing(a, b, tid, 41)
        time.sleep(L.LADDER_DC_SILENT + 1.0)                         # (b's game says nothing: its link is gone)
        a.ping()
        side_a = 0 if h is a else 1
        a.tx(L.RESULT, struct.pack(">QQIBBBBI", a.cookie, 0x7777, b.ip, side_a, 1, 3, 2, 7)
             + struct.pack(">QQBBHHII", 0x11, 0x22, 2, 1, 50, 120, 3000, 0))     # (flags 2: a disconnection)
        time.sleep(2.5)
        _, v = a.view(tid)
        self.assertIn("the game was cut", v["err"][0])               # (2.9: a cut game, caused by b)
        self.assertEqual(v.get("dcw", [None])[0], "1", (v, "".join(self.lines[-12:])))               # (the other one's clock)
        self.assertEqual(v["phase"][0], "cut")
        self.assertEqual(v["cut"][1:4], ["2"] + (["2", "1"] if side_a == 0 else ["1", "2"]))     # (caused by the other one; a's report: slot 1 has 2, slot 2 has 1)
        self.assertEqual(v["score"][:2], ["0", "0"])
        b.ping()                                                     # (b is back)
        time.sleep(1.5)
        _, v = a.view(tid)
        self.assertNotIn("dcw", v)
        a.view(tid, L.T_CUT, bytes((1,)))                            # (both: Play again)
        _, v = b.view(tid, L.T_CUT, bytes((1,)))
        self.assertEqual(v["phase"][0], "chars", "".join(self.lines[-8:]))

    def test_game_closed_mid_fight(self):
        """(2.6) a player's game closes mid-fight and sends nothing more (no result from anyone): the other one gets
        the clock without waiting for a result"""
        a, b = self.fake("Rober"), self.fake("napky")
        _, v = a.view(0, L.T_CREATE, b"GONE".ljust(32, b"\0") + bytes((3, 3, 3, 2, 3)))
        tid = int(v["t"][0][0])
        a.view(tid, L.T_SIGNUP)
        b.view(tid, L.T_SIGNUP)
        a.view(tid, L.T_START)
        self.to_playing(a, b, tid, 41)
        for _ in range(16):                                          # (b says nothing any more; a's game keeps talking)
            time.sleep(1.0)
            a.ping()
        _, v = a.view(tid)
        self.assertIn("the game was cut", v["err"][0], "".join(self.lines[-12:]))
        self.assertIn("dcw", v)
        self.assertEqual(v["score"][:2], ["0", "0"])

    # ---- 2.9 (2026-12-06, owner): cut games, mods, the watchers' wait
    def two_players(self, org_name, a_name, b_name, title):
        """a tournament made by org (not playing it) for a and b, started"""
        org, a, b = self.fake(org_name), self.fake(a_name), self.fake(b_name)
        _, v = org.view(0, L.T_CREATE, title.ljust(32, b"\0") + bytes((3, 3, 3, 2, 3)))
        tid = int(v["t"][0][0])
        a.view(tid, L.T_SIGNUP)
        b.view(tid, L.T_SIGNUP)
        org.view(tid, L.T_START)
        return org, a, b, tid

    def to_ready(self, a, b, tid):
        """both players through the stage strikes and the fighters (ready; the game may still wait)"""
        for _ in range(60):
            acted = False
            for f in (a, b):
                _, v = f.view(tid)
                if "phase" not in v:
                    continue
                phase, turn = v["phase"][0], v["phase"][1]
                if phase in ("strike", "ban", "pick") and turn == "1":
                    free = [s for s in v["pool"] if s not in v.get("struck", [])]
                    f.view(tid, L.T_STAGE, struct.pack(">HB", int(v["me"][1]), len(free[0])) + free[0].encode())
                    acted = True
                elif phase in ("chars", "go") and v["ready"][0] == "0":
                    f.view(tid, L.T_READY, struct.pack(">QB", 0xc100000000000001, 1))
                    acted = True
            if not acted:
                return

    def cut_by_disagreement(self, a, b, tid):
        h, g = self.to_playing(a, b, tid, 51)
        h.result(0x6001, g.ip, 0, (2, 0))
        g.result(0x6001, h.ip, 1, (0, 2))                            # (each says it won: the two games disagree)
        time.sleep(0.3)
        _, v = a.view(tid)
        self.assertEqual(v["phase"][0], "cut", "".join(self.lines[-8:]))
        return v

    def test_mod_decides_a_dispute(self):
        org, a, b, tid = self.two_players("Rober", "napky", "Fredy", b"MODS")
        mod = self.fake("Luis")
        _, v = a.view(tid, L.T_MOD, bytes((1,)) + b"Luis".ljust(32, b"\0"))
        self.assertIn("only the organizer", v["err"][0])
        _, v = org.view(tid, L.T_MOD, bytes((1,)) + b"Luis".ljust(32, b"\0"))
        self.assertNotIn("err", v)
        self.cut_by_disagreement(a, b, tid)
        _, v = a.view(tid, L.T_CUT, bytes((2,)))                     # (napky disputes)
        self.assertEqual(v["phase"][0], "review", "".join(self.lines[-8:]))        # (the organizer is online: it waits)
        _, mv = mod.view(tid)
        self.assertIn("rv", mv)
        sid = int(v["me"][1])
        mod.view(tid, L.T_DECIDE, struct.pack(">Hb", sid, 1 - int(v["me"][3])))     # (the mod gives it to Fredy)
        _, v = a.view(tid)
        self.assertEqual(v["score"][:2], ["0", "1"], "".join(self.lines[-8:]))
        self.assertTrue(any("the mod Luis" in l for l in self.lines))

    def test_dispute_with_nobody_to_decide_it(self):
        org, a, b, tid = self.two_players("Rober", "napky", "Fredy", b"NOBODY")
        org.s.close()                                                # (the organizer's game is gone: silent, then dropped)
        h, g = self.to_playing(a, b, tid, 52)
        side_a = 0 if h is a else 1                                  # (the host is player 1 and side 0)
        st = (2, 1) if side_a == 0 else (1, 2)                       # (by slot: napky 2 stocks, Fredy 1)
        a.tx(L.RESULT, struct.pack(">QQIBBBBI", a.cookie, 0x6002, b.ip, side_a, 1, 3, 2 | 4, 7)
             + struct.pack(">QQBBHHII", 0x11, 0x22, st[0], st[1], 50, 120, 3000, 0))      # (flags 2: napky's game says Fredy's went silent)
        b.result(0x6002, a.ip, 1 - side_a, st)
        deadline = time.time() + 40
        while time.time() < deadline and not any("left: silent" in l and "Rober" in l for l in self.lines):
            time.sleep(1.0)
            a.ping()
            b.ping()
        _, v = a.view(tid)
        self.assertEqual(v["phase"][0], "cut", (v, "".join(self.lines[-8:])))
        self.assertEqual(v["cut"][1:4], ["2", "2", "1"])            # (caused by Fredy, the other one; stocks 2 - 1)
        b.view(tid, L.T_CUT, bytes((2,)))                            # (Fredy disputes; nobody can decide: the rule at once)
        time.sleep(0.3)
        _, v = a.view(tid)
        self.assertEqual(v["score"][:2], ["1", "0"], "".join(self.lines[-8:]))     # (Fredy caused it while behind: napky's game)
        self.assertTrue(any("no organizer or mod is online" in l for l in self.lines))

    def test_watchers_wait(self):
        org, a, b, tid = self.two_players("Rober", "napky", "Fredy", b"WATCH")
        w = self.fake("Luis")
        _, va = a.view(tid)
        sid = int(va["me"][1])
        _, wv = w.view(tid, L.T_WATCH, struct.pack(">HB", sid, 0))   # (watching, its game not on the main menu yet)
        self.assertNotIn("err", wv)
        self.to_ready(a, b, tid)
        _, va = a.view(tid)
        self.assertEqual(va["go"], ["0"], va)                        # (the players wait for the watcher)
        self.assertEqual(va["spw"][0], "1")
        self.assertGreater(int(va["spw"][1]), 50)
        _, wv = w.view(tid)
        self.assertEqual(wv["wt"][3], "0")
        w.view(tid, L.T_WATCH, struct.pack(">HB", sid, 1))           # (its game is ready to watch)
        _, va = a.view(tid)
        self.assertEqual(va["go"], ["1"], va)
        self.assertNotIn("spw", va)
        _, wv = w.view(tid)
        self.assertEqual(wv["wt"][3], "1")

    def post(self, path, args, tok=""):
        req = urllib.request.Request("http://127.0.0.1:%d%s" % (self.sport, path), data=json.dumps(args).encode(), method="POST",
                                     headers={"Content-Type": "application/json", "Authorization": "Bearer " + tok})
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return json.loads(r.read() or b"{}")
        except urllib.error.HTTPError as e:
            with e:
                return json.loads(e.read() or b"{}")

    def test_start_time(self):
        """(2026-12-05, owner) a tournament with a start time on the web page starts by itself then; the game sees the time"""
        a, b = self.fake("Rober"), self.fake("napky")
        _, v = a.view(0, L.T_CREATE, b"AT".ljust(32, b"\0") + bytes((3, 5, 5, 2, 3, 5)))
        tid = int(v["t"][0][0])
        nonce = self.post("/api/nonce", {})["nonce"]
        tok = self.post("/api/login", {"id": a.pid.hex(), "nonce": nonce, "proof": hmac.new(a.key, nonce.encode(), hashlib.sha256).hexdigest()})["token"]
        at = int(time.time()) + 4
        self.assertEqual(self.post("/api/tournament/%d/schedule" % tid, {"start_at": at}, tok), {"ok": True})
        a.view(tid, L.T_SIGNUP)
        b.view(tid, L.T_SIGNUP)
        _, v = a.view(tid)
        self.assertEqual(v["mt"][1], "signup")
        time.sleep(at - time.time() + 2.5)
        b.ping()
        _, v = a.view(tid)
        self.assertEqual(v["mt"][1], "running", "".join(self.lines[-8:]))
        self.assertTrue(any("started by itself" in l for l in self.lines))

    def test_banner_and_prizes(self):
        """(2026-12-08, owner) a scheduled tournament with prizes announces itself in every game of its version ("an"),
        marked once the player signed up; the organizers' own announcements from the web page come too"""
        a, b = self.fake("Rober"), self.fake("napky")
        _, v = a.view(0, L.T_CREATE, "Torneo del jueves".encode().ljust(32, b"\0") + bytes((3, 5, 5, 2, 3, 5)))
        tid = int(v["t"][0][0])
        self.assertNotIn("an", v)                                   # (no start time: no banner)
        nonce = self.post("/api/nonce", {})["nonce"]
        tok = self.post("/api/login", {"id": a.pid.hex(), "nonce": nonce, "proof": hmac.new(a.key, nonce.encode(), hashlib.sha256).hexdigest()})["token"]
        at = int(time.time()) + 3600
        self.assertEqual(self.post("/api/tournament/%d/schedule" % tid, {"start_at": at}, tok), {"ok": True})
        self.assertEqual(self.post("/api/tournament/%d/prizes" % tid, {"prizes": [150, 100, 50], "announce": True}, tok), {"ok": True})
        _, v = b.view()
        self.assertEqual(len(v["an"]), 1)
        ad = v["an"][0]
        self.assertEqual(ad[1:6], [str(tid), str(at), "gold", "0", "stage:battle_field"])
        self.assertEqual(ad[6][0], "Torneo del jueves")
        self.assertEqual(ad[6][2:], ["1º  +150 pts", "2º  +100 pts", "3º  +50 pts"])
        b.view(tid, L.T_SIGNUP)
        _, v = b.view()
        self.assertEqual(v["an"][0][4], "1")                        # (signed up: the banner says so)
        self.assertIn("Z 150 100 50", a.doc(tid))
        r = self.post("/api/tournament/ads/save", {"title": "Nueva versión", "sub": "Actualiza en F1", "chips": ["Más rápido"], "style": "blue"}, tok)
        self.assertTrue(r.get("ok"), r)
        _, v = b.view()
        self.assertEqual([x[6][0] for x in v["an"]], ["Torneo del jueves", "Nueva versión"])
        self.assertEqual(v["an"][1][1:6], ["0", "0", "blue", "0", "-"])
        lst = self.post("/api/tournament/ads/list", {}, tok)
        self.assertEqual([x["title"] for x in lst["ads"]], ["Nueva versión"])
        self.assertEqual([x["title"] for x in lst["auto"]], ["Torneo del jueves"])
        self.assertTrue(self.post("/api/tournament/ads/delete", {"id": r["id"]}, tok).get("ok"))
        self.assertEqual(self.post("/api/tournament/%d/prizes" % tid, {"announce": False}, tok), {"ok": True})
        _, v = b.view()
        self.assertNotIn("an", v)
        t = json.loads(self.get("/tournament/%d.json" % tid))
        self.assertEqual((t["prizes"], t["announce"]), ([150, 100, 50], False))

    def test_prizes_paid_once(self):
        """(2026-12-08) the 1st, 2nd and 3rd places get the prizes on their rating when the tournament is over, once"""
        import types
        import ladder as LD
        import tournament as T
        from test_tournament import run
        ld = LD.Ladder(os.path.join(self.dir.name, "prizes.db"))
        pids = [bytes([i + 1]) * 16 for i in range(4)]
        for i, p in enumerate(pids):
            ld.db.execute("INSERT INTO players (id, key, name, rating, rd, vol, created, machine, rank) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                          (p, bytes(32), "P%d" % i, 1500.0, 80.0, 0.06, 0, "m%d" % i, LD.T_PLACEMENT))
        ld.db.commit()
        t = T.Tournament(1, "Torneo", "org", {"bo": 1, "bo_top8": 1, "bo_finals": 1, "prizes": [150, 100, 50]})
        for i, p in enumerate(pids):
            t.sign_up(p.hex(), "P%d" % i, 1500)
        t.start()
        fake = types.SimpleNamespace(ladder=ld, said=[])
        fake.say = fake.said.append
        L.Lobby.t_pay(fake, t)
        self.assertNotIn("prizes_paid", t.rules)                    # (not over yet)
        import random
        run(t, random.Random(3))
        L.Lobby.t_pay(fake, t)
        L.Lobby.t_pay(fake, t)                                      # (once)
        got = {t.entrants[e]["name"]: pl for pl, e in t.standings()}
        for i, p in enumerate(pids):
            want = 1500 + {1: 150, 2: 100, 3: 50}.get(got["P%d" % i], 0)
            self.assertEqual(round(ld.player(p)[1]), want, (got, fake.said))
        self.assertEqual(sorted(w["points"] for w in t.rules["prizes_paid"]["who"]), [50, 100, 150])
        self.assertEqual(len(fake.said), 3)
        ld.db.close()

    def test_watch_a_set(self):
        """2.7: anyone of the build watches a set being played: the watcher learns the game's group and when it starts, the
        set's players how many watch (and the same group); the watch ends with the set"""
        a, b, c = self.fake("Rober"), self.fake("napky"), self.fake("Fredy")
        g = TFake(self.lob, "Guest")                                # (no account: may watch too)
        self.addCleanup(g.s.close)
        g.join()
        _, v = a.view(0, L.T_CREATE, b"W".ljust(32, b"\0") + bytes((1, 1, 1, 0, 3)))
        tid = int(v["t"][0][0])
        a.view(tid, L.T_SIGNUP)
        b.view(tid, L.T_SIGNUP)
        _, v = c.view(tid, L.T_WATCH, struct.pack(">H", 0))
        self.assertIn("not being played", v["err"][0])
        a.view(tid, L.T_START)
        _, v = a.view(tid, L.T_WATCH, struct.pack(">H", 0))
        self.assertIn("you play that set", v["err"][0])
        _, v = c.view(tid, L.T_WATCH, struct.pack(">H", 0))
        self.assertNotIn("err", v)
        self.assertEqual(v["wt"][:2], [str(tid), "0"])
        self.assertEqual(v["wt"][3], "0")                           # (not started: both players are not ready)
        self.assertEqual(v["wt"][6], "2")                           # (the first watcher: seat 2 of the fight's group)
        self.assertIn(" ".join(v["wt"][7:]), ("Rober vs napky", "napky vs Rober"))
        _, v = g.view(tid, L.T_WATCH, struct.pack(">H", 0))
        self.assertNotIn("err", v)
        gid = v["wt"][2]
        self.assertEqual(v["wt"][6], "3")
        _, v = a.view(tid)
        self.assertEqual(v["sp"], [gid, "2"])
        _, v = g.view(tid, L.T_WATCH, struct.pack(">H", 0xFFFF))
        self.assertNotIn("wt", v)
        _, v = b.view(tid)
        self.assertEqual(v["sp"], [gid, "1"])
        for _ in range(40):                                         # (stage steps, then both ready)
            acted = False
            for f in (a, b):
                _, v = f.view(tid, wait=0.05)
                if v["phase"][0] in ("strike", "ban", "pick") and v["phase"][1] == "1":
                    free = [s for s in v["pool"] if s not in v.get("struck", [])]
                    f.view(tid, L.T_STAGE, struct.pack(">HB", 0, len(free[0])) + free[0].encode())
                    acted = True
                elif v["phase"][0] == "chars" and v["ready"][0] == "0":
                    f.view(tid, L.T_READY, struct.pack(">QB", 0xc100000000000001, 0))
                    acted = True
            if not acted:
                break
        _, v = c.view(tid)
        self.assertEqual((v["wt"][2], v["wt"][3], v["wt"][5]), (gid, "1", "0"))     # (go: the watcher's game goes to the fight)
        _, v = a.view(tid)
        self.assertEqual(v["sp"], [gid, "1"])                       # (the fighters wait for that watcher's HELLO)
        a.view(tid, L.T_RESULT, struct.pack(">Hb", 0, 0))           # (the organizer gives the set: the watch is over)
        _, v = c.view(tid)
        self.assertNotIn("wt", v)
        _, v = c.view(tid, L.T_WATCH, struct.pack(">H", 0))
        self.assertIn("not being played", v["err"][0])

    def test_no_account_no_tournament(self):
        f = TFake(self.lob, "Guest")
        self.addCleanup(f.s.close)
        f.join()                                                    # (no 'L''D' block: no account)
        _, v = f.view(0, L.T_CREATE, b"X".ljust(32, b"\0") + bytes((3, 3, 3, 2, 3)))
        self.assertIn("account", v["err"][0])
        self.assertEqual(v["acct"], ["0", "0"])

    def test_rules_checked(self):
        f = self.fake("Rober")
        _, v = f.view(0, L.T_CREATE, b"X".ljust(32, b"\0") + bytes((2, 3, 3, 2, 3)))
        self.assertIn("best of", v["err"][0])

    def test_others_not_taken_by_a_tournament_player(self):
        a, b, c = self.fake("Rober"), self.fake("napky"), self.fake("Fredy")
        _, v = a.view(0, L.T_CREATE, b"T".ljust(32, b"\0") + bytes((1, 1, 1, 0, 3)))
        tid = int(v["t"][0][0])
        a.view(tid, L.T_SIGNUP)
        b.view(tid, L.T_SIGNUP)
        a.view(tid, L.T_START)
        c.match(L.KIND_ROLLBACK, 7)                                 # (a stranger searching meets neither of them)
        a.match(L.KIND_ROLLBACK, 8)
        st = a.state()
        self.assertEqual(st[1], L.MS_SEARCHING)
        self.assertEqual(c.state()[1], L.MS_SEARCHING)


if __name__ == "__main__":
    unittest.main()
