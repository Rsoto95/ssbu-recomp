#!/usr/bin/env python3
"""(2026-12-04) The players' live streams (live.py, /live): YouTube links and live pages read without the network, the
stream keys MediaMTX asks the lobby about, /live.json from a lobby object, and a whole lobby over HTTP with a fake
MediaMTX: the web login, the player's stream settings, a new key, MediaMTX's question, a stream showing on /live.json,
the overlay.
    python -m unittest tools/net/test_live.py        (standard library only; no YouTube, no MediaMTX needed)"""
import hashlib
import hmac
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ladder as LD  # noqa: E402
import live as LV  # noqa: E402
import ssbu_lobby as L  # noqa: E402
from test_ladder import RankedFake  # noqa: E402
from test_ssbu_lobby import free_port, free_tcp_port  # noqa: E402

CH = "UC" + "a" * 22
LIVE_PAGE = ('<html>..."currentVideoEndpoint":{"clickTrackingParams":"CAAQ","commandMetadata":{"webCommandMetadata":{"url":"/watch?v=Abc_def-123"}},'
             '"watchEndpoint":{"videoId":"Abc_def-123"}}...'
             '"videoViewCountRenderer":{"viewCount":{"runs":[{"text":"12"},{"text":" watching now"}]},"isLive":true,"extra":1}...'
             '"channelId":"%s"...</html>' % CH)
CHANNEL_PAGE = ('<html><link rel="canonical" href="https://www.youtube.com/channel/%s"><meta property="og:title" content="Rober &amp; Co">'
                '"videoId":"zzzzzzzzzzz"</html>' % CH)


class YouTubeTest(unittest.TestCase):
    def test_links(self):
        ok = {CH: "https://www.youtube.com/channel/" + CH, "@Rober_95": "https://www.youtube.com/@Rober_95",
              "https://www.youtube.com/@Rober_95": "https://www.youtube.com/@Rober_95",
              "youtube.com/@Rober_95/streams": "https://www.youtube.com/@Rober_95",
              "https://m.youtube.com/channel/" + CH + "/live": "https://www.youtube.com/channel/" + CH,
              "https://www.youtube.com/c/RoberSSBU": "https://www.youtube.com/c/RoberSSBU",
              "https://youtu.be/Abc_def-123": "https://www.youtube.com/watch?v=Abc_def-123",
              "https://www.youtube.com/live/Abc_def-123?si=x": "https://www.youtube.com/watch?v=Abc_def-123",
              "https://www.youtube.com/watch?v=Abc_def-123&t=3": "https://www.youtube.com/watch?v=Abc_def-123"}
        for text, url in ok.items():
            self.assertEqual(LV.yt_url(text), url, text)
        for text in ("", "hola", "https://twitch.tv/rober", "https://www.youtube.com/", "https://evil.com/@x", "https://www.youtube.com.evil.com/@abc",
                     "javascript:alert(1)", "https://www.youtube.com/watch?v=short"):
            self.assertIsNone(LV.yt_url(text), text)

    def test_resolve(self):
        asked = []

        def get(url):
            asked.append(url)
            return LIVE_PAGE if "/watch?" in url else CHANNEL_PAGE
        self.assertEqual(LV.yt_resolve("@Rober_95", get), (CH, "Rober & Co"))
        self.assertEqual(LV.yt_resolve("https://youtu.be/Abc_def-123", get), (CH, "Rober & Co"))     # (a video: its channel)
        self.assertEqual(asked[-2:], ["https://www.youtube.com/watch?v=Abc_def-123", "https://www.youtube.com/channel/" + CH])
        with self.assertRaises(LV.LiveError) as e:
            LV.yt_resolve("hola", get)
        self.assertEqual(str(e.exception), "yt_bad")
        with self.assertRaises(LV.LiveError) as e:
            LV.yt_resolve("@nobody_here", lambda u: "<html>no channel</html>")
        self.assertEqual(str(e.exception), "yt_none")

        def down(url):
            raise OSError("no network")
        with self.assertRaises(LV.LiveError):
            LV.yt_resolve("@Rober_95", down)

    def test_live_page(self):
        self.assertEqual(LV.yt_live_in(LIVE_PAGE, CH), "Abc_def-123")
        self.assertIsNone(LV.yt_live_in(CHANNEL_PAGE, CH))                                    # (offline: the channel's page)
        self.assertIsNone(LV.yt_live_in(LIVE_PAGE, "UC" + "b" * 22))                          # (someone else's live)
        self.assertIsNone(LV.yt_live_in(LIVE_PAGE.replace('"isLive":true', '"isLive":false'), CH))
        self.assertEqual(LV.yt_live_video(CH, lambda u: LIVE_PAGE), "Abc_def-123")

        def down(url):
            raise OSError("no network")
        self.assertIsNone(LV.yt_live_video(CH, down))

    def test_viewers(self):
        """(2026-12-04) how many watch: YouTube's count on the live page, MediaMTX's readers less the HLS muxer"""
        real = ('"videoViewCountRenderer":{"viewCount":{"runs":[{"text":"5,917"},{"text":" watching now"}]},"isLive":true,'
                '"extraShortViewCount":{"simpleText":"5.9K"},"entityKey":"x","originalViewCount":"5917"}}')
        self.assertEqual(LV.yt_viewers_in(real), 5917)
        self.assertEqual(LV.yt_viewers_in(LIVE_PAGE), 12)                    # (no originalViewCount: the text's digits)
        self.assertIsNone(LV.yt_viewers_in(CHANNEL_PAGE))
        self.assertEqual(LV.yt_live(CH, lambda u: LIVE_PAGE), ("Abc_def-123", 12))
        self.assertEqual(LV.yt_live(CH, lambda u: CHANNEL_PAGE), (None, None))
        mtx = FakeMediaMTX()
        try:
            mtx.paths = [{"name": "s0000000a", "ready": True, "source": {"type": "webRTCSession"},
                          "readers": [{"type": "webRTCSession"}, {"type": "webRTCSession"}, {"type": "hlsMuxer"}]},
                         {"name": "s0000000b", "ready": True, "source": {"type": "rtmpConn"}, "readers": [{"type": "hlsMuxer"}]}]
            seen = {}
            self.assertEqual(LV.mtx_paths(mtx.url, viewers=seen), {"s0000000a": "webrtc", "s0000000b": "hls"})
            self.assertEqual(seen, {"s0000000a": 2, "s0000000b": None})
        finally:
            mtx.srv.shutdown()

    def test_day_start(self):
        t = 1764800000.0                                         # (2025-12-03 22:13 UTC: 16:13 in Mexico)
        self.assertEqual(LV.day_start(t), 1764741600.0)          # (06:00 UTC: Mexico's midnight)
        self.assertEqual(LV.day_start(1764741600.0), 1764741600.0)
        self.assertEqual(LV.day_start(1764741599.0), 1764741600.0 - 86400)


class KeysTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.dir.name, "ladder.db")
        self.ld = LD.Ladder(self.path)
        self.a = os.urandom(16)
        self.assertEqual(self.ld.identify(self.a, "x", key=os.urandom(32), invite=self.ld.invite("Roberto")), (self.a, "Roberto"))

    def tearDown(self):
        self.ld.db.close()
        self.dir.cleanup()

    def test_stream_settings(self):
        i = self.ld.stream_info(self.a)
        self.assertRegex(i["stream_id"], r"^s[0-9a-f]{8}$")
        self.assertEqual(len(i["stream_key"]), 24)
        self.assertEqual(self.ld.stream_info(self.a), i)                       # (kept)
        j = self.ld.stream_info(self.a, new_key=True)
        self.assertEqual(j["stream_id"], i["stream_id"])
        self.assertNotEqual(j["stream_key"], i["stream_key"])
        self.ld.set_youtube(self.a, CH, "Rober")
        self.assertEqual((self.ld.stream_info(self.a)["youtube"], self.ld.stream_info(self.a)["yt_title"]), (CH, "Rober"))
        self.ld.set_youtube(self.a, None, "")
        self.assertIsNone(self.ld.stream_info(self.a)["youtube"])
        self.assertIsNone(self.ld.stream_info(os.urandom(16)))

    def test_mediamtx_question(self):
        i = self.ld.stream_info(self.a)
        sid, key = i["stream_id"], i["stream_key"]
        pub = {"action": "publish", "path": sid, "protocol": "webrtc"}
        self.assertEqual(LV.stream_auth(self.path, dict(pub, token=key)), (True, "Roberto"))           # (OBS WHIP: Bearer Token)
        self.assertEqual(LV.stream_auth(self.path, dict(pub, user="x", password=key))[0], True)        # (Bearer user:pass)
        self.assertEqual(LV.stream_auth(self.path, dict(pub, protocol="rtmp", query="key=" + key))[0], True)   # (RTMP ?key=)
        self.assertEqual(LV.stream_auth(self.path, dict(pub, token="nope")), (False, ""))
        self.assertEqual(LV.stream_auth(self.path, dict(pub, token=""))[0], False)
        self.assertEqual(LV.stream_auth(self.path, dict(pub, path="s00000000", token=key))[0], False)  # (another account's path)
        self.assertEqual(LV.stream_auth(self.path, dict(pub, path="../x", token=key))[0], False)
        self.assertEqual(LV.stream_auth(self.path, {"action": "read", "path": sid})[0], True)          # (watching: open)
        self.assertEqual(LV.stream_auth(self.path, {"action": "api"})[0], False)
        self.ld.ban("Roberto", True)
        self.assertEqual(LV.stream_auth(self.path, dict(pub, token=key))[0], False)                    # (banned)


class FakeWatcher:
    def __init__(self, own=None, yt=None):
        self.own, self.yt = own or {}, yt or {}

    def snapshot(self):
        return dict(self.own), dict(self.yt), {}


class LiveJsonTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.ld = LD.Ladder(os.path.join(self.dir.name, "ladder.db"))
        self.ids = {}
        for n in ("Poldo", "Porky", "N7"):
            pid = os.urandom(16)
            self.ld.identify(pid, "x", key=os.urandom(32), invite=self.ld.invite(n))
            self.ids[n] = pid
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.lob = L.Lobby(self.sock, False, ladder=self.ld)

    def tearDown(self):
        self.sock.close()
        self.ld.db.close()
        self.dir.cleanup()

    def client(self, name, ip, now):
        c = L.Client(("10.0.1.%d" % ip, 5000), bytes([ip]) * 8, 0x0A000100 + ip, name, ("b", ""), 0, 1, now)
        c.ladder_id, c.ladder_why = self.ids[name], name
        self.lob.by_at[c.at] = c
        self.lob.by_ip[c.ip] = c
        return c

    def test_streams_and_fights(self):
        now = time.monotonic()
        p, k, n = self.client("Poldo", 1, now), self.client("Porky", 2, now), self.client("N7", 3, now)
        p.rb_at, p.rb_to = now, k.ip
        k.rb_at, k.rb_to = now, p.ip
        self.lob.score[self.lob.score_key(p)] = [2, 0, now, 0]
        self.lob.score[self.lob.score_key(k)] = [1, 2, now, 0]
        sid = self.ld.stream_info(self.ids["Poldo"])["stream_id"]
        self.ld.stream_info(self.ids["N7"])
        self.ld.set_youtube(self.ids["N7"], CH, "N7")
        self.lob.live = FakeWatcher({sid: "webrtc"}, {CH: "Abc_def-123"})
        doc = json.loads(L.live_json(self.lob, now))
        self.assertEqual(len(doc["fights"]), 1)
        f = doc["fights"][0]
        self.assertEqual({(f["a"]["name"], f["a"]["wins"], f["a"]["live"]), (f["b"]["name"], f["b"]["wins"], f["b"]["live"])},
                         {("Poldo", 2, True), ("Porky", 1, False)})
        st = {s["name"]: s for s in doc["streams"]}
        self.assertEqual((st["Poldo"]["kind"], st["Poldo"]["stream_id"], st["Poldo"]["proto"], st["Poldo"]["vs"], st["Poldo"]["score"]),
                         ("own", sid, "webrtc", "Porky", [2, 1]))
        self.assertEqual((st["N7"]["kind"], st["N7"]["video"], st["N7"]["vs"]), ("youtube", "Abc_def-123", ""))
        self.assertEqual(doc["streams"][0]["name"], "Poldo")                    # (a stream of a fight first)
        text = json.dumps(doc)
        self.assertNotIn("10.0.1.", text)
        self.assertNotIn(self.ld.stream_info(self.ids["Poldo"])["stream_key"], text)     # (never a key)
        del self.lob.by_at[n.at]                                                # (N7 leaves the game: its YouTube is not shown)
        doc = json.loads(L.live_json(self.lob, now))
        self.assertEqual([s["name"] for s in doc["streams"]], ["Poldo"])
        doc = json.loads(L.live_json(self.lob, now + L.FIGHT_SEEN + 1))         # (the fight is over)
        self.assertEqual((doc["fights"], doc["streams"][0]["vs"]), ([], ""))

    def test_overlay(self):
        now = time.monotonic()
        p, k = self.client("Poldo", 1, now), self.client("Porky", 2, now)
        p.rb_at, p.rb_to = now, k.ip
        self.lob.score[self.lob.score_key(p)] = [3, 1, now, 0]
        doc = json.loads(L.overlay_json(self.lob, "poldo", now))
        self.assertEqual((doc["name"], doc["today"], doc["recent"]), ("Poldo", [0, 0], []))
        self.assertEqual((doc["vs"]["name"], doc["vs"]["score"]), ("Porky", [3, 0]))
        self.assertIsNone(L.overlay_json(self.lob, "nobody", now))


class FakeMediaMTX:
    """MediaMTX's control API: /v3/paths/list with the given paths online"""
    def __init__(self):
        self.paths = []
        me = self

        class H(BaseHTTPRequestHandler):
            def do_GET(self):
                body = json.dumps({"pageCount": 1, "itemCount": len(me.paths), "items": me.paths}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass
        self.srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.url = "http://127.0.0.1:%d" % self.srv.server_address[1]


class LiveLobbyTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.db = os.path.join(self.dir.name, "ladder.db")
        self.mtx = FakeMediaMTX()
        self.addCleanup(self.mtx.srv.shutdown)
        self.port, self.sport = free_port(), free_tcp_port()
        self.proc = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "ssbu_lobby.py"), "--ladder-db", self.db, "--ladder-open",
                                      "--bind", "127.0.0.1", "--port", str(self.port), "--stats", "0", "--status-port", str(self.sport),
                                      "--live-api", self.mtx.url],
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.lines = []
        self.reader = threading.Thread(target=lambda: self.lines.extend(iter(self.proc.stdout.readline, "")), daemon=True)
        self.reader.start()
        deadline = time.time() + 10
        while time.time() < deadline and not any("status endpoint" in l for l in self.lines):
            time.sleep(0.05)

    def tearDown(self):
        self.proc.terminate()
        self.proc.wait(5)
        self.reader.join(2)
        self.proc.stdout.close()
        if os.environ.get("LOBBY_LOG"):
            print("".join(self.lines))
        self.dir.cleanup()

    def get(self, path):
        with urllib.request.urlopen("http://127.0.0.1:%d%s" % (self.sport, path), timeout=3) as r:
            return r.read()

    def post(self, path, args, tok=""):
        req = urllib.request.Request("http://127.0.0.1:%d%s" % (self.sport, path), data=json.dumps(args).encode(), method="POST",
                                     headers={"Content-Type": "application/json", "Authorization": "Bearer " + tok})
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return r.status, json.loads(r.read() or b"{}")
        except urllib.error.HTTPError as e:
            with e:
                return e.code, json.loads(e.read() or b"{}")

    def test_a_player_streams(self):
        f = RankedFake(("127.0.0.1", self.port), "Poldo")
        self.addCleanup(f.s.close)
        self.assertEqual(f.join_ld()[-1], "Poldo")
        page = self.get("/live").decode()
        for part in ("function codeBytes", "function emblem", ".hero", "live.json", "stream/youtube"):
            self.assertIn(part, page)
        self.assertNotIn("/*", page.split("<script>", 1)[1].split("const TX", 1)[0])     # (every piece put in)
        self.assertIn('href="live"', self.get("/ladder").decode())                         # (the ranking links here)
        self.assertEqual(self.post("/api/stream/me", {}, "bad")[1].get("error"), "log in again (paste your account code)")
        nonce = self.post("/api/nonce", {})[1]["nonce"]
        r = self.post("/api/login", {"id": f.pid.hex(), "nonce": nonce, "proof": hmac.new(f.key, nonce.encode(), hashlib.sha256).hexdigest()})[1]
        tok = r["token"]
        me = self.post("/api/stream/me", {}, tok)[1]
        self.assertEqual(me["name"], "Poldo")
        self.assertRegex(me["stream_id"], r"^s[0-9a-f]{8}$")
        nk = self.post("/api/stream/key", {}, tok)[1]
        self.assertNotEqual(nk["stream_key"], me["stream_key"])
        self.assertEqual(self.post("/api/stream/youtube", {"channel": "hola"}, tok)[1], {"error": "yt_bad"})
        self.assertEqual(self.post("/api/stream/youtube", {"channel": "@x"}, "bad")[1].get("error"), "log in again (paste your account code)")
        self.assertIsNone(self.post("/api/stream/youtube", {"channel": ""}, tok)[1]["youtube"])       # (removing needs no network)
        sid, key = nk["stream_id"], nk["stream_key"]
        self.assertEqual(self.post("/api/stream_auth", {"action": "publish", "path": sid, "token": me["stream_key"]})[0], 401)   # (the old key)
        self.assertEqual(self.post("/api/stream_auth", {"action": "publish", "path": sid, "token": key, "protocol": "webrtc"})[0], 200)
        self.assertEqual(self.post("/api/stream_auth", {"action": "read", "path": sid})[0], 200)
        self.mtx.paths = [{"name": sid, "online": True, "source": {"type": "webRTCSession"}}, {"name": "other", "online": True}]
        deadline, doc = time.time() + 12, {}
        while time.time() < deadline:
            doc = json.loads(self.get("/live.json"))
            if doc["streams"]:
                break
            time.sleep(0.3)
        self.assertEqual([(s["name"], s["kind"], s["stream_id"], s["proto"], s["online"]) for s in doc["streams"]],
                         [("Poldo", "own", sid, "webrtc", True)], doc)
        self.assertNotIn(key, json.dumps(doc))
        self.mtx.paths = [{"name": sid, "online": True, "source": {"type": "rtmpConn"}}]      # (RTMP: the page plays HLS)
        deadline = time.time() + 12
        while time.time() < deadline and json.loads(self.get("/live.json"))["streams"][0]["proto"] != "hls":
            time.sleep(0.3)
        self.assertEqual(json.loads(self.get("/live.json"))["streams"][0]["proto"], "hls")
        ov = json.loads(self.get("/overlay/Poldo.json"))
        self.assertEqual((ov["name"], ov["vs"]), ("Poldo", None))
        self.assertIn("overlay/", self.get("/overlay/Poldo").decode())
        self.assertTrue(any("live: Poldo is live (this server)" in l for l in self.lines), "".join(self.lines))
        self.assertTrue(any("live: Poldo publishes on the video server" in l for l in self.lines), "".join(self.lines))


if __name__ == "__main__":
    unittest.main()
