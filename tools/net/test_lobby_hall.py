"""Test of the lobby's halls (ssbu_lobby.py 1.9): a room where several pairs play at the same time.

The lobby is started here and fake players talk to it over UDP, as games do: a hall is made and entered by its code; two
players sit at a station and are paired only with each other; two more are paired by a challenge at another station AT
THE SAME TIME; a result counts for its station; standing up, declining, leaving and a lost player are handled.

    python tools/net/test_lobby_hall.py

Python 3.8+, standard library only."""
import os
import struct
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ssbu_lobby as L            # noqa: E402
import test_ssbu_lobby as T       # noqa: E402

fails = 0


def check(what, ok, got=None):
    global fails
    if not ok:
        fails += 1
    print("%s %s%s" % ("ok  " if ok else "FAIL", what, "" if ok or got is None else ": %r" % (got,)))


class P(T.Fake):
    """A fake game that knows the hall's messages."""
    def hall(self, op, arg=0, code=b""):
        self.tx(L.HALL, struct.pack(">QBI", self.cookie, op, arg) + code.ljust(5, b"\0"))

    def hstate(self, secs=1.5):
        """the LATEST HALL_STATE (older ones dropped), parsed"""
        b = self.rx(L.HALL_STATE, secs)
        while True:
            try:
                b = self.rx(L.HALL_STATE, 0.25)
            except AssertionError:
                break
        ver, status = struct.unpack_from(">IB", b)
        d = {"version": ver, "status": status, "code": b[5:10].rstrip(b"\0"), "state": b[10], "station": b[11],
             "opp": struct.unpack_from(">I", b, 12)[0], "opp_name": b[16:48].rstrip(b"\0"),
             "from": struct.unpack_from(">I", b, 50)[0], "from_name": b[54:86].rstrip(b"\0"), "to": struct.unpack_from(">I", b, 86)[0]}
        o, d["members"], d["stations"] = 91, {}, {}
        for _ in range(b[90]):
            ip = struct.unpack_from(">I", b, o)[0]
            d["members"][b[o + 4:o + 36].rstrip(b"\0").decode()] = (b[o + 36], b[o + 37])
            o += 38
        n = b[o]
        o += 1
        for _ in range(n):
            num, playing, p1, p2, w1, w2 = struct.unpack_from(">BBIIHH", b, o)
            d["stations"][num] = (playing, p1, p2, w1, w2)
            o += 14
        d["ready"] = None
        if b[o:o + 2] == b"RD":                     # 2.1: this player ready, the other one of its station ready
            d["ready"] = (b[o + 2], b[o + 3])
            o += 4
        d["sp"], d["lines"] = None, {}
        if b[o:o + 2] == b"SP":                     # 2.2: gid, seat, station, playing, both ready, line length
            d["sp"] = struct.unpack_from(">IBBBBB", b, o + 2)
            o += 11
        if b[o:o + 2] == b"QU":                     # 2.2: every station's line
            n, o = b[o + 2], o + 3
            for _ in range(n):
                num, ln = b[o], b[o + 1]
                d["lines"][num] = list(struct.unpack_from(">%dI" % ln, b, o + 2))
                o += 2 + 4 * ln
        d["st"] = {}
        if b[o:o + 2] == b"ST":                     # 2.3: every station: its players' flags, its line's flags
            n, o = b[o + 2], o + 3
            for _ in range(n):
                num, f1, f2, ln = b[o], b[o + 1], b[o + 2], b[o + 3]
                d["st"][num] = ((f1, f2), list(b[o + 4:o + 4 + ln]), b[o + 4 + ln])      # (2.3: + the seconds left to press +)
                o += 5 + ln
        d["total"] = None
        if b[o:o + 2] == b"NM":                     # 2.4: everyone in the hall
            d["total"], o = b[o + 2], o + 3
        d["ch"] = {}
        if b[o:o + 2] == b"CH":                     # 2.8: every station's fighters
            n, o = b[o + 2], o + 3
            for _ in range(n):
                d["ch"][b[o]] = struct.unpack_from(">II", b, o + 1)
                o += 9
        d["wa"] = {}
        if b[o:o + 2] == b"WA":                     # 3.0: every station's watchers (a mask over its QU line)
            n, o = b[o + 2], o + 3
            for _ in range(n):
                d["wa"][b[o]] = b[o + 1]
                o += 2
        d["wn"] = {}
        if b[o:o + 2] == b"WN":                     # 3.1: every station's whole count of watchers
            n, o = b[o + 2], o + 3
            for _ in range(n):
                d["wn"][b[o]] = b[o + 1]
                o += 2
        if status != L.HS_IN:                       # (out of a hall: the fixed part only)
            return d
        assert o == len(b), (o, len(b))
        return d

    def ask(self, op=None, arg=0, code=b""):
        """an op (default: still here), then the latest state"""
        self.hall(L.H_STAY if op is None else op, arg, code)
        return self.hstate()

    def result(self, seed, other, slot, s0, s1, flags=L.F_STOCKS_FALLS):
        self.tx(L.RESULT, struct.pack(">QQIBBBBIQQBBHHII", self.cookie, seed, other, slot, 1, 3, flags, 0, 0, 0, s0, s1, 0, 0, 3600, 0))


def play(a, b, sid):
    """a and b search a rollback match and exchange messages both ways: (a's state, b's state) at MATCHED"""
    for x in (a, b):                                # 2.3: their games are back in the hall (after the last match), and + pressed
        x.ask(L.H_BACK)
        x.ask(L.H_READY)
    a.match(2, sid)
    time.sleep(0.15)
    b.match(2, sid + 1)
    sa, sb = a.until(L.MS_MATCHED), b.until(L.MS_MATCHED)
    T.rb(a, b.ip, b"Hhello")
    T.rb(b, a.ip, b"Ihello")
    a.until(L.MS_TOGETHER), b.until(L.MS_TOGETHER)
    return sa, sb


def run(lob):
    X, C = b"ssbu-recomp-ldn1-13.0.5", b"public"
    a, b, c, d, e, out = (P(lob, n, X, T.mods(), C) for n in ("Ana", "Beto", "Caro", "Dani", "Eva", "Otto"))
    for x in (a, b, c, d, e, out):
        x.join()

    s = a.ask()
    check("a player in no hall: status out", s["status"] == L.HS_OUT, s)
    s = a.ask(L.H_STAY, 0, b"ZZZZZ")
    check("a wrong code: no such hall", s["status"] == L.HS_NONE and s["code"] == b"ZZZZZ", s)
    s = a.ask(L.H_MAKE)
    code = s["code"]
    check("a hall is made: its code, its maker in it, free", s["status"] == L.HS_IN and len(code) == 5 and s["members"] == {"Ana": (L.HP_FREE, 0)}, s)
    for x in (b, c, d, e):
        s = x.ask(L.H_STAY, 0, code)
    check("four more came in by the code", s["status"] == L.HS_IN and sorted(s["members"]) == ["Ana", "Beto", "Caro", "Dani", "Eva"], s)
    check("everyone is told (Ana sees five)", len(a.ask()["members"]) == 5)

    # ---- 2.1: every hall is public: a player in no hall asks for the list (the Custom Room page's "Join a room")
    out.hall(L.H_LOOK)
    b_ = out.rx(L.HALL_LIST, 1.5)
    n, o, got = b_[0], 1, []
    for _ in range(n):
        hc, members, playing, ln = b_[o:o + 5], b_[o + 5], b_[o + 6], b_[o + 7]
        got.append((hc, members, playing, b_[o + 8:o + 8 + ln].decode()))
        o += 8 + ln
    check("the hall list: Ana's hall, its code, five in it, nobody playing", got == [(code, 5, 0, "Ana")] and o == len(b_), got)
    check("asking for the list does not put the player in a hall", out.ask()["status"] == L.HS_OUT)

    # ---- a station: two sit, they are paired with each other only
    s = a.ask(L.H_SIT, 0)
    check("Ana sits: station 1, alone", s["state"] == L.HP_SEATED and s["station"] == 1 and s["stations"] == {1: (0, a.ip, 0, 0, 0)}, s)
    a.match(2, 100)
    check("alone at a station: a search finds nobody", a.state()[:2] == (100, L.MS_SEARCHING))
    out.match(2, 900)                                 # a player outside the hall searches too
    check("...not even a player outside the hall", out.state()[:2] == (900, L.MS_SEARCHING) and T.none_of(a, L.MATCH_STATE, 0.4))
    a.match(0, 100)
    out.match(0, 900)
    a.until(L.MS_IDLE), out.until(L.MS_IDLE)
    s = b.ask(L.H_SIT, 1)
    check("Beto sits at station 1: both matched", s["state"] == L.HP_MATCHED and s["opp"] == a.ip and s["opp_name"] == b"Ana", s)
    check("Ana is told: matched against Beto", a.hstate()["opp"] == b.ip)
    check("Caro cannot sit at the full station", c.ask(L.H_SIT, 1)["state"] == L.HP_FREE)
    # ---- 2.1: ready, both
    check("nobody ready yet", a.ask()["ready"] == (0, 0))
    s = a.ask(L.H_READY)
    check("Ana ready: Ana sees herself ready, Beto not", s["ready"] == (1, 0), s["ready"])
    check("Beto is told Ana is ready", b.hstate()["ready"] == (0, 1))
    s = b.ask(L.H_READY)
    check("Beto ready too: both", s["ready"] == (1, 1), s["ready"])
    check("Ana sees both ready", a.hstate()["ready"] == (1, 1))
    s = a.ask(L.H_NOT_READY)
    check("not ready again", s["ready"] == (0, 1))
    cs = c.ask()["st"]; check("2.3: Caro sees each player's flag at station 1 (Ana not, Beto ready)", cs.get(1, ((9, 9), []))[0] == (0, 1), cs)
    a.ask(L.H_READY)

    # ---- a challenge: another pair, at the same time
    out.ping()
    s = c.ask(L.H_CHALLENGE, d.ip)
    check("Caro challenges Dani", s["to"] == d.ip, s)
    s = d.hstate()
    check("Dani is told who challenges", s["from"] == c.ip and s["from_name"] == b"Caro", s)
    check("a challenge to a player of a full station is refused", e.ask(L.H_CHALLENGE, a.ip)["to"] == 0)
    s = d.ask(L.H_ACCEPT, c.ip)
    check("Dani accepts: both at station 2, matched", s["state"] == L.HP_MATCHED and s["station"] == 2 and s["opp"] == c.ip, s)
    s = c.hstate()
    check("the challenger is player 1 of the station", s["stations"].get(2, (0, 0, 0))[1:3] == (c.ip, d.ip) and s["to"] == 0, s)

    # ---- both pairs search at once: each one meets its own rival
    c.ask(L.H_READY), d.ask(L.H_READY)
    a.match(2, 200), c.match(2, 300)
    time.sleep(0.2)
    d.match(2, 301), b.match(2, 201)
    sa, sb, sc, sd = a.until(L.MS_MATCHED), b.until(L.MS_MATCHED), c.until(L.MS_MATCHED), d.until(L.MS_MATCHED)
    check("station 1: Ana (player 1) against Beto", sa[2] == L.ROLE_HOST and sa[4] == b.ip and sb[2] == L.ROLE_JOIN and sb[4] == a.ip, (sa, sb))
    check("station 2: Caro (player 1) against Dani", sc[2] == L.ROLE_HOST and sc[4] == d.ip and sd[2] == L.ROLE_JOIN and sd[4] == c.ip, (sc, sd))
    for x, y in ((a, b), (c, d)):
        T.rb(x, y.ip, b"Hhello")
        T.rb(y, x.ip, b"Ihello")
        x.until(L.MS_TOGETHER), y.until(L.MS_TOGETHER)
    s = e.ask()
    check("two stations playing at the same time", s["stations"].get(1, (0,))[0] == 1 and s["stations"].get(2, (0,))[0] == 1, s["stations"])
    check("the members' states: four playing, Eva free", [s["members"][n][0] for n in ("Ana", "Beto", "Caro", "Dani", "Eva")] == [L.HP_PLAYING] * 4 + [L.HP_FREE], s["members"])

    # ---- a result: the station's count, the pair stays for the next match
    a.result(7001, b.ip, 0, 2, 0)
    b.result(7001, a.ip, 1, 2, 0)                     # (both games send it: counted once)
    time.sleep(0.3)
    s = a.ask()
    check("Ana beat Beto: 1-0 at station 1, both still seated, matched", s["stations"][1] == (0, a.ip, b.ip, 1, 0) and s["state"] == L.HP_MATCHED, s)
    check("station 2 goes on", s["stations"][2][0] == 1)
    play(a, b, 210)
    b.result(7002, a.ip, 1, 0, 1)
    time.sleep(0.3)
    check("the rematch: 1-1", a.ask()["stations"][1][3:] == (1, 1))

    # ---- standing up, declining, taking back
    s = b.ask(L.H_STAND)
    check("Beto stands up: free; Ana stays seated, alone, the count gone", s["state"] == L.HP_FREE and s["stations"][1] == (0, a.ip, 0, 0, 0), s)
    s = e.ask(L.H_SIT, 0)
    check("Eva sits (any station): the one where Ana waits", s["station"] == 1 and s["opp"] == a.ip, s)
    e.ask(L.H_STAND)
    b.ask(L.H_CHALLENGE, e.ip)
    check("Eva declines Beto", e.ask(L.H_DECLINE, b.ip)["from"] == 0 and b.hstate()["to"] == 0)
    b.ask(L.H_CHALLENGE, e.ip)
    check("Beto takes his challenge back", b.ask(L.H_CANCEL)["to"] == 0 and e.hstate()["from"] == 0)
    b.ask(L.H_CHALLENGE, e.ip)
    s = e.ask(L.H_CHALLENGE, b.ip)
    check("each challenges the other: that is a yes (station 3)", s["state"] == L.HP_MATCHED and s["opp"] == b.ip and s["station"] == 3, s)

    # ---- leaving and a lost player
    s = d.ask(L.H_LEAVE)
    check("Dani leaves the hall", s["status"] == L.HS_OUT, s)
    s = c.hstate()
    check("Caro is alone at station 2, Dani is not a member", s["stations"][2] == (0, c.ip, 0, 0, 0) and "Dani" not in s["members"], s)
    e.tx(L.LEAVE, struct.pack(">Q", e.cookie))        # Eva's game closes
    time.sleep(0.3)
    s = b.ask()
    check("Eva's game left the lobby: Beto alone at station 3", s["stations"].get(3) == (0, b.ip, 0, 0, 0) and "Eva" not in s["members"], s)

    # ---- the hall and the lobby's other queues
    out = P(lob, "Otto2", X, T.mods(), C)             # (the first one was silent for too long: the lobby dropped it)
    out.join()
    out.match(2, 950)
    searching = out.state()[:2] == (950, L.MS_SEARCHING)
    c.match(2, 951)
    check("a hall member alone at a station is not given to a stranger's search", searching and T.none_of(out, L.MATCH_STATE, 0.5))
    out.match(0, 950), c.match(0, 951)
    f, g = P(lob, "Fede", X, T.mods(), C), P(lob, "Gabi", X, T.mods(), C)
    f.join(), g.join()
    f.match(2, 960)
    time.sleep(0.15)
    g.match(2, 961)
    check("players in no hall are paired as before", f.until(L.MS_MATCHED)[4] == g.ip)
    for x in (a, b, c, out, f, g):
        x.hall(L.H_LEAVE)
        x.tx(L.LEAVE, struct.pack(">Q", x.cookie))
    time.sleep(0.2)


def run_line(lob):
    """2.2: a station's line (the ones in it watch), the winner stays, the loser to the back"""
    X, C = b"ssbu-recomp-ldn1-13.0.5", b"public"
    h, i, j, k = (P(lob, n, X, T.mods(), C) for n in ("Hugo", "Ines", "Juan", "Kim"))
    for x in (h, i, j, k):
        x.join()
    code = h.ask(L.H_MAKE)["code"]
    for x in (i, j, k):
        x.ask(L.H_STAY, 0, code)
    h.ask(L.H_SIT, 1)
    s = i.ask(L.H_SIT, 1)
    check("line: Hugo and Ines at station 1", s["stations"][1][1:3] == (h.ip, i.ip) and s["sp"][1] == 1 and s["sp"][5] == 0, s)
    s = j.ask(L.H_QUEUE, 1)
    check("line: Juan in line at station 1: queued, seat 2 (place 1)", s["state"] == L.HP_QUEUED and s["sp"][1:3] == (2, 1) and s["lines"] == {1: [j.ip]}, s)
    s = k.ask(L.H_QUEUE, 1)
    check("line: Kim behind him: seat 3, line of 2", s["sp"][1] == 3 and s["sp"][5] == 2 and s["lines"][1] == [j.ip, k.ip], s)
    gid = s["sp"][0]
    h.ask(L.H_READY)
    i.ask(L.H_READY)
    s = j.hstate()
    check("line: both fighters ready: the line sees it (same match id)", s["sp"][4] == 1 and s["sp"][0] == gid, s["sp"])
    j.match(2, 980)
    time.sleep(0.5)
    check("line: a player in line is never paired", j.state()[1] != L.MS_MATCHED)
    j.match(0, 980)
    play(h, i, 990)
    s = j.ask()
    check("line: the match is being played (the line sees it)", s["sp"][3] == 1 and s["sp"][0] == gid, s["sp"])
    h.result(7101, i.ip, 0, 2, 0)
    i.result(7101, h.ip, 1, 2, 0)
    time.sleep(0.3)
    s = h.ask()
    check("line: Hugo won: he stays (player 1), Juan sits (player 2)", s["stations"][1][1:3] == (h.ip, j.ip) and s["state"] == L.HP_MATCHED, s["stations"])
    check("line: Kim first now, Ines at the back; a new match id", s["lines"].get(1) == [k.ip, i.ip] and s["sp"][0] != gid, (s["lines"], s["sp"]))
    s = i.ask()
    check("line: Ines is queued, seat 3", s["state"] == L.HP_QUEUED and s["sp"][1] == 3, s)
    # 2.3: the next match waits until everyone is back (Hugo and Ines played it); Juan was not in it
    h.ask(L.H_READY)
    j.ask(L.H_READY)
    h.match(2, 1001)
    time.sleep(0.15)
    j.match(2, 1002)
    time.sleep(0.5)
    h.match(2, 1001), j.match(2, 1002)
    check("2.3: Hugo and Juan search, but Ines (the loser) is not back: not paired", h.state()[1] != L.MS_MATCHED and j.state()[1] != L.MS_MATCHED)
    st1 = i.ask()["st"][1]
    check("2.3: the line's flags say Ines (second in line) is away, Kim is not", (st1[1][1] & 4) and not (st1[1][0] & 4), st1)
    h.ask(L.H_BACK)
    time.sleep(0.3)
    h.match(2, 1001)                                # (the game says its search again every 2 s: how it stands)
    check("2.3: Hugo back, Ines still away: not paired", h.state()[1] != L.MS_MATCHED)
    i.ask(L.H_BACK)
    check("2.3: Ines back: everyone is: the station's two are paired", h.until(L.MS_MATCHED)[4] == j.ip)
    h.match(0, 1001), j.match(0, 1002)
    time.sleep(0.2)
    s = k.ask(L.H_UNQUEUE)
    check("line: Kim leaves the line: free", s["state"] == L.HP_FREE and s["lines"].get(1) == [i.ip], s)
    j.ask(L.H_STAND)
    s = i.ask()
    check("line: Juan stands up: Ines, first in line, sits", s["stations"][1][1:3] == (h.ip, i.ip) and s["state"] == L.HP_MATCHED and not s["lines"], s)
    s = k.ask(L.H_QUEUE, 1)
    j.ask(L.H_QUEUE, 1)
    play(h, i, 995)
    i.result(7102, h.ip, 1, 1, 1, L.F_STOCKS_FALLS | 2)
    time.sleep(0.3)
    s = h.ask()
    check("line: a match with no winner: nobody moves", s["stations"][1][1:3] == (h.ip, i.ip) and s["lines"].get(1) == [k.ip, j.ip], (s["stations"], s["lines"]))
    # 2.3: + within HALL_READY_FOR s (4 here) once everyone is back; who does not press it goes to the back of the line
    h.ask(L.H_BACK)
    time.sleep(1.2)
    s = h.ask(); check("2.3: Ines not back yet: no countdown", s["st"][1][2] == 0, (s["st"], s["stations"], s["lines"]))
    i.ask(L.H_BACK)
    time.sleep(1.2)
    s = h.ask(L.H_READY)
    check("2.3: everyone back: the countdown runs (seconds left 1..4)", 1 <= s["st"][1][2] <= 4, s["st"])
    for _ in range(5):                              # (everyone still here: the lobby drops a player silent for 10 s)
        time.sleep(0.9)
        for x in (i, j, k):
            x.hall(L.H_STAY)
    s = h.ask()
    check("2.3: Ines did not press +: to the back of the line, Kim sits; Hugo (ready) stays", s["stations"][1][1:3] == (h.ip, k.ip) and s["lines"].get(1) == [j.ip, i.ip], (s["stations"], s["lines"]))
    check("2.3: Hugo stays ready, Kim must press +", s["ready"] == (1, 0), s["ready"])
    for x in (h, i, j, k):
        x.hall(L.H_LEAVE)
        x.tx(L.LEAVE, struct.pack(">Q", x.cookie))
    time.sleep(0.2)


def run_watch(lob):
    """3.0: at most HALL_LINE_MOST in a line to play, HALL_WATCH_MOST watchers after it who never sit"""
    X, C = b"ssbu-recomp-ldn1-13.0.5", b"public"
    ps = [P(lob, n, X, T.mods(), C) for n in ("Wa", "Wb", "Wc", "Wd", "We", "Wf", "Wg", "Wh", "Wi")]
    a, b, c, d, e, f, g, hh, ii = ps
    for x in ps:
        x.join()
    code = a.ask(L.H_MAKE)["code"]
    for x in ps[1:]:
        x.ask(L.H_STAY, 0, code)
    a.ask(L.H_SIT, 5)
    b.ask(L.H_SIT, 5)
    a.hall(L.H_READY)                               # (ready at once: with a line, + is due within HALL_READY_FOR s)
    b.hall(L.H_READY)
    c.ask(L.H_QUEUE, 5)
    d.ask(L.H_QUEUE, 5)
    s = e.ask(L.H_QUEUE, 5)
    check("watch: a line of 2 is full: a third one is not taken", s["state"] == L.HP_FREE and s["lines"][5] == [c.ip, d.ip], s["lines"])
    s = e.ask(L.H_QUEUE, 5 | L.H_AS_WATCHER)
    check("watch: but it can watch: queued, after the line (seat 4), its bit in WA", s["state"] == L.HP_QUEUED and s["sp"][1] == 4 and s["lines"][5] == [c.ip, d.ip, e.ip] and s["wa"] == {5: 4}, s)
    for x in (f, g, hh):
        x.ask(L.H_QUEUE, 5 | L.H_AS_WATCHER)
    s = ii.ask(L.H_QUEUE, 5 | L.H_AS_WATCHER)
    check("watch: 4 watchers at most", s["state"] == L.HP_FREE and len(s["lines"][5]) == 6 and s["wa"][5] == 0b111100, s)
    s = c.ask()
    check("watch: the fighters wait for all 6 in the line (its length)", s["sp"][5] == 6, s["sp"])
    gid = s["sp"][0]
    play(a, b, 3001)
    for x in (c, d, e, f, g, hh):
        x.ask(L.H_BACK)
    a.result(7301, b.ip, 0, 2, 0)
    b.result(7301, a.ip, 1, 2, 0)
    time.sleep(0.3)
    s = a.ask()
    check("watch: the loser goes behind the line, before the watchers; the first of the line sits",
          s["stations"][5][1:3] == (a.ip, c.ip) and s["lines"][5] == [d.ip, b.ip, e.ip, f.ip, g.ip, hh.ip] and s["wa"][5] == 0b111100 and s["sp"][0] != gid,
          (s["stations"], s["lines"], s["wa"]))
    a.ask(L.H_STAND)
    s = e.ask()
    check("watch: a free seat goes to the line, never to a watcher", s["stations"][5][1:3] == (c.ip, d.ip) and s["lines"][5] == [b.ip, e.ip, f.ip, g.ip, hh.ip], (s["stations"], s["lines"]))
    s = e.ask(L.H_QUEUE, 5)
    check("watch: a watcher moves to the line to play when it has room", s["lines"][5] == [b.ip, e.ip, f.ip, g.ip, hh.ip] and s["wa"][5] == 0b11100 and s["sp"][1] == 3, (s["lines"], s["wa"], s["sp"]))
    s = f.ask(L.H_UNQUEUE)
    check("watch: a watcher leaves: free", s["state"] == L.HP_FREE and s["wa"][5] == 0b1100, (s["state"], s["wa"]))
    for x in ps:
        x.hall(L.H_LEAVE)
        x.tx(L.LEAVE, struct.pack(">Q", x.cookie))
    time.sleep(0.2)


def run_many(lob):
    """3.1: a game that sets H_MANY_WATCHERS watches past the first 4; only the first 6 of the line are listed and waited for"""
    X, C = b"ssbu-recomp-ldn1-13.0.5", b"public"
    names = ["Ma", "Mb", "Mc"] + ["V%02d" % i for i in range(12)]
    ps = [P(lob, n, X, T.mods(), C) for n in names]
    a, b, c = ps[:3]
    vs = ps[3:]
    for x in ps:
        x.join()
    code = a.ask(L.H_MAKE)["code"]
    for x in ps[1:]:
        x.ask(L.H_STAY, 0, code)
    a.ask(L.H_SIT, 7)
    b.ask(L.H_SIT, 7)
    a.hall(L.H_READY)
    b.hall(L.H_READY)
    c.ask(L.H_QUEUE, 7)
    for x in vs[:4]:
        x.ask(L.H_QUEUE, 7 | L.H_AS_WATCHER)
    s = vs[4].ask(L.H_QUEUE, 7 | L.H_AS_WATCHER)
    check("many: an older game (no 0x200) still stops at 4 watchers", s["state"] == L.HP_FREE and s["wn"][7] == 4, (s["state"], s["wn"]))
    for x in vs[4:]:
        s = x.ask(L.H_QUEUE, 7 | L.H_AS_WATCHER | L.H_MANY_WATCHERS)
    s = vs[-1].ask()
    check("many: 12 watchers with 0x200", s["state"] == L.HP_QUEUED and s["wn"][7] == 12, (s["state"], s["wn"]))
    check("many: the list holds the first 6 (QU), the 12th's seat is past 7", len(s["lines"][7]) == 6 and s["sp"][1] == 2 + 12, (s["lines"], s["sp"]))
    s = a.ask()
    check("many: the fighters wait for 6 at most (SP's line length)", s["sp"][5] == 6, s["sp"])
    gid = s["sp"][0]
    for x in [c] + vs:                              # every one of the line watches this match (its group): away until back
        x.tx(L.RB_GROUP, struct.pack(">QQ", x.cookie, gid) + b"w")
    time.sleep(0.2)
    play(a, b, 3002)
    for x in [c] + vs[:5]:                          # the first 6 of the line come back; the others never do
        x.ask(L.H_BACK)
    a.result(7302, b.ip, 0, 2, 0)
    b.result(7302, a.ip, 1, 2, 0)
    time.sleep(0.3)
    s = a.ask()
    check("many: the next match is not held for the watchers past the first 6", s["stations"][7][1:3] == (a.ip, c.ip) and s["sp"][0] != gid and s["wn"][7] == 12,
          (s["stations"], s["sp"], s["wn"]))
    for x in ps:
        x.hall(L.H_LEAVE)
        x.tx(L.LEAVE, struct.pack(">Q", x.cookie))
    time.sleep(0.2)


def run_late(lob):
    """3.2: a game that joins a match's group late gets the MATCH its player 1 sent at the start (kept by the lobby)"""
    X, C = b"ssbu-recomp-ldn1-13.0.5", b"public"
    a, b, c, d = [P(lob, n, X, T.mods(), C) for n in ("La", "Lb", "Lc", "Ld")]
    for x in (a, b, c, d):
        x.join()
    key = 0x1234ABCD
    match = bytes((L.RBS_MATCH_TYPE,)) + b"M" * 40
    b.tx(L.RB_GROUP, struct.pack(">QQ", b.cookie, key) + b"\x53pads")
    time.sleep(0.2)
    a.tx(L.RB_GROUP, struct.pack(">QQ", a.cookie, key) + match)
    got = b.rx(L.RB_GROUP, 1.5)
    check("late: the MATCH reaches the group as before", got[4:] == match, got)
    time.sleep(0.2)
    c.tx(L.RB_GROUP, struct.pack(">QQ", c.cookie, key) + b"\x50hello")
    got = c.rx(L.RB_GROUP, 1.5)
    check("late: a game joining the group later gets that MATCH at once, from player 1", got[4:] == match and got[:4] == struct.pack(">I", a.ip), got)
    d.tx(L.RB_GROUP, struct.pack(">QQ", d.cookie, key + 1) + b"\x50hello")
    try:
        d.rx(L.RB_GROUP, 0.8)
        check("late: another group's game gets nothing", False)
    except AssertionError:
        check("late: another group's game gets nothing", True)
    for x in (a, b, c, d):
        x.tx(L.LEAVE, struct.pack(">Q", x.cookie))
    time.sleep(0.2)


# ---- 3.4 (2026-12-08): the Ranked Room's chat
def chat_log(x, secs=1.5):
    """the next HALL_CHAT_LOG: (epoch, latest, [(number, kind, name, text)])"""
    b = x.rx(L.HALL_CHAT_LOG, secs)
    ep, latest, n = struct.unpack_from(">IIB", b)
    o, out = 9, []
    for _ in range(n):
        seq, kind, ln = struct.unpack_from(">IBB", b, o)
        o += 6
        name = b[o:o + ln].decode()
        o += ln
        tl = b[o]
        text = b[o + 1:o + 1 + tl].decode()
        o += 1 + tl
        out.append((seq, kind, name, text))
    assert o == len(b), (o, len(b))
    return ep, latest, out


def chat_say(x, nonce, text):
    t = text.encode("utf-8")
    x.tx(L.HALL_CHAT, struct.pack(">QIB", x.cookie, nonce, len(t)) + t)


def chat_stay(x, code, seen, epoch):
    """a HALL of a game with the chat: + the last line it has and the epoch it knows"""
    x.tx(L.HALL, struct.pack(">QBI", x.cookie, L.H_STAY, 0) + code.ljust(5, b"\0") + struct.pack(">II", seen, epoch))


def none_chat(x, secs=0.5):
    try:
        x.rx(L.HALL_CHAT_LOG, secs)
        return False
    except AssertionError:
        return True


def run_chat(lob):
    X, C = b"ssbu-recomp-ldn1-13.0.5", b"public"
    a, b, c, d, m = (P(lob, n, X, T.mods(), C) for n in ("Ana", "Beto", "Viejo", "Dani", "Malo"))
    for x in (a, b, c, d, m):
        x.join()
    code = a.ask(L.H_MAKE)["code"]
    for x in (b, c, d, m):
        x.ask(L.H_STAY, 0, code)
    chat_stay(a, code, 0, 0)
    ep, latest, lines = chat_log(a)
    check("chat: a game with the chat learns the epoch (no lines yet)", ep != 0 and latest == 0 and lines == [], (ep, latest, lines))
    chat_stay(b, code, 0, ep)
    check("chat: nothing missing, nothing sent", none_chat(b))
    chat_stay(m, code, 0, ep)
    chat_say(a, 11, "  hola   ¿otra? 😀 ")
    chat_say(a, 11, "  hola   ¿otra? 😀 ")             # (sent 3 times by the game: once only)
    for x, who in ((a, "Ana"), (b, "Beto")):
        _, latest, lines = chat_log(x)
        check("chat: %s gets Ana's line, tidied (spaces, the emoji out)" % who, latest == 1 and lines == [(1, 0, "Ana", "hola ¿otra?")], lines)
    check("chat: the same nonce again is not a second line", none_chat(b))
    check("chat: an older game (no chat in its HALL) is sent nothing", none_chat(c))
    chat_say(a, 12, "otra vez")
    _, _, lines = chat_log(a)
    check("chat: a second line within 2 s: only Ana is told, not kept", lines == [(0, 2, "", "Too fast: one message every 2 seconds.")], lines)
    check("chat: ...and the others see nothing", none_chat(b, 0.3))
    time.sleep(2.1)
    chat_say(b, 21, "eres un pendejo jaja")
    _, latest, lines = chat_log(a)
    check("chat: a bad word shows as ****; the last 3 lines come with it", latest == 2 and lines[-1] == (2, 0, "Beto", "eres un ******* jaja") and lines[0][0] == 1, lines)
    chat_stay(d, code, 0, 0)                         # a game that just came: the lines so far
    _, _, lines = chat_log(d)
    check("chat: a game that comes in gets the lines so far", [x[0] for x in lines] == [1, 2], lines)
    chat_stay(a, code, 1, ep ^ 5)                    # (the lobby started again: another epoch) -> everything
    e2, _, lines = chat_log(a)
    check("chat: a game with another epoch gets every line again", e2 == ep and [x[0] for x in lines] == [1, 2], lines)
    time.sleep(2.1)
    while not none_chat(m, 0.2):                    # (the lines it was sent so far)
        pass
    chat_say(m, 31, "soy malo")
    _, _, lines = chat_log(m)
    check("chat: a muted player is told so; nobody else sees the line", lines == [(0, 2, "", "You are muted in the chat.")] and none_chat(a, 0.3), lines)


def lobby_up(cwd=None):
    """a lobby of its own for one test (the one Custom Room keeps everyone: tests would share it); the match starts as
    soon as both are ready (HALL_GO_AFTER 0)"""
    port = T.free_port()
    proc = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "ssbu_lobby.py"), "--bind", "127.0.0.1", "--port", str(port), "--stats", "0",
                             "--status-port", str(T.free_tcp_port()), "--search-secs", "30", "--match-secs", "60"],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, cwd=cwd, encoding="utf-8", errors="replace",
                            env=dict(os.environ, SSBU_LOBBY_HALL_READY_FOR="4", SSBU_LOBBY_HALL_GO_AFTER="0", PYTHONIOENCODING="utf-8"))
    lines = []
    threading.Thread(target=lambda: lines.extend(iter(proc.stdout.readline, "")), daemon=True).start()
    deadline = time.time() + 10
    while time.time() < deadline and not any("UDP" in l for l in lines) and proc.poll() is None:
        time.sleep(0.05)
    return proc, lines, ("127.0.0.1", port)


def main():
    global fails
    bad = []
    import tempfile
    tmp = tempfile.mkdtemp()
    with open(os.path.join(tmp, "chat_muted.json"), "w", encoding="utf-8") as f:
        f.write('["malo"]')                          # (no ladder here: the lobby keeps the file in its folder)
    for t in (run_chat, run, run_line, run_watch, run_many, run_late):
        proc, lines, lob = lobby_up(tmp if t is run_chat else None)
        try:
            t(lob)
        except Exception:
            fails += 1
            import traceback
            traceback.print_exc()
        finally:
            proc.terminate()
            proc.wait(5)
        b = [l for l in lines if "Traceback" in l or "Error" in l]
        if b:
            print("--- the lobby's output (last lines)")
            print("".join(lines[-40:]))
            bad += b
    fails_total = fails + len(bad)
    print("%d failed" % fails_total if fails_total else "all passed")
    sys.exit(1 if fails_total else 0)


if __name__ == "__main__":
    main()
