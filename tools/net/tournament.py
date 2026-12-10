#!/usr/bin/env python3
"""Tournaments of the lobby (ssbu_lobby.py --ladder-db): double elimination brackets that run by themselves.

Players are accounts (ladder.py: the ladder id, hex here). The organizer (the account that made the tournament) opens it,
players sign up, the seeding is proposed by ladder rating (unrated players last, in a random order) and the organizer can
change it by hand (move a player, or the modes rating / random / manual). Start builds the bracket: the winners bracket
(standard seed order, byes for a field that is not a power of two), the losers bracket (losers of each winners round drop
in, in alternating order to put off rematches), grand final and its reset when the losers-bracket player wins it.

The bracket is a fixed graph of sets whose two sides come from an entrant, a bye, the winner or the loser of an earlier
set; every state (who plays whom, byes, forfeits of disqualified players, the champion) is computed again from the
recorded results (resolve), so an organizer's correction or a DQ fixes everything after it by itself, and a result whose
players changed is dropped.

Each set is a best of N (rules: bo, bo_top8, bo_finals). Its games follow the competitive procedure: game 1, the two
players strike the starter stages (1-2-1 for five; who strikes first is drawn); later games, the winner of the last game
bans `bans` stages, the loser picks among the rest; the winner then picks a fighter first and the loser sees it before
confirming its own (ready / go). A game's result (from the two games' RESULT reports, see ssbu_lobby.py) moves the set on.

No network, no game content (stage and fighter names are the game's public internal names, used to address them).
Python 3.8+, standard library only."""
import hashlib
import json
import random
import time
import zlib

# (2026-12-05, owner: "the legal stages we already have") only the 8 stages the game's hall knows (runtime/net_relay.c
# k_legal_stages: their real ids and music): 5 starters, 3 counterpicks
STARTERS = ["battle_field", "end", "animal_village", "poke_stadium2", "animal_city"]
COUNTERPICKS = ["battle_field_s", "poke_kalos", "trail_castle"]
STAGE_NAMES = {"battle_field": "Battlefield", "battle_field_s": "Small Battlefield", "end": "Final Destination",
               "poke_stadium2": "Pokemon Stadium 2", "animal_village": "Smashville", "animal_city": "Town and City",
               "poke_kalos": "Kalos Pokemon League", "yoshi_story": "Yoshi's Story", "fox_lylatcruise": "Lylat Cruise",
               "trail_castle": "Hollow Bastion", "ff_cave": "Northern Cave", "dracula_castle": "Dracula's Castle",
               "fzero_bigblue": "Big Blue", "zelda_skyward": "Skyloft", "kirby_cave": "The Great Cave Offensive"}
FIGHTERS = {
    "mario": "Mario", "donkey": "Donkey Kong", "link": "Link", "samus": "Samus", "samusd": "Dark Samus", "yoshi": "Yoshi",
    "kirby": "Kirby", "fox": "Fox", "pikachu": "Pikachu", "luigi": "Luigi", "ness": "Ness", "captain": "Captain Falcon",
    "purin": "Jigglypuff", "peach": "Peach", "daisy": "Daisy", "koopa": "Bowser", "ice_climber": "Ice Climbers",
    "sheik": "Sheik", "zelda": "Zelda", "mariod": "Dr. Mario", "pichu": "Pichu", "falco": "Falco", "marth": "Marth",
    "lucina": "Lucina", "younglink": "Young Link", "ganon": "Ganondorf", "mewtwo": "Mewtwo", "roy": "Roy", "chrom": "Chrom",
    "gamewatch": "Mr. Game & Watch", "metaknight": "Meta Knight", "pit": "Pit", "pitb": "Dark Pit",
    "szerosuit": "Zero Suit Samus", "wario": "Wario", "snake": "Snake", "ike": "Ike", "ptrainer": "Pokemon Trainer",
    "pzenigame": "Pokemon Trainer", "pfushigisou": "Ivysaur", "plizardon": "Charizard", "diddy": "Diddy Kong", "lucas": "Lucas",
    "sonic": "Sonic", "dedede": "King Dedede", "pikmin": "Olimar", "lucario": "Lucario", "robot": "R.O.B.",
    "toonlink": "Toon Link", "wolf": "Wolf", "murabito": "Villager", "rockman": "Mega Man", "wiifit": "Wii Fit Trainer",
    "rosetta": "Rosalina & Luma", "littlemac": "Little Mac", "gekkouga": "Greninja", "palutena": "Palutena",
    "pacman": "Pac-Man", "reflet": "Robin", "shulk": "Shulk", "koopajr": "Bowser Jr.", "duckhunt": "Duck Hunt",
    "ryu": "Ryu", "ken": "Ken", "cloud": "Cloud", "kamui": "Corrin", "bayonetta": "Bayonetta", "inkling": "Inkling",
    "ridley": "Ridley", "simon": "Simon", "richter": "Richter", "krool": "King K. Rool", "shizue": "Isabelle",
    "gaogaen": "Incineroar", "miifighter": "Mii Brawler", "miiswordsman": "Mii Swordfighter", "miigunner": "Mii Gunner",
    "packun": "Piranha Plant", "jack": "Joker", "brave": "Hero", "buddy": "Banjo & Kazooie", "dolly": "Terry",
    "master": "Byleth", "tantan": "Min Min", "pickel": "Steve", "edge": "Sephiroth", "element": "Pyra / Mythra", "eflame_first": "Pyra", "elight_first": "Mythra", "flame_first": "Pyra", "light_first": "Mythra",
    "demon": "Kazuya", "trail": "Sora", "random": "Random"}


def hash40(s):
    """the game's hash of a name: crc32 | length << 32"""
    b = s.encode()
    return (len(b) << 32) | zlib.crc32(b)


_CHARA_BY_HASH = {hash40("ui_chara_" + k): v for k, v in FIGHTERS.items()}
_KEY_BY_HASH = {hash40("ui_chara_" + k): k for k in FIGHTERS}


def chara_key(chara):
    """the fighter's internal name ("mario") from a ui_chara id, or "" (the web page's icon file: icons/<key>.png)"""
    return _KEY_BY_HASH.get(chara & 0xffffffffff, "")


def chara_name(chara):
    """the fighter's name from a ui_chara id (0xc1 << 56 | hash40("ui_chara_<name>"); the game's own ids may carry more
    bits above the hash), or "" when it is not one of the fighters"""
    return _CHARA_BY_HASH.get(chara & 0xffffffffff, "")


RULES = {"bo": 3, "bo_top8": 5, "bo_finals": 5,      # (2026-12-05, owner: best of 3; top 8 and the finals best of 5)
         "bans": 3, "stocks": 3,      # (2026-12-07, owner: 3 bans after the first game)
         "starters": STARTERS, "counterpicks": COUNTERPICKS,
         "checkin": True,       # (2026-11-02) the organizer opens a check-in; who does not check in is left out at the start
         "rated": True,         # the games also count for the ladder (rating) (2026-12-05, owner: they count)
         "noshow": 300,         # s: a set ready this long with one player at the set-up and the other never seen: the first wins it (0: never)
         "noshow_first": 900,   # s: (2026-12-05, owner: 15 min for the first match, then 5) the same for a player's first set
         "start_at": 0,         # (2026-12-05) epoch s: the lobby starts it by itself then (0: the organizer starts it)
         "turn_for": 60,        # s: a stage strike / ban / pick not made by then is made by the lobby (the first stage left)
         "dc_back": 300,        # s: (2026-12-05) a player whose game lost the connection mid-game and is not back by then: that game is the other's
         "cut_for": 300,        # s: (2026-12-06, owner: 5 min) a game cut (disconnection, desync, a player left): the players choose
                                #    Play again / Dispute, the organizer or a mod decides a dispute; nobody by then: the lobby (cut_rule)
         "watch_wait": 60,      # s: (2026-12-06, owner: 1 min) both players ready: the game waits this long at most for the set's spectators
         "mods": []}            # (2026-12-06) account ids that may decide disputes and hold sets, as the organizer
MAX_ENTRANTS = 256
BYE = -1                          # a side with no player


def seed_order(size):
    """[1-based seeds in bracket order] for a power of two: 1 v size, size/2 v size/2+1, ... (1 and 2 meet last)"""
    order = [1, 2]
    while len(order) < size:
        n = len(order) * 2
        order = [x for s in order for x in (s, n + 1 - s)]
    return order


def strike_counts(n):
    """strikes per turn to leave one of n stages: [1, 2, 2, ..., rest] (five: 1-2-1)"""
    out, left = [], n - 1
    if left > 0:
        out.append(1)
        left -= 1
    while left > 0:
        c = min(2, left)
        out.append(c)
        left -= c
    return out


class Error(Exception):
    """a refused action (the text says why, for the player)"""


class Tournament:
    def __init__(self, tid, name, organizer, rules=None, salt=None, now=time.time):
        self.id, self.name, self.organizer, self.now = tid, name, organizer, now
        self.rules = dict(RULES)
        self.rules.update(rules or {})
        self.rules["mods"] = list(self.rules.get("mods") or [])      # (its own list: RULES' is shared)
        # (2026-12-07, owner: Lylat Cruise, Yoshi's Story and Northern Cave are not legal) the stage lists are always the
        # game's legal ones: tournaments saved with the old lists (Primer Torneo, ladder sets) showed and offered them
        self.rules["starters"], self.rules["counterpicks"] = list(STARTERS), list(COUNTERPICKS)
        self.state = "signup"        # signup -> (checkin ->) running -> done (or cancelled)
        self.entrants = []            # [{"pid", "name", "rating" (None: unrated), "dq", "in" (checked in)}] in seed order
        self.seed_mode = "rating"
        self.salt = salt if salt is not None else random.getrandbits(32)
        self.sets = []                # the bracket's graph (start): {"id", "br" W / L / G, "round", "src": [src, src]}
        self.results = {}             # set id (str) -> {"players": [a, b], "games": [...], "winner": side, "by": "games" / "organizer"}
        self.procs = {}               # set id (str) -> the procedure of its next game (stages, fighters)
        self.version = 1              # every change (the lobby resends the bracket when it changes)
        self.created = now()
        self.view = []                # (resolve) per set: {"p": [a, b], "state", "winner", "loser"}
        self.ready_at = {}            # set id (str) -> when it became ready (the no-show rule; not saved: a restart starts it again)

    # ---- sign-up and seeding
    def changed(self):
        self.version += 1

    def find(self, pid):
        for i, e in enumerate(self.entrants):
            if e["pid"] == pid:
                return i
        return -1

    def sign_up(self, pid, name, rating=None):
        if self.state not in ("signup", "checkin"):
            raise Error("sign-ups are closed")
        i = self.find(pid)
        if i >= 0:
            self.entrants[i]["name"] = name
            return
        if len(self.entrants) >= MAX_ENTRANTS:
            raise Error("the tournament is full (%d players)" % MAX_ENTRANTS)
        self.entrants.append({"pid": pid, "name": name, "rating": rating, "dq": False, "in": self.state == "checkin"})
        self.reseed()
        self.changed()

    def withdraw(self, pid):
        i = self.find(pid)
        if i < 0:
            raise Error("not signed up")
        if self.state in ("signup", "checkin"):
            del self.entrants[i]
            self.changed()
        else:
            self.dq(i)

    def open_checkin(self):
        """the organizer opens the check-in: signed-up players confirm they are here (late sign-ups are checked in)"""
        if self.state != "signup":
            raise Error("the check-in is open already" if self.state == "checkin" else "the bracket is made already")
        self.state = "checkin"
        self.changed()

    def check_in(self, pid):
        i = self.find(pid)
        if i < 0:
            raise Error("not signed up")
        if self.state != "checkin":
            raise Error("the check-in is not open")
        if not self.entrants[i].get("in"):
            self.entrants[i]["in"] = True
            self.changed()

    def reseed(self):
        if self.seed_mode == "rating":
            rnd = random.Random(self.salt)
            unrated = [e for e in self.entrants if e["rating"] is None]
            rnd.shuffle(unrated)
            self.entrants = sorted((e for e in self.entrants if e["rating"] is not None), key=lambda e: -e["rating"]) + unrated
        elif self.seed_mode == "random":
            rnd = random.Random(self.salt)
            self.entrants.sort(key=lambda e: e["pid"])
            rnd.shuffle(self.entrants)

    def refresh_ratings(self, rating_of):
        """(2026-12-09, owner: "the rating seeding is the rating they signed up with, not the current one") every entrant's
        rating read again (rating_of(pid): the ladder's now, None = unrated) and, in rating mode, the seeds again. Only
        before the bracket is made. Returns True when anything changed."""
        if self.state not in ("signup", "checkin"):
            return False
        before = [(e["pid"], e["rating"]) for e in self.entrants]
        for e in self.entrants:
            r = rating_of(e["pid"])
            e["rating"] = round(r, 1) if r is not None else None
        if self.seed_mode == "rating":
            self.reseed()
        if [(e["pid"], e["rating"]) for e in self.entrants] == before:
            return False
        self.changed()
        return True

    def set_seed_mode(self, mode):
        if self.state not in ("signup", "checkin"):
            raise Error("the bracket is made already")
        if mode not in ("rating", "random", "manual"):
            raise Error("unknown seeding mode")
        self.seed_mode = mode
        if mode == "random":
            self.salt = random.getrandbits(32)
        self.reseed()
        self.changed()

    def move(self, i, j):
        """entrant i to seed position j (0 = seed 1): the seeding becomes manual"""
        if self.state not in ("signup", "checkin"):
            raise Error("the bracket is made already")
        if not (0 <= i < len(self.entrants) and 0 <= j < len(self.entrants)):
            raise Error("no such seed")
        self.entrants.insert(j, self.entrants.pop(i))
        self.seed_mode = "manual"
        self.changed()

    # ---- the bracket
    def start(self):
        if self.state not in ("signup", "checkin"):
            raise Error("already started")
        if getattr(self, "rating_of", None):           # (2026-12-09) the seeds by the ratings of now (the lobby sets rating_of)
            self.refresh_ratings(self.rating_of)
        if self.state == "checkin":                   # (the ones who did not check in are left out)
            self.entrants = [e for e in self.entrants if e.get("in")]
        if len(self.entrants) < 2:
            raise Error("at least 2 players are needed")
        if self.is_ladder():                          # (2026-11-03) a ladder match: one set between its two players, no bracket
            if len(self.entrants) != 2:
                raise Error("a ladder match has two players")
            self.sets, self.state = [{"id": 0, "br": "W", "round": 1, "src": [["E", 0], ["E", 1]]}], "running"
            self.results, self.procs = {}, {}
            self.resolve()
            self.changed()
            return
        n = len(self.entrants)
        size = 2
        while size < n:
            size *= 2
        k = size.bit_length() - 1
        sets = []

        def add(br, rnd, a, b):
            sets.append({"id": len(sets), "br": br, "round": rnd, "src": [a, b]})
            return len(sets) - 1

        order = seed_order(size)
        slot = [["E", s - 1] if s <= n else ["BYE"] for s in order]
        w = [[add("W", 1, slot[2 * i], slot[2 * i + 1]) for i in range(size // 2)]]
        for r in range(2, k + 1):
            prev = w[-1]
            w.append([add("W", r, ["W", prev[2 * i]], ["W", prev[2 * i + 1]]) for i in range(len(prev) // 2)])
        if k >= 2:
            lr = 1
            lprev = [add("L", lr, ["L", w[0][2 * i]], ["L", w[0][2 * i + 1]]) for i in range(len(w[0]) // 2)]
            for r in range(2, k + 1):
                drop = w[r - 1] if r % 2 else list(reversed(w[r - 1]))     # (every other round reversed: fewer rematches)
                lr += 1
                lprev = [add("L", lr, ["W", lprev[i]], ["L", drop[i]]) for i in range(len(lprev))]
                if r < k:
                    lr += 1
                    lprev = [add("L", lr, ["W", lprev[2 * i]], ["W", lprev[2 * i + 1]]) for i in range(len(lprev) // 2)]
            lchamp = ["W", lprev[0]]
        else:
            lchamp = ["L", w[0][0]]
        g1 = add("G", 1, ["W", w[-1][0]], lchamp)
        add("G", 2, ["W", g1], ["L", g1])             # (the reset: played only when the losers-bracket player won g1)
        self.sets, self.state = sets, "running"
        self.results, self.procs = {}, {}
        self.resolve()
        self.changed()

    def best_of(self, s):
        if s["br"] == "G":
            return self.rules["bo_finals"]
        same = [x for x in self.sets if x["br"] == s["br"] and x["round"] == s["round"]]
        last = max(x["round"] for x in self.sets if x["br"] == s["br"])
        if s["round"] == last:
            return self.rules["bo_finals"]               # winners final, losers final
        return self.rules["bo_top8"] if len(same) <= 2 else self.rules["bo"]

    def resolve(self):
        """who plays whom now, from the results (and drop the results whose players changed)"""
        view = []

        def side(src):
            if src[0] == "E":
                return src[1]
            if src[0] == "BYE":
                return BYE
            v = view[src[1]]
            return v["winner"] if src[0] == "W" else v["loser"]

        for s in self.sets:
            sid = str(s["id"])
            p = [side(s["src"][0]), side(s["src"][1])]
            v = {"p": p, "state": "waiting", "winner": None, "loser": None, "bo": self.best_of(s)}
            if s["br"] == "G" and s["round"] == 2:
                g1 = view[s["id"] - 1]
                over = g1["state"] in ("done", "forfeit", "bye")
                if not (g1["state"] == "done" and g1["winner"] == g1["p"][1]):     # (reset only when the losers' side won it)
                    v["state"] = "skipped" if over else "waiting"
                    v["p"] = [None, None]
                    self.results.pop(sid, None)
                    self.procs.pop(sid, None)
                    view.append(v)
                    continue
            r = self.results.get(sid)
            if r is not None and r["players"] != p:
                del self.results[sid]
                self.procs.pop(sid, None)
                r = None
            if None in p:
                pass
            elif BYE in p or any(self.entrants[x]["dq"] for x in p if x != BYE):
                live = [x for x in p if x != BYE and not self.entrants[x]["dq"]]
                if r is not None and r.get("by") == "organizer":
                    v["state"], v["winner"], v["loser"] = "done", p[r["winner"]], p[1 - r["winner"]]
                else:
                    v["state"] = "bye" if BYE in p else "forfeit"
                    v["winner"] = live[0] if live else BYE
                    v["loser"] = next((x for x in p if x != v["winner"]), BYE)
                    self.procs.pop(sid, None)
            elif r is not None and r.get("winner") is not None:
                v["state"], v["winner"], v["loser"] = "done", p[r["winner"]], p[1 - r["winner"]]
            else:
                v["state"] = "playing" if r and r["games"] else "ready"
            view.append(v)
        self.view = view
        for i, v in enumerate(view):
            k = str(i)
            if v["state"] in ("ready", "playing"):
                self.ready_at.setdefault(k, self.now())
            else:
                self.ready_at.pop(k, None)
        if self.sets and self.state in ("running", "done"):
            self.state = "done" if view[-1]["state"] in ("done", "skipped", "forfeit", "bye") else "running"

    def is_ladder(self):
        """(2026-11-03) a ladder match (the lobby's ladder queue paired its two players): one set, no bracket"""
        return self.rules.get("kind") == "ladder"

    def champion(self):
        """the winner (entrant), once the tournament is over"""
        if self.state != "done":
            return None
        if len(self.view) == 1:                       # (a ladder match)
            return self.view[0]["winner"]
        g1, g2 = self.view[-2], self.view[-1]
        return g2["winner"] if g2["state"] != "skipped" else g1["winner"]

    def standings(self):
        """[(place, entrant)] of the players placed so far: the champion, then by how late they were knocked out (a
        loss in the losers bracket or the grand final); players knocked out in the same round share a place"""
        if len(self.sets) == 1:                       # (a ladder match: the winner, then the loser)
            v = self.view[0]
            return [(1, v["winner"]), (2, v["loser"])] if v["state"] in ("done", "forfeit") and v["loser"] not in (None, BYE) else []
        depth = {}
        for i, s in enumerate(self.sets):
            v = self.view[i]
            if s["br"] == "W" or v["state"] not in ("done", "forfeit", "bye") or v["loser"] in (None, BYE):
                continue
            if s["br"] == "G" and s["round"] == 1 and v["winner"] == v["p"][1] and v["state"] == "done":
                continue                              # (the winners' side lost g1: the reset decides)
            depth[v["loser"]] = (1 if s["br"] == "L" else 2, s["round"])
        champ = self.champion()
        out = [(1, champ)] if champ not in (None, BYE) else []
        alive = sum(1 for i in range(len(self.entrants)) if i not in depth and i != champ)
        for e, d in sorted(depth.items(), key=lambda kv: kv[1], reverse=True):
            better = sum(1 for x in depth.values() if x > d)
            out.append((1 + len(out[:1] if champ not in (None, BYE) else []) + alive + better, e))
        return out

    def set_of(self, entrant):
        """the set entrant plays now (ready / playing), or None"""
        for i, v in enumerate(self.view):
            if v["state"] in ("ready", "playing") and entrant in v["p"]:
                return self.sets[i]["id"]
        return None

    def dq(self, i):
        if not 0 <= i < len(self.entrants):
            raise Error("no such player")
        if self.state in ("signup", "checkin"):
            del self.entrants[i]
        else:
            self.entrants[i]["dq"] = True
            self.resolve()
        self.changed()

    def override(self, sid, winner, by="organizer"):
        """the organizer's result for set sid: winner 0 / 1 (side), or None to clear it (the set is played again).
        by: "organizer", or (the lobby's ladder: the other player's game left) "left\""""
        if not 0 <= sid < len(self.sets):
            raise Error("no such set")
        v = self.view[sid]
        if None in v["p"] or v["state"] == "skipped":
            raise Error("that set has no players yet")
        if winner is None:
            self.results.pop(str(sid), None)
        else:
            r = self.results.setdefault(str(sid), {"players": v["p"], "games": [], "winner": None})
            r["winner"], r["by"], r["players"] = winner, by, v["p"]
        self.procs.pop(str(sid), None)
        self.resolve()
        self.changed()

    def cancel(self):
        self.state = "cancelled"
        self.changed()

    def set_noshow(self, minutes):
        """(2026-11-03) the organizer changes the no-show time (minutes, 0: never) at any time before the end; a set
        already waiting is judged with the new time (its clock started when it became ready)"""
        if self.state in ("done", "cancelled"):
            raise Error("the tournament is over")
        minutes = int(minutes)
        if not 0 <= minutes <= 120:
            raise Error("0 to 120 minutes")
        self.rules["noshow"] = minutes * 60
        self.changed()

    def feature(self, sid, code):
        """(2026-11-02) the organizer puts set sid on stream: its players play it in the Battle Arena whose code is `code`
        (the game's Online menu; spectators watch it there). "" takes it off."""
        if not 0 <= sid < len(self.sets):
            raise Error("no such set")
        code = "".join(ch for ch in str(code or "").upper() if ch.isalnum())[:8]
        f = self.rules.setdefault("featured", {})
        if code:
            f[str(sid)] = code
        else:
            f.pop(str(sid), None)
        self.changed()

    def featured(self, sid):
        return self.rules.get("featured", {}).get(str(sid), "")

    # ---- the games of a set: stages, fighters, results
    def needed(self, sid):
        return self.view[sid]["bo"] // 2 + 1

    def score(self, sid):
        r = self.results.get(str(sid))
        games = r["games"] if r else []
        return [sum(1 for g in games if g["winner"] == 0), sum(1 for g in games if g["winner"] == 1)]

    def proc(self, sid):
        """the procedure of set sid's next game (made when first asked)"""
        key = str(sid)
        if self.view[sid]["state"] not in ("ready", "playing"):
            return None
        p = self.procs.get(key)
        if p is not None:
            return p
        r = self.results.get(key)
        games = r["games"] if r else []
        n = len(games) + 1
        starters, cps = list(self.rules["starters"]), list(self.rules["counterpicks"])
        if n == 1:
            first = int(hashlib.sha256(b"%d:%d" % (self.salt, sid)).hexdigest(), 16) & 1
            counts = strike_counts(len(starters))
            p = {"game": n, "phase": "strike" if counts else "chars", "pool": starters, "struck": [], "counts": counts, "step": 0,
                 "turn": first, "left": counts[0] if counts else 0, "stage": None if counts else starters[0]}
        else:
            w = games[-1]["winner"]
            pool = starters + [c for c in cps if c not in starters]
            bans = min(self.rules["bans"], len(pool) - 1)
            p = {"game": n, "phase": "ban" if bans else "pick", "pool": pool, "struck": [], "counts": [], "step": 0,
                 "turn": w if bans else 1 - w, "left": bans, "stage": None, "last_winner": w}
        p.update({"ready": [None, None], "seq": 0, "turn_at": self.now()})
        self.procs[key] = p
        return p

    def side_of(self, sid, entrant):
        p = self.view[sid]["p"]
        if entrant not in p:
            raise Error("not your set")
        return p.index(entrant)

    def stage_step(self, sid, entrant, stage):
        """a strike, ban or pick of stage by entrant in set sid"""
        side = self.side_of(sid, entrant)
        p = self.proc(sid)
        if p is None or p["phase"] not in ("strike", "ban", "pick"):
            raise Error("no stage to choose now")
        if p["turn"] != side:
            raise Error("it is the other player's turn")
        if stage not in p["pool"] or stage in p["struck"]:
            raise Error("that stage cannot be chosen")
        if p["phase"] == "pick":
            p["stage"], p["phase"] = stage, "chars"
        else:
            p["struck"].append(stage)
            p["left"] -= 1
            p["turn_at"] = self.now()
            if p["phase"] == "strike":
                rest = [s for s in p["pool"] if s not in p["struck"]]
                if len(rest) == 1:
                    p["stage"], p["phase"] = rest[0], "chars"
                elif p["left"] == 0:
                    p["step"] += 1
                    p["turn"], p["left"] = 1 - p["turn"], p["counts"][p["step"]]
            elif p["left"] == 0:                      # (bans done: the loser of the last game picks)
                p["phase"], p["turn"] = "pick", 1 - p["last_winner"]
        p["turn_at"] = self.now()
        self.changed()

    def turn_left(self, sid):
        """seconds left for the stage step of set sid (None: no stage step now, or no limit)"""
        p = self.procs.get(str(sid))
        if p is None or p["phase"] not in ("strike", "ban", "pick") or not self.rules.get("turn_for"):
            return None
        return max(0, int(self.rules["turn_for"] - (self.now() - p.get("turn_at", self.now()))))

    def sweep(self):
        """the clock: a stage step not made in time is made for the player (the first stage left); a set ready for
        rules["noshow"] s with one player seen at the set-up and the other never: the first wins it (by "noshow"; the
        organizer can clear it). Returns [(sid, what)] of what it did (the lobby logs it and sends the new state)."""
        out = []
        if self.state != "running":
            return out
        for i, v in enumerate(self.view):
            if v["state"] not in ("ready", "playing"):
                continue
            key = str(i)
            p = self.procs.get(key)
            dl = self.dc_left(i)
            if dl is not None and dl[1] == 0:           # (2026-12-05) not back in time: that game is the other player's
                side = dl[0]
                p.pop("dc_wait", None)
                self.set_log(i, "%s did not come back in time: the game is %s's" % (self.side_name(i, side), self.side_name(i, 1 - side)))
                self.game_result(i, 1 - side, note="%s did not come back after a disconnection" % self.side_name(i, side))
                out.append((i, "%s did not come back: the game is the other's" % self.side_name(i, side)))
                continue
            if self.cut_left(i) == 0:                    # (2026-12-06) a cut game nobody decided: the lobby's rule
                what, _ = self.auto_cut(i)
                if what:
                    out.append((i, what))
                continue
            if self.turn_left(i) == 0:
                rest = [x for x in p["pool"] if x not in p["struck"]]
                if rest:
                    self.stage_step(i, v["p"][p["turn"]], rest[0])
                    out.append((i, "a stage step timed out: %s" % rest[0]))
            left = self.noshow_left(i)
            if left is None:
                continue
            if left[0] == 0:
                w = left[1]
                rnd = w is None                          # (2026-12-05, owner: neither came: one goes on, at random)
                if rnd and self.is_ladder():             # (a ladder match counts for the rating: no winner by chance there)
                    continue
                if rnd:
                    w = random.SystemRandom().randrange(2)
                r = self.results.setdefault(key, {"players": v["p"], "games": [], "winner": None})
                r["winner"], r["by"], r["players"] = w, "noshow", v["p"]
                self.procs.pop(key, None)
                self.resolve()
                self.changed()
                if rnd:
                    self.set_log(i, "neither player showed up in time: %s goes on, drawn at random" % self.entrants[v["p"][w]]["name"])
                out.append((i, ("no-show of both: %s goes on, drawn at random" if rnd else "no-show: %s wins the set") % self.entrants[v["p"][w]]["name"]))
        return out

    def noshow_for(self, sid):
        """the no-show time of set sid: rules["noshow_first"] when one of its players has played no set yet (its first
        match), else rules["noshow"]; 0: never"""
        ns = self.rules.get("noshow") or 0
        if not ns:
            return 0
        for e in self.view[sid]["p"]:
            if e is None or e == BYE:
                continue
            if not any(j != sid and e in w["p"] and w["state"] in ("done", "forfeit") and BYE not in w["p"] for j, w in enumerate(self.view)):
                return self.rules.get("noshow_first", ns) or ns
        return ns

    def noshow_left(self, sid):
        """(seconds left, the side that came; None: neither came yet) while set sid waits for its players (no game
        played yet, not both seen at the set-up), else None"""
        v = self.view[sid]
        r = self.results.get(str(sid))
        ns = self.noshow_for(sid)
        p = self.proc(sid) if ns and v["state"] == "ready" and not (r and r["games"]) else None      # (made now when nobody looked yet)
        if not ns or v["state"] != "ready" or (r and r["games"]) or p is None:
            return None
        seen = p.setdefault("seen", [False, False])
        for k in (0, 1):
            if p["ready"][k] is not None:
                seen[k] = True
        if seen.count(True) == 2:
            return None
        return max(0, int(ns - (self.now() - self.ready_at.get(str(sid), self.now())))), seen.index(True) if True in seen else None

    def set_start(self, at):
        """(2026-12-05) the organizer's start time (epoch s; 0: none, it starts it by hand); the lobby starts it then"""
        if self.state not in ("signup", "checkin"):
            raise Error("already started")
        at = int(at or 0)
        if at and not self.now() - 60 < at < self.now() + 90 * 86400:
            raise Error("the start time must be in the next 90 days")
        self.rules["start_at"] = at
        self.changed()

    def seen_at_setup(self, sid, entrant):
        """entrant came to the set-up of set sid (its game asked to play): it is not a no-show"""
        p = self.proc(sid)
        if p is not None:
            p.setdefault("seen", [False, False])[self.side_of(sid, entrant)] = True

    def ready(self, sid, entrant, chara, confirm=False):
        """entrant is at the set-up with fighter chara (ui_chara id): ready to play the next game. confirm: it saw the
        other player's fighter (the loser of the last game, after the winner chose)"""
        side = self.side_of(sid, entrant)
        p = self.proc(sid)
        if p is not None and p["phase"] == "playing":
            raise Error("this game is being played")
        if p is not None and p["phase"] == "review":
            raise Error("this game is in review by the organizer")
        if p is not None and p["phase"] == "cut":
            raise Error("the last game was cut: choose Play again or Dispute first")
        if p is None or p["phase"] not in ("chars", "go"):
            raise Error("the stage is not chosen yet")
        old = p["ready"][side]
        if old is None or old["chara"] != chara or (confirm and not old["confirm"]):
            p["seq"] += 1
            p["ready"][side] = {"chara": chara, "at": p["seq"], "confirm": bool(confirm)}
            p["phase"] = "chars"
            p["phase"] = "go" if self.go(sid) else "chars"
            self.changed()

    def unready(self, sid, entrant):
        """entrant left the set-up (went back to change its fighter)"""
        side = self.side_of(sid, entrant)
        p = self.proc(sid)
        if p is not None and p["phase"] in ("chars", "go") and p["ready"][side] is not None:
            p["ready"][side] = None
            p["phase"] = "chars"
            self.changed()

    # ---- (2026-12-05, owner: "a game is cut, the internet drops, or it cannot be reported: think what to do") the set
    # never gets stuck: a replay, a game given to one player, or the organizer's decision; every step goes in the set's log
    def set_log(self, sid, text):
        """a line in set sid's history (the players and the organizer see it); returns the set's result record"""
        r = self.results.setdefault(str(sid), {"players": self.view[sid]["p"], "games": [], "winner": None, "by": "games"})
        r.setdefault("log", []).append([int(self.now()), text[:160]])
        del r["log"][:-20]
        return r

    def side_name(self, sid, side):
        e = self.view[sid]["p"][side]
        return self.entrants[e]["name"] if e is not None and 0 <= e < len(self.entrants) else "?"

    def replay(self, sid, why):
        """the game being set up or played is played again (same stage; the fighters chosen again)"""
        p = self.proc(sid)
        if p is None:
            return
        if p["phase"] not in ("strike", "ban", "pick"):
            p["phase"] = "chars" if p.get("stage") else p["phase"]
        p["ready"] = [None, None]
        p.pop("review", None)
        self.set_log(sid, "game %d played again: %s" % (p["game"], why))
        self.changed()

    def disconnect(self, sid, side, now=None):
        """side's game lost the connection during a game of set sid. The first time in the set: the game is played again
        once that player is back (rules dc_back s at most, then it is the other's: sweep); the second time: that game is
        the other's at once. Returns ("replay", None) or ("lost", game_result's answer)."""
        r = self.set_log(sid, "%s lost the connection" % self.side_name(sid, side))
        dc = r.setdefault("dc", [0, 0])
        dc[side] += 1
        if dc[side] >= 2:
            self.set_log(sid, "%s lost the connection a second time in this set: the game is %s's" % (self.side_name(sid, side), self.side_name(sid, 1 - side)))
            return "lost", self.game_result(sid, 1 - side, note="a second disconnection of %s" % self.side_name(sid, side))
        self.replay(sid, "%s lost the connection" % self.side_name(sid, side))
        p = self.proc(sid)
        if p is not None and self.rules.get("dc_back"):
            p["dc_wait"] = [side, self.now() if now is None else now]
            self.changed()
        return "replay", None

    def back(self, sid, side):
        """the player who lost the connection is back on the lobby: no clock any more (the game is played again)"""
        p = self.procs.get(str(sid))
        if p is not None and p.get("dc_wait") and p["dc_wait"][0] == side:
            p.pop("dc_wait")
            self.set_log(sid, "%s is back%s" % (self.side_name(sid, side), "" if p.get("phase") in ("cut", "review") else ": the game is played again"))
            self.changed()
            return True
        return False

    def dc_left(self, sid):
        """(side, seconds left) of a disconnected player's clock in set sid, or None"""
        p = self.procs.get(str(sid))
        if p is None or not p.get("dc_wait"):
            return None
        side, since = p["dc_wait"]
        return side, max(0, int(self.rules.get("dc_back", 300) - (self.now() - since)))

    def dispute(self, sid, info):
        """the two games' results of a game disagree (each says another winner): the game waits for the organizer"""
        p = self.proc(sid)
        if p is None:
            return
        p["phase"], p["ready"], p["review"] = "review", [None, None], info
        r = self.set_log(sid, "game %d: the two games disagree on the winner: in review by the organizer" % p["game"])
        r["flag"] = True
        self.changed()

    def hold(self, sid, why="paused by the organizer"):
        """the organizer stops set sid (until decide)"""
        p = self.proc(sid)
        if p is None:
            raise Error("that set is not being played")
        p["phase"], p["ready"], p["review"] = "review", [None, None], {"why": why}
        self.set_log(sid, "game %d: %s" % (p["game"], why))
        self.changed()

    def decide(self, sid, how):
        """the organizer on set sid's current game: how 0 / 1 = that side wins it, -1 = it is played again. Clears the flag."""
        p = self.proc(sid)
        if p is None:
            raise Error("that set is not being played")
        r = self.results.get(str(sid)) or {}
        r.pop("flag", None)
        if p.get("cut"):                                 # (2026-12-06) a cut game: its choice is over
            self.end_cut(sid)
        if how in (0, 1):
            p.pop("review", None)
            p.pop("dc_wait", None)
            self.set_log(sid, "the organizer gave game %d to %s" % (p["game"], self.side_name(sid, how)))
            return self.game_result(sid, how, note="the organizer's decision")
        if p["phase"] == "review":
            p["phase"] = "chars"
        p.pop("dc_wait", None)
        self.replay(sid, "the organizer's decision")
        return "game"

    PROBLEMS = ("lag", "wrong stage or rules", "cheating", "other")

    def problem(self, sid, side, reason):
        """a player of set sid reports a problem (PROBLEMS[reason]): flagged for the organizer; the set goes on"""
        why = self.PROBLEMS[reason] if 0 <= reason < len(self.PROBLEMS) else self.PROBLEMS[-1]
        r = self.set_log(sid, "%s reported a problem: %s" % (self.side_name(sid, side) if side in (0, 1) else "the lobby", why))
        r["flag"] = True
        self.changed()

    # ---- (2026-12-06, owner, after tournament 1) a game cut before its end (a disconnection, a desync, a player who left,
    # one result missing): the two players choose Play again or Dispute. Both Play again: it is played again. A dispute
    # goes to the organizer and the mods (decide). Nobody decided after rules["cut_for"] s (or nobody of them is online:
    # the lobby says so with auto_cut): the lobby decides by cut_rule. Whoever caused it is known when only one game lost
    # the lobby, said the other went silent or stopped sending moves, or lost its controller (ssbu_lobby.py t_culprit).
    CHOICES = (None, "play again", "dispute")

    def is_staff(self, pid):
        """the organizer or one of its mods: they decide disputes and hold sets"""
        return pid is not None and (pid == self.organizer or pid in self.rules.get("mods", []))

    def set_mod(self, pid, name, on):
        """the organizer adds (on) or takes away a mod (an account id; name for the log)"""
        mods = self.rules.setdefault("mods", [])
        if pid == self.organizer:
            raise Error("the organizer can already decide")
        if on and pid not in mods:
            if len(mods) >= 8:
                raise Error("8 mods at most")
            mods.append(pid)
        elif not on and pid in mods:
            mods.remove(pid)
        names = self.rules.setdefault("mod_names", {})
        if on:
            names[pid] = name[:32]
        else:
            names.pop(pid, None)
        self.changed()

    def cut(self, sid, why, stocks=None, culprit=None, gone=False):
        """game of set sid cut before its end. stocks: [side 0, side 1] left at the cut (None: unknown); culprit: the side
        that caused it (None: nobody known); gone: the culprit's game left the lobby (its clock, rules dc_back). A culprit
        who already cut a game of this set loses this one at once. Returns ("cut", None) or ("lost", game_result's answer)."""
        p = self.proc(sid)
        if p is None:
            raise Error("that set is not being played")
        old = p.get("cut")
        if old and old.get("game") == p["game"] and p["phase"] in ("cut", "review"):
            # (the same game reported again: the game that stayed sends its result after the lobby saw the other one leave)
            if not old.get("stocks") and stocks:
                old["stocks"] = list(stocks)
            if old.get("culprit") is None and culprit in (0, 1):
                old["culprit"] = culprit
            self.changed()
            return "cut", None
        r = self.set_log(sid, "game %d cut: %s" % (p["game"], why))
        if culprit in (0, 1):
            dc = r.setdefault("dc", [0, 0])
            dc[culprit] += 1
            if dc[culprit] >= 2:
                self.set_log(sid, "%s caused a second cut in this set: the game is %s's" % (self.side_name(sid, culprit), self.side_name(sid, 1 - culprit)))
                return "lost", self.game_result(sid, 1 - culprit, note="a second cut caused by %s" % self.side_name(sid, culprit))
        p["phase"], p["ready"] = "cut", [None, None]
        p.pop("review", None)
        p["cut"] = {"why": why[:80], "stocks": list(stocks) if stocks else None, "culprit": culprit, "at": self.now(),
                    "choice": [None, None], "game": p["game"]}
        if gone and culprit in (0, 1) and self.rules.get("dc_back"):
            p["dc_wait"] = [culprit, self.now()]
        self.changed()
        return "cut", None

    def cut_left(self, sid):
        """seconds left before the lobby decides set sid's cut game (or None: no cut game)"""
        p = self.procs.get(str(sid))
        c = p and p.get("cut")
        if not c or p["phase"] not in ("cut", "review"):
            return None
        return max(0, int(self.rules.get("cut_for", 300) - (self.now() - c["at"])))

    def cut_choice(self, sid, side, choice):
        """side of set sid chooses for its cut game: 1 Play again, 2 Dispute. Returns "replay", "review" or None (waits)."""
        p = self.proc(sid)
        if p is None or p["phase"] not in ("cut", "review") or not p.get("cut"):
            raise Error("no game of your set waits for your choice")
        if choice not in (1, 2):
            raise Error("unknown choice")
        c = p["cut"]
        if c["choice"][side] == choice:
            return None
        if p["phase"] == "review" and choice == 1:
            raise Error("it is in review: the organizer or a mod decides")
        c["choice"][side] = choice
        self.set_log(sid, "%s chose: %s" % (self.side_name(sid, side), self.CHOICES[choice]))
        if choice == 2:
            p["phase"], p["review"] = "review", {"why": "%s disputed the cut game (%s)" % (self.side_name(sid, side), c["why"])}
            r = self.results.get(str(sid))
            r["flag"] = True
            self.changed()
            return "review"
        if c["choice"] == [1, 1]:
            self.end_cut(sid)
            self.replay(sid, "both players chose to play it again")
            return "replay"
        self.changed()
        return None

    def end_cut(self, sid):
        p = self.procs.get(str(sid)) or {}
        p.pop("cut", None)
        p.pop("review", None)
        if p.get("phase") in ("cut", "review"):
            p["phase"] = "chars" if p.get("stage") else "strike"
        (self.results.get(str(sid)) or {}).pop("flag", None)

    def cut_rule(self, sid):
        """(owner's rule) the lobby's decision on set sid's cut game: (winning side or None for a replay, why)"""
        p = self.procs.get(str(sid)) or {}
        c = p.get("cut") or {}
        st, cul, full = c.get("stocks"), c.get("culprit"), self.rules.get("stocks", 3)
        if not st or st[0] is None or st[1] is None:
            return None, "the stocks at the cut are unknown"
        if st[0] >= full and st[1] >= full:
            return None, "no stock had been lost yet"
        if cul in (0, 1):
            if st[cul] <= st[1 - cul]:
                return 1 - cul, "%s caused the cut while %s (%d - %d stocks)" % (self.side_name(sid, cul), "tied" if st[0] == st[1] else "behind", st[cul], st[1 - cul])
            return None, "%s caused the cut while ahead (%d - %d stocks)" % (self.side_name(sid, cul), st[cul], st[1 - cul])
        if st[0] != st[1]:
            w = 0 if st[0] > st[1] else 1
            return w, "nobody caused it: %s had more stocks (%d - %d)" % (self.side_name(sid, w), st[w], st[1 - w])
        return None, "nobody caused it and the stocks were even (%d - %d)" % (st[0], st[1])

    def auto_cut(self, sid, why="nobody decided in time"):
        """the lobby decides set sid's cut game by cut_rule. Returns (what happened for the log, game_result's answer or None)."""
        w, rule = self.cut_rule(sid)
        p = self.procs.get(str(sid)) or {}
        if not p.get("cut"):
            return None, None
        self.end_cut(sid)
        if w is None:
            self.replay(sid, "%s; the lobby's rule: played again (%s)" % (why, rule))
            return "played again by the lobby's rule (%s)" % rule, None
        p.pop("dc_wait", None)
        self.set_log(sid, "%s; the lobby's rule: the game is %s's (%s)" % (why, self.side_name(sid, w), rule))
        return "the game is %s's by the lobby's rule (%s)" % (self.side_name(sid, w), rule), self.game_result(sid, w, note="the lobby's rule: %s" % rule)

    def flags(self):
        """[(sid, in review 0/1, last log line)] of the sets waiting for the organizer (2026-12-06: and the cut games
        waiting for their players' choice: the staff may decide them at once)"""
        out = []
        for i, v in enumerate(self.view):
            r = self.results.get(str(i)) or {}
            p = self.procs.get(str(i)) or {}
            if v["state"] in ("ready", "playing") and (r.get("flag") or p.get("phase") in ("review", "cut")):
                out.append((i, 1 if p.get("phase") == "review" else 0, (r.get("log") or [[0, ""]])[-1][1]))
        return out

    def playing(self, sid):
        """the two games of set sid started the match (the lobby saw them exchange rollback messages): until its result,
        the set is not "ready" any more (a game pressing start again at once is not paired for a game nobody chose)"""
        p = self.proc(sid)
        if p is not None and p["phase"] == "go":
            p["phase"] = "playing"
            self.changed()
            return True
        return False

    def go(self, sid):
        """both players are ready (and the order of the fighter choice is kept): the game can start"""
        p = self.proc(sid)
        if p is None or p["phase"] not in ("chars", "go") or None in p["ready"]:
            return False
        if p["game"] == 1:
            return True
        w = p["last_winner"]
        loser = p["ready"][1 - w]
        return loser["at"] > p["ready"][w]["at"] or loser["confirm"]

    def first_pick(self, sid):
        """the side that must choose its fighter first (the winner of the last game), or None (game 1: both blind)"""
        p = self.proc(sid)
        return None if p is None or p["game"] == 1 else p["last_winner"]

    def game_result(self, sid, winner, stage=None, chara=None, note=None):
        """a game of set sid won by side winner (0 / 1). Returns 'game' (the set goes on) or 'set' (it is over). note:
        (2026-12-05) why it was given without being played to the end (a 2nd disconnection, the organizer...)"""
        v = self.view[sid]
        if v["state"] not in ("ready", "playing"):
            raise Error("that set is not being played")
        key = str(sid)
        r = self.results.setdefault(key, {"players": v["p"], "games": [], "winner": None, "by": "games"})
        p = self.procs.get(key) or {}
        r["games"].append({"winner": winner, "stage": stage or p.get("stage"), "chara": chara, "at": self.now()})
        if note:
            r["games"][-1]["note"] = note
        self.procs.pop(key, None)
        sc = self.score(sid)
        out = "game"
        if max(sc) >= self.needed(sid):
            r["winner"] = 0 if sc[0] > sc[1] else 1
            out = "set"
        self.resolve()
        self.changed()
        return out

    # ---- storage
    def to_dict(self):
        return {"id": self.id, "name": self.name, "organizer": self.organizer, "rules": self.rules, "state": self.state,
                "entrants": self.entrants, "seed_mode": self.seed_mode, "salt": self.salt, "sets": self.sets,
                "results": self.results, "procs": self.procs, "version": self.version, "created": self.created}

    @classmethod
    def from_dict(cls, d, now=time.time):
        t = cls(d["id"], d["name"], d["organizer"], d["rules"], d["salt"], now)
        for k in ("state", "entrants", "seed_mode", "sets", "results", "procs", "version", "created"):
            setattr(t, k, d[k])
        for e in t.entrants:
            e.setdefault("in", False)
        if t.sets:
            t.resolve()
        return t


SCHEMA = """
CREATE TABLE IF NOT EXISTS tournaments (id INTEGER PRIMARY KEY, name TEXT NOT NULL, state TEXT NOT NULL,
    created REAL NOT NULL, updated REAL NOT NULL, data TEXT NOT NULL);
"""


KEEP_SHOWN = 2 * 86400.0          # a finished tournament stays in the games' list this long (its web page for ever)


class Store:
    """the tournaments of a lobby, kept in its ladder database (one row each, the state as JSON). `all`: the ones the
    lobby works with: those not finished, and those finished less than KEEP_SHOWN ago (players see their place)."""

    def __init__(self, db, now=time.time):
        self.db, self.now = db, now
        self.db.executescript(SCHEMA)
        self.db.commit()
        self.all = {}
        for tid, data in self.db.execute("SELECT id, data FROM tournaments WHERE state IN ('signup', 'checkin', 'running') OR updated > ?",
                                         (self.now() - KEEP_SHOWN,)):
            self.all[tid] = Tournament.from_dict(json.loads(data), now)

    def create(self, name, organizer, rules=None):
        cur = self.db.execute("INSERT INTO tournaments (name, state, created, updated, data) VALUES (?, 'signup', ?, ?, '{}')",
                              (name, self.now(), self.now()))
        t = Tournament(cur.lastrowid, name, organizer, rules, now=self.now)
        self.all[t.id] = t
        self.save(t)
        return t

    def save(self, t):
        self.db.execute("UPDATE tournaments SET state = ?, updated = ?, data = ? WHERE id = ?",
                        (t.state, self.now(), json.dumps(t.to_dict()), t.id))
        self.db.commit()

    def get(self, tid):
        return self.all.get(tid)

    def load(self, tid):
        """any tournament, finished ones too (the web pages)"""
        if tid in self.all:
            return self.all[tid]
        row = self.db.execute("SELECT data FROM tournaments WHERE id = ?", (tid,)).fetchone()
        return Tournament.from_dict(json.loads(row[0]), self.now) if row else None

    def recent(self, n=20):
        return [r[0] for r in self.db.execute("SELECT id FROM tournaments ORDER BY id DESC LIMIT ?", (n,))]


# ---------------------------------------------------------------------------------------------------------------------
# (2026-12-08, owner: "a big banner in the game that says sign up for Thursday's tournament at 8 pm; the prizes are rating
# points, 150 to the first, 100 to the second, 50 to the third"; "make the banner reusable for other announcements")
# PRIZES: rules["prizes"] = [points of the 1st, 2nd, 3rd place], added to their ladder rating when the tournament is over
# (ssbu_lobby.py t_pay, once: rules["prizes_paid"]).
# ANNOUNCEMENTS: the banner the games show on the main menu (runtime/menu.cpp draw_ads). Each one: a title, a line under
# it, up to 3 chips (short boxes: the prizes, say), a time (when: the game shows it in the player's own time and counts
# down to it), how long it is shown (until), a colour (style), a picture behind it (art: "stage:<id>" or
# "fighter:<id>", from the player's own game files) and a tournament (tid: the banner then says how to sign up, and
# "you are in" once the player is). The organizers write them on the tournaments web page; a tournament with a start
# time makes its own while its sign-ups are open (tourney_ad; rules["no_ad"]: not).
AD_STYLES = ("gold", "red", "blue", "green", "purple")
AD_SHOWN = 3                      # at most this many to a game (it shows them one after the other)
AD_AFTER_WHEN = 2 * 3600          # an announcement with a time and no end: shown until this long after its time
PLACES = ("1º", "2º", "3º")


def prizes_of(v):
    """the rating points of the 1st, 2nd and 3rd places: "150,100,50" or [150, 100, 50] -> [150, 100, 50] (zeros at the
    end dropped; [] none); Error out of 0..500"""
    if v in (None, "", []):
        return []
    if isinstance(v, str):
        v = [x for x in v.replace(";", ",").replace(" ", ",").split(",") if x]
    out = [int(x) for x in list(v)[:3]]
    if any(not 0 <= x <= 500 for x in out):
        raise Error("prizes: 0 to 500 points each")
    while out and out[-1] == 0:
        out.pop()
    return out


def prize_chips(prizes):
    return ["%s  +%d pts" % (PLACES[i], p) for i, p in enumerate(prizes or []) if p]


def _ad_text(s, n):
    """one line of a banner: printable, no separators, spaces folded, at most n characters"""
    return " ".join("".join(c for c in str(s or "") if c.isprintable() and c not in "\x1f\t").split())[:n]


def ad_clean(a, now=None):
    """an announcement as the organizer wrote it (web page), checked: {title, sub, chips, when, until, style, art, tid}"""
    now = time.time() if now is None else now
    title = _ad_text(a.get("title"), 48)
    if not title:
        raise Error("an announcement needs a title")
    chips = a.get("chips") or []
    if isinstance(chips, str):
        chips = chips.split("|")
    chips = [c for c in (_ad_text(x, 28) for x in list(chips)[:3]) if c]
    art = str(a.get("art") or "").strip().lower()
    kind, _, aid = art.partition(":")
    if art and (kind not in ("stage", "fighter") or not aid or len(aid) > 32 or not aid.replace("_", "").isalnum()):
        raise Error("the picture is stage:<id> or fighter:<id>")
    when, until = int(a.get("when") or 0), int(a.get("until") or 0)
    if when and not now - 86400 < when < now + 90 * 86400:
        raise Error("the time must be in the next 90 days")
    if until and until <= now:
        raise Error("the end of the announcement is already past")
    return {"title": title, "sub": _ad_text(a.get("sub"), 90), "chips": chips, "when": when, "until": until,
            "style": a.get("style") if a.get("style") in AD_STYLES else "gold", "art": art, "tid": int(a.get("tid") or 0)}


def ad_live(ad, now):
    """the announcement is shown now"""
    end = ad.get("until") or (ad["when"] + AD_AFTER_WHEN if ad.get("when") else 0)
    return not end or now < end


def tourney_ad(t):
    """the announcement a tournament with a start time makes by itself while its sign-ups are open (None: none)"""
    if t.is_ladder() or t.state not in ("signup", "checkin") or not t.rules.get("start_at") or t.rules.get("no_ad"):
        return None
    pz = t.rules.get("prizes") or []
    name = t.name.strip()
    title = name if name.lower().startswith("torneo") else "Torneo: %s" % name
    sub = "¡Check-in abierto! Entra y confirma que estás" if t.state == "checkin" else \
          "¡Inscríbete ya!" + ("  Premios en puntos de ranking" if pz else "")
    starters = t.rules.get("starters") or STARTERS
    return {"id": -t.id, "title": _ad_text(title, 48), "sub": sub, "chips": prize_chips(pz), "when": int(t.rules["start_at"]),
            "until": int(t.rules["start_at"]), "style": "gold", "art": "stage:" + starters[0], "tid": t.id}


class Announcements:
    """the organizers' announcements, kept in the ladder database (one row each, as JSON)"""

    SCHEMA = "CREATE TABLE IF NOT EXISTS announcements (id INTEGER PRIMARY KEY, data TEXT NOT NULL, created REAL NOT NULL);"

    def __init__(self, db, now=time.time):
        self.db, self.now = db, now
        self.db.executescript(self.SCHEMA)
        self.db.commit()
        self._all = None                  # (kept in memory: every game's state asks for them)

    def all(self):
        if self._all is None:
            self._all = []
            for aid, data in self.db.execute("SELECT id, data FROM announcements ORDER BY id"):
                ad = json.loads(data)
                ad["id"] = aid
                self._all.append(ad)
        return [dict(ad) for ad in self._all]

    def live(self):
        now = self.now()
        return [ad for ad in self.all() if ad_live(ad, now)]

    def save(self, a, aid=None):
        ad = ad_clean(a, self.now())
        if aid:
            if self.db.execute("UPDATE announcements SET data = ? WHERE id = ?", (json.dumps(ad), int(aid))).rowcount == 0:
                raise Error("no such announcement")
        else:
            aid = self.db.execute("INSERT INTO announcements (data, created) VALUES (?, ?)", (json.dumps(ad), self.now())).lastrowid
        self.db.commit()
        self._all = None
        ad["id"] = int(aid)
        return ad

    def delete(self, aid):
        self.db.execute("DELETE FROM announcements WHERE id = ?", (int(aid),))
        self.db.commit()
        self._all = None


def ads_for(manual, tourneys, now):
    """the announcements a game is shown: the organizers' live ones and the tournaments' own (one per tournament: an
    organizer's announcement about a tournament replaces its own), the soonest first, at most AD_SHOWN"""
    out = [ad for ad in manual if ad_live(ad, now)]
    named = {ad["tid"] for ad in out if ad.get("tid")}
    out += [ad for ad in (tourney_ad(t) for t in tourneys if t.id not in named) if ad is not None]
    out.sort(key=lambda ad: (0 if ad.get("when") else 1, ad.get("when") or 0, ad["id"]))
    return out[:AD_SHOWN]
