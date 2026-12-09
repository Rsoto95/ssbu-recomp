#!/usr/bin/env python3
"""Ranked ladder of the lobby (ssbu_lobby.py --ladder-db): Glicko-2 ratings and ranks (Hierro .. Maestro, Gran Maestro, Leyenda) over
every online 1-on-1 rollback game (Battle Arenas above all, also Smash versus, the ladder queue and tournaments).

ACCOUNTS ARE PCs (2026-12-01). A game has a random 16-byte ladder id with a 32-byte key that proves it (graphics.ini; the
'L''D' block of JOIN) and sends its PC's id (the 'M''C' block: a hash of the Windows MachineGuid, Linux /etc/machine-id,
the Mac's hardware UUID). The account is the PC: a reinstalled game (a new random id) on a PC that already has an account
is that account (its new id becomes an ALIAS of it), whatever name the game has now; the account's name follows the game's
(with --ladder-open). Ids from before the PC id are bound to the first PC seen; accounts of the same PC are merged
(merge_machines, once at the start of a lobby of this version, and by the admin). An id that belongs to another PC (a
copied game folder) and comes from a PC without an account is told so: the game makes its own identity and signs up.
New accounts come by --ladder-open (or a one-use invitation code, --ladder-invite).

ONE GAME, ONE RATING PERIOD. Both games of a rollback match send its RESULT; it counts only when both agree (same seed,
stocks, damage, stage, fighters) without a desync, and has a winner (more stocks, then less damage). A game left by one
player after LEAVE_MIN_FRAMES of fight (its game went silent: only the other one reported, with F_DISCONNECT) is lost by
the one who left. Each counted game is one Glicko-2 period for both, with the RD grown first for the idle weeks.

AGAINST BOOSTING (one person feeding another):
  - (optional, off since 2026-12-01: 0) the net rating one player can take from (or lose to) the same opponent in
    PAIR_WINDOW (24 h) is at most PAIR_NET_CAP (PAIR_NET_CAP_PLACEMENT while that player is still in placement);
  - games against the same opponent in PAIR_WINDOW after the first PAIR_FULL weigh less and less (PAIR_FULL / (n + 1));
  - a placed player who beats (or loses to) a player still in placement moves half as much;
  - the same public address on both sides (one house, one network): the game does not count;
  - a game won without losing a stock in less than SUSPECT_FRAMES per stock taken waits for the admin (state "review");
  - a rank above Oro needs wins against VARIETY distinct opponents in the season (3 for Platino, 5 Diamante, 8 Maestro, 10 Gran
    Maestro);
  - one account per PC (above): a reinstall, a new name or a second copy on the same PC is the same account.

RANKS (the code the game is told, u8): 0 none (no account), 1 placement (fewer than PLACEMENT_GAMES counted games this
season), 2 .. 19 Hierro III .. Diamante I (each rank RANK_STEP * 3 wide, three divisions), 20 Maestro (MAESTRO_AT), 21 Gran
Maestro (GRAN_MAESTRO_AT; 2026-12-01: it came in between, Leyenda was 21 before and no season had ended), 22 Leyenda (the
#1 of the table, at least Gran Maestro: 2026-12-03, owner: every rank first; it was Diamante). A player drops a division only RANK_HYSTERESIS below its line. Seasons: new_season()
keeps each player's final rank and pulls every rating halfway back to 1500.

Python 3.8+, standard library only (sqlite3). No game content."""
import hashlib
import hmac
import math
import os
import re
import secrets
import sqlite3
import time

GLICKO_SCALE = 173.7178
RATING0, RD0, VOL0, TAU = 1500.0, 350.0, 0.06, 0.5
RULE_STOCK = 1                    # handshake rule_kind of a stock match (debug_mode.c)
LADDER_STOCKS, LADDER_TO = 3, 2   # 3 stocks, best of 3 (the ladder queue's sets and tournaments: tournament.py)
REPORT_WAIT = 60.0                # seconds the second report of a game is waited for
ID_LEN, KEY_LEN, MACHINE_LEN = 16, 32, 16
NAME_MIN, NAME_MAX = 2, 24        # an account name: printable, no spaces at its ends
PLACEHOLDER = re.compile(r"^Player-[0-9a-fA-F]{4}$")   # (net_relay.c: the name of a game without one, new at each start)
VARIANT = re.compile(r"^(.*\S) (\d+)$")                # "Name 2": free_variant's name for a taken one
F_ABANDON, F_DISCONNECT, F_STOCKS_FALLS = 1, 2, 4      # RESULT flags
F_PAUSED_P1, F_PAUSED_P2 = 32, 64                    # (2026-12-09) an abandoned game: whose pause it was left from

# (2026-12-01) ranks and the rules against boosting (see the top of this file)
PLACEMENT_GAMES = 10
RANK_BASE, RANK_STEP, RANK_HYSTERESIS = 1050.0, 50.0, 25.0
MAESTRO_AT = 1950.0
GRAN_MAESTRO_AT = 2100.0
T_NONE, T_PLACEMENT, T_FIRST, T_LAST_DIV, T_MAESTRO, T_GRAN_MAESTRO, T_LEYENDA = 0, 1, 2, 19, 20, 21, 22
RANK_NAMES = ("Hierro", "Bronce", "Plata", "Oro", "Platino", "Diamante")
VARIETY = ((14, 3), (17, 5), (20, 8), (21, 10))
LEYENDA_FROM = 21                 # (2026-12-03, owner: "para llegar a leyenda tiene que pasar por todos los rangos primero"):
                                  # the #1 is Leyenda only once Gran Maestro (it was Diamante: a 12-0 newcomer at 1838 got it)   # (lowest rank code, distinct opponents beaten this season it needs)
PAIR_WINDOW, PAIR_FULL = 24 * 3600.0, 10
# the net rating one player may take from one opponent in PAIR_WINDOW (0: no limit; 2026-12-01, owner: no limit; it was
# 60, and 200 in placement: in the arenas sessions of 15-24 games against one person are normal and one game in five hit it)
PAIR_NET_CAP = 0.0
PAIR_NET_CAP_PLACEMENT = 0.0
PLACEMENT_OPP_WEIGHT = 0.5
SUSPECT_FRAMES = 15 * 60          # frames per stock taken: faster, with no stock lost, is a game to review
LEAVE_MIN_FRAMES = 60 * 60        # a game left after this much fight is lost by the one who left
# (2026-12-09, owner: "que quiten 40 pts esos casos y que salga un warning grande al jugador que se le quitaron y dandole la
# razon") the one who left a game ("left": a disconnection, a ragequit) loses at least LEAVE_PENALTY points, and his game
# shows a big warning with the reason the next time it is on the lobby (games.told: 0 = not shown yet, 1 = shown)
LEAVE_PENALTY = 40.0
LEFT_KINDS = {"left from the pause on the last stock": 1, "dropped on the last stock": 2,
              "finished, the other game sent no result": 3, "the other game left": 4}
WEEK = 7 * 24 * 3600.0

# why a game counted the way it did, per player (RESULT_ACK 'G''M' block; the game shows a sentence for each)
# (2026-12-01) WHY_PLACEMENT_OPP: half because the opponent is still in placement (it was told as WHY_REDUCED, "many games in
# a row against this opponent", to a player who had played that opponent once)
(WHY_COUNTED, WHY_SAME_NET, WHY_PAIR_CAP, WHY_REVIEW, WHY_DISPUTED, WHY_DRAW, WHY_UNRANKED, WHY_OPP_LEFT, WHY_YOU_LEFT,
 WHY_REDUCED, WHY_VOID, WHY_PLACEMENT_OPP) = range(12)
COUNTED_STATES = ("ok", "left")   # games that moved the ratings


# (2026-12-03, owner: "que los altos no holdeen puntos": a Platino who stops playing so a Bronce cannot take its points,
# and the Bronces stay in Bronce because only Bronces play them) two rules (a third, an idle penalty shown in the table,
# waits: the owner wants it easier to understand first):
#  1. DECAY: a player of Platino or above that played no counted game against its level (an opponent less than UPSET_GAP
#     below it, or above it: players.active; since 2026-12-07 DECAY_GAMES such games against DECAY_RIVALS different
#     people at least within DECAY_GRACE days, one rival is not enough) for DECAY_GRACE days loses DECAY_PER_DAY points a day, down to DECAY_FLOOR
#     (the start of Oro I) at most; points really lost (decay(), run by the lobby every hour). Games against players far
#     below do not keep it away (owner: else a player far up stays there playing only the low ranks).
#  3. UPSET CAP: against one UPSET_GAP or more points below, a placed player wins UPSET_MAX_GAIN at most (rate()):
#     beating them is no way to climb or to stay up. A loss to them costs what Glicko says (owner 2026-12-03: the 12-point
#     loss cap is gone, "se pierde lo que se tiene que perder"); the lower player's gain or loss is not capped.
DAY = 24 * 3600.0
DECAY_FROM, DECAY_GRACE, DECAY_PER_DAY = 14, 3, 25.0     # (14: Platino III; owner 2026-12-06: 25 a day from the moment 3 days are complete (was 15 from the 4th))
DECAY_RIVALS = 3      # (owner 2026-12-07: "tiene que jugar con 4 personas diferentes", then "que sean 3 personas de su nivel") different people at its level in DECAY_GRACE days
DECAY_LEVEL_MIN = T_FIRST + 9                 # (owner 2026-12-07: "la gente de su nivel no puede bajar de oro") 11: Oro III
DECAY_LEVEL_MIN_RATING = RANK_BASE + (DECAY_LEVEL_MIN - T_FIRST) * RANK_STEP     # 1500: Oro III's line
DECAY_GAP = 250.0     # (owner 2026-12-07: "que sea 250pts", 300 was too loose) at its level: less than this below it (UPSET_GAP stays 300)
DECAY_GAMES = 10      # (owner 2026-12-07: "unas 10 peleas con gente de su nivel y 3 diferentes rivales como minimo") counted games at its level in DECAY_GRACE days
DECAY_FLOOR = RANK_BASE + (DECAY_FROM - 1 - T_FIRST) * RANK_STEP     # 1600: Oro I's line
UPSET_GAP, UPSET_MAX_GAIN = 300.0, 5.0


# (2026-12-02, owner) the table's order is what it shows: the rank, then the points (it was rating - 2 * RD, Glicko's
# conservative rating: a player with fewer games, so a wider RD, stood below one with fewer points and a lower rank)
# (2026-12-03: the order is Ladder.board(): the rank shown, then the effective points, then the name)


# ---- Glicko-2
def glicko2(rating, rd, vol, results, tau=TAU):
    """One rating period of a player (rating, rd, vol) against results [(opp rating, opp rd, score 1 / 0.5 / 0)].
    Returns the new (rating, rd, vol). No results: only the RD grows."""
    mu, phi = (rating - RATING0) / GLICKO_SCALE, rd / GLICKO_SCALE
    if not results:
        return rating, min(math.sqrt(phi * phi + vol * vol) * GLICKO_SCALE, RD0), vol
    g = lambda p: 1.0 / math.sqrt(1.0 + 3.0 * p * p / (math.pi * math.pi))
    v_inv = delta_sum = 0.0
    for r, d, s in results:
        mu_j, phi_j = (r - RATING0) / GLICKO_SCALE, d / GLICKO_SCALE
        e = 1.0 / (1.0 + math.exp(-g(phi_j) * (mu - mu_j)))
        v_inv += g(phi_j) ** 2 * e * (1.0 - e)
        delta_sum += g(phi_j) * (s - e)
    v = 1.0 / v_inv
    delta = v * delta_sum
    a = math.log(vol * vol)

    def f(x):
        ex = math.exp(x)
        return ex * (delta * delta - phi * phi - v - ex) / (2.0 * (phi * phi + v + ex) ** 2) - (x - a) / (tau * tau)
    big_a = a
    if delta * delta > phi * phi + v:
        big_b = math.log(delta * delta - phi * phi - v)
    else:
        k = 1
        while f(a - k * tau) < 0:
            k += 1
        big_b = a - k * tau
    fa, fb = f(big_a), f(big_b)
    while abs(big_b - big_a) > 1e-6:
        c = big_a + (big_a - big_b) * fa / (fb - fa)
        fc = f(c)
        if fc * fb <= 0:
            big_a, fa = big_b, fb
        else:
            fa /= 2.0
        big_b, fb = c, fc
    vol2 = math.exp(big_a / 2.0)
    phi_star = math.sqrt(phi * phi + vol2 * vol2)
    phi2 = 1.0 / math.sqrt(1.0 / (phi_star * phi_star) + 1.0 / v)
    mu2 = mu + phi2 * phi2 * delta_sum
    return mu2 * GLICKO_SCALE + RATING0, phi2 * GLICKO_SCALE, vol2


def idle_rd(rd, vol, idle_s):
    """the RD after idle_s seconds without a game: one Glicko-2 empty period per week"""
    weeks = max(0.0, idle_s) / WEEK
    phi = rd / GLICKO_SCALE
    return min(math.sqrt(phi * phi + weeks * vol * vol) * GLICKO_SCALE, RD0)


# ---- ranks
def rank_of_rating(rating):
    """the rank code a rating is worth by itself (2 .. 21)"""
    if rating >= GRAN_MAESTRO_AT:
        return T_GRAN_MAESTRO
    if rating >= MAESTRO_AT:
        return T_MAESTRO
    return T_FIRST + max(0, min(T_LAST_DIV - T_FIRST, int((rating - RANK_BASE) // RANK_STEP)))


def rank_name(code):
    """"Oro II", "Maestro", "Gran Maestro", "Leyenda", "Sin rango" (placement), "" (no account)"""
    if code == T_LEYENDA:
        return "Leyenda"
    if code == T_GRAN_MAESTRO:
        return "Gran Maestro"
    if code == T_MAESTRO:
        return "Maestro"
    if T_FIRST <= code <= T_LAST_DIV:
        i = code - T_FIRST
        return "%s %s" % (RANK_NAMES[i // 3], ("III", "II", "I")[i % 3])
    return "Sin rango" if code == T_PLACEMENT else ""


def rank_floor(code):
    """the rating at which rank code starts (2 .. 21)"""
    if code >= T_GRAN_MAESTRO:
        return GRAN_MAESTRO_AT
    return MAESTRO_AT if code >= T_MAESTRO else RANK_BASE + (code - T_FIRST) * RANK_STEP if code > T_FIRST else -1e9


def variety_cap(beaten):
    """the highest rank code a player who beat `beaten` distinct opponents this season can show, and the number of
    distinct wins the next locked rank needs (0: none locked)"""
    for code, need in VARIETY:
        if beaten < need:
            return code - 1, need
    return T_GRAN_MAESTRO, 0


# ---- one game's result
def pause_quit_loser(r, flags):
    """(2026-12-09, owner: "if someone leaves with pause and he has one stock left, that takes his points away") the slot
    that left an abandoned stock match from his own pause while on his last stock (the other still had stocks), or None"""
    q = (0 if flags & F_PAUSED_P1 else 1) if (flags & (F_PAUSED_P1 | F_PAUSED_P2)) in (F_PAUSED_P1, F_PAUSED_P2) else None
    if (q is None or not flags & F_ABANDON or not flags & F_STOCKS_FALLS or r.get("rule_kind") != 1
            or r["frames"] < LEAVE_MIN_FRAMES or r["stocks"][q] != 1 or r["stocks"][1 - q] < 1):
        return None
    return q


def game_winner(stocks, dmg):
    """0 / 1: the slot that won (more stocks; equal stocks, time out: less damage), None: a draw (it does not count)."""
    if stocks[0] != stocks[1]:
        return 0 if stocks[0] > stocks[1] else 1
    if dmg[0] != dmg[1]:
        return 0 if dmg[0] < dmg[1] else 1
    return None


def clean_name(name):
    """name as an account name, or "" when it cannot be one (too short or long, control characters)"""
    name = " ".join(str(name or "").split())
    if not NAME_MIN <= len(name) <= NAME_MAX or not name.isprintable():
        return ""
    return name


def join_proof(key, nonce):
    """The 'L''D' proof of a JOIN: HMAC-SHA256(key, the JOIN's nonce)."""
    return hmac.new(key, nonce, hashlib.sha256).digest()


SCHEMA = """
CREATE TABLE IF NOT EXISTS seasons (id INTEGER PRIMARY KEY, name TEXT NOT NULL, started REAL NOT NULL, ended REAL);
CREATE TABLE IF NOT EXISTS players (
    id BLOB PRIMARY KEY, key BLOB NOT NULL, name TEXT NOT NULL UNIQUE COLLATE NOCASE,
    rating REAL NOT NULL, rd REAL NOT NULL, vol REAL NOT NULL,
    wins INTEGER NOT NULL DEFAULT 0, losses INTEGER NOT NULL DEFAULT 0, created REAL NOT NULL, banned INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS invites (code TEXT PRIMARY KEY, name TEXT NOT NULL, created REAL NOT NULL, used_by BLOB);
CREATE TABLE IF NOT EXISTS sets (
    id INTEGER PRIMARY KEY, season INTEGER NOT NULL, p1 BLOB NOT NULL, p2 BLOB NOT NULL,
    opened REAL NOT NULL, closed REAL, state TEXT NOT NULL DEFAULT 'open',
    winner INTEGER, w1 INTEGER NOT NULL DEFAULT 0, w2 INTEGER NOT NULL DEFAULT 0,
    r1_before REAL, r1_after REAL, r2_before REAL, r2_after REAL);
CREATE TABLE IF NOT EXISTS games (
    id INTEGER PRIMARY KEY, set_id INTEGER, seed INTEGER NOT NULL, at REAL NOT NULL, state TEXT NOT NULL,
    why TEXT, stage INTEGER, chara1 INTEGER, chara2 INTEGER, stocks1 INTEGER, stocks2 INTEGER,
    dmg1 INTEGER, dmg2 INTEGER, frames INTEGER, winner INTEGER);
CREATE TABLE IF NOT EXISTS aliases (id BLOB PRIMARY KEY, key BLOB NOT NULL, account BLOB NOT NULL, created REAL NOT NULL);
CREATE TABLE IF NOT EXISTS names (account BLOB NOT NULL, name TEXT NOT NULL, at REAL NOT NULL);
CREATE TABLE IF NOT EXISTS homes (account BLOB NOT NULL, net BLOB NOT NULL, seen REAL NOT NULL, PRIMARY KEY (account, net));
CREATE TABLE IF NOT EXISTS secrets (name TEXT PRIMARY KEY, value BLOB NOT NULL);
CREATE TABLE IF NOT EXISTS season_results (season INTEGER NOT NULL, account BLOB NOT NULL, rank INTEGER NOT NULL,
    rating REAL NOT NULL, place INTEGER NOT NULL, PRIMARY KEY (season, account));
"""
# (2026-12-01) columns added to a database of an older lobby
ADD_COLUMNS = (
    ("players", "banned", "INTEGER NOT NULL DEFAULT 0"), ("sets", "tid", "INTEGER"), ("players", "machine", "BLOB"),
    ("players", "rank", "INTEGER NOT NULL DEFAULT 1"), ("players", "played", "REAL"), ("players", "seen", "REAL"),
    ("games", "season", "INTEGER"), ("games", "p1", "BLOB"), ("games", "p2", "BLOB"),
    ("games", "r1", "REAL"), ("games", "r2", "REAL"), ("games", "d1", "REAL"), ("games", "d2", "REAL"),
    ("games", "w1", "REAL"), ("games", "w2", "REAL"), ("games", "why1", "INTEGER"), ("games", "why2", "INTEGER"),
    ("games", "flags", "INTEGER"), ("games", "stock", "INTEGER"),
    ("players", "decayed", "INTEGER NOT NULL DEFAULT 0"),      # (2026-12-03) days of decay applied since `active` (rule 1)
    ("players", "active", "REAL"),          # (2026-12-03) the last counted game against its level (rule 1; NULL: `played`)
    # (2026-12-04) live streams (live.py): the account's stream on this server (its path, public, and its key, secret) and
    # its YouTube channel (the id UC..., and the channel's title as YouTube shows it)
    ("games", "told", "INTEGER"),          # (2026-12-09) the leaver's warning: 0 = not shown yet, 1 = shown (NULL: none)
    ("players", "stream_id", "TEXT"), ("players", "stream_key", "TEXT"), ("players", "yt_channel", "TEXT"), ("players", "yt_title", "TEXT"),
)


class Ladder:
    """The ladder database. Single-threaded writer (the lobby's loop); the HTTP thread reads through its own connection
    (table / history / ...)."""

    def __init__(self, path, open_signup=False, legal_stages=None, now=time.time):
        self.path, self.open_signup, self.legal_stages, self.now = path, open_signup, legal_stages, now
        self.db = sqlite3.connect(path, check_same_thread=False)
        self.db.execute("PRAGMA journal_mode=WAL")      # (the web thread reads while the lobby writes)
        self.db.executescript(SCHEMA)
        for table, col, decl in ADD_COLUMNS:
            if col not in [r[1] for r in self.db.execute("PRAGMA table_info(%s)" % table)]:
                self.db.execute("ALTER TABLE %s ADD COLUMN %s %s" % (table, col, decl))
        self.db.execute("CREATE INDEX IF NOT EXISTS games_p1 ON games (p1, at)")
        self.db.execute("CREATE INDEX IF NOT EXISTS games_p2 ON games (p2, at)")
        self.db.execute("CREATE INDEX IF NOT EXISTS players_machine ON players (machine)")
        row = self.db.execute("SELECT value FROM secrets WHERE name = 'net'").fetchone()      # (2026-12-05) for home_net
        if row is None:
            self.db.execute("INSERT INTO secrets (name, value) VALUES ('net', ?)", (os.urandom(32),))
            row = self.db.execute("SELECT value FROM secrets WHERE name = 'net'").fetchone()
        self.net_secret = bytes(row[0])
        self.db.execute("UPDATE sets SET state = 'void', closed = ? WHERE state = 'open'", (self.now(),))   # (a restarted lobby: those sets' games are lost)
        if self.db.execute("SELECT COUNT(*) FROM seasons WHERE ended IS NULL").fetchone()[0] == 0:
            self.db.execute("INSERT INTO seasons (name, started) VALUES (?, ?)", ("Season 1", self.now()))
        self.db.commit()
        self.pending = {}         # match seed -> {"at": time, "reports": {account: report}, "pair": the two accounts, "ips": {account: address}}
        self.settled = {}         # match seed -> outcome (a game sends its RESULT again until it is acknowledged)
        self.last = {}            # account -> the outcome of its last game for it (RESULT_ACK's 'G''M' block): see apply()
        self.crashed = {}         # (2026-12-09) account -> when its game said it is ending in an error (note_crash)

    def season(self):
        return self.db.execute("SELECT id FROM seasons WHERE ended IS NULL ORDER BY id DESC").fetchone()[0]

    def season_name(self):
        return self.db.execute("SELECT name FROM seasons WHERE ended IS NULL ORDER BY id DESC").fetchone()[0]

    # ---- identity
    def invite(self, name):
        """A one-use invitation code for a player to be called name."""
        code = secrets.token_urlsafe(6)
        self.db.execute("INSERT INTO invites (code, name, created) VALUES (?, ?, ?)", (code, name, self.now()))
        self.db.commit()
        return code

    def resolve(self, pid):
        """(account, key) of a ladder id: an account's own id or an alias of one; None when unknown"""
        row = self.db.execute("SELECT id, key FROM players WHERE id = ?", (pid,)).fetchone()
        if row is not None:
            return bytes(row[0]), bytes(row[1])
        row = self.db.execute("SELECT a.account, a.key FROM aliases a JOIN players p ON p.id = a.account WHERE a.id = ?", (pid,)).fetchone()
        return (bytes(row[0]), bytes(row[1])) if row is not None else None

    def by_machine(self, machine):
        """the account of a PC (the one with the most games when there are several: merge_machines joins them)"""
        if not machine:
            return None
        row = self.db.execute("SELECT id FROM players WHERE machine = ? ORDER BY wins + losses DESC, created DESC LIMIT 1", (bytes(machine),)).fetchone()
        return bytes(row[0]) if row is not None else None

    def home_net(self, ip):
        """(2026-12-05, security) a player's network as kept: a keyed hash of its IPv4 /24 (the address itself is never
        stored). None: not known (an IPv6 or a test address)"""
        try:
            a = [int(x) for x in str(ip).split(".")]
        except ValueError:
            return None
        if len(a) != 4 or a[0] == 127:
            return None
        return hmac.new(self.net_secret, bytes(a[:3]), hashlib.sha256).digest()[:16]

    def at_home(self, acc, net):
        """True when acc has no homes yet (older accounts), or net is one of them"""
        rows = [bytes(r[0]) for r in self.db.execute("SELECT net FROM homes WHERE account = ?", (acc,))]
        return not rows or net in rows

    def note_home(self, acc, net):
        if net is None:
            return
        self.db.execute("INSERT OR REPLACE INTO homes (account, net, seen) VALUES (?, ?, ?)", (acc, net, self.now()))
        self.db.execute("DELETE FROM homes WHERE account = ? AND net NOT IN (SELECT net FROM homes WHERE account = ? ORDER BY seen DESC LIMIT 8)",
                        (acc, acc))

    def identify(self, pid, name, nonce=None, proof=None, key=None, invite=None, machine=None, ip=None):
        """The account of a joining game: (account id, name) if it is ranked, else (None, why). A known id (an account's,
        or an alias) must prove its key (proof = join_proof(key, nonce)). machine: the game's PC id (None: an older game,
        not checked). An unknown id signs up with its key: on a PC with an account it becomes an alias of it, else a new
        account (an invitation code, or --ladder-open). why "identity of another PC": the id is another PC's and this PC
        has no account (a copied game folder): the game makes its own identity."""
        if len(pid) != ID_LEN:
            return None, "bad id"
        machine = bytes(machine) if machine else None
        net = self.home_net(ip) if ip is not None else None
        got = self.resolve(pid)
        if got is not None:
            acc, akey = got
            if proof is None or nonce is None or not hmac.compare_digest(join_proof(akey, nonce), proof):
                return None, "wrong key"
            if machine is not None:
                row = self.db.execute("SELECT machine FROM players WHERE id = ?", (acc,)).fetchone()
                mine = self.by_machine(machine)
                if row[0] is None:
                    if mine is not None and mine != acc:          # (an id of an older game on a PC that has an account: one account)
                        acc = self.merge_pair(acc, mine)
                    self.db.execute("UPDATE players SET machine = ? WHERE id = ?", (machine, acc))
                elif bytes(row[0]) != machine:
                    if mine is None:
                        return None, "identity of another PC"
                    acc = mine                                    # (this PC's own account, whatever id the folder brought)
        else:
            if key is None or len(key) != KEY_LEN:
                return None, "unknown id"
            mine = self.by_machine(machine)
            if mine is not None and net is not None and not self.at_home(mine, net):
                # (2026-12-05, security) a new identity naming a PC's id from a network that account was never seen on:
                # the PC id is no secret (a forged one took over the account); a reinstall at home still gets it back
                return None, "a new game far from home"
            if mine is not None:                                  # (a reinstalled game: the PC's account)
                self.db.execute("INSERT OR REPLACE INTO aliases (id, key, account, created) VALUES (?, ?, ?, ?)", (pid, key, mine, self.now()))
                acc = mine
            else:
                inv = None
                if invite:
                    inv = self.db.execute("SELECT name FROM invites WHERE code = ? AND used_by IS NULL", (invite,)).fetchone()
                    if inv is None:
                        return None, "invalid invitation"
                    nm = inv[0]
                elif not self.open_signup:
                    return None, "not invited"
                else:
                    nm = self.free_variant(clean_name(name) or "Player")
                if self.db.execute("SELECT 1 FROM players WHERE name = ?", (nm,)).fetchone():
                    return None, "name taken"
                self.db.execute("INSERT INTO players (id, key, name, rating, rd, vol, created, machine, rank) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                                (pid, key, nm, RATING0, RD0, VOL0, self.now(), machine, T_PLACEMENT))
                if inv is not None:
                    self.db.execute("UPDATE invites SET used_by = ? WHERE code = ?", (pid, invite))
                acc = pid
        row = self.db.execute("SELECT name, banned FROM players WHERE id = ?", (acc,)).fetchone()
        if row[1]:
            self.db.commit()
            return None, "banned"
        cur = row[0]
        want = clean_name(name)
        if self.open_signup and want and want != cur and not PLACEHOLDER.match(want) and self.name_free(want, acc):
            self.set_name(acc, want)
            cur = want
        self.db.execute("UPDATE players SET seen = ? WHERE id = ?", (self.now(), acc))
        self.note_home(acc, net)
        self.db.commit()
        return acc, cur

    def machine_ok(self, pid, machine):
        """(2026-11-09) Is `machine` the PC this account belongs to (or does that PC have none, the first seen)?
        (identify does this check now; kept for older callers)"""
        row = self.db.execute("SELECT machine FROM players WHERE id = ?", (pid,)).fetchone()
        if row is None or row[0] is None:
            return True
        return bytes(row[0]) == bytes(machine)

    def name_free(self, name, pid=None):
        row = self.db.execute("SELECT id FROM players WHERE name = ?", (name,)).fetchone()
        return row is None or bytes(row[0]) == pid

    def free_variant(self, name):
        """name, or "name 2", "name 3"... : the first no account has"""
        n, cand = 1, name
        while not self.name_free(cand):
            n += 1
            suffix = " %d" % n
            cand = name[:NAME_MAX - len(suffix)] + suffix
        return cand

    def set_name(self, acc, name):
        old = self.db.execute("SELECT name FROM players WHERE id = ?", (acc,)).fetchone()
        if old is not None and old[0] != name:
            self.db.execute("INSERT INTO names (account, name, at) VALUES (?, ?, ?)", (acc, old[0], self.now()))
            self.db.execute("UPDATE players SET name = ? WHERE id = ?", (name, acc))

    # ---- merging accounts (one per PC)
    def counted_games(self, acc, season=None):
        q = "SELECT COUNT(*) FROM games WHERE state IN ('ok', 'left') AND (p1 = ? OR p2 = ?)"
        args = [acc, acc]
        if season is not None:
            q += " AND season = ?"
            args.append(season)
        return self.db.execute(q, args).fetchone()[0]

    def merge(self, keep, other, name=None):
        """other's account becomes part of keep's: its ids an alias of keep, its games and sets keep's, its wins and
        losses added; keep's rating stays. name: keep's name after it (None: keep's own). No commit."""
        keep, other = bytes(keep), bytes(other)
        if keep == other:
            return
        row = self.db.execute("SELECT key, name, wins, losses, machine, banned FROM players WHERE id = ?", (other,)).fetchone()
        if row is None:
            return
        okey, oname, ow, ol, omachine, obanned = row
        for col in ("p1", "p2"):
            self.db.execute("UPDATE sets SET %s = ? WHERE %s = ?" % (col, col), (keep, other))
            self.db.execute("UPDATE games SET %s = ? WHERE %s = ?" % (col, col), (keep, other))
        self.db.execute("UPDATE aliases SET account = ? WHERE account = ?", (keep, other))
        self.db.execute("UPDATE names SET account = ? WHERE account = ?", (keep, other))
        self.db.execute("UPDATE season_results SET account = ? WHERE account = ? AND season NOT IN (SELECT season FROM season_results WHERE account = ?)",
                        (keep, other, keep))
        self.db.execute("DELETE FROM season_results WHERE account = ?", (other,))
        self.db.execute("INSERT OR REPLACE INTO aliases (id, key, account, created) VALUES (?, ?, ?, ?)", (other, okey, keep, self.now()))
        self.db.execute("INSERT INTO names (account, name, at) VALUES (?, ?, ?)", (keep, oname, self.now()))
        self.db.execute("DELETE FROM players WHERE id = ?", (other,))
        self.db.execute("UPDATE players SET wins = wins + ?, losses = losses + ?, banned = MAX(banned, ?), machine = COALESCE(machine, ?) WHERE id = ?",
                        (ow, ol, obanned, omachine, keep))
        if name is not None:
            self.set_name(keep, name)
        for pid in list(self.last):
            if pid == other:
                self.last[keep] = self.last.pop(other)

    def keeper(self, accs):
        """of several accounts of one person: the one whose rating stays (most counted games, then the newest)"""
        rows = [(self.counted_games(a), self.db.execute("SELECT created FROM players WHERE id = ?", (a,)).fetchone()[0], a) for a in accs]
        return max(rows)[2]

    def merged_name(self, accs):
        """the name the merged account takes: not a "Player-xxxx", not "X 2" of an account outside them, "X" for "X 2"
        when X is one of them; the newest account's of the rest"""
        rows = self.db.execute("SELECT id, name, created FROM players WHERE id IN (%s)" % ",".join("?" * len(accs)), list(accs)).fetchall()
        mine = {r[1].lower() for r in rows}
        best = None
        for _, nm, created in rows:
            score, cand = 2, nm
            m = VARIANT.match(nm)
            if PLACEHOLDER.match(nm):
                score = 0
            elif m and m.group(1).lower() in mine:
                cand = next(r[1] for r in rows if r[1].lower() == m.group(1).lower())
            elif m and self.db.execute("SELECT 1 FROM players WHERE name = ?", (m.group(1),)).fetchone():
                score = 1
            if best is None or (score, created) > best[0]:
                best = ((score, created), cand)
        return best[1]

    def merge_pair(self, a, b):
        """a and b are one person: merged; returns the account that stays. No commit."""
        keep = self.keeper([a, b])
        nm = self.merged_name([a, b])
        self.merge(keep, b if keep == a else a)
        self.set_name(keep, nm)
        return keep

    def merge_machines(self):
        """Every PC with several accounts gets one (keeper, merged_name). Returns [(name kept, [names merged])]."""
        out = []
        for (machine,) in self.db.execute("SELECT machine FROM players WHERE machine IS NOT NULL GROUP BY machine HAVING COUNT(*) > 1").fetchall():
            accs = [bytes(r[0]) for r in self.db.execute("SELECT id FROM players WHERE machine = ?", (machine,))]
            names = {a: self.db.execute("SELECT name FROM players WHERE id = ?", (a,)).fetchone()[0] for a in accs}
            keep, nm = self.keeper(accs), self.merged_name(accs)
            for a in accs:
                if a != keep:
                    self.merge(keep, a)
            self.set_name(keep, nm)
            self.update_rank(keep)
            out.append((nm, sorted(names[a] for a in accs if names[a] != nm)))
        self.db.commit()
        return out

    def merge_names(self, keep_name, other_name):
        """the admin: other_name's account joins keep_name's (its rating stays). -> None, or why not"""
        a = self.db.execute("SELECT id FROM players WHERE name = ?", (keep_name,)).fetchone()
        b = self.db.execute("SELECT id FROM players WHERE name = ?", (other_name,)).fetchone()
        if a is None or b is None:
            return "no account called %s" % (keep_name if a is None else other_name)
        if bytes(a[0]) == bytes(b[0]):
            return "that is the same account"
        self.merge(bytes(a[0]), bytes(b[0]))
        self.update_rank(bytes(a[0]))
        self.db.commit()
        return None

    # ---- accounts (the admin: ssbu_lobby.py --account-*, the web page's admin panel)
    def accounts(self):
        """[(name, rating, wins, losses, banned, created)] by name"""
        return self.db.execute("SELECT name, rating, wins, losses, banned, created FROM players ORDER BY name").fetchall()

    def rename(self, old, new):
        """-> None, or why not"""
        want = clean_name(new)
        if not want:
            return "not a valid name (%d to %d characters, printable)" % (NAME_MIN, NAME_MAX)
        row = self.db.execute("SELECT id FROM players WHERE name = ?", (old,)).fetchone()
        if row is None:
            return "no account called %s" % old
        if not self.name_free(want, bytes(row[0])):
            return "another account is called %s" % want
        self.set_name(bytes(row[0]), want)
        self.db.commit()
        return None

    def ban(self, name, on=True):
        """-> None, or why not. A banned account is not ranked (its game plays on, unranked) until unbanned."""
        cur = self.db.execute("UPDATE players SET banned = ? WHERE name = ?", (1 if on else 0, name))
        self.db.commit()
        return None if cur.rowcount else "no account called %s" % name

    def delete(self, name):
        """-> None, or why not. Its games and sets stay (without a name); the game signs up again as a new account."""
        row = self.db.execute("SELECT id FROM players WHERE name = ?", (name,)).fetchone()
        if row is None:
            return "no account called %s" % name
        self.db.execute("DELETE FROM aliases WHERE account = ?", (row[0],))
        self.db.execute("DELETE FROM players WHERE id = ?", (row[0],))
        self.db.commit()
        return None

    def level_rivals(self, x, now=None):
        """(2026-12-07, rule 1) how many different people x played counted games against at its level"""
        return self.level_activity(x, now)[1]

    def level_activity(self, x, now=None):
        """(2026-12-07, rule 1) x's counted games at its level in the last DECAY_GRACE days: (how many games, how many
        different people). At its level: the opponent was not DECAY_GAP or more below it and had DECAY_LEVEL_MIN_RATING
        (Oro III's line) at least, by the ratings before the game, and its rank now is Oro III or above (placed: a new
        player's 1500 is not Oro)"""
        now = self.now() if now is None else now
        rows = self.db.execute("SELECT o.id FROM games g JOIN players o ON o.id = CASE WHEN g.p1 = ? THEN g.p2 ELSE g.p1 END"
                               " WHERE g.state IN ('ok', 'left') AND g.at > ? AND o.rank >= ? AND o.rank <= ?"
                               " AND ((g.p1 = ? AND (g.r1 IS NULL OR g.r2 IS NULL OR (g.r2 > g.r1 - ? AND g.r2 >= ?)))"
                               " OR (g.p2 = ? AND (g.r1 IS NULL OR g.r2 IS NULL OR (g.r1 > g.r2 - ? AND g.r1 >= ?))))",
                               (x, now - DECAY_GRACE * DAY, DECAY_LEVEL_MIN, T_LEYENDA,
                                x, DECAY_GAP, DECAY_LEVEL_MIN_RATING, x, DECAY_GAP, DECAY_LEVEL_MIN_RATING)).fetchall()
        opps = [r[0] for r in rows if r[0] is not None]
        return len(opps), len(set(opps))

    def decay(self):
        """(2026-12-03, rule 1) a placed player of Platino or above (stored rank) not active (`active`: the last time it had
        DECAY_GAMES games at its level against DECAY_RIVALS different people in DECAY_GRACE days,
        else `played` for a database from before the column) for DECAY_GRACE days loses
        DECAY_PER_DAY points then, and again each further day, down to DECAY_FLOOR at most; its rank follows. Idempotent (the days
        already applied are kept in `decayed`); the lobby runs it every hour. Returns [(name, points lost, rank before,
        rank after)]."""
        now, out = self.now(), []
        for pid, name, rating, code, played, done in self.db.execute(
                "SELECT id, name, rating, rank, COALESCE(active, played), decayed FROM players WHERE banned = 0 AND rank >= ? AND rank <= ?"
                " AND COALESCE(active, played) IS NOT NULL",
                (DECAY_FROM, T_GRAN_MAESTRO)).fetchall():
            due = int((now - played) // DAY) - DECAY_GRACE + 1         # (2026-12-06, owner: charged as the 3 days are complete)
            if due <= done:
                continue
            lost = min((due - done) * DECAY_PER_DAY, max(0.0, rating - DECAY_FLOOR))
            self.db.execute("UPDATE players SET rating = ?, decayed = ? WHERE id = ?", (rating - lost, due, pid))
            if lost > 0:
                out.append((name, lost, code, self.update_rank(pid)))
        if out:
            self.db.commit()
        return out

    def board(self, db=None):
        """(2026-12-03) the table's order: the rank, then the points, then the name. Rows (id, name, rating, rd, wins,
        losses, stored rank, played, rank shown, points shown): the last two are the stored rank and the rating for now (a
        penalty shown for inactivity may change them later)."""
        db = db or self.db
        out = []
        for pid, name, rating, rd, w, l, code, played in db.execute(
                "SELECT id, name, rating, rd, wins, losses, rank, played FROM players WHERE banned = 0").fetchall():
            out.append((pid, name, rating, rd, w, l, code, played, code, rating))
        out.sort(key=lambda r: (-r[8], -r[9], r[1].lower()))
        return out

    @staticmethod
    def board_leader(board):
        """the id at the top of a board among the placed ones when it is Leyenda (shown at least Gran Maestro), else None"""
        top = next((r for r in board if r[8] >= T_FIRST), None)
        return bytes(top[0]) if top is not None and top[8] >= LEYENDA_FROM else None

    def rank(self, pid):
        """pid's place in the table (1 = first), 0 = not ranked"""
        for i, r in enumerate(self.board()):
            if bytes(r[0]) == bytes(pid):
                return i + 1
        return 0

    def player(self, pid):
        return self.db.execute("SELECT name, rating, rd, vol, wins, losses FROM players WHERE id = ?", (pid,)).fetchone()

    # ---- (2026-12-04) live streams (live.py, /live)
    def stream_info(self, pid, new_key=False):
        """an account's stream settings, made the first time: {"stream_id": its path on this server's video server
        (s + 8 hex digits, public), "stream_key": the secret OBS sends, "youtube": its channel id or None, "yt_title"}.
        new_key: a new secret (the old one stops working)."""
        row = self.db.execute("SELECT stream_id, stream_key, yt_channel, yt_title FROM players WHERE id = ?", (pid,)).fetchone()
        if row is None:
            return None
        sid, key, yt, title = row
        if not sid:
            while True:
                sid = "s" + secrets.token_hex(4)
                if self.db.execute("SELECT 1 FROM players WHERE stream_id = ?", (sid,)).fetchone() is None:
                    break
        if not key or new_key:
            key = secrets.token_hex(12)
        if (sid, key) != row[:2]:
            self.db.execute("UPDATE players SET stream_id = ?, stream_key = ? WHERE id = ?", (sid, key, pid))
            self.db.commit()
        return {"stream_id": sid, "stream_key": key, "youtube": yt, "yt_title": title}

    def set_youtube(self, pid, channel, title):
        """an account's YouTube channel (None: none)"""
        self.db.execute("UPDATE players SET yt_channel = ?, yt_title = ? WHERE id = ?", (channel or None, (title or "")[:80] or None, pid))
        self.db.commit()

    # ---- ranks
    def beaten(self, acc, season=None):
        """distinct opponents acc beat in counted games of the season"""
        season = self.season() if season is None else season
        return self.db.execute("SELECT COUNT(DISTINCT CASE WHEN winner = 0 THEN p2 ELSE p1 END) FROM games WHERE season = ? AND state IN ('ok', 'left')"
                               " AND ((p1 = ? AND winner = 0) OR (p2 = ? AND winner = 1))", (season, acc, acc)).fetchone()[0]

    def bonus(self, acc, points):
        """(2026-12-08, owner: a tournament's prizes are rating points) points added to acc's rating; its rank follows (as
        after a game: placement, the variety the rank needs). Returns (rating before, after, rank) or None (no such player)."""
        row = self.db.execute("SELECT rating FROM players WHERE id = ?", (acc,)).fetchone()
        if row is None:
            return None
        self.db.execute("UPDATE players SET rating = ? WHERE id = ?", (row[0] + points, acc))
        code = self.update_rank(acc)
        self.db.commit()
        return row[0], row[0] + points, code

    def update_rank(self, acc):
        """the rank stored for acc after a change of its rating (placement, the line's margin, the variety the rank
        needs). Returns it."""
        row = self.db.execute("SELECT rating, rank FROM players WHERE id = ?", (acc,)).fetchone()
        if row is None:
            return T_NONE
        rating, prev = row
        season = self.season()
        if self.counted_games(acc, season) < PLACEMENT_GAMES:
            code = T_PLACEMENT
        else:
            code = rank_of_rating(rating)
            if T_FIRST <= prev <= T_GRAN_MAESTRO and code < prev and rank_of_rating(rating + RANK_HYSTERESIS) >= prev:
                code = prev                              # (a few points under the line: not down yet)
            code = min(code, variety_cap(self.beaten(acc, season))[0])
        if code != prev:
            self.db.execute("UPDATE players SET rank = ? WHERE id = ?", (code, acc))
        self._lead_at = None                             # (the leader may have changed)
        return code

    def leader(self):
        """the account at the top of the table among the placed ones (Leyenda when it is at least Gran Maestro)"""
        return self.board_leader(self.board())

    def standing(self, acc):
        """what the game shows of acc's rank: {"rank" (code, Leyenda included), "rating_rank" (what the rating alone is
        worth), "placed" (counted games this season), "beaten", "beaten_need" (distinct wins the next locked rank needs, 0
        none)}; None: no account"""
        row = self.db.execute("SELECT rating, rank, banned, rd, played FROM players WHERE id = ?", (acc,)).fetchone() if acc else None
        if row is None or row[2]:
            return None
        rating, code = row[0], row[1]
        season = self.season()
        placed = self.counted_games(acc, season)
        beaten = self.beaten(acc, season)
        cap, need = variety_cap(beaten)
        raw = rank_of_rating(rating)
        if code >= T_FIRST and acc == self.leader():
            code = T_LEYENDA
        return {"rank": code, "rating_rank": raw, "placed": placed, "beaten": beaten, "beaten_need": need if raw > cap else 0}

    def rank_code(self, acc):
        """acc's rank code (Leyenda included), cheap: the stored rank (the lobby asks it for every name it shows)"""
        row = self.db.execute("SELECT rank, banned, rating, rd, played FROM players WHERE id = ?", (acc,)).fetchone() if acc else None
        if row is None or row[1]:
            return T_NONE
        code = row[0]
        if code >= LEYENDA_FROM:
            t = self.now()
            if getattr(self, "_lead_at", None) is None or t - self._lead_at > 5.0 or t < self._lead_at:
                self._lead, self._lead_at = self.leader(), t
            if acc == self._lead:
                return T_LEYENDA
        return code

    # ---- results: one game, one rating period
    def report(self, pid, opp, r, ip=None):
        """A RESULT from account pid (whose rollback opponent is account opp). r: dict seed, slot (0 / 1: pid's own slot),
        stage, chara (2), stocks (2), dmg (2), frames, rule_kind, stock, desyncs, flags. ip: pid's public address (the
        same on both sides: not counted). Returns the outcome once the game is settled ({account: outcome}, see apply),
        or None while the other report is waited for."""
        if r["seed"] in self.settled:
            return self.settled[r["seed"]]
        if pid == opp:
            return None
        p = self.pending.setdefault(r["seed"], {"at": self.now(), "reports": {}, "pair": frozenset((pid, opp)), "ips": {}})
        if pid not in p["pair"]:
            return None
        p["reports"][pid] = dict(r)
        p["ips"][pid] = ip
        if len(p["reports"]) < 2:
            return None
        del self.pending[r["seed"]]
        return self.settle(r["seed"], p)

    def sweep(self):
        """Games whose second report did not come in time: settled with one (a left game, else disputed). Returns
        [(seed, {account: outcome})]."""
        out = []
        for seed, p in list(self.pending.items()):
            if self.now() - p["at"] > REPORT_WAIT:
                del self.pending[seed]
                out.append((seed, self.settle(seed, p)))
        return out

    def gone(self, acc):
        """acc's game left the lobby: the games it did not report are settled now with the other's report (a game it
        left is lost, see check), not REPORT_WAIT later. Returns [(seed, {account: outcome})]."""
        out = []
        for seed, p in list(self.pending.items()):
            if acc in p["pair"] and acc not in p["reports"]:
                del self.pending[seed]
                out.append((seed, self.settle(seed, p)))
        return out

    def note_crash(self, acc):
        """(2026-12-09, owner: a game that ends in OUR error must not cost its player the leaver's 40) acc's game said it is
        ending in an error (a crash, or a fight left because a game error could not be repaired): a game it does not
        report now is not "left" (check)"""
        self.crashed[acc] = self.now()

    def crashed_in(self, acc, r):
        """acc's game ended in an error during the game of report r (or after it, before it was settled)"""
        t = self.crashed.get(acc)
        return t is not None and t >= self.now() - (r.get("frames", 0) / 60.0 + REPORT_WAIT + 120.0)

    def check(self, reports, pair=None):
        """(state, why text, accounts by slot, the agreed report, winner slot). state: "ok", "left", "draw", "disputed"."""
        if len(reports) != 2:
            (a, ra), = reports.items()
            by_slot = None
            if pair is not None and len(pair) == 2 and ra["slot"] in (0, 1):
                b = next(x for x in pair if x != a)
                by_slot = (a, b) if ra["slot"] == 0 else (b, a)
                if self.crashed_in(b, ra) and not ra["desyncs"]:
                    # (2026-12-09) the other game ended in an error: not a leaver. A game played to its end counts as
                    # played (an ordinary result, no LEAVE_PENALTY); one cut in the fight is not counted
                    if (not ra["flags"] & (F_ABANDON | F_DISCONNECT) and ra["flags"] & F_STOCKS_FALLS and ra.get("rule_kind") == 1
                            and ra["frames"] >= LEAVE_MIN_FRAMES and min(ra["stocks"]) == 0 and max(ra["stocks"]) > 0
                            and game_winner(ra["stocks"], ra["dmg"]) is not None):
                        return "ok", "finished; the other game ended in an error after it", by_slot, ra, game_winner(ra["stocks"], ra["dmg"])
                    return "disputed", "the other game ended in an error", by_slot, ra, None
            if by_slot and ra["flags"] & F_DISCONNECT and ra["frames"] >= LEAVE_MIN_FRAMES and not ra["desyncs"]:
                return "left", "the other game left", by_slot, ra, ra["slot"]
            q = pause_quit_loser(ra, ra["flags"])
            if by_slot and not ra["desyncs"] and q is not None:
                return "left", "left from the pause on the last stock", by_slot, ra, 1 - q
            # (2026-12-09, owner: "if there is a disconnection and it is your fault, on the last stock, the one who stayed wins")
            # one report only of a stock match left before its end (abandoned, nobody's pause): the game that did not report
            # is the one that dropped (its game or its internet: the other's game stayed and sent this). Its player on his
            # last stock: the one who stayed wins. With more stocks: not counted, as before. (Both games reporting = both
            # stayed: nobody's fault, not counted.)
            q = 1 - ra["slot"] if ra["slot"] in (0, 1) else None
            if (by_slot and q is not None and not ra["desyncs"] and ra["flags"] & F_ABANDON and ra["flags"] & F_STOCKS_FALLS
                    and not ra["flags"] & (F_PAUSED_P1 | F_PAUSED_P2) and ra.get("rule_kind") == 1
                    and ra["frames"] >= LEAVE_MIN_FRAMES and ra["stocks"][q] == 1 and ra["stocks"][ra["slot"]] >= 1):
                return "left", "dropped on the last stock", by_slot, ra, ra["slot"]
            # (2026-12-09, owner: "people ragequit so as not to lose points": GLOW ON closed his game as he lost his last
            # stock, so only Porky's report came and the game was not counted) a game played to its end (a stock match with
            # one side at 0 stocks, the falls counted, nothing abandoned or cut, no desync) counts with the one report: the
            # loser's report is the one that never comes when he closes the game on the results screen
            if (by_slot and not ra["desyncs"] and not ra["flags"] & (F_ABANDON | F_DISCONNECT) and ra["flags"] & F_STOCKS_FALLS
                    and ra["frames"] >= LEAVE_MIN_FRAMES and ra.get("rule_kind") == 1 and min(ra["stocks"]) == 0
                    and max(ra["stocks"]) > 0):
                w = game_winner(ra["stocks"], ra["dmg"])
                if w is not None:
                    return ("left" if w == ra["slot"] else "ok"), "finished, the other game sent no result", by_slot, ra, w      # (the winner left: an ordinary win)
            return "disputed", "one report only", by_slot, ra, None
        (a, ra), (b, rb) = reports.items()
        if {ra["slot"], rb["slot"]} != {0, 1}:
            return "disputed", "slots differ", None, ra, None
        by_slot = (a, b) if ra["slot"] == 0 else (b, a)
        keys = ("stage", "stocks", "dmg", "rule_kind", "stock")
        if any(list(ra[k]) != list(rb[k]) if isinstance(ra[k], (list, tuple)) else ra[k] != rb[k] for k in keys):
            return "disputed", "reports differ", by_slot, ra, None
        if list(ra["chara"]) != list(rb["chara"]):      # (2026-12-01) the fighters are only shown, they never decide a game:
            ra = dict(ra, chara=[0, 0])                  # two reports that differ there keep none
        if ra["desyncs"] or rb["desyncs"]:
            return "disputed", "desync", by_slot, ra, None
        q = pause_quit_loser(ra, ra["flags"] | rb["flags"])
        if q is not None and not (ra["flags"] | rb["flags"]) & F_DISCONNECT:
            return "left", "left from the pause on the last stock", by_slot, ra, 1 - q
        if (ra["flags"] | rb["flags"]) & (F_ABANDON | F_DISCONNECT):
            return "disputed", "abandoned", by_slot, ra, None
        if self.legal_stages is not None and ra["stage"] not in self.legal_stages:
            return "disputed", "stage not legal", by_slot, ra, None
        w = game_winner(ra["stocks"], ra["dmg"])
        if w is None:
            return "draw", None, by_slot, ra, None
        return "ok", None, by_slot, ra, w

    def suspicious(self, r, winner):
        """a game won without losing a stock, faster than SUSPECT_FRAMES per stock taken (someone let the other win)"""
        stock = r.get("stock") or 0
        if stock < 2 or not r.get("flags", 0) & F_STOCKS_FALLS:
            return False
        won_left, lost_left = r["stocks"][winner], r["stocks"][1 - winner]
        taken = stock - lost_left
        return won_left >= stock and taken > 0 and r["frames"] < SUSPECT_FRAMES * taken

    def settle(self, seed, p):
        state, why, by_slot, r, winner = self.check(p["reports"], p.get("pair"))
        ips = p.get("ips") or {}
        out = self.apply(seed, state, why, by_slot, r, winner, ips)
        self.settled[seed] = out
        if len(self.settled) > 4096:
            self.settled.pop(next(iter(self.settled)))
        return out

    def outcome(self, acc, seed, state, why_code, delta=0.0, before=T_NONE, weight=0.0, opp=None):
        """what one player is told of a settled game (and kept for the next RESULT_ACK / WELCOME)"""
        st = self.standing(acc)
        o = {"seed": seed, "state": state, "why": why_code, "delta": delta, "rank_before": before,
             "rank": st["rank"] if st else T_NONE, "weight": weight,
             "opp": (self.player(opp) or ("",))[0] if opp else ""}
        self.last[acc] = o
        return o

    def apply(self, seed, state, why, by_slot, r, winner, ips):
        """A settled game: recorded, and when it counts both ratings and ranks change. Returns {account: outcome}."""
        now = self.now()
        season = self.season()
        a, b = by_slot if by_slot else (None, None)
        pa = self.db.execute("SELECT rating, rd, vol, played, banned, rank FROM players WHERE id = ?", (a,)).fetchone() if a else None
        pb = self.db.execute("SELECT rating, rd, vol, played, banned, rank FROM players WHERE id = ?", (b,)).fetchone() if b else None
        before = {a: self.rank_code(a) if pa else T_NONE, b: self.rank_code(b) if pb else T_NONE}
        why_side = {a: WHY_DISPUTED, b: WHY_DISPUTED}
        deltas, weights = {a: 0.0, b: 0.0}, {a: 0.0, b: 0.0}
        if state == "draw":
            why_side = {a: WHY_DRAW, b: WHY_DRAW}
        elif state in ("ok", "left"):
            if pa is None or pb is None or pa[4] or pb[4]:
                state, why, why_side = "unrated", "a player without an account", {a: WHY_UNRANKED, b: WHY_UNRANKED}
            elif ips.get(a) and ips.get(a) == ips.get(b) and not str(ips.get(a)).startswith("127."):     # (loopback: a test on one PC)
                state, why, why_side = "unrated", "same network", {a: WHY_SAME_NET, b: WHY_SAME_NET}
            elif state == "ok" and self.suspicious(r, winner):
                state, why, why_side = "review", "won without losing a stock, very fast", {a: WHY_REVIEW, b: WHY_REVIEW}
        cur = self.db.execute("INSERT INTO games (seed, at, state, why, stage, chara1, chara2, stocks1, stocks2, dmg1, dmg2, frames, winner,"
                              " season, p1, p2, flags, stock) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                              (seed & 0x7FFFFFFFFFFFFFFF, now, state, why, r.get("stage"), (r["chara"][0] or 0) & 0x7FFFFFFFFFFFFFFF,
                               (r["chara"][1] or 0) & 0x7FFFFFFFFFFFFFFF, r["stocks"][0], r["stocks"][1], r["dmg"][0], r["dmg"][1],
                               r["frames"], winner, season, a, b, r.get("flags", 0), r.get("stock")))
        gid = cur.lastrowid
        if state in ("ok", "left"):
            deltas, weights, why_side = self.rate(gid, a, b, winner, state)
            if state == "left":
                self.db.execute("UPDATE games SET told = 0 WHERE id = ?", (gid,))
        self.db.commit()
        out = {}
        for acc, opp in ((a, b), (b, a)):
            if acc is not None:
                out[acc] = self.outcome(acc, seed, state, why_side[acc], deltas[acc], before[acc], weights[acc], opp)
        return out

    def pair_history(self, a, b, before_id):
        """counted games of a against b in the last PAIR_WINDOW (before game before_id): (how many, a's net rating change)"""
        rows = self.db.execute("SELECT p1, d1, d2 FROM games WHERE state IN ('ok', 'left') AND at > ? AND id < ? AND"
                               " ((p1 = ? AND p2 = ?) OR (p1 = ? AND p2 = ?))", (self.now() - PAIR_WINDOW, before_id, a, b, b, a)).fetchall()
        net = sum((d1 if bytes(p1) == a else d2) or 0.0 for p1, d1, d2 in rows)
        return len(rows), net

    def rate(self, gid, a, b, winner, state):
        """the rating change of game gid (counted: a is player 1, b player 2, winner its slot). Returns (deltas, weights,
        why) by account and writes them to the game's row."""
        now = self.now()
        season = self.season()
        rows = {x: self.db.execute("SELECT rating, rd, vol, played FROM players WHERE id = ?", (x,)).fetchone() for x in (a, b)}
        cur = {x: (rows[x][0], idle_rd(rows[x][1], rows[x][2], now - rows[x][3]) if rows[x][3] else rows[x][1], rows[x][2]) for x in (a, b)}
        placed = {x: self.counted_games(x, season) - 1 >= PLACEMENT_GAMES for x in (a, b)}     # (this game is already counted)
        n, _ = self.pair_history(a, b, gid)
        pair_w = 1.0 if n < PAIR_FULL else PAIR_FULL / float(n + 1)
        deltas, weights, why = {}, {}, {}
        for x, o, s in ((a, b, 1.0 if winner == 0 else 0.0), (b, a, 1.0 if winner == 1 else 0.0)):
            r0, rd0, v0 = cur[x]
            nr, nrd, nv = glicko2(r0, rd0, v0, [(cur[o][0], cur[o][1], s)])
            w = pair_w * (PLACEMENT_OPP_WEIGHT if placed[x] and not placed[o] else 1.0)
            d = w * (nr - r0)
            far_below = cur[o][0] <= r0 - UPSET_GAP
            if placed[x] and far_below:                  # (2026-12-03, rule 3) a win against one far below gives little
                d = min(d, UPSET_MAX_GAIN)                # (a loss: Glicko's own, not capped)
            cap = PAIR_NET_CAP if placed[x] else PAIR_NET_CAP_PLACEMENT
            capped = False
            net = self.pair_history(x, o, gid)[1] if cap else 0.0
            if not cap:
                pass                                     # (2026-12-01, owner: no daily limit against one opponent)
            elif d > 0 and d > cap - net:
                d, capped = max(0.0, cap - net), True
            elif d < 0 and -d > cap + net:
                d, capped = -max(0.0, cap + net), True
            if state == "left" and not s:               # (2026-12-09) the one who left: LEAVE_PENALTY at least
                d = min(d, -LEAVE_PENALTY)
            deltas[x], weights[x] = d, w
            why[x] = (WHY_OPP_LEFT if s else WHY_YOU_LEFT) if state == "left" else WHY_PAIR_CAP if capped else WHY_REDUCED if pair_w < 1.0 \
                else WHY_PLACEMENT_OPP if w < 1.0 else WHY_COUNTED
            self.db.execute("UPDATE players SET rating = ?, rd = ?, vol = ?, played = ?, wins = wins + ?, losses = losses + ? WHERE id = ?",
                            (r0 + d, rd0 + w * (nrd - rd0), v0 + w * (nv - v0), now, int(s == 1.0), int(s == 0.0), x))
        self.db.execute("UPDATE games SET r1 = ?, r2 = ?, d1 = ?, d2 = ?, w1 = ?, w2 = ?, why1 = ?, why2 = ? WHERE id = ?",
                        (cur[a][0], cur[b][0], deltas[a], deltas[b], weights[a], weights[b], why[a], why[b], gid))
        for x in (a, b):                                 # (rule 1) DECAY_GAMES at its level, DECAY_RIVALS people, keep the decay away
            games, people = self.level_activity(x, now)
            if games >= DECAY_GAMES and people >= DECAY_RIVALS:
                self.db.execute("UPDATE players SET active = ?, decayed = 0 WHERE id = ?", (now, x))
        for x in (a, b):
            self.update_rank(x)
        return deltas, weights, why

    # ---- the admin's review of games
    def reviews(self, n=50):
        """games waiting for the admin, and the latest ones not counted for being suspicious or from the same network"""
        db = sqlite3.connect(self.path)
        try:
            rows = db.execute("SELECT g.id, g.at, g.state, g.why, a.name, b.name, g.stocks1, g.stocks2, g.frames, g.winner, g.stock"
                              " FROM games g LEFT JOIN players a ON a.id = g.p1 LEFT JOIN players b ON b.id = g.p2"
                              " WHERE g.state IN ('review', 'unrated') ORDER BY g.state = 'review' DESC, g.id DESC LIMIT ?", (n,)).fetchall()
            return [{"id": gid, "at": at, "state": st, "why": why, "players": [n1, n2], "stocks": [s1, s2], "seconds": (fr or 0) // 60,
                     "winner": w, "stock": stock} for gid, at, st, why, n1, n2, s1, s2, fr, w, stock in rows]
        finally:
            db.close()

    def approve(self, gid):
        """the admin counts a game in review (with the ratings of now). -> None, or why not"""
        row = self.db.execute("SELECT state, p1, p2, winner FROM games WHERE id = ?", (gid,)).fetchone()
        if row is None or row[0] != "review":
            return "that game is not waiting for review"
        a, b, w = bytes(row[1]), bytes(row[2]), row[3]
        if self.player(a) is None or self.player(b) is None:
            return "one of the two accounts is gone"
        self.db.execute("UPDATE games SET state = 'ok', at = ? WHERE id = ?", (self.now(), gid))
        self.rate(gid, a, b, w, "ok")
        self.db.commit()
        return None

    def void(self, gid):
        """the admin takes a counted game back (its rating changes are undone) or rejects one in review. -> None, or why not"""
        row = self.db.execute("SELECT state, p1, p2, d1, d2, winner FROM games WHERE id = ?", (gid,)).fetchone()
        if row is None or row[0] not in ("ok", "left", "review"):
            return "that game is not counted"
        if row[0] in ("ok", "left"):
            for acc, d, won in ((row[1], row[3], row[5] == 0), (row[2], row[4], row[5] == 1)):
                if acc is not None:
                    self.db.execute("UPDATE players SET rating = rating - ?, wins = MAX(0, wins - ?), losses = MAX(0, losses - ?) WHERE id = ?",
                                    (d or 0.0, int(won), int(not won), acc))
        self.db.execute("UPDATE games SET state = 'void', why = 'taken back by the admin', told = NULL WHERE id = ?", (gid,))
        for acc in (row[1], row[2]):
            if acc is not None:
                self.update_rank(bytes(acc))
        self.db.commit()
        return None

    # ---- seasons
    def new_season(self, name):
        """ends the season (each player's final rank and place kept) and starts `name`: every rating halfway back to
        1500, the RD up to at least 200, placement again. Returns the new season's id."""
        old = self.season()
        lead = self.leader()
        place = 0
        for r in self.board():
            pid, rating, code = r[0], r[2], r[8]
            if code < T_FIRST:
                continue
            place += 1
            self.db.execute("INSERT OR REPLACE INTO season_results (season, account, rank, rating, place) VALUES (?, ?, ?, ?, ?)",
                            (old, pid, T_LEYENDA if bytes(pid) == lead else code, rating, place))
        self.db.execute("UPDATE seasons SET ended = ? WHERE id = ?", (self.now(), old))
        cur = self.db.execute("INSERT INTO seasons (name, started) VALUES (?, ?)", (name, self.now()))
        self.db.execute("UPDATE players SET rating = 1500 + (rating - 1500) / 2, rd = MAX(rd, 200), rank = ?, decayed = 0, active = NULL", (T_PLACEMENT,))
        self.db.commit()
        return cur.lastrowid

    # ---- sets (the ladder queue's matches and tournaments: a record of the set; each game was rated by itself)
    def open_set(self, p1, p2):
        """p1 / p2 (ladder ids, p1 = the rollback match's player 1) start playing: their open set, or a new one."""
        row = self.db.execute("SELECT id, p1 FROM sets WHERE state = 'open' AND ((p1 = ? AND p2 = ?) OR (p1 = ? AND p2 = ?))",
                              (p1, p2, p2, p1)).fetchone()
        if row is not None:
            return row[0]
        for p in (p1, p2):        # any other open set of either is left half-played
            self.void_sets(p, "a new set started")
        cur = self.db.execute("INSERT INTO sets (season, p1, p2, opened) VALUES (?, ?, ?, ?)", (self.season(), p1, p2, self.now()))
        self.db.commit()
        return cur.lastrowid

    # ---- (2026-12-09) the leaver's warning
    def left_notices(self, acc):
        """acc's games lost by leaving that his game has not shown yet: [{gid, at, kind (LEFT_KINDS, 0 other), delta, opp}]"""
        rows = self.db.execute("SELECT id, at, why, p1, p2, d1, d2, winner FROM games WHERE state = 'left' AND told = 0 AND"
                               " ((p1 = ? AND winner = 1) OR (p2 = ? AND winner = 0)) ORDER BY id", (acc, acc)).fetchall()
        out = []
        for gid, at, why, p1, p2, d1, d2, w in rows:
            mine = w == 1                                # (p1 left: player 2 won)
            opp = bytes(p2 if mine else p1) if (p2 if mine else p1) is not None else None
            out.append({"gid": gid, "at": at, "kind": LEFT_KINDS.get(why, 0), "delta": (d1 if mine else d2) or 0.0,
                        "opp": (self.player(opp) or ("",))[0] if opp else ""})
        return out

    def left_seen(self, acc, gid):
        """acc's game showed the warning of game gid"""
        n = self.db.execute("UPDATE games SET told = 1 WHERE id = ? AND told = 0 AND state = 'left' AND"
                            " ((p1 = ? AND winner = 1) OR (p2 = ? AND winner = 0))", (gid, acc, acc)).rowcount
        self.db.commit()
        return n > 0

    def void_sets(self, pid, why="left"):
        n = self.db.execute("UPDATE sets SET state = 'void', closed = ? WHERE state = 'open' AND (p1 = ? OR p2 = ?)",
                            (self.now(), pid, pid)).rowcount
        self.db.commit()
        return n

    def open_set_of(self, a, b):
        return self.db.execute("SELECT id, p1, p2, w1, w2 FROM sets WHERE state = 'open' AND ((p1 = ? AND p2 = ?) OR (p1 = ? AND p2 = ?))",
                               (a, b, b, a)).fetchone()

    def close_set(self, set_id, winner):
        """the set is over (winner 1 / 2): recorded with both ratings as they are now (its games changed them)"""
        _, p1, p2 = self.db.execute("SELECT id, p1, p2 FROM sets WHERE id = ?", (set_id,)).fetchone()
        a, b = self.player(p1), self.player(p2)
        self.db.execute("UPDATE sets SET state = 'done', closed = ?, winner = ?, r1_before = ?, r1_after = ?, r2_before = ?, r2_after = ?"
                        " WHERE id = ?", (self.now(), winner, a[1] if a else None, a[1] if a else None, b[1] if b else None, b[1] if b else None, set_id))

    def record_set(self, p1, p2, winner, w1, w2, tid=None, games=(), before=None):
        """p1 / p2 (accounts) played a set that winner (1 / 2) won w1 - w2 (the ladder queue, a rated tournament). Its
        games were rated one by one (report): the set is a record. before: (p1's rating, p2's) when the set started (for
        the "before -> after" shown), else now. Returns ((p1 rating before, after), (p2 before, after)), or None when one
        of the two has no account."""
        a, b = self.player(p1), self.player(p2)
        if a is None or b is None or p1 == p2:
            return None
        rb = before or (a[1], b[1])
        self.db.execute("INSERT INTO sets (season, p1, p2, opened, closed, state, winner, w1, w2, tid, r1_before, r1_after, r2_before, r2_after)"
                        " VALUES (?, ?, ?, ?, ?, 'done', ?, ?, ?, ?, ?, ?, ?, ?)",
                        (self.season(), p1, p2, self.now(), self.now(), winner, w1, w2, tid, rb[0], a[1], rb[1], b[1]))
        self.db.commit()
        return (rb[0], a[1]), (rb[1], b[1])

    def matches(self, n=30):
        """the latest sets with a match page (the ladder queue's): names, score, winner, ratings (the web page)"""
        db = sqlite3.connect(self.path)
        try:
            rows = db.execute("SELECT s.tid, a.name, b.name, s.w1, s.w2, s.winner, s.closed, s.r1_before, s.r1_after, s.r2_before, s.r2_after"
                              " FROM sets s JOIN players a ON a.id = s.p1 JOIN players b ON b.id = s.p2"
                              " WHERE s.state = 'done' AND s.tid IS NOT NULL AND s.w1 + s.w2 > 0"     # (2026-12-01: this season's, played)
                              " AND s.season = (SELECT MAX(id) FROM seasons) ORDER BY s.id DESC LIMIT ?", (n,)).fetchall()
            return [{"tid": tid, "players": [n1, n2], "score": [w1, w2], "winner": winner, "closed": closed,
                     "rating": [[round(r1b), round(r1a)], [round(r2b), round(r2a)]] if r1b is not None else None}
                    for tid, n1, n2, w1, w2, winner, closed, r1b, r1a, r2b, r2a in rows]
        finally:
            db.close()

    def recent(self, n=30):
        """(2026-12-01) this season's latest games of everyone (the web page): names, winner, stocks, rating changes, fighters"""
        db = sqlite3.connect(self.path)
        try:
            rows = db.execute("SELECT g.at, g.state, a.name, b.name, g.winner, g.stocks1, g.stocks2, g.d1, g.d2, g.chara1, g.chara2"
                              " FROM games g JOIN players a ON a.id = g.p1 JOIN players b ON b.id = g.p2"
                              " WHERE g.season = (SELECT MAX(id) FROM seasons) AND g.state IN ('ok', 'left', 'review', 'draw')"
                              " ORDER BY g.id DESC LIMIT ?", (n,)).fetchall()
            return [{"at": at, "state": state, "players": [n1, n2], "winner": winner, "stocks": [s1, s2],
                     "delta": [round(d1 or 0), round(d2 or 0)] if state in ("ok", "left") else None,
                     "chara": [c1, c2] if c1 and c2 else None}
                    for at, state, n1, n2, winner, s1, s2, d1, d2, c1, c2 in rows]
        finally:
            db.close()

    # ---- web (never ids, keys or addresses)
    def table(self):
        """every account: name, rank (code and name), rating, wins / losses, counted games this season, its fighters"""
        db = sqlite3.connect(self.path)
        try:
            season = db.execute("SELECT id FROM seasons WHERE ended IS NULL ORDER BY id DESC").fetchone()[0]
            rows = self.board(db)
            lead = self.board_leader(rows)
            out = []
            for pid, name, rating, rd, w, l, _, played, code, eff in rows:
                placed = db.execute("SELECT COUNT(*) FROM games WHERE season = ? AND state IN ('ok', 'left') AND (p1 = ? OR p2 = ?)",
                                    (season, pid, pid)).fetchone()[0]
                if code < T_FIRST and placed == 0 and w + l == 0:
                    continue                             # (accounts that never played a counted game: not in the table)
                mains = db.execute("SELECT c, COUNT(*) n FROM (SELECT chara1 c FROM games WHERE state IN ('ok', 'left') AND p1 = ? AND chara2 != 0"
                                   " UNION ALL SELECT chara2 FROM games WHERE state IN ('ok', 'left') AND p2 = ? AND chara1 != 0)"
                                   " WHERE c IS NOT NULL AND c != 0 GROUP BY c ORDER BY n DESC LIMIT 3", (pid, pid)).fetchall()
                code = T_LEYENDA if bytes(pid) == lead else code
                out.append({"name": name, "rating": round(eff), "rd": round(rd), "wins": w, "losses": l, "rank": code,
                            "rank_name": rank_name(code), "placed": placed, "placement": PLACEMENT_GAMES, "played": played,
                            "main": "%016x" % mains[0][0] if mains else None, "mains": [m[0] for m in mains]})
            return out
        finally:
            db.close()

    def history(self, name):
        """a player's page: rank, its games (newest first), its sets, its former names and past seasons"""
        db = sqlite3.connect(self.path)
        try:
            row = db.execute("SELECT id, name, rating, rank, wins, losses FROM players WHERE name = ?", (name,)).fetchone()
            if row is None:
                return None
            pid = row[0]
            games = db.execute("SELECT g.at, g.state, g.p1, a.name, b.name, g.winner, g.stocks1, g.stocks2, g.d1, g.d2, g.why1, g.why2, g.chara1, g.chara2"
                               " FROM games g LEFT JOIN players a ON a.id = g.p1 LEFT JOIN players b ON b.id = g.p2"
                               " WHERE g.p1 = ? OR g.p2 = ? ORDER BY g.id DESC LIMIT 100", (pid, pid)).fetchall()
            gout = []
            for at, state, p1, n1, n2, winner, s1, s2, d1, d2, why1, why2, c1, c2 in games:
                me1 = p1 == pid
                gout.append({"at": at, "state": state, "opponent": (n2 if me1 else n1) or "?",
                             "won": None if winner is None else (winner == 0) == me1,
                             "stocks": [s1, s2] if me1 else [s2, s1], "delta": round((d1 if me1 else d2) or 0),
                             "why": why1 if me1 else why2, "chara": ((c1 if me1 else c2) or None) if c1 and c2 else None})
            sets = db.execute("SELECT s.p1, a.name, b.name, s.state, s.winner, s.w1, s.w2, s.closed, s.tid"
                              " FROM sets s JOIN players a ON a.id = s.p1 JOIN players b ON b.id = s.p2 WHERE (s.p1 = ? OR s.p2 = ?) AND s.state = 'done'"
                              " ORDER BY s.id DESC LIMIT 30", (pid, pid)).fetchall()
            sout = [{"opponent": n2 if p1 == pid else n1, "won": (winner == 1) == (p1 == pid), "score": [w1, w2] if p1 == pid else [w2, w1],
                     "closed": closed, "tid": tid} for p1, n1, n2, state, winner, w1, w2, closed, tid in sets]
            former = [r[0] for r in db.execute("SELECT name FROM names WHERE account = ? GROUP BY name ORDER BY MAX(at) DESC LIMIT 10", (pid,))
                      if r[0].lower() != row[1].lower()]
            seasons = [{"season": sn, "rank": code, "rank_name": rank_name(code), "place": place} for sn, code, place in db.execute(
                "SELECT s.name, r.rank, r.place FROM season_results r JOIN seasons s ON s.id = r.season WHERE r.account = ? ORDER BY r.season DESC", (pid,))]
            board = self.board(db)
            mine = next((r for r in board if bytes(r[0]) == bytes(pid)), None)
            code = T_LEYENDA if self.board_leader(board) == bytes(pid) else mine[8] if mine else row[3]
            # (2026-12-08, owner: "a player's profile with their wins and losses, the fighter they use most, the stage they win
            # most on ... every stat you can think of") every counted game of the player, oldest first, for the profile's
            # stats (the page computes them: seasons and fighters are filters there). t: time, w: won, o: the opponent's
            # name, c / oc: the fighters (ui_chara ids; the lobby turns them into names), st: the stage (match block +0x420),
            # s / os: stocks left, k: the rule's stocks, f: frames, r / orr: the ratings before, d: the points, x: someone
            # left (the loser), se: the season
            log = []
            for at, state, p1, n1, n2, winner, s1, s2, frames, stock, stage, c1, c2, r1, r2, d1, d2, sn in db.execute(
                    "SELECT g.at, g.state, g.p1, a.name, b.name, g.winner, g.stocks1, g.stocks2, g.frames, g.stock, g.stage, g.chara1, g.chara2,"
                    " g.r1, g.r2, g.d1, g.d2, g.season FROM games g LEFT JOIN players a ON a.id = g.p1 LEFT JOIN players b ON b.id = g.p2"
                    " WHERE (g.p1 = ? OR g.p2 = ?) AND g.state IN ('ok', 'left') AND g.winner IN (0, 1) ORDER BY g.id", (pid, pid)):
                me1 = p1 == pid
                log.append({"t": round(at), "w": int((winner == 0) == me1), "o": (n2 if me1 else n1) or "?",
                            "c": (c1 if me1 else c2) or 0, "oc": (c2 if me1 else c1) or 0, "st": stage,
                            "s": s1 if me1 else s2, "os": s2 if me1 else s1, "k": stock or 0, "f": frames or 0,
                            "r": round((r1 if me1 else r2) or 0), "orr": round((r2 if me1 else r1) or 0),
                            "d": round(((d1 if me1 else d2) or 0) * 10) / 10.0, "x": int(state == "left"), "se": sn})
            season_list = [{"id": sid, "name": sname} for sid, sname in db.execute("SELECT id, name FROM seasons ORDER BY id")]
            cur = db.execute("SELECT id FROM seasons WHERE ended IS NULL ORDER BY id DESC").fetchone()
            ranked = [r for r in board if r[8] >= T_FIRST]
            place = next((i + 1 for i, r in enumerate(ranked) if bytes(r[0]) == bytes(pid)), 0)
            return {"name": row[1], "rating": round(row[2]), "rank": code, "rank_name": rank_name(code), "wins": row[4], "losses": row[5],
                    "games": gout, "sets": sout, "former_names": former, "seasons": seasons,
                    "log": log, "season_list": season_list, "season_now": cur[0] if cur else None, "place": place, "of": len(ranked)}
        finally:
            db.close()
