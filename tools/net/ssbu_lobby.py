#!/usr/bin/env python3
"""Online lobby for the SSBU native port: the game's own Local Wireless mode carried over the internet.

Every player's game (SSBU_ONLINE=<this host>:<port>, see recomp-study/net_relay.c) joins this lobby at start and gets an
address of a virtual network 10.13.0.0/16. A room a player creates in Local Wireless is listed to every other player
with the same game build and lobby code, who joins it from the game's own Rooms List. The lobby relays each room's
datagrams between that room's players only, and introduces the players of a room to each other so that their games
can send to each other directly (UDP hole punching); the relay is the fallback.

Design adapted from SNO2207/WindowSmash (tools/ssbu_relay.py), used with the author's permission. Our own code and our
own wire protocol ("SU" version 1, described at the top of recomp-study/net_relay.c); not compatible with theirs.

    python ssbu_lobby.py [--bind 127.0.0.1] [--port 39500] [--verbose] [--status-port 8080 [--status-bind 127.0.0.1]]

--status-port starts a small HTTP endpoint, GET /status, that answers with counts only (players, rooms, searching,
version, uptime_s, up) and Access-Control-Allow-Origin: * so a web page (the project site) can show the lobby's state. It never
returns addresses, names or codes. It listens on 127.0.0.1 by default, to sit behind a TLS reverse proxy (Caddy, see
deploy_lobby.sh); --status-bind 0.0.0.0 serves it directly over plain HTTP.

Room browser (O1, lobby 1.2): every room stays listed to every player of the same lobby code whatever its game version
or mod set (ROOMS, and LIST with flag 1); joining stays within one build (the build id carries the game version and a
hash of the mods). An older game keeps its own partition exactly as before.

Matchmaking (O2, lobby 1.3): "Find an opponent" (F1 > Online). A game sends MATCH; the lobby pairs two searching players
of the same build and lobby code (the same partition as the rooms), picks the host (the one that already hosts an open
room, else the one that waited longer) and tells both (MATCH_STATE); the host creates the Local Wireless room, the other
finds it first in its Rooms List. A search ends after --search-secs without an opponent (TIMEOUT); a match ends when
both are in the same room (TOGETHER), when one cancels or leaves (PEER_LEFT), or after --match-secs (EXPIRED). PONG ends
with the number of players searching and the players of every build of this lobby code. An older game never sends
MATCH: it is never matched.

Rollback matchmaking (R3 net3, lobby 1.4): MATCH op 2 is a search for a ROLLBACK match (Smash versus with online
rollback, rb_net.c): such searches are paired only with each other (never with a Local Wireless search, op 1), the one
that waited longer is player 1 (ROLE_HOST); there is no room: both games are held at their match set-up and agree on the
match over RB messages (16) addressed to each other. The lobby counts the pair TOGETHER once it relayed RB both ways
between them. On the public lobby code an RB message to one player is relayed only to the player matched with the
sender (or a player of its Local Wireless room). An older lobby ignores op 2 (the game then says "older lobby").

Ranked ladder (lobby 1.5, --ladder-db, ladder.py): Glicko-2 ratings; since 2026-12-01 over every rated game (see Ranks).
JOIN may end (after the 'M''S' block) with 'L''D' + version u8 (1) + ladder id[16] + HMAC-SHA256(key, JOIN nonce)[32] +
flags u8 (1: key[32] + invitation length u8 + invitation follow: the sign-up, sent until the lobby says "ranked"). WELCOME
then ends with 'L''D' + status u8 (1 ranked, 0 not, 2 unknown id: sign up again) + rating u16 + RD u16 + wins u16 +
losses u16 + place u16 + text[32] (the ladder name, or why not ranked). After each rollback match both games send RESULT
(22) until RESULT_ACK (23); a game counts only when both sent the same result for the same match seed (ladder.py).
    python ssbu_lobby.py --ladder-db ladder.db [--ladder-open]        the lobby with the ladder (web: /ladder on --status-port)
    python ssbu_lobby.py --ladder-db ladder.db --ladder-invite <name>  prints a one-use invitation code and exits
Tournaments (lobby 1.7, tournament.py, with the ladder: players are its accounts): double elimination brackets run by
the lobby. TOURNEY (29) from a game: cookie u64 + seq u16 + op u8 + tournament id u32 + bracket version held u32 + the op's
arguments. Op 0 only looks; any other op is done once per new seq (the game sends it again until TOURNEY_STATE acknowledges
that seq): 1 sign up, 2 withdraw, 3 create (name[32], bo, bo of the top 8, bo of the finals, bans, stocks: u8 each),
4 start, 5 cancel, 6 seeding mode (u8: 0 rating, 1 random, 2 manual), 7 move a seed (from u8, to u8), 8 disqualify
(entrant u8), 9 a set's result (set u16, winner i8: 0 / 1 side, -1 clear), 10 a stage step (set u16, length u8, stage
name), 11 ready at the set-up (fighter u64, confirm u8), 12 not ready, 13 check in, 14 open the check-in (organizer).
Ops 10-12 always act on the player's own set (the tournament id is not read).
(2.7) 20 watch a set (set u16; 0xFFFF stops): any game of the build, no account needed. The watcher's TOURNEY_STATE then has
"wt <tournament> <set> <group key hex> <go 0/1> <game> <on 0/1> <seat> <A> vs <B>" while the set is played; the set's players get
"sp <group key hex> <watchers>": player 1 waits a few seconds for the watchers' HELLO in that RB_GROUP before it proposes.
(2.9, 2026-12-06) op 20 may end with ready u8 (1: the watcher's game is on its main menu, able to go to the fight; an
older game sends nothing: always ready). Both players ready, the game starts only when every seated watcher is ready, or
after rules["watch_wait"] s ("spw <watchers not ready> <s left>" to the players). 21 a cut game's choice (u8: 1 play
again, 2 dispute; "cut ..." line, see t_set_lines). 22 a mod (organizer: on u8 + account name[32]). TOURNEY_STATE (30): acknowledged seq u16 + text
lines (the player's own view: the list, its set, the stage procedure; see t_state). TOURNEY_DOC (31): tournament id u32 +
version u32 + chunk index u8 + chunks u8 + a piece of the bracket's text (t_doc), sent when the game's version is older.
A tournament player who searches a rollback match (MATCH op 2) is paired only with the opponent of its set, once both are
ready (the stage chosen, the fighters in the right order); the two games' RESULTs of that match count the game for the
set when they agree (a draw, a desync, a disconnection or two different results: the game is played again).
Accounts (the ladder ids, ladder.py): with --ladder-open the account's name follows the game's name. The admin's commands
(they print the outcome and exit): --account-list, --account-rename OLD NEW, --account-ban NAME, --account-unban NAME,
--account-delete NAME.

Arena (lobby 1.6, F1 > Arena): the players of one build and lobby code who joined the arena wait in a queue; the first two
take their turn at a 1-on-1 rollback match (Smash versus: their MATCH op 2 searches are paired only with each other, the
one ahead in the queue is player 1) while the others wait. When the match is over (RESULT of either game: the winner by
stocks, then damage) the winner stays and plays the next in the queue, the loser goes to the back; after --arena-streak
wins in a row (default 3, 0 = no limit) the winner goes to the back too. No result (a draw, a disconnection), a turn not
started in ARENA_TURN_FOR s or a match longer than ARENA_PLAY_FOR s: both go to the back.
    24 ARENA        client: cookie u64, op u8 (0 leave, 1 join / stay in, 2 look only)
    25 ARENA_STATE  lobby:  version u32, status u8 (0 out, 1 waiting, 2 your turn, 3 playing), place u8 (waiting: 1 = next),
                            streak u8, streak limit u8, opponent name[32], seconds in this status u16, then the match: count
                            u8 (0 / 1) + (name[32] x 2, streak u8 x 2, state u8: 2 turn, 3 playing), then the queue: count u8
                            + count x (name[32], streak u8)
A game polls (op 1 or 2) every second while it is in the arena or shows it; the lobby also sends ARENA_STATE at each change.
Spectators of a Battle Arena (lobby 1.7, 2026-11-02; the game's own Online menu on our NEX server, net_session.c): the
members of one arena (its gathering id = the key) form a group; a message to the group goes to every other member of it.
    27 RB_GROUP     client: cookie u64, key u64 (0 = leave the group), message      (a non-zero key also joins that group)
                    lobby:  source u32, message
An older lobby drops type 27: nobody hears the spectators and every member's game plays the match with its own netcode.
Score (lobby 1.8, 2026-11-07): the lobby counts the wins and losses of each player (its ladder id, else its name: not the
port, not the seat) in rollback matches, from the first RESULT of each match that has F_STOCKS_FALLS (a newer game) and a
winner (no disconnection, not abandoned). A player's count belongs to the room it plays in (the Battle Arena's key of its
rollback search, 0 outside one): a match in another room starts it again at 0-0, as does SCORE_IDLE s without a match
(a game that loses the lobby for a moment and comes back to the same room keeps it). Both fighters
are told when their match starts and after each counted result; the game shows it over the fight (menu.cpp).
    28 SCORE        lobby:  the other fighter's address u32, wins u16, losses u16 (the one told), wins u16, losses u16 (the other),
                            name[32] (the one told), name[32] (the other): the ladder name, else the lobby name; then
                            (2026-12-01) rank u8 (the one told), rank u8 (the other): ladder.py's rank codes
    43 ROOM_SCORE   lobby:  (2026-11-22) the arena u32, rows u8, then per row name[32], wins u16, losses u16, flags u8
                            (1 = the one told; 2026-12-01: bits 1..5 = the player's rank): the table of a Battle Arena,
                            most wins first, to each of its players every 2 s (room_score_send); the game shows it while
                            no fight is on. An older game drops it.
Ranks (2026-12-01, ladder.py): every 1-on-1 rollback game between two accounts is rated by itself once both games' RESULTs
agree (rate_result); the account is the PC (the 'M''C' block of JOIN). WELCOME's 'L''D' tail and RESULT_ACK end with the
'R''K' block (rank_block), and RESULT_ACK, once the game is settled, with 'G''M' (ladder_ack): what the game shows after
each game. Admin: with --ladder-admin-key (a file with a secret), the web page /ladder has an admin panel (log in with the
key: the browser signs a nonce, the key never travels) to approve or take back games, merge, ban and rename accounts; the
same from the command line: --account-merge, --merge-machines, --season-new, --review-list, --game-approve, --game-void.
    41 HALL         game:   cookie u64, op u8, argument u32, code[5] (ASCII, NUL padded)        (1.9, 2026-11-21)
    42 HALL_STATE   lobby:  see hall_send
       A HALL is a room where several pairs play rollback matches at the same time (Smash versus, as the 1.6 arena; the
       game's Online menu is not needed). It has a code of 5 characters and STATIONS: a station holds two players, who
       play each other, again and again, until one of them stands up. A player sits at a station (and waits there for a
       rival), or challenges a free player: when the other accepts, both sit at a new station. Ops: 0 leave the hall,
       1 still here (every second; with a code: enter that hall), 3 make a hall, 4 challenge the player `argument`
       (its lobby address), 5 accept the challenge of `argument`, 6 decline it, 7 sit at the station `argument` (0: the
       lowest one with a single player, else a new one), 8 stand up, 9 take the challenge back. A player at a full
       station is paired (MATCH op 2) with the other one of its station only, and nobody else is paired with either.
       (2.1, 2026-12-04) op 2 (LOOK) from a player in no hall: the lobby answers HALL_LIST, the halls of its build and
       lobby code (every hall is public: the game's Custom Room page lists them under "Join a room").
       (2.1) op 10 READY / 11 NOT READY: a seated player is ready to start (the game's + in the hall's screen). HALL_STATE
       then ends with "RD" + this player ready u8 + the other player of its station ready u8: when both are, both games
       start the match at once (no game waits alone in the fight's loading). Ready goes back to 0 when the station's
       match is played, and for a player who stands up or sits elsewhere.
       (2.2, 2026-12-04, owner: "a queue, as in Battle Arenas, and the ones in it watch the match") op 12 QUEUE: in line at
       the station `argument` (a full one; at a station with a free seat: sits there). The players in line WATCH its
       matches (spectators fed by the fighters, as in a Battle Arena: the RB_GROUP of key = the station's match id). After a
       match with a winner the winner stays, the loser goes to the back of the line and the first in line sits (as player
       2); a draw changes nothing. A free seat (a player stood up or left) is taken by the first in line. Op 13 UNQUEUE:
       out of the line. State 4 (HP_QUEUED): in a line. HALL_STATE then ends (after "RD") with "SP" + the match id of this
       player's station or line u32 (new for every match) + this player's seat u8 (0 / 1 the station's players, 2 + i
       the i-th in its line, 255 none) + that station u8 + it plays u8 + both its players ready u8 + its line's length u8,
       and "QU" + count u8 + count x (station u8, length u8, length x address u32): every station's line.
       (2.8, 2026-12-05, owner: "I should see which fighters the others use") op 1 STAY's argument: the CRC-32 of this
       player's fighter (the low 32 bits of hash40("ui_chara_<name>"); 0 none). HALL_STATE then ends (after "NM") with
       "CH" + count u8 + count x (station u8, player 1's fighter u32, player 2's fighter u32): every station's fighters.
       (3.0, 2026-12-08, owner: "at most 4 per station, and spectators: not in the line to play, only to watch") a line holds
       at most HALL_LINE_MOST players who wait to play, then at most HALL_WATCH_MOST WATCHERS (op 12 with argument
       station | 0x100): they watch every match (seats after the line's) and never sit. HALL_STATE then ends (after "CH")
       with "WA" + count u8 + count x (station u8, mask u8: bit k = the k-th address of that station's QU list watches).
       (3.1, 2026-12-08, owner: "4 to play, but there can be more spectators", as in tournaments) a game that also sets
       0x200 in op 12's argument may watch past HALL_WATCH_MOST (up to HALL_WATCH_MANY). Only the first HALL_WAIT_SEATS of
       a line are waited for (seats 2 .. 7: player 1's HELLOs, the next match's start); later watchers get seat 8 .. 254
       and are fed, not waited for. QU / ST list the first HALL_WAIT_SEATS of each line, SP's line length counts at most
       those, and "WN" + count u8 + count x (station u8, watchers u8) after "WA" gives every station's whole count.
    47 HALL_CHAT    game:   (3.4, 2026-12-08, owner: "a chat in the Ranked Room") cookie u64 + nonce u32 + length u8 + the
                    message (UTF-8, at most CHAT_MOST characters). Sent 3 times (the nonce: once only). A game that has the
                    chat also ends its HALL with "seen" u32 + epoch u32: the last message it has and the chat's epoch.
    48 HALL_CHAT_LOG lobby: epoch u32 (new when the lobby starts: the game then forgets its lines) + the latest number u32 +
                    count u8 + count x {number u32 (0: to this player only, never kept), kind u8 (0 a player, 1 the room,
                    2 to this player only), name length u8, name, text length u8, text}. Sent to every member at each new
                    message (with the 2 before it), and to a game whose HALL says it misses some (the last CHAT_SEND).
    45 HALL_LIST    lobby:  n u8 + n x {code[5], members u8, stations playing u8, name length u8, the maker's name
                    (UTF-8, at most 32 bytes)}: the fullest first, at most HALL_LIST_MOST; full halls are left out.
    40 ROOM_LEFT    nex_server.py on this host (from 127.0.0.1 only): arena gid u32, the player's public address u32: the
                    players at that address whose count is of that arena start again at 0-0 (they left the room: by its
                    menu, a dropped connection, or the arena closed)
    44 ARENA_INFO   nex_server.py on this host (from 127.0.0.1 only; 2.0, 2026-12-01): a Battle Arena of no sala, gid u32,
                    open u8 (0: closed), members u8, most u8, code[5], the host's public address u32, seconds since it was
                    made u16 (again every 20 s while it is open). The lobby keeps the open arenas (an arena not heard of
                    for OPEN_ARENA_FOR s is dropped) and tells them to the games at the end of PONG ("OA" block, below),
                    to the launcher and the web page (/online.json): finding a rival without a group chat.
    PONG may end with (2.0) "OA" + flags u8 (1: this player is in a Battle Arena now) + arenas where a host waits alone u8
                    + arenas being played (2 or more members) u8 + n u8 + n x {gid u32, code[5], the host's rank u8
                    (ladder.py codes), seconds waited u16, name length u8, name (UTF-8)}: the waiting ones, the longest
                    waiting first, at most 4, never the player's own

Python 3.8+, standard library only. No encryption: run it for people you know."""
import argparse
import json
import os
import secrets
import queue
import re
import unicodedata
import collections
import hashlib
import hmac
import select
import socket
import sqlite3
import struct
import zlib
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ratelimit import Bucket, no_control      # noqa: E402  (2026-12-05, security: next to this file)

try:                         # ladder.py from this file's own directory (python -I leaves that directory out of sys.path)
    import importlib.util
    _spec = importlib.util.spec_from_file_location("ladder", os.path.join(os.path.dirname(os.path.abspath(__file__)), "ladder.py"))
    ladder_mod = importlib.util.module_from_spec(_spec)
    _spec.loader.exec_module(ladder_mod)
except (ImportError, OSError):   # (ladder.py not installed next to it: no ladder)
    ladder_mod = None
try:                         # tournament.py, the same way (1.7)
    _spec = importlib.util.spec_from_file_location("tournament", os.path.join(os.path.dirname(os.path.abspath(__file__)), "tournament.py"))
    tournament_mod = importlib.util.module_from_spec(_spec)
    _spec.loader.exec_module(tournament_mod)
except (ImportError, OSError):
    tournament_mod = None
try:                         # (2026-12-04) live.py, the same way: the players' streams on /live
    _spec = importlib.util.spec_from_file_location("live", os.path.join(os.path.dirname(os.path.abspath(__file__)), "live.py"))
    live_mod = importlib.util.module_from_spec(_spec)
    _spec.loader.exec_module(live_mod)
except (ImportError, OSError):
    live_mod = None
try:                         # (2026-12-05) replays.py, the same way: every online fight's replay (plan/replays.md)
    _spec = importlib.util.spec_from_file_location("replays", os.path.join(os.path.dirname(os.path.abspath(__file__)), "replays.py"))
    replays_mod = importlib.util.module_from_spec(_spec)
    _spec.loader.exec_module(replays_mod)
except (ImportError, OSError):
    replays_mod = None

PROTO = 1
LOBBY_VERSION = "3.4"
(JOIN, WELCOME, REJECT, PING, PONG, DATA, LEAVE, LIST, LISTING, LIST_END,
 PEERS, PUNCH, DIRECT, BCAST) = range(1, 15)
RB = 16          # online rollback messages between two games (recomp-study/net_relay.c T_RB, rb_net.c)
ROOMS, ROOM_INFO, ROOMS_END = 17, 18, 19     # O1 room browser (net_relay.c): every room of this lobby code, any build
MATCH, MATCH_STATE = 20, 21                  # O2 matchmaking (net_relay.c): find an opponent of the same build and code
RESULT, RESULT_ACK = 22, 23                  # 1.5 ladder: a rollback match's result (net_relay.c, ladder_report.c)
ARENA, ARENA_STATE = 24, 25                  # 1.6 arena: a queue of players taking turns at 1-on-1 rollback matches
RB_GROUP = 27                                # 1.7 (2026-11-02): a Battle Arena's group (fighters + spectators, key = the arena)
RELAY_HB = 32                                # (2026-11-05) a relay near the players says it is up (ssbu_relay.py; 33 is its RELAY)
RELAY_FOR = 30.0                             # s: a relay whose last RELAY_HB is older is not offered
ARENA_INFO = 44                              # 2.0 (2026-12-01): from nex_server.py on this host (127.0.0.1 only): an open Battle Arena
OPEN_ARENA_FOR = 60.0                        # s: an open arena not heard of (nex_server.py repeats them every 20 s) is dropped
OPEN_ARENAS_SENT = 4                         # waiting arenas at the end of a PONG
ROOM_LEFT = 40                               # 1.8 (29..33: the tournaments and the relay): from nex_server.py on this host (127.0.0.1 only): a player left a Battle Arena
SCORE = 28                                   # 1.8 (2026-11-07): the session's wins / losses of the two fighters of a rollback match
SCORE_IDLE = 3600.0                          # a player's score starts again at 0-0 after an hour without a match
# (2026-12-09) the leaver's warning (ladder.py LEAVE_PENALTY): LEFT_NOTICE lobby -> game: game id u32, kind u8 (ladder.py
# LEFT_KINDS), rating change i16, when u32 (unix s), rating now u16, the opponent's name[32]; sent every LEFT_NOTICE_EVERY s
# while not shown. LEFT_SEEN game -> lobby: cookie u64, game id u32 (shown: not sent again). An older game ignores it.
LEFT_NOTICE, LEFT_SEEN, LEFT_NOTICE_EVERY = 49, 50, 5.0
# (2026-12-09) CRASHED game -> lobby: cookie u64, kind u8 (1 a crash, 2 a fight left for a game error): the game it does not
# report is not "left" (ladder.py note_crash): our errors never cost a player the leaver's points
CRASHED = 51
ROOM_SCORE = 43                              # (2026-11-22) a Battle Arena's table: every player of the room with its wins / losses there
ROOM_SCORE_FOR = 1200.0                      # s: a player is of a room this long after its last search or group message there
F_STOCKS_FALLS = 4                           # RESULT flag: stocks left = the rule's stocks less the falls (a newer game: its winner is right)
AR_OUT, AR_WAITING, AR_TURN, AR_PLAYING = range(4)
HALL, HALL_STATE = 41, 42                    # 1.9 (2026-11-21): a hall, several pairs playing at the same time
HALL_LIST, HALL_LIST_MOST = 45, 20
HALL_CHAT, HALL_CHAT_LOG = 47, 48            # 3.4 (2026-12-08, owner: "a chat in the Ranked Room"): see the top of this file
CHAT_KEEP, CHAT_SEND, CHAT_MOST = 40, 20, 100   # 3.4: lines a hall keeps, lines sent to a game that missed some, characters a message
CHAT_EVERY = 2.0                             # 3.4: s between two messages of one player (owner: "a speed limit")
HALL_ROSTER, HALL_ROSTER_PAGE = 46, 30      # 2.5 (2026-12-05, owner: "every connected player, with their medal and rating, with a scrollbar")           # 2.1 (2026-12-04): the open halls, for the Custom Room page's "Join a room"
HALL_LINE_MOST = 2                           # 2.2: players in one station's line (seats 2 .. 7 of its matches); (2026-12-08, owner: at most 4 per station) was 6
HALL_WATCH_MOST = 4                          # 3.0 (2026-12-08, owner: "spectators: not in the line to play, only to watch"): watchers of one
                                             # station; they are at the end of its line (seats 2 + line .. 7), never sit (H_QUEUE | H_AS_WATCHER)
RBS_MATCH_TYPE = 0x51                        # 3.2: net_session.c RBS_MATCH: the first byte of a fighter's MATCH in an RB_GROUP message
H_AS_WATCHER = 0x100                         # 3.0: H_QUEUE's argument: station | this bit = only watch
H_MANY_WATCHERS = 0x200                      # 3.1 (2026-12-08, owner: "4 to play, but more spectators", as in tournaments): a game that
HALL_WATCH_MANY = 100                        # also sends this bit takes watchers past HALL_WATCH_MOST (up to HALL_WATCH_MANY, the whole room)
HALL_WAIT_SEATS = 6                          # 3.1: the first ones of a line (seats 2 .. 7) are waited for; later ones are fed, not waited for
HALL_READY_FOR = int(os.environ.get("SSBU_LOBBY_HALL_READY_FOR", "60"))                           # 2.3 (2026-12-04, owner): s a seated player has to press + once everyone is back; then, with a line, to the back of it
HALL_BACK_FOR = 180                           # 2.3: s after its match started that a game not back yet is taken as back (an older build never says it)
(H_LEAVE, H_STAY, H_LOOK, H_MAKE, H_CHALLENGE, H_ACCEPT, H_DECLINE, H_SIT, H_STAND, H_CANCEL, H_READY, H_NOT_READY,
 H_QUEUE, H_UNQUEUE, H_BACK) = range(15)
HS_OUT, HS_IN, HS_NONE, HS_FULL = range(4)   # HALL_STATE status: not in a hall, in one, no hall with that code, no room (hall / halls full)
HP_FREE, HP_SEATED, HP_MATCHED, HP_PLAYING, HP_QUEUED = range(5)   # a player in a hall: free, alone at a station, its station is full (go and fight), playing
HALL_CODE = "ABCDEFGHJKLMNPQRSTUVWXY0123456789"
HALL_MEMBERS, HALL_STATIONS, HALLS_MOST = 100, 30, 64   # (2.4, owner: 30 stations; the game keeps 30, older ones see 16)
# 2.4 (2026-12-05, owner: "one Custom Room for everyone, always open, joined at once, up to 100 people"): every hall request
# (make one, or enter any code) puts the player in THE hall of its build and lobby code, of this code; it is never closed.
# Empty = the old way (halls made by players, each its own code). HALL_STATE then carries at most HALL_STATE_BYTES (one
# packet: no IP fragments): the members that matter to this player first, the rest as far as they fit, and "NM" + the
# whole count u8 at its end.
HALL_ONE = os.environ.get("SSBU_LOBBY_HALL_ONE", "SMASH").strip().upper()[:5]
HALL_STATE_BYTES = 1400
# 2.5 (2026-12-05, owner: "the next match started by itself: it must wait until both press start, and at least 3 s on the
# Custom Room screen, so one can still leave"): the match of a station starts HALL_GO_AFTER s after both its players pressed
# + (everyone back); a + from before (sent while the last match was on) does not count: ready is cleared at each result.
HALL_GO_AFTER = float(os.environ.get("SSBU_LOBBY_HALL_GO_AFTER", "3"))
HALL_CHALLENGE_FOR, HALL_IDLE_FOR, HALL_PLAY_FOR, HALL_EMPTY_FOR = 30.0, 300.0, 900.0, 600.0
ARENA_TURN_FOR, ARENA_PLAY_FOR, ARENA_WATCH_FOR, ARENA_LIST = 120.0, 900.0, 3.0, 16
TOURNEY, TOURNEY_STATE, TOURNEY_DOC = 29, 30, 31   # 1.7 tournaments (tournament.py; 26 is the games' own RB_DIRECT, net_relay.c)
(T_LOOK, T_SIGNUP, T_WITHDRAW, T_CREATE, T_START, T_CANCEL, T_SEEDMODE, T_MOVE, T_DQ, T_RESULT, T_STAGE, T_READY,
 T_UNREADY, T_CHECKIN, T_OPEN_CHECKIN, T_LADDER_JOIN, T_LADDER_LEAVE,
 T_DECIDE, T_PROBLEM, T_HOLD, T_WATCH, T_CUT, T_MOD) = range(23)       # 2.6 (2026-12-05): the organizer decides a game (sid u16, side i8: -1 again) / holds a set (sid u16); a player reports a problem (reason u8)
# 2.7 (2026-12-05, owner: "pick a set in the bracket and watch it, as in the Ranked rooms"): T_WATCH (set u16; 0xFFFF stops)
# any player of the tournament's build watches that set from its next game on (see t_watch_set)
T_PLAY_FOR = 9 * 60.0            # 2.6: s a game is "playing" with no result from either game (7:00 + 2 min): it is played again
# (2026-11-03) the ladder queue: a player waits for an opponent; two waiting players of the same build are paired (the
# closest ratings first) into a ladder match, a one-set tournament (tournament.py kind "ladder") played exactly as a
# tournament set (stage strikes, fighters, the match starting by itself); when the set is over both ratings change.
LADDER_RULES = {"kind": "ladder", "bo": 3, "bo_top8": 3, "bo_finals": 3, "bans": 3, "stocks": 3, "checkin": False,
                "noshow": 300, "turn_for": 60, "organizer_name": "Ladder"}
LADDER_RESULT_FOR = 180.0     # s: the game shows the last ladder set's result (rating before / after) this long
LADDER_DC_FRAMES = 2 * 60 * 60  # (2026-11-03) a ladder game cut by a disconnection after 2 min of fight (frames):
LADDER_DC_SILENT = 5.0          #   the player whose game lost the lobby too (gone, or silent this many s) loses the set
LADDER_GONE_FOR = float(os.environ.get("SSBU_LADDER_GONE_FOR", "180"))   # s: a ladder player's game gone this long: the other wins the set (both gone: no set, no rating)
T_PLAYER_OPS = (T_STAGE, T_READY, T_UNREADY, T_PROBLEM, T_CUT)
# (2.9, 2026-12-06) the RESULT flags a cut game's culprit is read from (runtime net_stats.h NET_LADDER_F_*)
F_PEER_GONE, F_PAD_LOST, F_PEER_STALLED = 2, 8, 16        # (they act on the player's own set, whatever tournament it looks at)
T_CHUNK, T_LIST, T_REPORT_WAIT, T_ERR_FOR = 1000, 8, 60.0, 8.0
T_WATCH_SEATS = 6                 # 2.7: watchers of a set player 1 waits for (seats 2..7 of the fight's group); more are fed, not waited for
LD_UNRANKED, LD_RANKED, LD_UNKNOWN = 0, 1, 2
LD_COPIED = 3       # (2026-11-09) the identity belongs to another PC (a copied game folder): the game makes a new one and joins again
OUT_WAIT, OUT_OK, OUT_DRAW, OUT_DISPUTED, OUT_UNRANKED = range(5)
RESULT_LEN = 4 + 8 + 8 + 4 + 4 + 4 + 16 + 2 + 4 + 4 + 4
(MS_IDLE, MS_SEARCHING, MS_MATCHED, MS_TIMEOUT, MS_PEER_LEFT, MS_TOGETHER, MS_EXPIRED) = range(7)
ROLE_HOST, ROLE_JOIN = 1, 2
KIND_ROOM, KIND_ROLLBACK = 1, 2              # MATCH op 1 / op 2: a Local Wireless search, a rollback-match search (1.4)
SEARCH_FOR, MATCH_FOR = 120.0, 180.0         # seconds (--search-secs, --match-secs)
MODS_MAX, MOD_NAME, ROOMS_MAX = 32, 31, 32
NAME_LEN, BUILD_LEN = 32, 40
JOIN_LEN = 4 + 8 + 2 * NAME_LEN + BUILD_LEN + 4 + 2 + 1
SUBNET, BROADCASTS = 0x0A0D0000, (0x0A0DFFFF, 0xFFFFFFFF)
LDN_PORT = 65511
M_ADVERTISE, M_JOIN, M_ACCEPT, M_REJECT, M_KEEP, M_LEAVE, M_GONE, M_KICK = range(1, 9)
NI_SIZE, NI_SESSION, NI_POLICY, NI_NODE_MAX, NI_NODE_COUNT, NI_NODES, NODE_LEN = 0x480, 0x10, 0x62, 0x66, 0x67, 0x68, 0x40
LIST_MAX = 24
CLIENT_TIMEOUT, ROOM_TIMEOUT, LISTED_FOR = 10.0, 10.0, 4.0
MAX_DATA = 1500


def hdr(kind):
    return b"SU" + bytes((PROTO, kind))


def text(raw):
    """a NUL-ended string from a packet, without control characters (2026-12-05: a name with a newline forged log lines,
    and the WhatsApp bot reads the log)"""
    return no_control(raw.split(b"\0", 1)[0].decode("utf-8", "replace"))


def vip_text(ip):
    return "10.13.%d.%d" % (ip >> 8 & 255, ip & 255)


def node_name(info, i):
    o = NI_NODES + NODE_LEN * i + 0xC
    return text(info[o:o + NAME_LEN])


def mods_block(raw):
    """A game's mod-set block (count u8, count x (hash u32, length u8, name)) checked and cut to its own length, or None."""
    if not raw or raw[0] > MODS_MAX:
        return None
    o = 1
    for _ in range(raw[0]):
        if o + 5 > len(raw) or raw[o + 4] > MOD_NAME or o + 5 + raw[o + 4] > len(raw):
            return None
        o += 5 + raw[o + 4]
    return bytes(raw[:o])


def room_nodes(info, owner):
    """The station addresses of a NetworkInfo whose node 0 is owner, or None if it is not one a game makes."""
    count, most = info[NI_NODE_COUNT], info[NI_NODE_MAX]
    if not 1 <= count <= most <= 8:
        return None
    ips = []
    for i in range(8):
        o = NI_NODES + NODE_LEN * i
        if not info[o + 0xB]:
            if i == 0:
                return None
            continue
        ip = struct.unpack_from("<I", info, o)[0]
        if ip & 0xFFFF0000 != SUBNET or (i == 0 and ip != owner) or ip in ips:
            return None
        ips.append(ip)
    return frozenset(ips[1:])


class Client:
    def __init__(self, at, nonce, ip, name, part, lan, direct, now):
        self.at, self.nonce, self.ip, self.name, self.part = at, nonce, ip, name, part
        self.lan, self.direct = lan, direct
        self.cookie = secrets.randbits(64)
        self.seen = now
        self.room = None          # the Room this player hosts
        self.claim = None         # the session id of the room it asked to join
        self.peers_version = 0
        self.peers_sent = None
        self.mods = None          # its mod-set block (None: an older game that does not send it)
        self.search_id = None     # O2: the id of its current search (MATCH), None = never searched
        self.search_since = None  # searching since (None: not searching)
        self.match = None         # the Match it is in
        self.final = None         # (search id, state, role, peer ip, peer name): how its last search ended (sent again if asked)
        self.kind = KIND_ROOM     # 1.4: what it searches (KIND_ROOM / KIND_ROLLBACK)
        self.rb_peer = 0          # 1.4: the player of its last rollback match (RB to it is relayed on the public code)
        self.ladder_id = None     # 1.5: its ladder id when it is ranked
        self.ladder_why = ""      # (its ladder name, or why it is not ranked)
        self.arena_streak = 0     # 1.6: wins in a row in the arena
        self.arena_seen = None    # 1.6: when it last asked for the arena's state (it is shown the changes for ARENA_WATCH_FOR s)
        self.rb_group = None      # 1.7: the Battle Arena group it is in (RB_GROUP key), None = none
        self.room_gid = 0         # (2026-11-22) the Battle Arena it was last seen in (a search with its key, its group), 0 = none
        self.room_seen = 0.0      # (when)
        self.room_tx = 0.0        # (when it was last sent the room's table)
        self.rb_at = 0.0          # (2026-12-01) when it last sent a rollback message to one player, and to whom (its ip):
        self.rb_to = 0            # it is fighting while these keep coming (/online.json)
        self.hall = None          # 1.9: the Hall it is in
        self.hall_to = None       # (the Client it challenged, and when)
        self.hall_ready = False   # 2.1: ready to start its station's match (HALL op 10)
        self.chat_ok = False      # 3.4: its game has the chat (its HALL ends with seen + epoch)
        self.chat_at = 0.0        # 3.4: when it last said something
        self.chat_sync_at = 0.0   # 3.4: when it was last sent the lines it missed
        self.chat_nonces = collections.deque(maxlen=8)
        self.hall_chara = 0       # 2.8: its fighter in the hall (CRC-32 of "ui_chara_<name>", HALL op 1's argument; 0 none)
        self.hall_back = True     # 2.3: its game is back in the hall after its last match (HALL op 14); the station's next match waits for it
        self.hall_back_at = 0.0
        self.hall_to_at = 0.0
        self.t_seq = None         # 1.7: the last TOURNEY op done (its seq), its outcome, the tournament it looks at
        self.t_err = ""
        self.t_err_at = 0.0
        self.t_focus = 0
        self.t_have = 0
        self.t_watch = None       # 2.7: (tournament id, set id) this game watches (T_WATCH), since when
        self.t_watch_at = 0.0
        self.t_watch_ready = 1    # 2.9: its game is on the main menu, able to go to the watched fight (an older game: always)


class Station:
    """1.9: a station of a hall: one or two players; two play each other until one stands up."""
    def __init__(self, n, now):
        self.n = n
        self.players = []         # Clients, the first one is player 1
        self.playing = False      # their games exchange rollback messages
        self.at = now             # since when it is in its state
        self.last_seed = None
        self.wins = {}            # Client -> matches won at this station against the other one
        self.queue = []           # 2.2: Clients in line (they watch the matches), the next first
        self.watchers = set()     # 3.0: the ones of the queue who only watch (always at its end; never sit)
        self.gid = secrets.randbits(31) | 1     # 2.2: this match's id (the spectators' group key): new after every match
        self.ready_since = None   # 2.3: since when its next match waits only for the players' + (everyone back), its line not empty
        self.both_at = None       # 2.5: since when both players pressed + (and everyone is back): the match starts HALL_GO_AFTER s later
        self.go_told = False      # 2.5: the games were told "both ready" (sp_both) for this wait

    def new_match(self):
        self.gid = secrets.randbits(31) | 1

    def full(self):
        return len(self.players) == 2

    def line(self):
        """3.0: the queue's players who wait to play (the watchers left out)"""
        return [x for x in self.queue if x not in self.watchers]

    def to_line(self, c):
        """3.0: c to the back of the line to play (before the watchers)"""
        self.watchers.discard(c)
        if c in self.queue:
            self.queue.remove(c)
        self.queue.insert(len(self.line()), c)


class Hall:
    """1.9: a hall of one build and lobby code: its members and its stations."""
    def __init__(self, code, part, now):
        self.code, self.part = code, part
        self.members = []         # Clients, in the order they came
        self.stations = {}        # number -> Station
        self.version = 0
        self.empty_since = None
        self.made = now
        self.owner = ""           # 2.1: the name of the player who made it (HALL_LIST)
        self.roster_dirty = True  # 2.5: HALL_ROSTER to send (at most once a second, hall_sweep)
        self.chat = []            # 3.4: (number, kind, name, text), the last CHAT_KEEP
        self.chat_seq = 0
        self.chat_epoch = secrets.randbits(32) | 1
        self.roster_at = 0.0

    def station_of(self, c):
        for st in self.stations.values():
            if c in st.players:
                return st
        return None

    def line_of(self, c):
        """2.2: the station in whose line c waits, or None"""
        for st in self.stations.values():
            if c in st.queue:
                return st
        return None

    def state_of(self, c):
        st = self.station_of(c)
        if st is None:
            return HP_QUEUED if self.line_of(c) is not None else HP_FREE
        if not st.full():
            return HP_SEATED
        return HP_PLAYING if st.playing else HP_MATCHED


class Arena:
    """1.6: the arena of one build and lobby code: the queue and the match being played (or about to be)."""
    def __init__(self):
        self.queue = []           # Clients waiting, the next first
        self.pair = None          # [player 1, player 2] taking their turn, or None
        self.playing = False      # the pair's games exchange rollback messages
        self.at = 0.0             # since when the pair is in its state
        self.version = 0
        self.last_seed = None     # the last match whose result was taken (both games send it)

    def members(self):
        return list(self.queue) + (list(self.pair) if self.pair else [])


def relay_tag(secret, match_id):
    """(2026-11-05) the tag a relay near the players checks before carrying a match's messages (ssbu_relay.py)"""
    return hmac.new(secret, b"m" + struct.pack(">Q", match_id), hashlib.sha256).digest()[:8]


class Match:
    def __init__(self, host, guest, now):
        self.host, self.guest, self.at = host, guest, now
        self.room_said = False    # the guest was told the host's room is open
        self.rb_seen = set()      # (rollback matches) the players whose RB to the other one the lobby relayed
        self.relay_id = secrets.randbits(64)      # (2026-11-05) this match on the relay near the players

    def other(self, c):
        return self.guest if c is self.host else self.host


class Room:
    def __init__(self, owner, session, now):
        self.owner, self.session, self.created = owner, session, now
        self.info, self.nodes, self.updated = b"", frozenset(), now
        self.secrets = {}         # frozenset({a, b}) -> pair secret

    def is_open(self):
        return self.info[NI_POLICY] != 1 and self.info[NI_NODE_COUNT] < self.info[NI_NODE_MAX]


# ---- 1.7 tournaments
ACC_B32 = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"


def account_code_bytes(code):
    """the 50 bytes (id[16] + key[32] + check[2]) of an account code ("SSBU-XXXXXXXX-..." , net_relay.c net_account_code),
    or None when it is not one"""
    t = str(code or "").strip().upper()
    if t.startswith("SSBU"):
        t = t[4:]
    acc = bits = 0
    out = bytearray()
    for ch in t:
        if ch in "- \t\r\n":
            continue
        ch = "0" if ch == "O" else "1" if ch in "IL" else ch
        v = ACC_B32.find(ch)
        if v < 0:
            return None
        acc, bits = (acc << 5) | v, bits + 5
        if bits >= 8:
            out.append((acc >> (bits - 8)) & 0xff)
            bits -= 8
            acc &= (1 << bits) - 1
    if len(out) != 50 or bits:
        return None
    if hashlib.sha256(bytes(out[:48])).digest()[:2] != bytes(out[48:]):
        return None
    return bytes(out)


def t_bytes(x):
    return x.encode("utf-8", "replace")


def t_text(raw):
    return " ".join(raw.split(b"\0", 1)[0].decode("utf-8", "replace").split())


class TourneyMixin:
    """Lobby's tournament part (1.7): ops, the players' views, pairing and results (tournament.py does the bracket)."""

    def t_pid(self, c):
        return c.ladder_id.hex() if c.ladder_id is not None else None

    # ---- (2026-11-03) the ladder queue
    def lq_ladder_match(self, c):
        """c's ladder match being played (running), or None"""
        pid = self.t_pid(c)
        if pid is None:
            return None
        return next((t for t in self.t_list(c.part) if t.is_ladder() and t.state == "running" and t.find(pid) >= 0), None)

    def lq_in_tournament(self, c):
        """c is still in a tournament (signed up, or running and not knocked out): no ladder for it meanwhile"""
        pid = self.t_pid(c)
        for t in self.t_list(c.part):
            e = t.find(pid) if pid else -1
            if t.is_ladder() or e < 0 or t.state in ("done", "cancelled"):
                continue
            if t.state in ("signup", "checkin"):
                return t
            if not t.entrants[e]["dq"] and all(x != e for _, x in t.standings()):
                return t
        return None

    def lq_join(self, c, now):
        if self.ladder is None or self.tourneys is None:
            return "this server has no ladder"
        if self.lq_ladder_match(c) is not None:
            return "you are playing a ladder set now"
        t = self.lq_in_tournament(c)
        if t is not None:
            return "you are in the tournament %s: the ladder opens again when you are out of it" % t.name
        if c not in self.lq:
            self.lq[c] = now
            self.say("ladder: %s waits for an opponent (%d in the queue)" % (c.ladder_why, sum(1 for x in self.lq if x.part == c.part)))
        return None

    def lq_leave(self, c, why):
        if self.lq.pop(c, None) is not None:
            self.say("ladder: %s left the queue (%s)" % (c.ladder_why, why))

    def lq_dc_loser(self, t, sid, by, why, now):
        """(2026-11-03, against quitting a losing set) a ladder game cut by a disconnection (or by one player leaving the
        match, or with one game's result missing) after LADDER_DC_FRAMES of fight: the player whose game also lost the
        lobby (gone, or silent LADDER_DC_SILENT s) loses the whole set, and its rating. Both still on the lobby (only the
        link between the two broke) or both gone: nobody is blamed (the game is played again). Returns 1 when it decided."""
        if not any(k in why for k in ("disconnection", "left the match", "only one")):
            return 0
        frames = max((r.get("frames") or 0 for r in by), default=0)
        if frames < LADDER_DC_FRAMES:
            return 0
        v = t.view[sid]
        gone = []
        for e in v["p"]:
            x = self.t_client(t, e)
            if x is None or now - x.seen > LADDER_DC_SILENT:
                gone.append(e)
        if len(gone) != 1:
            return 0
        loser = gone[0]
        winner_side = 1 - v["p"].index(loser)
        t.override(sid, winner_side, by="left")
        names = (t.entrants[loser]["name"], t.entrants[v["p"][winner_side]]["name"])
        self.say("ladder: match %d: %s lost the connection after %d s of fight: %s wins the set" % (t.id, names[0], frames // 60, names[1]))
        x = self.t_client(t, v["p"][winner_side])
        if x is not None:
            x.t_err, x.t_err_at = "%s lost the connection after 2 minutes of fight: you win the set" % names[0], now
        return 1

    def lq_guard(self, now):
        """running ladder matches whose players' games are gone: one gone LADDER_GONE_FOR s, the other wins the set (it
        counts); both gone that long, the match is cancelled (no rating)"""
        if self.tourneys is None:
            return
        for t in [x for x in self.tourneys.all.values() if x.is_ladder() and x.state == "running"]:
            gone = []
            for e in (0, 1):
                key = (t.id, e)
                if self.t_client(t, e) is None:
                    self.lq_gone.setdefault(key, now)
                    if now - self.lq_gone[key] >= LADDER_GONE_FOR:
                        gone.append(e)
                else:
                    self.lq_gone.pop(key, None)
            if not gone or any(r["tid"] == t.id for r in self.t_reports.values()):
                continue                            # (a game's result is waited for: it decides first, lq_dc_loser)
            if len(gone) == 2:
                t.cancel()
                self.say("ladder: match %d cancelled: both games left" % t.id)
            else:
                v = t.view[0]
                t.override(0, 1 - v["p"].index(gone[0]), by="left")
                self.say("ladder: match %d: %s left, %s wins the set" % (t.id, t.entrants[gone[0]]["name"], t.entrants[1 - gone[0]]["name"]))
            for e in (0, 1):
                self.lq_gone.pop((t.id, e), None)
            self.t_changed(t, now)

    def lq_sweep(self, now):
        """pair the waiting players of each build: the one waiting longest with the closest rating among the others"""
        self.lq_guard(now)
        if not self.lq:
            return
        alive = set(self.by_at.values())
        for c in list(self.lq):
            if c not in alive or c.ladder_id is None:
                self.lq_leave(c, "left the lobby")
            elif self.t_active(c) is not None:
                self.lq_leave(c, "a tournament set is ready")
        parts = {}
        for c, since in sorted(self.lq.items(), key=lambda kv: kv[1]):
            parts.setdefault(c.part, []).append(c)
        for part, waiting in parts.items():
            while len(waiting) >= 2:
                a = waiting.pop(0)
                ra = (self.ladder.player(a.ladder_id) or (None, 1500.0))[1]
                b = min(waiting, key=lambda x: abs((self.ladder.player(x.ladder_id) or (None, 1500.0))[1] - ra))
                waiting.remove(b)
                self.lq_match(a, b, now)

    def lq_match(self, a, b, now):
        self.lq.pop(a, None)
        self.lq.pop(b, None)
        rules = dict(LADDER_RULES, part=[a.part[0].decode("ascii", "replace"), a.part[1]])
        t = self.tourneys.create("Ladder: %s vs %s" % (a.ladder_why, b.ladder_why), "", rules)
        for x in (a, b):
            row = self.ladder.player(x.ladder_id)
            t.sign_up(x.ladder_id.hex(), x.ladder_why, row[1] if row else None)
        t.start()
        self.say("ladder: match %d: %s vs %s" % (t.id, a.ladder_why, b.ladder_why))
        self.t_changed(t, now)

    def t_rate(self, t):
        """(2026-11-03) the record of finished sets: a ladder match's set, and every set of a rated tournament won by
        playing it (not a bye, a forfeit or the organizer's result). Each set once (rules["rated_sets"]). (2026-12-01)
        the ratings changed with each game already (rate_result): the set is kept with the ratings before and after it."""
        if self.ladder is None or not t.sets or not (t.is_ladder() or t.rules.get("rated")):
            return
        done = t.rules.setdefault("rated_sets", [])
        for i, v in enumerate(t.view):
            r = t.results.get(str(i)) or {}
            ok = v["state"] == "done" and (r.get("by") == "games" or (t.is_ladder() and r.get("by") in ("noshow", "left")))
            if not ok or i in done or None in v["p"] or tournament_mod.BYE in v["p"]:
                continue
            done.append(i)
            ea, eb = v["p"]
            pa, pb = t.entrants[ea]["pid"], t.entrants[eb]["pid"]
            sc = t.score(i)
            games = []
            for g in r.get("games", []):
                ch = list(g.get("chara") or [None, None]) + [None, None]
                games.append((g.get("winner"), ch[0] if isinstance(ch[0], int) else None, ch[1] if isinstance(ch[1], int) else None))
            try:
                ra, rb = t.entrants[ea].get("rating"), t.entrants[eb].get("rating")
                out = self.ladder.record_set(bytes.fromhex(pa), bytes.fromhex(pb), 1 if v["winner"] == ea else 2, sc[0], sc[1],
                                             t.id if t.is_ladder() else None, games,
                                             (ra, rb) if ra is not None and rb is not None else None)   # (its games were rated one by one)
            except ValueError:
                out = None
            if out is None:
                continue
            names = [t.entrants[ea]["name"], t.entrants[eb]["name"]]
            self.say("ladder: %s %d - %d %s: ratings %d -> %d, %d -> %d" % (names[0], sc[0], sc[1], names[1],
                                                                         out[0][0], out[0][1], out[1][0], out[1][1]))
            if t.is_ladder():
                for k, (pid, e) in enumerate(((pa, ea), (pb, eb))):
                    self.lq_last[pid] = {"tid": t.id, "won": v["winner"] == e, "mine": sc[k], "theirs": sc[1 - k],
                                         "before": out[k][0], "after": out[k][1], "opp": names[1 - k], "at": time.monotonic()}
            t.changed()

    def t_list(self, part):
        if self.tourneys is None:
            return []
        key = [part[0].decode("ascii", "replace"), part[1]]
        return [t for t in sorted(self.tourneys.all.values(), key=lambda t: t.id) if t.rules.get("part") == key]

    def t_client(self, t, e):
        pid = t.entrants[e]["pid"]
        for x in self.by_at.values():
            if x.ladder_id is not None and x.ladder_id.hex() == pid and t.rules.get("part") == [x.part[0].decode("ascii", "replace"), x.part[1]]:
                return x
        return None

    def t_active(self, c):
        """(tournament, entrant, set id) of c's set being played now, or None"""
        pid = self.t_pid(c)
        if pid is None:
            return None
        for t in self.t_list(c.part):
            if t.state != "running":
                continue
            e = t.find(pid)
            if e < 0 or t.entrants[e]["dq"]:
                continue
            sid = t.set_of(e)
            if sid is not None:
                return t, e, sid
        return None

    def t_rejoin(self, c, now):
        """(2026-11-04) a player back on the lobby whose set is "playing" a game with no result waited for: that game was cut
        (both games closed without a result, e.g. after a desync: the owner and SUKO, ladder match 2), and nothing ever
        moved the set again: back on the lobby, both games waited at the set-up for a "go" that never came. The game is
        played again (the players choose their fighters), as a game with a bad result is."""
        a = self.t_active(c)
        if a is None:
            return
        t, e, sid = a
        p = t.proc(sid)
        if p is None or p.get("phase") != "playing":
            return
        if any(r["tid"] == t.id and r["sid"] == sid for r in self.t_reports.values()):
            return                                  # (a result is coming: t_sweep decides)
        p["ready"], p["phase"] = [None, None], "chars"
        t.changed()
        for x in (self.t_client(t, y) for y in t.view[sid]["p"]):
            if x is not None:
                x.t_err, x.t_err_at = "the last game was cut off (no result from either game): play it again", now
        self.say("tournament %d: set %d: game %d had no result and %s came back: played again" % (t.id, sid, p.get("game", 0), c.name))
        self.t_changed(t, now)

    def t_busy(self, part):
        """the clients playing a tournament set now (other searches never take them)"""
        out = set()
        for t in self.t_list(part):
            if t.state == "running":
                for v in t.view:
                    if v["state"] in ("ready", "playing"):
                        for e in v["p"]:
                            x = self.t_client(t, e)
                            if x is not None:
                                out.add(x)
        return out

    def t_pairing(self, c):
        """None: c plays no tournament set; else (the opponent's client or None while they are not both ready, side of c)"""
        a = self.t_active(c)
        if a is None:
            return None
        t, e, sid = a
        side = t.view[sid]["p"].index(e)
        if not self.t_go(t, sid, time.monotonic()):
            return None, side
        return self.t_client(t, t.view[sid]["p"][1 - side]), side

    def t_go(self, t, sid, now):
        """2.9 (2026-12-06, owner: "the players wait for the spectators 1 min, give everyone a chance to come"): set sid's game
        starts once both players are ready (tournament.py go) and every seated watcher's game is ready to watch it, or
        rules["watch_wait"] s after both were ready"""
        key = (t.id, sid, (t.procs.get(str(sid)) or {}).get("game"))
        if not t.go(sid):
            self.t_go_at.pop(key, None)
            self.t_go_open.discard(key)
            return False
        at = self.t_go_at.setdefault(key, now)
        return not self.t_watch_wait(t, sid, now, at)[0]

    def t_watch_wait(self, t, sid, now, at=None):
        """(watchers not ready yet, s left) of set sid's start; (0, 0): nobody is waited for"""
        key = (t.id, sid, (t.procs.get(str(sid)) or {}).get("game"))
        at = self.t_go_at.get(key) if at is None else at
        if at is None:
            return 0, 0
        left = int(t.rules.get("watch_wait", 60) - (now - at))
        waiting = sum(1 for x in self.t_watchers(t, sid)[:T_WATCH_SEATS] if not x.t_watch_ready)
        return (waiting, left) if waiting and left > 0 else (0, 0)

    def on_tourney(self, c, p, now):
        seq, op, tid, have = struct.unpack_from(">HBII", p, 12)
        args = p[23:]
        if tid and op not in T_PLAYER_OPS:
            c.t_focus = tid                         # (before the op: a new tournament becomes the one looked at)
        if op != T_LOOK and seq != c.t_seq:
            c.t_seq = seq
            try:
                c.t_err = self.t_do(c, op, tid, args, now) or ""
            except tournament_mod.Error as e:
                c.t_err = str(e)
            except (struct.error, IndexError, ValueError):
                c.t_err = "a malformed request"
            c.t_err_at = now
        c.t_have = have
        self.t_send(c, now)

    def t_do(self, c, op, tid, args, now):
        if self.tourneys is None:
            return "this lobby has no tournaments (it needs the ladder: --ladder-db)"
        if op == T_WATCH:                             # 2.7: anyone of the build may watch (no account needed)
            return self.t_watch_set(c, tid, args, now)
        pid = self.t_pid(c)
        if pid is None:
            return "you need an account on this lobby first (F1 > Online > Your account)"
        if op == T_LADDER_JOIN:                       # (2026-11-03) the ladder queue
            return self.lq_join(c, now)
        if op == T_LADDER_LEAVE:
            self.lq_leave(c, "left by the player")
            return None
        if op == T_CREATE:
            if not self.is_tadmin(c.ladder_id):
                return "only the lobby's organizers can make tournaments here"
            name = t_text(args[:32]) or "%s's tournament" % c.ladder_why
            bo, b8, bf, bans, stocks = args[32:37]
            for x in (bo, b8, bf):
                if x not in (1, 3, 5, 7):
                    return "a set is a best of 1, 3, 5 or 7"
            if bans > 4 or not 1 <= stocks <= 5:
                return "0 to 4 bans, 1 to 5 stocks"
            noshow = args[37] * 60 if len(args) > 37 else 600     # (2026-11-03) the game's no-show minutes (an older game: 10)
            t = self.tourneys.create(name, pid, {"bo": bo, "bo_top8": b8, "bo_finals": bf, "bans": bans, "stocks": stocks, "noshow": min(noshow, 7200),
                                                 "part": [c.part[0].decode("ascii", "replace"), c.part[1]], "organizer_name": c.ladder_why})
            c.t_focus = t.id
            self.say("tournament %d \"%s\" made by %s" % (t.id, name, c.ladder_why))
            return self.t_changed(t, now)
        if op in T_PLAYER_OPS:
            a = self.t_active(c)
            if a is None:
                return "you have no set to play now"
            t, e, sid = a
            if op == T_STAGE:
                sid2, n = struct.unpack_from(">HB", args, 0)
                if sid2 != sid:
                    return "that set is over"
                t.stage_step(sid, e, args[3:3 + n].decode("ascii", "replace"))
            elif op == T_PROBLEM:
                t.problem(sid, t.view[sid]["p"].index(e), args[0] if args else 3)
                self.say("tournament %d: set %d: %s reported a problem" % (t.id, sid, t.entrants[e]["name"]))
            elif op == T_CUT:                          # 2.9: Play again / Dispute for a cut game
                ch = args[0] if args else 0
                res = t.cut_choice(sid, t.view[sid]["p"].index(e), ch)
                self.say("tournament %d: set %d: %s chose %s for the cut game" % (t.id, sid, t.entrants[e]["name"], t.CHOICES[ch]))
                if res == "review" and not self.t_staff_online(t, now):
                    self.t_auto_cut(t, sid, "disputed, and no organizer or mod is online", now)
            elif op == T_READY:
                chara, confirm = struct.unpack_from(">QB", args, 0)
                t.seen_at_setup(sid, e)
                t.ready(sid, e, chara, bool(confirm))
            else:
                t.unready(sid, e)
            return self.t_changed(t, now)
        t = self.tourneys.get(tid)
        if t is None or t.rules.get("part") != [c.part[0].decode("ascii", "replace"), c.part[1]]:
            return "no such tournament (or it is for another version of the game)"
        org = pid == t.organizer
        e = t.find(pid)
        if op == T_SIGNUP:
            row = self.ladder.player(c.ladder_id)
            rated = row is not None and row[4] + row[5] > 0
            t.sign_up(pid, c.ladder_why, row[1] if rated else None)
            self.say("tournament %d: %s signed up (%d players)" % (t.id, c.ladder_why, len(t.entrants)))
        elif op == T_WITHDRAW:
            t.withdraw(pid)
            self.say("tournament %d: %s withdrew" % (t.id, c.ladder_why))
        elif op == T_CHECKIN:
            t.check_in(pid)
            self.say("tournament %d: %s checked in" % (t.id, c.ladder_why))
        elif op in (T_DECIDE, T_HOLD) and t.is_staff(pid) and not org:      # 2.9: a mod decides disputes and holds sets
            sid, w = struct.unpack_from(">Hb", args + b"\0", 0)
            if op == T_DECIDE:
                t.decide(sid, w)
            else:
                t.hold(sid)
            self.say("tournament %d: set %d: the mod %s %s" % (t.id, sid, c.ladder_why, "held it" if op == T_HOLD else "ordered a replay" if w < 0 else "gave the game to side %d" % w))
        elif op == T_MOD:
            if not org:
                return "only the organizer (%s) can do that" % t.rules.get("organizer_name", "?")
            mid, mname = self.t_account(t_text(args[1:33]))
            t.set_mod(mid, mname, bool(args[0]))
            self.say("tournament %d: %s is %s" % (t.id, mname, "a mod" if args[0] else "no mod any more"))
        elif op in (T_START, T_CANCEL, T_SEEDMODE, T_MOVE, T_DQ, T_RESULT, T_OPEN_CHECKIN, T_DECIDE, T_HOLD):
            if not org:
                return "only the organizer (%s) can do that" % t.rules.get("organizer_name", "?")
            if op == T_START:
                t.start()
                self.say("tournament %d: started with %d players" % (t.id, len(t.entrants)))
            elif op == T_CANCEL:
                t.cancel()
                self.say("tournament %d: cancelled" % t.id)
            elif op == T_OPEN_CHECKIN:
                t.open_checkin()
                self.say("tournament %d: check-in open" % t.id)
            elif op == T_SEEDMODE:
                t.set_seed_mode(("rating", "random", "manual")[args[0]] if args[0] < 3 else "?")
            elif op == T_MOVE:
                t.move(args[0], args[1])
            elif op == T_DQ:
                t.dq(args[0])
            elif op == T_RESULT:
                sid, w = struct.unpack_from(">Hb", args, 0)
                t.override(sid, None if w < 0 else w)
            elif op == T_DECIDE:
                sid, w = struct.unpack_from(">Hb", args, 0)
                t.decide(sid, w)
                self.say("tournament %d: set %d: the organizer %s" % (t.id, sid, "ordered a replay" if w < 0 else "gave the game to side %d" % w))
            elif op == T_HOLD:
                sid = struct.unpack_from(">H", args, 0)[0]
                t.hold(sid)
                self.say("tournament %d: set %d: held by the organizer" % (t.id, sid))
        else:
            return "unknown request"
        return self.t_changed(t, now)

    # ---- 2.7 (2026-12-05) watching a tournament set, the Ranked Room line's way (the spectators fed by the fighters through
    # the group RB_GROUP of the game's key). A watcher's game goes to the fight when the set's next game starts ("wt" go: both
    # players ready); the set's player 1 waits a few seconds for the watchers' HELLO ("sp": the key and how many watch), never
    # longer (a tournament is not held for a spectator). (2026-12-09, runtime with late tournament watching) a game already
    # on ("wt" on) is joined by the watcher's game at once: the fighters always feed the group, rb_match (3.2) keeps its MATCH.
    def t_watch_gid(self, t, sid):
        """the group key of set sid's current game (a new one for each game)"""
        game = (t.procs.get(str(sid)) or {}).get("game", 1)
        return (zlib.crc32(b"tw:%d:%d:%d:%d" % (t.id, sid, game, t.salt & 0xffffffff)) | 0x80000000) & 0xffffffff

    def t_watchers(self, t, sid):
        """the games watching set sid, the first to come first (its seat in the fight: 2 + its place, up to T_WATCH_SEATS)"""
        return sorted((x for x in self.by_at.values() if x.t_watch == (t.id, sid)), key=lambda x: x.t_watch_at)

    def t_watch_set(self, c, tid, args, now):
        sid = struct.unpack_from(">H", args, 0)[0]
        old = c.t_watch
        if sid == 0xFFFF:
            c.t_watch = None
            if old is not None:
                self.say("tournament %d: %s stops watching set %d" % (old[0], c.name, old[1]))
                self.t_tell_set(old, now)
            return None
        t = self.tourneys.get(tid)
        if t is None or t.rules.get("part") != [c.part[0].decode("ascii", "replace"), c.part[1]]:
            return "no such tournament (or it is for another version of the game)"
        if t.state != "running" or not 0 <= sid < len(t.sets) or t.view[sid]["state"] not in ("ready", "playing"):
            return "that set is not being played now"
        a = self.t_active(c)
        if a is not None:
            return "you have a set to play: watch others after it" if not (a[0] is t and a[2] == sid) else "you play that set"
        c.t_watch_ready = args[2] if len(args) > 2 else 1     # 2.9: its game can go to the fight now
        if old != (t.id, sid):
            c.t_watch_at = now
        c.t_watch = (t.id, sid)
        if old is not None and old != c.t_watch:
            self.t_tell_set(old, now)
        if old != c.t_watch:
            self.say("tournament %d: %s watches set %d" % (t.id, c.name, sid))
        self.t_tell_set(c.t_watch, now)
        return None

    def t_tell_set(self, w, now):
        """the two players of set w (tournament id, set id) and its watchers get their state again (the watchers changed)"""
        t = self.tourneys.get(w[0]) if self.tourneys is not None else None
        if t is None or not 0 <= w[1] < len(t.sets):
            return
        for e in t.view[w[1]]["p"]:
            x = self.t_client(t, e) if e not in (None, tournament_mod.BYE) else None
            if x is not None:
                self.t_send(x, now)
        for x in self.t_watchers(t, w[1]):
            self.t_send(x, now)

    def t_watch_line(self, c):
        """"wt <tournament> <set> <key hex> <go 0/1> <game> <on 0/1> <seat> <A> vs <B>" while c watches a set being played
        (seat: 2.. its place among the watchers, 255 past T_WATCH_SEATS: fed, but not waited for); the watch ends by itself
        with the set (or when c gets a set of its own to play)"""
        w = c.t_watch
        if w is None:
            return None
        t = self.tourneys.get(w[0]) if self.tourneys is not None else None
        sid = w[1]
        if t is None or t.state != "running" or not 0 <= sid < len(t.sets) or t.view[sid]["state"] not in ("ready", "playing") \
                or self.t_active(c) is not None:
            c.t_watch = None
            return None
        p = t.procs.get(str(sid)) or {}
        names = [t.entrants[x]["name"] if x not in (None, tournament_mod.BYE) else "?" for x in t.view[sid]["p"]]
        place = self.t_watchers(t, sid).index(c)
        return "wt %d %d %08x %d %d %d %d %s vs %s" % (t.id, sid, self.t_watch_gid(t, sid), 1 if self.t_go(t, sid, time.monotonic()) else 0, p.get("game", 1),
                                                       1 if p.get("phase") == "playing" else 0, 2 + place if place < T_WATCH_SEATS else 255,
                                                       names[0], names[1])

    def t_changed(self, t, now):
        """save t, and send the new state to its players (and to whoever looks at it)"""
        self.t_rate(t)
        self.t_pay(t)
        self.tourneys.save(t)
        for x in list(self.by_at.values()):
            if x.t_focus == t.id or (x.ladder_id is not None and t.find(x.ladder_id.hex()) >= 0) or (x.t_watch is not None and x.t_watch[0] == t.id):
                self.t_send(x, now)
        return None

    def t_ads(self, ts):
        """(2026-12-08) the banners a game of these tournaments' version is shown (tournament.py ads_for)"""
        ads = getattr(self, "ads", None)
        if ads is None:
            return []
        return tournament_mod.ads_for(ads.all(), ts, time.time())

    def t_pay(self, t):
        """(2026-12-08, owner: "the prizes are rating points: 150 to the first, 100 to the second and 50 to the third") once a
        tournament with prizes is over, its 1st, 2nd and 3rd places get them on their rating (once: rules["prizes_paid"])"""
        pz = t.rules.get("prizes") or []
        if self.ladder is None or t.state != "done" or not pz or t.rules.get("prizes_paid"):
            return
        paid = []
        for place, e in t.standings():
            if not 1 <= place <= len(pz) or not pz[place - 1] or e in (None, tournament_mod.BYE) or t.entrants[e]["dq"]:
                continue
            en = t.entrants[e]
            try:
                r = self.ladder.bonus(bytes.fromhex(en["pid"]), pz[place - 1])
            except ValueError:
                r = None
            if r is not None:
                paid.append({"name": en["name"], "place": place, "points": pz[place - 1], "before": round(r[0]), "after": round(r[1])})
                self.say("tournament %d \"%s\": prize of place %d: %s +%d points (%d -> %d)" % (t.id, t.name, place, en["name"], pz[place - 1], r[0], r[1]))
        t.rules["prizes_paid"] = {"at": int(time.time()), "who": paid}

    def t_doc(self, t):
        """the bracket as text lines (the game parses them, net_relay.c tourney_doc)"""
        r = t.rules
        lines = ["T %d %s %s %d %d %d %d %d %s" % (t.id, t.state, t.seed_mode, r["bo"], r["bo_top8"], r["bo_finals"], r["bans"], r["stocks"],
                                                   r.get("organizer_name", "?")),
                 "N %s" % t.name] + (["W %d" % t.rules["start_at"]] if t.rules.get("start_at") and t.state in ("signup", "checkin") else []) + [   # (2026-12-05) its start time
                 "P s %s" % " ".join(r["starters"]), "P c %s" % " ".join(r["counterpicks"])]
        if r.get("prizes"):                         # (2026-12-08) "Z <points of the 1st> <2nd> <3rd>": the prizes (rating points)
            lines.append("Z %s" % " ".join("%d" % p for p in r["prizes"]))
        for i, en in enumerate(t.entrants):
            lines.append("E %d %d %s %s" % (i, 1 if en["dq"] else 0, "-" if en["rating"] is None else "%d" % en["rating"], en["name"]))
        for i, st in enumerate(t.sets):
            v = t.view[i]
            sc = t.score(i)
            lines.append("S %d %s %d %d %d %s %d %d %d %d" % (i, st["br"], st["round"], -2 if v["p"][0] is None else v["p"][0],
                                                            -2 if v["p"][1] is None else v["p"][1], v["state"],
                                                            -1 if v["winner"] in (None, tournament_mod.BYE) else v["winner"], sc[0], sc[1], v["bo"]))
        # 2.6 (2026-12-05, owner: an interactive bracket): "G <set> <game> <winning side> <stage> <chara side 0 hex> <chara side 1 hex>"
        # for each game played; "L <set> <game> <phase> <stage>" for a set being played now; "X <set>" a set waiting for the organizer
        for key, r in sorted(t.results.items(), key=lambda kv: int(kv[0])):
            for n, g in enumerate(r.get("games") or []):
                ch = list(g.get("chara") or [None, None]) + [None, None]
                lines.append("G %s %d %d %s %s %s" % (key, n + 1, g.get("winner") if g.get("winner") is not None else -1, g.get("stage") or "-",
                                                      "%x" % ch[0] if isinstance(ch[0], int) else "-", "%x" % ch[1] if isinstance(ch[1], int) else "-"))
        for i, v in enumerate(t.view):
            p = t.procs.get(str(i))
            if v["state"] in ("ready", "playing") and p is not None:
                lines.append("L %d %d %s %s" % (i, p.get("game", 1), p.get("phase", "-"), p.get("stage") or "-"))
        for sid, _, _ in t.flags():
            lines.append("X %d" % sid)
        if t.sets:
            for place, e in t.standings():
                lines.append("R %d %d" % (place, e))
        return t_bytes("\n".join(lines) + "\n")

    def t_state(self, c):
        """the player's own view (TOURNEY_STATE text): the list, the tournament it looks at, its set and what it must do"""
        pid = self.t_pid(c)
        out = ["acct %d %d" % (1 if pid else 0, 1 if (pid and self.is_tadmin(c.ladder_id)) else 0)]
        if self.tourneys is None:
            out.append("off")
        else:
            wl = self.t_watch_line(c)               # 2.7: the set this game watches
            if wl is not None:
                out.append(wl)
        if c.t_err and time.monotonic() - c.t_err_at < T_ERR_FOR:     # (an error is shown a few seconds, then it is gone)
            out.append("err %s" % c.t_err)
        ts = [t for t in self.t_list(c.part) if not t.is_ladder()]
        mine = [t for t in ts if pid and t.find(pid) >= 0]
        focus = self.tourneys.get(c.t_focus) if self.tourneys is not None and c.t_focus else None
        if focus not in ts:
            focus = mine[-1] if mine else None
        shown = (mine + [t for t in reversed(ts) if t not in mine])[:T_LIST]
        for t in sorted(shown, key=lambda t: t.id):
            out.append("t %d %s %d %d %d %s" % (t.id, t.state, len(t.entrants), 1 if pid and t.find(pid) >= 0 else 0,
                                                 1 if pid == t.organizer else 0, t.name))
        # (2026-12-08, owner) the main menu's banners: "an <id> <tournament (0 none)> <when> <style> <signed up 0/1> <art (-)>
        # <title>\x1f<line>\x1f<chip>..." (an older game ignores the line)
        for ad in self.t_ads(ts):
            tt = next((t for t in ts if t.id == ad.get("tid") and t.state in ("signup", "checkin")), None)
            out.append("an %d %d %d %s %d %s %s" % (ad["id"], tt.id if tt else 0, ad.get("when") or 0, ad["style"],
                                                    1 if tt is not None and pid and tt.find(pid) >= 0 else 0, ad.get("art") or "-",
                                                    "\x1f".join([ad["title"], ad.get("sub") or ""] + list(ad.get("chips") or []))))
        if focus is not None:
            out.append("f %d %d %d" % (focus.id, focus.version, (len(self.t_doc(focus)) + T_CHUNK - 1) // T_CHUNK))
        # 2.6: "rv <tournament> <set> <in review 0/1> <A> vs <B>: <the set's last line>" for the tournaments this player organizes
        for t in ts:
            if pid and t.is_staff(pid) and t.state == "running":      # 2.9: and its mods
                for sid, inrev, text in t.flags()[:6]:
                    out.append("rv %d %d %d %s vs %s: %s" % (t.id, sid, inrev, t.side_name(sid, 0), t.side_name(sid, 1), text))
        # (2026-11-02) the player's own tournament (its set, check-in, place), whatever tournament the list shows:
        # "mt <id> <state> <checked in 0/1> <name>" then the "me" lines of it
        own = self.lq_ladder_match(c) or next((t for t in mine if t.state == "running"), None) or next((t for t in mine if t.state == "checkin"), None) \
            or next((t for t in reversed(mine) if t.state == "done"), None) or next((t for t in mine if t.state == "signup"), None)
        # (2026-11-03) the ladder: "lq <in the queue 0/1> <seconds waited> <players waiting> <rating> <wins> <losses> <place>",
        # "lk" (the own tournament is a ladder match), "lr <match id> <won 0/1> <mine> <theirs> <rating before> <after> <opponent>"
        if self.ladder is not None and pid:
            row = self.ladder.player(c.ladder_id)
            out.append("lq %d %d %d %d %d %d %d" % (1 if c in self.lq else 0, int(time.monotonic() - self.lq[c]) if c in self.lq else 0,
                                                   sum(1 for x in self.lq if x.part == c.part), round(row[1]) if row else 0,
                                                   row[4] if row else 0, row[5] if row else 0, self.ladder.rank(c.ladder_id) if row else 0))
            last = self.lq_last.get(pid)
            if last is not None and time.monotonic() - last["at"] < LADDER_RESULT_FOR:
                out.append("lr %d %d %d %d %d %d %s" % (last["tid"], 1 if last["won"] else 0, last["mine"], last["theirs"],
                                                        round(last["before"]), round(last["after"]), last["opp"]))
        if own is not None and own.is_ladder():
            out.append("lk")
        if own is not None:
            e = own.find(pid)
            out.append("mt %d %s %d %s" % (own.id, own.state, 1 if own.entrants[e].get("in") else 0, own.name))
            if own.state == "running":
                sid = own.set_of(e)
                if sid is None:
                    gone = own.entrants[e]["dq"] or any(x == e for _, x in own.standings())
                    place = next((pl for pl, x in own.standings() if x == e), 0)
                    out.append("me %d -1 %s %d" % (e, "dq" if own.entrants[e]["dq"] else "out" if gone else "wait", place))
                    if not gone:
                        out.append(self.t_next_line(own, e))
                else:
                    out += self.t_set_lines(own, e, sid)
            elif own.state == "done":
                place = next((pl for pl, x in own.standings() if x == e), 0)
                out.append("me %d -1 done %d" % (e, place))
            elif own.state in ("signup", "checkin"):         # (2.6) signed up: the game knows its own row before the start
                out.append("me %d -1 %s 0" % (e, own.state))
        return "\n".join(out)

    def t_next_line(self, t, e):
        """"next <br> <round> <who>": the set entrant e plays next, and who it meets there (a name, or "A / B": the
        players of the set whose winner or loser comes)"""
        for i, v in enumerate(t.view):
            if v["state"] == "waiting" and e in v["p"]:
                st = t.sets[i]
                k = 1 - v["p"].index(e)
                src = st["src"][k]
                if v["p"][k] not in (None, tournament_mod.BYE):
                    who = t.entrants[v["p"][k]]["name"]
                elif src[0] in ("W", "L"):
                    names = [t.entrants[x]["name"] if x not in (None, tournament_mod.BYE) else "?" for x in t.view[src[1]]["p"]]
                    who = "%s of %s / %s" % ("winner" if src[0] == "W" else "loser", names[0], names[1])
                else:
                    who = "?"
                return "next %s %d %s" % (st["br"], st["round"], who)
        return "next - 0 -"

    def t_set_lines(self, t, e, sid):
        v = t.view[sid]
        side = v["p"].index(e)
        opp = v["p"][1 - side]
        p = t.proc(sid)
        sc = t.score(sid)
        st = t.sets[sid]
        lines = ["me %d %d set %d %d" % (e, sid, side, 1 if side == 0 else 0),
                 "round %s %d %d" % (st["br"], st["round"], v["bo"]),
                 "opp %s" % t.entrants[opp]["name"],
                 "score %d %d %d %d" % (sc[side], sc[1 - side], t.needed(sid), p["game"]),
                 "rules %d" % t.rules["stocks"]]
        turn = 1 if p["phase"] in ("strike", "ban", "pick") and p["turn"] == side else 0
        tl = t.turn_left(sid)
        lines.append("phase %s %d %d %d" % (p["phase"], turn, p.get("left", 0), -1 if tl is None else tl))
        lines.append("stage %s" % (p["stage"] or "-"))
        lines.append("pool %s" % " ".join(p["pool"]))
        lines.append("struck %s" % " ".join(p["struck"]))
        first = t.first_pick(sid)
        lines.append("first %d" % (0 if first is None else 1 if first == side else 2))
        mine, theirs = p["ready"][side], p["ready"][1 - side]
        reveal = theirs is not None and first is not None and first != side      # (game 2 on: the winner's fighter, to the loser)
        lines.append("ready %d %d %s %s" % (1 if mine else 0, 1 if theirs else 0, "%016x" % theirs["chara"] if reveal else "-",
                                            tournament_mod.chara_name(theirs["chara"]) if reveal else ""))
        now = time.monotonic()
        lines.append("go %d" % (1 if self.t_go(t, sid, now) else 0))
        ww = self.t_watch_wait(t, sid, now)              # 2.9: "spw <watchers not ready> <s left>"
        if ww[0]:
            lines.append("spw %d %d" % ww)
        c = p.get("cut")                                 # 2.9: "cut <s left> <culprit: 0 none, 1 me, 2 the other> <my stocks> <theirs> <my choice> <theirs> <why>"
        if c:
            st = c.get("stocks") or [-1, -1]
            cul = c.get("culprit")
            lines.append("cut %d %d %d %d %d %d %s" % (t.cut_left(sid) or 0, 0 if cul not in (0, 1) else 1 if cul == side else 2,
                                                       st[side] if st[side] is not None else -1, st[1 - side] if st[1 - side] is not None else -1,
                                                       c["choice"][side] or 0, c["choice"][1 - side] or 0, c["why"]))
        # 2.6: "dcw <the disconnected one: 0 me / 1 the other> <seconds left>", "review <why>", "log <the set's last lines>"
        dl = t.dc_left(sid)
        if dl is not None:
            lines.append("dcw %d %d" % (0 if dl[0] == side else 1, dl[1]))
        if p.get("phase") == "review":
            lines.append("review %s" % ((p.get("review") or {}).get("why") or "in review by the organizer"))
        for _, text in ((t.results.get(str(sid)) or {}).get("log") or [])[-3:]:
            lines.append("log %s" % text)
        if t.featured(sid):
            lines.append("feature %s" % t.featured(sid))
        ns = t.noshow_left(sid)                          # (2026-12-05) "ns <s left> <0: the other one is missing, 1: this player is>"
        if ns is not None:
            lines.append("ns %d %d" % (ns[0], 0 if ns[1] == side else 1))
        lines.append("sp %08x %d" % (self.t_watch_gid(t, sid), min(len(self.t_watchers(t, sid)), T_WATCH_SEATS)))     # 2.7: its watchers' group, how many to wait for
        return lines

    def t_send(self, c, now):
        body = t_bytes(self.t_state(c))[:1400]
        self.send(hdr(TOURNEY_STATE) + struct.pack(">H", c.t_seq or 0) + body, c.at)
        t = self.tourneys.get(c.t_focus) if self.tourneys is not None and c.t_focus else None
        if t is None and self.tourneys is not None:
            a = self.t_active(c)
            pid = self.t_pid(c)
            t = a[0] if a else next((x for x in self.t_list(c.part) if pid and x.find(pid) >= 0 and x.state != "done"), None)
        if t is not None and c.t_have != t.version:
            doc = self.t_doc(t)
            n = (len(doc) + T_CHUNK - 1) // T_CHUNK
            for i in range(n):
                self.send(hdr(TOURNEY_DOC) + struct.pack(">IIBB", t.id, t.version, i, n) + doc[i * T_CHUNK:(i + 1) * T_CHUNK], c.at)

    def t_playing(self, h, g, now):
        """the two games of a tournament set exchange rollback messages: that game is on (tournament.py playing)"""
        a = self.t_active(h)
        if a is not None:
            t, e, sid = a
            other = t.view[sid]["p"][1 - t.view[sid]["p"].index(e)]
            if self.t_client(t, other) is g and t.playing(sid):
                self.say("tournament %d: set %d: game %d on" % (t.id, sid, t.proc(sid)["game"]))
                self.t_changed(t, now)

    def t_result(self, c, p, now):
        """RESULT of a tournament game: counted once both games' reports agree (see the top of this file)"""
        a = self.t_active(c)
        if a is None:
            return
        t, e, sid = a
        seed, peer, slot, rule_kind, stock, flags = struct.unpack_from(">QIBBBB", p, 12)
        c0, c1, s0, s1, d0, d1, frames, desyncs = struct.unpack_from(">QQBBHHII", p, 32)
        if seed in self.t_counted or slot > 1:
            return
        side = t.view[sid]["p"].index(e)
        opp = self.by_ip.get(peer)                 # (2026-11-02) a fight against someone else (a casual arena game): not this set's
        other = self.t_client(t, t.view[sid]["p"][1 - side])
        if opp is None and other is None and flags & 2 and (t.proc(sid) or {}).get("phase") == "playing":
            pass                                    # (2026-11-03) the set's opponent left the lobby during this very match: still counted
        elif opp is None or opp is not other:
            return
        rep = self.t_reports.setdefault(seed, {"at": now, "tid": t.id, "sid": sid, "by": {}})
        if rep["tid"] != t.id or rep["sid"] != sid:
            return
        win_slot = ladder_mod.game_winner((s0, s1), (d0, d1)) if ladder_mod is not None else None
        # (2026-11-02) the reporter is match slot `slot` and set side `side`: the winning slot is this side or the other one
        # (before: "slot = side" was assumed, the host being side 0)
        win = None if win_slot is None else side if win_slot == slot else 1 - side
        why = "a desync" if desyncs else "a disconnection" if flags & 2 else "a player left the match" if flags & 1 else ""
        mine_c = (c0, c1) if slot == 0 else (c1, c0)        # (fighters by side: this side's first)
        mine_s = (s0, s1) if slot == 0 else (s1, s0)        # (2.9: the stocks left by side, F_STOCKS_FALLS: what the rule reads)
        rep["by"][side] = {"win": win, "bad": bool(why), "chara": mine_c if side == 0 else mine_c[::-1], "why": why, "frames": frames,
                           "stocks": list(mine_s) if side == 0 else list(mine_s[::-1]), "flags": flags}
        if len(rep["by"]) == 2:
            self.t_settle(seed, now)

    def t_dropper(self, t, sid, why, now):
        """(2026-12-05) the set side whose game also lost the lobby (gone, or silent LADDER_DC_SILENT s) in a game cut by a
        disconnection / a player leaving / one result missing; None: both still there (only the link between them broke)
        or both gone: nobody is blamed"""
        if not any(k in why for k in ("disconnection", "left the match", "only one")):
            return None
        gone = [k for k, e in enumerate(t.view[sid]["p"]) if (lambda x: x is None or now - x.seen > LADDER_DC_SILENT)(self.t_client(t, e))]
        return gone[0] if len(gone) == 1 else None

    def t_settle(self, seed, now):
        rep = self.t_reports.pop(seed)
        self.t_counted.add(seed)
        t = self.tourneys.get(rep["tid"])
        if t is None or t.view[rep["sid"]]["state"] not in ("ready", "playing"):
            return
        sid, by = rep["sid"], list(rep["by"].values())
        wins = {r["win"] for r in by}
        why = rep.get("why") or next((r["why"] for r in by if r["bad"]), "") or ("a draw" if None in wins else "the two games disagree" if len(wins) > 1 else "")
        counted = False
        if why and not t.is_ladder():                  # 2.9 (2026-12-06): the players choose, then the staff or the rule
            culprit, gone = self.t_culprit(t, sid, rep["by"], why, now)
            self.t_cut(t, sid, why, self.t_cut_stocks(rep["by"], culprit), culprit, gone, now)
        elif why and t.is_ladder() and self.lq_dc_loser(t, sid, by, why, now):
            counted = True                          # (the player who lost the connection lost the set: lq_dc_loser)
        elif why and self.t_dropper(t, sid, why, now) is not None:      # 2.6: who lost the connection is known
            side = self.t_dropper(t, sid, why, now)
            names = [t.side_name(sid, 0), t.side_name(sid, 1)]
            self.t_dc(t, sid, side, now)
        elif why == "the two games disagree":                          # 2.6: the organizer decides
            t.dispute(sid, {"why": why, "reports": [{"side": k, "win": r["win"], "frames": r.get("frames")} for k, r in rep["by"].items()]})
            for e in t.view[sid]["p"]:
                x = self.t_client(t, e)
                if x is not None:
                    x.t_err, x.t_err_at = "the two games disagree on the winner: in review by the organizer", now
            self.say("tournament %d: set %d: the two games disagree: in review" % (t.id, sid))
        elif why:
            if "desync" in why:                      # 2.6: two desyncs in a set: the organizer is told
                r = t.results.setdefault(str(sid), {"players": t.view[sid]["p"], "games": [], "winner": None, "by": "games"})
                r["desyncs"] = r.get("desyncs", 0) + 1
                if r["desyncs"] == 2:
                    t.problem(sid, -1, 0)
            t.replay(sid, why)
            for e in t.view[sid]["p"]:
                x = self.t_client(t, e)
                if x is not None:
                    x.t_err, x.t_err_at = "the last game was not counted (%s): play it again" % why, now
            self.say("tournament %d: set %d: a game was not counted (%s)" % (t.id, sid, why))
        else:
            counted = True
            w = wins.pop()
            out = t.game_result(sid, w, chara=by[0]["chara"])
            sc = t.score(sid)
            names = [t.entrants[x]["name"] for x in t.view[sid]["p"]]
            self.say("tournament %d: set %d: %s won a game (%s %d - %d %s)%s" % (t.id, sid, names[w], names[0], sc[0], sc[1], names[1],
                                                                             ": the set is over" if out == "set" else ""))
            if t.state == "done":
                ch = t.champion()
                self.say("tournament %d: over, %s won it" % (t.id, t.entrants[ch]["name"] if ch is not None and ch >= 0 else "?"))
        self.t_changed(t, now)
        if t.is_ladder():                           # (2026-11-08) both games learn the outcome (after t_rate: the set score is current)
            ps = [self.t_client(t, e) if 0 <= e < len(t.entrants) else None for e in t.view[sid]["p"]]     # (BYE = -1)
            for x, o in ((ps[0], ps[1]), (ps[1], ps[0])):
                if x is not None and x.ladder_id is not None:
                    self.ladder_ack(x, seed, OUT_OK if counted else OUT_DISPUTED, o)

    def t_dc(self, t, sid, side, now):
        """2.6: side's game lost the connection in a game of set sid: played again once back (dc_back s), or the
        other's at a second time; the one who stayed is told"""
        names = [t.side_name(sid, 0), t.side_name(sid, 1)]
        if not t.is_ladder():                         # 2.9: a cut game (nothing is known of its stocks)
            self.t_cut(t, sid, "%s's game left the lobby during the game" % names[side], None, side, True, now)
            return
        res, _ = t.disconnect(sid, side)               # (its own clock: wall time, not the lobby's monotonic one)
        counted = res == "lost"
        stay = self.t_client(t, t.view[sid]["p"][1 - side])
        if stay is not None:
            back = t.rules.get("dc_back", 300)
            stay.t_err, stay.t_err_at = ("%s lost the connection a second time: the game is yours" % names[side] if counted else
                                         "%s lost the connection: if not back in %d:%02d the game is yours" % (names[side], back // 60, back % 60)), now
        self.say("tournament %d: set %d: %s lost the connection (%s)" % (t.id, sid, names[side], "the game is the other's" if counted else "played again once back"))

    # ---- 2.9 (2026-12-06, owner, after tournament 1): cut games (tournament.py cut): who caused it, the stocks, the staff
    def t_culprit(self, t, sid, by, why, now):
        """(side that caused set sid's cut game or None, its game left the lobby). From the lobby's own view first (one
        game gone or silent: t_dropper), then from the reports: a game says the other went silent or stopped sending its
        moves (F_PEER_GONE / F_PEER_STALLED), or that its own controller was unplugged (F_PAD_LOST); one report missing
        while that game is still on the lobby: the missing one."""
        d = self.t_dropper(t, sid, why, now)
        if d is not None:
            return d, True
        blame = set()
        for side, r in by.items():
            f = r.get("flags") or 0
            if f & (F_PEER_GONE | F_PEER_STALLED):
                blame.add(1 - side)
            if f & F_PAD_LOST:
                blame.add(side)
        if len(blame) == 1:
            return blame.pop(), False
        if len(by) == 1 and "only one" in why:
            return 1 - next(iter(by)), False
        return None, False

    @staticmethod
    def t_cut_stocks(by, culprit):
        """[side 0, side 1] stocks left at the cut: the report of who did not cause it, else the two when they agree"""
        rs = [r for s, r in by.items() if s != culprit and r.get("stocks")] or [r for r in by.values() if r.get("stocks")]
        if not rs:
            return None
        if culprit is None and len(rs) == 2 and rs[0]["stocks"] != rs[1]["stocks"]:
            return None                                  # (a desync: each game saw its own fight)
        return rs[0]["stocks"]

    def t_cut(self, t, sid, why, stocks, culprit, gone, now):
        """set sid's game was cut: the players are asked (or the culprit's second cut: the game is the other's)"""
        names = [t.side_name(sid, 0), t.side_name(sid, 1)]
        res, _ = t.cut(sid, why, stocks, culprit, gone)
        by = "" if culprit is None else ", caused by %s" % names[culprit]
        for k in (0, 1):
            x = self.t_client(t, t.view[sid]["p"][k])
            if x is not None:
                x.t_err, x.t_err_at = (("%s caused a second cut: the game is %s" % (names[culprit], "yours" if k != culprit else names[1 - culprit] + "'s"))
                                       if res == "lost" else "the game was cut (%s%s): Play again or Dispute" % (why, by)), now
        self.say("tournament %d: set %d: game cut (%s%s; stocks %s)%s" % (t.id, sid, why, by, "-".join("?" if s is None else str(s) for s in stocks) if stocks else "unknown",
                                                                     ": the game is the other's (a second cut)" if res == "lost" else ": the players choose"))

    def t_staff_online(self, t, now):
        """the organizer or one of its mods has a game on the lobby now"""
        return any(x.ladder_id is not None and t.is_staff(x.ladder_id.hex()) and now - x.seen < 30.0 for x in self.by_at.values())

    def t_auto_cut(self, t, sid, why, now):
        what, _ = t.auto_cut(sid, why)
        if what:
            self.say("tournament %d: set %d: %s: %s" % (t.id, sid, why, what))
            for k in (0, 1):
                x = self.t_client(t, t.view[sid]["p"][k]) if t.view[sid]["state"] in ("ready", "playing") else None
                if x is not None:
                    x.t_err, x.t_err_at = "%s: %s" % (why, what), now

    def t_account(self, name):
        """(account id hex, its name) of the account named name (a mod)"""
        row = self.ladder.db.execute("SELECT id, name FROM players WHERE name = ?", (name,)).fetchone() if self.ladder is not None and name else None
        if row is None:
            raise tournament_mod.Error("no account named %r on this lobby" % name)
        return bytes(row[0]).hex(), row[1]

    def t_rating_of(self, pid):
        """an entrant's ladder rating now (None: unrated, as at sign-up: no game counted yet)"""
        try:
            row = self.ladder.player(bytes.fromhex(pid))
        except ValueError:
            return None
        return row[1] if row is not None and row[4] + row[5] > 0 else None

    def t_sweep(self, now):
        """the tournaments' clocks (stage steps, no-shows: tournament.py sweep); a game with one report only after
        T_REPORT_WAIT s: it counts when the other player's game is gone (it closed), else the game is played again"""
        if self.tourneys is None:
            return
        refresh = now - getattr(self, "_t_rating_at", 0) >= 30.0      # (2026-12-09) the seeds follow the ratings of now (every 30 s)
        if refresh:
            self._t_rating_at = now
        for t in list(self.tourneys.all.values()):
            if self.ladder is not None and not t.is_ladder() and t.state in ("signup", "checkin"):
                t.rating_of = self.t_rating_of
                if refresh:
                    t.refresh_ratings(self.t_rating_of)
        for t in list(self.tourneys.all.values()):      # (2026-12-05) a tournament with a start time: it starts by itself then
            at = t.rules.get("start_at") or 0
            if at and t.state in ("signup", "checkin") and not t.is_ladder() and time.time() >= at:
                try:
                    t.start()
                    self.say("tournament %d \"%s\": started by itself at its time with %d players" % (t.id, t.name, len(t.entrants)))
                except tournament_mod.Error as ex:
                    t.cancel()
                    self.say("tournament %d \"%s\": not started at its time (%s): cancelled" % (t.id, t.name, ex))
                self.t_changed(t, now)
        for t in list(self.tourneys.all.values()):      # 2.6: a disconnected player back; a game with no result at all
            if t.state != "running":
                continue
            moved = False
            for sid, v in enumerate(t.view):
                if v["state"] not in ("ready", "playing"):
                    continue
                dl = t.dc_left(sid)
                if dl is not None:
                    x = self.t_client(t, v["p"][dl[0]])
                    if x is not None and now - x.seen < 3.0 and t.back(sid, dl[0]):
                        moved = True
                p = t.procs.get(str(sid)) or {}
                key = (t.id, sid, p.get("game"))
                if p.get("phase") == "playing" and dl is None and now - self.t_play_at.get(key, now) > 5.0                         and not any(r["tid"] == t.id and r["sid"] == sid for r in self.t_reports.values()):
                    gone = [self.t_client(t, v["p"][k]) for k in (0, 1)]
                    gone = [x is None or now - x.seen > 12.0 for x in gone]        # (12 s: longer than a loading stall)
                    if gone.count(True) == 1:                  # 2.6: one game closed (or went silent) mid-fight: its clock starts now
                        self.t_play_at.pop(key, None)
                        self.t_dc(t, sid, gone.index(True), now)
                        moved = True
                        continue
                if p.get("phase") == "review" and p.get("cut") and not t.is_ladder() and not self.t_staff_online(t, now):
                    self.t_auto_cut(t, sid, "disputed, and no organizer or mod is online", now)      # 2.9
                    moved = True
                    continue
                if t.go(sid) and key not in self.t_go_open and self.t_go(t, sid, now):              # 2.9: the watchers' wait is over
                    self.t_go_open.add(key)
                    moved = True
                if p.get("phase") == "playing":
                    at = self.t_play_at.setdefault(key, now)
                    if now - at > T_PLAY_FOR and not any(r["tid"] == t.id and r["sid"] == sid for r in self.t_reports.values()):
                        self.t_play_at.pop(key, None)
                        t.replay(sid, "no result from either game")
                        self.say("tournament %d: set %d: no result in %d min: played again" % (t.id, sid, T_PLAY_FOR // 60))
                        moved = True
                else:
                    self.t_play_at.pop(key, None)
            if moved:
                self.t_changed(t, now)
        for t in list(self.tourneys.all.values()):
            done = t.sweep()
            for sid, what in done:
                self.say("tournament %d: set %d: %s" % (t.id, sid, what))
            if done:
                self.t_changed(t, now)
        for seed, rep in list(self.t_reports.items()):
            t0 = self.tourneys.get(rep["tid"])
            other = self.t_client(t0, t0.view[rep["sid"]]["p"][1 - next(iter(rep["by"]))]) if t0 is not None and len(rep["by"]) == 1 else None
            quick = (t0 is not None and len(rep["by"]) == 1 and now - rep["at"] > 1.0
                     and (other is None or (not t0.is_ladder() and now - other.seen > LADDER_DC_SILENT)))   # (its game left the lobby; 2.6: a tournament's, or went silent)
            if quick or now - rep["at"] > T_REPORT_WAIT:
                t = self.tourneys.get(rep["tid"])
                if t is not None and len(rep["by"]) == 1:
                    missing = 1 - next(iter(rep["by"]))
                    e = t.view[rep["sid"]]["p"][missing]
                    only = next(iter(rep["by"].values()))
                    if e not in (None, tournament_mod.BYE) and self.t_client(t, e) is not None and (only["bad"] or only["win"] is None):
                        rep["why"] = "only one of the two games sent its result"     # (2.6: a complete fight, one report: it counts)
                self.t_settle(seed, now)

    # ---- (2026-11-02) the organizer's web page: log in with the account code, then the same actions as F1 > Tournament
    WEB_LOGIN_FOR = 12 * 3600.0
    WEB_ADMIN_FOR = 2 * 3600.0         # (2026-12-05, security) an organizer's or the admin's login

    def is_tadmin(self, acc):
        """(2026-12-05, security) may this account (id bytes) organize tournaments? By account id, never by name (a
        look-alike name, or a renamed account, took the name)"""
        if self.tourney_admins is None:
            return acc is not None
        if acc is not None and bytes(acc) not in self.tourney_admin_ids and getattr(self, "tadmin_pending", None):
            self.resolve_tadmins(self.tadmin_pending)    # (a name not made yet when the lobby started: once it exists)
        return acc is not None and bytes(acc) in self.tourney_admin_ids

    def resolve_tadmins(self, names=None):
        """--tournament-admins: account ids (32 hex digits) or names; a name is turned into its account's id now (the
        exact name as it is today); one not found is said, and is no organizer"""
        if names is None:
            self.tourney_admin_ids = set()
        self.tadmin_pending = []
        for x in (self.tourney_admins or ()) if names is None else list(names):
            if re.fullmatch(r"[0-9a-f]{32}", x):
                self.tourney_admin_ids.add(bytes.fromhex(x))
                continue
            row = self.ladder.db.execute("SELECT id, name FROM players WHERE name = ?", (x,)).fetchone() if self.ladder is not None else None
            if row is None:
                self.tadmin_pending.append(x)
                if names is None:
                    self.say("tournaments: organizer %r: no account with that name yet" % x)
            else:
                self.tourney_admin_ids.add(bytes(row[0]))
                self.say("tournaments: organizer %s = account %s" % (row[1], bytes(row[0]).hex()))

    def web_call(self, fn, timeout=5.0):
        """from an HTTP thread: run fn(now) on the lobby's thread (the main loop drains web_q), and return its result"""
        box, ev = {}, threading.Event()
        self.web_q.put((fn, ev, box))
        if not ev.wait(timeout):
            raise tournament_mod.Error("the lobby is busy: try again")
        if "e" in box:
            raise box["e"]
        return box.get("r")

    def web_drain(self, now):
        while True:
            try:
                fn, ev, box = self.web_q.get_nowait()
            except queue.Empty:
                return
            try:
                box["r"] = fn(now)
            except Exception as e:
                box["e"] = e if isinstance(e, tournament_mod.Error) else tournament_mod.Error("error: %r" % (e,))
            ev.set()

    def web_nonce(self, now):
        """a one-use challenge for the login (valid 2 minutes)"""
        self.web_nonces = {n: t for n, t in getattr(self, "web_nonces", {}).items() if t > now}
        if len(self.web_nonces) >= 5000:               # (2026-12-05, security: never without end; the oldest go)
            for k in sorted(self.web_nonces, key=self.web_nonces.get)[:2500]:
                del self.web_nonces[k]
        n = secrets.token_hex(16)
        self.web_nonces[n] = now + 120.0
        return {"nonce": n}

    def web_login(self, a, now):
        """the page decodes the account code (F1 > Online > Account code) itself and sends only the account id and
        HMAC-SHA256(key, nonce): the code never travels (the page may be plain HTTP). -> a login token, or Error"""
        nonce = str(a.get("nonce", ""))
        if getattr(self, "web_nonces", {}).pop(nonce, 0) < now:
            raise tournament_mod.Error("the login took too long: try again")
        try:
            pid, proof = bytes.fromhex(str(a.get("id", ""))), bytes.fromhex(str(a.get("proof", "")))
        except ValueError:
            pid = proof = b""
        if len(pid) != 16 or len(proof) != 32:
            raise tournament_mod.Error("that is not an account code (F1 > Online > Account code > Copy)")
        if self.ladder is None:
            raise tournament_mod.Error("this lobby has no accounts")
        got = self.ladder.resolve(pid)                 # (2026-12-01) an account's own id or an alias of it (a reinstalled game)
        if got is None or not hmac.compare_digest(hmac.new(got[1], nonce.encode(), hashlib.sha256).digest(), proof):
            raise tournament_mod.Error("no account with that code on this lobby")
        pid = got[0]
        row = self.ladder.db.execute("SELECT key, name, banned FROM players WHERE id = ?", (pid,)).fetchone()
        if row[2]:
            raise tournament_mod.Error("that account is banned")
        for tok, v in list(self.web_tokens.items()):
            if v[2] < now:
                del self.web_tokens[tok]
        tok = secrets.token_hex(16)
        self.web_tokens[tok] = (pid.hex(), row[1], now + self.WEB_LOGIN_FOR)
        self.say("web: %s logged in as organizer" % row[1])
        if self.is_tadmin(pid) and self.tourney_admins is not None:          # (2026-12-05) an organizer's login: 2 h
            self.web_tokens[tok] = (pid.hex(), row[1], now + self.WEB_ADMIN_FOR)
        return {"token": tok, "name": row[1], "admin": self.is_tadmin(pid)}

    def web_ladder_login(self, a, now):
        """(2026-12-01) the ladder's admin panel: the page signs the nonce with the admin key (--ladder-admin-key; the key
        never travels): {"nonce", "proof": HMAC-SHA256(key, nonce)} -> {"token"}"""
        nonce = str(a.get("nonce", ""))
        if getattr(self, "web_nonces", {}).pop(nonce, 0) < now:
            raise tournament_mod.Error("the login took too long: try again")
        try:
            proof = bytes.fromhex(str(a.get("proof", "")))
        except ValueError:
            proof = b""
        if not self.ladder_admin_key or not hmac.compare_digest(hmac.new(self.ladder_admin_key, nonce.encode(), hashlib.sha256).digest(), proof):
            raise tournament_mod.Error("wrong admin key")
        self.ladder_admin_tokens = {t: u for t, u in self.ladder_admin_tokens.items() if u > now}
        tok = secrets.token_hex(16)
        self.ladder_admin_tokens[tok] = now + self.WEB_ADMIN_FOR      # (2026-12-05: the admin's login lasts 2 h)
        self.say("web: ladder admin logged in")
        return {"token": tok}

    def web_ladder(self, token, action, a, now):
        """(2026-12-01) the ladder's admin panel (/ladder), after web_ladder_login. reviews: the games waiting for the
        admin (and the latest not counted); approve / void {"id"}: count a game in review / take one back; merge {"keep",
        "other"}: other's account joins keep's; ban / unban / rename. -> a document, or Error"""
        if self.ladder is None:
            raise tournament_mod.Error("this lobby has no ladder")
        if self.ladder_admin_tokens.get(token or "", 0) < now:
            raise tournament_mod.Error("log in again (admin key)")
        name = "admin"
        if action == "reviews":
            return {"ok": True, "games": self.ladder.reviews(), "accounts": [r[0] for r in self.ladder.accounts()], "muted": sorted(self.chat_muted_names())}
        if action in ("approve", "void"):
            why = (self.ladder.approve if action == "approve" else self.ladder.void)(int(a["id"]))
        elif action == "merge":
            why = self.ladder.merge_names(str(a.get("keep", "")), str(a.get("other", "")))
        elif action in ("ban", "unban"):
            why = self.ladder.ban(str(a.get("name", "")), action == "ban")
        elif action in ("mute", "unmute"):              # 3.4: the Ranked Room's chat
            why = self.chat_mute(str(a.get("name", "")), action == "mute")
        elif action == "rename":
            why = self.ladder.rename(str(a.get("old", "")), str(a.get("new", "")))
        else:
            raise tournament_mod.Error("unknown action")
        if why:
            raise tournament_mod.Error(why)
        self.say("web: ladder admin %s: %s %s" % (name, action, json.dumps(a)[:120]))
        return {"ok": True}

    def web_who(self, token, now):
        v = self.web_tokens.get(token or "")
        if v is None or v[2] < now:
            raise tournament_mod.Error("log in again (paste your account code)")
        if self.ladder is not None:                   # (2026-12-05) a banned account's logins end at once
            row = self.ladder.db.execute("SELECT banned FROM players WHERE id = ?", (bytes.fromhex(v[0]),)).fetchone()
            if row is None or row[0]:
                self.web_tokens.pop(token, None)
                raise tournament_mod.Error("log in again (paste your account code)")
        return v

    def web_logout(self, token):
        """(2026-12-05) /api/logout: that login ends now"""
        self.web_tokens.pop(token or "", None)
        self.ladder_admin_tokens.pop(token or "", None)
        return {"ok": True}

    def web_stream(self, token, action, a, now):
        """(2026-12-04) a player's stream settings on /live (logged in with its account code): me (the settings, made the
        first time), key (a new secret), youtube {"channel", "title"} (already checked by the HTTP thread; "" removes it)"""
        if self.ladder is None:
            raise tournament_mod.Error("this lobby has no accounts")
        pid_hex, name, _ = self.web_who(token, now)
        pid = bytes.fromhex(pid_hex)
        if action == "youtube":
            self.ladder.set_youtube(pid, a.get("channel") or None, a.get("title") or "")
            self.say("live: %s %s" % (name, "links YouTube channel %s" % a["channel"] if a.get("channel") else "removes its YouTube channel"))
        info = self.ladder.stream_info(pid, new_key=action == "key")
        if info is None:
            raise tournament_mod.Error("log in again (paste your account code)")
        if action == "key":
            self.say("live: %s takes a new stream key" % name)
        info["name"] = name
        return info

    def web_ads(self, token, action, a, now):
        """(2026-12-08, owner: "the banner reusable for other announcements") the main menu's banners from the web page:
        list (anyone logged in), save / delete (the lobby's organizers)"""
        if getattr(self, "ads", None) is None:
            raise tournament_mod.Error("this lobby has no announcements")
        pid, name, _ = self.web_who(token, now)
        if action == "list":
            out = self.ads.all()
            for ad in out:
                ad["live"] = tournament_mod.ad_live(ad, time.time())
            return {"ads": out, "auto": [ad for ad in (tournament_mod.tourney_ad(t) for t in self.tourneys.all.values()) if ad]}
        if not self.is_tadmin(bytes.fromhex(pid)):
            raise tournament_mod.Error("only the lobby's organizers make announcements")
        if action == "save":
            ad = self.ads.save(a, a.get("id") or None)
            self.say("announcement %d \"%s\" saved by %s (web)" % (ad["id"], ad["title"], name))
            return {"ok": True, "id": ad["id"]}
        if action == "delete":
            self.ads.delete(int(a["id"]))
            self.say("announcement %s deleted by %s (web)" % (a["id"], name))
            return {"ok": True}
        raise tournament_mod.Error("unknown action")

    def web_action(self, token, tid, action, a, now):
        """an organizer's action from the web page; returns {"ok": True} or raises Error (its text is shown)"""
        if self.tourneys is None:
            raise tournament_mod.Error("this lobby has no tournaments")
        pid, name, _ = self.web_who(token, now)
        if action == "me":
            return {"name": name, "admin": self.is_tadmin(bytes.fromhex(pid))}
        if action == "create":
            if not self.is_tadmin(bytes.fromhex(pid)):
                raise tournament_mod.Error("only the lobby's organizers can make tournaments here")
            game = next((x for x in self.by_at.values() if x.ladder_id is not None and x.ladder_id.hex() == pid), None)
            if game is None:
                raise tournament_mod.Error("open your game (connected to this server) first: the tournament is made for its version")
            rules = {"bo": int(a.get("bo", 3)), "bo_top8": int(a.get("bo_top8", 5)), "bo_finals": int(a.get("bo_finals", 5)),      # (2.6: the owner's rules by default)
                     "bans": int(a.get("bans", 3)), "stocks": int(a.get("stocks", 3)), "checkin": bool(a.get("checkin", True)),
                     "rated": bool(a.get("rated", True)), "noshow": max(0, int(a.get("noshow", 300))),
                     "noshow_first": max(0, int(a.get("noshow_first", 900))),
                     "turn_for": max(0, int(a.get("turn_for", 60))),
                     "part": [game.part[0].decode("ascii", "replace"), game.part[1]], "organizer_name": name}
            if any(rules[k] not in (1, 3, 5, 7) for k in ("bo", "bo_top8", "bo_finals")):
                raise tournament_mod.Error("a set is a best of 1, 3, 5 or 7")
            if not 0 <= rules["bans"] <= 4 or not 1 <= rules["stocks"] <= 5:
                raise tournament_mod.Error("0 to 4 bans, 1 to 5 stocks")
            tname = " ".join(str(a.get("name", "")).split())[:40] or "%s's tournament" % name
            if a.get("start_at"):                         # (2026-12-05) a start time: checked before the tournament is made
                at = int(a["start_at"])
                if not time.time() + 60 < at < time.time() + 90 * 86400:
                    raise tournament_mod.Error("the start time must be in the next 90 days")
                rules["start_at"] = at
            rules["prizes"] = tournament_mod.prizes_of(a.get("prizes"))      # (2026-12-08) rating points of the top 3
            if a.get("announce") is False:                # (2026-12-08) no banner in the games
                rules["no_ad"] = True
            t = self.tourneys.create(tname, pid, rules)
            self.say("tournament %d \"%s\" made by %s (web)%s" % (t.id, tname, name, time.strftime(", starts %Y-%m-%d %H:%M UTC", time.gmtime(rules["start_at"])) if rules.get("start_at") else ""))
            self.t_changed(t, now)
            return {"ok": True, "id": t.id}
        t = self.tourneys.get(int(tid))
        if t is None:
            raise tournament_mod.Error("no such tournament (or it is over)")
        if action in ("decide", "hold") and t.is_staff(pid) and pid != t.organizer:      # 2.9: a mod decides disputes and holds sets
            if action == "decide":
                t.decide(int(a["set"]), int(a["side"]))
            else:
                t.hold(int(a["set"]))
            self.say("tournament %d: set %s: the mod %s %s (web)" % (t.id, a.get("set"), name, action))
            self.t_changed(t, now)
            return {"ok": True}
        if pid != t.organizer:
            raise tournament_mod.Error("only the organizer (%s) can do that" % t.rules.get("organizer_name", "?"))
        if action == "mods":                          # 2.9: the mods, by account name ("A, B"; empty: none)
            want = [x.strip() for x in str(a.get("names", "")).split(",") if x.strip()][:8]
            found = [self.t_account(x) for x in want]
            for mid in list(t.rules.get("mods", [])):
                if mid not in [f[0] for f in found]:
                    t.set_mod(mid, "", False)
            for mid, mname in found:
                t.set_mod(mid, mname, True)
            self.say("tournament %d: mods: %s (web)" % (t.id, ", ".join(f[1] for f in found) or "none"))
        elif action == "open_checkin":
            t.open_checkin()
        elif action == "start":
            t.start()
            self.say("tournament %d: started with %d players (web)" % (t.id, len(t.entrants)))
        elif action == "cancel":
            t.cancel()
        elif action == "seed_mode":
            t.set_seed_mode(str(a.get("mode", "")))
        elif action == "move":
            t.move(int(a["i"]), int(a["j"]))
        elif action == "dq":
            t.dq(int(a["i"]))
        elif action == "check_in":                # (the organizer checks a player in by hand)
            i = int(a["i"])
            if not 0 <= i < len(t.entrants):
                raise tournament_mod.Error("no such player")
            t.check_in(t.entrants[i]["pid"])
        elif action == "result":
            w = int(a["winner"])
            t.override(int(a["set"]), None if w < 0 else w)
        elif action == "noshow":
            t.set_noshow(int(a.get("minutes", 5)))
            if a.get("first") is not None:                # (2026-12-05) the first set's time too
                f = int(a["first"])
                if not 0 <= f <= 120:
                    raise tournament_mod.Error("0 to 120 minutes")
                t.rules["noshow_first"] = f * 60
                t.changed()
        elif action == "schedule":                        # (2026-12-05) the start time (0: none)
            t.set_start(int(a.get("start_at") or 0))
        elif action == "prizes":                          # (2026-12-08) the prizes (rating points of the top 3), its banner on / off
            if t.state in ("done", "cancelled"):
                raise tournament_mod.Error("the tournament is over")
            if "prizes" in a:
                t.rules["prizes"] = tournament_mod.prizes_of(a.get("prizes"))
            if "announce" in a:
                t.rules["no_ad"] = not a.get("announce")
            t.changed()
        elif action == "decide":                  # 2.6: a set's current game: side 0 / 1 wins it, -1 played again
            t.decide(int(a["set"]), int(a["side"]))
        elif action == "hold":
            t.hold(int(a["set"]))
        elif action == "feature":
            t.feature(int(a["set"]), str(a.get("code", "")))
        else:
            raise tournament_mod.Error("unknown action")
        self.t_changed(t, now)
        return {"ok": True}


class Lobby(TourneyMixin):
    def __init__(self, sock, verbose, search_for=SEARCH_FOR, match_for=MATCH_FOR, ladder=None, arena_streak=3, tourney_admins=None):
        self.sock, self.verbose, self.ladder = sock, verbose, ladder
        self.tourneys = tournament_mod.Store(ladder.db) if ladder is not None and tournament_mod is not None else None
        # (2026-12-08, owner) the main menu's banners (tournament.py Announcements; "an" lines of TOURNEY_STATE)
        self.ads = tournament_mod.Announcements(ladder.db) if self.tourneys is not None else None
        self.media_dir = ""           # (2026-12-08) pictures the game fetches at launch (main: --media-dir)
        self.icons_dir = ""           # (2026-11-03) the tournament pages' fighter icons (main: --icons-dir)
        self.tourney_admins = {x.lower() for x in tourney_admins} if tourney_admins else None   # (None: any account may organize)
        self.tourney_admin_ids = set()                # (2026-12-05) their account ids: resolve_tadmins
        self.ladder_admin_key = b""  # (2026-12-01) --ladder-admin-key: the key of the ladder's admin panel on /ladder (none: no panel)
        self.ladder_admin_tokens = {}   # token -> until
        self.t_reports = {}       # match seed -> {"at", "tid", "sid", "by": {side: report}}
        self.t_counted = set()    # match seeds already counted (both games send their RESULT)
        self.t_play_at = {}       # 2.6: (tournament, set, game) -> since when it is "playing" (no result at all: T_PLAY_FOR)
        self.rb_match = {}        # 3.2: RB_GROUP key -> (a fighter's MATCH as sent, build part, when): for late watchers
        self.t_go_at = {}         # 2.9: (tournament, set, game) -> since when both players are ready (the watchers' wait)
        self.t_go_open = set()    # 2.9: those whose wait is over (their players were told "go 1")
        self.lq = {}              # (2026-11-03) the ladder queue: client -> when it began waiting (monotonic)
        self.open_arenas = {}     # (2026-12-01) gid -> {"code", "members", "most", "ip", "since", "seen"}: ARENA_INFO
        self.lq_last = {}         # account id hex -> its last ladder set's result (the game shows it a few minutes)
        self.lq_gone = {}         # (ladder match id, entrant) -> since when its game is gone (lq_guard)
        self.web_q = queue.Queue()   # (2026-11-02) the web page's organizer actions, done on the lobby's own thread
        self.web_tokens = {}      # token -> (account id hex, name, until): an organizer logged in on the web page
        self.join_limit = Bucket(rate=1 / 3.0, burst=20)    # (2026-12-05, security) new games per address
        self.live = None          # (2026-12-04) live.Watcher: who streams now (main starts it with the ladder)
        self.arenas = {}          # 1.6: part (build, code) -> Arena
        self.halls = {}           # 1.9: (part, code) -> Hall
        self.halls_on = True      # (--no-halls: HALL is not answered, as an older lobby)
        self.arena_streak = arena_streak
        self.search_for, self.match_for = search_for, match_for
        self.relay_secret = None  # (2026-11-05) --relay-secret: the key a relay near the players signs its RELAY_HB with
        self.relay = None         # its last RELAY_HB: {"ip", "port", "lan_ip", "lan_port", "seen"} (monotonic)
        self.by_at, self.by_ip, self.rooms = {}, {}, {}
        self.next_ip = SUBNET + 2
        self.score = {}           # 1.8: player key -> [wins, losses, time of its last match, the room (arena key) it counts in]
        self.score_seeds = {}     # 1.8: match seeds already counted (both games send their RESULT)
        self.stats = {"relayed game datagrams": 0, "ldn messages": 0, "dropped": 0}

    def say(self, *what):
        print(time.strftime("%H:%M:%S"), *what, flush=True)

    def log(self, *what):
        if self.verbose:
            self.say(*what)

    def send(self, data, at):
        try:
            self.sock.sendto(data, at)
        except OSError:
            pass

    # ---- who is where
    def members(self, room):
        out = [room.owner]
        for ip in room.nodes:
            c = self.by_ip.get(ip)
            if c is not None and c.claim == room.session:
                out.append(c)
        return out

    def room_of(self, c):
        if c.room is not None:
            return c.room
        r = self.rooms.get(c.claim) if c.claim else None
        return r if r is not None and c.ip in r.nodes else None

    def new_ip(self):
        for _ in range(0x10000):
            ip = self.next_ip
            self.next_ip = SUBNET + 2 if ip >= SUBNET + 0xFFFE else ip + 1
            if ip & 0xFF not in (0, 255) and ip not in self.by_ip:
                return ip
        return None

    def close_room(self, room, why):
        gone = hdr(DATA) + struct.pack(">IIHH", room.owner.ip, BROADCASTS[0], LDN_PORT, LDN_PORT) + bytes((ord("L"), M_GONE, 0, 0)) + room.session
        for m in self.members(room):
            if m is not room.owner:
                self.send(gone, m.at)
                m.claim = None
                self.send_peers(m)
        self.rooms.pop(room.session, None)
        if room.owner.room is room:
            room.owner.room = None
            self.send_peers(room.owner)
        self.say("room of %s closed (%s)" % (room.owner.name, why))

    def drop(self, c, why):
        self.hall_leave(c, why)
        self.arena_leave(c, why)
        self.lq_leave(c, why)
        if c.match is not None:
            other = c.match.other(c)
            c.match = None
            self.match_end(other, MS_PEER_LEFT, "%s left the lobby" % c.name)
        c.search_since = None
        if c.room is not None:
            self.close_room(c.room, "host left")
        if c.claim:
            r = self.rooms.get(c.claim)
            if r is not None and c.ip in r.nodes:   # tell its host at once
                self.send(hdr(DATA) + struct.pack(">IIHH", c.ip, r.owner.ip, LDN_PORT, LDN_PORT) + bytes((ord("L"), M_LEAVE, 0, 0)) + r.session, r.owner.at)
        if self.ladder is not None and c.ladder_id is not None:     # (2026-12-01) its unreported games are settled now
            for seed, out in self.ladder.gone(c.ladder_id):
                self.rate_told(seed, out)
        self.by_at.pop(c.at, None)
        self.by_ip.pop(c.ip, None)
        if c.t_watch is not None:                   # 2.7: the set's fighters wait for one watcher less
            w, c.t_watch = c.t_watch, None
            self.t_tell_set(w, time.monotonic())
        self.say("%s (%s) left: %s" % (c.name, vip_text(c.ip), why))

    # ---- direct paths: each member of a room learns the others' addresses and a pair secret
    def send_peers(self, c):
        room = self.room_of(c)
        entries = []
        if room is not None and c.direct:
            for m in self.members(room):
                if m is c or not m.direct:
                    continue
                pair = frozenset((c.ip, m.ip))
                secret = room.secrets.setdefault(pair, secrets.randbits(64) | 1)
                pub_ip = struct.unpack(">I", socket.inet_aton(m.at[0]))[0]
                entries.append(struct.pack(">I32sIHIHQ", m.ip, m.name.encode()[:NAME_LEN], pub_ip, m.at[1], m.lan[0], m.lan[1], secret))
        body = b"".join(entries)
        if body == c.peers_sent:
            return
        c.peers_sent = body
        c.peers_version += 1
        self.send(hdr(PEERS) + struct.pack(">IB", c.peers_version, len(entries)) + body, c.at)
        if entries:
            self.log("%s introduced to %d player(s) of its room" % (c.name, len(entries)))

    def room_changed(self, room):
        for m in self.members(room):
            self.send_peers(m)

    # ---- packets
    def packet(self, p, at, now):
        if len(p) < 4 or p[:2] != b"SU" or p[2] != PROTO:
            return
        kind = p[3]
        if kind == ROOM_LEFT and at[0] == "127.0.0.1" and len(p) >= 12:
            return self.score_room_left(struct.unpack_from(">I", p, 4)[0], socket.inet_ntoa(p[8:12]), now)
        if kind == ARENA_INFO and at[0] == "127.0.0.1" and len(p) >= 22:
            return self.on_arena_info(p, now)
        if kind == RELAY_HB:
            return self.on_relay_hb(p, at, now)
        c = self.by_at.get(at)
        if kind == JOIN:
            return self.on_join(p, at, c, now)
        if c is None:
            return
        c.seen = now
        if kind == PING and len(p) >= 21 and struct.unpack_from(">Q", p, 4)[0] == c.cookie and getattr(c, "ld_pending", None):
            nonce, ld = c.ld_pending                  # (2026-12-05) its address answered: now the new account, and its WELCOME
            c.ld_pending = None
            self.send(hdr(WELCOME) + nonce + struct.pack(">IQ", c.ip, c.cookie) + self.ladder_join(c, nonce, ld), c.at)
        if kind == PING and len(p) >= 21 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            same = [x for x in self.by_at.values() if x.part == c.part]
            rooms = [r for r in self.rooms.values() if r.owner.part == c.part]
            searching = sum(1 for x in same if x.search_since is not None)
            code = sum(1 for x in self.by_at.values() if x.part[1] == c.part[1])
            self.send(hdr(PONG) + p[12:20] + struct.pack(">HHHH", len(same), len(rooms), searching, code) + self.open_arenas_block(c, now), at)   # (O2: the last two; 2.0: OA)
            self.room_score_send(c, now)
        elif kind == LEAVE and len(p) >= 12 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            self.drop(c, "left")
        elif kind == LIST and len(p) >= 16 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            self.on_list(c, p[12:16], now, len(p) >= 17 and p[16] & 1)
        elif kind == ROOMS and len(p) >= 16 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            self.on_rooms(c, p[12:16], now)
        elif kind == MATCH and len(p) >= 17 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            self.on_match(c, p[12], struct.unpack_from(">I", p, 13)[0], now,
                          struct.unpack_from(">Q", p, 17)[0] if len(p) >= 25 else 0)
        elif kind == RB and 16 < len(p) <= 1500 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            # online rollback message: to one player of the same lobby code (destination 0 = all others, only with a private code)
            # (1.4) on the public code only to its matched rollback opponent or a player of its Local Wireless room
            dst = struct.unpack_from(">I", p, 12)[0]
            if dst == 0 and c.part[1] == "public":
                return
            if dst and c.part[1] == "public" and dst != c.rb_peer:
                room = self.room_of(c)
                if room is None or dst not in [m.ip for m in self.members(room)]:
                    self.stats["dropped"] += 1
                    return
            if dst and dst in self.by_ip:
                c.rb_at, c.rb_to = now, dst      # (fighting: only messages that reach its opponent; a game keeps sending after a fight)
            out = hdr(RB) + struct.pack(">I", c.ip) + p[16:]
            for x in list(self.by_at.values()):
                if x is not c and x.part == c.part and (dst == 0 or x.ip == dst):
                    self.send(out, x.at)
            m = c.match
            if dst and m is not None and c.kind == KIND_ROLLBACK and m.other(c).ip == dst:
                m.rb_seen.add(c.ip)
                if len(m.rb_seen) == 2:
                    h, g = m.host, m.guest
                    self.hall_playing(h, g, now)
                    self.arena_playing(h, g, now)
                    self.t_playing(h, g, now)
                    self.score_send(h, g, now, touch=True)
                    self.match_end(h, MS_TOGETHER, "playing a rollback match with %s" % g.name)
                    self.match_end(g, MS_TOGETHER, "playing a rollback match with %s" % h.name)
        elif kind == RB_GROUP and 20 <= len(p) <= 1500 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            # (1.7, 2026-11-02) a Battle Arena's spectators: the sender joins the group of the key (0 = leaves it) and the message
            # goes to every other player of the same build and lobby code in the same group (fighters <-> spectators)
            key = struct.unpack_from(">Q", p, 12)[0]
            if (key or None) != c.rb_group:
                self.say("arena group: %s %s" % (c.name, "joins the group of arena %u" % key if key else "leaves its arena group"))
            joined = (key or None) != c.rb_group
            c.rb_group = key or None
            if joined and getattr(c, "hall", None) is not None:   # 2.3: a line's spectator came (the hall screens show it)
                ln = c.hall.line_of(c) if key else None
                if ln is not None and ln.playing and ln.gid == key and c not in ln.watchers and c.hall_back:
                    c.hall_back, c.hall_back_at = False, now      # 3.2: in line to play, it watches the match on from late: its next match waits for it (HALL_BACK_FOR)
                self.hall_changed(c.hall, now)
            if key:
                c.room_gid, c.room_seen = key, now
            if key and len(p) > 20:
                out = hdr(RB_GROUP) + struct.pack(">I", c.ip) + p[20:]
                if p[20] == RBS_MATCH_TYPE:          # 3.2 (2026-12-08, owner: "join a match already on"): its MATCH kept for late watchers
                    if len(self.rb_match) > 400:
                        for k_ in [k_ for k_, v_ in self.rb_match.items() if now - v_[2] > 900]:
                            del self.rb_match[k_]
                    self.rb_match[key] = (out, c.part, now)
                for x in list(self.by_at.values()):
                    if x is not c and x.part == c.part and x.rb_group == key:
                        self.send(out, x.at)
            if key and joined and key in self.rb_match and self.rb_match[key][1] == c.part and now - self.rb_match[key][2] < 900:
                self.send(self.rb_match[key][0], c.at)      # 3.2: a game that joins a match's group late gets its MATCH at once (older fighters send it only at the start)
        elif kind == CRASHED and len(p) >= 13 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            if self.ladder is not None and c.ladder_id is not None and time.time() - self.ladder.crashed.get(c.ladder_id, 0) > 5:
                self.ladder.note_crash(c.ladder_id)
                self.say("ranked: %s's game is ending in an error (%s): its game now is not counted as left"
                         % (c.ladder_why or c.name, "a crash" if p[12] == 1 else "a fight left for a game error" if p[12] == 2 else "kind %d" % p[12]))
        elif kind == LEFT_SEEN and len(p) >= 16 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            gid = struct.unpack_from(">I", p, 12)[0]
            if self.ladder is not None and c.ladder_id is not None and self.ladder.left_seen(c.ladder_id, gid):
                self.say("ranked: %s saw the warning of game %d (lost by leaving)" % (c.ladder_why or c.name, gid))
        elif kind == RESULT and len(p) >= RESULT_LEN and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            # (2026-11-03) ratings change only with a whole set of the ladder queue (or of a rated tournament: t_rate);
            # a casual rollback match (Smash, a Battle Arena) is never ranked. The ack ends the game's resending.
            # (2026-11-08) a ladder set's game: "waiting" until both games' RESULTs agree (t_settle then acks both with the outcome);
            # any other game stays "not ranked". The ack goes out before t_result, which may settle the set and ack too.
            # (2026-12-01) every 1-on-1 rollback game between two accounts is rated by itself (rate_result); the sets of
            # the ladder queue and of tournaments are kept as a record (t_rate)
            act = self.t_active(c)
            if not self.rate_result(c, p, now):
                self.ladder_ack(c, struct.unpack_from(">Q", p, 12)[0], OUT_WAIT if act is not None and act[0].is_ladder() else OUT_UNRANKED)
            self.score_result(c, p, now)
            self.hall_result(c, p, now)
            self.arena_result(c, p, now)
            self.t_result(c, p, now)
        elif kind == TOURNEY and len(p) >= 23 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            self.on_tourney(c, p, now)
        elif kind == ARENA and len(p) >= 13 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            self.on_arena(c, p[12], now)
        elif kind == HALL and self.halls_on and len(p) >= 17 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            self.on_hall(c, p[12], struct.unpack_from(">I", p, 13)[0], p[17:22].rstrip(b"\0").decode("ascii", "replace").upper() if len(p) >= 22 else "", now)
            if len(p) >= 30:                            # 3.4: a game with the chat: the lines it misses
                self.chat_sync(c, *struct.unpack_from(">II", p, 22), now=now)
        elif kind == HALL_CHAT and self.halls_on and len(p) >= 17 and struct.unpack_from(">Q", p, 4)[0] == c.cookie:
            self.on_hall_chat(c, p, now)
        elif kind == DATA and len(p) >= 16:
            self.on_data(c, p, 4, now, ())
        elif kind == BCAST and len(p) >= 5:
            n = p[4]
            skip = set(struct.unpack_from(">%dI" % n, p, 5)) if len(p) >= 5 + 4 * n else set()
            body = 5 + 4 * n
            if len(p) >= body + 12:
                self.on_data(c, hdr(DATA) + p[body:], 4, now, skip)

    def on_join(self, p, at, c, now):
        if len(p) < JOIN_LEN:
            return
        nonce = p[4:12]
        code, name = text(p[12:44]), text(p[44:76]) or "Player"
        build = p[76:116].rstrip(b"\0")
        lan = struct.unpack_from(">IH", p, 116)
        direct = bool(p[122] & 1)
        part = (build, code)
        if c is not None and c.nonce != nonce:
            self.drop(c, "restarted")
            c = None
        fresh = c is None                               # (2026-12-05) this address has not answered a WELCOME yet
        if c is None:
            for other in list(self.by_at.values()):   # the same game from a new port (its router remapped it)?
                if other.nonce == nonce and other.part == part:
                    del self.by_at[other.at]
                    other.at = at
                    self.by_at[at] = c = other
                    break
        if c is None and not at[0].startswith("127.") and not self.join_limit.allow(at[0]):     # (2026-12-05, security) new games per address: a flood of
            return                                             # JOINs can't take every virtual address (or make accounts)
        if c is None:
            ip = self.new_ip()
            if ip is None:
                self.send(hdr(REJECT) + nonce + b"the lobby is full".ljust(64, b"\0"), at)
                return
            c = Client(at, nonce, ip, name, part, lan, direct, now)
            self.by_at[at], self.by_ip[ip] = c, c
            self.say("%s joined (code %r, build %s) as %s from %s:%d, LAN %s:%d, direct %s" % (
                name, code, build.decode("ascii", "replace"), vip_text(ip), at[0], at[1], socket.inet_ntoa(struct.pack(">I", lan[0])), lan[1],
                "yes" if direct else "no"))
        c.seen, c.lan, c.direct = now, lan, direct
        ld = None
        if len(p) > JOIN_LEN + 2 and p[JOIN_LEN:JOIN_LEN + 2] == b"MS":      # O1: the game's mods (an older game sends none)
            c.mods = mods_block(p[JOIN_LEN + 2:])
            o = JOIN_LEN + 2 + len(c.mods) if c.mods is not None else len(p)
            if p[o:o + 3] == b"LD\1":                                       # 1.5: the game's ladder id
                ld = p[o + 3:]
        tail = self.ladder_join(c, nonce, ld, fresh) if ld is not None else b""
        self.send(hdr(WELCOME) + nonce + struct.pack(">IQ", c.ip, c.cookie) + tail, at)

    # ---- 1.5 ladder
    def ladder_join(self, c, nonce, ld, fresh=False):
        """The 'L''D' block of a JOIN: who c is on the ladder. Returns WELCOME's 'L''D' tail. fresh: the game's first
        JOIN from this address: a NEW account waits for its first PING with the cookie (the address is real: a forged
        source never sees the WELCOME), then a second WELCOME says it (2026-12-05, security)"""
        status, why = LD_UNRANKED, "no ladder on this lobby"
        if self.ladder is not None and len(ld) >= 16 + 32 + 1:
            pid, proof, flags = bytes(ld[:16]), bytes(ld[16:48]), ld[48]
            key = invite = None
            end = 49
            if flags & 1 and len(ld) >= 49 + 32 + 1:
                key, n = bytes(ld[49:81]), ld[81]
                invite = text(ld[82:82 + n]) or None
                end = 82 + n
            # (2026-11-09) 'M''C' + the game's PC id[16] (an older game sends none: not checked)
            machine = bytes(ld[end + 2:end + 18]) if ld[end:end + 2] == b"MC" and len(ld) >= end + 18 else None
            # (2026-12-01) the account is the PC: a reinstalled game (a new id) on a PC with an account is that account
            if fresh and key is not None and self.ladder.resolve(pid) is None:
                c.ld_pending = (nonce, ld)
                c.ladder_why = "signing up"
                return b"LD" + bytes((LD_UNRANKED,)) + self.ladder_numbers(c) + b"signing up".ljust(NAME_LEN, b"\0") + self.rank_block(c)
            got, why = self.ladder.identify(pid, c.name, nonce, proof, key, invite, machine, c.at[0])
            if got is None and why == "identity of another PC":
                self.say("ladder: %s uses the identity of another PC (a copied game folder): told to make its own" % c.name)
                status = LD_COPIED
            if status == LD_COPIED:
                pass
            elif got is None and why == "unknown id":
                status = LD_UNKNOWN
            elif got is not None:
                status = LD_RANKED
                if c.ladder_id != got:
                    self.say("ladder: %s is ranked as %s" % (c.name, why))
            elif c.ladder_why != why:
                self.say("ladder: %s is not ranked: %s" % (c.name, why))
            c.ladder_id = got
            if got is not None:
                self.t_rejoin(c, time.monotonic())
        c.ladder_why = why
        return b"LD" + bytes((status,)) + self.ladder_numbers(c) + why.encode("utf-8", "replace")[:NAME_LEN].ljust(NAME_LEN, b"\0") + self.rank_block(c)

    def rank_block(self, c):
        """(2026-12-01) 'R''K' + rank u8 (ladder.py: 0 none, 1 placement, 2..19 Hierro III..Diamante I, 20 Maestro,
        21 Gran Maestro, 22 Leyenda) + the rank the rating alone is worth u8 + counted games this season u8 + games placement needs u8 +
        distinct opponents beaten u8 + distinct wins the next locked rank needs u8 (0 none). An older game stops reading
        before it."""
        st = self.ladder.standing(c.ladder_id) if self.ladder is not None and c.ladder_id is not None else None
        if st is None:
            return b"RK" + bytes(6)
        return b"RK" + bytes((st["rank"], st["rating_rank"], min(st["placed"], 255), ladder_mod.PLACEMENT_GAMES,
                              min(st["beaten"], 255), st["beaten_need"]))

    def rank_of(self, c):
        """c's rank code (0: no account, or no ladder)"""
        return self.ladder.rank_code(c.ladder_id) if self.ladder is not None and c is not None and c.ladder_id is not None else 0

    def ladder_numbers(self, c):
        """rating u16, RD u16, wins u16, losses u16, place u16 of a ranked player (zeros otherwise)"""
        row = self.ladder.player(c.ladder_id) if self.ladder is not None and c.ladder_id is not None else None
        if row is None:
            return bytes(10)
        return struct.pack(">HHHHH", max(0, min(int(round(row[1])), 65535)), min(int(round(row[2])), 65535), min(row[4], 65535),
                           min(row[5], 65535), min(self.ladder.rank(c.ladder_id), 65535))

    def ladder_ack(self, c, seed, outcome, opp=None):
        """RESULT_ACK: seed u64, outcome u8, rating u16, RD u16, wins u16, losses u16, place u16, set score (mine u8, the
        other's u8), then (2026-12-01) the 'R''K' block (rank_block) and, once the game is settled, 'G''M' + rank before
        u8 + rank after u8 + rating change i16 + weight u8 (percent) + why u8 (ladder.py WHY_*) + the opponent's name[32]"""
        mine = theirs = 0
        if self.ladder is not None and c.ladder_id is not None and opp is not None and opp.ladder_id is not None:
            st = self.ladder.open_set_of(c.ladder_id, opp.ladder_id)
            if st is not None:
                mine, theirs = (st[3], st[4]) if st[1] == c.ladder_id else (st[4], st[3])
        tail = b""
        if self.ladder is not None:
            tail = self.rank_block(c)
            g = self.ladder.last.get(c.ladder_id) if c.ladder_id is not None else None
            if g is not None and g["seed"] == seed:
                tail += b"GM" + struct.pack(">BBhBB", g["rank_before"], g["rank"], max(-32768, min(32767, int(round(g["delta"])))),
                                            max(0, min(100, int(round(g["weight"] * 100)))), g["why"]) \
                    + g["opp"].encode("utf-8", "replace")[:NAME_LEN].ljust(NAME_LEN, b"\0")
        self.send(hdr(RESULT_ACK) + struct.pack(">QB", seed, outcome) + self.ladder_numbers(c) + bytes((mine, theirs)) + tail, c.at)

    # ---- (2026-12-01) every 1-on-1 rollback game is rated (ladder.py: Battle Arenas, Smash versus, the queue, tournaments)
    RATE_OUT = {"ok": OUT_OK, "left": OUT_OK, "draw": OUT_DRAW, "disputed": OUT_DISPUTED, "unrated": OUT_UNRANKED, "review": OUT_UNRANKED}

    def ladder_client(self, acc):
        return next((x for x in self.by_at.values() if x.ladder_id == acc), None) if acc is not None else None

    def rate_result(self, c, p, now):
        """RESULT of a rollback match: handed to the ladder (both games' reports agree: the game is rated). Returns True
        when the ladder takes it (c and its opponent have accounts): c is told OUT_WAIT now and both the outcome later."""
        if self.ladder is None or c.ladder_id is None:
            return False
        seed, peer, slot, rule_kind, stock, flags, stage = struct.unpack_from(">QIBBBBI", p, 12)
        opp = self.by_ip.get(peer) or self.by_ip.get(c.rb_peer)
        if opp is None or opp is c or opp.ladder_id is None or opp.ladder_id == c.ladder_id or slot > 1:
            return False
        ch = struct.unpack_from(">QQ", p, 32)
        s0, s1, d0, d1, frames, desyncs = struct.unpack_from(">BBHHII", p, 48)
        r = {"seed": seed, "slot": slot, "stage": stage, "chara": ch, "stocks": (s0, s1), "dmg": (d0, d1), "frames": frames,
             "rule_kind": rule_kind, "stock": stock, "desyncs": desyncs, "flags": flags}
        out = self.ladder.report(c.ladder_id, opp.ladder_id, r, c.at[0])
        if out is None:
            self.ladder_ack(c, seed, OUT_WAIT, opp)
        else:
            self.rate_told(seed, out)
        return True

    def rate_told(self, seed, out):
        """both players of a settled game are told its outcome (RESULT_ACK with the 'G''M' block); the lobby log says it"""
        names = []
        for acc, o in out.items():
            x = self.ladder_client(acc)
            if x is not None:
                self.ladder_ack(x, seed, self.RATE_OUT.get(o["state"], OUT_UNRANKED))
            row = self.ladder.player(acc)
            names.append("%s %+d (%s -> %s)" % (row[0] if row else "?", round(o["delta"]), ladder_mod.rank_name(o["rank_before"]) or "-",
                                                ladder_mod.rank_name(o["rank"]) or "-"))
        if out:
            st = next(iter(out.values()))["state"]
            self.say("ranked: game %016x %s: %s" % (seed, st, ", ".join(names)))

    # ---- 1.8 score
    @staticmethod
    def score_key(c):
        return ("ladder", c.ladder_id) if c.ladder_id is not None else ("name", c.name)

    def score_row(self, c, now, room=None):
        """c's count; room (its match's arena key): another room than the count's starts it again"""
        r = self.score.get(self.score_key(c))
        if r is None or now - r[2] > SCORE_IDLE or (room is not None and r[3] != room):
            if r is not None and (r[0] or r[1]):
                self.say("score: %s starts again at 0-0 (it was %d-%d; %s)" % (c.name, r[0], r[1], "another room" if now - r[2] <= SCORE_IDLE else "an hour without a match"))
            r = self.score[self.score_key(c)] = [0, 0, now, room if room is not None else (r[3] if r is not None else 0)]
        return r

    @staticmethod
    def score_name(c):
        return (c.ladder_why if c.ladder_id is not None and c.ladder_why else c.name).encode("utf-8", "replace")[:NAME_LEN].ljust(NAME_LEN, b"\0")

    # ---- (2026-12-01) the open Battle Arenas (ARENA_INFO from nex_server.py): who waits for a rival now
    def on_arena_info(self, p, now):
        gid, is_open, members, most = struct.unpack_from(">IBBB", p, 4)
        code = p[11:16].rstrip(b"\0").decode("ascii", "replace")
        ip, age = socket.inet_ntoa(p[16:20]), struct.unpack_from(">H", p, 20)[0]
        if not is_open:
            if self.open_arenas.pop(gid, None) is not None:
                self.log("arena %d (%s) closed" % (gid, code or "no code yet"))
            return
        a = self.open_arenas.get(gid)
        if a is None:
            self.log("arena %d open (%s), %d of %d" % (gid, code or "no code yet", members, most))
            a = self.open_arenas[gid] = {"since": now - age}
        a.update(code=code, members=members, most=most, ip=ip, seen=now)

    def arena_host(self, ip):
        """(name, rank code) of the player at ip, from its lobby connection: its ladder name when it is ranked"""
        for x in list(self.by_at.values()):
            if x.at[0] == ip:
                rank = self.ladder.rank_code(x.ladder_id) if self.ladder is not None and x.ladder_id is not None else 0
                return (x.ladder_why if x.ladder_id is not None and x.ladder_why else x.name), rank
        return "Someone", 0

    def open_arena_rows(self, now):
        """the open arenas heard of in the last OPEN_ARENA_FOR s: dicts with the host's name and rank; the ones where the
        host waits alone first, the longest waiting first. Reads only (the HTTP thread calls it too)."""
        rows = []
        for gid, a in list(self.open_arenas.items()):
            if now - a.get("seen", 0) > OPEN_ARENA_FOR:
                continue
            name, rank = self.arena_host(a["ip"])
            rows.append({"gid": gid, "code": a["code"], "members": a["members"], "most": a["most"], "ip": a["ip"],
                         "host": name, "rank": rank, "waited": int(now - a["since"])})
        rows.sort(key=lambda r: (r["members"] != 1, -r["waited"]))
        return rows

    def open_arenas_block(self, c, now):
        for gid in [g for g, a in self.open_arenas.items() if now - a.get("seen", 0) > OPEN_ARENA_FOR]:
            del self.open_arenas[gid]
        rows = self.open_arena_rows(now)
        waiting = [r for r in rows if r["members"] == 1]
        out = b"OA" + struct.pack(">BBB", 1 if c.room_gid else 0, min(len(waiting), 255), min(sum(1 for r in rows if r["members"] >= 2), 255))
        mine = [r for r in waiting if r["ip"] != c.at[0]][:OPEN_ARENAS_SENT]
        out += bytes((len(mine),))
        for r in mine:
            nm = r["host"].encode("utf-8", "replace")[:NAME_LEN]
            out += struct.pack(">I", r["gid"] & 0xFFFFFFFF) + r["code"].encode("ascii", "replace")[:5].ljust(5, b"\0") + \
                struct.pack(">BHB", min(r["rank"], 255), min(r["waited"], 65535), len(nm)) + nm
        return out

    def score_room_left(self, gid, ip, now):
        for x in list(self.by_at.values()):
            r = self.score.get(self.score_key(x))
            if x.at[0] == ip and x.room_gid == gid:
                x.room_gid = 0
            if x.at[0] == ip and r is not None and r[3] == gid:
                if r[0] or r[1]:
                    self.say("score: %s left room %u: starts again at 0-0 (it was %d-%d)" % (x.name, gid, r[0], r[1]))
                r[0] = r[1] = 0

    def room_score_send(self, c, now):
        """(2026-11-22) ROOM_SCORE to c, every 2 s while it is of a Battle Arena: the arena u32, rows u8, then per row
        name[32], wins u16, losses u16, flags u8 (1 = c itself); most wins first. The players of the room: those last
        seen in it (a search with its key, a message to its group) that did not leave it (ROOM_LEFT). An older game
        drops the type."""
        gid = c.room_gid
        if not gid or now - c.room_tx < 2.0:
            return
        if now - c.room_seen > ROOM_SCORE_FOR:
            c.room_gid = 0
            return
        c.room_tx = now
        rows = {}
        for x in self.by_at.values():
            if x.room_gid == gid and x.part == c.part and now - x.room_seen <= ROOM_SCORE_FOR:
                r = self.score.get(self.score_key(x))
                ok = r is not None and r[3] == gid and now - r[2] <= SCORE_IDLE
                k = self.score_key(x)
                if k not in rows or x is c:
                    rows[k] = (x, r[0] if ok else 0, r[1] if ok else 0)
        order = sorted(rows.values(), key=lambda t: (-t[1], t[2], t[0].name.lower()))[:16]
        # (2026-12-01) flags: bit 0 = c itself, bits 1..5 = the player's rank (ladder.py codes; an older game reads bit 0 only)
        body = b"".join(self.score_name(x) + struct.pack(">HHB", min(w, 65535), min(l, 65535), (1 if x is c else 0) | (self.rank_of(x) & 31) << 1)
                        for x, w, l in order)
        # (2026-12-01) then "RT" + a rating u16 per row (0: no rank yet: no account, or still in placement); an older game
        # stops reading after the rows
        body += b"RT" + b"".join(struct.pack(">H", self.rating_of(x)) for x, w, l in order)
        self.send(hdr(ROOM_SCORE) + struct.pack(">IB", gid & 0xFFFFFFFF, len(order)) + body, c.at)

    def rating_of(self, c):
        """(2026-12-01) c's rating for the arena's table, 0 while it has no rank (no account, placement)"""
        if self.rank_of(c) < 2:
            return 0
        row = self.ladder.player(c.ladder_id)
        return max(0, min(65535, int(round(row[1])))) if row else 0

    def score_send(self, a, b, now, touch=False):
        """SCORE to both fighters a and b (b may be None: a alone is told nothing)"""
        if a is None or b is None or a is b:
            return
        ra = self.score_row(a, now, getattr(a, "match_key", 0) if touch else None)
        rb = self.score_row(b, now, getattr(b, "match_key", 0) if touch else None)
        if touch:
            ra[2] = rb[2] = now
        ka, kb = self.rank_of(a), self.rank_of(b)
        for x, o, rx, ro, kx, ko in ((a, b, ra, rb, ka, kb), (b, a, rb, ra, kb, ka)):
            self.send(hdr(SCORE) + struct.pack(">IHHHH", o.ip, min(rx[0], 65535), min(rx[1], 65535), min(ro[0], 65535), min(ro[1], 65535))
                      + self.score_name(x) + self.score_name(o) + bytes((kx, ko)), x.at)     # (2026-12-01) + the two ranks u8

    def score_result(self, c, p, now):
        """RESULT of a rollback match: the winner's win and the loser's loss, once per match"""
        seed, peer, slot, rule_kind, stock, flags = struct.unpack_from(">QIBBBB", p, 12)
        s0, s1, d0, d1 = struct.unpack_from(">BBHH", p, 48)
        # (2026-11-08) every finished match counts its winner, abandoned or not: the stocks left at the end decide it
        # (a match that ends with both still holding stocks is a time-up or a leaver, and the one with more stocks wins)
        if seed in self.score_seeds or slot > 1 or not flags & F_STOCKS_FALLS:
            return
        win = 0 if s0 > s1 else 1 if s1 > s0 else 0 if d0 < d1 else 1 if d1 < d0 else None
        if win is None:
            return
        self.score_seeds[seed] = now
        if len(self.score_seeds) > 4096:
            self.score_seeds.pop(next(iter(self.score_seeds)))
        opp = self.by_ip.get(peer) or self.by_ip.get(c.rb_peer)
        if opp is c:
            opp = None
        winner, loser = (c, opp) if win == slot else (opp, c)
        for x, k in ((winner, 0), (loser, 1)):
            if x is not None:
                r = self.score_row(x, now)
                r[k] += 1
                r[2] = now
        w, l = self.score_row(winner, now) if winner else None, self.score_row(loser, now) if loser else None
        self.say("score: %s beat %s (session: %s, %s)" % (winner.name if winner else "?", loser.name if loser else "?",
                 "%d-%d" % (w[0], w[1]) if w else "-", "%d-%d" % (l[0], l[1]) if l else "-"))
        self.score_send(c, opp, now)

    def on_list(self, c, seq, now, other=False):
        """The game's Rooms List. other (flag 1, a newer game): the rooms of every build of this code, each LISTING ending
        with its host's build[40] (that game refuses to join a room of another build and says why)."""
        def mine(r):
            return r.owner.part == c.part if not other else r.owner.part[1] == c.part[1]
        mhost = c.match.host if c.match is not None and c.match.guest is c else None     # O2: the matched host's room first
        rooms = sorted((r for r in self.rooms.values() if mine(r) and r.owner is not c and now - r.updated <= LISTED_FOR),
                       key=lambda r: (r.owner is not mhost, r.owner.part != c.part, not r.is_open(), -r.info[NI_NODE_COUNT], r.created))[:LIST_MAX]
        for r in rooms:
            self.send(hdr(LISTING) + seq + struct.pack(">I", r.owner.ip) + r.info + (r.owner.part[0][:BUILD_LEN].ljust(BUILD_LEN, b"\0") if other else b""), c.at)
        self.send(hdr(LIST_END) + seq + bytes((len(rooms),)), c.at)
        if rooms:
            self.log("%s scanned: %d room(s)" % (c.name, len(rooms)))

    def on_rooms(self, c, seq, now):
        """The room browser (F1 > Online rooms): every room of this lobby code, any build, joinable ones first."""
        rooms = sorted((r for r in self.rooms.values() if r.owner.part[1] == c.part[1] and now - r.updated <= LISTED_FOR),
                       key=lambda r: (r.owner.part != c.part, not r.is_open(), -r.info[NI_NODE_COUNT], r.created))[:ROOMS_MAX]
        for r in rooms:
            o = r.owner
            flags = (1 if r.is_open() else 0) | (2 if o is c else 0) | (4 if o.mods is not None else 0)
            self.send(hdr(ROOM_INFO) + seq + struct.pack(">IBBB", o.ip, r.info[NI_NODE_COUNT], r.info[NI_NODE_MAX], flags)
                      + o.name.encode("utf-8", "replace")[:NAME_LEN].ljust(NAME_LEN, b"\0") + o.part[0][:BUILD_LEN].ljust(BUILD_LEN, b"\0")
                      + (o.mods or b"\0"), c.at)
        self.send(hdr(ROOMS_END) + seq + bytes((len(rooms),)), c.at)

    def on_data(self, c, p, off, now, skip):
        if len(p) - off - 12 > MAX_DATA + NI_SIZE:
            self.stats["dropped"] += 1
            return
        src, dst, sport, dport = struct.unpack_from(">IIHH", p, off)
        if src != c.ip:
            self.stats["dropped"] += 1
            return
        if sport == LDN_PORT or dport == LDN_PORT:
            return self.on_ldn(c, p, dst, sport, dport, now)
        room = self.room_of(c)
        if room is None:
            self.stats["dropped"] += 1
            return
        members = self.members(room)
        sent = 0
        for m in members:
            if m is c or m.ip in skip:
                continue
            if dst in BROADCASTS or m.ip == dst:
                self.send(p, m.at)
                sent += 1
        self.stats["relayed game datagrams"] += sent
        if not sent and dst not in BROADCASTS:
            self.stats["dropped"] += 1

    def on_ldn(self, c, p, dst, sport, dport, now):
        if sport != LDN_PORT or dport != LDN_PORT or len(p) < 20 or p[16] != ord("L"):
            self.stats["dropped"] += 1
            return
        self.stats["ldn messages"] += 1
        kind, body = p[17], p[20:]
        if dst in BROADCASTS:
            if kind == M_ADVERTISE and len(body) >= NI_SIZE:
                self.on_advertise(c, p, bytes(body[:NI_SIZE]), now)
            elif kind == M_GONE and c.room is not None and body[:16] == c.room.session:
                self.close_room(c.room, "closed by its host")
            return
        b = self.by_ip.get(dst)
        if b is None or b is c or b.part != c.part:
            self.stats["dropped"] += 1
            return
        if kind == M_JOIN:
            if b.room is None or body[:16] != b.room.session:
                self.stats["dropped"] += 1
                return
            if c.room is not None:
                self.close_room(c.room, "its host joins another room")
            c.claim = b.room.session
            self.say("%s asks to join %s's room" % (c.name, b.name))
        elif kind == M_LEAVE:
            if c.claim and b.room is not None and b.room.session == c.claim:
                c.claim = None
                self.send(p, b.at)
                self.send_peers(c)
                return
        self.send(p, b.at)

    def on_advertise(self, c, p, info, now):
        nodes = room_nodes(info, c.ip)
        if nodes is None:
            self.stats["dropped"] += 1
            return
        session = info[NI_SESSION:NI_SESSION + 16]
        room = self.rooms.get(session)
        if room is not None and room.owner is not c:
            self.stats["dropped"] += 1
            return
        if room is None:
            if c.room is not None:
                self.close_room(c.room, "replaced by a new room")
            c.claim = None
            room = c.room = self.rooms[session] = Room(c, session, now)
            self.say("%s opened a room (%d players at most)" % (c.name, info[NI_NODE_MAX]))
        before = self.members(room)
        changed = nodes != room.nodes
        room.info, room.nodes, room.updated = info, nodes, now
        after = self.members(room)
        if changed:
            names = ", ".join(node_name(info, i) or "?" for i in range(8) if info[NI_NODES + NODE_LEN * i + 0xB])
            self.say("room of %s: %d player(s): %s" % (c.name, info[NI_NODE_COUNT], names))
            self.room_changed(room)
            for m in before:
                if m not in after:
                    self.send_peers(m)
        for m in set(before) | set(after):
            if m is not c:
                self.send(p, m.at)
        if c.match is not None and c.match.host is c and c.kind == KIND_ROOM:
            self.match_room(c.match, room, now)

    # ---- O2 matchmaking
    def match_send(self, c, now, state=None):
        """MATCH_STATE to c: search id u32, state u8, role u8, flags u8 (1: the host's room is open), peer address u32,
        peer name[32], players searching u16, players u16 (both of c's build and code), seconds waited u16."""
        m, role, flags, peer, name, sid = c.match, 0, 0, 0, b"", c.search_id or 0
        if state is None and m is None and c.search_since is None and c.final is not None:
            sid, state, role, peer, name = c.final
        elif state is None:
            state = MS_MATCHED if m is not None else MS_SEARCHING if c.search_since is not None else MS_IDLE
        if m is not None:
            o = m.other(c)
            role, peer, name = (ROLE_HOST if m.host is c else ROLE_JOIN), o.ip, o.name.encode("utf-8", "replace")
            r = m.host.room
            if r is not None and r.is_open() and now - r.updated <= LISTED_FOR:
                flags |= 1
        since = m.at if m is not None else c.search_since
        same = [x for x in self.by_at.values() if x.part == c.part]
        out = (hdr(MATCH_STATE) + struct.pack(">IBBBI", sid & 0xFFFFFFFF, state, role, flags, peer) + name[:NAME_LEN].ljust(NAME_LEN, b"\0")
               + struct.pack(">HHH", sum(1 for x in same if x.search_since is not None), len(same),
                             min(int(now - since), 65535) if since is not None else 0))
        if m is not None and c.kind == KIND_ROLLBACK and c.direct and o.direct:
            # (2026-11-03) a rollback match goes player to player, as in the rooms of net_minilobby.c: 'A' + the address the
            # opponent is reached at (u32, u16): where this lobby sees it, or its LAN address when both come from the same
            # public address (the same house). Without it every message of the match went through this server (a friend
            # and the user, both in Mexico: ~156 ms round trip through the VM instead of the direct path).
            if o.at[0] == c.at[0] and o.lan[0]:
                a_ip, a_port = o.lan
            else:
                a_ip, a_port = struct.unpack(">I", socket.inet_aton(o.at[0]))[0], o.at[1]
            out += b"A" + struct.pack(">IH", a_ip, a_port)
        rl = self.relay
        if (m is not None and c.kind == KIND_ROLLBACK and state == MS_MATCHED and rl is not None and self.relay_secret
                and now - rl["seen"] <= RELAY_FOR):
            # (2026-11-05) 'R' + the relay near the players (its LAN address for a game in the relay's own house), the match id
            # and its tag: the games measure the round trips through it and use it when they beat the lobby's (net_relay.c rbr_*)
            if c.at[0] == rl["ip"] and rl["lan_ip"]:
                r_ip, r_port = rl["lan_ip"], rl["lan_port"]
            else:
                r_ip, r_port = struct.unpack(">I", socket.inet_aton(rl["ip"]))[0], rl["port"]
            out += b"R" + struct.pack(">IHQ", r_ip, r_port, m.relay_id) + relay_tag(self.relay_secret, m.relay_id)
        self.send(out, c.at)

    def on_relay_hb(self, p, at, now):
        """RELAY_HB (2026-11-05, ssbu_relay.py): unix time u64, public port u16, LAN address u32, LAN port u16, then the first
        16 bytes of HMAC-SHA256(secret, those 16 bytes). The relay's public address is where it comes from."""
        if not self.relay_secret or len(p) < 36:
            return
        body, tag = p[4:20], p[20:36]
        if not hmac.compare_digest(hmac.new(self.relay_secret, body, hashlib.sha256).digest()[:16], tag):
            self.stats["dropped"] += 1
            return
        ts, port, lan_ip, lan_port = struct.unpack(">QHIH", body)
        if abs(time.time() - ts) > 120:
            return
        new = self.relay is None or (self.relay["ip"], self.relay["port"]) != (at[0], port) or now - self.relay["seen"] > RELAY_FOR
        self.relay = {"ip": at[0], "port": port, "lan_ip": lan_ip, "lan_port": lan_port, "seen": now}
        if new:
            self.say("relay near the players up at %s:%d (LAN %s:%d)" % (at[0], port, socket.inet_ntoa(struct.pack(">I", lan_ip)), lan_port))

    def match_end(self, c, state, why):
        """c's search or match is over (state: MS_TIMEOUT, MS_PEER_LEFT, MS_TOGETHER, MS_EXPIRED)."""
        m = c.match
        role, peer, name = 0, 0, b""
        if m is not None:
            o = m.other(c)
            role, peer, name = (ROLE_HOST if m.host is c else ROLE_JOIN), o.ip, o.name.encode("utf-8", "replace")
        c.match, c.search_since = None, None
        c.final = (c.search_id or 0, state, role, peer, name)
        self.match_send(c, time.monotonic())
        self.say("match: %s: %s" % (c.name, why))

    def on_match(self, c, op, sid, now, key=0):
        """MATCH from a game: op 1 = search (sent again every 2 s while it waits: the answer says how it stands), 0 = cancel,
        2 = (1.4) search for a rollback match (paired only with another op 2 search; no room: the one that waited longer is
        player 1, ROLE_HOST)."""
        if op == 0:
            if c.match is not None:
                other = c.match.other(c)
                c.match = None
                self.match_end(other, MS_PEER_LEFT, "%s cancelled the match" % c.name)
            if c.search_since is not None:
                self.say("match: %s stopped searching" % c.name)
            c.search_since, c.search_id, c.final = None, sid, (sid, MS_IDLE, 0, 0, b"")
            return self.match_send(c, now)
        if op not in (KIND_ROOM, KIND_ROLLBACK):
            return
        if c.search_id == sid and (c.match is not None or c.search_since is not None or c.final is not None):
            return self.match_send(c, now)          # the same search: how it stands (or how it ended)
        if c.match is not None:                     # a new search while matched: the old match is over
            other = c.match.other(c)
            c.match = None
            self.match_end(other, MS_PEER_LEFT, "%s searches again" % c.name)
        c.search_id, c.search_since, c.final, c.kind = sid, now, None, op
        c.match_key = key                           # (2026-11-02) a Battle Arena's match: paired only with the same key
        c.room_gid, c.room_seen = key, now          # (2026-11-22) the room whose table it is sent (no key: none)
        self.say("match: %s searches an opponent%s (build %s)" % (c.name, " for a rollback match" if op == KIND_ROLLBACK else "", c.part[0].decode("ascii", "replace")))
        if getattr(c, "hall", None) is not None:   # 2.3: the hall screens show it ("loading")
            self.hall_changed(c.hall, now)
        waiting = [x for x in self.by_at.values() if x is not c and x.part == c.part and x.search_since is not None and x.match is None and x.kind == op
                   and getattr(x, "match_key", 0) == key]   # (a key: the game's own Online menu, one Battle Arena: its two players only)
        # (2026-11-05) a Battle Arena's search (a key) is paired by its key alone: the lobby's own room queue (F1, 1.6) must
        # not hold it back. A player left in that queue (joined it earlier, never left) was never paired in a Battle Arena,
        # and both fighters fell back to the game's own netcode (no rollback).
        a = self.arenas.get(c.part) if not key else None
        pair = a.pair if a is not None and op == KIND_ROLLBACK else None
        tp = self.t_pairing(c) if op == KIND_ROLLBACK and not key else None      # (a Battle Arena's match: the arena pairs it; a featured set's result still counts)
        busy = self.t_busy(c.part)
        hst = c.hall.station_of(c) if c.hall is not None and op == KIND_ROLLBACK and not key else None
        if hst is not None:
            self.hall_arm(hst, now)
        if not key:                                 # (1.9) nobody is paired with a player seated at another one's station
            waiting = [x for x in waiting if x.hall is None or x.hall.state_of(x) == HP_FREE
                       or (hst is not None and x in hst.players)]
        if tp is not None:                          # 1.7 tournament: only the opponent of its set, once both are ready
            waiting = [x for x in waiting if x is tp[0]] if tp[0] is not None else []
            pair = [tp[0], c] if tp[1] == 1 else [c, tp[0]]
        elif hst is not None and hst.full():        # 1.9 hall: the two of a station meet only each other; its first one is player 1
            waiting = [x for x in waiting if x in hst.players] if self.hall_go(hst, now) else []      # 2.3: once everyone is back and both pressed + (hall_try_pair then)
            pair = list(hst.players)
        elif hst is not None:                       # (alone at a station: it waits for a rival to sit down, not for a search)
            waiting = []
        elif c.hall is not None and not key and c.hall.line_of(c) is not None:      # (2.2: in a station's line: it watches, never paired)
            waiting = []
        elif pair and c in pair:                      # 1.6 arena: a player taking its turn meets only its opponent of the turn
            waiting = [x for x in waiting if x is (pair[1] if c is pair[0] else pair[0])]
        elif a is not None and c in a.members():   # (in the queue: its turn has not come; the box says it searches)
            waiting = []
        elif a is not None:                         # (a player outside the arena never takes one of the arena's)
            waiting = [x for x in waiting if x not in a.members()]
        if tp is None:                              # (nor one of a tournament's)
            waiting = [x for x in waiting if x not in busy]
        if not waiting:
            return self.match_send(c, now)
        o = min(waiting, key=lambda x: x.search_since)

        def hosts_open(x):
            return op == KIND_ROOM and x.room is not None and x.room.is_open()
        host = c if hosts_open(c) and not hosts_open(o) else o   # the one with an open room hosts, else the one that waited longer
        if pair and c in pair:
            host = pair[0]                          # (the arena: the one ahead in the queue, or the winner who stays, is player 1)
        m = Match(host, o if host is c else c, now)
        for x in (c, o):
            x.match, x.search_since = m, None
        if op == KIND_ROLLBACK:
            c.rb_peer, o.rb_peer = o.ip, c.ip
        self.say("match: %s hosts, %s joins%s" % (m.host.name, m.guest.name, " (rollback match)" if op == KIND_ROLLBACK else ""))
        self.match_send(m.host, now)
        self.match_send(m.guest, now)
        if m.host.room is not None and op == KIND_ROOM:
            self.match_room(m, m.host.room, now)

    def match_room(self, m, room, now):
        """(the host advertised its room) both in it: done; the room open: the guest is told once (it polls as well)."""
        if m.guest.ip in room.nodes and m.guest.claim == room.session:
            h, g = m.host, m.guest
            self.match_end(h, MS_TOGETHER, "in a room with %s" % g.name)
            self.match_end(g, MS_TOGETHER, "in %s's room" % h.name)
            return
        if room.is_open() and not m.room_said:
            m.room_said = True
            self.match_send(m.guest, now)
            self.match_send(m.host, now)

    def sweep(self, now):
        for c in list(self.by_at.values()):
            if now - c.seen > CLIENT_TIMEOUT:
                self.drop(c, "silent for %d s" % CLIENT_TIMEOUT)
        for c in list(self.by_at.values()):
            if c.search_since is not None and c.match is None and now - c.search_since > self.search_for:
                self.match_end(c, MS_TIMEOUT, "no opponent in %d s" % self.search_for)
            m = c.match
            if m is not None and m.host is c and now - m.at > self.match_for:
                g = m.guest
                self.match_end(c, MS_EXPIRED, "the match with %s expired" % g.name)
                self.match_end(g, MS_EXPIRED, "the match with %s expired" % c.name)
        for r in list(self.rooms.values()):
            if now - r.updated > ROOM_TIMEOUT:
                self.close_room(r, "no advertisement for %d s" % ROOM_TIMEOUT)
        self.t_sweep(now)
        self.lq_sweep(now)
        self.hall_sweep(now)
        if self.ladder is not None:                  # (2026-12-01) games whose second report never came: left, or disputed
            for seed, out in self.ladder.sweep():
                self.rate_told(seed, out)
        if self.ladder is not None and now - getattr(self, "_left_notice_at", 0.0) >= LEFT_NOTICE_EVERY:
            self._left_notice_at = now                   # (2026-12-09) the leavers' warnings, until their games show them
            for c in list(self.by_at.values()):
                if c.ladder_id is None:
                    continue
                for n in self.ladder.left_notices(c.ladder_id)[:1]:
                    row = self.ladder.player(c.ladder_id)
                    self.send(hdr(LEFT_NOTICE) + struct.pack(">IBhIH", n["gid"] & 0xFFFFFFFF, n["kind"], max(-32768, min(32767, int(round(n["delta"])))),
                                                              int(n["at"]) & 0xFFFFFFFF, max(0, min(65535, int(round(row[1])))) if row else 0)
                              + n["opp"].encode("utf-8", "replace")[:NAME_LEN].ljust(NAME_LEN, b"\0"), c.at)
        for a in list(self.arenas.values()):
            if a.pair and not a.playing and now - a.at > ARENA_TURN_FOR:
                # (a turn not started in time: whoever did not even search is away and leaves the arena; the other keeps its place)
                away = [x for x in a.pair if x.search_since is None and x.match is None]
                if not away or len(away) == 2:
                    for x in away:
                        self.arena_leave(x, "did not start its turn in %d s" % ARENA_TURN_FOR, now)
                    if a.pair:
                        self.arena_end(a, None, "the turn of %s and %s was not started in %d s" % (a.pair[0].name, a.pair[1].name, ARENA_TURN_FOR), now)
                else:
                    self.arena_leave(away[0], "did not start its turn in %d s" % ARENA_TURN_FOR, now)
            elif a.pair and a.playing and now - a.at > ARENA_PLAY_FOR:
                self.arena_end(a, None, "no result of the match of %s and %s in %d s" % (a.pair[0].name, a.pair[1].name, ARENA_PLAY_FOR), now)

    # ---- 1.9 hall
    def hall_send(self, c, now, status=None, code=""):
        """HALL_STATE to c:
            version u32, status u8 (HS_*), code[5]
            its own: state u8 (HP_*), station u8 (0: none), the other player of its station: address u32 + name[32],
                     seconds in that state u16, the player who challenges it: address u32 + name[32] (0: nobody),
                     the player it challenges: address u32 (0: nobody)
            members u8, then each: address u32, name[32], state u8, station u8
            stations u8, then each: number u8, playing u8, player 1 address u32, player 2 address u32 (0: empty),
                                    player 1's wins u16, player 2's wins u16 (at this station, against each other)"""
        def nm(x):
            return (x.name.encode("utf-8", "replace")[:NAME_LEN] if x is not None else b"").ljust(NAME_LEN, b"\0")
        h = c.hall
        if h is None:
            out = hdr(HALL_STATE) + struct.pack(">IB", 0, HS_OUT if status is None else status) + code.encode("ascii", "replace")[:5].ljust(5, b"\0")
            out += bytes((0, 0)) + struct.pack(">I", 0) + nm(None) + struct.pack(">H", 0) + struct.pack(">I", 0) + nm(None) + struct.pack(">I", 0) + bytes((0, 0))
            return self.send(out, c.at)
        st = h.station_of(c)
        opp = next((x for x in st.players if x is not c), None) if st is not None else None
        frm = next((x for x in h.members if x.hall_to is c), None)
        out = hdr(HALL_STATE) + struct.pack(">IB", h.version, HS_IN) + h.code.encode("ascii")[:5].ljust(5, b"\0")
        out += bytes((h.state_of(c), st.n if st is not None else 0)) + struct.pack(">I", opp.ip if opp else 0) + nm(opp)
        out += struct.pack(">H", max(0, min(int(now - st.at), 65535)) if st is not None else 0)
        out += struct.pack(">I", frm.ip if frm else 0) + nm(frm) + struct.pack(">I", c.hall_to.ip if c.hall_to is not None else 0)
        head, out = out, b""
        rows = sorted(h.stations.values(), key=lambda s_: s_.n)
        out += bytes((len(rows),))
        for s_ in rows:
            p1 = s_.players[0] if s_.players else None
            p2 = s_.players[1] if len(s_.players) > 1 else None
            out += bytes((s_.n, 1 if s_.playing else 0)) + struct.pack(">IIHH", p1.ip if p1 else 0, p2.ip if p2 else 0,
                                                                       min(s_.wins.get(p1, 0), 65535), min(s_.wins.get(p2, 0), 65535))
        out += b"RD" + bytes((1 if c.hall_ready else 0, 1 if opp is not None and opp.hall_ready else 0))   # 2.1
        ws = st if st is not None else h.line_of(c)                        # 2.2: its station (or the one it waits for) and the lines
        if ws is None:
            out += b"SP" + struct.pack(">IBBBBB", 0, 255, 0, 0, 0, 0)
        else:
            seat = ws.players.index(c) if c in ws.players else min(2 + ws.queue.index(c), 254)      # 3.1: past seat 7 = fed, not waited for (255 = none)
            both = 1 if self.hall_go(ws, now) else 0     # 2.5: only HALL_GO_AFTER s after both pressed +
            out += b"SP" + struct.pack(">IBBBBB", ws.gid, seat, ws.n, 1 if ws.playing else 0, both, min(len(ws.queue), HALL_WAIT_SEATS))      # 3.1: player 1 waits for these
        lines = [s_ for s_ in rows if s_.queue]
        out += b"QU" + bytes((len(lines),)) + b"".join(bytes((s_.n, min(len(s_.queue), HALL_WAIT_SEATS))) + b"".join(struct.pack(">I", x.ip) for x in s_.queue[:HALL_WAIT_SEATS]) for s_ in lines)      # 3.1: the first 6 (the rest: "WN")
        # 2.3 (2026-12-04, the hall screen's animations): every station: number u8, its players' flags u8 each (bit 0 ready,
        # bit 1 its game is at its match's start: searching / in the match group, bit 2 not back from its last match), its line's
        # flags u8 each (bit 1: at the start, bit 2: not back), then the seconds left to press + u8 (0: no countdown)
        def fl(x, s_):
            # (2026-12-04, owner: "LOADING stays on after they came back") a game waits for its match by itself after the
            # results: that is not loading yet; loading = it pressed +, everyone is back, and its game is on the way (or paired)
            going = x.match is not None or (s_.gid and x.rb_group == s_.gid) or (x.search_since is not None and x.hall_ready and self.hall_gate(s_)
                                                                                and all(y.hall_ready for y in s_.players))
            return (1 if x.hall_ready else 0) | (2 if going and x.hall_back else 0) | (0 if x.hall_back else 4)
        out += b"ST" + bytes((len(rows),))
        for s_ in rows:
            pl = (s_.players + [None, None])[:2]
            left = 0 if s_.ready_since is None else max(1, min(254, int(HALL_READY_FOR - (now - s_.ready_since) + 0.999)))
            out += bytes((s_.n,) + tuple(fl(x, s_) if x is not None else 0 for x in pl) + (min(len(s_.queue), HALL_WAIT_SEATS),) + tuple((2 if (s_.gid and x.rb_group == s_.gid) else 0) | (0 if x.hall_back else 4) for x in s_.queue[:HALL_WAIT_SEATS]) + (left,))
        out += b"NM" + bytes((min(len(h.members), 255),))   # 2.4: the whole count (the list below may hold fewer)
        out += b"CH" + bytes((len(rows),)) + b"".join(bytes((s_.n,)) + struct.pack(">II", *[(x.hall_chara if x is not None else 0) & 0xffffffff
                                                                                          for x in (s_.players + [None, None])[:2]])
                                                       for s_ in rows)      # 2.8: every station's fighters
        wl = [s_ for s_ in rows if s_.watchers]  # 3.0: "WA" + count u8 + count x (station u8, mask u8: bit k = the k-th of its QU line only watches)
        out += b"WA" + bytes((len(wl),)) + b"".join(bytes((s_.n, sum(1 << k for k, x in enumerate(s_.queue[:8]) if x in s_.watchers))) for s_ in wl)
        out += b"WN" + bytes((len(wl),)) + b"".join(bytes((s_.n, min(len(s_.watchers), 255))) for s_ in wl)      # 3.1: every station's watchers, all of them
        # 2.4: the members, the ones that matter to this player first: itself, its rival, its challenges, its station's line,
        # the players at stations, the ones in lines, then the rest in the order they came; as many as fit in one packet
        order, seen = [], set()
        def add(x):
            if x is not None and x in h.members and id(x) not in seen:
                seen.add(id(x)); order.append(x)
        for x in (c, opp, frm, c.hall_to):
            add(x)
        if ws is not None:
            for x in ws.players + ws.queue:
                add(x)
        for s_ in rows:
            for x in s_.players:
                add(x)
        for s_ in rows:
            for x in s_.queue:
                add(x)
        for x in h.members:
            add(x)
        room = max(1, (HALL_STATE_BYTES - len(head) - len(out) - 1) // (4 + NAME_LEN + 2))
        order = order[:min(room, 255)]
        mem = bytes((len(order),)) + b"".join(struct.pack(">I", x.ip) + nm(x) + bytes((h.state_of(x), (h.station_of(x).n if h.station_of(x) else 0)))
                                              for x in order)
        self.send(head + mem + out, c.at)

    def hall_roster_send(self, h, now):
        """2.5: HALL_ROSTER to every member: the whole hall, HALL_ROSTER_PAGE members a packet: page u8, pages u8, members u8,
        n u8, then n x {address u32, name[32], state u8, station u8, rank u8 (ladder.py code, 0 none), rating u16 (0 none)}"""
        h.roster_dirty, h.roster_at = False, now
        rows = []
        for x in h.members:
            rk = self.rank_of(x)
            row = self.ladder.player(x.ladder_id) if self.ladder is not None and x.ladder_id is not None else None
            rating = max(0, min(int(round(row[1])), 65535)) if row is not None else 0
            st = h.station_of(x) or h.line_of(x)
            name = x.name.encode("utf-8", "replace")[:NAME_LEN].ljust(NAME_LEN, b"\0")
            rows.append(struct.pack(">I", x.ip) + name + bytes((h.state_of(x), st.n if st is not None else 0, rk & 255)) + struct.pack(">H", rating))
        pages = max(1, (len(rows) + HALL_ROSTER_PAGE - 1) // HALL_ROSTER_PAGE)
        outs = [hdr(HALL_ROSTER) + bytes((k, pages, min(len(rows), 255), len(rows[k * HALL_ROSTER_PAGE:(k + 1) * HALL_ROSTER_PAGE])))
                + b"".join(rows[k * HALL_ROSTER_PAGE:(k + 1) * HALL_ROSTER_PAGE]) for k in range(pages)]
        for c in h.members:
            for out in outs:
                self.send(out, c.at)

    def hall_changed(self, h, now):
        h.version += 1
        for x in list(h.members):
            self.hall_send(x, now)

    def hall_stand(self, h, c, why):
        """c leaves its station (it stays in the hall); the other one stays seated, alone. No message sent."""
        st = h.station_of(c)
        if st is None:
            return False
        st.players.remove(c)
        c.hall_ready = False
        st.playing, st.at, st.wins, st.last_seed = False, time.monotonic(), {}, None
        st.new_match()
        self.say("hall %s: %s left station %d (%s)" % (h.code, c.name, st.n, why))
        self.hall_line_in(h, st, time.monotonic())
        if not st.players:
            del h.stations[st.n]
        return True

    def hall_unqueue(self, h, c, why):
        """2.2: c out of the line it is in (no message sent). True: it was in one."""
        st = h.line_of(c)
        if st is None:
            return False
        st.queue.remove(c)
        st.watchers.discard(c)
        self.say("hall %s: %s out of the line of station %d (%s)" % (h.code, c.name, st.n, why))
        return True

    def hall_line_in(self, h, st, now):
        """2.2: the first ones in line take the free seats of st"""
        while not st.full() and st.line():
            x = st.line()[0]
            st.queue.remove(x)
            st.players.append(x)
            x.hall_ready, x.hall_to = False, None   # (2.3, owner: everyone presses + for the next match, within HALL_READY_FOR s)
            st.playing, st.at, st.wins, st.last_seed = False, now, {}, None
            self.say("hall %s: %s, first in line, sits at station %d" % (h.code, x.name, st.n))

    def hall_sit(self, h, c, n, now):
        """c at station n (0: the lowest one with a single player, else the lowest number free). False: no seat."""
        if n == 0:
            alone = sorted(s_.n for s_ in h.stations.values() if len(s_.players) == 1 and c not in s_.players)
            n = alone[0] if alone else next((i for i in range(1, HALL_STATIONS + 1) if i not in h.stations), 0)
        if not 1 <= n <= HALL_STATIONS:
            return False
        st = h.stations.get(n)
        if st is not None and (c in st.players or st.full()):
            return c in st.players
        self.hall_unqueue(h, c, "sat down")
        self.hall_stand(h, c, "to another station")
        st = h.stations.get(n)
        if st is None:
            st = h.stations[n] = Station(n, now)
        st.players.append(c)
        c.hall_ready = False
        st.playing, st.at, st.wins, st.last_seed = False, now, {}, None
        self.say("hall %s: %s sits at station %d%s" % (h.code, c.name, n, (" against %s" % st.players[0].name) if st.full() else ""))
        return True

    def hall_leave(self, c, why, now=None):
        h = c.hall
        if h is None:
            return
        now = time.monotonic() if now is None else now
        self.hall_unqueue(h, c, why)
        self.hall_stand(h, c, why)
        for x in h.members:
            if x.hall_to is c:
                x.hall_to = None
        c.hall_to = None
        h.members.remove(c)
        c.hall = None
        if not h.members:
            h.empty_since = now
        self.say("hall %s: %s left (%s); %d in it" % (h.code, c.name, why, len(h.members)))
        self.hall_changed(h, now)
        self.hall_send(c, now)

    def hall_list_send(self, c):
        """2.1: HALL_LIST to c: the open halls of its build and lobby code, the fullest first"""
        if HALL_ONE:
            self.hall_one(c.part, time.monotonic())
        hs = sorted((h for k, h in self.halls.items() if k[0] == c.part and (0 < len(h.members) or h.code == HALL_ONE) and len(h.members) < HALL_MEMBERS),
                    key=lambda h: (-len(h.members), h.made))[:HALL_LIST_MOST]
        out = hdr(HALL_LIST) + bytes((len(hs),))
        for h in hs:
            name = h.owner.encode("utf-8", "replace")[:32]
            playing = sum(1 for st in h.stations.values() if st.playing)
            out += h.code.encode("ascii")[:5].ljust(5, b"\0") + bytes((len(h.members), playing, len(name))) + name
        self.send(out, c.at)

    def hall_one(self, part, now):
        """2.4: THE hall of this build and lobby code (made the first time it is asked for)"""
        h = self.halls.get((part, HALL_ONE))
        if h is None:
            h = self.halls[(part, HALL_ONE)] = Hall(HALL_ONE, part, now)
            h.owner = "Everyone"
            self.say("hall %s: the Custom Room of everyone opened" % HALL_ONE)
        return h

    # ---- 3.4 (2026-12-08, owner: "a chat in the Ranked Room"): see HALL_CHAT at the top of this file
    def chat_packets(self, h, lines):
        """HALL_CHAT_LOG packets (about 1100 bytes at most each) carrying these (number, kind, name, text) lines"""
        outs, cur, n = [], b"", 0
        head = lambda k: hdr(HALL_CHAT_LOG) + struct.pack(">IIB", h.chat_epoch, h.chat_seq, k)
        for seq, kind, name, text in lines:
            nb, tb = name.encode("utf-8")[:NAME_LEN], text.encode("utf-8")[:250]
            e = struct.pack(">IBB", seq, kind, len(nb)) + nb + bytes((len(tb),)) + tb
            if n and len(cur) + len(e) > 1100:
                outs.append(head(n) + cur)
                cur, n = b"", 0
            cur += e
            n += 1
        outs.append(head(n) + cur)
        return outs

    def chat_to(self, c, text):
        """a line to c only (never kept)"""
        if c.hall is not None:
            for out in self.chat_packets(c.hall, [(0, 2, "", text)]):
                self.send(out, c.at)

    def chat_sync(self, c, seen, epoch, now):
        """c's HALL said the last line it has (seen) of the chat whose epoch it knows: the ones after it, if any"""
        c.chat_ok = True
        h = c.hall
        if h is None or (epoch == h.chat_epoch and seen >= h.chat_seq) or now - c.chat_sync_at < 0.9:
            return
        c.chat_sync_at = now
        if epoch != h.chat_epoch:
            seen = 0
        for out in self.chat_packets(h, [x for x in h.chat if x[0] > seen][-CHAT_SEND:]):
            self.send(out, c.at)

    def chat_muted_path(self):
        return os.path.join(os.path.dirname(os.path.abspath(self.ladder.path)) if self.ladder is not None else ".", "chat_muted.json")

    def chat_muted_names(self):
        if getattr(self, "_chat_muted", None) is None:
            try:
                with open(self.chat_muted_path(), encoding="utf-8") as f:
                    self._chat_muted = set(json.load(f))
            except (OSError, ValueError):
                self._chat_muted = set()
        return self._chat_muted

    def chat_mute(self, name, on):
        """-> None, or why not: the admin mutes / unmutes a player in the chat (by its shown name, kept in chat_muted.json)"""
        name = name.strip().lower()
        if not name:
            return "no name"
        m = self.chat_muted_names()
        if on:
            m.add(name)
        else:
            m.discard(name)
        try:
            with open(self.chat_muted_path(), "w", encoding="utf-8") as f:
                json.dump(sorted(m), f)
        except OSError as e:
            return "could not save: %s" % e
        return None

    def on_hall_chat(self, c, p, now):
        h = c.hall
        if h is None or len(p) < 17:
            return
        nonce, ln = struct.unpack_from(">IB", p, 12)
        if nonce in c.chat_nonces:
            return                                      # (the same message again: it is sent 3 times)
        c.chat_nonces.append(nonce)
        c.chat_ok = True
        text = chat_tidy(p[17:17 + ln].decode("utf-8", "replace"))
        if not text:
            return
        name = shown_name(c)
        if name.lower() in self.chat_muted_names():
            self.say("chat %s: %s (muted): %s" % (h.code, name, text))
            return self.chat_to(c, "You are muted in the chat.")
        if now - c.chat_at < CHAT_EVERY:
            return self.chat_to(c, "Too fast: one message every %d seconds." % CHAT_EVERY)
        c.chat_at = now
        clean = chat_filter(text)
        h.chat_seq += 1
        h.chat.append((h.chat_seq, 0, name, clean))
        del h.chat[:-CHAT_KEEP]
        self.say("chat %s: %s: %s%s" % (h.code, name, clean, "  (filtered: %s)" % text if clean != text else ""))
        outs = self.chat_packets(h, h.chat[-3:])
        for x in h.members:
            if x.chat_ok:
                for out in outs:
                    self.send(out, x.at)

    def on_hall(self, c, op, arg, code, now):
        """HALL from a game (see the top of this file)."""
        h = c.hall
        if op == H_LOOK and h is None:
            return self.hall_list_send(c)
        if op == H_LEAVE:
            return self.hall_leave(c, "left the hall", now) if h is not None else self.hall_send(c, now)
        if HALL_ONE and h is None and (op == H_MAKE or (op == H_STAY and code)):
            op, code = H_STAY, HALL_ONE                 # 2.4: every request -> the one hall
            self.hall_one(c.part, now)
        if op == H_MAKE and h is None:
            if sum(1 for k in self.halls if k[0] == c.part) >= HALLS_MOST:
                return self.hall_send(c, now, HS_FULL)
            while True:
                code = "".join(secrets.choice(HALL_CODE) for _ in range(5))
                if (c.part, code) not in self.halls:
                    break
            h = self.halls[(c.part, code)] = Hall(code, c.part, now)
            h.owner = c.name
            self.say("hall %s made by %s" % (code, c.name))
        if op in (H_STAY, H_MAKE) and c.hall is None:
            if op == H_STAY:
                if not code:
                    return self.hall_send(c, now)
                h = self.halls.get((c.part, code))
                if h is None:
                    return self.hall_send(c, now, HS_NONE, code)
                if len(h.members) >= HALL_MEMBERS:
                    return self.hall_send(c, now, HS_FULL, code)
            self.arena_leave(c, "entered a hall", now)   # (the 1.6 queue and a hall would both hold its searches)
            h.members.append(c)
            h.empty_since = None
            c.hall, c.hall_to = h, None
            self.say("hall %s: %s came in (%d in it)" % (h.code, c.name, len(h.members)))
            return self.hall_changed(h, now)
        if h is None:
            return self.hall_send(c, now)
        o = self.by_ip.get(arg) if op in (H_CHALLENGE, H_ACCEPT, H_DECLINE) else None
        if o is not None and (o is c or o.hall is not h):
            o = None
        changed = False
        if op == H_STAY and (arg or 0) != c.hall_chara:  # 2.8: its fighter (shown on its station to everyone)
            c.hall_chara, changed = arg or 0, True
        if op == H_CHALLENGE and o is not None and h.state_of(c) in (HP_FREE, HP_SEATED, HP_QUEUED) and h.state_of(o) in (HP_FREE, HP_SEATED, HP_QUEUED):
            if o.hall_to is c:                      # (each challenged the other: that is a yes)
                op = H_ACCEPT
            elif c.hall_to is not o:
                c.hall_to, c.hall_to_at, changed = o, now, True
                self.say("hall %s: %s challenges %s" % (h.code, c.name, o.name))
        if op == H_ACCEPT and o is not None and o.hall_to is c and h.state_of(c) in (HP_FREE, HP_SEATED, HP_QUEUED) and h.state_of(o) in (HP_FREE, HP_SEATED, HP_QUEUED):
            n = next((i for i in range(1, HALL_STATIONS + 1) if i not in h.stations or
                      (len(h.stations[i].players) == 1 and h.stations[i].players[0] in (c, o))), 0)
            if n:
                o.hall_to = c.hall_to = None
                for x in h.members:                 # (other challenges to either one: gone)
                    if x.hall_to in (c, o):
                        x.hall_to = None
                self.hall_sit(h, o, n, now)         # (the challenger is player 1)
                self.hall_sit(h, c, n, now)
                changed = True
        elif op == H_DECLINE and o is not None and o.hall_to is c:
            o.hall_to, changed = None, True
            self.say("hall %s: %s declined %s" % (h.code, c.name, o.name))
        elif op == H_CANCEL and c.hall_to is not None:
            c.hall_to, changed = None, True
        elif op == H_SIT:
            before = h.station_of(c)
            if self.hall_sit(h, c, arg & 0xff, now) and h.station_of(c) is not before:
                c.hall_to = None
                st = h.station_of(c)
                if st.full():
                    for x in h.members:
                        if x.hall_to in st.players:
                            x.hall_to = None
                changed = True
        elif op == H_STAND:
            changed = self.hall_stand(h, c, "stood up")
        elif op == H_QUEUE:                         # 2.2: in line at a full station (a free seat: sits there)
            st = h.stations.get(arg & 0xff)
            watch = bool(arg & H_AS_WATCHER)        # 3.0: only to watch (an older game never asks)
            if st is not None and c not in st.players and (c not in st.queue or (c in st.watchers) != watch):
                if not st.full() and not watch:
                    changed = self.hall_sit(h, c, st.n, now)
                elif watch and (c in st.watchers or len(st.watchers) < (HALL_WATCH_MANY if arg & H_MANY_WATCHERS else HALL_WATCH_MOST)):
                    if c not in st.queue:
                        self.hall_unqueue(h, c, "to watch another station")
                        self.hall_stand(h, c, "watching station %d" % st.n)
                        c.hall_to = None
                        c.hall_back = True              # (2.3: not in the match on)
                    else:
                        st.queue.remove(c)
                    st.queue.append(c)
                    st.watchers.add(c)
                    self.say("hall %s: %s watches station %d (%d watching)" % (h.code, c.name, st.n, len(st.watchers)))
                    changed = True
                elif not watch and len(st.line()) < HALL_LINE_MOST:
                    if c not in st.queue:
                        self.hall_unqueue(h, c, "to another line")
                        self.hall_stand(h, c, "in line at station %d" % st.n)
                        c.hall_to = None
                        c.hall_back = True              # (2.3: not in the match on)
                    st.to_line(c)
                    self.say("hall %s: %s in line at station %d (place %d)" % (h.code, c.name, st.n, len(st.line())))
                    if not st.full():
                        self.hall_line_in(h, st, now)
                    changed = True
        elif op == H_UNQUEUE:
            changed = self.hall_unqueue(h, c, "left the line")
        elif op == H_BACK:                          # 2.3: its game is back in the hall (its results are over)
            if not c.hall_back:
                c.hall_back, changed = True, True
                st_ = h.station_of(c) or h.line_of(c)
                left = [x.name for x in (list(st_.players) + list(st_.queue)) if not x.hall_back] if st_ is not None else []
                self.say("hall %s: %s is back%s" % (h.code, c.name, (": waiting for " + ", ".join(left)) if left else (": everyone is back" if st_ is not None else "")))
                if st_ is not None and not left:
                    self.hall_try_pair(st_, now)
        elif op == H_NOT_READY and arg == 1 and h.station_of(c) is not None and h.station_of(c).playing and c in h.station_of(c).players:
            st_ = h.station_of(c)                   # 2.5 (2026-12-05, owner: "B cancels the start for both"): the games met but the fight was
            st_.playing, st_.both_at, st_.go_told = False, None, False      # not agreed yet: no match; both press + again
            st_.new_match()                         # (a new match id: the line watches the next one)
            for x in st_.players:
                x.hall_ready = False
            for x in list(st_.players) + list(st_.queue):
                x.hall_back = True
            changed = True
            self.say("hall %s: station %d: %s cancelled the start: both press + again" % (h.code, st_.n, c.name))
        elif op in (H_READY, H_NOT_READY) and h.station_of(c) is not None and (op == H_READY) != c.hall_ready and not (op == H_READY and h.station_of(c).playing):
            c.hall_ready, changed = op == H_READY, True     # (2.5: a + while the station's match is on is late: not taken)
            self.say("hall %s: %s is %sready" % (h.code, c.name, "" if c.hall_ready else "not "))
            self.hall_arm(h.station_of(c), now)             # (2.5: the match starts HALL_GO_AFTER s later, hall_sweep)
        if changed:
            return self.hall_changed(h, now)
        self.hall_send(c, now)

    @staticmethod
    def hall_gate(st):
        """2.3 (2026-12-04, owner: "everyone waits for everyone, some PCs are much slower"): the station's next match starts
        only when the games of its two players and of everyone in its line are back in the hall after the last one"""
        return all(x.hall_back for x in list(st.players) + list(st.queue[:HALL_WAIT_SEATS]))      # 3.1: later watchers are not waited for

    def hall_playing(self, hc, g, now):
        h = hc.hall
        st = h.station_of(hc) if h is not None else None
        if st is not None and st.full() and g in st.players and not st.playing:
            st.playing, st.at = True, now
            for x in st.players:                    # (2.1: the next match is asked for again, by + or the rematch word)
                x.hall_ready = False
            for x in list(st.players) + [q for q in st.queue if q.rb_group == st.gid]:      # 2.3: away (in the match) until their game says it is back
                x.hall_back, x.hall_back_at = False, now
            self.say("hall %s: station %d: %s and %s are playing" % (h.code, st.n, st.players[0].name, st.players[1].name))
            self.hall_changed(h, now)

    def hall_result(self, c, p, now):
        """RESULT of a game of a station's pair: the winner's count goes up; the pair stays seated for the next match."""
        h = c.hall
        st = h.station_of(c) if h is not None else None
        if st is None or not st.full():
            return
        seed, peer, slot, rule_kind, stock, flags = struct.unpack_from(">QIBBBB", p, 12)
        s0, s1, d0, d1 = struct.unpack_from(">BBHH", p, 48)
        other = st.players[1] if c is st.players[0] else st.players[0]
        if seed == st.last_seed or peer != other.ip or slot > 1:
            return
        st.last_seed, st.playing, st.at = seed, False, now
        st.new_match()
        for x in list(st.players) + list(st.queue):  # 2.5 (2026-12-05: a match over 180 s long made everyone "back" at its result,
            if not x.hall_back:                      # and the next one started with a game still on its results): HALL_BACK_FOR counts from the result
                x.hall_back_at = now
        for x in st.players:                        # 2.5: the next match only after both press + again
            x.hall_ready = False
        st.both_at, st.go_told = None, False
        win = 0 if s0 > s1 else 1 if s1 > s0 else 0 if d0 < d1 else 1 if d1 < d0 else None
        if not flags & 2 and win is not None:
            w = c if win == slot else other
            st.wins[w] = st.wins.get(w, 0) + 1
            self.say("hall %s: station %d: %s beat %s (%d-%d)" % (h.code, st.n, w.name, (other if w is c else c).name,
                                                                 st.wins.get(st.players[0], 0), st.wins.get(st.players[1], 0)))
            if st.line():                           # 2.2: the winner stays (player 1), the loser to the back of the line
                loser = other if w is c else c
                st.players.remove(loser)
                loser.hall_ready = False
                st.players.remove(w)
                st.players.insert(0, w)
                st.to_line(loser)
                self.say("hall %s: station %d: %s stays, %s to the back of the line" % (h.code, st.n, w.name, loser.name))
                self.hall_line_in(h, st, now)
                st.wins = {}
        self.hall_changed(h, now)

    def hall_arm(self, st, now):
        """2.5: both players ready (+) and everyone back: since when (None: not so)"""
        armed = st is not None and st.full() and not st.playing and all(x.hall_ready for x in st.players) and self.hall_gate(st)
        if st is None:
            return
        if not armed:
            st.both_at, st.go_told = None, False
        elif st.both_at is None:
            st.both_at, st.go_told = now, False

    def hall_go(self, st, now):
        """2.5: the station's match may start now (both ready for HALL_GO_AFTER s)"""
        self.hall_arm(st, now)
        return st.both_at is not None and now - st.both_at >= HALL_GO_AFTER

    def hall_try_pair(self, st, now):
        """2.3: everyone of the station is back: its two players, both searching already, are paired now"""
        if not st.full() or st.playing or not self.hall_go(st, now):
            return
        p = [x for x in st.players if x.search_since is not None and x.match is None]
        if len(p) < 2:
            return
        c = max(p, key=lambda x: x.search_since)    # (the later one's search, made again)
        sid, kind, key = c.search_id, c.kind, getattr(c, "match_key", 0)
        c.search_id = None
        self.on_match(c, kind, sid, now, key)

    def hall_sweep(self, now):
        for key, h in list(self.halls.items()):
            changed = False
            for x in h.members:
                if x.hall_to is not None and now - x.hall_to_at > HALL_CHALLENGE_FOR:
                    x.hall_to, changed = None, True
            for x in h.members:                     # 2.3: a game that never says it is back (an older build) after HALL_BACK_FOR
                if not x.hall_back and now - x.hall_back_at > HALL_BACK_FOR and not any(x in s_.players and s_.playing for s_ in h.stations.values()):
                    x.hall_back, changed = True, True
                    self.say("hall %s: %s taken as back (no word in %d s)" % (h.code, x.name, HALL_BACK_FOR))
                    st_ = h.station_of(x) or h.line_of(x)
                    if st_ is not None and self.hall_gate(st_):
                        self.hall_try_pair(st_, now)
            if h.members and (h.roster_dirty or now - h.roster_at > 10.0) and now - h.roster_at >= 1.0:
                self.hall_roster_send(h, now)            # 2.5: the whole hall with ranks (changes at most once a second; every 10 s anyway)
            for st in list(h.stations.values()):       # 2.5: both ready for HALL_GO_AFTER s: the games are told, the pair is made
                if self.hall_go(st, now) and not st.go_told:
                    st.go_told, changed = True, True
                    self.say("hall %s: station %d: both ready for %.0f s: the match starts" % (h.code, st.n, HALL_GO_AFTER))
                    self.hall_try_pair(st, now)
            for st in list(h.stations.values()):       # 2.3: + within HALL_READY_FOR s once everyone is back (only with a line: someone waits)
                waits = st.full() and not st.playing and bool(st.line()) and self.hall_gate(st) and not all(x.hall_ready for x in st.players)
                if not waits:
                    st.ready_since = None
                elif st.ready_since is None:
                    st.ready_since, changed = now, True
                elif now - st.ready_since > HALL_READY_FOR:
                    idle = [x for x in st.players if not x.hall_ready]
                    for x in idle:
                        st.players.remove(x)
                        x.hall_ready = False
                        st.to_line(x)
                        self.say("hall %s: station %d: %s did not press + in %d s: to the back of the line" % (h.code, st.n, x.name, HALL_READY_FOR))
                    st.ready_since, st.wins = None, {}
                    st.new_match()
                    self.hall_line_in(h, st, now)
                    changed = True
            for st in list(h.stations.values()):
                if st.full() and st.playing and now - st.at > HALL_PLAY_FOR:
                    st.playing, st.at, changed = False, now, True      # (no result came: the pair may play again)
                elif st.full() and not st.playing and now - st.at > HALL_IDLE_FOR and all(x.search_since is None and x.match is None for x in st.players):
                    for x in list(st.players):                      # (nobody started the match: the station is given up)
                        self.hall_stand(h, x, "no match started in %d s" % HALL_IDLE_FOR)
                    changed = True
            if changed:
                self.hall_changed(h, now)
            if not h.members and h.empty_since is not None and now - h.empty_since > HALL_EMPTY_FOR and h.code != HALL_ONE:
                del self.halls[key]
                self.say("hall %s closed (empty for %d s)" % (h.code, HALL_EMPTY_FOR))

    # ---- 1.6 arena
    def arena_status(self, a, c):
        if a is not None and a.pair and c in a.pair:
            return AR_PLAYING if a.playing else AR_TURN
        return AR_WAITING if a is not None and c in a.queue else AR_OUT

    def arena_send(self, c, now):
        """ARENA_STATE to c (see the top of this file)."""
        a = self.arenas.get(c.part)
        st = self.arena_status(a, c)
        place, opp, since = 0, b"", now
        if st == AR_WAITING:
            place = a.queue.index(c) + 1
        elif st in (AR_TURN, AR_PLAYING):
            opp = (a.pair[1] if c is a.pair[0] else a.pair[0]).name.encode("utf-8", "replace")
            since = a.at

        def nm(x):
            return x.name.encode("utf-8", "replace")[:NAME_LEN].ljust(NAME_LEN, b"\0")
        out = hdr(ARENA_STATE) + struct.pack(">IBBBB", a.version if a else 0, st, min(place, 255), min(c.arena_streak, 255), min(self.arena_streak, 255))
        out += opp[:NAME_LEN].ljust(NAME_LEN, b"\0") + struct.pack(">H", max(0, min(int(now - since), 65535)))
        if a is not None and a.pair:
            out += bytes((1,)) + nm(a.pair[0]) + nm(a.pair[1]) + bytes((min(a.pair[0].arena_streak, 255), min(a.pair[1].arena_streak, 255),
                                                                     AR_PLAYING if a.playing else AR_TURN))
        else:
            out += bytes((0,))
        q = a.queue[:ARENA_LIST] if a is not None else []
        out += bytes((len(q),)) + b"".join(nm(x) + bytes((min(x.arena_streak, 255),)) for x in q)
        self.send(out, c.at)

    def arena_changed(self, a, now):
        a.version += 1
        for x in self.by_at.values():               # its players, and whoever looks at it
            if self.arenas.get(x.part) is a and (x in a.members() or (x.arena_seen is not None and now - x.arena_seen <= ARENA_WATCH_FOR)):
                self.arena_send(x, now)

    def on_arena(self, c, op, now):
        """ARENA from a game: op 0 leave, 1 join (or stay in), 2 only look."""
        a = self.arenas.get(c.part)
        if op == 1 and c.hall is not None:           # (1.9: in a hall: its stations pair it, not this queue)
            op = 2
        if op == 1 and (a is None or c not in a.members()):
            if a is None:
                a = self.arenas[c.part] = Arena()
            a.queue.append(c)
            c.arena_streak = 0
            self.say("arena: %s joined the queue (%d waiting)" % (c.name, len(a.queue)))
            self.arena_next(a, now)
            self.arena_changed(a, now)
        elif op == 0:
            self.arena_leave(c, "left the arena", now)
        c.arena_seen = now
        self.arena_send(c, now)

    def arena_leave(self, c, why, now=None):
        a = self.arenas.get(c.part)
        if a is None or c not in a.members():
            return
        now = time.monotonic() if now is None else now
        if a.pair and c in a.pair:
            other = a.pair[1] if c is a.pair[0] else a.pair[0]
            a.pair, a.playing = None, False
            a.queue.insert(0, other)                # (the other player keeps its place at the front, and its streak)
            self.say("arena: %s left its turn (%s): %s is next again" % (c.name, why, other.name))
        else:
            a.queue.remove(c)
            self.say("arena: %s left the queue (%s)" % (c.name, why))
        c.arena_streak = 0
        self.arena_next(a, now)
        self.arena_changed(a, now)
        self.arena_send(c, now)

    def arena_next(self, a, now):
        """No match on: the first two of the queue take their turn."""
        if a.pair is None and len(a.queue) >= 2:
            a.pair, a.playing, a.at = [a.queue.pop(0), a.queue.pop(0)], False, now
            self.say("arena: %s's turn against %s (%d waiting)" % (a.pair[0].name, a.pair[1].name, len(a.queue)))

    def arena_playing(self, h, g, now):
        a = self.arenas.get(h.part)
        if a is not None and a.pair and h in a.pair and g in a.pair and not a.playing:
            a.playing, a.at = True, now
            self.say("arena: %s and %s are playing" % (h.name, g.name))
            self.arena_changed(a, now)

    def arena_end(self, a, winner, why, now):
        """The pair's match is over: the winner (None: no winner) stays, unless at the streak limit."""
        p1, p2 = a.pair
        a.pair, a.playing = None, False
        if winner is None:
            for x in (p1, p2):
                x.arena_streak = 0
                a.queue.append(x)
            self.say("arena: %s: %s and %s go to the back of the queue" % (why, p1.name, p2.name))
        else:
            loser = p2 if winner is p1 else p1
            loser.arena_streak = 0
            a.queue.append(loser)
            winner.arena_streak += 1
            if self.arena_streak and winner.arena_streak >= self.arena_streak:
                self.say("arena: %s beat %s: %d wins in a row, the limit: both to the back" % (winner.name, loser.name, winner.arena_streak))
                winner.arena_streak = 0
                a.queue.append(winner)
            else:
                self.say("arena: %s beat %s (%d in a row) and stays" % (winner.name, loser.name, winner.arena_streak))
                a.queue.insert(0, winner)
        self.arena_next(a, now)
        self.arena_changed(a, now)

    def arena_result(self, c, p, now):
        """RESULT of a game of the pair: who won (stocks left, then damage). Both games send it: the first one counts."""
        a = self.arenas.get(c.part)
        if a is None or not a.pair or c not in a.pair:
            return
        seed, peer, slot, rule_kind, stock, flags = struct.unpack_from(">QIBBBB", p, 12)
        s0, s1, d0, d1 = struct.unpack_from(">BBHH", p, 48)
        other = a.pair[1] if c is a.pair[0] else a.pair[0]
        if seed == a.last_seed or peer != other.ip or slot > 1:
            return
        a.last_seed = seed
        win = 0 if s0 > s1 else 1 if s1 > s0 else 0 if d0 < d1 else 1 if d1 < d0 else None
        if flags & 2 or win is None:                 # (a disconnection, or a draw: no winner)
            return self.arena_end(a, None, "no winner (%s)" % ("disconnected" if flags & 2 else "a draw"), now)
        self.arena_end(a, c if win == slot else other, "result", now)


FIGHT_SEEN = 5.0      # s: a player sent a rollback message this recently: it is fighting


# (3.4, 2026-12-08, owner: "a swear-word filter") a word of a chat message that is one of these (lower case, accents off,
# 0 1 3 4 5 7 @ $ read as o i e a s t a s, a letter said twice or more read once, only its letters) shows as ****
CHAT_BAD = [re.compile(x) for x in (
    r"put[aoi][a-z]*", r"hi[jy]o?(de)?(la)?put[a-z]*", r"hijueput[a-z]*", r"jueput[a-z]*", r"mierd[a-z]*", r"pende[jh][a-z]*",
    r"verga", r"vergas", r"vergon", r"vergones", r"vergazo[s]?", r"vergita[s]?", r"culer[oa]s?", r"cul[oa]s?", r"cabron[a-z]*",
    r"ching[a-z]*", r"marica[a-z]*", r"maricon[a-z]*", r"jot[oa]s?", r"malparid[a-z]*", r"gonorea[s]?", r"cerot[ea]s?",
    r"zora[s]?", r"pera[s]?", r"mamon[a-z]*", r"chupal[a-z]*", r"chupame[a-z]*", r"ctm", r"csm", r"hdp", r"hpta", r"hpt", r"mrd",
    r"vrg", r"ptm", r"hdlgp", r"qlo", r"culiao[s]?", r"culiad[oa]s?",
    r"[a-z]*fuck[a-z]*", r"fck[a-z]*", r"shit[a-z]*", r"bitch[a-z]*", r"cunt[a-z]*", r"nig(a|as|er|ers|uh)", r"fag[a-z]*", r"dick[s]?",
    r"as+hole[s]?", r"whore[s]?", r"slut[s]?", r"pus+y", r"retard[a-z]*", r"wtf", r"stfu")]
CHAT_LEET = str.maketrans("0134578@$", "oieastbas")


def chat_norm(word):
    w = unicodedata.normalize("NFKD", word.lower().translate(CHAT_LEET))
    w = "".join(ch for ch in w if "a" <= ch <= "z")
    return re.sub(r"(.)\1+", r"\1", w)


def chat_filter(text):
    """the message with its bad words as ****"""
    return re.sub(r"\S+", lambda m: "*" * len(m.group(0)) if any(b.fullmatch(chat_norm(m.group(0))) for b in CHAT_BAD) else m.group(0), text)


def chat_tidy(text):
    """letters the game's font has (Latin-1 and a few marks) and single spaces, at most CHAT_MOST characters"""
    out = "".join(ch if ch == " " or (0x20 < ord(ch) < 0x7f) or (0xa1 <= ord(ch) <= 0xff) or ch in "\u2013\u2014\u2018\u2019\u201c\u201d\u2026" else
                  " " if ch.isspace() else "" for ch in text)
    return " ".join(out.split())[:CHAT_MOST]


def shown_name(c):
    """the name a player is shown by: its ladder name when it is ranked"""
    return c.ladder_why if c.ladder_id is not None and c.ladder_why else c.name


def online_json(lobby, now):
    """(2026-12-01) /online.json: players online, the arenas where a host waits alone (code, host's name and rank, seconds
    waited) and how many are being played. Names and codes only, never addresses (the code is what a player types).
    (owner: the page shows who is online and every arena) also "who": each player online (name, rank, state "fight" /
    "arena" / "online", the opponent's name while fighting), and "arenas": every open arena with its players' names."""
    rows = lobby.open_arena_rows(now)
    clients = list(lobby.by_at.values())
    who = []
    for c in clients:
        fighting = c.rb_to and now - c.rb_at <= FIGHT_SEEN
        opp = lobby.by_ip.get(c.rb_to) if fighting else None
        in_arena = c.room_gid and now - c.room_seen <= ROOM_SCORE_FOR
        state, stn = "fight" if fighting else "arena" if in_arena else "online", 0
        h = c.hall
        if not fighting and h is not None:          # (2026-12-08, owner: "there are no arenas now, they are stations") the Ranked Room
            st, ln = h.station_of(c), h.line_of(c)
            if st is not None:
                state, stn = "station", st.n
            elif ln is not None:
                state, stn = ("watch" if c in ln.watchers else "line"), ln.n
            else:
                state = "room"
        who.append({"name": shown_name(c), "rank": lobby.rank_of(c), "state": state, "station": stn,
                    "vs": shown_name(opp) if opp is not None else ""})
    who.sort(key=lambda w: ({"fight": 0, "station": 1, "line": 2, "watch": 3, "room": 4, "arena": 5}.get(w["state"], 6), -w["rank"], w["name"].lower()))
    stations = []                                   # (2026-12-08) every Ranked Room station with someone at it
    for h in list(lobby.halls.values()):
        for st in sorted(h.stations.values(), key=lambda x: x.n):
            if not st.players:
                continue
            stations.append({"n": st.n, "playing": bool(st.playing and st.full()),
                             "players": [{"name": shown_name(x), "rank": lobby.rank_of(x), "wins": st.wins.get(x, 0)} for x in st.players],
                             "line": [shown_name(x) for x in st.line()], "watchers": len(st.watchers)})
    arenas = []
    for r in rows:
        names = [shown_name(x) for x in clients if x.room_gid == r["gid"] and now - x.room_seen <= ROOM_SCORE_FOR and x.at[0] != r["ip"]]
        arenas.append({"code": r["code"], "host": r["host"], "rank": r["rank"], "members": r["members"], "most": r["most"],
                       "waited": r["waited"], "players": [r["host"]] + names})
    return json.dumps({"players": len(clients), "rival_code": "RIVAL",
                       "waiting": [{"code": r["code"], "host": r["host"], "rank": r["rank"], "waited": r["waited"], "most": r["most"]}
                                   for r in rows if r["members"] == 1],
                       "playing": sum(1 for r in rows if r["members"] >= 2),
                       "fighting": sum(1 for w in who if w["state"] == "fight"),
                       "arenas": arenas, "who": who, "stations": stations})


def live_json(lobby, now):
    """(2026-12-04) /live.json: the streams live now (this server's video or YouTube; the account's name, rank, rating,
    whom it fights and the score), the fights being played now (pairs, ranks, ratings, the session's score), the
    latest games and how many were played today. Names only, never addresses or keys."""
    ld = lobby.ladder
    clients = list(lobby.by_at.values())
    own, yt, since = lobby.live.snapshot() if lobby.live is not None else ({}, {}, {})
    watching = lobby.live.viewers() if lobby.live is not None and hasattr(lobby.live, "viewers") else {}
    acc = live_mod.accounts_live(ld.path, own, yt) if live_mod is not None else {}

    def score(c):
        r = lobby.score.get(lobby.score_key(c))
        return r[0] if r is not None and now - r[2] <= SCORE_IDLE else 0

    by_acc = {bytes(c.ladder_id): c for c in clients if c.ladder_id is not None}
    fights, seen = [], set()
    for c in clients:
        if not (c.rb_to and now - c.rb_at <= FIGHT_SEEN) or id(c) in seen:
            continue
        o = lobby.by_ip.get(c.rb_to)
        if o is None or o is c:
            continue
        seen.update((id(c), id(o)))
        side = [{"name": shown_name(x), "rank": lobby.rank_of(x), "rating": lobby.rating_of(x), "wins": score(x),
                 "live": x.ladder_id is not None and bytes(x.ladder_id) in acc} for x in (c, o)]
        fights.append({"a": side[0], "b": side[1]})
    streams = []
    for pid, a in acc.items():
        c = by_acc.get(pid)
        vs = None
        if c is not None and c.rb_to and now - c.rb_at <= FIGHT_SEEN:
            vs = lobby.by_ip.get(c.rb_to)
        row = ld.player(pid)
        rank = ld.rank_code(pid) if row else 0
        base = {"name": a["name"], "rank": rank, "rating": int(round(row[1])) if row and rank >= 2 else 0, "online": c is not None,
                "vs": shown_name(vs) if vs is not None else "", "score": [score(c), score(vs)] if vs is not None else None}
        if a["stream_id"]:
            streams.append(dict(base, key="own:" + a["stream_id"], kind="own", stream_id=a["stream_id"], proto=own[a["stream_id"]],
                                since=since.get("own:" + a["stream_id"], now), viewers=watching.get("own:" + a["stream_id"])))
        if a["yt"] and c is not None:          # (YouTube: only while the player is online in the game)
            streams.append(dict(base, key="yt:" + yt[a["yt"]], kind="youtube", video=yt[a["yt"]], since=since.get("yt:" + a["yt"], now),
                                viewers=watching.get("yt:" + yt[a["yt"]])))
    streams.sort(key=lambda s: (not s["vs"], -s["rank"], s["since"]))
    recent = ld.recent(12)
    for g in recent:
        g.pop("chara", None)
    return json.dumps({"streams": streams, "fights": fights, "recent": recent,
                       "games_today": live_mod.games_today(ld.path, time.time()) if live_mod is not None else 0})


def overlay_json(lobby, name, now):
    """(2026-12-04) /overlay/<name>.json, the OBS overlay: the account's rank, rating, today's record, its last 5
    counted games and, while it fights, the opponent and the session's score. None: no such account."""
    ld = lobby.ladder
    h = ld.history(name)
    if h is None:
        return None
    games = [g for g in h["games"] if g["state"] in ("ok", "left") and g["won"] is not None][:5]
    vs = None
    for c in list(lobby.by_at.values()):
        if shown_name(c).lower() == h["name"].lower() and c.rb_to and now - c.rb_at <= FIGHT_SEEN:
            o = lobby.by_ip.get(c.rb_to)
            if o is not None and o is not c:
                def sc(x):
                    r = lobby.score.get(lobby.score_key(x))
                    return r[0] if r is not None and now - r[2] <= SCORE_IDLE else 0
                vs = {"name": shown_name(o), "rank": lobby.rank_of(o), "rating": lobby.rating_of(o), "score": [sc(c), sc(o)]}
            break
    return json.dumps({"name": h["name"], "rank": h["rank"], "rating": h["rating"], "vs": vs,
                       "today": list(live_mod.today_record(ld.path, h["name"], time.time())),
                       "recent": [{"won": g["won"], "opponent": g["opponent"], "delta": g["delta"]} for g in games]})


def status_json(lobby, started, now):
    """The /status document: counts only. Never addresses, names, lobby codes or builds."""
    return json.dumps({"up": True, "players": len(lobby.by_at), "rooms": len(lobby.rooms),
                       "searching": sum(1 for c in list(lobby.by_at.values()) if c.search_since is not None),
                       "version": "%s (protocol SU %d)" % (LOBBY_VERSION, PROTO), "uptime_s": int(now - started)})


LADDER_PAGE = """<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>SSBU ranking</title>
<style>
:root { --bg: #f4f3ef; --fg: #1b1a17; --muted: #6d6a62; --line: #e2dfd6; --card: #ffffff; --card2: #faf9f6; --accent: #d9480f; --accent2: #f59f00;
        --win: #2b8a3e; --loss: #c92a2a; --shadow: 0 1px 2px rgba(0,0,0,.05), 0 6px 18px rgba(0,0,0,.06); }
@media (prefers-color-scheme: dark) { :root { --bg: #111110; --fg: #efede7; --muted: #9b978d; --line: #2a2926; --card: #1b1a18; --card2: #22211e;
        --accent: #ff7a3d; --accent2: #ffc53d; --win: #51cf66; --loss: #ff6b6b; --shadow: 0 1px 2px rgba(0,0,0,.4), 0 8px 24px rgba(0,0,0,.35); } }
* { box-sizing: border-box; }
body { margin: 0; background: var(--bg); color: var(--fg); font: 15px/1.5 system-ui, -apple-system, "Segoe UI", sans-serif; }
main { max-width: 960px; margin: 0 auto; padding: 0 16px 48px; }
a { color: var(--accent); }
.hero { margin: 0 -16px 22px; padding: 34px 16px 26px; text-align: center; color: #fff;
        background: radial-gradient(120% 140% at 50% 0%, #ff8a3d 0%, #d9480f 45%, #7a1f0a 100%); }
.hero h1 { margin: 0; font-size: clamp(26px, 6vw, 40px); letter-spacing: .5px; font-weight: 800; text-shadow: 0 2px 10px rgba(0,0,0,.25); }
.hero p { margin: 6px 0 0; opacity: .9; font-size: 14px; }
.hero .stats { display: flex; justify-content: center; gap: 10px; margin-top: 16px; flex-wrap: wrap; }
.hero .stat { background: rgba(255,255,255,.14); border: 1px solid rgba(255,255,255,.22); border-radius: 999px; padding: 4px 14px; font-size: 13px; }
.hero .stat b { font-size: 15px; }
h2 { font-size: 18px; margin: 30px 0 10px; display: flex; align-items: center; gap: 8px; }
h2::before { content: ""; width: 4px; height: 18px; border-radius: 2px; background: var(--accent); }
.rd { color: var(--muted); font-size: 12.5px; } .w { color: var(--win); } .l { color: var(--loss); }
.em { display: inline-block; vertical-align: middle; flex: none; object-fit: contain; filter: drop-shadow(0 1px 1.5px rgba(0,0,0,.25)); }
.rk { display: inline-flex; align-items: center; gap: 6px; white-space: nowrap; }
.fi { display: inline-flex; align-items: center; justify-content: center; width: 24px; height: 24px; border-radius: 50%; color: #fff;
      font-size: 9.5px; font-weight: 700; vertical-align: middle; flex: none; }
img.fi { background: transparent; border-radius: 0; object-fit: contain; }
.fis { display: inline-flex; gap: 3px; vertical-align: middle; }
.card { background: var(--card); border: 1px solid var(--line); border-radius: 14px; padding: 14px 16px; box-shadow: var(--shadow); }
details.card { padding: 0; margin: 0; } details.card > summary { padding: 12px 16px; cursor: pointer; font-weight: 650; list-style: none; display: flex; justify-content: space-between; }
details.card > summary::-webkit-details-marker { display: none; }
details.card > summary::after { content: "+"; color: var(--muted); font-weight: 400; } details.card[open] > summary::after { content: "\\2212"; }
details.card > div { padding: 0 16px 12px; } details.card ul { margin: 0; padding-left: 20px; } details.card li { margin: 4px 0; }
.info { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; align-items: start; } @media (max-width: 680px) { .info { grid-template-columns: 1fr; } }
.podium { display: grid; grid-template-columns: 1fr 1.15fr 1fr; gap: 12px; align-items: end; margin: 6px 0 4px; }
.pod { position: relative; text-align: center; background: var(--card); border: 1px solid var(--line); border-radius: 16px; padding: 18px 10px 14px;
       box-shadow: var(--shadow); cursor: pointer; transition: transform .15s; overflow: hidden; }
.pod:hover { transform: translateY(-3px); }
.pod::before { content: ""; position: absolute; inset: 0 0 auto; height: 5px; background: var(--rc); }
.pod .place { position: absolute; top: 10px; left: 12px; font-weight: 800; font-size: 20px; color: var(--rc); }
.pod .nm { font-weight: 750; font-size: 16px; margin-top: 6px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.pod .rn { color: var(--muted); font-size: 13px; } .pod .rt { font-size: 22px; font-weight: 800; font-variant-numeric: tabular-nums; margin-top: 2px; }
.pod .fis { margin-top: 6px; justify-content: center; }
.pod.first { padding-top: 24px; background: linear-gradient(180deg, color-mix(in srgb, var(--rc) 16%, var(--card)), var(--card) 60%); }
@media (max-width: 560px) { .podium { grid-template-columns: 1fr; } .pod.first { order: -1; } }
.list { display: flex; flex-direction: column; gap: 6px; }
.row { display: grid; grid-template-columns: 30px 44px minmax(0, 1fr) auto auto; align-items: center; gap: 10px; background: var(--card); border: 1px solid var(--line);
       border-left: 4px solid var(--rc, var(--line)); border-radius: 12px; padding: 8px 12px; cursor: pointer; transition: background .12s, transform .12s; }
.row:hover { background: var(--card2); transform: translateX(2px); }
.row .pl { font-weight: 800; color: var(--muted); text-align: center; font-variant-numeric: tabular-nums; }
.row .who { min-width: 0; } .row .who b { display: block; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; font-size: 15.5px; }
.row .who span { font-size: 12.5px; color: var(--muted); }
.row .num { text-align: right; font-variant-numeric: tabular-nums; } .row .num b { font-size: 17px; display: block; line-height: 1.2; } .row .num span { font-size: 12px; color: var(--muted); }
.bar { height: 4px; border-radius: 2px; background: color-mix(in srgb, var(--loss) 55%, transparent); overflow: hidden; width: 64px; margin: 4px 0 0 auto; }
.bar i { display: block; height: 100%; background: var(--win); }
.prog { height: 4px; border-radius: 2px; background: var(--line); width: 80px; overflow: hidden; margin-top: 3px; } .prog i { display: block; height: 100%; background: var(--accent2); }
@media (max-width: 560px) { .row { grid-template-columns: 24px 36px minmax(0, 1fr) auto; gap: 8px; } .row .fisc { display: none; } }
.tiers { display: grid; grid-template-columns: repeat(auto-fill, minmax(140px, 1fr)); gap: 8px; }
.tier { display: flex; align-items: center; gap: 10px; background: var(--card); border: 1px solid var(--line); border-radius: 12px; padding: 8px 10px; }
.tier b { display: block; font-size: 14px; } .tier span { color: var(--muted); font-size: 12px; }
.prof { display: flex; gap: 18px; align-items: center; flex-wrap: wrap; border-top: 5px solid var(--rc, var(--accent)); }
.prof .big { font-size: 22px; font-weight: 800; } .chips { display: flex; gap: 8px; flex-wrap: wrap; margin-top: 8px; }
.chip { background: var(--card2); border: 1px solid var(--line); border-radius: 999px; padding: 3px 11px; font-size: 13px; }
.games { display: flex; flex-direction: column; gap: 5px; margin-top: 10px; }
.game { display: grid; grid-template-columns: 6px minmax(0, 1fr) auto auto; gap: 10px; align-items: center; background: var(--card); border: 1px solid var(--line); border-radius: 10px; padding: 7px 12px 7px 0; overflow: hidden; }
.game .s { align-self: stretch; } .game.gw .s { background: var(--win); } .game.gl .s { background: var(--loss); } .game.gn .s { background: var(--line); }
.game .d { font-weight: 750; font-variant-numeric: tabular-nums; min-width: 44px; text-align: right; }
.sets { display: flex; flex-direction: column; gap: 5px; }
.set { display: flex; justify-content: space-between; gap: 10px; background: var(--card); border: 1px solid var(--line); border-radius: 10px; padding: 8px 12px; text-decoration: none; color: inherit; }
.set:hover { background: var(--card2); }
.empty { text-align: center; padding: 22px; color: var(--muted); background: var(--card); border: 1px dashed var(--line); border-radius: 12px; }
input, button, select { font: inherit; } input, select { padding: 6px 8px; border: 1px solid var(--line); border-radius: 8px; background: var(--card); color: var(--fg); }
button { padding: 6px 12px; border: 1px solid var(--line); border-radius: 8px; background: var(--card2); color: var(--fg); cursor: pointer; }
.wrap { overflow-x: auto; } table { width: 100%; border-collapse: collapse; } th, td { padding: 7px 6px; border-bottom: 1px solid var(--line); text-align: left; }
th { color: var(--muted); font-weight: 600; font-size: 13px; }
#admin { margin-top: 30px; } #admin .card { margin-bottom: 10px; }
.msg { font-size: 14px; } .msg.err { color: var(--loss); } .msg.ok { color: var(--win); }
.hero { position: relative; }
.live { display: grid; grid-template-columns: repeat(auto-fill, minmax(260px, 1fr)); gap: 10px; }
.wait { display: flex; gap: 12px; align-items: center; background: var(--card); border: 1px solid var(--line); border-left: 4px solid var(--rc, var(--line));
        border-radius: 12px; padding: 10px 12px; box-shadow: var(--shadow); }
.wait b { display: block; font-size: 15.5px; } .wait span { font-size: 12.5px; color: var(--muted); }
.wait .code { font-family: ui-monospace, Consolas, monospace; font-weight: 700; color: var(--fg); letter-spacing: 1px; }
.how { margin-top: 10px; display: flex; gap: 12px; align-items: center; flex-wrap: wrap; background: color-mix(in srgb, var(--accent2) 14%, var(--card));
       border: 1px solid color-mix(in srgb, var(--accent2) 45%, var(--line)); border-radius: 12px; padding: 10px 14px; font-size: 14px; }
.how .rival { font-family: ui-monospace, Consolas, monospace; font-size: 22px; font-weight: 800; letter-spacing: 3px; color: var(--accent); }
.wait .stp b { display: inline; } .wait .stp small { color: var(--muted); } .wait .stp span { color: var(--muted); font-size: 12.5px; margin: 0 4px; }
.wait.full { opacity: .92; } .wait .ppl { display: block; color: var(--fg); font-size: 13px; margin-top: 2px; }
.who { display: flex; flex-wrap: wrap; gap: 8px; margin-top: 12px; }
.who .p { display: flex; align-items: center; gap: 7px; background: var(--card); border: 1px solid var(--line); border-radius: 999px; padding: 3px 12px 3px 4px; font-size: 13.5px; }
.who .p small { color: var(--muted); font-size: 12px; }
.who .p.fight { border-color: color-mix(in srgb, var(--accent) 55%, var(--line)); }
.who .p.fight small { color: var(--accent); font-weight: 700; }
.dot { display: inline-block; width: 9px; height: 9px; border-radius: 50%; background: var(--win); margin-right: 6px; box-shadow: 0 0 0 3px color-mix(in srgb, var(--win) 25%, transparent); }
.lang { position: absolute; top: 12px; right: 16px; display: flex; border: 1px solid rgba(255,255,255,.35); border-radius: 999px; overflow: hidden; }
.lang button { border: 0; border-radius: 0; background: transparent; color: #fff; padding: 3px 11px; font-size: 13px; font-weight: 700; opacity: .75; }
.lang button.on { background: rgba(255,255,255,.25); opacity: 1; }
.nav { position: absolute; top: 12px; left: 16px; display: flex; gap: 6px; }
.nav a { color: #fff; text-decoration: none; font-size: 13px; font-weight: 700; padding: 3px 11px; border-radius: 999px; border: 1px solid rgba(255,255,255,.35); opacity: .8; }
.nav a.on, .nav a:hover { background: rgba(255,255,255,.25); opacity: 1; }
/* (2026-12-08, owner) the player's profile: its own view of /ladder (#<name>) */
body.pmode main > :not(.hero):not(#hist) { display: none !important; }
.pback { display: inline-block; margin-top: 18px; font-weight: 700; text-decoration: none; }
.pfil { display: flex; gap: 14px; flex-wrap: wrap; align-items: center; margin: 14px 0 2px; }
.pfil label { font-size: 13px; color: var(--muted); display: flex; gap: 6px; align-items: center; }
.kpis { display: grid; grid-template-columns: repeat(auto-fill, minmax(140px, 1fr)); gap: 8px; margin-top: 12px; }
.kpi { background: var(--card); border: 1px solid var(--line); border-radius: 12px; padding: 10px 12px; }
.kpi span { display: block; color: var(--muted); font-size: 12.5px; }
.kpi b { font-size: 22px; font-weight: 800; font-variant-numeric: tabular-nums; line-height: 1.25; } .kpi small { color: var(--muted); font-size: 12px; margin-left: 4px; }
.pgrid { display: grid; grid-template-columns: 1fr 1fr; gap: 12px; } @media (max-width: 720px) { .pgrid { grid-template-columns: 1fr; } }
.pgrid > .card, .card.pc { margin-top: 12px; min-width: 0; }
.card h3 { margin: 0 0 10px; font-size: 15px; } .card h3 small { color: var(--muted); font-weight: 400; font-size: 12px; }
.chart { position: relative; } .chart svg { display: block; width: 100%; height: auto; overflow: visible; touch-action: pan-y; }
.tip { position: absolute; pointer-events: none; background: var(--fg); color: var(--bg); font-size: 12.5px; padding: 6px 9px; border-radius: 8px; white-space: nowrap;
       transform: translate(-50%, calc(-100% - 10px)); box-shadow: var(--shadow); z-index: 2; }
.brow { display: grid; grid-template-columns: minmax(0, 1.3fr) minmax(50px, 1fr) auto; gap: 10px; align-items: center; padding: 5px 0; border-bottom: 1px solid var(--line); font-size: 14px; }
.brow:last-child { border-bottom: 0; }
.brow .nm { display: flex; gap: 8px; align-items: center; min-width: 0; } .brow .nm > span { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.track { height: 8px; border-radius: 4px; background: var(--line); overflow: hidden; } .track i { display: block; height: 100%; border-radius: 4px; }
.brow .v { font-variant-numeric: tabular-nums; font-size: 13px; color: var(--muted); text-align: right; white-space: nowrap; } .brow .v b { color: var(--fg); }
.form { display: flex; gap: 4px; flex-wrap: wrap; }
.form i { width: 24px; height: 24px; border-radius: 6px; display: inline-flex; align-items: center; justify-content: center; font-style: normal; font-size: 11px; font-weight: 800; color: #fff; }
.form i.fw { background: var(--win); } .form i.fl { background: var(--loss); }
.heat { display: grid; grid-template-columns: 30px repeat(24, minmax(0, 1fr)); gap: 2px; font-size: 10.5px; color: var(--muted); }
.heat i { aspect-ratio: 1; border-radius: 3px; background: var(--card2); } .heat span { align-self: center; } .heat .hh { text-align: left; }
.badge { font-size: 11px; font-weight: 700; padding: 1px 7px; border-radius: 999px; background: color-mix(in srgb, var(--accent) 16%, var(--card)); color: var(--accent); margin-left: 6px; white-space: nowrap; }
.facts { display: grid; grid-template-columns: repeat(auto-fill, minmax(230px, 1fr)); gap: 8px; }
.fact { background: var(--card2); border: 1px solid var(--line); border-radius: 10px; padding: 8px 11px; font-size: 13.5px; } .fact > span:first-child { display: block; color: var(--muted); font-size: 12px; }
.pn { cursor: pointer; color: var(--accent); font-weight: 650; }
td.r, th.r { text-align: right; font-variant-numeric: tabular-nums; }
</style></head><body><main>
<header class="hero"><nav class="nav"><a href="ladder" class="on" data-i="navLadder"></a><a href="live" data-i="navLive"></a></nav>
<div class="lang" role="group" aria-label="Idioma / Language"><button data-lang="es">ES</button><button data-lang="en">EN</button></div>
<h1>&#127942; <span data-i="title"></span></h1><p id="season">&nbsp;</p><div class="stats" id="hstats"></div></header>
<h2 data-i="live"></h2>
<p class="rd" id="livec"></p>
<div class="live" id="live"></div>
<div class="who" id="who"></div>
<div class="how"><span data-i="rivalHow"></span></div>
<div class="podium" id="podium"></div>
<h2 data-i="table"></h2>
<div class="list" id="t"></div>
<section id="hist"></section>
<h2 data-i="latest"></h2>
<div class="sets" id="gs"></div>
<h2 data-i="ranks"></h2><div class="tiers" id="tiers"></div>
<h2 data-i="rules"></h2>
<div class="info">
<details class="card"><summary data-i="how"></summary><div><ul data-i="howList"></ul></div></details>
<details class="card"><summary data-i="fair"></summary><div><ul data-i="fairList"></ul></div></details>
</div>
<div id="msw" hidden><h2 data-i="sets"></h2>
<div class="sets" id="ms"></div></div>
<section id="admin"></section>
</main><script>
const esc = s => String(s == null ? "" : s).replace(/[&<>"']/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
// ---- (2026-12-01) the page's language: Spanish or English (the ES | EN switch; kept in the browser; else the browser's own)
const TX = {
  es: {
    navLadder: "Ranking", navLive: "&#128308; En vivo", live: "Ahora en línea", rivalHow: "Para jugar: en el juego abre la <b>Ranked Room</b> (el botón verde de abajo a la izquierda) y siéntate en una estación o en la de quien espera.",
    noStation: "Nadie está en una estación ahora. Abre la Ranked Room en el juego y siéntate en una: a todos los que están en línea les sale tu nombre y tu rango.", stName: "Estación", stWaitR: "esperando rival", stPlay: "peleando", stReady: "entre peleas", stLineW: "en fila", stWatchW: "mirando",
    stStation: "en la estación", stLine: "en fila en la estación", stWatch: "mirando la estación", stRoom: "en la Ranked Room",
    liveCount3: (p, a, f) => "<span class=dot></span>" + p + " en línea · " + a + " estaci" + (a === 1 ? "ón" : "ones") + " · " + f + " pelea" + (f === 1 ? "" : "s") + " ahora",
    liveCount: (p, w, g) => "<span class=dot></span>" + p + " en línea · " + w + " esperando rival · " + g + " arena" + (g === 1 ? "" : "s") + " jugando",
    waiting: "esperando", noWait: "Nadie espera ahora. Crea una arena en el juego: a todos los que están en línea les sale tu nombre y tu rango.",
    noArena: "No hay arenas abiertas ahora. Crea una en el juego: a todos los que están en línea les sale tu nombre y tu rango.",
    inArena: "jugando", full: "llena", open: "abierta", fight: "peleando", vs: "vs", stArena: "en una arena", stOnline: "en línea",
    liveCount2: (p, a, f) => "<span class=dot></span>" + p + " en línea · " + a + " arena" + (a === 1 ? "" : "s") + " abierta" + (a === 1 ? "" : "s") + " · " + f + " peleando ahora",
    title: "Ranking SSBU", table: "Tabla", latest: "Últimos games", ranks: "Rangos", rules: "Reglas", sets: "Últimos sets de la cola",
    how: "&#128214; Cómo funciona", fair: "&#129309; Juego limpio",
    howList: "<li><b>Cuenta cada game 1 contra 1 online</b>: la Ranked Room y los torneos. Nada que hacer: juega normal.</li>" +
      "<li>Tu rango es <b>tu PC</b>. Si reinstalas el juego o cambias de nombre, conservas tu rango.</li>" +
      "<li>Primero juegas <b>10 games de clasificación</b> (\\"Sin rango 4/10\\"); después aparece tu rango.</li>" +
      "<li>Ganar sube tu rating y perder lo baja. Ganarle a alguien de más nivel da más puntos.</li>" +
      "<li>Bajas de división solo si caes un poco por debajo del corte: un mal game no te baja.</li>" +
      "<li>Contra alguien <b>300 puntos o más por debajo</b> de ti: si ganas, ganas como máximo <b>5</b>; si pierdes, pierdes lo normal (como se esperaba que ganaras, suele ser bastante). Para subir hay que ganarle a gente de tu nivel.</li>" +
      "<li><b>Platino o más:</b> si en <b>3 días</b> no juegas <b>10 games contra gente de tu nivel</b>, con <b>3 personas diferentes</b> como mínimo (de tu nivel: de <b>Oro o más</b> y a menos de <b>250 puntos</b> por debajo de ti, o más arriba), pierdes <b>25 puntos</b> al cumplirse los 3 días y <b>25 más cada día</b> que sigas así, hasta el inicio de Oro I.</li>",

    fairList: "<li>Después de <b>10 games seguidos contra la misma persona</b> en un día, cada game vale un poco menos. Juega con varias personas para subir más rápido.</li>" +
      "<li>Dos jugadores en <b>la misma casa / la misma red</b> no suman entre ellos.</li>" +
      "<li>Un game ganado sin perder un stock y demasiado rápido queda en <b>revisión</b> (alguien se dejó ganar).</li>" +
      "<li>Para pasar de <b>Oro</b> necesitas haberle ganado a <b>3 personas distintas</b> en la temporada; a 5 para Diamante; a 8 para Maestro; a 10 para Gran Maestro.</li>" +
      "<li>Salir de un game a la mitad (cerrar el juego) cuenta como <b>derrota</b>.</li>",
    placementGames: n => "clasificación: " + n + " games", players: "jugadores", ranked: "con rango", games: "games",
    placement: "Clasificación", nobody: "Nadie todavía.", noGames: "Todavía no hay games esta temporada.", noSets: "Todavía no hay sets.",
    before: "Antes", winPct: "% de victorias", W: "G", L: "P", won: "Ganó", lost: "Perdió", noRanked: "Todavía no jugó games de ranking.",
    under: n => "menos de " + n, orMore: n => n + " o más", top: "el #1 de la temporada (Diamante o más)", locale: "es",
    metals: ["Hierro", "Bronce", "Plata", "Oro", "Platino", "Diamante"], master: "Maestro", grand: "Gran Maestro", legend: "Leyenda", unranked: "Sin rango",
    why: ["", "misma red: no suma", "límite del día contra este rival", "en revisión", "no contó (los dos juegos no coincidieron)", "empate",
          "rival sin cuenta", "el rival se salió", "te saliste", "vale menos (muchos games seguidos contra este rival)", "anulado",
          "vale la mitad (el rival aún está en clasificación)"],
    st: {ok: "", left: "", draw: "empate", disputed: "no contó", unrated: "no suma", review: "en revisión", void: "anulado"},
    done: "Hecho.", adminKey: "La clave de admin del servidor. No se envía: el navegador solo firma una prueba.", enter: "Entrar",
    reviewT: "Games en revisión y que no sumaron", game: "Game", state: "Estado", count: "Contar", reject: "Rechazar", nothing: "Nada pendiente.",
    mergeT: "Unir cuentas", mergeD: "(la segunda pasa a ser parte de la primera; se queda el rating de la primera)", merge: "Unir",
    voidT: "Anular un game ya contado", gameNo: "# del game", voidB: "Anular", account: "Cuenta", ban: "Banear", unban: "Quitar ban", chatT: "Chat de la Ranked Room", mute: "Silenciar", unmute: "Quitar silencio", mutedNow: "silenciados", logout: "salir"
  },
  en: {
    navLadder: "Ranking", navLive: "&#128308; Live", live: "Online now", rivalHow: "To play: in the game open the <b>Ranked Room</b> (the green button at the bottom left) and sit at a station, or at the one where someone waits.",
    noStation: "Nobody is at a station now. Open the Ranked Room in the game and sit at one: everyone online sees your name and rank.", stName: "Station", stWaitR: "waiting for a rival", stPlay: "fighting", stReady: "between games", stLineW: "in line", stWatchW: "watching",
    stStation: "at station", stLine: "in line at station", stWatch: "watching station", stRoom: "in the Ranked Room",
    liveCount3: (p, a, f) => "<span class=dot></span>" + p + " online · " + a + " station" + (a === 1 ? "" : "s") + " · " + f + " fight" + (f === 1 ? "" : "s") + " now",
    liveCount: (p, w, g) => "<span class=dot></span>" + p + " online · " + w + " waiting for a rival · " + g + " arena" + (g === 1 ? "" : "s") + " being played",
    waiting: "waiting", noWait: "Nobody is waiting now. Create an arena in the game: everyone online sees your name and rank.",
    noArena: "No arenas open now. Create one in the game: everyone online sees your name and rank.",
    inArena: "playing", full: "full", open: "open", fight: "fighting", vs: "vs", stArena: "in an arena", stOnline: "online",
    liveCount2: (p, a, f) => "<span class=dot></span>" + p + " online · " + a + " open arena" + (a === 1 ? "" : "s") + " · " + f + " fighting now",
    title: "SSBU Ranking", table: "Table", latest: "Latest games", ranks: "Ranks", rules: "Rules", sets: "Latest queue sets",
    how: "&#128214; How it works", fair: "&#129309; Fair play",
    howList: "<li><b>Every online 1-on-1 game counts</b>: the Ranked Room and tournaments. Nothing to turn on: just play.</li>" +
      "<li>Your rank belongs to <b>your PC</b>. A reinstalled game or a new name keeps it.</li>" +
      "<li>You first play <b>10 placement games</b> (\\"Unranked 4/10\\"); then your rank shows.</li>" +
      "<li>Winning raises your rating and losing lowers it. Beating a stronger player gives more points.</li>" +
      "<li>You drop a division only a little under its line: one bad game does not drop you.</li>" +
      "<li>Against someone <b>300 points or more below</b> you: a win gives at most <b>5</b>; a loss costs the normal amount (you were expected to win, so usually a lot). You climb by beating people at your level.</li>" +
      "<li><b>Platinum and above:</b> if in <b>3 days</b> you do not play <b>10 games against people at your level</b>, with <b>3 different people</b> at least (at your level: <b>Gold or above</b> and less than <b>250 points</b> below you, or above), you lose <b>25 points</b> as the 3 days are complete and <b>25 more each day</b> after that, down to the start of Gold I.</li>",

    fairList: "<li>After <b>10 games in a row against the same person</b> in a day, each game is worth a little less. Play several people to climb faster.</li>" +
      "<li>Two players in <b>the same house / the same network</b> earn nothing from each other.</li>" +
      "<li>A game won without losing a stock and too fast waits for <b>review</b> (someone let the other win).</li>" +
      "<li>To go above <b>Gold</b> you need wins against <b>3 different people</b> this season; 5 for Diamond; 8 for Master; 10 for Grandmaster.</li>" +
      "<li>Leaving a game halfway (closing the game) counts as a <b>loss</b>.</li>",
    placementGames: n => "placement: " + n + " games", players: "players", ranked: "ranked", games: "games",
    placement: "Placement", nobody: "Nobody yet.", noGames: "No games this season yet.", noSets: "No sets yet.",
    before: "Formerly", winPct: "% wins", W: "W", L: "L", won: "Won", lost: "Lost", noRanked: "No ranked games yet.",
    under: n => "under " + n, orMore: n => n + " or more", top: "the season's #1 (Diamond or above)", locale: "en",
    metals: ["Iron", "Bronze", "Silver", "Gold", "Platinum", "Diamond"], master: "Master", grand: "Grandmaster", legend: "Legend", unranked: "Unranked",
    why: ["", "same network: no points", "the day's limit against this opponent", "under review", "not counted (the two games did not agree)", "draw",
          "opponent has no account", "the opponent left", "you left", "worth less (many games in a row against this opponent)", "voided",
          "worth half (the opponent is still in placement)"],
    st: {ok: "", left: "", draw: "draw", disputed: "not counted", unrated: "no points", review: "under review", void: "voided"},
    done: "Done.", adminKey: "The server's admin key. It is not sent: the browser only signs a proof.", enter: "Log in",
    reviewT: "Games under review and games that did not count", game: "Game", state: "State", count: "Count", reject: "Reject", nothing: "Nothing pending.",
    mergeT: "Merge accounts", mergeD: "(the second becomes part of the first; the first one's rating stays)", merge: "Merge",
    voidT: "Void a counted game", gameNo: "game #", voidB: "Void", account: "Account", ban: "Ban", unban: "Unban", chatT: "Ranked Room chat", mute: "Mute", unmute: "Unmute", mutedNow: "muted", logout: "log out"
  }
};
let LANG = "";
try { LANG = localStorage.getItem("ssbu_lang") || ""; } catch (e) {}
if (!TX[LANG]) LANG = /^es\\b/i.test(navigator.language || "") ? "es" : "en";
const T = TX[LANG];
document.documentElement.lang = LANG;
document.title = T.title;
document.querySelectorAll("[data-i]").forEach(x => { x.innerHTML = T[x.dataset.i]; });
document.querySelectorAll(".lang button").forEach(b => {
  b.classList.toggle("on", b.dataset.lang === LANG);
  b.onclick = () => { if (b.dataset.lang === LANG) return; try { localStorage.setItem("ssbu_lang", b.dataset.lang); } catch (e) {} location.reload(); };
});
// ---- the emblems: the rank's picture (/ranks/<name>.png: media/ranks, the same pictures as the game's F1 menu); a dashed
// outline with "?" during placement
const METAL = [["#6b6f76", "iron"], ["#9a5a2c", "bronze"], ["#8d98a5", "silver"], ["#b8860b", "gold"], ["#2a9d8f", "platinum"], ["#3b6fd8", "diamond"]];
function rankName(c) {
  if (c === 22) return T.legend; if (c === 21) return T.grand; if (c === 20) return T.master; if (c === 1) return T.unranked;
  if (c >= 2 && c <= 19) { const i = c - 2; return T.metals[Math.floor(i / 3)] + " " + ["III", "II", "I"][i % 3]; }
  return "";
}
const RANKPICS = true;
function rankFile(c) {
  if (c === 1) return "unranked";
  if (c === 22) return "legend"; if (c === 21) return "grandmaster"; if (c === 20) return "master";
  if (c >= 2 && c <= 19) { const i = c - 2; return METAL[Math.floor(i / 3)][1] + "-" + ["iii", "ii", "i"][i % 3]; }
  return "";
}
function emblem(c, s) {
  s = s || 22;
  if (c === 1 && !RANKPICS) {          // (2026-12-01) placement / no rank: unranked.png; the dashed outline only without pictures
    return "<svg class=em width=" + s + " height=" + s + " viewBox='0 0 24 24'><path d='M3 2 H21 V12 Q21 19 12 23 Q3 19 3 12 Z' fill='none' stroke='#8a8a85' stroke-width='1.6' stroke-dasharray='2 1.6'/>" +
      "<text x='12' y='15.5' text-anchor='middle' font-size='9' font-weight='700' fill='#8a8a85'>?</text></svg>";
  }
  const f = rankFile(c);
  if (!f) return "";
  return "<img class=em src='ranks/" + f + ".png' width=" + s + " height=" + s + " alt='" + esc(rankName(c)) + "' title='" + esc(rankName(c)) + "'>";
}
const rk = (c, s) => "<span class=rk>" + emblem(c, s) + "<span>" + esc(rankName(c)) + "</span></span>";
let ICONS = new Set();
function fi(c) {
  if (!c || !c.name) return "";
  if (c.key && ICONS.has(c.key)) return "<img class=fi src='icons/" + c.key + ".png' alt='" + esc(c.name) + "' title='" + esc(c.name) + "'>";
  const w = c.name.replace(/[^A-Za-z0-9 ]/g, " ").trim().split(/\\s+/).filter(Boolean);
  const ini = w.length > 1 ? w[0][0] + w[1][0] : (w[0] || "?").slice(0, 2);
  let h = 0; for (const ch of c.name) h = (h * 31 + ch.charCodeAt(0)) % 360;
  return "<span class=fi style='background:hsl(" + h + " 55% 42%)' title='" + esc(c.name) + "'>" + esc(ini) + "</span>";
}
const when = t => t ? new Date(t * 1000).toLocaleString(T.locale, {day: "numeric", month: "short", hour: "2-digit", minute: "2-digit"}) : "";
const WHY = T.why, ST = T.st;
function rankColor(c) {
  if (c === 22) return "#d4a72c"; if (c === 21) return "#9c36b5"; if (c === 20) return "#7048e8";
  if (c >= 2 && c <= 19) return METAL[Math.floor((c - 2) / 3)][0];
  return "";
}
async function show(name) {
  let h;
  try { const r = await fetch("player/" + encodeURIComponent(name) + ".json"); if (!r.ok) return; h = await r.json(); } catch (e) { return; }
  PROF = h; PF_CHARA = "";
  PF_SEASON = h.season_now != null && (h.log || []).some(g => g.se === h.season_now) ? String(h.season_now) : "all";
  document.body.classList.add("pmode");
  renderProfile();
  window.scrollTo(0, 0);
}
// ---- (2026-12-08, owner: "a player's profile with their wins and losses, the fighter they use most, the stage they win most
// on, and every other stat you can think of") /ladder#<name>: computed here from player/<name>.json's "log" (every counted
// game); the season and the fighter are filters
const PF = {
  es: {back: "&larr; Volver al ranking", season: "Temporada", all: "Todas", fighter: "Personaje", allF: "Todos", none: "Sin datos con estos filtros.",
    games: "Games", winrate: "Victorias", streak: "Racha actual", best: "Mejor racha", peak: "Rating máximo", net: "Puntos ganados", perfect: "Ganados sin perder stock",
    clutch: "Ganados en el último stock", avgLen: "Duración media", upsets: "Le ganó a alguien de más nivel", place: "Lugar", of: "de", main: "Main",
    ratingT: "Rating game a game", formT: "Últimos 10 games", fightersT: "Sus personajes", vsBest: "Le va mejor contra", vsWorst: "Le cuesta contra", vsAll: "Contra cada personaje",
    stagesT: "Escenarios", rivalsT: "Rivales", whenT: "Cuándo juega", whenS: "(hora de tu computadora)", factsT: "Datos curiosos", latestT: "Últimos games",
    min3: "(mínimo 3 games)", rival: "Rival", pts: "Puntos", nemesis: "Némesis", victim: "Víctima favorita", fewGames: "Todavía pocos games para la gráfica.",
    fastest: "Victoria más rápida", longest: "Game más largo", bigUpset: "Mayor sorpresa", bigUpsetV: (o, n) => "le ganó a " + o + " con " + n + " puntos más",
    bigGain: "Más puntos en un game", bigLoss: "Más puntos perdidos en un game", oppLeft: "Rivales que se salieron", youLeft: "Veces que se salió",
    topRival: "Rival más frecuente", winStage: "Escenario donde más gana", bestStage: "Mejor escenario", first: "Primer game", busiest: "Día con más games",
    perDay: "Games por día que juega", hour: "Hora favorita", wins: "victorias", gamesW: "games", ofGames: "de sus games",
    days: ["Dom", "Lun", "Mar", "Mié", "Jue", "Vie", "Sáb"], wl: (w, l) => w + "G " + l + "P", streakW: "G", streakL: "P"},
  en: {back: "&larr; Back to the ranking", season: "Season", all: "All", fighter: "Fighter", allF: "All", none: "No data with these filters.",
    games: "Games", winrate: "Wins", streak: "Current streak", best: "Best streak", peak: "Peak rating", net: "Points won", perfect: "Wins without losing a stock",
    clutch: "Wins on the last stock", avgLen: "Average length", upsets: "Wins over higher-rated players", place: "Place", of: "of", main: "Main",
    ratingT: "Rating game by game", formT: "Last 10 games", fightersT: "Fighters", vsBest: "Does best against", vsWorst: "Struggles against", vsAll: "Against each fighter",
    stagesT: "Stages", rivalsT: "Rivals", whenT: "When they play", whenS: "(your computer's time)", factsT: "Fun facts", latestT: "Latest games",
    min3: "(3 games or more)", rival: "Rival", pts: "Points", nemesis: "Nemesis", victim: "Favourite victim", fewGames: "Not enough games for the chart yet.",
    fastest: "Fastest win", longest: "Longest game", bigUpset: "Biggest upset", bigUpsetV: (o, n) => "beat " + o + ", " + n + " points higher",
    bigGain: "Most points in one game", bigLoss: "Most points lost in one game", oppLeft: "Opponents who left", youLeft: "Times they left",
    topRival: "Most frequent rival", winStage: "Stage with the most wins", bestStage: "Best stage", first: "First game", busiest: "Busiest day",
    perDay: "Games per day played", hour: "Favourite hour", wins: "wins", gamesW: "games", ofGames: "of their games",
    days: ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"], wl: (w, l) => w + "W " + l + "L", streakW: "W", streakL: "L"}
};
const PT = PF[LANG];
let PROF = null, PF_SEASON = "all", PF_CHARA = "", PCH = null;
const pct = (w, n) => n ? Math.round(100 * w / n) : 0;
const secs = f => { const t = Math.round(f / 60); return Math.floor(t / 60) + ":" + String(t % 60).padStart(2, "0"); };
const day = t => new Date(t * 1000).toLocaleDateString(T.locale, {day: "numeric", month: "short"});
const sgn = v => (v >= 0 ? "+" : "") + Math.round(v);
function agg(list, key) {
  const m = new Map();
  for (const g of list) {
    const k = key(g); if (k == null || k === "") continue;
    let a = m.get(k); if (!a) m.set(k, a = {k, n: 0, w: 0, d: 0});
    a.n++; a.w += g.w; a.d += g.d;
  }
  return [...m.values()];
}
function bars(rows, label) {
  if (!rows.length) return "<div class=rd>" + PT.none + "</div>";
  return rows.map(a => {
    const p = pct(a.w, a.n);
    return `<div class=brow title="${esc(a.n + " " + PT.gamesW + " · " + p + "%")}"><div class=nm>${label(a)}</div>` +
      `<div class=track><i style="width:${p}%;background:${p >= 50 ? "var(--win)" : "var(--loss)"}"></i></div>` +
      `<div class=v><b>${p}%</b> · ${PT.wl(a.w, a.n - a.w)}</div></div>`;
  }).join("");
}
function ratingChart(pts) {
  PCH = null;
  if (pts.length < 2) return "<div class=rd>" + PT.fewGames + "</div>";
  const W = 640, H = 200, l = 44, r = 12, t = 22, b = 22;
  const vs = pts.map(p => p.v), lo0 = Math.min(...vs), hi0 = Math.max(...vs), pad = Math.max(10, (hi0 - lo0) * 0.08), lo = lo0 - pad, hi = hi0 + pad;
  const X = i => l + (W - l - r) * i / (pts.length - 1), Y = v => t + (H - t - b) * (1 - (v - lo) / (hi - lo));
  PCH = {pts, X, Y, W, H, l, r};
  let grid = "";
  for (let k = 0; k <= 3; k++) {
    const v = lo + (hi - lo) * k / 3, y = Y(v).toFixed(1);
    grid += `<line x1=${l} x2=${W - r} y1=${y} y2=${y} stroke="var(--line)" stroke-width=1 /><text x=${l - 6} y=${(+y + 4).toFixed(1)} text-anchor=end font-size=11 fill="var(--muted)">${Math.round(v)}</text>`;
  }
  const d = pts.map((p, i) => (i ? "L" : "M") + X(i).toFixed(1) + " " + Y(p.v).toFixed(1)).join(" ");
  const ip = vs.lastIndexOf(hi0);
  return `<div class=chart id=pch><svg viewBox="0 0 ${W} ${H}" role=img aria-label="${esc(PT.ratingT)}">` +
    `<defs><linearGradient id=pgr x1=0 x2=0 y1=0 y2=1><stop offset=0 stop-color="var(--accent)" stop-opacity=.22 /><stop offset=1 stop-color="var(--accent)" stop-opacity=0 /></linearGradient></defs>` +
    grid + `<path d="${d} L${X(pts.length - 1).toFixed(1)} ${H - b} L${l} ${H - b} Z" fill="url(#pgr)" />` +
    `<path d="${d}" fill=none stroke="var(--accent)" stroke-width=2 stroke-linejoin=round stroke-linecap=round />` +
    `<circle cx=${X(ip).toFixed(1)} cy=${Y(hi0).toFixed(1)} r=4 fill="var(--accent)" stroke="var(--card)" stroke-width=2 />` +
    `<text x=${X(ip).toFixed(1)} y=${(Y(hi0) - 9).toFixed(1)} text-anchor=${ip > pts.length * 0.85 ? "end" : ip < pts.length * 0.15 ? "start" : "middle"} font-size=11 font-weight=700 fill="var(--fg)">${PT.peak} ${Math.round(hi0)}</text>` +
    `<text x=${l} y=${H - 5} font-size=11 fill="var(--muted)">${esc(day(pts[0].t))}</text>` +
    `<text x=${W - r} y=${H - 5} text-anchor=end font-size=11 fill="var(--muted)">${esc(day(pts[pts.length - 1].t))}</text>` +
    `<line id=pcx y1=${t} y2=${H - b} stroke="var(--muted)" stroke-width=1 stroke-dasharray="3 3" visibility=hidden />` +
    `<circle id=pcd r=5 fill="var(--accent)" stroke="var(--card)" stroke-width=2 visibility=hidden />` +
    `<rect x=${l} y=0 width=${W - l - r} height=${H} fill=transparent /></svg><div class=tip id=pct hidden></div></div>`;
}
function chartHover() {
  const box = document.getElementById("pch"); if (!box || !PCH) return;
  const svg = box.querySelector("svg"), tip = document.getElementById("pct"), cx = document.getElementById("pcx"), dot = document.getElementById("pcd");
  const hide = () => { tip.hidden = true; cx.setAttribute("visibility", "hidden"); dot.setAttribute("visibility", "hidden"); };
  const move = e => {
    const rc = svg.getBoundingClientRect(), x = (e.clientX - rc.left) * PCH.W / rc.width, n = PCH.pts.length;
    const i = Math.max(0, Math.min(n - 1, Math.round((x - PCH.l) / (PCH.W - PCH.l - PCH.r) * (n - 1))));
    const p = PCH.pts[i], px = PCH.X(i), py = PCH.Y(p.v);
    cx.setAttribute("x1", px); cx.setAttribute("x2", px); cx.setAttribute("visibility", "visible");
    dot.setAttribute("cx", px); dot.setAttribute("cy", py); dot.setAttribute("visibility", "visible");
    tip.innerHTML = `<b>${Math.round(p.v)}</b> (${sgn(p.g.d)}) · ${p.g.w ? T.won : T.lost} vs ${esc(p.g.o)}<br>${esc(when(p.g.t))}`;
    tip.style.left = Math.min(Math.max(px * rc.width / PCH.W, 80), rc.width - 80) + "px"; tip.style.top = (py * rc.height / PCH.H) + "px"; tip.hidden = false;
  };
  svg.addEventListener("pointermove", move); svg.addEventListener("pointerdown", move); svg.addEventListener("pointerleave", hide);
}
function renderProfile() {
  const h = PROF, el = document.getElementById("hist"), FN = h.fighter_names || {}, SN = h.stage_names || {};
  const fo = k => ({key: k, name: FN[k] || k}), fname = k => FN[k] || k, sname = k => SN[k] || k;
  const log = h.log || [];
  const inSeason = log.filter(g => PF_SEASON === "all" || String(g.se) === PF_SEASON);
  const L = inSeason.filter(g => !PF_CHARA || g.c === PF_CHARA), n = L.length, w = L.reduce((a, g) => a + g.w, 0);
  let run = 0, best = 0, worst = 0;
  for (const g of L) { run = g.w ? (run > 0 ? run + 1 : 1) : (run < 0 ? run - 1 : -1); best = Math.max(best, run); worst = Math.min(worst, run); }
  const pts = inSeason.map(g => ({t: g.t, v: g.r + g.d, g}));
  const peak = pts.length ? Math.max(...pts.map(p => p.v)) : null;
  const net = L.reduce((a, g) => a + g.d, 0), perfect = L.filter(g => g.w && g.k && g.s === g.k).length, clutch = L.filter(g => g.w && g.k > 1 && g.s === 1).length;
  const avgF = n ? L.reduce((a, g) => a + g.f, 0) / n : 0, upsets = L.filter(g => g.w && g.orr > g.r);
  const fighters = agg(inSeason, g => g.c).sort((a, b) => b.n - a.n);
  const main = fighters[0];
  const vs = agg(L, g => g.oc), vs3 = vs.filter(a => a.n >= 3);
  const byP = (a, b) => pct(b.w, b.n) - pct(a.w, a.n) || b.n - a.n;
  const stages = agg(L, g => g.st).sort((a, b) => b.n - a.n);
  const rivals = agg(L, g => g.o).sort((a, b) => b.n - a.n), riv3 = rivals.filter(a => a.n >= 3);
  const nem = riv3.filter(a => a.w < a.n - a.w).sort((a, b) => (b.n - b.w) - (a.n - a.w))[0];
  const vic = riv3.filter(a => a.w > a.n - a.w).sort((a, b) => b.w - a.w)[0];
  // the header: the rank card of before, the place and the main
  const tot = h.wins + h.losses, rc = rankColor(h.rank);
  const former = h.former_names && h.former_names.length ? "<span class=chip>" + T.before + ": " + h.former_names.map(esc).join(", ") + "</span>" : "";
  const seasons = (h.seasons || []).map(x => "<span class=chip>" + esc(x.season) + " " + emblem(x.rank, 16) + " " + esc(rankName(x.rank)) + " (#" + x.place + ")</span>").join("");
  let html = `<a class=pback href="#">${PT.back}</a><h2>${esc(h.name)}</h2><div class='card prof' style='--rc:${rc || "var(--accent)"}'>${emblem(h.rank, 76)}<div>` +
    `<div class=big>${esc(rankName(h.rank) || T.unranked)}</div><div class=chips><span class=chip>Rating <b>${h.rating}</b></span>` +
    (h.place ? `<span class=chip>${PT.place} <b>#${h.place}</b> ${PT.of} ${h.of}</span>` : "") +
    `<span class=chip><b class=w>${h.wins}</b> ${T.W} &middot; <b class=l>${h.losses}</b> ${T.L}</span>` + (tot ? `<span class=chip>${pct(h.wins, tot)}${T.winPct}</span>` : "") +
    (main ? `<span class=chip>${PT.main} ${fi(fo(main.k))} ${esc(fname(main.k))}</span>` : "") + former + seasons + "</div></div></div>";
  // the filters
  const sopts = (h.season_list || []).filter(x => log.some(g => g.se === x.id)).map(x => `<option value="${x.id}"${String(x.id) === PF_SEASON ? " selected" : ""}>${esc(x.name)}</option>`).join("");
  const fopts = fighters.map(a => `<option value="${esc(a.k)}"${a.k === PF_CHARA ? " selected" : ""}>${esc(fname(a.k))}</option>`).join("");
  html += `<div class=pfil><label>${PT.season} <select id=pfs><option value=all>${PT.all}</option>${sopts}</select></label>` +
    `<label>${PT.fighter} <select id=pff><option value="">${PT.allF}</option>${fopts}</select></label></div>`;
  if (!n) {
    html += "<div class=empty style='margin-top:12px'>" + PT.none + "</div>";
  } else {
    const kpi = (label, val, small) => `<div class=kpi><span>${label}</span><b>${val}</b>${small ? "<small>" + small + "</small>" : ""}</div>`;
    const streak = run > 0 ? run + " " + PT.streakW : run < 0 ? -run + " " + PT.streakL : "-";
    html += "<div class=kpis>" + kpi(PT.games, n, PT.wl(w, n - w)) + kpi(PT.winrate, pct(w, n) + "%") + kpi(PT.streak, streak) +
      kpi(PT.best, best + " " + PT.streakW, worst < 0 ? "· " + -worst + " " + PT.streakL : "") + (peak != null ? kpi(PT.peak, Math.round(peak)) : "") +
      kpi(PT.net, sgn(net)) + kpi(PT.perfect, perfect, pct(perfect, w) + "% " + PT.wins) + kpi(PT.clutch, clutch) + kpi(PT.avgLen, secs(avgF)) +
      kpi(PT.upsets, upsets.length) + "</div>";
    html += `<div class='card pc'><h3>${PT.ratingT}</h3>${ratingChart(pts)}</div>`;
    html += `<div class=pgrid><div class=card><h3>${PT.formT}</h3><div class=form>` +
      L.slice(-10).map(g => `<i class=${g.w ? "fw" : "fl"} title="${esc((g.w ? T.won : T.lost) + " vs " + g.o + " · " + when(g.t))}">${g.w ? PT.streakW : PT.streakL}</i>`).join("") + "</div></div>";
    // when: day of the week x hour, in this computer's time
    const cell = Array.from({length: 7}, () => Array(24).fill(0)), cw = Array.from({length: 7}, () => Array(24).fill(0));
    for (const g of L) { const d = new Date(g.t * 1000); cell[d.getDay()][d.getHours()]++; cw[d.getDay()][d.getHours()] += g.w; }
    const mx = Math.max(1, ...cell.flat());
    let heat = "<span></span>" + Array.from({length: 24}, (_, i) => `<span class=hh>${i % 6 ? "" : i}</span>`).join("");
    for (const di of [1, 2, 3, 4, 5, 6, 0]) {
      heat += `<span>${PT.days[di]}</span>` + cell[di].map((c, hr) => c ? `<i style="background:color-mix(in srgb, var(--accent) ${Math.round(18 + 82 * c / mx)}%, var(--card2))" title="${PT.days[di]} ${hr}:00 · ${c} ${PT.gamesW} · ${pct(cw[di][hr], c)}%"></i>` :
        `<i title="${PT.days[di]} ${hr}:00 · 0"></i>`).join("");
    }
    html += `<div class=card><h3>${PT.whenT} <small>${PT.whenS}</small></h3><div class=heat>${heat}</div></div></div>`;
    html += `<div class=pgrid><div class=card><h3>${PT.fightersT}</h3>` + bars(agg(L, g => g.c).sort((a, b) => b.n - a.n),
      a => fi(fo(a.k)) + `<span>${esc(fname(a.k))} <small class=rd>${pct(a.n, n)}%</small></span>`) + "</div>" +
      `<div class=card><h3>${PT.stagesT}</h3>` + bars(stages, a => `<span>${esc(sname(a.k))} <small class=rd>${a.n} ${PT.gamesW}</small></span>`) + "</div></div>";
    const vlab = a => fi(fo(a.k)) + `<span>${esc(fname(a.k))} <small class=rd>${a.n} ${PT.gamesW}</small></span>`;
    html += `<div class=pgrid><div class=card><h3>${PT.vsBest} <small>${PT.min3}</small></h3>` + bars(vs3.slice().sort(byP).slice(0, 5), vlab) + "</div>" +
      `<div class=card><h3>${PT.vsWorst} <small>${PT.min3}</small></h3>` + bars(vs3.slice().sort(byP).reverse().slice(0, 5), vlab) + "</div></div>";
    html += `<details class='card pc'><summary>${PT.vsAll} (${vs.length})</summary><div>` + bars(vs.sort((a, b) => b.n - a.n), vlab) + "</div></details>";
    html += `<div class='card pc'><h3>${PT.rivalsT}</h3><div class=wrap><table><thead><tr><th>${PT.rival}</th><th class=r>${PT.games}</th><th class=r>${T.W}-${T.L}</th><th class=r>%</th><th class=r>${PT.pts}</th></tr></thead><tbody>` +
      rivals.map(a => `<tr><td><span class=pn data-n="${esc(a.k)}">${esc(a.k)}</span>${a === nem ? `<span class=badge>${PT.nemesis}</span>` : ""}${a === vic ? `<span class=badge>${PT.victim}</span>` : ""}</td>` +
        `<td class=r>${a.n}</td><td class=r><span class=w>${a.w}</span>-<span class=l>${a.n - a.w}</span></td><td class=r>${pct(a.w, a.n)}%</td>` +
        `<td class=r><span class=${a.d >= 0 ? "w" : "l"}>${sgn(a.d)}</span></td></tr>`).join("") + "</tbody></table></div></div>";
    // fun facts
    const wins = L.filter(g => g.w && g.f > 0), facts = [];
    const fact = (k, v) => facts.push(`<div class=fact><span>${k}</span>${v}</div>`);
    const vsd = g => ` vs <span class=pn data-n="${esc(g.o)}">${esc(g.o)}</span>` + (g.st ? " · " + esc(sname(g.st)) : "");
    if (wins.length) { const g = wins.reduce((a, b) => b.f < a.f ? b : a); fact(PT.fastest, "<b>" + secs(g.f) + "</b>" + vsd(g)); }
    const lg = L.filter(g => g.f > 0).reduce((a, b) => !a || b.f > a.f ? b : a, null); if (lg) fact(PT.longest, "<b>" + secs(lg.f) + "</b>" + vsd(lg));
    if (upsets.length) { const g = upsets.reduce((a, b) => (b.orr - b.r) > (a.orr - a.r) ? b : a); fact(PT.bigUpset, PT.bigUpsetV(`<span class=pn data-n="${esc(g.o)}">${esc(g.o)}</span>`, "<b>" + (g.orr - g.r) + "</b>") + " · " + esc(day(g.t))); }
    const gg = L.reduce((a, b) => b.d > a.d ? b : a), gl = L.reduce((a, b) => b.d < a.d ? b : a);
    if (gg.d > 0) fact(PT.bigGain, "<b class=w>" + sgn(gg.d) + "</b>" + vsd(gg));
    if (gl.d < 0) fact(PT.bigLoss, "<b class=l>" + sgn(gl.d) + "</b>" + vsd(gl));
    if (rivals.length) fact(PT.topRival, `<span class=pn data-n="${esc(rivals[0].k)}">${esc(rivals[0].k)}</span> · <b>${rivals[0].n}</b> ${PT.gamesW} (${PT.wl(rivals[0].w, rivals[0].n - rivals[0].w)})`);
    const sw = stages.slice().sort((a, b) => b.w - a.w || byP(a, b))[0]; if (sw && sw.w) fact(PT.winStage, "<b>" + esc(sname(sw.k)) + "</b> · " + sw.w + " " + PT.wins);
    const sb = stages.filter(a => a.n >= 3).sort(byP)[0]; if (sb) fact(PT.bestStage, "<b>" + esc(sname(sb.k)) + "</b> · " + pct(sb.w, sb.n) + "% (" + sb.n + " " + PT.gamesW + ")");
    const left1 = L.filter(g => g.x && g.w).length, left2 = L.filter(g => g.x && !g.w).length;
    if (left1) fact(PT.oppLeft, "<b>" + left1 + "</b>"); if (left2) fact(PT.youLeft, "<b>" + left2 + "</b>");
    const byDay = agg(L, g => new Date(g.t * 1000).toDateString()).sort((a, b) => b.n - a.n);
    fact(PT.first, esc(when(L[0].t)));
    if (byDay.length) fact(PT.busiest, "<b>" + byDay[0].n + "</b> " + PT.gamesW + " · " + esc(new Date(byDay[0].k).toLocaleDateString(T.locale, {weekday: "long", day: "numeric", month: "long"})));
    if (byDay.length) fact(PT.perDay, "<b>" + (n / byDay.length).toFixed(1) + "</b>");
    const hrs = agg(L, g => String(new Date(g.t * 1000).getHours())).sort((a, b) => b.n - a.n)[0];
    if (hrs) fact(PT.hour, "<b>" + hrs.k + ":00</b> · " + hrs.n + " " + PT.gamesW);
    html += `<div class='card pc'><h3>${PT.factsT}</h3><div class=facts>${facts.join("")}</div></div>`;
  }
  // the latest games (as before)
  html += `<h2>${PT.latestT}</h2><div class=games>` + ((h.games || []).slice(0, 30).map(g => {
    const cls = g.won === true ? "gw" : g.won === false ? "gl" : "gn", rated = g.state === "ok" || g.state === "left";
    const note = esc(ST[g.state] || "") + (g.why ? " " + esc(WHY[g.why] || "") : "");
    return "<div class='game " + cls + "'><span class=s></span><div style='min-width:0'><b>" + (g.won === true ? T.won : g.won === false ? T.lost : "-") + "</b> vs <span class=pn data-n=\\"" + esc(g.opponent) + "\\">" + esc(g.opponent) + "</span>" +
      " <span class=rd>" + when(g.at) + (g.stocks && g.stocks.length ? " &middot; stocks " + g.stocks.join("-") : "") + (note.trim() ? " &middot; " + note : "") + "</span></div>" +
      "<span>" + (g.chara ? fi({key: g.chara_key, name: g.chara_name}) : "") + "</span>" +
      "<span class='d " + (rated ? (g.delta >= 0 ? "w" : "l") : "rd") + "'>" + (rated ? (g.delta >= 0 ? "+" : "") + g.delta : "") + "</span></div>";
  }).join("") || "<div class=empty>" + T.noRanked + "</div>") + "</div>";
  el.innerHTML = html;
  el.querySelector(".pback").onclick = e => { e.preventDefault(); history.pushState("", "", location.pathname + location.search); closeProfile(); };
  el.querySelectorAll("[data-n]").forEach(x => x.onclick = () => { location.hash = encodeURIComponent(x.dataset.n); });
  const fs = document.getElementById("pfs"), ff = document.getElementById("pff");
  if (fs) fs.onchange = () => { PF_SEASON = fs.value; renderProfile(); };
  if (ff) ff.onchange = () => { PF_CHARA = ff.value; renderProfile(); };
  chartHover();
}
function closeProfile() { document.body.classList.remove("pmode"); document.getElementById("hist").innerHTML = ""; PROF = null; }
window.addEventListener("hashchange", () => { const q = location.hash.slice(1); if (q) show(decodeURIComponent(q)); else closeProfile(); });
// ---- the admin panel (the lobby's admin key: the browser signs a nonce with it; the key is never sent)
/*SHA_JS*/
const hex = b => b.map(x => x.toString(16).padStart(2, "0")).join("");
let tok = ""; try { tok = localStorage.getItem("ssbu_ladder_admin") || ""; } catch (e) {}
async function api(path, args) {
  const r = await fetch("api/" + path, {method: "POST", headers: {"Content-Type": "application/json", "Authorization": "Bearer " + tok}, body: JSON.stringify(args || {})});
  return r.json();
}
async function adminLogin() {
  const key = document.getElementById("akey").value.trim(), m = document.getElementById("amsg");
  const n = await api("nonce", {}); if (n.error) { m.textContent = n.error; return; }
  const r = await api("ladder_login", {nonce: n.nonce, proof: hex(hmac256(Array.from(new TextEncoder().encode(key)), Array.from(new TextEncoder().encode(n.nonce))))});
  if (r.error) { m.textContent = r.error; return; }
  tok = r.token; try { localStorage.setItem("ssbu_ladder_admin", tok); } catch (e) {}
  admin();
}
async function adminAct(action, args) {
  const r = await api("ladder/" + action, args);
  const m = document.getElementById("amsg2"); if (m) { m.className = "msg " + (r.error ? "err" : "ok"); m.textContent = r.error || T.done; }
  if (!r.error) setTimeout(admin, 400);
}
async function admin() {
  const el = document.getElementById("admin");
  if (!tok) {
    el.innerHTML = "<details class=card><summary><b>Admin</b></summary><p class=rd>" + T.adminKey + "</p>" +
      "<input id=akey type=password style='width:100%'> <p><button id=alb>" + T.enter + "</button></p><p class='msg err' id=amsg></p></details>";
    document.getElementById("alb").onclick = adminLogin; return;
  }
  const r = await api("ladder/reviews", {});
  if (r.error) { tok = ""; try { localStorage.removeItem("ssbu_ladder_admin"); } catch (e) {} return admin(); }
  const opts = r.accounts.map(a => "<option>" + esc(a) + "</option>").join("");
  el.innerHTML = "<h2>Admin</h2><p class='msg' id=amsg2></p><div class=card><b>" + T.reviewT + "</b><div class=wrap><table><thead><tr><th>#</th><th>" + T.game + "</th><th>" + T.state + "</th><th></th></tr></thead><tbody>" +
    (r.games.map(g => "<tr><td>" + g.id + "</td><td>" + esc(g.players[0]) + " vs " + esc(g.players[1]) + " <span class=rd>" + when(g.at) + " &middot; stocks " + g.stocks.join("-") +
      " &middot; " + g.seconds + " s</span></td><td>" + esc(g.state) + " <span class=rd>" + esc(g.why || "") + "</span></td><td>" +
      (g.state === "review" ? "<button data-a=approve data-i=" + g.id + ">" + T.count + "</button> <button data-a=void data-i=" + g.id + ">" + T.reject + "</button>" : "") + "</td></tr>").join("") ||
     "<tr><td colspan=4 class=rd>" + T.nothing + "</td></tr>") + "</tbody></table></div></div>" +
    "<div class=card><b>" + T.mergeT + "</b> " + T.mergeD + "<p><select id=mk>" + opts + "</select> &larr; <select id=mo>" + opts +
    "</select> <button id=mb>" + T.merge + "</button></p><b>" + T.voidT + "</b><p><input id=vg placeholder='" + T.gameNo + "' size=8> <button id=vb>" + T.voidB + "</button></p>" +
    "<b>" + T.account + "</b><p><select id=bn>" + opts + "</select> <button id=bb>" + T.ban + "</button> <button id=ub>" + T.unban + "</button></p>" +
    "<b>" + T.chatT + "</b><p><select id=cn>" + opts + "</select> <button id=cmb>" + T.mute + "</button> <button id=cub>" + T.unmute + "</button> <span class=rd>" + T.mutedNow + ": " + ((r.muted || []).map(esc).join(", ") || "-") + "</span></p>" +
    "<p><a href='#' id=alo>" + T.logout + "</a></p></div>";
  el.querySelectorAll("button[data-a]").forEach(b => b.onclick = () => adminAct(b.dataset.a, {id: +b.dataset.i}));
  document.getElementById("mb").onclick = () => adminAct("merge", {keep: document.getElementById("mk").value, other: document.getElementById("mo").value});
  document.getElementById("vb").onclick = () => adminAct("void", {id: +document.getElementById("vg").value});
  document.getElementById("bb").onclick = () => adminAct("ban", {name: document.getElementById("bn").value});
  document.getElementById("ub").onclick = () => adminAct("unban", {name: document.getElementById("bn").value});
  document.getElementById("cmb").onclick = () => adminAct("mute", {name: document.getElementById("cn").value});
  document.getElementById("cub").onclick = () => adminAct("unmute", {name: document.getElementById("cn").value});
  document.getElementById("alo").onclick = e => { e.preventDefault(); tok = ""; try { localStorage.removeItem("ssbu_ladder_admin"); } catch (x) {} admin(); };
}
// (2026-12-01) who waits for a rival now (/online.json), refreshed every 15 s
async function live() {
  try {
    const o = await (await fetch("online.json")).json();
    // (a lobby before "arenas": the waiting ones only)
    const all = o.arenas || (o.waiting || []).map(a => Object.assign({members: 1, players: [a.host]}, a));
    const who = o.who || [];
    if (o.stations) {                    // (2026-12-08) the Ranked Room's stations (a lobby before them: the arenas below)
      const sts = o.stations;
      const nf = new Set(who.filter(p => p.state === "fight").map(p => [p.name, p.vs].sort().join("|"))).size;
      document.getElementById("livec").innerHTML = T.liveCount3(o.players, sts.length, nf);
      document.getElementById("live").innerHTML = sts.map(st => {
        const ps = st.players, two = ps.length > 1, top = ps.reduce((m, p) => Math.max(m, p.rank || 0), 0);
        const who2 = ps.map(p => "<b>" + esc(p.name) + "</b>" + (two ? " <small>(" + p.wins + ")</small>" : "")).join(" <span>" + T.vs + "</span> ");
        const st2 = !two ? T.stWaitR : st.playing ? T.stPlay : T.stReady;
        const extra = (st.line.length ? " · " + T.stLineW + ": " + st.line.map(esc).join(", ") : "") + (st.watchers ? " · " + st.watchers + " " + T.stWatchW : "");
        return "<div class='wait" + (two ? " full" : "") + "' style='--rc:" + (rankColor(top) || "var(--line)") + "'>" + emblem(top >= 2 ? top : 1, 40) +
          "<div><div class=stp>" + who2 + "</div><span>" + T.stName + " " + st.n + " · " + st2 + extra + "</span></div></div>";
      }).join("") || "<div class=empty>" + T.noStation + "</div>";
      const shown = new Set();
      document.getElementById("who").innerHTML = who.filter(p => {
        if (p.state !== "fight" || !p.vs) return true;
        const k = [p.name, p.vs].sort().join("|");
        if (shown.has(k)) return false;
        shown.add(k); return true;
      }).map(p => {
        const o2 = p.state === "fight" && p.vs ? who.find(q => q.name === p.vs) : null;
        const lab = p.state === "fight" ? (p.vs ? "" : T.fight) : p.state === "station" ? T.stStation + " " + p.station : p.state === "line" ? T.stLine + " " + p.station :
          p.state === "watch" ? T.stWatch + " " + p.station : p.state === "room" ? T.stRoom : p.state === "arena" ? T.stArena : T.stOnline;
        return "<span class='p " + p.state + "'>" + emblem(p.rank >= 2 ? p.rank : 1, 24) + "<b>" + esc(p.name) + "</b>" +
          (o2 || (p.state === "fight" && p.vs) ? "<small>" + T.vs + "</small>" + (o2 ? emblem(o2.rank >= 2 ? o2.rank : 1, 24) : "") + "<b>" + esc(p.vs) + "</b>" : "") +
          (lab ? "<small>" + lab + "</small>" : "") + "</span>";
      }).join("");
      return;
    }
    document.getElementById("livec").innerHTML = T.liveCount2(o.players, all.length, o.fighting != null ? o.fighting : 2 * (o.playing || 0));
    document.getElementById("live").innerHTML = all.map(a => {
      const m = Math.floor(a.waited / 60), sec = String(a.waited % 60).padStart(2, "0");
      const alone = a.members <= 1, st = alone ? T.waiting + " " + m + ":" + sec : a.members + "/" + a.most + " " + T.inArena;
      const ppl = (a.players || []).length > 1 ? "<span class=ppl>" + a.players.map(esc).join(" · ") + "</span>" : "";
      return "<div class='wait" + (alone ? "" : " full") + "' style='--rc:" + (rankColor(a.rank) || "var(--line)") + "'>" + emblem(a.rank >= 2 ? a.rank : 1, 40) + "<div><b>" + esc(a.host) +
        "</b><span>" + esc(a.rank >= 2 ? rankName(a.rank) : T.unranked) + " · " + st + " · Arena ID <span class=code>" + esc(a.code || "-") + "</span></span>" + ppl + "</div></div>";
    }).join("") || "<div class=empty>" + T.noArena + "</div>";
    document.getElementById("who").innerHTML = who.map(p =>
      "<span class='p " + p.state + "'>" + emblem(p.rank >= 2 ? p.rank : 1, 24) + "<b>" + esc(p.name) + "</b><small>" +
      (p.state === "fight" ? T.fight + (p.vs ? " " + T.vs + " " + esc(p.vs) : "") : p.state === "arena" ? T.stArena : T.stOnline) + "</small></span>").join("");
  } catch (e) {}
}
live(); setInterval(live, 15000);
(async () => {
  try { ICONS = new Set(await (await fetch("icons.json")).json()); } catch (e) {}
  try {
    const info = await (await fetch("ladder_info.json")).json();
    document.getElementById("season").textContent = info.season + " · " + T.placementGames(info.placement);
    document.getElementById("tiers").innerHTML = info.tiers.map(t => "<div class=tier>" + emblem(t.code, 34) + "<div><b>" + esc(rankName(t.code)) + "</b><span>" + esc(t.top ? T.top : t.lo == null ? T.under(t.hi + 1) : t.hi == null ? T.orMore(t.lo) : t.lo + " - " + t.hi) + "</span></div></div>").join("");
  } catch (e) {}
  const rows = await (await fetch("ladder.json")).json();
  let place = 0;
  rows.forEach(p => { p.ranked = p.rank >= 2; p.place = p.ranked ? ++place : 0; });
  const games = rows.reduce((t, p) => t + p.wins + p.losses, 0) / 2;
  document.getElementById("hstats").innerHTML = "<span class=stat><b>" + rows.length + "</b> " + T.players + "</span><span class=stat><b>" + place +
    "</b> " + T.ranked + "</span><span class=stat><b>" + Math.round(games) + "</b> " + T.games + "</span>";
  const rec = p => { const n = p.wins + p.losses; return n ? Math.round(100 * p.wins / n) : 0; };
  const top = rows.filter(p => p.ranked).slice(0, 3);
  const pod = (p, i) => !p ? "<div></div>" : "<div class='pod" + (i === 0 ? " first" : "") + "' data-n=\\"" + esc(p.name) + "\\" style='--rc:" + rankColor(p.rank) + "'><span class=place>" + (i + 1) +
    "</span>" + emblem(p.rank, i === 0 ? 72 : 56) + "<div class=nm>" + esc(p.name) + "</div><div class=rn>" + esc(rankName(p.rank)) + "</div><div class=rt>" + p.rating +
    "</div><div class=rd>" + p.wins + "-" + p.losses + " &middot; " + rec(p) + "%</div><div class=fis>" + (p.fighters || []).map(fi).join("") + "</div></div>";
  document.getElementById("podium").innerHTML = top.length ? pod(top[1], 1) + pod(top[0], 0) + pod(top[2], 2) : "";
  document.getElementById("t").innerHTML = rows.map(p => {
    const sub = p.ranked ? esc(rankName(p.rank)) : T.placement + " " + Math.min(p.placed, p.placement) + "/" + p.placement +
      "<div class=prog><i style='width:" + Math.round(100 * Math.min(p.placed, p.placement) / p.placement) + "%'></i></div>";
    return "<div class=row data-n=\\"" + esc(p.name) + "\\" style='--rc:" + (rankColor(p.rank) || "var(--line)") + "'><span class=pl>" + (p.ranked ? p.place : "&ndash;") + "</span>" +
      emblem(p.ranked ? p.rank : 1, 40) + "<div class=who><b>" + esc(p.name) + "</b><span>" + sub + "</span></div>" +
      "<span class='fis fisc'>" + (p.fighters || []).map(fi).join("") + "</span>" +
      "<div class=num><b>" + (p.ranked ? p.rating : "&ndash;") + "</b><span><span class=w>" + p.wins + "</span>-<span class=l>" + p.losses + "</span></span>" +
      "<div class=bar><i style='width:" + rec(p) + "%'></i></div></div></div>";
  }).join("") || "<div class=empty>" + T.nobody + "</div>";
  document.querySelectorAll("[data-n]").forEach(x => x.onclick = () => { location.hash = encodeURIComponent(x.dataset.n); });     // (the hash change opens the profile)
  try {
    const gs = await (await fetch("ladder_games.json")).json();
    const side = (g, i) => (g.fighters ? fi(g.fighters[i]) + " " : "") + "<b class=" + (g.winner === i ? "w" : "") + ">" + esc(g.players[i]) + "</b>" +
      (g.delta ? " <span class=" + (g.delta[i] >= 0 ? "w" : "l") + ">" + (g.delta[i] >= 0 ? "+" : "") + g.delta[i] + "</span>" : "");
    document.getElementById("gs").innerHTML = gs.map(g => "<div class=set><span>" + side(g, 0) + " <span class=rd>vs</span> " + side(g, 1) +
      " <span class=rd>" + when(g.at) + (ST[g.state] ? " &middot; " + esc(ST[g.state]) : "") + "</span></span><b>" + (g.stocks || []).join(" - ") + "</b></div>").join("") ||
      "<div class=empty>" + T.noGames + "</div>";
  } catch (e) {}
  const ms = await (await fetch("ladder_matches.json")).json();
  document.getElementById("msw").hidden = !ms.length;
  document.getElementById("ms").innerHTML = ms.map(m => {
    const w = m.winner === 1 ? 0 : 1;
    return "<a class=set href='tournament/" + m.tid + "'><span><b class=" + (w === 0 ? "w" : "") + ">" + esc(m.players[0]) + "</b> vs <b class=" + (w === 1 ? "w" : "") + ">" +
      esc(m.players[1]) + "</b> <span class=rd>" + when(m.closed) + "</span></span><b>" + m.score.join(" - ") + "</b></a>";
  }).join("") || "<div class=empty>" + T.noSets + "</div>";
  const q = location.hash.slice(1); if (q) show(decodeURIComponent(q));
  admin();
})();
</script></body></html>
"""


def tourney_list_json(path):
    """/tournaments.json: the latest tournaments (names and states only; no ids of players)"""
    db = sqlite3.connect(path)
    try:
        out = []
        for tid, name, state, data in db.execute("SELECT id, name, state, data FROM tournaments WHERE data NOT LIKE '%\"kind\": \"ladder\"%' ORDER BY id DESC LIMIT 30"):
            try:
                at = int(((json.loads(data) or {}).get("rules") or {}).get("start_at") or 0)
            except (ValueError, TypeError, AttributeError):
                at = 0
            out.append({"id": tid, "name": name, "state": state, "start_at": at})   # (2026-12-05) its start time
        return out
    except sqlite3.Error:
        return []
    finally:
        db.close()


def game_charas(g):
    """a recorded game's two fighters (ui_chara ids by side; None when not known)"""
    c = g.get("chara")
    return (list(c) + [None, None])[:2] if isinstance(c, (list, tuple)) else [None, None]


# (2026-11-03) fighter icons for the tournament pages: PNG files the server's admin puts in the icons folder
# (--icons-dir; default: "icons" beside the ladder's database), named by the fighter's internal name (mario.png,
# captain.png, ...: tournament.FIGHTERS). Nothing of the game ships with this file; a missing icon shows the initials.
ICON_NAME_RE = re.compile(r"^[a-z0-9_]{1,24}$")


MEDIA_NAME_RE = re.compile(r"^[a-z0-9_-]{1,40}\.(rgba|png|dll|mp3)$")     # (dll: libopus-0.dll, the music; run.py checks its pinned SHA-256; mp3: ranked_egg.mp3, the Ranked Room easter egg)
MEDIA_MOST = 8 * 1024 * 1024


def media_list(folder):
    """(2026-12-08) {name: {"sha1", "size"}} of the pictures in the media folder: run.py fetches the ones it lacks or
    that changed and puts them beside the game's exe (the owner's logo lives on the server, not in the repository)"""
    out = {}
    try:
        names = sorted(os.listdir(folder))
    except OSError:
        return out
    for name in names:
        if not MEDIA_NAME_RE.match(name):
            continue
        try:
            with open(os.path.join(folder, name), "rb") as f:
                data = f.read(MEDIA_MOST + 1)
        except OSError:
            continue
        if len(data) <= MEDIA_MOST:
            out[name] = {"sha1": hashlib.sha1(data).hexdigest(), "size": len(data)}
    return out


def icon_list(folder):
    try:
        return sorted(f[:-4] for f in os.listdir(folder) if f.endswith(".png") and ICON_NAME_RE.match(f[:-4]))
    except OSError:
        return []


def round_title(t, br, r):
    """(2026-12-05) the round's usual name, as the web page and the game say it"""
    if t.rules.get("kind") == "ladder":
        return "Ladder set"
    if br == "G":
        return "Grand Final" if r == 1 else "Grand Final Reset"
    last = max([x["round"] for x in t.sets if x["br"] == br] or [r])
    side = "Winners " if br == "W" else "Losers "
    return side + ("Final" if r == last else "Semifinal" if r == last - 1 else "Quarterfinal" if r == last - 2 else "Round %d" % r)


def set_live(t, i, names):
    """(2026-12-05, for stream overlays) a set being played right now: game number, phase, stage, whose turn, the fighters.
    The fighters only once both have chosen (game 1 is a blind pick: an opponent could read them here otherwise)."""
    v = t.view[i]
    if v["state"] not in ("ready", "playing"):
        return None
    p = t.procs.get(str(i))
    left = t.noshow_left(i)
    out = {"game": len(((t.results.get(str(i)) or {}).get("games")) or []) + 1, "phase": "waiting", "stage": "", "stage_key": "",
           "turn": None, "struck": [], "ready": [False, False], "chars": ["", ""], "char_keys": ["", ""],
           "noshow_secs": None if left is None else left[0]}
    if p is None:
        return out
    out["game"] = p.get("game", out["game"])
    out["phase"] = p.get("phase", "")
    st = p.get("stage") or ""
    out["stage"], out["stage_key"] = tournament_mod.STAGE_NAMES.get(st, st), st
    if out["phase"] in ("strike", "ban", "pick") and p.get("turn") in (0, 1) and v["p"][p["turn"]] not in (None, tournament_mod.BYE):
        out["turn"] = names[v["p"][p["turn"]]]
    out["struck"] = [tournament_mod.STAGE_NAMES.get(x, x) for x in p.get("struck") or []]
    rd = p.get("ready") or [None, None]
    out["ready"] = [x is not None for x in rd]
    if all(x is not None for x in rd) or out["phase"] in ("go", "playing"):
        for k in (0, 1):
            c = (rd[k] or {}).get("chara")
            if isinstance(c, int):
                out["chars"][k], out["char_keys"][k] = tournament_mod.chara_name(c), tournament_mod.chara_key(c)
    return out


def tourney_json(path, tid):
    """/tournament/<id>.json: the bracket for the web page (names, never account ids)"""
    db = sqlite3.connect(path)
    try:
        row = db.execute("SELECT data FROM tournaments WHERE id = ?", (tid,)).fetchone()
    except sqlite3.Error:
        row = None
    finally:
        db.close()
    if row is None:
        return None
    t = tournament_mod.Tournament.from_dict(json.loads(row[0]))
    names = [e["name"] for e in t.entrants]
    sets = []
    for i, st in enumerate(t.sets):
        v = t.view[i]
        r = t.results.get(str(i)) or {}
        seeds = [None if x in (None, tournament_mod.BYE) else x + 1 for x in v["p"]]
        # (2026-12-05, for JABS) where each side comes from: the set whose winner / loser goes there (null: seeded
        # straight in, or a bye); kept after the side fills, so the bracket's lines can be drawn before the players are known
        srcs = [{"set_id": x[1], "outcome": "winner" if x[0] == "W" else "loser"} if x[0] in ("W", "L") else None for x in st["src"]]
        byes = [x == tournament_mod.BYE for x in v["p"]]
        wslot = v["p"].index(v["winner"]) if v["winner"] not in (None, tournament_mod.BYE) and v["winner"] in v["p"] else None
        sc = t.score(i)
        sets.append({"id": i, "bracket": st["br"], "round": st["round"], "round_name": round_title(t, st["br"], st["round"]), "seeds": seeds,
                     "live": set_live(t, i, names),
                     "state": v["state"], "bo": v["bo"],
                     "score": [None if v["p"][k] in (None, tournament_mod.BYE) else sc[k] for k in (0, 1)],
                     "slot_sources": srcs, "byes": byes, "winner_slot": wslot,
                     "by": r.get("by", ""), "featured": t.featured(i),
                     # 2.6: waits for the organizer (a dispute, a problem, held); the set's history
                     "flag": bool(r.get("flag")) or (t.procs.get(str(i)) or {}).get("phase") == "review",
                     "review": ((t.procs.get(str(i)) or {}).get("review") or {}).get("why", "") if (t.procs.get(str(i)) or {}).get("phase") == "review" else
                               ("game cut (%s): the players choose, %d s left" % ((t.procs.get(str(i)) or {}).get("cut", {}).get("why", ""), t.cut_left(i) or 0))
                               if (t.procs.get(str(i)) or {}).get("phase") == "cut" else "",
                     "log": [x[1] for x in (r.get("log") or [])[-6:]],
                     "players": [None if x is None else "(bye)" if x == tournament_mod.BYE else names[x] for x in v["p"]],
                     "winner": None if v["winner"] in (None, tournament_mod.BYE) else names[v["winner"]],
                     # (2026-11-03) game by game: the stage and the two fighters (by side), for the set's window on the page
                     "games": [{"winner": g.get("winner"),
                                "stage": tournament_mod.STAGE_NAMES.get(g.get("stage") or "", g.get("stage") or ""),
                                "chars": [tournament_mod.chara_name(x) if isinstance(x, int) else "" for x in game_charas(g)],
                                "keys": [tournament_mod.chara_key(x) if isinstance(x, int) else "" for x in game_charas(g)]}
                               for g in r.get("games", [])]})
    return {"id": t.id, "name": t.name, "state": t.state, "organizer": t.rules.get("organizer_name", ""), "kind": t.rules.get("kind", ""),
            "seed_mode": t.seed_mode, "start_at": t.rules.get("start_at") or 0,
            "mods": [t.rules.get("mod_names", {}).get(m, "?") for m in t.rules.get("mods", [])],      # 2.9
            "rules": {k: t.rules.get(k) for k in ("bo", "bo_top8", "bo_finals", "bans", "stocks", "checkin", "rated", "noshow", "noshow_first", "turn_for")},
            "prizes": t.rules.get("prizes") or [], "announce": not t.rules.get("no_ad"),      # (2026-12-08) rating points of the top 3; its banner
            "prizes_paid": (t.rules.get("prizes_paid") or {}).get("who", []),
            "stages": {"starters": [tournament_mod.STAGE_NAMES.get(x, x) for x in t.rules["starters"]],
                       "counterpicks": [tournament_mod.STAGE_NAMES.get(x, x) for x in t.rules["counterpicks"]]},
            "entrants": [{"seed": i + 1, "name": e["name"], "dq": e["dq"], "in": bool(e.get("in")),
                          "rating": None if e["rating"] is None else int(e["rating"])} for i, e in enumerate(t.entrants)],
            "sets": sets, "standings": [{"place": pl, "name": names[e]} for pl, e in t.standings()] if t.sets else [],
            "version": t.version, "now": int(time.time())}


def tourney_current_id(path):
    """(2026-12-05) the tournament an overlay follows: the one running (the newest), else the next one to start, else the last one"""
    db = sqlite3.connect(path)
    try:
        rows = db.execute("SELECT id, state, data FROM tournaments WHERE data NOT LIKE '%\"kind\": \"ladder\"%' ORDER BY id DESC LIMIT 50").fetchall()
    except sqlite3.Error:
        rows = []
    finally:
        db.close()
    for want in (("running",), ("checkin", "signup")):
        for tid, state, _ in rows:
            if state in want:
                return tid
    for tid, state, _ in rows:
        if state == "done":
            return tid
    return None


def tourney_scoreboard(doc):
    """(2026-12-05) /tournament/<id>/scoreboard.json: the one set for a stream's scoreboard: the one the organizer
    put on stream (featured), else a set being played (the latest round first)"""
    pick = [s for s in doc["sets"] if s["live"] and s["featured"]] or \
           sorted([s for s in doc["sets"] if s["live"]], key=lambda s: (s["bracket"] == "G", s["live"]["phase"] == "playing", s["round"]), reverse=True)
    out = {"tournament": doc["name"], "tournament_id": doc["id"], "state": doc["state"], "version": doc["version"], "now": doc["now"], "set": None}
    if pick:
        s = pick[0]
        rating = {e["name"]: e["rating"] for e in doc["entrants"]}
        out["set"] = {"id": s["id"], "round_name": s["round_name"], "bo": s["bo"], "game": s["live"]["game"], "phase": s["live"]["phase"],
                      "stage": s["live"]["stage"], "stage_key": s["live"]["stage_key"], "featured": s["featured"],
                      "players": [{"name": s["players"][k], "seed": s["seeds"][k], "rating": rating.get(s["players"][k]), "score": s["score"][k],
                                   "char": s["live"]["chars"][k], "char_key": s["live"]["char_keys"][k]} for k in (0, 1)]}
    return out


API_PAGE = """<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>SSBU tournaments: data for overlays</title>
<style>body{font:15px/1.5 system-ui,sans-serif;max-width:860px;margin:0 auto;padding:24px 16px;color:#1d1d1b}
code,pre{background:#f1f1ee;border-radius:5px;padding:1px 5px}pre{padding:10px;overflow-x:auto}h2{margin-top:26px}</style></head><body>
<h1>Tournament data (JSON) for stream overlays</h1>
<p>Every address below is public, read-only, answers JSON and allows any web page (CORS <code>*</code>). Ask once a second at most:
the field <code>version</code> grows every time the tournament changes, so an overlay redraws only when it changed.
Times are Unix seconds (UTC). Players are given by their name only.</p>
<h2>GET /tournaments.json</h2><p>The latest 30 tournaments: <code>[{id, name, state, start_at}]</code>.
<code>state</code>: <code>signup</code>, <code>checkin</code>, <code>running</code>, <code>done</code>, <code>cancelled</code>.</p>
<h2>GET /tournaments/current.json</h2><p>The whole tournament (same as below) of the one running now; with none running, the next one to start; else the last one.</p>
<h2>GET /tournament/&lt;id&gt;.json</h2><p>Everything about one tournament:</p>
<pre>{id, name, state, organizer, start_at, version, now,
 rules: {bo, bo_top8, bo_finals, bans, stocks, checkin, rated, noshow, noshow_first, turn_for},
 stages: {starters: [..], counterpicks: [..]},
 entrants: [{seed, name, rating, dq, in}],
 sets: [{id, bracket ("W" winners, "L" losers, "G" grand final), round, round_name ("Winners Semifinal"...),
         state ("waiting", "ready", "playing", "done", "forfeit", "bye", "skipped"), bo, score: [a, b] (null for a side not known yet),
         players: [a, b], seeds: [a, b] (a player's seed never changes once the bracket is made), winner, winner_slot (0, 1 or null),
         slot_sources: [a, b], each null (seeded straight in) or {set_id, outcome ("winner" or "loser")}: the set that sends
           its winner / loser to that side; it stays after the side fills,
         byes: [a, b] (true: that side is a bye, not a player still to come),
         by ("noshow", "organizer", "left"... when not played), featured (on stream), flag (waits for the organizer), log: [..],
         games: [{winner (0 or 1), stage, chars: [a, b], keys: [a, b]}],
         live: null, or while it is being played {game, phase ("strike", "ban", "pick", "chars", "go", "playing", "review"),
               stage, stage_key, turn (the player to strike/ban/pick), struck: [..], ready: [a, b],
               chars: [a, b], char_keys: [a, b] (once both chose), noshow_secs (time left to show up, or null)}}],
 standings: [{place, name}]}</pre>
<h2>GET /tournament/&lt;id&gt;/scoreboard.json and /tournaments/current/scoreboard.json</h2>
<p>Only the set for a scoreboard: the one the organizer put on stream (the "featured" button on the tournament's page), else one being played:</p>
<pre>{tournament, tournament_id, state, version, now,
 set: null or {id, round_name, bo, game, phase, stage, stage_key, featured,
               players: [{name, seed, rating, score, char, char_key}, {...}]}}</pre>
<h2>Fighter icons</h2><p><code>/icons/&lt;char_key&gt;.png</code>, when the server has them.</p>
</body></html>
"""


TOURNEY_PAGE = """<!doctype html>
<html lang="es"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>SSBU torneos</title>
<style>
:root { --bg: #f6f6f4; --fg: #1d1d1b; --muted: #6b6b66; --line: #ddddd6; --card: #ffffff; --accent: #c2410c; --win: #15803d; --bad: #b91c1c; }
@media (prefers-color-scheme: dark) { :root { --bg: #161615; --fg: #ecece8; --muted: #9a9a93; --line: #2e2e2b; --card: #1f1f1d; --accent: #fb923c; --win: #4ade80; --bad: #f87171; } }
* { box-sizing: border-box; }
body { margin: 0; background: var(--bg); color: var(--fg); font: 15px/1.45 system-ui, sans-serif; }
main { max-width: 1200px; margin: 0 auto; padding: 24px 16px; }
h1 { font-size: 22px; margin: 0 0 4px; } h2 { font-size: 17px; margin: 22px 0 8px; } p.sub { color: var(--muted); margin: 0 0 16px; }
a { color: var(--accent); } .row { display: flex; gap: 14px; overflow-x: auto; padding-bottom: 8px; }
.col { min-width: 190px; display: flex; flex-direction: column; justify-content: space-around; gap: 10px; }
.col h3 { font-size: 12px; color: var(--muted); margin: 0; font-weight: 600; text-transform: uppercase; letter-spacing: .04em; }
.set { background: var(--card); border: 1px solid var(--line); border-radius: 8px; overflow: hidden; }
.set div.p { display: flex; justify-content: space-between; padding: 5px 9px; gap: 8px; } .set div.p + div.p { border-top: 1px solid var(--line); }
.set .w { color: var(--win); font-weight: 600; } .set .tbd { color: var(--muted); } .set.live { border-color: var(--accent); }
.set .org { display: flex; gap: 4px; padding: 4px 6px; border-top: 1px dashed var(--line); flex-wrap: wrap; }
.n { font-variant-numeric: tabular-nums; } ol { padding-left: 22px; } li.dq { color: var(--muted); text-decoration: line-through; }
button, select, input { font: inherit; color: inherit; background: var(--card); border: 1px solid var(--line); border-radius: 6px; padding: 4px 9px; }
button { cursor: pointer; } button:hover { border-color: var(--accent); } button.main { background: var(--accent); color: #fff; border-color: var(--accent); }
button.small { font-size: 12px; padding: 2px 6px; }
.panel { background: var(--card); border: 1px solid var(--line); border-radius: 10px; padding: 12px 14px; margin: 14px 0; }
.panel .chip { background: #3a2f10; border: 1px solid #c9962b; color: #ffd27a; border-radius: 999px; padding: 1px 9px; font-size: 12px; }
.prz { color: #ffd27a; font-size: 15px; }
.panel h2 { margin-top: 0; } .grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(170px, 1fr)); gap: 8px 14px; }
.grid label { display: flex; flex-direction: column; gap: 3px; font-size: 13px; color: var(--muted); }
.msg { margin: 8px 0 0; } .msg.err { color: var(--bad); } .msg.ok { color: var(--win); }
table.ent { border-collapse: collapse; width: 100%; } table.ent td, table.ent th { padding: 5px 6px; border-bottom: 1px solid var(--line); text-align: left; }
table.ent th { font-size: 12px; color: var(--muted); } .tag { font-size: 12px; padding: 1px 6px; border-radius: 999px; border: 1px solid var(--line); }
.tag.in { color: var(--win); border-color: var(--win); } .tag.out { color: var(--muted); }
.set.open { cursor: pointer; } .set.open:hover { border-color: var(--accent); }
.set .more { font-size: 11px; color: var(--muted); padding: 2px 9px 4px; border-top: 1px solid var(--line); }
dialog#gd { border: 1px solid var(--line); border-radius: 12px; background: var(--card); color: var(--fg); padding: 0; width: min(560px, calc(100vw - 32px)); }
dialog#gd::backdrop { background: rgba(0, 0, 0, .55); }
#gd .hd { display: flex; justify-content: space-between; align-items: flex-start; gap: 10px; padding: 14px 16px 10px; border-bottom: 1px solid var(--line); }
#gd .hd h3 { margin: 0; font-size: 17px; } #gd .hd p { margin: 2px 0 0; color: var(--muted); font-size: 13px; }
#gd .bd { padding: 10px 16px 16px; max-height: 70vh; overflow-y: auto; }
#gd .g { display: grid; grid-template-columns: 56px 1fr; gap: 4px 12px; padding: 10px 0; border-bottom: 1px solid var(--line); }
#gd .g:last-child { border-bottom: 0; } #gd .gn { font-size: 12px; color: var(--muted); font-weight: 600; text-transform: uppercase; }
#gd .stage { font-weight: 600; } #gd .fx { display: flex; justify-content: space-between; gap: 8px; }
#gd .fx span { flex: 1; } #gd .fx span:last-child { text-align: right; } #gd .fx .w { color: var(--win); font-weight: 600; }
#gd .fx small { display: block; color: var(--muted); font-weight: 400; } #gd .fx .w small:after { content: " \\2713"; color: var(--win); }
#gd .none { color: var(--muted); }
.fi { display: inline-flex; align-items: center; justify-content: center; flex: none; width: 22px; height: 22px; border-radius: 50%;
      color: #fff; font-size: 10px; font-weight: 700; letter-spacing: -.02em; margin-right: 6px; vertical-align: middle;
      box-shadow: inset 0 0 0 1px rgba(255, 255, 255, .25); }
.set div.p > span:first-child { display: inline-flex; align-items: center; min-width: 0; }
#gd .fx > span { display: flex; align-items: center; gap: 0; } #gd .fx > span:last-child { flex-direction: row-reverse; text-align: right; }
#gd .fx > span:last-child .fi { margin: 0 0 0 6px; } #gd .fx .fi { width: 30px; height: 30px; font-size: 12px; }
img.fi { background: transparent; box-shadow: none; border-radius: 0; object-fit: contain; }
.fis { display: inline-flex; gap: 3px; margin-left: 7px; vertical-align: middle; } .fis .fi { margin: 0; width: 20px; height: 20px; font-size: 9px; }
li { margin: 3px 0; }
</style></head><body><main><div id="login"></div><div id="m"><p class="sub">Cargando...</p></div></main>
<dialog id="gd"><div class="hd"><div><h3 id="gd_t"></h3><p id="gd_s"></p></div><button id="gd_x" aria-label="Cerrar">&times;</button></div><div class="bd" id="gd_b"></div></dialog><script>
const esc = s => String(s == null ? "" : s).replace(/[&<>"']/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
const m = document.getElementById("m"), lg = document.getElementById("login");
const parts = location.pathname.split("/").filter(Boolean), last = parts[parts.length - 1], id = /^[0-9]+$/.test(last) ? last : null;
const base = id ? "../" : "";
const B32 = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
function codeBytes(code) {
  let t = String(code || "").trim().toUpperCase(); if (t.startsWith("SSBU")) t = t.slice(4);
  let acc = 0, bits = 0; const out = [];
  for (let ch of t) {
    if (ch === "-" || ch.charCodeAt(0) <= 32) continue;
    ch = ch === "O" ? "0" : (ch === "I" || ch === "L") ? "1" : ch;
    const v = B32.indexOf(ch); if (v < 0) return null;
    acc = ((acc << 5) | v) & 0xffff; bits += 5;
    if (bits >= 8) { out.push((acc >> (bits - 8)) & 255); bits -= 8; }
  }
  if (out.length !== 50 || bits) return null;
  const h = sha256(out.slice(0, 48)); if (h[0] !== out[48] || h[1] !== out[49]) return null;
  return out;
}
function sha256(bytes) {
  const K = [0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
    0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,
    0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,
    0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,
    0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2];
  const H = [0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19];
  const m = bytes.slice(); const n = m.length; m.push(0x80); while (m.length % 64 !== 56) m.push(0);
  const hi = Math.floor(n / 0x20000000), lo = (n * 8) >>> 0;
  m.push((hi >>> 24) & 255, (hi >>> 16) & 255, (hi >>> 8) & 255, hi & 255, (lo >>> 24) & 255, (lo >>> 16) & 255, (lo >>> 8) & 255, lo & 255);
  const r = (x, k) => (x >>> k) | (x << (32 - k)), w = new Array(64);
  for (let o = 0; o < m.length; o += 64) {
    for (let i = 0; i < 16; i++) w[i] = (m[o + 4 * i] << 24) | (m[o + 4 * i + 1] << 16) | (m[o + 4 * i + 2] << 8) | m[o + 4 * i + 3];
    for (let i = 16; i < 64; i++) {
      const s0 = r(w[i - 15], 7) ^ r(w[i - 15], 18) ^ (w[i - 15] >>> 3), s1 = r(w[i - 2], 17) ^ r(w[i - 2], 19) ^ (w[i - 2] >>> 10);
      w[i] = (w[i - 16] + s0 + w[i - 7] + s1) | 0;
    }
    let [a, b, c, d, e, f, g, h] = H;
    for (let i = 0; i < 64; i++) {
      const t1 = (h + (r(e, 6) ^ r(e, 11) ^ r(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i]) | 0;
      const t2 = ((r(a, 2) ^ r(a, 13) ^ r(a, 22)) + ((a & b) ^ (a & c) ^ (b & c))) | 0;
      h = g; g = f; f = e; e = (d + t1) | 0; d = c; c = b; b = a; a = (t1 + t2) | 0;
    }
    H[0] = (H[0] + a) | 0; H[1] = (H[1] + b) | 0; H[2] = (H[2] + c) | 0; H[3] = (H[3] + d) | 0;
    H[4] = (H[4] + e) | 0; H[5] = (H[5] + f) | 0; H[6] = (H[6] + g) | 0; H[7] = (H[7] + h) | 0;
  }
  const out = []; H.forEach(x => out.push((x >>> 24) & 255, (x >>> 16) & 255, (x >>> 8) & 255, x & 255)); return out;
}
function hmac256(key, msg) {
  let k = key.slice(); if (k.length > 64) k = sha256(k); while (k.length < 64) k.push(0);
  const ip = k.map(x => x ^ 0x36), op = k.map(x => x ^ 0x5c);
  return sha256(op.concat(sha256(ip.concat(msg))));
}
const hex = b => b.map(x => x.toString(16).padStart(2, "0")).join("");
let tok = "", me = null, msg = "", msgOk = false, timer = null;
try { tok = localStorage.getItem("ssbu_org_token") || ""; } catch (e) {}
const ST = {signup: "inscripciones abiertas", checkin: "check-in abierto", running: "en juego", done: "terminado", cancelled: "cancelado"};
async function api(path, args) {
  const r = await fetch(base + "api/" + path, {method: "POST", headers: {"Content-Type": "application/json", "Authorization": "Bearer " + tok},
                                              body: JSON.stringify(args || {})});
  return r.json();
}
async function act(action, args) {
  const r = await api("tournament/" + (action === "create" ? "new" : id) + "/" + action, args);
  msg = r.error || "Hecho."; msgOk = !r.error;
  if (r.error && /log in again/.test(r.error)) { logout(); }
  await load();
  return r;
}
function logout() { tok = ""; me = null; try { localStorage.removeItem("ssbu_org_token"); } catch (e) {} showLogin(); }
async function login() {
  const b = codeBytes(document.getElementById("code").value);
  if (!b) { document.getElementById("lmsg").textContent = "Ese no es un código de cuenta (F1 > Online > Account code > Copy)."; return; }
  const n = await api("nonce", {}); if (n.error) { document.getElementById("lmsg").textContent = n.error; return; }
  const enc = Array.from(new TextEncoder().encode(n.nonce));
  const r = await api("login", {id: hex(b.slice(0, 16)), nonce: n.nonce, proof: hex(hmac256(b.slice(16, 48), enc))});
  if (r.error) { document.getElementById("lmsg").textContent = r.error; return; }
  tok = r.token; me = r; try { localStorage.setItem("ssbu_org_token", tok); } catch (e) {}
  showLogin(); load();
}
function showLogin() {
  if (me) { lg.innerHTML = "<p class=sub>Organizador: <b>" + esc(me.name) + "</b> &middot; <a href='#' id=lo>salir</a></p>";
            document.getElementById("lo").onclick = e => { e.preventDefault(); logout(); load(); }; return; }
  lg.innerHTML = "<details class=panel><summary><b>Entrar como organizador</b></summary><p class=sub>Pega tu código de cuenta (en el juego: F1 &gt; Online &gt; Account code &gt; Copy). " +
    "El código no se envía: el navegador solo firma una prueba con él.</p><input id=code style='width:100%' placeholder='SSBU-XXXXXXXX-...'> <p><button class=main id=lb>Entrar</button></p><p class='msg err' id=lmsg></p></details>";
  document.getElementById("lb").onclick = login;
}
function msgHtml() { return msg ? "<p class='msg " + (msgOk ? "ok" : "err") + "'>" + esc(msg) + "</p>" : ""; }
// (2026-11-03) the fighter's badge: its initials on a colour of its own (no game art on this public page)
let ICONS = new Set(), NKEY = {};                  // the icons the server has (icons.json), fighter name -> internal name
function fi(name) {
  if (!name) return "";
  const k = NKEY[name];
  if (k && ICONS.has(k)) return "<img class='fi img' src='" + base + "icons/" + k + ".png' alt='" + esc(name) + "' title='" + esc(name) + "'>";
  const w = name.replace(/[^A-Za-z0-9 ]/g, " ").trim().split(/\\s+/).filter(Boolean);
  const ini = w.length > 1 ? w[0][0] + w[1][0] : (w[0] || "?").slice(0, 2);
  let h = 0; for (const c of name) h = (h * 31 + c.charCodeAt(0)) % 360;
  return "<span class=fi style='background:hsl(" + h + " 55% 42%)' title='" + esc(name) + "'>" + esc(ini.charAt(0).toUpperCase() + ini.slice(1)) + "</span>";
}
function setChars(s, i) {                            // every fighter side i used in set s, in the order first used
  const out = []; (s.games || []).forEach(g => { const c = g.chars && g.chars[i]; if (c && !out.includes(c)) out.push(c); });
  return out.map(fi).join("");
}
function mains(t) {                                   // every fighter each player used in this tournament, the most played first
  const n = {};
  t.sets.forEach(s => (s.games || []).forEach(g => [0, 1].forEach(i => {
    const p = s.players[i], c = g.chars && g.chars[i]; if (!p || !c) return;
    (n[p] = n[p] || {})[c] = (n[p][c] || 0) + 1; })));
  const out = {}; for (const p in n) out[p] = Object.keys(n[p]).sort((a, b) => n[p][b] - n[p][a]);
  return out;
}
function card(s, t, org) {
  if (s.state === "skipped") return "";
  const row = i => { const p = s.players[i]; return "<div class='p " + (p == null ? "tbd" : s.winner && s.winner === p ? "w" : "") + "'><span>" +
    esc(p == null ? "-" : p) + "<span class=fis>" + setChars(s, i) + "</span></span><span class=n>" + (s.state === "done" || s.state === "playing" ? s.score[i] : "") + "</span></div>"; };
  let tools = "";
  if (org && t.state === "running" && s.players[0] != null && s.players[1] != null && s.players[0] !== "(bye)" && s.players[1] !== "(bye)" &&
      ["ready", "playing", "done", "forfeit"].includes(s.state)) {
    tools = "<div class=org><button class=small data-set=" + s.id + " data-w=0>Ganó " + esc(s.players[0]) + "</button><button class=small data-set=" + s.id +
            " data-w=1>Ganó " + esc(s.players[1]) + "</button>" + (s.state === "done" ? "<button class=small data-set=" + s.id + " data-w=-1>Jugar de nuevo</button>" : "") +
            (s.state !== "done" && s.state !== "forfeit" ? "<button class=small data-feat=" + s.id + ">" + (s.featured ? "Quitar del stream" : "En stream") + "</button>" : "") + "</div>";
  }
  const staff = org || !!(window.ME && (t.mods || []).some(m => m.toLowerCase() === window.ME.toLowerCase()));      // 2.9: the mods too
  if (staff && t.state === "running" && (s.flag || /^game cut/.test(s.review || ""))) {      // 2.6: a dispute / a problem / held / (2.9) a cut game: the staff decides the game
    tools += "<div class=org style='background:#4a3410'><b>Necesita tu decisión</b>" + (s.review ? ": " + esc(s.review) : "") +
             "<br>" + (s.log || []).slice(-3).map(esc).join("<br>") +
             "<br><button class=small data-dec=" + s.id + " data-side=0>Game para " + esc(s.players[0]) + "</button><button class=small data-dec=" + s.id +
             " data-side=1>Game para " + esc(s.players[1]) + "</button><button class=small data-dec=" + s.id + " data-side=-1>Repetir el game</button></div>";
  } else if (staff && t.state === "running" && (s.state === "ready" || s.state === "playing")) tools += "<div class=org><button class=small data-hold=" + s.id + ">Pausar el set</button></div>";
  const by = (s.by === "noshow" ? " (no se presentó)" : s.by === "organizer" ? " (organizador)" : "") + (s.featured ? " - en stream, arena " + s.featured : "");
  const n = (s.games || []).length;
  const more = n ? "<div class=more>" + n + (n === 1 ? " game" : " games") + " &middot; ver escenarios y personajes</div>" : "";
  return "<div class='set" + (s.state === "playing" || s.state === "ready" ? " live" : "") + (n ? " open' data-gd=" + s.id : "'") +
         " title='mejor de " + s.bo + by + "'>" + row(0) + row(1) + more + tools + "</div>";
}
function bracket(t, br, title, org) {
  const sets = t.sets.filter(s => s.bracket === br && s.players[0] !== "(bye)" && s.players[1] !== "(bye)");
  if (!sets.length) return "";
  const rounds = [...new Set(sets.map(s => s.round))].sort((a, b) => a - b);
  return "<h2>" + title + "</h2><div class=row>" + rounds.map(r => "<div class=col><h3>" + roundTitle(t, br, r) +
    "</h3>" + sets.filter(s => s.round === r).map(s => card(s, t, org)).join("") + "</div>").join("") + "</div>";
}
function whenTxt(t) {           // (2026-12-05) a start time, in the reader's own time
  if (!t.start_at || (t.state !== "signup" && t.state !== "checkin")) return "";
  return " &middot; empieza " + esc(new Date(t.start_at * 1000).toLocaleString("es", {weekday: "long", day: "numeric", month: "long", hour: "numeric", minute: "2-digit"}));
}
function createForm() {
  if (!me) return "";
  const bo = (n, v) => "<label>" + n + "<select id=" + v[0] + ">" + [1, 3, 5, 7].map(x => "<option" + (x === v[1] ? " selected" : "") + ">" + x + "</option>").join("") + "</select></label>";
  return "<details class=panel><summary><b>Crear un torneo</b></summary><p class=sub>Ten el juego abierto y conectado a este servidor: el torneo se crea para tu versión del juego.</p><div class=grid>" +
    "<label>Nombre<input id=f_name maxlength=40></label>" + bo("Sets (mejor de)", ["f_bo", 3]) + bo("Top 8 (mejor de)", ["f_b8", 5]) + bo("Finales (mejor de)", ["f_bf", 5]) +
    "<label>Bans desde el game 2<select id=f_bans>" + [0, 1, 2, 3, 4].map(x => "<option" + (x === 3 ? " selected" : "") + ">" + x + "</option>").join("") + "</select></label>" +
    "<label>Stocks<select id=f_stocks>" + [1, 2, 3, 4, 5].map(x => "<option" + (x === 3 ? " selected" : "") + ">" + x + "</option>").join("") + "</select></label>" +
    "<label>Check-in<select id=f_ci><option value=1 selected>Sí</option><option value=0>No</option></select></label>" +
    "<label>Cuenta para el ladder<select id=f_rated><option value=1 selected>Sí</option><option value=0>No</option></select></label>" +
    "<label>Empieza (día y hora; vacío: lo empiezas tú)<input id=f_start type=datetime-local></label>" +
    "<label>Primer set: tiempo para presentarse (minutos)<input id=f_nf type=number min=0 value=15></label>" +
    "<label>Sets siguientes: tiempo para presentarse (minutos)<input id=f_ns type=number min=0 value=5></label>" +
    "<label>Tiempo para tachar (segundos)<input id=f_tf type=number min=0 value=60></label>" +
    "<label>Premio 1º (puntos de ranking; vacío: sin premio)<input id=f_p1 type=number min=0 max=500></label>" +
    "<label>Premio 2º (puntos)<input id=f_p2 type=number min=0 max=500></label>" +
    "<label>Premio 3º (puntos)<input id=f_p3 type=number min=0 max=500></label>" +
    "<label>Banner en el juego (con hora de inicio)<select id=f_ad><option value=1 selected>Sí</option><option value=0>No</option></select></label>" +
    "</div><p><button class=main id=f_go>Crear</button></p></details>";
}
// (2026-12-08, owner: "the banner reusable for other announcements") the main menu's banners: the organizers write them here
const AD_STYLES = [["gold", "Dorado"], ["red", "Rojo"], ["blue", "Azul"], ["green", "Verde"], ["purple", "Morado"]];
const AD_ART = [["", "Ninguno"], ["stage:battle_field", "Battlefield"], ["stage:end", "Final Destination"], ["stage:animal_village", "Smashville"],
                ["stage:poke_stadium2", "Pokemon Stadium 2"], ["stage:animal_city", "Town and City"], ["stage:battle_field_s", "Small Battlefield"],
                ["stage:poke_kalos", "Kalos"], ["stage:trail_castle", "Hollow Bastion"]];
function adWhen(x) { return x ? new Date(x * 1000).toLocaleString("es", {weekday: "long", day: "numeric", month: "long", hour: "numeric", minute: "2-digit"}) : ""; }
function adsPanel(r, l) {
  if (!r || r.error) return "";
  const row = (ad, own) => "<li><b>" + esc(ad.title) + "</b>" + (ad.sub ? " &mdash; " + esc(ad.sub) : "") + (ad.chips || []).map(c => " <span class=chip>" + esc(c) + "</span>").join("") +
    (ad.when ? " &middot; " + esc(adWhen(ad.when)) : "") + (ad.until ? " &middot; hasta " + esc(adWhen(ad.until)) : "") +
    (own ? (ad.live ? "" : " &middot; <i>ya no sale</i>") + " <button class=small data-adedit=" + ad.id + ">Editar</button> <button class=small data-addel=" + ad.id + ">Quitar</button>"
         : " &middot; <i>del torneo (se cambia en su página)</i>") + "</li>";
  const open = l.filter(t => t.state === "signup" || t.state === "checkin");
  return "<details class=panel" + (r.ads.length || r.auto.length ? " open" : "") + "><summary><b>Anuncios en el juego</b> (banner del menú principal)</summary>" +
    "<p class=sub>Salen a todos en el menú principal, uno tras otro (máximo 3, el más próximo primero). Un torneo con hora de inicio pone el suyo solo.</p>" +
    "<ul>" + r.auto.map(ad => row(ad, false)).join("") + r.ads.map(ad => row(ad, true)).join("") + "</ul>" +
    "<div class=grid><input id=a_id type=hidden>" +
    "<label>Título (grande)<input id=a_title maxlength=48></label><label>Texto debajo<input id=a_sub maxlength=90></label>" +
    "<label>Recuadro 1<input id=a_c1 maxlength=28></label><label>Recuadro 2<input id=a_c2 maxlength=28></label><label>Recuadro 3<input id=a_c3 maxlength=28></label>" +
    "<label>Fecha y hora (sale en la hora de cada jugador, con cuenta atrás; vacío: sin hora)<input id=a_when type=datetime-local></label>" +
    "<label>Sale hasta (vacío: hasta 2 h después de la hora, o siempre)<input id=a_until type=datetime-local></label>" +
    "<label>Color<select id=a_style>" + AD_STYLES.map(x => "<option value=" + x[0] + ">" + x[1] + "</option>").join("") + "</select></label>" +
    "<label>Imagen de fondo<select id=a_art>" + AD_ART.map(x => "<option value='" + x[0] + "'>" + x[1] + "</option>").join("") + "</select></label>" +
    "<label>Torneo (el banner dice cómo inscribirse)<select id=a_tid><option value=0>Ninguno</option>" + open.map(t => "<option value=" + t.id + ">" + esc(t.name) + "</option>").join("") + "</select></label>" +
    "</div><p><button class=main id=a_go>Guardar anuncio</button> <button class=small id=a_new>Nuevo</button></p></details>";
}
function wireAds(l) {
  const b = document.getElementById("a_go"); if (!b) return;
  const g = x => document.getElementById(x), loc = x => { if (!x) return ""; const d = new Date(x * 1000), p = n => String(n).padStart(2, "0");
    return d.getFullYear() + "-" + p(d.getMonth() + 1) + "-" + p(d.getDate()) + "T" + p(d.getHours()) + ":" + p(d.getMinutes()); };
  const ep = x => x ? Math.floor(new Date(x).getTime() / 1000) : 0;
  const send = async (action, args) => { const r = await api("tournament/ads/" + action, args); msg = r.error || "Hecho."; msgOk = !r.error; await load(); };
  b.onclick = () => send("save", {id: +g("a_id").value || 0, title: g("a_title").value, sub: g("a_sub").value, chips: [g("a_c1").value, g("a_c2").value, g("a_c3").value],
                                  when: ep(g("a_when").value), until: ep(g("a_until").value), style: g("a_style").value, art: g("a_art").value, tid: +g("a_tid").value});
  g("a_new").onclick = () => ["a_id", "a_title", "a_sub", "a_c1", "a_c2", "a_c3", "a_when", "a_until"].forEach(x => g(x).value = "");
  document.querySelectorAll("[data-addel]").forEach(x => x.onclick = () => { if (confirm("¿Quitar este anuncio?")) send("delete", {id: +x.dataset.addel}); });
  document.querySelectorAll("[data-adedit]").forEach(x => x.onclick = async () => {
    const r = await api("tournament/ads/list", {}), ad = (r.ads || []).find(a => a.id === +x.dataset.adedit); if (!ad) return;
    g("a_id").value = ad.id; g("a_title").value = ad.title; g("a_sub").value = ad.sub || ""; ["a_c1", "a_c2", "a_c3"].forEach((k, i) => g(k).value = (ad.chips || [])[i] || "");
    g("a_when").value = loc(ad.when); g("a_until").value = loc(ad.until); g("a_style").value = ad.style; g("a_art").value = ad.art || ""; g("a_tid").value = ad.tid || 0;
    g("a_title").scrollIntoView({block: "center"});
  });
}
function wireCreate() {
  const b = document.getElementById("f_go"); if (!b) return;
  const v = x => document.getElementById(x).value;
  b.onclick = async () => {
    const r = await act("create", {name: v("f_name"), bo: +v("f_bo"), bo_top8: +v("f_b8"), bo_finals: +v("f_bf"), bans: +v("f_bans"), stocks: +v("f_stocks"),
                                   checkin: v("f_ci") === "1", rated: v("f_rated") === "1", noshow: Math.round(+v("f_ns") * 60),
                                   noshow_first: Math.round(+v("f_nf") * 60), turn_for: +v("f_tf"),
                                   start_at: v("f_start") ? Math.floor(new Date(v("f_start")).getTime() / 1000) : 0,
                                   prizes: [v("f_p1"), v("f_p2"), v("f_p3")].map(x => +x || 0), announce: v("f_ad") === "1"});
    if (r.id) location.href = base + "tournament/" + r.id;
  };
}
function orgPanel(t) {
  const btn = (a, label, cls) => "<button class='" + (cls || "") + "' data-a=" + a + ">" + label + "</button> ";
  let h = "<div class=panel><h2>Organizar</h2>";
  if (t.state === "signup") {
    h += "<p class=sub>Los jugadores se inscriben desde el juego (aparece un aviso al abrirlo). " + (t.rules.checkin ?
         "Abre el check-in unos 30 minutos antes: quien no confirme queda fuera al empezar." : "Sin check-in: juegan todos los inscritos.") + "</p>";
    if (t.rules.checkin) h += btn("open_checkin", "Abrir check-in", "main");
    h += btn("start", "Empezar el torneo" + (t.rules.checkin ? " (sin check-in)" : ""), t.rules.checkin ? "" : "main");
  } else if (t.state === "checkin") {
    const n = t.entrants.filter(e => e.in).length;
    h += "<p class=sub>Check-in abierto: " + n + " de " + t.entrants.length + " confirmaron. Al empezar, quien no confirmó queda fuera.</p>" +
         btn("start", "Empezar el torneo con " + n + " jugadores", "main");
  } else if (t.state === "running") {
    h += "<p class=sub>Los sets se juegan solos. En el bracket puedes marcar un resultado o pedir que un set se juegue de nuevo; en Jugadores, descalificar (DQ).</p>";
  }
  if (t.state === "signup" || t.state === "checkin") {
    h += " Seeding: <select id=sm>" + [["rating", "por rating"], ["random", "al azar"], ["manual", "manual"]].map(x =>
         "<option value=" + x[0] + (t.seed_mode === x[0] ? " selected" : "") + ">" + x[1] + "</option>").join("") + "</select> ";
  }
  if (t.state !== "done" && t.state !== "cancelled") {
    if (t.state === "signup" || t.state === "checkin") {
      const pad = x => String(x).padStart(2, "0"), d = t.start_at ? new Date(t.start_at * 1000) : null;
      const loc = d ? d.getFullYear() + "-" + pad(d.getMonth() + 1) + "-" + pad(d.getDate()) + "T" + pad(d.getHours()) + ":" + pad(d.getMinutes()) : "";
      h += "<p class=sub style='margin-top:10px'>Empieza solo el <input id=st type=datetime-local value='" + loc + "'> <button class=small id=stb>Guardar hora</button> " +
           "<button class=small id=stc>Sin hora (lo empiezo yo)</button>. Si a esa hora hay menos de 2 inscritos, se cancela.</p>";
      const pz = t.prizes || [], pv = i => pz[i] ? pz[i] : "";
      h += "<p class=sub style='margin-top:10px'>Premios en puntos de ranking (se suman solos al terminar): 1º <input id=pz1 type=number min=0 max=500 style='width:70px' value='" + pv(0) +
           "'> 2º <input id=pz2 type=number min=0 max=500 style='width:70px' value='" + pv(1) + "'> 3º <input id=pz3 type=number min=0 max=500 style='width:70px' value='" + pv(2) +
           "'> &middot; Banner en el juego: <select id=pzad><option value=1" + (t.announce ? " selected" : "") + ">Sí</option><option value=0" + (t.announce ? "" : " selected") +
           ">No</option></select> <button class=small id=pzb>Guardar</button><br>El banner sale en el menú principal de todos mientras las inscripciones están abiertas (necesita hora de inicio).</p>";
    }
    h += "<p class=sub style='margin-top:10px'>Si tu rival no llega a Smash en <input id=nf type=number min=0 max=120 style='width:70px' value=" +
         Math.round((t.rules.noshow_first || t.rules.noshow || 0) / 60) + "> minutos en su primer set y <input id=ns type=number min=0 max=120 style='width:70px' value=" +
         Math.round((t.rules.noshow || 0) / 60) + "> en los siguientes, gana el que llegó (0: nunca, lo decides tú). <button class=small id=nsb>Guardar</button></p>";
    h += "<p class=sub style='margin-top:10px'>Mods (deciden disputas y pausan sets, como tú; nombres de cuenta separados por coma): <input id=mods style='width:260px' value='" +
         esc((t.mods || []).join(", ")) + "'> <button class=small id=modsb>Guardar mods</button><br>Si un game se corta y lo disputan, tú o un mod deciden. " +
         "Si nadie decide en 5 minutos (o no hay nadie conectado), el servidor decide solo: antes de perder un stock se repite; después pierde quien causó el corte si iba empatado o perdiendo; sin culpable, gana quien tenía más stocks.</p>";
    h += btn("cancel", "Cancelar el torneo");
  }
  return h + msgHtml() + "</div>";
}
function players(t, org) {
  const open = t.state === "signup" || t.state === "checkin", mn = mains(t);
  let h ="<h2>Jugadores (" + t.entrants.length + ")</h2><table class=ent><tr><th>Seed</th><th>Jugador</th><th>Rating</th>" +
          (t.state === "checkin" ? "<th>Check-in</th>" : "") + (org ? "<th></th>" : "") + "</tr>";
  t.entrants.forEach((e, i) => {
    h += "<tr><td class=n>" + e.seed + "</td><td" + (e.dq ? " style='text-decoration:line-through;color:var(--muted)'" : "") + ">" + esc(e.name) +
         "<span class=fis>" + (mn[e.name] || []).map(fi).join("") + "</span></td><td class=n>" + (e.rating == null ? "-" : e.rating) + "</td>" +
         (t.state === "checkin" ? "<td>" + (e.in ? "<span class='tag in'>listo</span>" : "<span class='tag out'>falta</span>") + "</td>" : "");
    if (org) {
      h += "<td>";
      if (open) h += "<button class=small data-mv=" + i + " data-to=" + (i - 1) + (i === 0 ? " disabled" : "") + ">&uarr;</button> " +
                    "<button class=small data-mv=" + i + " data-to=" + (i + 1) + (i === t.entrants.length - 1 ? " disabled" : "") + ">&darr;</button> ";
      if (t.state === "checkin" && !e.in) h += "<button class=small data-ci=" + i + ">Marcar listo</button> ";
      if ((open || t.state === "running") && !e.dq) h += "<button class=small data-dq=" + i + ">" + (open ? "Quitar" : "DQ") + "</button>";
      h += "</td>";
    }
    h += "</tr>";
  });
  return h + "</table>";
}
// (2026-11-03) the rounds' usual names: the last three of each bracket are its Final, Semifinal and Quarterfinal
function roundTitle(t, br, r) {
  if (t.kind === "ladder") return "Set de ladder";
  if (br === "G") return r === 1 ? "Grand Final" : "Grand Final Reset";
  const last = Math.max(...t.sets.filter(x => x.bracket === br).map(x => x.round)), side = br === "W" ? "Winners " : "Losers ";
  return side + (r === last ? "Final" : r === last - 1 ? "Semifinal" : r === last - 2 ? "Quarterfinal" : "Round " + r);
}
function roundName(t, s) { return roundTitle(t, s.bracket, s.round); }
function showGames(t, s) {
  const p = [s.players[0] || "-", s.players[1] || "-"];
  document.getElementById("gd_t").textContent = p[0] + " " + s.score[0] + " - " + s.score[1] + " " + p[1];
  document.getElementById("gd_s").textContent = roundName(t, s) + " · mejor de " + s.bo + (s.by === "organizer" ? " · resultado puesto por el organizador" : "");
  const side = (g, i) => "<span class='" + (g.winner === i ? "w" : "") + "'>" + fi(g.chars[i]) + "<span>" +
                         (g.chars[i] ? esc(g.chars[i]) : "<span class=none>personaje sin dato</span>") + "<small>" + esc(p[i]) + "</small></span></span>";
  document.getElementById("gd_b").innerHTML = (s.games || []).map((g, k) =>
    "<div class=g><div class=gn>Game " + (k + 1) + "</div><div><div class=stage>" + (g.stage ? esc(g.stage) : "<span class=none>escenario sin dato</span>") +
    "</div><div class=fx>" + side(g, 0) + side(g, 1) + "</div></div></div>").join("") || "<p class=none>Sin games registrados.</p>";
  const d = document.getElementById("gd");
  if (d.showModal) { if (!d.open) d.showModal(); } else d.setAttribute("open", "");
}
(() => {
  const d = document.getElementById("gd"), close = () => d.close ? d.close() : d.removeAttribute("open");
  document.getElementById("gd_x").onclick = close;
  d.addEventListener("click", e => { if (e.target === d) close(); });       // a click on the backdrop closes it
})();
function wire(t) {
  document.querySelectorAll("[data-gd]").forEach(el => el.onclick = e => {
    if (e.target.closest("button")) return;                                   // (the organizer's buttons on the card)
    showGames(t, t.sets.find(x => x.id === +el.dataset.gd));
  });
  document.querySelectorAll("[data-a]").forEach(b => b.onclick = () => {
    if (b.dataset.a === "cancel" && !confirm("¿Cancelar el torneo para todos?")) return;
    act(b.dataset.a, {});
  });
  const sm = document.getElementById("sm"); if (sm) sm.onchange = () => act("seed_mode", {mode: sm.value});
  const modsb = document.getElementById("modsb"); if (modsb) modsb.onclick = () => act("mods", {names: document.getElementById("mods").value});
  const nsb = document.getElementById("nsb"); if (nsb) nsb.onclick = () => act("noshow", {minutes: +document.getElementById("ns").value, first: +document.getElementById("nf").value});
  const stb = document.getElementById("stb"); if (stb) stb.onclick = () => { const x = document.getElementById("st").value; if (x) act("schedule", {start_at: Math.floor(new Date(x).getTime() / 1000)}); };
  const stc = document.getElementById("stc"); if (stc) stc.onclick = () => act("schedule", {start_at: 0});
  const pzb = document.getElementById("pzb"); if (pzb) pzb.onclick = () => act("prizes", {prizes: ["pz1", "pz2", "pz3"].map(x => +document.getElementById(x).value || 0),
                                                                                       announce: document.getElementById("pzad").value === "1"});
  document.querySelectorAll("[data-mv]").forEach(b => b.onclick = () => act("move", {i: +b.dataset.mv, j: +b.dataset.to}));
  document.querySelectorAll("[data-ci]").forEach(b => b.onclick = () => act("check_in", {i: +b.dataset.ci}));
  document.querySelectorAll("[data-dq]").forEach(b => b.onclick = () => {
    if (t.state === "running" && !confirm("¿Descalificar a " + t.entrants[+b.dataset.dq].name + "? Pierde el resto de sus sets.")) return;
    act("dq", {i: +b.dataset.dq});
  });
  document.querySelectorAll("[data-set]").forEach(b => b.onclick = () => act("result", {set: +b.dataset.set, winner: +b.dataset.w}));
  document.querySelectorAll("[data-dec]").forEach(b => b.onclick = () => act("decide", {set: +b.dataset.dec, side: +b.dataset.side}));
  document.querySelectorAll("[data-hold]").forEach(b => b.onclick = () => act("hold", {set: +b.dataset.hold}));
  document.querySelectorAll("[data-feat]").forEach(b => b.onclick = () => {
    const s = t.sets.find(x => x.id === +b.dataset.feat);
    if (s.featured) { act("feature", {set: s.id, code: ""}); return; }
    const code = prompt("Código de la Battle Arena donde se juega este set (5 letras, lo ves en el juego al crear la arena):");
    if (code) act("feature", {set: s.id, code});
  });
}
async function load() {
  clearTimeout(timer);
  if (!id) {
    const l = await (await fetch(base + "tournaments.json")).json();
    const ads = me && me.admin ? await api("tournament/ads/list", {}) : null;
    m.innerHTML = "<h1>Torneos</h1><p class=sub>Se juegan dentro del juego: inscríbete desde el banner del menú principal o en el menú Torneo.</p>" + createForm() + adsPanel(ads, l) + msgHtml() + "<ul>" +
      l.map(t => "<li><a href='tournament/" + t.id + "'>" + esc(t.name) + "</a> - " + esc(ST[t.state] || t.state) + whenTxt(t) + "</li>").join("") + "</ul>";
    wireCreate(); wireAds(l);
    return;
  }
  const r = await fetch(id + ".json"); if (!r.ok) { m.innerHTML = "<p>Ese torneo no existe.</p>"; return; }
  const t = await r.json();
  t.sets.forEach(s => (s.games || []).forEach(g => [0, 1].forEach(i => { if (g.chars && g.chars[i] && g.keys && g.keys[i]) NKEY[g.chars[i]] = g.keys[i]; })));
  const org = !!(me && me.name.toLowerCase() === String(t.organizer).toLowerCase());
  window.ME = me ? me.name : "";
  const mn = mains(t);
  if (t.kind === "ladder") {                         // (2026-11-03) a ladder match: no organizer, no bracket
    m.innerHTML = "<p><a href='../ladder'>&larr; Ladder</a></p><h1>" + esc(t.name) + "</h1><p class=sub>" + esc(ST[t.state] || t.state) +
      " &middot; ladder &middot; mejor de " + t.rules.bo + " &middot; " + t.rules.stocks + " stocks &middot; " + t.rules.bans + " bans</p>" +
      (t.standings.length ? "<h2>Resultado</h2><ol>" + t.standings.map(s => "<li value=" + s.place + ">" + esc(s.name) + "<span class=fis>" + (mn[s.name] || []).map(fi).join("") + "</span></li>").join("") + "</ol>" : "") +
      bracket(t, "W", "Set", false);
    wire(t);
    if (t.state === "running") timer = setTimeout(autoLoad, 5000);
    return;
  }
  m.innerHTML = "<p><a href='../tournaments'>&larr; Torneos</a></p><h1>" + esc(t.name) + "</h1><p class=sub>" + esc(ST[t.state] || t.state) + whenTxt(t) + " &middot; organiza " + esc(t.organizer) +
    " &middot; mejor de " + t.rules.bo + " (top 8: " + t.rules.bo_top8 + ", finales: " + t.rules.bo_finals + ") &middot; " + t.rules.stocks + " stocks &middot; " + t.rules.bans + " bans &middot; " +
    (t.rules.noshow ? "no se presentó: " + Math.round(t.rules.noshow / 60) + " min" : "no se presentó: lo decide el organizador") + "</p>" +
    ((t.prizes || []).length ? "<p class=prz>Premios: " + t.prizes.map((p, i) => p ? "<b>" + ["1º", "2º", "3º"][i] + "</b> +" + p + " pts" : "").filter(x => x).join(" &middot; ") +
      ((t.prizes_paid || []).length ? " &middot; entregados: " + t.prizes_paid.map(w => esc(w.name) + " +" + w.points).join(", ") : "") + "</p>" : "") +
    (org ? orgPanel(t) : "") +
    (t.standings.length ? "<h2>Posiciones</h2><ol>" + t.standings.map(s => "<li value=" + s.place + ">" + esc(s.name) + "<span class=fis>" + (mn[s.name] || []).map(fi).join("") + "</span></li>").join("") + "</ol>" : "") +
    bracket(t, "W", "Winners", org) + bracket(t, "L", "Losers", org) + bracket(t, "G", "Gran final", org) + players(t, org) +
    "<h2>Escenarios</h2><p>Para empezar: " + t.stages.starters.map(esc).join(", ") + "<br>Counterpicks: " + t.stages.counterpicks.map(esc).join(", ") + "</p>";
  wire(t);
  if (["running", "signup", "checkin"].includes(t.state)) timer = setTimeout(autoLoad, 5000);
}
function autoLoad() {                                 // (not while the organizer types in a field of the page, nor with a set's window open)
  const a = document.activeElement, d = document.getElementById("gd");
  if ((a && m.contains(a) && /^(INPUT|SELECT)$/.test(a.tagName)) || (d && d.open)) { timer = setTimeout(autoLoad, 2000); return; }
  load();
}
(async () => {
  if (tok) { const r = await api("me", {}); if (!r.error) me = r; else { tok = ""; try { localStorage.removeItem("ssbu_org_token"); } catch (e) {} } }
  try { ICONS = new Set(await (await fetch(base + "icons.json")).json()); } catch (e) {}
  showLogin(); load();
})();
</script></body></html>
"""


# (2026-12-01) the ladder page signs the admin login with the tournament page's SHA-256 / HMAC-SHA256 (one copy of them)
LADDER_PAGE = LADDER_PAGE.replace("/*SHA_JS*/", TOURNEY_PAGE[TOURNEY_PAGE.index("function sha256"):TOURNEY_PAGE.index("const hex = b =>")])
# (2026-12-04) /live: the ladder page's style and rank pictures, the tournament page's account-code login (one copy of each)
LIVE_PAGE = "" if live_mod is None else live_mod.LIVE_PAGE.replace(
    "/*CSS*/", LADDER_PAGE[LADDER_PAGE.index("<style>") + len("<style>"):LADDER_PAGE.index("</style>")]).replace(
    "/*RANK_JS*/", LADDER_PAGE[LADDER_PAGE.index("const METAL"):LADDER_PAGE.index("let ICONS")] +
    LADDER_PAGE[LADDER_PAGE.index("function rankColor"):LADDER_PAGE.index("async function show")]).replace(
    "/*LOGIN_JS*/", TOURNEY_PAGE[TOURNEY_PAGE.index("const B32"):TOURNEY_PAGE.index("const hex = b =>")])


# (2026-12-01) the rank emblems of /ladder: media/ranks/<name>.png of the repository (deploy_lobby.sh installs them in
# /opt/ssbu-lobby/ranks), the same pictures the game's F1 menu draws (tools/make_rank_badges.py). Read once, kept.
RANK_PICTURES = frozenset(["%s-%s" % (m, d) for m in ("iron", "bronze", "silver", "gold", "platinum", "diamond") for d in ("iii", "ii", "i")] +
                          ["master", "grandmaster", "legend", "unranked"])
_rank_png = {}


def rank_picture(name):
    """the PNG of rank picture `name` (RANK_PICTURES), or None"""
    if name not in RANK_PICTURES:
        return None
    if name not in _rank_png:
        here = os.path.dirname(os.path.abspath(__file__))
        data = None
        for d in (os.path.join(here, "ranks"), os.path.join(here, "..", "..", "media", "ranks")):
            try:
                with open(os.path.join(d, name + ".png"), "rb") as f:
                    data = f.read(1024 * 1024 + 1)
                if len(data) <= 1024 * 1024 and data[:8] == b"\x89PNG\r\n\x1a\n":
                    break
                data = None
            except OSError:
                data = None
        _rank_png[name] = data
    return _rank_png[name]


def replay_chara_name(c):
    """(2026-12-05) a fighter's name for the replays' list"""
    return tournament_mod.chara_name(c) if tournament_mod is not None else ""


_STAGE_BY_HASH = None

# (2026-12-08) the stage of a ladder game (the game's RESULT: match block +0x420, the stage kind) -> its internal name;
# read off the 2132 rated games that have a replay (the replay's ui_stage id), one name for each number
LADDER_STAGE_KIND = {0: "battle_field", 3: "end", 95: "animal_village", 107: "poke_stadium2", 242: "poke_kalos", 257: "animal_city",
                     347: "battle_field_s", 361: "trail_castle"}


def replay_stage_name(st):
    """(2026-12-05) a stage's name from its ui_stage id (the replay's stage choice entry), "" when not known"""
    global _STAGE_BY_HASH
    if tournament_mod is None:
        return ""
    if _STAGE_BY_HASH is None:
        _STAGE_BY_HASH = {tournament_mod.hash40("ui_stage_" + k) & 0xffffffffff: v for k, v in tournament_mod.STAGE_NAMES.items()}
    return _STAGE_BY_HASH.get(st & 0xffffffffff, "")


def start_status_server(lobby, bind, port, started):
    """Serve GET /status (and, with a ladder, /ladder, /ladder.json, /player/<name>.json) on a daemon thread. Returns the
    server (its .server_address has the real port)."""
    login_limit = Bucket(rate=1 / 4.0, burst=20)       # (2026-12-05, security) per address: logins and nonces
    post_limit = Bucket(rate=2.0, burst=60)            # every POST
    get_limit = Bucket(rate=20.0, burst=200)           # every GET (an overlay polls once a second)
    yt_limit = Bucket(rate=1 / 30.0, burst=4)          # the YouTube look-up fetches from YouTube
    replay_limit = Bucket(rate=1 / 10.0, burst=20)     # (2026-12-05) replay uploads: a fight's worth each, a few at a start
    cache, cache_lock = {}, threading.Lock()           # GET JSON documents, kept 1 s (many overlays ask the same thing)
    busy = threading.BoundedSemaphore(64)              # requests at once

    class Handler(BaseHTTPRequestHandler):
        server_version = "ssbu-lobby-status"
        sys_version = ""
        timeout = 10                                   # (2026-12-05, security) a slow client is dropped after 10 s

        def caller(self):
            """(2026-12-05) the caller's address: behind this server's own proxy (Caddy on loopback) the one it forwards;
            None for this machine itself (the tests, MediaMTX): never limited, never cached"""
            ip = self.client_address[0]
            if ip in ("127.0.0.1", "::1"):
                fwd = (self.headers.get("X-Forwarded-For") or "").split(",")[-1].strip()
                return fwd or None
            return ip

        def limited(self, bucket):
            """429 when the caller's address asks too fast (sent here); True then"""
            ip = self.caller()
            if ip is None or bucket.allow(ip):
                return False
            body = b'{"error":"too many requests: wait a moment"}'
            self.send_response(429)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Retry-After", "5")
            self.send_header("Access-Control-Allow-Origin", "*")
            self.end_headers()
            self.wfile.write(body)
            return True

        def replay_upload(self, bucket):
            """(2026-12-05) POST /api/replay: only from the address of a game in the lobby now (its fighters upload right
            after the fight); 200 {"id", "new"}, 400 {"error"} (refused: not kept), 403 not a lobby member, 429"""
            rs = getattr(lobby, "replays", None)
            ip = self.caller()
            code, out = 400, {"error": "replays are off on this server"}
            if rs is not None and not self.limited(bucket):
                try:
                    n = int(self.headers.get("Content-Length") or -1)
                    if n < 0 or n > replays_mod.MAX_GZ:
                        raise replays_mod.ReplayError("too big")
                    body = self.rfile.read(n)
                    members = {at[0] for at in list(lobby.by_at)}
                    if ip is not None and ip not in members:
                        code, out = 403, {"error": "not a game in the lobby"}
                    else:
                        rid, new = rs.add(body, ip or "local")
                        code, out = 200, {"id": rid, "new": new}
                        if new:
                            lobby.say("replay %d kept (%d bytes from %s)" % (rid, len(body), ip or "this machine"))
                except replays_mod.ReplayError as e:
                    code, out = 400, {"error": str(e)}
                except (ValueError, OSError):
                    code, out = 400, {"error": "a malformed request"}
            elif rs is not None:
                return                                 # (429 sent)
            body = json.dumps(out).encode()
            self.head(code, body, "application/json")
            self.wfile.write(body)

        def replay_suspect(self, bucket, rid):
            """(2026-12-06) POST /api/replay/<id>/suspect: a game (in the lobby) played this replay and its checksums differed
            from the fight's: marked POSSIBLY CORRUPTED in the list. 200 {"ok"}, 404 no such replay, 403 not a lobby member"""
            rs = getattr(lobby, "replays", None)
            if rs is None or self.limited(bucket):
                if rs is None:
                    body = b'{"error":"replays are off on this server"}'
                    self.head(400, body, "application/json")
                    self.wfile.write(body)
                return
            ip = self.caller()
            members = {at[0] for at in list(lobby.by_at)}
            if ip is not None and ip not in members:
                code, out = 403, {"error": "not a game in the lobby"}
            elif not rid.isdigit():
                code, out = 404, {"error": "no such replay"}
            elif rs.flag(int(rid)):
                code, out = 200, {"ok": True}
                lobby.say("replay %s marked possibly corrupted (a game that played it saw it differ from the fight; %s)" % (rid, ip or "this machine"))
            else:
                code, out = 404, {"error": "no such replay"}
            body = json.dumps(out).encode()
            self.head(code, body, "application/json")
            self.wfile.write(body)

        def handle_one_request(self):
            if not busy.acquire(timeout=5):            # (2026-12-05) at most 64 at once; the rest wait a little, then go
                self.close_connection = True
                return
            try:
                super().handle_one_request()
            finally:
                busy.release()

        def head(self, code, body, ctype):
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Access-Control-Allow-Origin", "*")
            self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
            self.send_header("Access-Control-Allow-Headers", "Content-Type, Authorization")
            self.send_header("Cache-Control", "public, max-age=86400" if ctype == "image/png" else "no-store")   # (pictures: a day)
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("X-Robots-Tag", "noindex, nofollow, noimageindex, noarchive")   # (2026-12-08) low profile: no search engine
            self.end_headers()

        def route(self):
            """(code, body, content type) of a GET. The ladder documents never hold ids, keys or addresses."""
            path = self.path.split("?", 1)[0].rstrip("/")
            ld = lobby.ladder
            if path == "/robots.txt":                                     # (2026-12-08) no search engine lists anything here
                return 200, b"User-agent: *\nDisallow: /\n", "text/plain"
            if path == "/status":
                return 200, status_json(lobby, started, time.monotonic()).encode(), "application/json"
            if path == "/online.json":                                    # (2026-12-01) who waits for a rival now
                return 200, online_json(lobby, time.monotonic()).encode(), "application/json"
            if ld is not None and path == "/ladder":
                return 200, LADDER_PAGE.encode(), "text/html; charset=utf-8"
            if ld is not None and path == "/ladder.json":
                rows = ld.table()
                for row in rows:                    # (2026-11-03) the fighters each player used most, for the icons
                    row["fighters"] = [{"key": tournament_mod.chara_key(x), "name": tournament_mod.chara_name(x)}
                                       for x in row.pop("mains", []) if isinstance(x, int) and tournament_mod is not None]
                return 200, json.dumps(rows).encode(), "application/json"
            if ld is not None and path == "/ladder_queue.json":       # (2026-11-03) how many search now, sets being played
                try:
                    playing = sum(1 for t in list(lobby.tourneys.all.values()) if t.is_ladder() and t.state == "running") if lobby.tourneys else 0
                    searching = len(list(lobby.lq))
                except RuntimeError:                # (the lobby's thread changed them meanwhile: the next poll)
                    playing = searching = 0
                return 200, json.dumps({"searching": searching, "playing": playing}).encode(), "application/json"
            if ld is not None and path == "/ladder_info.json":         # (2026-12-01) the season and the ranks' lines
                tiers = [{"code": c, "name": ladder_mod.rank_name(c),
                          "lo": None if c == ladder_mod.T_FIRST else round(ladder_mod.rank_floor(c)),
                          "hi": None if c == ladder_mod.T_GRAN_MAESTRO else round(ladder_mod.rank_floor(c + 1)) - 1,
                          "range": ("%d o más" % ladder_mod.rank_floor(c)) if c == ladder_mod.T_GRAN_MAESTRO else
                                   ("menos de %d" % ladder_mod.rank_floor(c + 1)) if c == ladder_mod.T_FIRST else
                                   "%d - %d" % (ladder_mod.rank_floor(c), ladder_mod.rank_floor(c + 1) - 1)}
                         for c in range(ladder_mod.T_FIRST, ladder_mod.T_GRAN_MAESTRO + 1)]
                tiers.append({"code": ladder_mod.T_LEYENDA, "name": "Leyenda", "range": "el #1 de la temporada, ya en Gran Maestro", "top": True})
                season = ""
                try:
                    db = sqlite3.connect(ld.path)
                    try:
                        season = db.execute("SELECT name FROM seasons WHERE ended IS NULL ORDER BY id DESC").fetchone()[0]
                    finally:
                        db.close()
                except sqlite3.Error:
                    pass
                return 200, json.dumps({"season": season, "placement": ladder_mod.PLACEMENT_GAMES, "tiers": tiers}).encode(), "application/json"
            if ld is not None and path == "/ladder_games.json":        # (2026-12-01) the season's latest games, for /ladder
                rows = ld.recent()
                for g in rows:
                    c = g.pop("chara")
                    g["fighters"] = [{"key": tournament_mod.chara_key(x), "name": tournament_mod.chara_name(x)} for x in c] \
                        if c and tournament_mod is not None else None
                return 200, json.dumps(rows).encode(), "application/json"
            if ld is not None and path == "/ladder_matches.json":
                return 200, json.dumps(ld.matches()).encode(), "application/json"
            if ld is not None and path.startswith("/ranks/") and path.endswith(".png"):     # (2026-12-01) the emblems
                data = rank_picture(path[len("/ranks/"):-len(".png")])
                if data is not None:
                    return 200, data, "image/png"
            if lobby.tourneys is not None and path == "/tournaments":
                return 200, TOURNEY_PAGE.encode(), "text/html; charset=utf-8"
            if lobby.tourneys is not None and path == "/icons.json":
                return 200, json.dumps(icon_list(lobby.icons_dir)).encode(), "application/json"
            if lobby.tourneys is not None and path.startswith("/icons/") and path.endswith(".png") and lobby.icons_dir:
                name = path[len("/icons/"):-len(".png")]
                if ICON_NAME_RE.match(name):
                    try:
                        with open(os.path.join(lobby.icons_dir, name + ".png"), "rb") as f:
                            data = f.read(512 * 1024 + 1)
                        if len(data) <= 512 * 1024 and data[:8] == b"\x89PNG\r\n\x1a\n":
                            return 200, data, "image/png"
                    except OSError:
                        pass
            if path == "/media.json" and lobby.media_dir:      # (2026-12-08) the game's pictures kept on the server (the owner's logo)
                return 200, json.dumps(media_list(lobby.media_dir)).encode(), "application/json"
            if path.startswith("/media/") and lobby.media_dir:
                name = path[len("/media/"):]
                if MEDIA_NAME_RE.match(name):
                    try:
                        with open(os.path.join(lobby.media_dir, name), "rb") as f:
                            data = f.read(MEDIA_MOST + 1)
                        if len(data) <= MEDIA_MOST:
                            return 200, data, "application/octet-stream"
                    except OSError:
                        pass
            if lobby.tourneys is not None and path == "/tournaments.json":
                return 200, json.dumps(tourney_list_json(ld.path)).encode(), "application/json"
            if lobby.tourneys is not None and path in ("/api", "/api/", "/tournaments/api"):      # (2026-12-05) the overlay data, explained
                return 200, API_PAGE.encode(), "text/html; charset=utf-8"
            if lobby.tourneys is not None and path in ("/tournaments/current.json", "/tournaments/current/scoreboard.json"):
                cur = tourney_current_id(ld.path)
                doc = tourney_json(ld.path, cur) if cur is not None else None
                if doc is None:
                    return 200, b"null" if path.endswith("current.json") else json.dumps({"set": None}).encode(), "application/json"
                return 200, json.dumps(tourney_scoreboard(doc) if path.endswith("scoreboard.json") else doc).encode(), "application/json"
            if lobby.tourneys is not None and path.startswith("/tournament/") and path.endswith("/scoreboard.json"):
                tid = path[len("/tournament/"):-len("/scoreboard.json")]
                doc = tourney_json(ld.path, int(tid)) if tid.isdigit() else None
                if doc is not None:
                    return 200, json.dumps(tourney_scoreboard(doc)).encode(), "application/json"
            if lobby.tourneys is not None and path.startswith("/tournament/"):
                rest = path[len("/tournament/"):]
                tid = rest[:-len(".json")] if rest.endswith(".json") else rest
                if tid.isdigit() and not rest.endswith(".json"):
                    return 200, TOURNEY_PAGE.encode(), "text/html; charset=utf-8"
                doc = tourney_json(ld.path, int(tid)) if tid.isdigit() else None
                if doc is not None:
                    return 200, json.dumps(doc).encode(), "application/json"
            if ld is not None and live_mod is not None and path == "/live":        # (2026-12-04) the players' streams
                return 200, LIVE_PAGE.encode(), "text/html; charset=utf-8"
            if ld is not None and live_mod is not None and path == "/live.json":
                return 200, live_json(lobby, time.monotonic()).encode(), "application/json"
            if ld is not None and live_mod is not None and path.startswith("/overlay/"):
                rest = urllib.parse.unquote(path[len("/overlay/"):])
                if rest.endswith(".json"):
                    doc = overlay_json(lobby, rest[:-len(".json")], time.monotonic())
                    if doc is not None:
                        return 200, doc.encode(), "application/json"
                elif rest:
                    return 200, live_mod.OVERLAY_PAGE.encode(), "text/html; charset=utf-8"
            rs = getattr(lobby, "replays", None)
            if rs is not None and path == "/api/replays":      # (2026-12-05) the replays, newest first (the game's list: TSV)
                qs = urllib.parse.parse_qs(self.path.split("?", 1)[1] if "?" in self.path else "")
                try:
                    before, n = int((qs.get("before") or ["0"])[0]), int((qs.get("n") or ["50"])[0])
                except ValueError:
                    before, n = 0, 50
                def qv(k, m=64):             # (2026-12-07) the filters of the Replays screen (replays.py ReplayStore.list)
                    return (qs.get(k) or [""])[0][:m]
                rows = rs.list(before, qv("q"), n, vs=qv("vs"), fighter=qv("fighter", 24), ofighter=qv("ofighter", 24),
                               stage=qv("stage", 24), days=qv("days", 6), result=qv("result", 8))
                if (qs.get("fmt") or [""])[0] == "json":
                    return 200, json.dumps(rows).encode(), "application/json"
                return 200, rs.tsv(rows, replay_chara_name, replay_stage_name).encode(), "text/tab-separated-values; charset=utf-8"
            if rs is not None and path.startswith("/api/replay/") and path.endswith(".ssbr"):
                rid = path[len("/api/replay/"):-len(".ssbr")]
                p = rs.path(int(rid)) if rid.isdigit() else None
                if p is not None:
                    with open(p, "rb") as f:
                        return 200, f.read(replays_mod.MAX_GZ + 1), "application/gzip"
            if ld is not None and path.startswith("/player/") and path.endswith(".json"):
                h = ld.history(urllib.parse.unquote(path[len("/player/"):-len(".json")]))
                if h is not None:
                    for g in h.get("games", []):     # (2026-12-01) the fighter of each game, for its icon on the page
                        c = g.get("chara")
                        if isinstance(c, int) and tournament_mod is not None:
                            g["chara_key"], g["chara_name"] = tournament_mod.chara_key(c), tournament_mod.chara_name(c)
                        g["chara"] = bool(g.get("chara_name"))
                    # (2026-12-08) the profile's log: fighters and stages by name (the ids are 64-bit: a browser rounds them)
                    fighters, stages = {}, {}
                    for g in h.get("log", []):
                        for f in ("c", "oc"):
                            c = g.get(f)
                            key = tournament_mod.chara_key(c) if isinstance(c, int) and c and tournament_mod is not None else ""
                            if key:
                                fighters[key] = tournament_mod.chara_name(c)
                            g[f] = key
                        st = LADDER_STAGE_KIND.get(g.get("st"))
                        g["st"] = st or ""
                        if st:
                            stages[st] = tournament_mod.STAGE_NAMES.get(st, st) if tournament_mod is not None else st
                    h["fighter_names"], h["stage_names"] = fighters, stages
                    return 200, json.dumps(h, separators=(",", ":")).encode(), "application/json"
            return 404, b'{"error":"not found"}', "application/json"

        def do_GET(self):
            if self.limited(get_limit):
                return
            key = self.path.split("?", 1)[0].rstrip("/")
            if key.endswith(".json") and self.caller() is not None:    # (2026-12-05) the JSON documents: built at most once a second
                t = time.monotonic()
                with cache_lock:
                    hit = cache.get(key)
                if hit is not None and t - hit[0] < 1.0:
                    code, body, ctype = hit[1]
                else:
                    code, body, ctype = self.route()
                    with cache_lock:
                        if len(cache) > 500:
                            cache.clear()
                        cache[key] = (t, (code, body, ctype))
            else:
                code, body, ctype = self.route()
            self.head(code, body, ctype)
            self.wfile.write(body)

        def do_POST(self):
            """(2026-11-02) the organizer's web page: POST /api/nonce -> {"nonce"}; POST /api/login {"id", "nonce",
            "proof": HMAC-SHA256(account key, nonce)} -> {"token", "name", "admin"};
            POST /api/tournament/<id|new>/<action> {args} with "Authorization: Bearer <token>" -> {"ok"} or {"error"}"""
            path = self.path.split("?", 1)[0].rstrip("/")
            if self.limited(post_limit) or (path in ("/api/nonce", "/api/login", "/api/ladder_login") and self.limited(login_limit)) \
                    or (path == "/api/stream/youtube" and self.limited(yt_limit)):
                return
            if path == "/api/replay":                          # (2026-12-05) a game's replay (run.py): gzip of the .ssbr file
                self.replay_upload(replay_limit)
                return
            if path.startswith("/api/replay/") and path.endswith("/suspect"):      # (2026-12-06) it did not play as the fight did
                self.replay_suspect(replay_limit, path[len("/api/replay/"):-len("/suspect")])
                return
            try:
                n = int(self.headers.get("Content-Length") or 0)
                if n > 8192 or n < 0:                  # (2026-12-05: a negative length read until the client closed)
                    raise ValueError("too big")
                a = json.loads(self.rfile.read(n) or b"{}") if n else {}
                if not isinstance(a, dict):
                    raise ValueError("not an object")
            except (ValueError, OSError):
                body = b'{"error":"a malformed request"}'
                self.head(400, body, "application/json")
                self.wfile.write(body)
                return
            tok = (self.headers.get("Authorization") or "").replace("Bearer", "").strip()
            code, out = 404, {"error": "not found"}
            if path == "/api/stream_auth":                  # (2026-12-04) MediaMTX on this machine: may it publish / read?
                ok = False
                if self.caller() is None and lobby.ladder is not None and live_mod is not None:     # (not via the proxy)
                    try:
                        ok, who = live_mod.stream_auth(lobby.ladder.path, a)
                    except sqlite3.Error:
                        ok, who = False, ""
                    if a.get("action") == "publish":
                        lobby.say("live: %s on the video server (%s)" % ("%s publishes" % who if ok else "a wrong key / path was refused", a.get("protocol", "?")))
                self.head(200 if ok else 401, b"{}", "application/json")
                self.wfile.write(b"{}")
                return
            if lobby.tourneys is not None and tournament_mod is not None:
                try:
                    if path == "/api/nonce":
                        out = lobby.web_call(lambda now: lobby.web_nonce(now))
                        code = 200
                    elif path == "/api/login":
                        out = lobby.web_call(lambda now: lobby.web_login(a, now))
                        code = 200
                    elif path == "/api/me":
                        out = lobby.web_call(lambda now: lobby.web_action(tok, 0, "me", a, now))
                        code = 200
                    elif path == "/api/logout":                 # (2026-12-05) the login ends now
                        out = lobby.web_call(lambda now: lobby.web_logout(tok))
                        code = 200
                    elif path == "/api/ladder_login":           # (2026-12-01) the ladder's admin panel
                        out = lobby.web_call(lambda now: lobby.web_ladder_login(a, now))
                        code = 200
                    elif path in ("/api/stream/me", "/api/stream/key") and live_mod is not None:     # (2026-12-04) /live
                        act = path[len("/api/stream/"):]
                        out = lobby.web_call(lambda now: lobby.web_stream(tok, act, {}, now))
                        code = 200
                    elif path == "/api/stream/youtube" and live_mod is not None:
                        lobby.web_call(lambda now: lobby.web_who(tok, now))      # (logged in first: the check below fetches YouTube)
                        ch = " ".join(str(a.get("channel", "")).split())[:300]
                        try:
                            cid, title = live_mod.yt_resolve(ch) if ch else ("", "")
                            out = lobby.web_call(lambda now: lobby.web_stream(tok, "youtube", {"channel": cid, "title": title}, now))
                        except live_mod.LiveError as e:
                            out = {"error": str(e)}
                        code = 200
                    elif path.startswith("/api/ladder/"):
                        act = path[len("/api/ladder/"):]
                        out = lobby.web_call(lambda now: lobby.web_ladder(tok, act, a, now))
                        code = 200
                    elif path.startswith("/api/tournament/"):
                        parts = path[len("/api/tournament/"):].split("/")
                        if len(parts) == 2 and parts[0] == "ads":          # (2026-12-08) the main menu's banners
                            out = lobby.web_call(lambda now: lobby.web_ads(tok, parts[1], a, now))
                            code = 200
                        elif len(parts) == 2 and (parts[0].isdigit() or parts[0] == "new"):
                            tid = int(parts[0]) if parts[0].isdigit() else 0
                            act = "create" if parts[0] == "new" else parts[1]
                            out = lobby.web_call(lambda now: lobby.web_action(tok, tid, act, a, now))
                            code = 200
                except tournament_mod.Error as e:
                    code, out = 200, {"error": str(e)}
                except (KeyError, TypeError, ValueError):
                    code, out = 200, {"error": "a malformed request"}
            body = json.dumps(out).encode()
            self.head(code, body, "application/json")
            self.wfile.write(body)

        def do_HEAD(self):
            code, _, ctype = self.route()
            self.head(code, b"", ctype)

        def do_OPTIONS(self):
            self.head(204, b"", "text/plain")

        def log_message(self, *args):   # no request log: it would hold the callers' addresses
            pass

    srv = ThreadingHTTPServer((bind, port), Handler)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, name="status-http", daemon=True).start()
    return srv


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--bind", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=39500)
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--stats", type=float, default=10.0, help="seconds between statistics lines (0: none)")
    ap.add_argument("--status-port", type=int, default=0, help="TCP port of the HTTP status endpoint GET /status (0: off)")
    ap.add_argument("--status-bind", default="127.0.0.1", help="address of the status endpoint (default 127.0.0.1, behind a proxy)")
    ap.add_argument("--search-secs", type=float, default=SEARCH_FOR, help="matchmaking: a search without an opponent ends after this (default 120)")
    ap.add_argument("--match-secs", type=float, default=MATCH_FOR, help="matchmaking: matched players not in one room by then are told it expired (default 180)")
    ap.add_argument("--ladder-db", default="", help="the ranked ladder's sqlite file (ladder.py; empty: no ladder)")
    ap.add_argument("--ladder-open", action="store_true", help="ladder: any new player is ranked the first time it is seen (default: by invitation only)")
    ap.add_argument("--ladder-invite", metavar="NAME", help="ladder: print a one-use invitation code for a player called NAME, and exit")
    ap.add_argument("--account-list", action="store_true", help="accounts: list them (name, rating, sets won / lost, banned), and exit")
    ap.add_argument("--account-rename", nargs=2, metavar=("OLD", "NEW"), help="accounts: rename one, and exit")
    ap.add_argument("--account-ban", metavar="NAME", help="accounts: ban one (it plays on, unranked), and exit")
    ap.add_argument("--account-unban", metavar="NAME", help="accounts: lift a ban, and exit")
    ap.add_argument("--account-delete", metavar="NAME", help="accounts: delete one (its game signs up again as a new account), and exit")
    ap.add_argument("--account-merge", nargs=2, metavar=("KEEP", "OTHER"), help="accounts: OTHER joins KEEP (KEEP's rating stays), and exit")
    ap.add_argument("--merge-machines", action="store_true", help="accounts: one account per PC (merge those of the same PC), and exit (the lobby does it at its start too)")
    ap.add_argument("--season-new", metavar="NAME", help="ranks: end the season (final ranks kept), start NAME (ratings halfway back to 1500, placement again), and exit")
    ap.add_argument("--review-list", action="store_true", help="ranks: list the games waiting for review (and the latest not counted), and exit")
    ap.add_argument("--game-approve", type=int, metavar="ID", help="ranks: count a game waiting for review, and exit")
    ap.add_argument("--game-void", type=int, metavar="ID", help="ranks: take a counted game back (its rating changes undone), and exit")
    ap.add_argument("--ladder-admin-key", default="", help="ranks: a file with the secret of the admin panel of /ladder (empty: no panel)")
    ap.add_argument("--tournament-admins", default="", help="tournaments: the account names that may make them, comma-separated (empty: any account)")
    ap.add_argument("--media-dir", default="", help="the game's pictures served at /media/<name> and listed in /media.json (default: media beside --ladder-db)")
    ap.add_argument("--icons-dir", default="", help="tournament pages: folder of fighter icons <name>.png (default: icons beside --ladder-db)")
    ap.add_argument("--relay-secret", default="", help="a file with the key of the relay near the players (ssbu_relay.py); empty: no relay")
    ap.add_argument("--arena-streak", type=int, default=3, help="arena: wins in a row after which the winner goes to the back of the queue too (default 3, 0: no limit)")
    ap.add_argument("--ladder-stages", default="", help="ladder: the legal stages, comma-separated stage ids (match block + 0x420, hex or decimal; empty: any)")
    ap.add_argument("--live-api", default=live_mod.MTX_API if live_mod is not None else "off",
                    help="live streams (/live): MediaMTX's control API (deploy_live.sh); off: no /live watcher")
    ap.add_argument("--replays-dir", default="", help="replays: the folder of the games' uploaded replays (replays.py; empty: no replays)")
    ap.add_argument("--no-halls", action="store_true", help="halls (1.9: several pairs playing at once) off: HALL is not answered, as an older lobby")
    o = ap.parse_args()
    ladder = None
    if o.ladder_db:
        if ladder_mod is None:
            print("--ladder-db: ladder.py is not next to ssbu_lobby.py", file=sys.stderr)
            return 2
        stages = {int(x, 0) for x in o.ladder_stages.split(",") if x.strip()} or None
        ladder = ladder_mod.Ladder(o.ladder_db, open_signup=o.ladder_open, legal_stages=stages)
        if o.ladder_invite:
            print(ladder.invite(o.ladder_invite))
            return 0
        if o.account_list:
            for name, rating, wins, losses, banned, _ in ladder.accounts():
                print("%-24s %6.0f  sets %d-%d%s" % (name, rating, wins, losses, "  BANNED" if banned else ""))
            return 0
        if o.merge_machines:
            for kept, merged in ladder.merge_machines():
                print("%s  <-  %s" % (kept, ", ".join(merged)))
            return 0
        if o.season_new:
            ladder.new_season(o.season_new)
            print("season %s started" % o.season_new)
            return 0
        if o.review_list:
            for g in ladder.reviews():
                print("%6d  %-7s %-24s %s vs %s  stocks %s  %d s  (%s)" % (g["id"], g["state"], time.strftime("%Y-%m-%d %H:%M", time.localtime(g["at"])),
                                                                         g["players"][0], g["players"][1], "-".join(map(str, g["stocks"])), g["seconds"], g["why"]))
            return 0
        act = (ladder.rename(*o.account_rename) if o.account_rename else ladder.ban(o.account_ban) if o.account_ban else
               ladder.ban(o.account_unban, False) if o.account_unban else ladder.delete(o.account_delete) if o.account_delete else
               ladder.merge_names(*o.account_merge) if o.account_merge else ladder.approve(o.game_approve) if o.game_approve else
               ladder.void(o.game_void) if o.game_void else 0)
        if act != 0:
            print(act or "done")
            return 1 if act else 0
    elif (o.ladder_invite or o.account_list or o.account_rename or o.account_ban or o.account_unban or o.account_delete or o.account_merge
          or o.merge_machines or o.season_new or o.review_list or o.game_approve or o.game_void):
        print("--ladder-invite and --account-* need --ladder-db", file=sys.stderr)
        return 2
    started = time.monotonic()
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    if os.name == "nt":   # (no ICMP "port unreachable" errors on receive)
        try:
            sock.ioctl(socket.SIO_UDP_CONNRESET, False)
        except (AttributeError, OSError):
            pass
    sock.bind((o.bind, o.port))
    admins = [x.strip() for x in o.tournament_admins.split(",") if x.strip()] or None
    lobby = Lobby(sock, o.verbose, o.search_secs, o.match_secs, ladder, o.arena_streak, admins)
    lobby.resolve_tadmins()                       # (2026-12-05) organizers by account id
    lobby.halls_on = not o.no_halls
    if o.relay_secret:
        with open(o.relay_secret, "rb") as f:
            lobby.relay_secret = f.read().strip()
        lobby.say("relay near the players: RELAY_HB accepted (key from %s)" % o.relay_secret)
    lobby.media_dir = o.media_dir or (os.path.join(os.path.dirname(os.path.abspath(o.ladder_db)), "media") if o.ladder_db else "")
    lobby.icons_dir = o.icons_dir or (os.path.join(os.path.dirname(os.path.abspath(o.ladder_db)), "icons") if o.ladder_db else "")
    lobby.replays = None
    if o.replays_dir and replays_mod is not None:      # (2026-12-05) every online fight's replay
        lobby.replays = replays_mod.ReplayStore(o.replays_dir, ladder_db=o.ladder_db or None)
        lobby.say("replays: %s (%d kept)" % (o.replays_dir, lobby.replays.count()))
    lobby.say("lobby on UDP %s:%d (protocol SU %d)" % (o.bind, o.port, PROTO))
    if ladder is not None:
        lobby.say("ladder: %s (%s)" % (o.ladder_db, "open sign-up" if o.ladder_open else "by invitation"))
        for kept, merged in ladder.merge_machines():     # (2026-12-01) one account per PC
            lobby.say("ladder: accounts of one PC merged: %s <- %s" % (kept, ", ".join(merged)))
        if o.ladder_admin_key:
            with open(o.ladder_admin_key, "rb") as f:
                lobby.ladder_admin_key = f.read().strip()
            lobby.say("ladder: admin panel on /ladder (key from %s)" % o.ladder_admin_key)
        lobby.say("tournaments: %s" % ("off (tournament.py is not next to ssbu_lobby.py)" if lobby.tourneys is None else
                                       "made by %s" % (", ".join(admins) if admins else "any account")))
        if live_mod is not None and o.status_port and o.live_api != "off":       # (2026-12-04) the players' streams on /live
            lobby.live = live_mod.Watcher(o.ladder_db, lambda: [x.ladder_id for x in list(lobby.by_at.values()) if x.ladder_id is not None],
                                          api=o.live_api, log=lobby.say).start()
            lobby.say("live: /live (YouTube; this server's video through MediaMTX at %s)" % o.live_api)
    if o.status_port:
        srv = start_status_server(lobby, o.status_bind, o.status_port, started)
        lobby.say("status endpoint on http://%s:%d/status%s" % (srv.server_address[:2] + (" (ladder: /ladder)" if ladder is not None else "",)))
    last_sweep = last_stats = time.monotonic()
    last_decay = last_sweep - 3600.0            # (2026-12-03) ladder.py decay (rule 1): at the start, then every hour
    while True:
        r, _, _ = select.select([sock], [], [], 0.2)
        now = time.monotonic()
        lobby.web_drain(now)
        if r:
            try:
                p, at = sock.recvfrom(65536)
            except OSError:
                continue
            try:
                lobby.packet(p, at, now)
            except Exception as e:   # one bad packet never stops the lobby
                lobby.say("error on a packet from %s: %r" % (at[0], e))
        if now - last_sweep >= 1.0:
            last_sweep = now
            lobby.sweep(now)
        if lobby.ladder is not None and now - last_decay >= 3600.0:
            last_decay = now
            try:
                for name, lost, was, code in lobby.ladder.decay():
                    lobby.say("ranked: %s lost %d points for inactivity (%s -> %s)" % (name, round(lost), ladder_mod.rank_name(was), ladder_mod.rank_name(code)))
            except Exception as e:  # never stops the lobby
                lobby.say("ranked: decay failed: %r" % (e,))
        if o.stats and now - last_stats >= o.stats:
            last_stats = now
            if lobby.by_at:
                lobby.say("stats: %d player(s), %d room(s), %s" % (len(lobby.by_at), len(lobby.rooms),
                                                                   ", ".join("%s %d" % kv for kv in lobby.stats.items())))


if __name__ == "__main__":
    sys.exit(main())
