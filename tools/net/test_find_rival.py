"""Test of finding a rival without a group chat (2026-12-01): the arenas server tells the lobby about its open Battle Arenas
(ARENA_INFO), the public Arena ID "RIVAL" sends a player to the arena whose host waits alone the longest, and the lobby
gives the open arenas to the games (the "OA" block at the end of PONG) and to the launcher and web page (/online.json).

No game and no network beyond the loopback: the arenas server's handlers are called with fake clients (as
test_nex_sala.py does) and its notifications are read from a local socket, then given to a Lobby object.

    python tools/net/test_find_rival.py

Python 3.8+, standard library only."""
import json
import os
import socket
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nex_server as nx       # noqa: E402
import ssbu_lobby as L        # noqa: E402


class Req:
    def __init__(self, body, method=0):
        self.body, self.method = body, method


class Fake:
    """What a handler uses of a Client (as test_nex_sala.py; that file runs its own test when imported)."""
    def __init__(self, pid, ip="10.0.0.%d"):
        self.pid, self.who, self.told, self.after_reply = pid, (ip % (pid % 250 + 1)) + ":5000", [], None

    def log(self, text):
        pass

    def notify(self, *a, **k):
        self.told.append((a, k))

    def done(self):
        if self.after_reply:
            f, self.after_reply = self.after_reply, None
            f()


def session(most=4):
    gathering = struct.pack("<IQQHHIIII", 0, 0, 0, 2, most, 0, 0, 0, 0) + struct.pack("<H", 1) + b"\0"
    param = struct.pack("<I", 0)
    mm = (struct.pack("<I", 7) + struct.pack("<I", 0) + b"\1" + struct.pack("<I", 0) + struct.pack("<I", 0) +
          struct.pack("<I", 0) + b"\0" + struct.pack("<I", 0) + struct.pack("<I", 0) +
          b"\0" + struct.pack("<I", len(param)) + param + struct.pack("<Q", 0))
    return b"\0" + struct.pack("<I", len(gathering)) + gathering + b"\0" + struct.pack("<I", len(mm)) + mm


def create(c, most=4):
    out = nx.create_matchmake_session_with_param(c, Req(b"\0" * 5 + session(most) + b"\0" * 17))
    c.done()
    return struct.unpack_from("<I", out, 5)[0]


def code_of(c, gid):
    out = nx.matchmake_ext_55(c, Req(struct.pack("<I", gid)))
    n = struct.unpack_from("<H", out, 5)[0]
    return out[7:7 + n].rstrip(b"\0").decode()


def typed(c, code):
    return struct.unpack("<I", nx.matchmake_ext_56(c, Req(b"\0" * 5 + struct.pack("<H", len(code) + 1) + code.encode() + b"\0" + b"\0" * 8)))[0]


def join(c, gid):
    out = nx.join_matchmake_session_with_param(c, Req(b"\0" * 5 + struct.pack("<I", gid)))
    c.done()
    return out


fails = 0


def check(what, ok, got=None):
    global fails
    if not ok:
        fails += 1
    print("%s %s%s" % ("ok  " if ok else "FAIL", what, "" if ok or got is None else ": %r" % (got,)))


def drain(sock):
    out = []
    sock.settimeout(0.05)
    while True:
        try:
            out.append(sock.recvfrom(256)[0])
        except OSError:
            return out


def parse_oa(block):
    """the "OA" block: (flags, waiting, playing, [(gid, code, rank, waited, name)])"""
    assert block[:2] == b"OA", block[:8]
    flags, waiting, playing, n = block[2], block[3], block[4], block[5]
    o, rows = 6, []
    for _ in range(n):
        gid = struct.unpack_from(">I", block, o)[0]
        code = block[o + 4:o + 9].rstrip(b"\0").decode()
        rank, waited, ln = struct.unpack_from(">BHB", block, o + 9)
        name = block[o + 13:o + 13 + ln].decode()
        rows.append((gid, code, rank, waited, name))
        o += 13 + ln
    return flags, waiting, playing, rows


def main():
    sink = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sink.bind(("127.0.0.1", 0))
    nx.LOBBY_NOTIFY[0] = sink.getsockname()
    nx.ARENAS.clear(), nx.SALAS.clear(), nx.MEMBER.clear(), nx.NAMES.clear()

    # --- the arenas server: notifications and RIVAL
    alice, bob, carol, dave = Fake(1, "10.0.1.%d"), Fake(2, "10.0.2.%d"), Fake(3, "10.0.3.%d"), Fake(4, "10.0.4.%d")
    g1 = create(alice, most=4)
    code1 = code_of(alice, g1)
    msgs = [m for m in drain(sink) if m[3] == nx.ARENA_INFO]
    check("an open arena is told to the lobby (with its code once it has one)", msgs and msgs[-1][8] == 1 and msgs[-1][11:16].rstrip(b"\0").decode() == code1, msgs)
    check("RIVAL is never an arena's own code (it has an I)", "I" not in nx.ARENA_CODE_ALPHABET)
    check("the host typing RIVAL is not sent to its own arena", typed(alice, "RIVAL") == 0)
    time.sleep(0.01)
    g2 = create(carol, most=2)
    check("RIVAL: the arena whose host waits alone the longest", typed(bob, "rival") == g1)
    join(bob, g1)
    msgs = [m for m in drain(sink) if m[3] == nx.ARENA_INFO and struct.unpack_from(">I", m, 4)[0] == g1]
    check("a join is told (2 members now)", msgs and msgs[-1][9] == 2, msgs)
    check("RIVAL: a full pair is skipped, the next lone host is chosen", typed(dave, "RIVAL") == g2)
    join(dave, g2)
    check("RIVAL: nobody waits alone -> 0 (the game says not found)", typed(Fake(5), "RIVAL") == 0)
    nx.unregister_gathering(carol, Req(struct.pack("<I", g2)))
    msgs = [m for m in drain(sink) if m[3] == nx.ARENA_INFO and struct.unpack_from(">I", m, 4)[0] == g2]
    check("a closed arena is told (open = 0)", msgs and msgs[-1][8] == 0, msgs)

    # --- the lobby: ARENA_INFO -> PONG's OA block and /online.json
    lsock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    lob = L.Lobby(lsock, False)
    now = time.monotonic()
    host = L.Client(("10.0.1.2", 5000), b"n" * 8, 0x0A0D0001, "Alice", ("b", ""), 0, 1, now)
    other = L.Client(("10.0.9.9", 5000), b"m" * 8, 0x0A0D0002, "Zed", ("b", ""), 0, 1, now)
    lob.by_at[host.at] = host
    lob.by_at[other.at] = other

    def info(gid, is_open, members, most, code, ip, age):
        return (b"SU" + bytes((1, L.ARENA_INFO)) + struct.pack(">IBBB", gid, is_open, members, most) + code.encode().ljust(5, b"\0") +
                socket.inet_aton(ip) + struct.pack(">H", age))

    lob.packet(info(7, 1, 1, 4, "ABCDE", "10.0.1.2", 30), ("127.0.0.1", 1), now)
    lob.packet(info(8, 1, 2, 4, "FGHJK", "10.0.7.7", 90), ("127.0.0.1", 1), now)
    lob.packet(info(9, 1, 1, 4, "LMNPQ", "10.0.8.8", 5), ("10.0.8.8", 1), now)          # (not from the loopback: ignored)
    f, waiting, playing, rows = parse_oa(lob.open_arenas_block(other, now))
    check("OA: one waiting, one being played", (waiting, playing) == (1, 1), (waiting, playing))
    check("OA: the waiting arena with its code, host name and seconds", rows and rows[0][1:] == ("ABCDE", 0, 30, "Alice"), rows)
    f, waiting, playing, rows = parse_oa(lob.open_arenas_block(host, now))
    check("OA: a host is not told of its own arena", rows == [], rows)
    host.room_gid = 7
    check("OA flags: the player is in a Battle Arena", parse_oa(lob.open_arenas_block(host, now))[0] == 1)
    doc = json.loads(L.online_json(lob, now))
    check("/online.json: players, the waiting arena, the played ones, the RIVAL code",
          doc["players"] == 2 and [w["code"] for w in doc["waiting"]] == ["ABCDE"] and doc["playing"] == 1 and doc["rival_code"] == "RIVAL", doc)
    check("/online.json: no addresses", "10.0." not in json.dumps(doc))
    check("/online.json: every open arena, the played one with its member count", sorted((a["code"], a["members"]) for a in doc["arenas"]) == [("ABCDE", 1), ("FGHJK", 2)], doc["arenas"])
    lob.by_ip[host.ip], lob.by_ip[other.ip] = host, other
    other.room_gid, other.room_seen = 7, now
    host.room_seen = now
    other.rb_at, other.rb_to = now, host.ip
    doc = json.loads(L.online_json(lob, now))
    who = {w["name"]: w for w in doc["who"]}
    check("/online.json: who is fighting whom, who is in an arena", who["Zed"]["state"] == "fight" and who["Zed"]["vs"] == "Alice"
          and who["Alice"]["state"] == "arena" and doc["fighting"] == 1, doc["who"])
    check("/online.json: an arena lists its players (host first)", [a["players"] for a in doc["arenas"] if a["code"] == "ABCDE"] == [["Alice", "Zed"]], doc["arenas"])
    check("/online.json: a fight is over after a few quiet seconds", json.loads(L.online_json(lob, now + L.FIGHT_SEEN + 1))["fighting"] == 0)
    other.room_gid, other.rb_to = 0, 0
    host.room_gid = 0
    lob.packet(info(7, 0, 1, 4, "ABCDE", "10.0.1.2", 40), ("127.0.0.1", 1), now)
    check("a closed arena leaves the list", 7 not in lob.open_arenas)
    check("an arena not heard of for a minute is dropped", parse_oa(lob.open_arenas_block(other, now + L.OPEN_ARENA_FOR + 1))[2] == 0)

    # --- (2026-12-01) the arena's table: "RT" + a rating per row after the rows (0 without a rank)
    sent = []
    lob.send = lambda data, at: sent.append(data)
    for x in (host, other):
        x.room_gid, x.room_seen, x.room_tx = 7, now, 0
    lob.room_score_send(host, now + 3)
    body = sent[-1][4:] if sent else b""
    n = body[4] if len(body) > 4 else -1
    check("ROOM_SCORE: the rows, then RT and one rating per row (0: no rank)",
          n == 2 and body[5 + 37 * n:5 + 37 * n + 2] == b"RT" and len(body) == 5 + 37 * n + 2 + 2 * n and body[-4:] == b"\0\0\0\0", body[-8:])

    print("find-a-rival test: %s" % ("all passed" if not fails else "%d FAILED" % fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
