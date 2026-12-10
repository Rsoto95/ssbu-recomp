#!/usr/bin/env python3
"""Unit tests of ladder.py: Glicko-2 against Glickman's worked example, identity (invitation, open sign-up, key proof,
names), a Bo3 with matching reports (both ratings change), disputed games (reports differ, a desync, one report only,
not the ladder's rules), draws, a set left half-played, and the web documents (no ids or keys).
LobbyLadderTest: the same through ssbu_lobby.py over UDP (JOIN 'L''D' sign-up by invitation, then the key proof only;
a JOIN without 'L''D' still joins, unranked; a Bo3 of RESULTs with RESULT_ACKs; /ladder.json and /player/<name>.json).
    python -m unittest tools/net/test_ladder.py        (standard library only)"""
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
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ladder as LD  # noqa: E402
import ssbu_lobby as L  # noqa: E402
from test_ssbu_lobby import Fake, free_port, free_tcp_port  # noqa: E402


class Clock:
    def __init__(self):
        self.t = 1000.0

    def __call__(self):
        return self.t


def report(seed, slot, stocks=(2, 0), dmg=(30, 80), **kw):
    r = {"seed": seed, "slot": slot, "stage": 7, "chara": (0x11, 0x22), "stocks": stocks, "dmg": dmg, "frames": 9000,
         "rule_kind": LD.RULE_STOCK, "stock": LD.LADDER_STOCKS, "desyncs": 0, "flags": 0}
    r.update(kw)
    return r


class Glicko2Test(unittest.TestCase):
    def test_paper_example(self):
        r, rd, vol = LD.glicko2(1500, 200, 0.06, [(1400, 30, 1), (1550, 100, 0), (1700, 300, 0)])
        self.assertAlmostEqual(r, 1464.06, delta=0.01)   # (the paper rounds its intermediate steps: 1464.0507 exact)
        self.assertAlmostEqual(rd, 151.52, places=2)
        self.assertAlmostEqual(vol, 0.05999, delta=1e-5)

    def test_no_games_grows_rd(self):
        r, rd, vol = LD.glicko2(1500, 200, 0.06, [])
        self.assertEqual(r, 1500)
        self.assertGreater(rd, 200)

    def test_winner(self):
        self.assertEqual(LD.game_winner((1, 0), (200, 10)), 0)
        self.assertEqual(LD.game_winner((2, 2), (90, 40)), 1)
        self.assertIsNone(LD.game_winner((1, 1), (50, 50)))


class LadderTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.clock = Clock()
        self.ld = LD.Ladder(os.path.join(self.dir.name, "ladder.db"), now=self.clock)
        self.a, self.ka = os.urandom(16), os.urandom(32)
        self.b, self.kb = os.urandom(16), os.urandom(32)
        self.assertEqual(self.ld.identify(self.a, "x", key=self.ka, invite=self.ld.invite("Roberto")), (self.a, "Roberto"))
        self.assertEqual(self.ld.identify(self.b, "y", key=self.kb, invite=self.ld.invite("FreDy")), (self.b, "FreDy"))

    def tearDown(self):
        self.ld.db.close()
        self.dir.cleanup()

    def play(self, seed, winner_slot=0, stocks=None, **kw):
        stocks = stocks or ((2, 0) if winner_slot == 0 else (0, 1))
        self.assertIsNone(self.ld.report(self.a, self.b, report(seed, 0, stocks, **kw)))
        return self.ld.report(self.b, self.a, report(seed, 1, stocks, **kw))

    # identity
    def test_identity(self):
        nonce = os.urandom(8)
        self.assertEqual(self.ld.identify(self.a, "?", nonce, LD.join_proof(self.ka, nonce)), (self.a, "Roberto"))
        self.assertEqual(self.ld.identify(self.a, "?", nonce, LD.join_proof(self.kb, nonce))[1], "wrong key")
        c = os.urandom(16)
        self.assertEqual(self.ld.identify(c, "Mallory", key=os.urandom(32))[1], "not invited")
        self.ld.open_signup = True
        self.assertEqual(self.ld.identify(c, "roberto", key=os.urandom(32)), (c, "roberto 2"))      # (a free variant)
        d = os.urandom(16)
        self.assertEqual(self.ld.identify(d, "Mallory", key=os.urandom(32)), (d, "Mallory"))

    # accounts
    def join(self, pid, key, name):
        nonce = os.urandom(8)
        return self.ld.identify(pid, name, nonce, LD.join_proof(key, nonce))

    def test_rename_follows_the_game_with_open_signup(self):
        self.assertEqual(self.join(self.a, self.ka, "Robert"), (self.a, "Roberto"))      # (invitation only: names are the admin's)
        self.ld.open_signup = True
        self.assertEqual(self.join(self.a, self.ka, "Robert"), (self.a, "Robert"))
        self.assertEqual(self.join(self.a, self.ka, "fredy"), (self.a, "Robert"))        # (another account's name)
        self.assertEqual(self.join(self.a, self.ka, "Player-1c83"), (self.a, "Robert"))  # (the game's placeholder)
        self.assertEqual(self.join(self.a, self.ka, " x"), (self.a, "Robert"))            # (too short)
        self.assertEqual(self.join(self.a, self.ka, "a\x07b"), (self.a, "Robert"))        # (a control character)
        self.assertEqual(self.join(self.a, self.ka, "  Rob   Soto "), (self.a, "Rob Soto"))
        self.assertEqual(self.ld.player(self.a)[0], "Rob Soto")

    def test_signup_names(self):
        self.ld.open_signup = True
        self.assertEqual(self.ld.identify(os.urandom(16), "Player-0a1b", key=os.urandom(32))[1], "Player-0a1b")
        self.assertEqual(self.ld.identify(os.urandom(16), "", key=os.urandom(32))[1], "Player")
        self.assertEqual(self.ld.identify(os.urandom(16), "x" * 40, key=os.urandom(32))[1], "Player 2")
        long_name = "N" * LD.NAME_MAX
        self.assertEqual(self.ld.identify(os.urandom(16), long_name, key=os.urandom(32))[1], long_name)
        self.assertEqual(self.ld.identify(os.urandom(16), long_name, key=os.urandom(32))[1], "N" * (LD.NAME_MAX - 2) + " 2")

    def test_admin_rename_ban_delete(self):
        self.assertIsNone(self.ld.rename("Roberto", "Beto"))
        self.assertIn("another account", self.ld.rename("Beto", "fredy"))
        self.assertIn("no account", self.ld.rename("Nadie", "X1"))
        self.assertIn("not a valid name", self.ld.rename("Beto", "x"))
        self.assertEqual(self.join(self.a, self.ka, "?"), (self.a, "Beto"))
        self.assertIsNone(self.ld.ban("Beto"))
        self.assertEqual(self.join(self.a, self.ka, "?"), (None, "banned"))
        self.assertIsNone(self.ld.ban("Beto", False))
        self.assertEqual(self.join(self.a, self.ka, "?"), (self.a, "Beto"))
        self.assertEqual([r[0] for r in self.ld.accounts()], ["Beto", "FreDy"])
        self.assertIsNone(self.ld.delete("Beto"))
        self.assertIn("no account", self.ld.delete("Beto"))
        self.assertEqual(self.join(self.a, self.ka, "?")[1], "unknown id")               # (the game signs up again)

    def test_invite_is_single_use(self):
        code = self.ld.invite("Third")
        self.assertEqual(self.ld.identify(os.urandom(16), "", key=os.urandom(32), invite=code)[1], "Third")
        self.assertEqual(self.ld.identify(os.urandom(16), "", key=os.urandom(32), invite=code)[1], "invalid invitation")

    # games (2026-12-01): every game is one rating period
    def counted(self, acc, opps, won=True, season=None):
        """counted games of acc against each of opps (rows written directly: placement and variety without the pair cap)"""
        season = season or self.ld.season()
        for o in opps:
            self.ld.db.execute("INSERT INTO games (seed, at, state, season, p1, p2, winner, stocks1, stocks2, dmg1, dmg2, frames, d1, d2)"
                               " VALUES (?, ?, 'ok', ?, ?, ?, ?, 1, 0, 0, 0, 9000, 0, 0)", (int.from_bytes(os.urandom(6), "big"), self.clock.t - 9e5,
                                                                                            season, acc, o, 0 if won else 1))
        self.ld.db.commit()

    def set_rating(self, acc, rating, rank=None):
        self.ld.db.execute("UPDATE players SET rating = ?, rd = 60 WHERE id = ?", (rating, acc))
        if rank is not None:
            self.ld.db.execute("UPDATE players SET rank = ? WHERE id = ?", (rank, acc))
        self.ld.db.commit()

    def test_a_game_changes_ratings(self):
        out = self.play(1, 0)
        self.assertEqual((out[self.a]["state"], out[self.b]["state"]), ("ok", "ok"))
        self.assertGreater(out[self.a]["delta"], 0)
        self.assertLess(out[self.b]["delta"], 0)
        ra, rb = self.ld.player(self.a), self.ld.player(self.b)
        self.assertAlmostEqual(ra[1], 1500 + out[self.a]["delta"])
        self.assertEqual((ra[4], ra[5], rb[4], rb[5]), (1, 0, 0, 1))
        self.assertEqual((out[self.a]["opp"], out[self.a]["why"], out[self.a]["rank"]), ("FreDy", LD.WHY_COUNTED, LD.T_PLACEMENT))
        self.assertEqual(self.ld.last[self.b]["seed"], 1)

    def test_disputed(self):
        self.ld.report(self.a, self.b, report(1, 0, (2, 0)))
        self.assertEqual(self.ld.report(self.b, self.a, report(1, 1, (0, 1)))[self.a]["why"], LD.WHY_DISPUTED)
        self.assertEqual(self.play(2, desyncs=3)[self.a]["state"], "disputed")
        self.assertEqual(self.play(3, flags=LD.F_ABANDON)[self.a]["state"], "disputed")
        self.ld.report(self.a, self.b, report(5, 0))
        self.clock.t += LD.REPORT_WAIT + 1
        (seed, out), = self.ld.sweep()
        self.assertEqual((seed, out[self.b]["state"]), (5, "disputed"))
        self.assertEqual(self.ld.player(self.a)[1], 1500)

    def test_a_game_left_is_lost(self):
        self.ld.report(self.a, self.b, report(1, 0, (1, 2), frames=LD.LEAVE_MIN_FRAMES + 60, flags=LD.F_DISCONNECT))
        self.clock.t += LD.REPORT_WAIT + 1
        (_, out), = self.ld.sweep()
        self.assertEqual((out[self.a]["state"], out[self.a]["why"], out[self.b]["why"]), ("left", LD.WHY_OPP_LEFT, LD.WHY_YOU_LEFT))
        self.assertGreater(self.ld.player(self.a)[1], 1500)
        self.assertLess(self.ld.player(self.b)[1], 1500)
        self.ld.report(self.b, self.a, report(2, 1, (1, 2), frames=600, flags=LD.F_DISCONNECT))   # (left early: nothing)
        self.clock.t += LD.REPORT_WAIT + 1
        self.assertEqual(self.ld.sweep()[0][1][self.a]["state"], "disputed")

    def test_a_finished_game_counts_with_one_report(self):
        # (2026-12-09) the loser closed his game at the end: only the winner's report; it counts, the loser left
        self.ld.report(self.a, self.b, report(1, 0, (1, 0), flags=LD.F_STOCKS_FALLS))
        self.clock.t += LD.REPORT_WAIT + 1
        (_, out), = self.ld.sweep()
        self.assertEqual((out[self.a]["state"], out[self.a]["why"], out[self.b]["why"]), ("left", LD.WHY_OPP_LEFT, LD.WHY_YOU_LEFT))
        self.assertLess(self.ld.player(self.b)[1], 1500)
        # only the loser's report (the winner closed): an ordinary win for the other
        self.ld.report(self.b, self.a, report(2, 1, (1, 0), flags=LD.F_STOCKS_FALLS))
        self.clock.t += LD.REPORT_WAIT + 1
        self.assertEqual(self.ld.sweep()[0][1][self.a]["state"], "ok")
        # not finished, a desync, or no falls flag: still not counted
        for n, kw in ((3, dict(stocks=(1, 1), flags=LD.F_STOCKS_FALLS)), (4, dict(stocks=(1, 0), flags=LD.F_STOCKS_FALLS, desyncs=2)),
                      (5, dict(stocks=(1, 0), flags=LD.F_STOCKS_FALLS | LD.F_ABANDON)), (6, dict(stocks=(1, 0), flags=LD.F_STOCKS_FALLS, frames=600))):
            self.ld.report(self.a, self.b, report(n, 0, **kw))
            self.clock.t += LD.REPORT_WAIT + 1
            self.assertEqual(self.ld.sweep()[0][1][self.a]["state"], "disputed", n)

    def test_left_from_the_pause_on_the_last_stock(self):
        # (2026-12-09) Futabatata 2 stocks, Porky 1: Porky's pause, the match left: Porky loses (both reports)
        kw = dict(flags=LD.F_ABANDON | LD.F_STOCKS_FALLS | LD.F_PAUSED_P2)
        self.ld.report(self.a, self.b, report(1, 0, (2, 1), **kw))
        out = self.ld.report(self.b, self.a, report(1, 1, (2, 1), **kw))
        self.assertEqual((out[self.a]["state"], out[self.a]["why"], out[self.b]["why"]), ("left", LD.WHY_OPP_LEFT, LD.WHY_YOU_LEFT))
        self.assertLess(self.ld.player(self.b)[1], 1500)
        # only one report (the other closed the game): the same
        self.ld.report(self.a, self.b, report(2, 0, (2, 1), **kw))
        self.clock.t += LD.REPORT_WAIT + 1
        self.assertEqual(self.ld.sweep()[0][1][self.b]["why"], LD.WHY_YOU_LEFT)
        # his pause with 2 stocks, or the pause of the one ahead: not counted, as before
        for n, st, fl in ((3, (2, 2), LD.F_PAUSED_P2), (4, (1, 2), LD.F_PAUSED_P2), (5, (2, 1), LD.F_PAUSED_P1), (6, (2, 1), 0)):
            self.assertEqual(self.play(n, stocks=st, flags=LD.F_ABANDON | LD.F_STOCKS_FALLS | fl)[self.a]["state"], "disputed", n)

    def test_the_leaver_loses_40_and_is_warned(self):
        # (2026-12-09, owner) the one who left loses 40 points at least, and his game is told why until it says it showed it
        kw = dict(flags=LD.F_ABANDON | LD.F_STOCKS_FALLS | LD.F_PAUSED_P2)
        self.ld.report(self.a, self.b, report(1, 0, (2, 1), **kw))
        out = self.ld.report(self.b, self.a, report(1, 1, (2, 1), **kw))
        self.assertLessEqual(out[self.b]["delta"], -LD.LEAVE_PENALTY)
        self.assertGreater(out[self.a]["delta"], 0)
        self.assertAlmostEqual(self.ld.player(self.b)[1], 1500 + out[self.b]["delta"])
        self.assertEqual(self.ld.left_notices(self.a), [])
        (n,) = self.ld.left_notices(self.b)
        self.assertEqual((n["kind"], round(n["delta"], 3), n["opp"]), (1, round(out[self.b]["delta"], 3), self.ld.player(self.a)[0]))
        self.assertFalse(self.ld.left_seen(self.a, n["gid"]))      # (not his to see)
        self.assertTrue(self.ld.left_seen(self.b, n["gid"]))
        self.assertEqual(self.ld.left_notices(self.b), [])
        # an ordinary loss: no penalty, no warning
        out = self.play(2, stocks=(1, 0))
        self.assertEqual(out[self.b]["state"], "ok")
        self.assertEqual(self.ld.left_notices(self.b) + self.ld.left_notices(self.a), [])
        # closing after losing (only the winner reported): kind 3; a game taken back by the admin: no warning
        self.ld.report(self.a, self.b, report(3, 0, (1, 0), flags=LD.F_STOCKS_FALLS))
        self.clock.t += LD.REPORT_WAIT + 1
        self.ld.sweep()
        (n,) = self.ld.left_notices(self.b)
        self.assertEqual(n["kind"], 3)
        self.assertIsNone(self.ld.void(n["gid"]))
        self.assertEqual(self.ld.left_notices(self.b), [])

    def test_a_game_that_ended_in_an_error_is_not_a_leaver(self):
        # (2026-12-09) b's game crashed (it said so): no "left", no penalty, no warning
        ab = LD.F_ABANDON | LD.F_STOCKS_FALLS
        self.ld.note_crash(self.b)
        self.ld.report(self.a, self.b, report(1, 0, (1, 1), flags=ab))
        self.clock.t += LD.REPORT_WAIT + 1
        (_, out), = self.ld.sweep()
        self.assertEqual(out[self.a]["state"], "disputed")
        self.ld.report(self.a, self.b, report(2, 0, (2, 1), flags=LD.F_DISCONNECT | LD.F_STOCKS_FALLS))
        self.clock.t += LD.REPORT_WAIT + 1
        self.assertEqual(self.ld.sweep()[0][1][self.a]["state"], "disputed")
        # it crashed on the results screen of a game it lost: an ordinary loss
        self.ld.note_crash(self.b)
        self.ld.report(self.a, self.b, report(3, 0, (1, 0), flags=LD.F_STOCKS_FALLS))
        self.clock.t += LD.REPORT_WAIT + 1
        out = self.ld.sweep()[0][1]
        self.assertEqual((out[self.b]["state"], out[self.b]["why"]), ("ok", LD.WHY_COUNTED))
        self.assertEqual(self.ld.left_notices(self.b), [])
        # an old crash does not cover a later game
        self.clock.t += 3600
        self.ld.report(self.a, self.b, report(4, 0, (1, 1), flags=ab))
        self.clock.t += LD.REPORT_WAIT + 1
        self.assertEqual(self.ld.sweep()[0][1][self.a]["state"], "left")

    def test_dropped_on_the_last_stock(self):
        # (2026-12-09) b's game dropped (no report) while b was on his last stock: a, who stayed, wins
        ab = LD.F_ABANDON | LD.F_STOCKS_FALLS
        self.ld.report(self.a, self.b, report(1, 0, (1, 1), flags=ab))
        self.clock.t += LD.REPORT_WAIT + 1
        (_, out), = self.ld.sweep()
        self.assertEqual((out[self.a]["state"], out[self.a]["why"], out[self.b]["why"]), ("left", LD.WHY_OPP_LEFT, LD.WHY_YOU_LEFT))
        # b had 2 stocks, a short game, someone's pause, or both games reported: not counted
        for n, kw in ((2, dict(stocks=(1, 2), flags=ab)), (3, dict(stocks=(2, 1), flags=ab, frames=600)),
                      (4, dict(stocks=(2, 1), flags=ab | LD.F_PAUSED_P1))):
            self.ld.report(self.a, self.b, report(n, 0, **kw))
            self.clock.t += LD.REPORT_WAIT + 1
            self.assertEqual(self.ld.sweep()[0][1][self.a]["state"], "disputed", n)
        self.assertEqual(self.play(5, stocks=(2, 1), flags=ab)[self.a]["state"], "disputed")

    def test_resent_report_after_settle(self):
        out = self.play(1, 0)
        self.assertIs(self.ld.report(self.a, self.b, report(1, 0)), out)
        self.clock.t += LD.REPORT_WAIT + 1
        self.assertEqual(self.ld.sweep(), [])
        self.assertEqual(self.ld.player(self.a)[4], 1)
        self.assertEqual((self.ld.rank(self.a), self.ld.rank(os.urandom(16))), (1, 0))

    def test_report_from_outsider_ignored(self):
        self.ld.report(self.a, self.b, report(1, 0))
        self.assertIsNone(self.ld.report(os.urandom(16), self.a, report(1, 1)))

    def test_draw_and_stage(self):
        self.assertEqual(self.play(1, stocks=(1, 1), dmg=(50, 50))[self.a]["state"], "draw")
        self.ld.legal_stages = {3}
        self.assertEqual(self.play(2)[self.a]["state"], "disputed")
        self.assertEqual(self.ld.player(self.a)[1], 1500)

    def test_same_network_does_not_count(self):
        self.ld.report(self.a, self.b, report(1, 0), "203.0.113.9")
        out = self.ld.report(self.b, self.a, report(1, 1), "203.0.113.9")
        self.assertEqual((out[self.a]["state"], out[self.a]["why"]), ("unrated", LD.WHY_SAME_NET))
        self.assertEqual(self.ld.player(self.a)[1], 1500)
        self.ld.report(self.a, self.b, report(2, 0), "127.0.0.1")              # (loopback: a test on one PC, counted)
        self.assertEqual(self.ld.report(self.b, self.a, report(2, 1), "127.0.0.1")[self.a]["state"], "ok")

    def test_too_fast_waits_for_review(self):
        fast = dict(stocks=(3, 0), frames=3 * LD.SUSPECT_FRAMES - 60, flags=LD.F_STOCKS_FALLS)
        out = self.play(1, **fast)
        self.assertEqual((out[self.a]["state"], out[self.a]["why"]), ("review", LD.WHY_REVIEW))
        self.assertEqual(self.ld.player(self.a)[1], 1500)
        (g,) = [x for x in self.ld.reviews() if x["state"] == "review"]
        self.assertEqual(g["players"], ["Roberto", "FreDy"])
        self.assertIsNone(self.ld.approve(g["id"]))
        self.assertGreater(self.ld.player(self.a)[1], 1500)
        self.assertIsNotNone(self.ld.approve(g["id"]))                         # (once)
        self.assertIsNone(self.ld.void(g["id"]))
        self.assertAlmostEqual(self.ld.player(self.a)[1], 1500)
        self.assertEqual(self.ld.player(self.a)[4], 0)
        self.assertEqual(self.play(2, stocks=(3, 0), frames=9000, flags=LD.F_STOCKS_FALLS)[self.a]["state"], "ok")   # (slow enough)
        self.assertEqual(self.play(3, stocks=(2, 0), frames=600, flags=LD.F_STOCKS_FALLS)[self.a]["state"], "ok")    # (the winner lost a stock)

    def test_the_net_against_one_opponent_is_capped_when_a_cap_is_set(self):
        LD.PAIR_NET_CAP, LD.PAIR_NET_CAP_PLACEMENT = 60.0, 200.0                 # (off by default since 2026-12-01: 0)
        self.addCleanup(setattr, LD, "PAIR_NET_CAP", 0.0)
        self.addCleanup(setattr, LD, "PAIR_NET_CAP_PLACEMENT", 0.0)
        for acc in (self.a, self.b):                                           # (both placed: the cap of placed players)
            self.counted(acc, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        total, whys = 0.0, set()
        for seed in range(1, 25):
            out = self.play(seed, 0)
            total += out[self.a]["delta"]
            whys.add(out[self.a]["why"])
        self.assertLessEqual(total, 60.0 + 1e-6)
        self.assertIn(LD.WHY_PAIR_CAP, whys)
        self.assertEqual(self.ld.player(self.a)[4], 24)                       # (the wins still count)
        self.clock.t += LD.PAIR_WINDOW + 1                                     # (the next day)
        self.assertGreater(self.play(99, 0)[self.a]["delta"], 0)

    def test_no_daily_limit_by_default(self):
        for acc in (self.a, self.b):
            self.counted(acc, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        outs = [self.play(seed, 0)[self.a] for seed in range(1, 25)]
        self.assertGreater(sum(o["delta"] for o in outs), 100)
        self.assertNotIn(LD.WHY_PAIR_CAP, {o["why"] for o in outs})
        self.assertTrue(all(o["delta"] > 0 for o in outs))

    def test_many_games_against_one_opponent_weigh_less(self):
        for seed in range(1, LD.PAIR_FULL + 1):
            out = self.play(seed, seed % 2)                                    # (wins both ways: the net stays small)
            self.assertEqual(out[self.a]["weight"], 1.0)
        out = self.play(50, 0)
        self.assertAlmostEqual(out[self.a]["weight"], LD.PAIR_FULL / (LD.PAIR_FULL + 1.0))
        self.assertEqual(out[self.a]["why"], LD.WHY_REDUCED)

    def test_half_against_a_player_in_placement_is_not_told_as_many_games(self):
        # (2026-12-01: a placed player who beat a newcomer once was told "many games in a row against this opponent")
        self.counted(self.a, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        out = self.play(1, 0)
        self.assertEqual((out[self.a]["weight"], out[self.a]["why"]), (LD.PLACEMENT_OPP_WEIGHT, LD.WHY_PLACEMENT_OPP))
        self.assertEqual(out[self.b]["why"], LD.WHY_COUNTED)

    def test_rank_lines(self):
        self.assertEqual(LD.rank_name(LD.rank_of_rating(900)), "Hierro III")
        self.assertEqual(LD.rank_name(LD.rank_of_rating(1199)), "Hierro I")
        self.assertEqual(LD.rank_name(LD.rank_of_rating(1200)), "Bronce III")
        self.assertEqual(LD.rank_name(LD.rank_of_rating(1499)), "Plata I")
        self.assertEqual(LD.rank_name(LD.rank_of_rating(1500)), "Oro III")
        self.assertEqual(LD.rank_name(LD.rank_of_rating(1949)), "Diamante I")
        self.assertEqual(LD.rank_name(LD.rank_of_rating(1950)), "Maestro")
        self.assertEqual(LD.rank_name(LD.rank_of_rating(2099)), "Maestro")
        self.assertEqual(LD.rank_name(LD.rank_of_rating(2100)), "Gran Maestro")
        self.assertEqual(LD.rank_name(LD.rank_of_rating(2600)), "Gran Maestro")
        self.assertEqual((LD.rank_floor(LD.T_MAESTRO), LD.rank_floor(LD.T_GRAN_MAESTRO)), (1950, 2100))
        self.assertEqual((LD.rank_name(1), LD.rank_name(21), LD.rank_name(22), LD.rank_name(0)), ("Sin rango", "Gran Maestro", "Leyenda", ""))

    def test_gran_maestro_needs_ten_people_and_keeps_its_margin(self):
        self.counted(self.a, [os.urandom(16) for _ in range(9)])
        self.counted(self.a, [os.urandom(16)], won=False)                       # (placement done: 9 distinct wins)
        self.set_rating(self.a, 2150)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Maestro")
        st = self.ld.standing(self.a)
        self.assertEqual((st["beaten"], st["beaten_need"], LD.rank_name(st["rating_rank"])), (9, 10, "Gran Maestro"))
        self.counted(self.a, [os.urandom(16)])
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Gran Maestro")
        self.set_rating(self.a, 2080)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Gran Maestro")    # (within the margin)
        self.set_rating(self.a, 2070)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Maestro")

    def test_placement_then_a_rank(self):
        others = [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)]
        self.counted(self.a, others[:-1])
        self.set_rating(self.a, 1520)
        self.assertEqual(self.ld.update_rank(self.a), LD.T_PLACEMENT)
        st = self.ld.standing(self.a)
        self.assertEqual((st["placed"], st["rank"]), (LD.PLACEMENT_GAMES - 1, LD.T_PLACEMENT))
        self.counted(self.a, others[-1:])
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Oro III")

    def test_a_division_is_lost_a_little_under_its_line(self):
        self.counted(self.a, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        self.set_rating(self.a, 1510)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Oro III")
        self.set_rating(self.a, 1490)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Oro III")     # (within the margin)
        self.set_rating(self.a, 1470)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Plata I")
        self.set_rating(self.a, 1490)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Plata I")     # (up only over the line)

    def test_above_oro_needs_wins_against_several_people(self):
        one = os.urandom(16)
        self.counted(self.a, [one] * LD.PLACEMENT_GAMES)
        self.set_rating(self.a, 1700)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Oro I")
        st = self.ld.standing(self.a)
        self.assertEqual((st["beaten"], st["beaten_need"], LD.rank_name(st["rating_rank"])), (1, 3, "Platino II"))
        self.counted(self.a, [os.urandom(16), os.urandom(16)])
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Platino II")
        self.assertEqual(self.ld.standing(self.a)["beaten_need"], 0)
        self.counted(self.a, [os.urandom(16)] * 3, won=False)                  # (losses do not count as variety)
        self.set_rating(self.a, 2000)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Platino I")

    def test_platino_decays_after_three_idle_days(self):
        """(2026-12-06, rule 1) Platino or above: 25 points as 3 idle days are complete, then 25 a day, down to Oro I's line"""
        self.counted(self.a, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        self.set_rating(self.a, 1700)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Platino II")
        self.ld.db.execute("UPDATE players SET played = ? WHERE id = ?", (self.clock.t, self.a))
        self.ld.db.commit()
        self.clock.t += 3 * LD.DAY - 60
        self.assertEqual(self.ld.decay(), [])                                   # (not yet 3 days: still the grace)
        self.clock.t += 120
        out = self.ld.decay()
        self.assertEqual([(n, l) for n, l, _, _ in out], [("Roberto", 25.0)])  # (3 days complete: charged at once)
        self.assertEqual(self.ld.decay(), [])                                   # (the same day: once)
        self.clock.t += 2 * LD.DAY
        self.ld.decay()
        self.assertAlmostEqual(self.ld.player(self.a)[1], 1700 - 75)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Oro I")    # (1625: in Oro, the decay stops)
        self.clock.t += 30 * LD.DAY
        self.assertEqual(self.ld.decay(), [])
        self.set_rating(self.a, 1660)
        self.ld.update_rank(self.a)
        self.clock.t += 5 * LD.DAY
        out = self.ld.decay()
        self.assertAlmostEqual(self.ld.player(self.a)[1], LD.DECAY_FLOOR)       # (never under Oro I's line)
        self.assertEqual(LD.rank_name(out[0][3]), "Oro I")
        self.clock.t += 5 * LD.DAY
        self.assertEqual(self.ld.decay(), [])                                   # (Oro: no decay)

    def test_only_games_against_its_level_keep_the_decay_away(self):
        """(2026-12-03, rule 1) games against one 300+ below do not count as activity (nor, since 2026-12-07, one rival alone)"""
        for acc in (self.a, self.b):
            self.counted(acc, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        self.set_rating(self.a, 1750)
        self.set_rating(self.b, 1300)
        self.ld.update_rank(self.a)
        self.ld.db.execute("UPDATE players SET played = ?, active = ? WHERE id = ?", (self.clock.t, self.clock.t, self.a))
        self.ld.db.commit()
        self.clock.t += 3 * LD.DAY + 60
        self.play(90, 0)                                                        # (a game against one far below)
        self.clock.t += LD.DAY
        self.assertEqual([(n, l) for n, l, _, _ in self.ld.decay()], [("Roberto", 50.0)])   # (days 3 and 4)
        self.set_rating(self.b, 1700)                                           # (now FreDy is at its level)
        self.play(91, 1)
        self.assertEqual(self.ld.level_rivals(self.a), 1)
        self.clock.t += LD.DAY
        self.assertEqual([(n, l) for n, l, _, _ in self.ld.decay()], [("Roberto", 25.0)])   # (2026-12-07: one rival is not enough)

    def pvp(self, x, y, seed, winner_slot=0):
        stocks = (2, 0) if winner_slot == 0 else (0, 1)
        self.assertIsNone(self.ld.report(x, y, report(seed, 0, stocks)))
        return self.ld.report(y, x, report(seed, 1, stocks))

    def test_ten_games_three_rivals_keep_the_decay_away(self):
        """(2026-12-07, owner: "unas 10 peleas con gente de su nivel y 3 diferentes rivales como minimo") Platino or above: 10
        games at its level against 3 different people at least, within the 3 days, keep the decay away; many games against 2
        people do not, nor 3 people with few games"""
        rivals = [self.b]
        for name in ("Chino", "Suko", "Jotaro"):
            pid = os.urandom(16)
            self.assertEqual(self.ld.identify(pid, "x", key=os.urandom(32), invite=self.ld.invite(name)), (pid, name))
            rivals.append(pid)
        for acc in [self.a] + rivals:
            self.counted(acc, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
            self.set_rating(acc, 1750)
        self.ld.update_rank(self.a)
        self.ld.db.execute("UPDATE players SET played = ?, active = ? WHERE id = ?", (self.clock.t, self.clock.t, self.a))
        self.ld.db.commit()
        seed = 200
        for _ in range(4):                                                      # (2 people, several games each)
            for o in rivals[:2]:
                seed += 1
                self.pvp(self.a, o, seed, seed % 2)
                self.clock.t += 600
        self.assertEqual(self.ld.level_rivals(self.a), 2)
        self.clock.t += 3 * LD.DAY
        self.assertIn("Roberto", [n for n, _, _, _ in self.ld.decay()])
        for o in rivals[:3]:                                                    # (3 different people, 3 games: not enough)
            seed += 1
            self.pvp(self.a, o, seed, 1)
        self.assertEqual(self.ld.level_activity(self.a), (3, 3))
        self.clock.t += LD.DAY
        self.assertIn("Roberto", [n for n, _, _, _ in self.ld.decay()])
        for i in range(7):                                                      # (now 10 games, 3 people)
            seed += 1
            self.pvp(self.a, rivals[i % 3], seed, seed % 2)
        self.assertEqual(self.ld.level_activity(self.a), (10, 3))
        r = self.ld.player(self.a)[1]
        self.clock.t += 3 * LD.DAY - 60
        self.assertNotIn("Roberto", [n for n, _, _, _ in self.ld.decay()])
        self.assertAlmostEqual(self.ld.player(self.a)[1], r)
        self.clock.t += 120
        self.assertIn("Roberto", [n for n, _, _, _ in self.ld.decay()])     # (3 days later it has to play again)

    def test_rivals_under_oro_do_not_count(self):
        """(2026-12-07, owner: "la gente de su nivel no puede bajar de oro") a Plata less than 300 below a Platino does not
        count for the decay; an Oro does; a new player (placement, 1500) does not"""
        for acc in (self.a, self.b):
            self.counted(acc, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        self.set_rating(self.a, 1700)
        self.set_rating(self.b, 1450)
        for acc in (self.a, self.b):
            self.ld.update_rank(acc)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.b)), "Plata I")
        self.play(300, 0)
        self.assertEqual(self.ld.level_activity(self.a), (0, 0))                # (Plata: 250 below, but under Oro)
        self.set_rating(self.b, 1560)
        self.ld.update_rank(self.b)
        self.play(301, 1)
        self.assertEqual(self.ld.level_activity(self.a), (1, 1))                # (Oro II: counts)
        c = os.urandom(16)
        self.assertEqual(self.ld.identify(c, "x", key=os.urandom(32), invite=self.ld.invite("Nuevo")), (c, "Nuevo"))
        self.assertIsNone(self.ld.report(self.a, c, report(302, 0)))
        self.ld.report(c, self.a, report(302, 1))
        self.assertEqual(self.ld.level_activity(self.a), (1, 1))                # (placement: not Oro yet)
        self.set_rating(self.a, 1830)
        self.set_rating(self.b, 1570)
        self.play(303, 0)
        self.assertEqual(self.ld.level_activity(self.a), (1, 1))                # (Oro but 260 below: over DECAY_GAP 250)
        self.set_rating(self.a, 1810)
        self.set_rating(self.b, 1570)
        self.play(304, 0)
        self.assertEqual(self.ld.level_activity(self.a), (2, 1))                # (240 below: counts)

    def test_oro_does_not_decay(self):
        self.counted(self.a, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        self.set_rating(self.a, 1620)
        self.ld.update_rank(self.a)
        self.ld.db.execute("UPDATE players SET played = ? WHERE id = ?", (self.clock.t, self.a))
        self.ld.db.commit()
        self.clock.t += 20 * LD.DAY
        self.assertEqual(self.ld.decay(), [])
        self.assertAlmostEqual(self.ld.player(self.a)[1], 1620)

    def test_a_win_against_one_far_below_is_capped(self):
        """(2026-12-03, rule 3) a placed player beating one 300+ points below wins 5 at most; a loss to it is not capped"""
        for acc in (self.a, self.b):
            self.counted(acc, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        self.set_rating(self.a, 1750)
        self.set_rating(self.b, 1300)
        out = self.play(77, 1)                                                  # (FreDy, 450 below, wins)
        self.assertLess(out[self.a]["delta"], -12)                             # (Glicko's own loss: no 12-point cap)
        self.assertGreater(out[self.b]["delta"], 15)                           # (the one below: not capped)
        self.set_rating(self.a, 1750)
        self.set_rating(self.b, 1300)
        out = self.play(79, 0)                                                  # (Roberto beats one 450 below)
        self.assertLessEqual(out[self.a]["delta"], LD.UPSET_MAX_GAIN + 1e-9)
        self.assertGreater(out[self.a]["delta"], 0)
        self.set_rating(self.a, 1500)
        self.set_rating(self.b, 1400)
        out = self.play(78, 1)                                                  # (100 below: the normal loss)
        self.assertLess(out[self.a]["delta"], 0)

    def test_leyenda_is_the_top_once_gran_maestro(self):
        """(2026-12-03, owner: every rank first) the #1 is Leyenda only once Gran Maestro; a Diamante #1 shows Diamante"""
        for acc, r in ((self.a, 1900), (self.b, 1600)):
            self.counted(acc, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
            self.set_rating(acc, r)
            self.ld.update_rank(acc)
        self.assertEqual(LD.rank_name(self.ld.standing(self.a)["rank"]), "Diamante I")       # (the top, but not Gran Maestro)
        self.assertNotEqual(self.ld.rank_code(self.a), LD.T_LEYENDA)
        self.assertEqual(self.ld.table()[0]["rank_name"], "Diamante I")
        self.set_rating(self.a, 2150)
        self.assertEqual(LD.rank_name(self.ld.update_rank(self.a)), "Gran Maestro")
        self.ld.db.commit()
        self.assertEqual(self.ld.standing(self.a)["rank"], LD.T_LEYENDA)
        self.assertEqual(self.ld.rank_code(self.a), LD.T_LEYENDA)
        self.assertEqual(self.ld.table()[0]["rank_name"], "Leyenda")
        self.assertEqual(LD.rank_name(self.ld.standing(self.b)["rank"]), "Oro I")

    def test_new_season(self):
        self.counted(self.a, [os.urandom(16) for _ in range(LD.PLACEMENT_GAMES)])
        self.set_rating(self.a, 1700)
        self.ld.update_rank(self.a)
        self.ld.new_season("Temporada 2")
        self.assertEqual(self.ld.season_name(), "Temporada 2")
        self.assertAlmostEqual(self.ld.player(self.a)[1], 1600)
        self.assertEqual(self.ld.standing(self.a)["rank"], LD.T_PLACEMENT)
        self.assertEqual(self.ld.history("Roberto")["seasons"][0]["rank_name"], "Platino II")

    # identity (2026-12-01): the account is the PC
    def test_the_account_is_the_pc(self):
        pc1, pc2 = b"\x01" * 16, b"\x02" * 16
        nonce = os.urandom(8)
        self.assertEqual(self.ld.identify(self.a, "x", nonce, LD.join_proof(self.ka, nonce), machine=pc1), (self.a, "Roberto"))
        c, kc = os.urandom(16), os.urandom(32)                                # the game reinstalled on pc1: a new id
        self.assertEqual(self.ld.identify(c, "Robbie", key=kc, machine=pc1), (self.a, "Roberto"))
        self.assertEqual(self.ld.resolve(c), (self.a, kc))
        self.assertEqual(self.join(c, kc, "x"), (self.a, "Roberto"))         # (afterwards: its own key)
        self.assertEqual(self.ld.identify(self.a, "x", nonce, LD.join_proof(self.ka, nonce), machine=pc2), (None, "identity of another PC"))
        self.assertEqual(self.ld.identify(self.b, "y", nonce, LD.join_proof(self.kb, nonce), machine=pc2), (self.b, "FreDy"))
        self.assertEqual(self.ld.identify(self.a, "x", nonce, LD.join_proof(self.ka, nonce), machine=pc2), (self.b, "FreDy"))   # (pc2's own)
        self.ld.open_signup = True
        self.assertEqual(self.ld.identify(c, "Robbie", nonce, LD.join_proof(kc, nonce), machine=pc1), (self.a, "Robbie"))       # (a new name)
        self.assertIn("Roberto", self.ld.history("Robbie")["former_names"])
        self.ld.ban("Robbie")
        self.assertEqual(self.ld.identify(os.urandom(16), "Fresh", key=os.urandom(32), machine=pc1), (None, "banned"))           # (a ban is the PC's)

    def test_an_older_id_on_a_pc_with_an_account_joins_it(self):
        pc1 = b"\x01" * 16
        nonce = os.urandom(8)
        self.ld.identify(self.b, "y", nonce, LD.join_proof(self.kb, nonce), machine=pc1)
        self.play(1, 0)
        self.play(2, 0)
        keep = self.ld.keeper([self.a, self.b])
        self.assertEqual(self.ld.identify(self.a, "x", nonce, LD.join_proof(self.ka, nonce), machine=pc1)[0], keep)
        self.assertEqual(len(self.ld.accounts()), 1)

    def test_merge_machines(self):
        pc, pc2 = b"\x07" * 16, b"\x08" * 16

        def mk(name, machine, t):
            self.ld.db.execute("INSERT INTO players (id, key, name, rating, rd, vol, created, machine) VALUES (?, ?, ?, 1500, 350, 0.06, ?, ?)",
                               (os.urandom(16), os.urandom(32), name, t, machine))
        for name, machine, t in (("Player-8046", pc, 1), ("Wander", pc, 2), ("Wander 2", pc, 3), ("Wander 3", pc, 4),
                                 ("thelordsoto13", None, 1), ("thelordsoto13 5", pc2, 9), ("Crisbi", pc2, 5)):
            mk(name, machine, t)
        self.ld.db.commit()
        old = self.ld.db.execute("SELECT id, key FROM players WHERE name = 'Wander 3'").fetchone()
        out = dict(self.ld.merge_machines())
        self.assertEqual(sorted(out), ["Crisbi", "Wander"])
        self.assertEqual(out["Wander"], ["Player-8046", "Wander 2", "Wander 3"])
        names = [r[0] for r in self.ld.accounts()]
        self.assertEqual(sorted(names), ["Crisbi", "FreDy", "Roberto", "Wander", "thelordsoto13"])
        acc, key = self.ld.resolve(bytes(old[0]))
        self.assertEqual((self.ld.player(acc)[0], key), ("Wander", bytes(old[1])))
        self.assertEqual(self.ld.merge_machines(), [])

    def test_older_database_gets_the_new_columns(self):
        path = os.path.join(self.dir.name, "old.db")
        db = LD.sqlite3.connect(path)
        db.executescript(LD.SCHEMA.replace(", banned INTEGER NOT NULL DEFAULT 0", ""))
        db.execute("INSERT INTO players (id, key, name, rating, rd, vol, created) VALUES (?, ?, 'Old', 1500, 350, 0.06, 1)", (os.urandom(16), os.urandom(32)))
        db.commit()
        db.close()
        old = LD.Ladder(path, now=self.clock)
        cols = [r[1] for r in old.db.execute("PRAGMA table_info(players)")]
        for c in ("banned", "machine", "rank", "played"):
            self.assertIn(c, cols)
        self.assertEqual(old.db.execute("SELECT rank FROM players").fetchone()[0], LD.T_PLACEMENT)
        old.db.close()

    # web
    def test_web_documents(self):
        self.play(1, 0)
        self.play(2, 0)
        t = self.ld.table()
        self.assertEqual([p["name"] for p in t], ["Roberto", "FreDy"])
        self.assertEqual((t[0]["main"], t[0]["rank_name"], t[0]["placed"]), ("%016x" % 0x11, "Sin rango", 2))
        h = self.ld.history("fredy")
        self.assertEqual(h["games"][0]["opponent"], "Roberto")
        self.assertIs(h["games"][0]["won"], False)
        self.assertLess(h["games"][0]["delta"], 0)
        doc = json.dumps([t, h])
        for secret in (self.a, self.b, self.ka, self.kb):
            self.assertNotIn(secret.hex(), doc)
        self.assertIsNone(self.ld.history("nobody"))


class RankedFake(Fake):
    def __init__(self, lobby, name, invite=None):
        super().__init__(lobby, name, mods=b"\0")
        self.pid, self.key, self.invite = os.urandom(16), os.urandom(32), invite

    def join_ld(self, signup=True, ld=True, machine=None):
        """JOIN with the ladder block (and the PC id); returns WELCOME's 'L''D' tail as (status, rating, rd, wins, losses, place, text)"""
        port = self.s.getsockname()[1]
        block = b""
        if ld:
            block = b"LD\1" + self.pid + hmac.new(self.key, self.nonce, hashlib.sha256).digest()
            if signup:
                inv = (self.invite or "").encode()
                block += b"\1" + self.key + bytes((len(inv),)) + inv
            else:
                block += b"\0"
            if machine is not None:
                block += b"MC" + machine
        self.tx(L.JOIN, self.nonce + self.code.ljust(32, b"\0") + self.name.encode().ljust(32, b"\0") + self.build.ljust(40, b"\0")
                + struct.pack(">IHB", 0x7F000001, port, 1) + b"MS" + self.mods + block)
        b = self.rx(L.WELCOME)
        self.ip, self.cookie = struct.unpack_from(">IQ", b, 8)
        if len(b) == 20:
            return None
        assert b[20:22] == b"LD", b[20:]
        if b[33:65].rstrip(b"\0") == b"signing up":          # (2026-12-05) a new account: after the first PING
            self.tx(L.PING, struct.pack(">QQB", self.cookie, 1234, 0))
            b = self.rx(L.WELCOME)
        return (b[22],) + struct.unpack_from(">HHHHH", b, 23) + (b[33:65].rstrip(b"\0").decode(),)

    def result(self, seed, peer, slot, stocks, dmg=(300, 900), desyncs=0):
        self.tx(L.RESULT, struct.pack(">QQIBBBBI", self.cookie, seed, peer, slot, LD.RULE_STOCK, LD.LADDER_STOCKS, 0, 7)
                + struct.pack(">QQBBHHII", 0x11, 0x22, stocks[0], stocks[1], dmg[0], dmg[1], 9000, desyncs))

    def ack(self, seed, full=False):
        """the next RESULT_ACK for seed: (outcome, rating, rd, wins, losses, place, my set score, the other's); full: and
        the 'R''K' block (rank, rating's rank, placed, placement, beaten, beaten need) and the 'G''M' block (rank before,
        rank after, rating change, weight %, why, opponent) or None"""
        while True:
            b = self.rx(L.RESULT_ACK)
            if struct.unpack_from(">Q", b)[0] == seed:
                head = (b[8],) + struct.unpack_from(">HHHHH", b, 9) + (b[19], b[20])
                if not full:
                    return head
                assert b[21:23] == b"RK", b[21:]
                rk = tuple(b[23:29])
                gm = None
                if b[29:31] == b"GM":
                    gm = struct.unpack_from(">BBhBB", b, 31) + (b[37:69].rstrip(b"\0").decode(),)
                return head, rk, gm


class LobbyLadderTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.db = os.path.join(self.dir.name, "ladder.db")
        lobby = [sys.executable, "-I", os.path.join(HERE, "ssbu_lobby.py"), "--ladder-db", self.db]
        self.inv = [subprocess.check_output(lobby + ["--ladder-invite", n], text=True).strip() for n in ("Roberto", "FreDy")]
        self.port, self.sport = free_port(), free_tcp_port()
        self.proc = subprocess.Popen(lobby + ["--bind", "127.0.0.1", "--port", str(self.port), "--stats", "0", "--status-port", str(self.sport)],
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

    def fake(self, name, invite=None):
        f = RankedFake(self.lob, name, invite)
        self.addCleanup(f.s.close)
        return f

    def get(self, path):
        with urllib.request.urlopen("http://127.0.0.1:%d%s" % (self.sport, path), timeout=3) as r:
            return r.read().decode()

    def test_a_copied_identity_from_another_pc(self):
        pc1, pc2 = b"\x01" * 16, b"\x02" * 16
        a = self.fake("Rob", self.inv[0])
        self.assertEqual(a.join_ld(machine=pc1)[0::6], (L.LD_RANKED, "Roberto"))         # the first PC: the account's own
        a2 = self.fake("Rob")                                                              # the game folder copied to another PC
        a2.pid, a2.key = a.pid, a.key
        self.assertEqual(a2.join_ld(signup=False, machine=pc2)[0], L.LD_COPIED)
        a3 = self.fake("Rob")                                                              # the first PC again, and a game without the PC id
        a3.pid, a3.key = a.pid, a.key
        self.assertEqual(a3.join_ld(signup=False, machine=pc1)[0::6], (L.LD_RANKED, "Roberto"))
        a4 = self.fake("Rob")
        a4.pid, a4.key = a.pid, a.key
        self.assertEqual(a4.join_ld(signup=False)[0::6], (L.LD_RANKED, "Roberto"))
        self.assertTrue(any("another PC" in l for l in self.lines))
        a5 = self.fake("Robbie")                                                           # (2026-12-01) the game reinstalled on the first PC
        self.assertEqual(a5.join_ld(machine=pc1)[0::6], (L.LD_RANKED, "Roberto"))         # (a new id: the PC's account)
        self.assertEqual(a5.join_ld(signup=False, machine=pc1)[0::6], (L.LD_RANKED, "Roberto"))

    def test_accounts_through_the_lobby(self):
        a, b = self.fake("Rob", self.inv[0]), self.fake("Fre", self.inv[1])
        self.assertEqual(a.join_ld()[0::6], (L.LD_RANKED, "Roberto"))
        self.assertEqual(b.join_ld()[0::6], (L.LD_RANKED, "FreDy"))
        a2 = self.fake("Rob")              # the same game again (new nonce): the key proof only
        a2.pid, a2.key = a.pid, a.key
        self.assertEqual(a2.join_ld(signup=False)[0::6], (L.LD_RANKED, "Roberto"))
        a2.key = os.urandom(32)
        a2.nonce = os.urandom(8)
        self.assertEqual(a2.join_ld(signup=False)[0::6], (L.LD_UNRANKED, "wrong key"))
        stranger = self.fake("Who")
        self.assertEqual(stranger.join_ld(signup=False)[0], L.LD_UNKNOWN)
        self.assertIsNone(self.fake("Old").join_ld(ld=False))       # an older game: no ladder, still joined
        # (2026-12-01) every 1-on-1 rollback game between two accounts is rated by itself: the first game told "waiting",
        # then both told the outcome with their rank and the rating change; an unranked game's RESULT is still acknowledged
        for seed, stocks in ((101, (2, 0)), (102, (0, 1)), (103, (1, 0))):
            a.result(seed, b.ip, 0, stocks)
            self.assertEqual(a.ack(seed)[0], L.OUT_WAIT)
            b.result(seed, a.ip, 1, stocks)
            (hb, rkb, gmb), (ha, rka, gma) = b.ack(seed, True), a.ack(seed, True)
            self.assertEqual((ha[0], hb[0]), (L.OUT_OK, L.OUT_OK))
            won_a = stocks[0] > stocks[1]
            self.assertEqual((gma[2] > 0, gmb[2] > 0), (won_a, not won_a))
            self.assertEqual((gma[5], gmb[5], gma[1], rka[0], rka[3]), ("FreDy", "Roberto", 1, 1, 10))
        self.assertEqual(rka[2], 3)
        stranger.result(105, a.ip, 0, (2, 0))
        self.assertEqual(stranger.ack(105)[0], L.OUT_UNRANKED)
        table = json.loads(self.get("/ladder.json"))
        self.assertEqual(sorted((p["name"], p["wins"], p["losses"]) for p in table), [("FreDy", 1, 2), ("Roberto", 2, 1)])
        self.assertEqual(len(json.loads(self.get("/player/FreDy.json"))["games"]), 3)
        self.assertIn("<title>SSBU ranking</title>", self.get("/ladder"))
        self.assertIn("function hmac256", self.get("/ladder"))
        info = json.loads(self.get("/ladder_info.json"))
        self.assertEqual((info["placement"], info["tiers"][0]["name"], info["tiers"][-1]["name"]), (10, "Hierro III", "Leyenda"))
        doc = self.get("/ladder.json") + self.get("/player/Roberto.json")
        for leak in ("127.0.0.1", "10.13.", a.pid.hex(), a.key.hex(), b.pid.hex(), self.inv[0]):
            self.assertNotIn(leak, doc)


if __name__ == "__main__":
    unittest.main()
