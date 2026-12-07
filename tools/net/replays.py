"""Replays (2026-12-05, owner: every online fight of everyone kept, a Replays screen in the Ranked Room; plan/replays.md).

The games upload their .ssbr files (runtime/rollback/services/replay.h: a 512-byte head, the match, both players' final
pads, checksums) through run.py: POST /api/replay with the gzip of the file. Both fighters upload the same match: the
first one is kept (the seed is unique). Kept as <dir>/<yyyymm>/<id>.ssbr.gz with a row in <dir>/replays.db; the ladder's
games row of the same seed, when there is one, gives the accounts' names.

    store = ReplayStore("/var/lib/ssbu-lobby/replays", ladder_db="/var/lib/ssbu-lobby/ladder.db")
    rid, new = store.add(gzip_bytes, "203.0.113.5")      # ReplayError: refused (the reason in its text)
    store.list(before=0, q="", n=50) -> [dict]           store.tsv(rows) -> str (the game's list.tsv)
    store.path(rid) -> the .ssbr.gz file or None

No game content in this file. SPDX-License-Identifier: GPL-3.0-or-later"""
import gzip
import os
import sqlite3
import struct
import threading
import time
import zlib

MAGIC = b"SSBR"
HEAD = 512
MAX_GZ = 1024 * 1024                     # an upload (gzip): a 30-minute fight is ~4 MB raw, far less packed
MAX_RAW = 6 * 1024 * 1024
PAD = 16                                 # sizeof RbPad
HEAD_FMT = "<4sHHIIQIQBBBBbbBBHHIIIIQQBB6sQ32s32s32s"
SCHEMA = """
CREATE TABLE IF NOT EXISTS replays (
    id INTEGER PRIMARY KEY, seed INTEGER NOT NULL UNIQUE, match_id INTEGER NOT NULL, created REAL NOT NULL,
    uploaded REAL NOT NULL, kind INTEGER NOT NULL, name1 TEXT NOT NULL, name2 TEXT NOT NULL, chara1 INTEGER NOT NULL,
    chara2 INTEGER NOT NULL, colour1 INTEGER NOT NULL, colour2 INTEGER NOT NULL, stage INTEGER NOT NULL,
    winner INTEGER NOT NULL, stocks1 INTEGER NOT NULL, stocks2 INTEGER NOT NULL, dmg1 INTEGER NOT NULL, dmg2 INTEGER NOT NULL,
    frames INTEGER NOT NULL, build TEXT NOT NULL, bytes INTEGER NOT NULL, uploader TEXT NOT NULL, file TEXT NOT NULL);
CREATE INDEX IF NOT EXISTS replays_created ON replays (created);
"""


class ReplayError(Exception):
    pass


def _hash40(s):
    """the game's hash of a name: crc32 | length << 32"""
    b = s.encode()
    return (len(b) << 32) | zlib.crc32(b)


def _chara_key(k):
    """(2026-12-07) a fighter's internal name ("mario") -> the low 40 bits of its ui_chara id, None when none is given"""
    if not k or not k.replace("_", "").isalnum():
        return None
    if k == "ptrainer":                      # (the select panel: the match has the trainer who starts with Squirtle, as the game)
        k = "pzenigame"
    return _hash40("ui_chara_" + k) & 0xffffffffff


def _row_matches(r, qw, vw, fh, oh, sh, result):
    """(2026-12-07) the filters of ReplayStore.list on one row: a side s (the player) for which all of them hold"""
    if sh is not None and (r["stage"] & 0xffffffffff) != sh:
        return False
    names = [(r["name1"] or "").lower(), (r["name2"] or "").lower()]
    charas = [r["chara1"] & 0xffffffffff, r["chara2"] & 0xffffffffff]
    for s in (0, 1):
        o = 1 - s
        if any(w.lower() not in names[s] for w in qw) or any(w.lower() not in names[o] for w in vw):
            continue
        if (fh is not None and charas[s] != fh) or (oh is not None and charas[o] != oh):
            continue
        if (result == "won" and r["winner"] != s) or (result == "lost" and r["winner"] != o):
            continue
        return True
    return False


def _cstr(b):
    return b.split(b"\0", 1)[0].decode("utf-8", "replace")


def _clean(s):
    return "".join(c for c in s if c.isprintable() and c not in "\t\r\n")[:31]


def parse(raw):
    """the head of a .ssbr file as a dict; ReplayError when it is not a complete, sound one"""
    if len(raw) < HEAD or raw[:4] != MAGIC:
        raise ReplayError("not a replay file")
    f = struct.unpack_from(HEAD_FMT, raw, 0)
    (magic, version, head_size, match_size, pad_size, seed, match_id, created, kind, recorder, has_result, winner,
     st1, st2, rule_kind, stock, dmg1, dmg2, flags, f0, frames, nchecks, chara1, chara2, col1, col2, _pad, stage,
     n1, n2, build) = f
    if version != 1 or head_size != HEAD or pad_size != PAD or not 0 < match_size <= 4096:
        raise ReplayError("a replay of another version (%d)" % version)
    if not 60 <= frames <= 60 * 60 * 30 or nchecks > frames:
        raise ReplayError("a replay of %d frames" % frames)
    want = HEAD + match_size + frames * 2 * PAD + nchecks * 8
    if len(raw) != want:
        raise ReplayError("a replay of %d bytes, %d expected" % (len(raw), want))
    if not seed or (match_id != ((seed ^ (seed >> 32)) & 0xffffffff | 1)):
        raise ReplayError("a replay whose match id is not its seed's")
    return {"seed": seed, "match_id": match_id, "created": float(created), "kind": kind, "recorder": recorder,
            "winner": winner if has_result and winner in (0, 1) else -1, "stocks": (st1, st2) if has_result else (-1, -1),
            "dmg": (dmg1, dmg2) if has_result else (-1, -1), "frames": frames, "chara": (chara1, chara2), "colour": (col1, col2),
            "stage": stage, "names": (_clean(_cstr(n1)), _clean(_cstr(n2))), "build": _clean(_cstr(build)), "rule_kind": rule_kind,
            "stock": stock}


def _signed(v):
    return v - (1 << 64) if v >= 1 << 63 else v


class ReplayStore:
    def __init__(self, folder, ladder_db=None):
        self.dir, self.ladder_db = folder, ladder_db
        os.makedirs(folder, exist_ok=True)
        self.db_path = os.path.join(folder, "replays.db")
        self.lock = threading.Lock()
        with self._db() as db:
            db.executescript(SCHEMA)
            # (2026-12-06, owner: "si hay repeticiones que no son 100% veridicas hay que flagearlas como possible corrupted")
            # a game that played this replay saw its checksums differ from the fight's: shown as POSSIBLY CORRUPTED
            if "suspect" not in [r[1] for r in db.execute("PRAGMA table_info(replays)")]:
                db.execute("ALTER TABLE replays ADD COLUMN suspect INTEGER NOT NULL DEFAULT 0")

    def _db(self):
        db = sqlite3.connect(self.db_path, timeout=10)
        db.row_factory = sqlite3.Row
        return db

    def _ladder_names(self, seed):
        """the accounts' names of the ladder's game of this seed (both sides), or None"""
        if not self.ladder_db or not os.path.exists(self.ladder_db):
            return None
        try:
            db = sqlite3.connect("file:%s?mode=ro" % self.ladder_db, uri=True, timeout=5)
            try:
                row = db.execute("SELECT p1, p2 FROM games WHERE seed IN (?, ?) AND p1 IS NOT NULL AND p2 IS NOT NULL "
                                 "ORDER BY id DESC LIMIT 1", (_signed(seed), seed if seed < 1 << 63 else 0)).fetchone()
                if not row:
                    return None
                names = []
                for acc in row:
                    r = db.execute("SELECT name FROM players WHERE id = ?", (acc,)).fetchone()
                    names.append(r[0] if r else "")
                return tuple(names) if all(names) else None
            finally:
                db.close()
        except sqlite3.Error:
            return None

    def add(self, gz, uploader):
        """keep an uploaded replay (gzip bytes): (id, True) when new, (id, False) when this match was kept already"""
        if len(gz) > MAX_GZ:
            raise ReplayError("too big")
        try:
            raw = zlib.decompressobj(16 + zlib.MAX_WBITS).decompress(gz, MAX_RAW + 1)
        except zlib.error:
            raise ReplayError("not gzip")
        if len(raw) > MAX_RAW:
            raise ReplayError("too big")
        h = parse(raw)
        if h["kind"] != 0:
            raise ReplayError("a room's match (not kept)")
        names = self._ladder_names(h["seed"]) or h["names"]
        now = time.time()
        with self.lock, self._db() as db:
            old = db.execute("SELECT id FROM replays WHERE seed = ?", (_signed(h["seed"]),)).fetchone()
            if old:
                return old["id"], False
            month = time.strftime("%Y%m", time.gmtime(min(h["created"], now) or now))
            os.makedirs(os.path.join(self.dir, month), exist_ok=True)
            cur = db.execute("INSERT INTO replays (seed, match_id, created, uploaded, kind, name1, name2, chara1, chara2, colour1, "
                             "colour2, stage, winner, stocks1, stocks2, dmg1, dmg2, frames, build, bytes, uploader, file) "
                             "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, '')",
                             (_signed(h["seed"]), h["match_id"], min(h["created"], now), now, h["kind"], names[0], names[1],
                              _signed(h["chara"][0]), _signed(h["chara"][1]), h["colour"][0], h["colour"][1], _signed(h["stage"]),
                              h["winner"], h["stocks"][0], h["stocks"][1], h["dmg"][0], h["dmg"][1], h["frames"], h["build"],
                              len(raw), uploader))
            rid = cur.lastrowid
            rel = os.path.join(month, "%d.ssbr.gz" % rid)
            tmp = os.path.join(self.dir, rel + ".tmp")
            with open(tmp, "wb") as f:
                f.write(gzip.compress(raw, 9))
            os.replace(tmp, os.path.join(self.dir, rel))
            db.execute("UPDATE replays SET file = ? WHERE id = ?", (rel, rid))
        return rid, True

    def path(self, rid):
        with self._db() as db:
            row = db.execute("SELECT file FROM replays WHERE id = ?", (rid,)).fetchone()
        if not row or not row["file"]:
            return None
        p = os.path.join(self.dir, row["file"])
        return p if os.path.exists(p) else None

    def list(self, before=0, q="", n=50, vs="", fighter="", ofighter="", stage="", days=0, result=""):
        """the newest replays (id < before when before > 0), names matching q (all of its words, either player).
        (2026-12-07, owner: filters "por usuario, por personaje, por fecha y demas") the player is the side whose name
        matches q (either side when q is empty); its rival the other side:
          vs        words of the rival's name          fighter / ofighter  the player's / the rival's fighter ("mario")
          stage     the stage ("battle_field")         days      fought in the last <days> days
          result    "won" / "lost": the player's (with no player: a side that won / lost, i.e. any finished fight)"""
        n = max(1, min(int(n), 200))
        sql, args = "SELECT * FROM replays WHERE 1", []
        if before > 0:
            sql += " AND id < ?"
            args.append(int(before))
        qw, vw = [w[:31] for w in q.split()[:4]], [w[:31] for w in vs.split()[:4]]
        for w in qw + vw:
            sql += " AND (name1 LIKE ? OR name2 LIKE ?)"
            args += ["%" + w + "%"] * 2
        try:
            days = float(days or 0)
        except (TypeError, ValueError):
            days = 0
        if days > 0:
            sql += " AND created >= ?"
            args.append(time.time() - days * 86400)
        fh, oh = _chara_key(fighter), _chara_key(ofighter)
        sh = _hash40("ui_stage_" + stage) & 0xffffffffff if stage and stage.replace("_", "").isalnum() else None
        result = result if result in ("won", "lost") else ""
        picky = vw or fh is not None or oh is not None or sh is not None or result
        sql += " ORDER BY id DESC" + ("" if picky else " LIMIT ?")
        if not picky:
            args.append(n)
        out, seen = [], 0
        with self._db() as db:
            for r in db.execute(sql, args):
                seen += 1
                if seen > 20000:                 # (the oldest end of a very picky search: not looked at)
                    break
                r = dict(r)
                if picky and not _row_matches(r, qw, vw, fh, oh, sh, result):
                    continue
                out.append(r)
                if len(out) >= n:
                    break
        return out

    def flag(self, rid):
        """(2026-12-06) a game played replay rid and it did not play as the fight did: True when it is in the store"""
        with self.lock, self._db() as db:
            return db.execute("UPDATE replays SET suspect = 1 WHERE id = ?", (int(rid),)).rowcount > 0

    def count(self):
        with self._db() as db:
            return db.execute("SELECT COUNT(*) FROM replays").fetchone()[0]

    @staticmethod
    def tsv(rows, chara_name=None, stage_name=None):
        """the game's list (list.tsv): one replay a line, tab-separated:
        id, created (unix), frames, winner (-1 none), stocks1, stocks2, name1, name2, fighter 1, fighter 2, stage, chara1 hex,
        chara2 hex, colour1, colour2, suspect (1: a game that played it saw it differ from the fight; older games
        read the first 15 columns only)"""
        out = []
        for r in rows:
            c1, c2 = r["chara1"] & 0xffffffffffffffff, r["chara2"] & 0xffffffffffffffff
            st = r["stage"] & 0xffffffffffffffff
            out.append("\t".join(str(x) for x in (
                r["id"], int(r["created"]), r["frames"], r["winner"], r["stocks1"], r["stocks2"], r["name1"] or "?", r["name2"] or "?",
                (chara_name(c1) if chara_name else "") or "?", (chara_name(c2) if chara_name else "") or "?",
                (stage_name(st) if stage_name else "") or "?", "%016x" % c1, "%016x" % c2, r["colour1"], r["colour2"],
                1 if r.get("suspect") else 0)))
        return "\n".join(out) + ("\n" if out else "")
