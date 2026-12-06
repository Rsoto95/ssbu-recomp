"""(2026-12-04) Live streams of the players on the lobby's web page (/live), for ssbu_lobby.py.

Two ways to stream a match, both set up by the player on /live after logging in with the game's account code:
  - YouTube: the player links its channel; while the player is online in the lobby, the channel's live page is checked
    every minute (no API key: the public page) and its live video is embedded. The video comes from YouTube.
  - This server: MediaMTX (deploy_live.sh) takes OBS's stream (WHIP, or RTMP) on the account's path (s + 8 hex digits,
    public) with the account's key (secret), and the page shows it (WebRTC, or HLS for RTMP). MediaMTX asks the lobby
    (POST /api/stream_auth, from this machine only) whether a key may publish on a path; reading is open.
And an overlay for OBS (/overlay/<name>): the player's rank, rating, today's games, the current opponent and score.

Nothing of the game: names, ranks and ratings come from the ladder. Standard library only.
"""
import hmac
import json
import re
import sqlite3
import threading
import time
import urllib.parse
import urllib.request

MTX_API = "http://127.0.0.1:9997"   # MediaMTX's control API (deploy_live.sh: this machine only)
MTX_EVERY = 4.0                     # s between two looks at MediaMTX's paths
YT_EVERY = 60.0                     # s between two looks at one channel's live page
YT_PER_TICK = 1                     # channel pages fetched per MTX_EVERY at most (a small group: ~15 a minute)
STREAM_ID_RE = re.compile(r"^s[0-9a-f]{8}$")
CHANNEL_RE = re.compile(r"^UC[\w-]{22}$")
HANDLE_RE = re.compile(r"^@[\w.\-]{3,30}$")
VIDEO_RE = re.compile(r"^[\w-]{11}$")
YT_HEADERS = {"User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0 Safari/537.36",
              "Accept-Language": "en-US,en;q=0.8"}
DAY_OFFSET = -6 * 3600              # "today" on the overlay and /live: Mexico's day (UTC-6, no summer time)


class LiveError(Exception):
    """a mistake the page explains: its text is a key of the page's texts (yt_bad, yt_none, ...)"""


def day_start(now):
    """the start of today (DAY_OFFSET's day), a unix time"""
    return (now + DAY_OFFSET) // 86400 * 86400 - DAY_OFFSET


# ---- YouTube (the public pages; no key)
def yt_get(url, limit=3_000_000, timeout=8.0):
    req = urllib.request.Request(url, headers=YT_HEADERS)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read(limit).decode("utf-8", "replace")


def yt_url(text):
    """the YouTube page that names a channel, from what a player pasted: a channel id (UC...), a handle (@name), or a
    link to a channel, a video or a live; None when it is not one of them"""
    t = " ".join(str(text or "").split())
    if CHANNEL_RE.match(t):
        return "https://www.youtube.com/channel/" + t
    if HANDLE_RE.match(t):
        return "https://www.youtube.com/" + urllib.parse.quote(t, safe="@")
    if not re.match(r"^https?://", t, re.I):
        t = "https://" + t
    try:
        u = urllib.parse.urlsplit(t)
    except ValueError:
        return None
    host = (u.hostname or "").lower()
    parts = [p for p in u.path.split("/") if p]
    if host == "youtu.be" and parts and VIDEO_RE.match(parts[0]):
        return "https://www.youtube.com/watch?v=" + parts[0]
    if host not in ("youtube.com", "www.youtube.com", "m.youtube.com"):
        return None
    if not parts:
        return None
    if parts[0] == "channel" and len(parts) > 1 and CHANNEL_RE.match(parts[1]):
        return "https://www.youtube.com/channel/" + parts[1]
    if parts[0].startswith("@") and HANDLE_RE.match(urllib.parse.unquote(parts[0])):
        return "https://www.youtube.com/" + parts[0]
    if parts[0] in ("c", "user") and len(parts) > 1 and re.match(r"^[\w.\-]{1,60}$", parts[1]):
        return "https://www.youtube.com/%s/%s" % (parts[0], parts[1])
    if parts[0] in ("live", "shorts") and len(parts) > 1 and VIDEO_RE.match(parts[1]):
        return "https://www.youtube.com/watch?v=" + parts[1]
    if parts[0] == "watch":
        v = urllib.parse.parse_qs(u.query).get("v", [""])[0]
        return "https://www.youtube.com/watch?v=" + v if VIDEO_RE.match(v) else None
    return None


def yt_resolve(text, get=yt_get):
    """(channel id, channel title) of what a player pasted, or LiveError("yt_bad" / "yt_none")"""
    url = yt_url(text)
    if url is None:
        raise LiveError("yt_bad")
    try:
        page = get(url)
    except (OSError, ValueError):
        raise LiveError("yt_none")
    if "/watch?" in url:                                      # (a video: its channel)
        m = re.search(r'"channelId":"(UC[\w-]{22})"', page)
        if not m:
            raise LiveError("yt_none")
        try:
            page = get("https://www.youtube.com/channel/" + m.group(1))
        except (OSError, ValueError):
            raise LiveError("yt_none")
    m = re.search(r'<link rel="canonical" href="https://www\.youtube\.com/channel/(UC[\w-]{22})"', page) or \
        re.search(r'<meta itemprop="identifier" content="(UC[\w-]{22})"', page) or re.search(r'"externalId":"(UC[\w-]{22})"', page)
    if not m:
        raise LiveError("yt_none")
    t = re.search(r'<meta property="og:title" content="([^"]{1,200})"', page)
    title = t.group(1) if t else m.group(1)
    for a, b in (("&amp;", "&"), ("&#39;", "'"), ("&quot;", '"'), ("&lt;", "<"), ("&gt;", ">")):
        title = title.replace(a, b)
    return m.group(1), title[:80]


def yt_live_video(channel, get=yt_get):
    """the id of the channel's live video now, or None (the channel's /live page: a watch page of a video being
    streamed now; else YouTube shows the channel's page). An error of the network: None."""
    return yt_live(channel, get)[0]


def yt_live(channel, get=yt_get):
    """(the channel's live video id or None, how many watch it now or None): yt_live_video's look, with the count"""
    try:
        page = get("https://www.youtube.com/channel/%s/live" % channel)
    except (OSError, ValueError):
        return None, None
    vid = yt_live_in(page, channel)
    return vid, (yt_viewers_in(page) if vid else None)


def yt_viewers_in(page):
    """(2026-12-04) how many watch the live video now: its view count renderer's "originalViewCount" (a live one counts
    the viewers now, "5,917 watching now"), else the digits of its first text. None: not found."""
    m = re.search(r'"videoViewCountRenderer":\{.{0,800}?"originalViewCount":"(\d+)"', page)
    if not m:
        m = re.search(r'"videoViewCountRenderer":\{"viewCount":\{"runs":\[\{"text":"([\d,.\s\u00a0]+)"', page)
    if not m:
        return None
    digits = re.sub(r"\D", "", m.group(1))
    return int(digits) if digits else None


def yt_live_in(page, channel):
    """yt_live_video's reading of the /live page (its own function for the tests)"""
    if not re.search(r'"videoViewCountRenderer":\{.{0,600}?"isLive":true', page):
        return None
    m = re.search(r'"currentVideoEndpoint":\{.{0,600}?"watchEndpoint":\{"videoId":"([\w-]{11})"', page)
    if not m or ('"channelId":"%s"' % channel) not in page:
        return None
    return m.group(1)


# ---- this server's video (MediaMTX)
def stream_auth(db_path, a):
    """MediaMTX's question (POST /api/stream_auth): may this connection do its action? Reading is open; publishing
    needs the path of an account (s + 8 hex digits) and its key (OBS: WHIP's Bearer Token, or RTMP's ?key=). Returns
    (allowed, the account's name or "")."""
    action = str(a.get("action", ""))
    if action in ("read", "playback"):
        return True, ""
    if action != "publish":
        return False, ""
    path = str(a.get("path", "")).strip("/")
    if not STREAM_ID_RE.match(path):
        return False, ""
    q = urllib.parse.parse_qs(str(a.get("query", "")))
    keys = [str(a.get("token") or ""), str(a.get("password") or "")] + q.get("key", []) + q.get("token", []) + q.get("pass", [])
    db = sqlite3.connect("file:%s?mode=ro" % urllib.parse.quote(db_path), uri=True)
    try:
        row = db.execute("SELECT stream_key, banned, name FROM players WHERE stream_id = ?", (path,)).fetchone()
    finally:
        db.close()
    if row is None or not row[0] or row[1]:
        return False, ""
    ok = any(k and hmac.compare_digest(k.strip().encode(), row[0].encode()) for k in keys)
    return ok, row[2] if ok else ""


def mtx_paths(api, timeout=2.0, viewers=None):
    """{path: "webrtc" | "hls"} of the paths MediaMTX has a stream on now (the protocol the page shows it with: WebRTC
    for a WHIP stream, HLS for RTMP: OBS's RTMP sends AAC sound and B-frames, which browsers' WebRTC does not play).
    viewers (a dict): filled with {path: how many watch it now}: its readers, but not the HLS muxer (one reader for
    all of HLS's viewers, who are not counted: an HLS stream gets None)"""
    out = {}
    for page in range(20):
        with urllib.request.urlopen("%s/v3/paths/list?itemsPerPage=100&page=%d" % (api, page), timeout=timeout) as r:
            doc = json.loads(r.read(4_000_000))
        for it in doc.get("items") or []:
            name = str(it.get("name", ""))
            on = it.get("online", it.get("available", it.get("ready")))
            if not on or not STREAM_ID_RE.match(name):
                continue
            src = str((it.get("source") or {}).get("type", ""))
            out[name] = "webrtc" if src.lower().startswith("webrtc") else "hls"
            if viewers is not None:
                readers = [str((x or {}).get("type", "")) for x in it.get("readers") or []]
                viewers[name] = None if out[name] == "hls" else sum(1 for t in readers if not t.lower().startswith("hls"))
        if page + 1 >= int(doc.get("pageCount") or 1):
            break
    return out


class Watcher:
    """A daemon thread: which accounts stream now. own: {stream id: "webrtc" | "hls"} on this server (MediaMTX);
    yt: {channel id: video id} of the online players' YouTube channels. online(): the account ids (bytes) online in the
    lobby now (from the lobby's own data: the thread only reads it)."""

    def __init__(self, db_path, online, api=MTX_API, log=print, now=time.time):
        self.db_path, self.online, self.api, self.log, self.now = db_path, online, api, log, now
        self.lock = threading.Lock()
        self.own, self.yt = {}, {}
        self.watching = {}               # (2026-12-04) "own:<id>" / "yt:<video>" -> how many watch it now (None: not known)
        self.since = {}                  # "own:<id>" / "yt:<channel>" -> when it was first seen live
        self.yt_next = {}                # channel -> when to look again
        self.mtx_ok = None               # (the log says it once when MediaMTX answers or stops answering)
        self.stop = False

    def start(self):
        threading.Thread(target=self.run, name="live-watch", daemon=True).start()
        return self

    def snapshot(self):
        with self.lock:
            return dict(self.own), dict(self.yt), dict(self.since)

    def viewers(self):
        """{"own:<stream id>" / "yt:<video id>": how many watch it now, or None}"""
        with self.lock:
            return dict(self.watching)

    def run(self):
        while not self.stop:
            try:
                self.tick()
            except Exception as e:      # (never let the thread die: the page then shows nothing live)
                self.log("live: %r" % (e,))
            time.sleep(MTX_EVERY)

    def tick(self):
        now = self.now()
        seen = {}
        try:
            own = mtx_paths(self.api, viewers=seen)
            if self.mtx_ok is not True:
                self.log("live: the video server (MediaMTX) answers")
            self.mtx_ok = True
        except (OSError, ValueError):
            own = {}
            if self.mtx_ok:
                self.log("live: the video server (MediaMTX) does not answer")
            self.mtx_ok = False
        channels = self.online_channels()
        done = 0
        yt = {}
        with self.lock:
            old_yt, old_watching = dict(self.yt), dict(self.watching)
        watching = {"own:" + k: v for k, v in seen.items() if k in own}
        for ch in channels:
            if self.yt_next.get(ch, 0) <= now and done < YT_PER_TICK:
                vid, n = yt_live(ch)
                self.yt_next[ch] = now + YT_EVERY
                done += 1
            else:
                vid = old_yt.get(ch)
                n = old_watching.get("yt:" + vid) if vid else None
            if vid:
                yt[ch] = vid
                watching["yt:" + vid] = n
        for ch in list(self.yt_next):
            if ch not in channels:
                del self.yt_next[ch]
        with self.lock:
            for k in ["own:" + s for s in own if s not in self.own] + ["yt:" + c for c in yt if c not in self.yt]:
                self.since[k] = now
            for k in list(self.since):
                kind, v = k.split(":", 1)
                if (kind == "own" and v not in own) or (kind == "yt" and v not in yt):
                    del self.since[k]
            started = [s for s in own if s not in self.own] + [c for c in yt if c not in self.yt]
            ended = [s for s in self.own if s not in own] + [c for c in self.yt if c not in yt]
            self.own, self.yt, self.watching = own, yt, watching
        for s in started:
            self.log("live: %s is live (%s)" % (self.who(s), "this server" if s in own else "YouTube"))
        for s in ended:
            self.log("live: %s is no longer live" % self.who(s))

    def who(self, key):
        """the account name of a stream id or channel (for the log)"""
        try:
            db = sqlite3.connect("file:%s?mode=ro" % urllib.parse.quote(self.db_path), uri=True)
            try:
                row = db.execute("SELECT name FROM players WHERE stream_id = ? OR yt_channel = ?", (key, key)).fetchone()
            finally:
                db.close()
            return row[0] if row else key
        except sqlite3.Error:
            return key

    def online_channels(self):
        """the YouTube channels of the accounts online in the lobby now"""
        ids = [bytes(x) for x in self.online()]
        if not ids:
            return []
        db = sqlite3.connect("file:%s?mode=ro" % urllib.parse.quote(self.db_path), uri=True)
        try:
            out = []
            for i in range(0, len(ids), 200):
                part = ids[i:i + 200]
                out += [r[0] for r in db.execute("SELECT yt_channel FROM players WHERE yt_channel IS NOT NULL AND banned = 0 AND id IN (%s)"
                                                 % ",".join("?" * len(part)), part)]
            return sorted(set(out))
        finally:
            db.close()


def accounts_live(db_path, own, yt):
    """{account id: {"name", "stream_id", "yt"}} of the accounts with a stream live now (own: stream ids, yt: channels)"""
    if not own and not yt:
        return {}
    db = sqlite3.connect("file:%s?mode=ro" % urllib.parse.quote(db_path), uri=True)
    try:
        out = {}
        sids, chans = list(own), list(yt)
        q = "SELECT id, name, stream_id, yt_channel FROM players WHERE banned = 0 AND (stream_id IN (%s) OR yt_channel IN (%s))" % (
            ",".join("?" * len(sids)) or "NULL", ",".join("?" * len(chans)) or "NULL")
        for pid, name, sid, ch in db.execute(q, sids + chans):
            out[bytes(pid)] = {"name": name, "stream_id": sid if sid in own else None, "yt": ch if ch in yt else None}
        return out
    finally:
        db.close()


def today_record(db_path, name, now):
    """(wins, losses) of the account called name in counted games since the start of today"""
    db = sqlite3.connect("file:%s?mode=ro" % urllib.parse.quote(db_path), uri=True)
    try:
        row = db.execute("SELECT id FROM players WHERE name = ?", (name,)).fetchone()
        if row is None:
            return 0, 0
        w = l = 0
        for p1, winner in db.execute("SELECT p1, winner FROM games WHERE at >= ? AND state IN ('ok', 'left') AND winner IS NOT NULL AND (p1 = ? OR p2 = ?)",
                                     (day_start(now), row[0], row[0])):
            if (winner == 0) == (bytes(p1) == bytes(row[0])):
                w += 1
            else:
                l += 1
        return w, l
    finally:
        db.close()


def games_today(db_path, now):
    db = sqlite3.connect("file:%s?mode=ro" % urllib.parse.quote(db_path), uri=True)
    try:
        return db.execute("SELECT COUNT(*) FROM games WHERE at >= ? AND state IN ('ok', 'left', 'review', 'draw')", (day_start(now),)).fetchone()[0]
    finally:
        db.close()


# ---- the pages. LIVE_PAGE takes the ladder page's style and rank pictures (ssbu_lobby.py puts them in: /*CSS*/,
# /*RANK_JS*/) and the tournament page's account-code login (/*LOGIN_JS*/).
LIVE_PAGE = r"""<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="referrer" content="strict-origin-when-cross-origin">
<title>SSBU en vivo</title>
<style>
/*CSS*/
.nav { position: absolute; top: 12px; left: 16px; display: flex; gap: 6px; }
.nav a { color: #fff; text-decoration: none; font-size: 13px; font-weight: 700; padding: 3px 11px; border-radius: 999px; border: 1px solid rgba(255,255,255,.35); opacity: .8; }
.nav a.on, .nav a:hover { background: rgba(255,255,255,.25); opacity: 1; }
.hero { padding: 18px 16px 16px; margin-bottom: 8px; } .hero h1 { font-size: clamp(24px, 5vw, 32px); } .hero .stats { margin-top: 10px; }
.feat { background: var(--card); border: 1px solid var(--line); border-radius: 16px; overflow: hidden; box-shadow: var(--shadow); }
.feat .vid { position: relative; aspect-ratio: 16 / 9; background: #000; }
.feat .vid iframe { position: absolute; inset: 0; width: 100%; height: 100%; border: 0; }
.feat .vid .fsb { position: absolute; top: 8px; right: 8px; z-index: 2; border: 0; border-radius: 8px; background: rgba(0,0,0,.55); color: #fff; font-size: 13px; font-weight: 700; padding: 6px 10px; cursor: pointer; }
.feat .vid.fs { position: fixed; inset: 0; z-index: 1000; aspect-ratio: auto; width: 100vw; height: 100vh; height: 100dvh; }
body.fsOn { overflow: hidden; }
.feat .vid .tags { position: absolute; top: 10px; left: 10px; display: flex; gap: 6px; pointer-events: none; z-index: 1; }
.fbar { display: grid; grid-template-columns: minmax(0, 1fr) auto minmax(0, 1fr); align-items: center; gap: 12px; padding: 12px 18px; }
.fbar .p { display: flex; align-items: center; gap: 9px; min-width: 0; } .fbar .p.r { flex-direction: row-reverse; text-align: right; }
.fbar .p b { font-size: 16.5px; }
.fbar .sc { font-size: 26px; font-weight: 800; font-variant-numeric: tabular-nums; text-align: center; line-height: 1.1; }
.fbar .sc small { display: block; font-size: 11px; color: var(--muted); font-weight: 600; }
.thumbs { display: grid; grid-template-columns: repeat(auto-fill, minmax(210px, 1fr)); gap: 10px; margin-top: 12px; }
.th { display: flex; flex-direction: column; gap: 7px; text-align: left; background: var(--card); color: var(--fg); border: 1px solid var(--line); border-radius: 12px;
      padding: 10px 12px; font: inherit; cursor: pointer; box-shadow: var(--shadow); }
.th:hover { border-color: color-mix(in srgb, var(--loss) 55%, var(--line)); }
.th.on { border-color: var(--loss); box-shadow: 0 0 0 1px var(--loss), var(--shadow); }
.th .top { display: flex; justify-content: space-between; align-items: center; gap: 6px; }
.th .who { display: flex; align-items: center; gap: 8px; min-width: 0; } .th .who b { font-size: 14px; }
.th .vs { font-size: 12.5px; color: var(--muted); }
.pn { min-width: 0; } .pn b { display: block; color: var(--fg); overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.pn small { display: block; color: var(--muted); font-size: 12.5px; }
.tag { display: inline-flex; align-items: center; gap: 5px; border-radius: 999px; padding: 2px 10px; font-size: 12px; font-weight: 700; color: #fff; }
.tag.yt { background: #e62117; } .tag.own { background: var(--accent); } .tag.on { background: var(--loss); }
.tag.eye { background: rgba(0,0,0,.55); border: 1px solid rgba(255,255,255,.35); }
.tag.on::before { content: ""; width: 7px; height: 7px; border-radius: 50%; background: #fff; animation: blink 1.4s infinite; }
@keyframes blink { 50% { opacity: .25; } }
.fights { display: flex; flex-direction: column; gap: 8px; }
.fight { display: grid; grid-template-columns: minmax(0, 1fr) auto minmax(0, 1fr); align-items: center; gap: 12px; background: var(--card); border: 1px solid var(--line);
         border-radius: 12px; padding: 10px 14px; box-shadow: var(--shadow); }
.fight .side { display: flex; align-items: center; gap: 9px; min-width: 0; } .fight .side.r { flex-direction: row-reverse; text-align: right; }
.fight .side .pn { text-align: inherit; }
.fight .sc { font-size: 22px; font-weight: 800; font-variant-numeric: tabular-nums; text-align: center; } .fight .sc small { display: block; font-size: 11px; color: var(--muted); font-weight: 600; }
.steps { margin: 6px 0 0; padding-left: 22px; } .steps li { margin: 6px 0; }
.kv { display: grid; grid-template-columns: max-content minmax(0, 1fr) auto; gap: 6px 10px; align-items: center; margin: 8px 0; }
.kv code { display: block; overflow-x: auto; white-space: nowrap; background: var(--card2); border: 1px solid var(--line); border-radius: 8px; padding: 5px 8px; font: 13px ui-monospace, Consolas, monospace; }
.kv .k { color: var(--muted); font-size: 13px; }
.tabs { display: flex; gap: 6px; margin: 12px 0 4px; flex-wrap: wrap; } .tabs button.on { background: var(--accent); color: #fff; border-color: var(--accent); }
.note { font-size: 13.5px; color: var(--muted); }
.warn { background: color-mix(in srgb, var(--accent2) 14%, var(--card)); border: 1px solid color-mix(in srgb, var(--accent2) 45%, var(--line)); border-radius: 10px; padding: 8px 12px; font-size: 13.5px; margin: 8px 0; }
#me .card { margin-top: 10px; }
</style></head><body><main>
<header class="hero"><nav class="nav"><a href="ladder" data-i="navLadder"></a><a href="live" class="on" data-i="navLive"></a></nav>
<div class="lang" role="group" aria-label="Idioma / Language"><button data-lang="es">ES</button><button data-lang="en">EN</button></div>
<h1>&#128308; <span data-i="title"></span></h1><p data-i="sub"></p><div class="stats" id="hstats"></div></header>
<h2 data-i="liveNow"></h2>
<div id="streams"></div>
<h2 data-i="fighting"></h2>
<div class="fights" id="fights"></div>
<h2 data-i="latest"></h2>
<div class="sets" id="gs"></div>
<h2 data-i="streamT"></h2>
<div class="card"><p data-i="streamIntro" style="margin-top:0"></p><div id="me"></div></div>
</main><script>
const esc = s => String(s == null ? "" : s).replace(/[&<>"']/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
const TX = {
  es: {
    title: "En vivo", sub: "Las peleas que se están jugando ahora y los directos de los jugadores.", navLadder: "Ranking", navLive: "En vivo",
    liveNow: "Transmitiendo ahora", fighting: "Peleando ahora", latest: "Últimos games", streamT: "Transmite tus partidas",
    stats: (f, s, g) => "<span class=stat><b>" + f + "</b> peleando</span><span class=stat><b>" + s + "</b> en vivo</span><span class=stat><b>" + g + "</b> games hoy</span>",
    noStreams: "Nadie está transmitiendo ahora. Abajo explicamos cómo transmitir tus partidas.",
    noFights: "Nadie está peleando ahora.", noGames: "Todavía no hay games esta temporada.",
    play: "Ver la transmisión", session: "esta sesión", vs: "vs", on: "EN VIVO", yt: "YouTube", own: "Servidor SSBU", fightingVs: "peleando contra",
    notFighting: "en línea", offGame: "no está en el juego",
    streamIntro: "Puedes transmitir en <b>YouTube</b> (como siempre, y aquí aparece tu directo solo) o <b>en nuestro servidor</b> (casi sin retraso, sin cuenta en ninguna plataforma; aguanta pocos espectadores a la vez). Para cualquiera de los dos, primero entra con tu código de cuenta.",
    loginH: "Entrar con tu código de cuenta", loginP: "En el juego: <b>F1 &gt; Online &gt; Account code &gt; Copy</b> (actualiza el juego si no lo ves), y pégalo aquí. " +
      "¿No puedes actualizar? Abre con el Bloc de notas <b>C:\\ssbu\\build\\config\\graphics.ini</b> y pega aquí las líneas <b>ladder_id = ...</b> y <b>ladder_key = ...</b>. " +
      "<b>Nada de esto se envía:</b> el navegador solo firma una prueba con tu clave. No se lo pases a nadie: es tu cuenta.",
    enter: "Entrar", badCode: "No encontré tu cuenta en lo que pegaste: tienen que estar las dos líneas, ladder_id = ... y ladder_key = ... (o un código SSBU-...).", logout: "salir", hello: "Conectado como",
    tabYt: "YouTube", tabOwn: "Nuestro servidor (OBS)", tabOverlay: "Overlay para OBS",
    ytNow: "Tu canal:", ytNone: "Todavía no tienes un canal de YouTube puesto.",
    ytSteps: "<li>Pega el enlace de tu canal de YouTube (por ejemplo <code>https://www.youtube.com/@TuCanal</code>) y dale a <b>Guardar</b>.</li>" +
      "<li>Transmite en YouTube como siempre (OBS, Streamlabs o YouTube Studio). El directo tiene que ser <b>público</b>.</li>" +
      "<li>Abre el juego y conéctate en línea. Mientras estés en línea y en vivo, tu directo aparece en esta página solo (tarda hasta 1 minuto).</li>",
    ytPh: "https://www.youtube.com/@TuCanal", save: "Guardar", remove: "Quitar", saved: "Guardado.",
    yt_bad: "Ese no es un enlace de un canal de YouTube. Copia el enlace de tu canal (youtube.com/@TuCanal).",
    yt_none: "No encontré ese canal en YouTube. Revisa el enlace.",
    ownSteps: "<li>Instala <b>OBS Studio 30 o más nuevo</b> (gratis: obsproject.com) y arma tu escena con la ventana del juego (Captura de juego o de ventana).</li>" +
      "<li>En OBS: <b>Ajustes &gt; Emisión</b>. En <b>Servicio</b> elige <b>WHIP</b>.</li>" +
      "<li>Copia el <b>Servidor</b> y el <b>Bearer Token</b> de abajo en esos dos campos y dale a <b>Aceptar</b>.</li>" +
      "<li>En <b>Ajustes &gt; Salida</b> (modo Sencillo): <b>Tasa de bits de video 3000–4500 Kbps</b>. En <b>Ajustes &gt; Video</b>: resolución de salida <b>1280x720</b>, <b>60</b> (o 30) FPS.</li>" +
      "<li>Dale a <b>Iniciar transmisión</b>. Tu partida aparece arriba en esta página en unos segundos.</li>",
    watching: n => n === 1 ? "1 viendo" : n + " viendo", full: "Pantalla completa", exitFull: "Salir", server: "Servidor", token: "Bearer Token", copy: "Copiar", copied: "Copiado",
    keyWarn: "El Bearer Token es secreto: con él cualquiera podría transmitir con tu nombre. Si se lo pasaste a alguien, dale a <b>Nueva clave</b> y pon la nueva en OBS.",
    newKey: "Nueva clave", newKeyOk: "Clave nueva lista. Cámbiala en OBS (Ajustes > Emisión > Bearer Token).",
    rtmpT: "¿Tu OBS es viejo y no tiene WHIP?", rtmpP: "Usa <b>Servicio: Personalizado</b>, este <b>Servidor</b> y deja la <b>Clave de retransmisión</b> vacía. Se ve con unos 5–10 segundos de retraso.",
    upWarn: "Transmitir usa internet de subida (unos 4–5 Mbps). Si tu internet es lento, puede darte lag en la pelea: baja la tasa de bits a 2500 o la resolución a 852x480.",
    ovSteps: "<li>En OBS, en tu escena: <b>+ &gt; Navegador</b> (Fuente de navegador).</li>" +
      "<li>En <b>URL</b> pega la dirección de abajo. Ancho <b>420</b>, alto <b>260</b>. Dale a Aceptar.</li>" +
      "<li>Acomódalo en una esquina. Muestra tu rango, tus puntos, cómo vas hoy, contra quién peleas y el marcador. Se actualiza solo.</li>",
    ovUrl: "URL", locale: "es",
    metals: ["Hierro", "Bronce", "Plata", "Oro", "Platino", "Diamante"], master: "Maestro", grand: "Gran Maestro", legend: "Leyenda", unranked: "Sin rango"
  },
  en: {
    title: "Live", sub: "The fights being played now and the players' streams.", navLadder: "Ranking", navLive: "Live",
    liveNow: "Streaming now", fighting: "Fighting now", latest: "Latest games", streamT: "Stream your games",
    stats: (f, s, g) => "<span class=stat><b>" + f + "</b> fighting</span><span class=stat><b>" + s + "</b> live</span><span class=stat><b>" + g + "</b> games today</span>",
    noStreams: "Nobody is streaming now. Below: how to stream your games.",
    noFights: "Nobody is fighting now.", noGames: "No games this season yet.",
    play: "Watch the stream", session: "this session", vs: "vs", on: "LIVE", yt: "YouTube", own: "SSBU server", fightingVs: "fighting",
    notFighting: "online", offGame: "not in the game",
    streamIntro: "You can stream on <b>YouTube</b> (as usual: your stream shows up here by itself) or <b>on our server</b> (almost no delay, no account anywhere; only a few viewers at a time). For either one, first log in with your account code.",
    loginH: "Log in with your account code", loginP: "In the game: <b>F1 &gt; Online &gt; Account code &gt; Copy</b> (update the game if it is not there), and paste it here. " +
      "Cannot update? Open <b>C:\\ssbu\\build\\config\\graphics.ini</b> with Notepad and paste here the lines <b>ladder_id = ...</b> and <b>ladder_key = ...</b>. " +
      "<b>None of it is sent:</b> the browser only signs a proof with your key. Never give it to anyone: it is your account.",
    enter: "Log in", badCode: "I could not find your account in what you pasted: both lines must be there, ladder_id = ... and ladder_key = ... (or an SSBU-... code).", logout: "log out", hello: "Logged in as",
    tabYt: "YouTube", tabOwn: "Our server (OBS)", tabOverlay: "OBS overlay",
    ytNow: "Your channel:", ytNone: "You have no YouTube channel set yet.",
    ytSteps: "<li>Paste the link of your YouTube channel (for example <code>https://www.youtube.com/@YourChannel</code>) and press <b>Save</b>.</li>" +
      "<li>Stream on YouTube as usual (OBS, Streamlabs or YouTube Studio). The stream must be <b>public</b>.</li>" +
      "<li>Open the game and go online. While you are online and live, your stream shows up on this page by itself (within a minute).</li>",
    ytPh: "https://www.youtube.com/@YourChannel", save: "Save", remove: "Remove", saved: "Saved.",
    yt_bad: "That is not a link to a YouTube channel. Copy your channel's link (youtube.com/@YourChannel).",
    yt_none: "I could not find that channel on YouTube. Check the link.",
    ownSteps: "<li>Install <b>OBS Studio 30 or newer</b> (free: obsproject.com) and make your scene with the game's window (Game or Window Capture).</li>" +
      "<li>In OBS: <b>Settings &gt; Stream</b>. For <b>Service</b> choose <b>WHIP</b>.</li>" +
      "<li>Copy the <b>Server</b> and the <b>Bearer Token</b> below into those two fields and press <b>OK</b>.</li>" +
      "<li>In <b>Settings &gt; Output</b> (Simple mode): <b>Video Bitrate 3000–4500 Kbps</b>. In <b>Settings &gt; Video</b>: output resolution <b>1280x720</b>, <b>60</b> (or 30) FPS.</li>" +
      "<li>Press <b>Start Streaming</b>. Your game shows up at the top of this page within seconds.</li>",
    watching: n => n === 1 ? "1 watching" : n + " watching", full: "Full screen", exitFull: "Close", server: "Server", token: "Bearer Token", copy: "Copy", copied: "Copied",
    keyWarn: "The Bearer Token is secret: with it anyone could stream under your name. If you gave it to someone, press <b>New key</b> and put the new one in OBS.",
    newKey: "New key", newKeyOk: "New key ready. Change it in OBS (Settings > Stream > Bearer Token).",
    rtmpT: "Is your OBS old, without WHIP?", rtmpP: "Use <b>Service: Custom</b>, this <b>Server</b> and leave the <b>Stream Key</b> empty. It shows with about 5–10 seconds of delay.",
    upWarn: "Streaming uses upload bandwidth (about 4–5 Mbps). On a slow connection it can lag your fight: lower the bitrate to 2500 or the resolution to 852x480.",
    ovSteps: "<li>In OBS, in your scene: <b>+ &gt; Browser</b> (Browser Source).</li>" +
      "<li>Paste the address below as the <b>URL</b>. Width <b>420</b>, height <b>260</b>. Press OK.</li>" +
      "<li>Put it in a corner. It shows your rank, your points, how today is going, who you fight and the score. It updates by itself.</li>",
    ovUrl: "URL", locale: "en",
    metals: ["Iron", "Bronze", "Silver", "Gold", "Platinum", "Diamond"], master: "Master", grand: "Grandmaster", legend: "Legend", unranked: "Unranked"
  }
};
let LANG = "";
try { LANG = localStorage.getItem("ssbu_lang") || ""; } catch (e) {}
if (!TX[LANG]) LANG = /^es\b/i.test(navigator.language || "") ? "es" : "en";
const T = TX[LANG];
document.documentElement.lang = LANG;
document.title = "SSBU · " + T.title;
document.querySelectorAll("[data-i]").forEach(x => { x.innerHTML = T[x.dataset.i]; });
document.querySelectorAll(".lang button").forEach(b => {
  b.classList.toggle("on", b.dataset.lang === LANG);
  b.onclick = () => { if (b.dataset.lang === LANG) return; try { localStorage.setItem("ssbu_lang", b.dataset.lang); } catch (e) {} location.reload(); };
});
/*RANK_JS*/
const when = t => t ? new Date(t * 1000).toLocaleString(T.locale, {day: "numeric", month: "short", hour: "2-digit", minute: "2-digit"}) : "";
const HOST = location.hostname;
// (2026-12-05) over https (the server's proxy) the video comes through it too: /webrtc/ and /hls/; plain http: :8889 / :8888
const SECURE = location.protocol === "https:";
const VIDEO = proto => SECURE ? location.origin + (proto === "webrtc" ? "/webrtc/" : "/hls/") : "http://" + HOST + (proto === "webrtc" ? ":8889/" : ":8888/");
// the address of a stream: this server's video (WebRTC page, HLS page) or YouTube's player
function src(s) {
  if (s.kind === "youtube") return "https://www.youtube-nocookie.com/embed/" + encodeURIComponent(s.video) + "?autoplay=1&mute=1&playsinline=1";
  return VIDEO(s.proto) + encodeURIComponent(s.stream_id) + "/?muted=true&autoplay=true&controls=true";
}
const frame = s => "<iframe src='" + esc(src(s)) + "' allow='autoplay; encrypted-media; picture-in-picture; fullscreen' referrerpolicy='strict-origin-when-cross-origin' allowfullscreen webkitallowfullscreen scrolling=no></iframe>";
const pl = (name, rank, rating) => emblem(rank >= 2 ? rank : 1, 30) + "<span class=pn><b>" + esc(name) + "</b><small>" + esc(rank >= 2 ? rankName(rank) : T.unranked) + (rating ? " · " + rating : "") + "</small></span>";
let featKey = "", featSrc = "";
const watch = s => s.viewers == null ? "" : "<span class='tag eye' title='" + esc(T.watching(s.viewers)) + "'>&#128065; " + s.viewers + "</span>";
const tags = s => "<span class='tag " + (s.kind === "youtube" ? "yt" : "own") + "'>" + (s.kind === "youtube" ? T.yt : T.own) + "</span><span class='tag on'>" + T.on + "</span>" + watch(s);
function featBar(s) {
  const me = "<span class=p>" + pl(s.name, s.rank, s.rating) + "</span>";
  if (!s.vs) return me + "<span class=sc><small>" + (s.online ? T.notFighting : T.offGame) + "</small></span><span></span>";
  return me + "<span class=sc>" + (s.score ? s.score.join(" – ") : "vs") + "<small>" + (s.score ? T.session : "") + "</small></span>" +
    "<span class='p r'><span class=pn><b>" + esc(s.vs) + "</b></span></span>";
}
function showStreams(list) {
  const box = document.getElementById("streams");
  if (!list.length) { box.innerHTML = "<div class=empty>" + T.noStreams + "</div>"; featKey = featSrc = ""; return; }
  if (!list.some(s => s.key === featKey)) featKey = list[0].key;
  const f = list.find(s => s.key === featKey);
  if (!box.querySelector(".feat")) box.innerHTML = "<div class=feat><div class=vid><div class=tags></div><button class=fsb>&#x26F6; " + T.full + "</button></div><div class=fbar></div></div><div class=thumbs></div>";
  if (!box.dataset.fs) { box.dataset.fs = 1; box.addEventListener("click", e => { if (e.target.closest(".fsb")) fullScreen(box.querySelector(".feat .vid")); }); }
  const vid = box.querySelector(".feat .vid");
  if (featSrc !== src(f)) {               // (only when another stream comes here: the playing one is never reloaded)
    featSrc = src(f);
    const old = vid.querySelector("iframe"); if (old) old.remove();
    vid.insertAdjacentHTML("beforeend", frame(f));
  }
  vid.querySelector(".tags").innerHTML = tags(f);
  box.querySelector(".fbar").innerHTML = featBar(f);
  const th = box.querySelector(".thumbs");
  th.innerHTML = list.length < 2 ? "" : list.map(s => "<button class='th" + (s.key === featKey ? " on" : "") + "' data-k='" + esc(s.key) + "'>" +
    "<span class=top>" + "<span class=who>" + emblem(s.rank >= 2 ? s.rank : 1, 24) + "<b>" + esc(s.name) + "</b></span><span class='tag " + (s.kind === "youtube" ? "yt" : "own") + "'>" + (s.kind === "youtube" ? "YT" : "SSBU") + "</span></span>" +
    (s.viewers == null ? "" : "<span class=vs>&#128065; " + esc(T.watching(s.viewers)) + "</span>") +
    "<span class=vs>" + (s.vs ? T.fightingVs + " <b>" + esc(s.vs) + "</b>" + (s.score ? " · " + s.score.join("–") : "") : (s.online ? T.notFighting : T.offGame)) + "</span></button>").join("");
  th.querySelectorAll(".th").forEach(b => b.onclick = () => { featKey = b.dataset.k; showStreams(lastStreams); box.scrollIntoView({behavior: "smooth", block: "start"}); });
}
let lastStreams = [];
// full screen: the browser's own where it has it (computers, Android: then turned sideways), else (iPhone) the player over the whole page
function fullScreen(v) {
  const b = v.querySelector(".fsb");
  if (document.fullscreenElement || document.webkitFullscreenElement) { (document.exitFullscreen || document.webkitExitFullscreen).call(document); return; }
  if (v.classList.contains("fs")) { v.classList.remove("fs"); document.body.classList.remove("fsOn"); b.innerHTML = "&#x26F6; " + T.full; return; }
  const go = v.requestFullscreen || v.webkitRequestFullscreen;
  if (go) {
    Promise.resolve(go.call(v)).then(() => { try { screen.orientation.lock("landscape").catch(() => {}); } catch (e) {} })
      .catch(() => { v.classList.add("fs"); document.body.classList.add("fsOn"); b.innerHTML = "&#x2715; " + T.exitFull; });
  } else { v.classList.add("fs"); document.body.classList.add("fsOn"); b.innerHTML = "&#x2715; " + T.exitFull; }
}
async function refresh() {
  try {
    const o = await (await fetch("live.json")).json();
    document.getElementById("hstats").innerHTML = T.stats(o.fights.length * 2, o.streams.length, o.games_today);
    lastStreams = o.streams; showStreams(o.streams);
    document.getElementById("fights").innerHTML = o.fights.map(f =>
      "<div class=fight><div class=side>" + pl(f.a.name, f.a.rank, f.a.rating) + (f.a.live ? " <span class='tag on'>" + T.on + "</span>" : "") + "</div>" +
      "<div class=sc>" + f.a.wins + " – " + f.b.wins + "<small>" + T.session + "</small></div>" +
      "<div class='side r'>" + pl(f.b.name, f.b.rank, f.b.rating) + (f.b.live ? " <span class='tag on'>" + T.on + "</span>" : "") + "</div></div>").join("") ||
      "<div class=empty>" + T.noFights + "</div>";
    const side = (g, i) => "<b class=" + (g.winner === i ? "w" : "") + ">" + esc(g.players[i]) + "</b>" +
      (g.delta ? " <span class=" + (g.delta[i] >= 0 ? "w" : "l") + ">" + (g.delta[i] >= 0 ? "+" : "") + g.delta[i] + "</span>" : "");
    document.getElementById("gs").innerHTML = o.recent.map(g => "<div class=set><span>" + side(g, 0) + " <span class=rd>vs</span> " + side(g, 1) +
      " <span class=rd>" + when(g.at) + "</span></span><b>" + (g.stocks || []).join(" - ") + "</b></div>").join("") || "<div class=empty>" + T.noGames + "</div>";
  } catch (e) {}
}
refresh(); setInterval(refresh, 10000);
// ---- the player's own settings (logged in with the account code, as on the tournament pages)
/*LOGIN_JS*/
const hex = b => b.map(x => x.toString(16).padStart(2, "0")).join("");
let tok = ""; try { tok = localStorage.getItem("ssbu_org_token") || ""; } catch (e) {}
let tab = "yt", info = null, note = "", noteOk = true;
async function api(path, args) {
  const r = await fetch("api/" + path, {method: "POST", headers: {"Content-Type": "application/json", "Authorization": "Bearer " + tok}, body: JSON.stringify(args || {})});
  return r.json();
}
// the account: an account code (SSBU-..., F1 > Online > Account code on games that have it) or graphics.ini's two lines
// (ladder_id = 32 hex digits, ladder_key = 64): id (16 bytes) + key (32 bytes), or null. Read here only: never sent.
function account(text) {
  const b = codeBytes(text.trim()); if (b) return b;
  const i = /ladder_id\s*=\s*([0-9a-fA-F]{32})\b/.exec(text), k = /ladder_key\s*=\s*([0-9a-fA-F]{64})\b/.exec(text);
  if (!i || !k) return null;
  return (i[1] + k[1]).match(/../g).map(x => parseInt(x, 16));
}
async function login() {
  const b = account(document.getElementById("code").value), m = document.getElementById("lmsg");
  if (!b) { m.textContent = T.badCode; return; }
  const n = await api("nonce", {}); if (n.error) { m.textContent = n.error; return; }
  const r = await api("login", {id: hex(b.slice(0, 16)), nonce: n.nonce, proof: hex(hmac256(b.slice(16, 48), Array.from(new TextEncoder().encode(n.nonce))))});
  if (r.error) { m.textContent = r.error; return; }
  tok = r.token; try { localStorage.setItem("ssbu_org_token", tok); } catch (e) {}
  load();
}
async function load() {
  if (tok) { const r = await api("stream/me", {}); if (r.error) { tok = ""; try { localStorage.removeItem("ssbu_org_token"); } catch (e) {} info = null; } else info = r; }
  draw();
}
function copyBtn(id) { return "<button data-copy=" + id + ">" + T.copy + "</button>"; }
function draw() {
  const el = document.getElementById("me");
  if (!info) {
    el.innerHTML = "<b>" + T.loginH + "</b><p class=note>" + T.loginP + "</p><textarea id=code rows=3 style='width:100%;font:13px ui-monospace,Consolas,monospace' placeholder='ladder_id = ...&#10;ladder_key = ...'></textarea>" +
      "<p><button id=lb>" + T.enter + "</button></p><p class='msg err' id=lmsg></p>";
    document.getElementById("lb").onclick = login; return;
  }
  const whip = VIDEO("webrtc") + info.stream_id + "/whip", rtmp = "rtmp://" + HOST + "/" + info.stream_id + "?key=" + info.stream_key;
  const ov = location.protocol + "//" + location.host + "/overlay/" + encodeURIComponent(info.name) + (LANG === "en" ? "?lang=en" : "");
  let body = "";
  if (tab === "yt") {
    body = "<p>" + (info.youtube ? T.ytNow + " <b>" + esc(info.yt_title || info.youtube) + "</b> <a href='https://www.youtube.com/channel/" + esc(info.youtube) + "' target=_blank rel=noopener>&#8599;</a>" : T.ytNone) + "</p>" +
      "<ol class=steps>" + T.ytSteps + "</ol><p><input id=yt style='width:min(100%,420px)' placeholder='" + T.ytPh + "' value='" + esc(info.youtube ? "https://www.youtube.com/channel/" + info.youtube : "") + "'> " +
      "<button id=yts>" + T.save + "</button>" + (info.youtube ? " <button id=ytr>" + T.remove + "</button>" : "") + "</p>";
  } else if (tab === "own") {
    body = "<ol class=steps>" + T.ownSteps + "</ol><div class=kv><span class=k>" + T.server + "</span><code id=c1>" + esc(whip) + "</code>" + copyBtn("c1") +
      "<span class=k>" + T.token + "</span><code id=c2>" + esc(info.stream_key) + "</code>" + copyBtn("c2") + "</div>" +
      "<p class=warn>" + T.upWarn + "</p><p class=note>" + T.keyWarn + " <button id=nk>" + T.newKey + "</button></p>" +
      "<details><summary class=note>" + T.rtmpT + "</summary><p class=note>" + T.rtmpP + "</p><div class=kv><span class=k>" + T.server + "</span><code id=c3>" + esc(rtmp) + "</code>" + copyBtn("c3") + "</div></details>";
  } else {
    body = "<ol class=steps>" + T.ovSteps + "</ol><div class=kv><span class=k>" + T.ovUrl + "</span><code id=c4>" + esc(ov) + "</code>" + copyBtn("c4") + "</div>";
  }
  el.innerHTML = "<p class=note>" + T.hello + " <b>" + esc(info.name) + "</b> · <a href='#' id=lo>" + T.logout + "</a></p>" +
    "<div class=tabs><button data-t=yt>" + T.tabYt + "</button><button data-t=own>" + T.tabOwn + "</button><button data-t=ov>" + T.tabOverlay + "</button></div>" +
    (note ? "<p class='msg " + (noteOk ? "ok" : "err") + "'>" + esc(note) + "</p>" : "") + body;
  el.querySelectorAll(".tabs button").forEach(b => { b.classList.toggle("on", b.dataset.t === tab); b.onclick = () => { tab = b.dataset.t; note = ""; draw(); }; });
  el.querySelectorAll("button[data-copy]").forEach(b => b.onclick = async () => {
    const t = document.getElementById(b.dataset.copy).textContent;
    try { await navigator.clipboard.writeText(t); } catch (e) { const r = document.createRange(); r.selectNodeContents(document.getElementById(b.dataset.copy)); getSelection().removeAllRanges(); getSelection().addRange(r); document.execCommand("copy"); }
    b.textContent = T.copied; setTimeout(() => { b.textContent = T.copy; }, 1500);
  });
  document.getElementById("lo").onclick = e => { e.preventDefault(); tok = ""; info = null; try { localStorage.removeItem("ssbu_org_token"); } catch (x) {} draw(); };
  const yts = document.getElementById("yts"); if (yts) yts.onclick = () => setYt(document.getElementById("yt").value);
  const ytr = document.getElementById("ytr"); if (ytr) ytr.onclick = () => setYt("");
  const nk = document.getElementById("nk"); if (nk) nk.onclick = async () => { const r = await api("stream/key", {}); if (!r.error) { info = r; note = T.newKeyOk; noteOk = true; } else { note = r.error; noteOk = false; } draw(); };
}
async function setYt(v) {
  const r = await api("stream/youtube", {channel: v});
  if (r.error) { note = T[r.error] || r.error; noteOk = false; } else { info = r; note = T.saved; noteOk = true; }
  draw();
}
load();
</script></body></html>
"""

OVERLAY_PAGE = r"""<!doctype html>
<html><head><meta charset="utf-8"><title>SSBU overlay</title>
<style>
html, body { margin: 0; background: transparent; overflow: hidden; }
body { font: 15px/1.35 system-ui, -apple-system, "Segoe UI", sans-serif; color: #fff; }
.box { width: 400px; margin: 10px; background: rgba(14, 14, 16, .82); border-radius: 14px; padding: 12px 14px; box-shadow: 0 6px 20px rgba(0,0,0,.45);
       border-left: 5px solid var(--rc, #d9480f); }
.top { display: flex; align-items: center; gap: 12px; }
.top img { width: 58px; height: 58px; object-fit: contain; filter: drop-shadow(0 1px 2px rgba(0,0,0,.6)); }
.nm { font-size: 19px; font-weight: 800; } .rk { font-size: 13px; opacity: .8; }
.rt { margin-left: auto; text-align: right; } .rt b { font-size: 26px; font-weight: 800; font-variant-numeric: tabular-nums; display: block; line-height: 1; }
.rt span { font-size: 12px; opacity: .75; }
.vs { margin-top: 10px; display: flex; justify-content: space-between; align-items: center; background: rgba(255,255,255,.08); border-radius: 9px; padding: 6px 10px; }
.vs b { font-size: 20px; font-variant-numeric: tabular-nums; } .vs small { opacity: .75; }
.today { margin-top: 8px; font-size: 13px; opacity: .9; } .w { color: #51cf66; } .l { color: #ff6b6b; }
.games { margin-top: 6px; display: flex; flex-direction: column; gap: 2px; font-size: 12.5px; }
.games div { display: flex; justify-content: space-between; gap: 8px; } .games span.o { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
</style></head><body><div class="box" id="b" hidden></div><script>
const L = /[?&]lang=en\b/.test(location.search) ? "en" : "es";
const T = {es: {today: "Hoy", vs: "vs", session: "sesión", unranked: "Sin rango", metals: ["Hierro", "Bronce", "Plata", "Oro", "Platino", "Diamante"], master: "Maestro", grand: "Gran Maestro", legend: "Leyenda", w: "G", l: "P"},
           en: {today: "Today", vs: "vs", session: "session", unranked: "Unranked", metals: ["Iron", "Bronze", "Silver", "Gold", "Platinum", "Diamond"], master: "Master", grand: "Grandmaster", legend: "Legend", w: "W", l: "L"}}[L];
const esc = s => String(s == null ? "" : s).replace(/[&<>"']/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
const METAL = [["#6b6f76", "iron"], ["#9a5a2c", "bronze"], ["#8d98a5", "silver"], ["#b8860b", "gold"], ["#2a9d8f", "platinum"], ["#3b6fd8", "diamond"]];
function rankName(c) { if (c === 22) return T.legend; if (c === 21) return T.grand; if (c === 20) return T.master; if (c >= 2 && c <= 19) { const i = c - 2; return T.metals[Math.floor(i / 3)] + " " + ["III", "II", "I"][i % 3]; } return T.unranked; }
function rankFile(c) { if (c === 22) return "legend"; if (c === 21) return "grandmaster"; if (c === 20) return "master"; if (c >= 2 && c <= 19) { const i = c - 2; return METAL[Math.floor(i / 3)][1] + "-" + ["iii", "ii", "i"][i % 3]; } return "unranked"; }
function rankColor(c) { if (c === 22) return "#d4a72c"; if (c === 21) return "#9c36b5"; if (c === 20) return "#7048e8"; if (c >= 2 && c <= 19) return METAL[Math.floor((c - 2) / 3)][0]; return "#8a8a85"; }
const name = decodeURIComponent(location.pathname.split("/").pop());
async function tick() {
  try {
    const r = await fetch("../overlay/" + encodeURIComponent(name) + ".json"); if (!r.ok) return;
    const o = await r.json(), b = document.getElementById("b");
    b.style.setProperty("--rc", rankColor(o.rank));
    b.innerHTML = "<div class=top><img src='../ranks/" + rankFile(o.rank) + ".png' alt=''><div><div class=nm>" + esc(o.name) + "</div><div class=rk>" + esc(rankName(o.rank)) + "</div></div>" +
      "<div class=rt><b>" + (o.rank >= 2 ? o.rating : "–") + "</b><span>rating</span></div></div>" +
      (o.vs ? "<div class=vs><span>" + T.vs + " <b style='font-size:15px'>" + esc(o.vs.name) + "</b> <small>" + esc(rankName(o.vs.rank)) + (o.vs.rating ? " · " + o.vs.rating : "") + "</small></span><span><b>" + o.vs.score[0] + "–" + o.vs.score[1] + "</b> <small>" + T.session + "</small></span></div>" : "") +
      "<div class=today>" + T.today + ": <b class=w>" + o.today[0] + T.w + "</b> <b class=l>" + o.today[1] + T.l + "</b></div>" +
      "<div class=games>" + o.recent.map(g => "<div><span class=o><b class=" + (g.won ? "w" : "l") + ">" + (g.won ? T.w : T.l) + "</b> " + esc(g.opponent) + "</span><span class=" + (g.delta >= 0 ? "w" : "l") + ">" + (g.delta >= 0 ? "+" : "") + g.delta + "</span></div>").join("") + "</div>";
    b.hidden = false;
  } catch (e) {}
}
tick(); setInterval(tick, 4000);
</script></body></html>
"""
