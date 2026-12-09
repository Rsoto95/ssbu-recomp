/* U1: what the stats overlay of the settings menu shows about online play (menu.cpp, F2; plan\phases\U1_settings_menu.md).
 *
 * The overlay calls net_stats_get() once per drawn frame on the render thread. menu.cpp has a default that answers
 * "Offline" (net_stats_get_default, bound with /alternatename): the online code defines net_stats_get() itself and
 * the linker takes that one instead, with no change here. It must be cheap and must not block (read a few ints).
 *
 * Who fills which field:
 *   state, players, ping_ms       the online layer (nnldn.c / net_relay.c, track N3): connection state, players in the
 *                                 session (this PC included), round-trip time to the other side in ms (-1 = unknown)
 *   delay                         the rollback code (rb_*.c, track N1/R2): input delay in frames used now
 *   rollback_last, rollback_max   the rollback code: frames rolled back at the last rollback, the most this session
 * Run-ahead is not here: the overlay reads it itself (graphics.ini runahead / SSBU_RUNAHEAD, r1_state.c r1_ra_phase). */
#ifndef NET_STATS_H
#define NET_STATS_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { NET_OFFLINE = 0, NET_CONNECTING = 1, NET_CONNECTED = 2, NET_DISCONNECTED = 3 };
typedef struct { int state; int players; int ping_ms; int delay; int rollback_last, rollback_max; } NetStats;
void net_stats_get(NetStats *out);          /* fills every field; the default: state NET_OFFLINE, ping -1, the rest 0 */

/* O1 (plan\phases\O1_room_browser.md): the room browser of the settings menu (F1 > Online rooms), net_relay.c.
 * Every room of this lobby code, any game version or mod set; joinable = same build id as this game, otherwise why
 * says the cause in one or more lines ("Different version: this room is 13.0.4, you have 13.0.5", "MISSING: a, b"). */
typedef struct {
    uint32_t host;                          /* the host's virtual address */
    char name[33], build[41], version[24];  /* host name, build id, game version taken from it */
    int players, most, open, mine, joinable, mods_known, nmods;
    char mods[256];                         /* the room's mods, comma separated ("" = none) */
    char why[256];                          /* joinable == 0: the cause */
} NetRoom;
/* the rooms (at most max) and the browser's state: 0 online off, 1 waiting for the lobby, 2 the lobby does not answer
 * (an older lobby), 3 listed. Calling it keeps the list fresh (asked every 2 s while called). Never blocks long. */
int net_rooms_get(NetRoom *out, int max, int *state);
const char *net_build_id(void);             /* this game's build id ("ssbu-recomp-ldn1-13.0.5[+m<hash>]") */
const char *net_mods_text(void);            /* this game's mods ("none" or "name (hash), ...") */

/* O2 (plan\phases\O2_matchmaking.md): "Find an opponent" (F1 > Online), net_relay.c. The lobby pairs two searching players
 * of the same build id and lobby code and says who hosts; the host creates the Local Wireless room, the other finds it
 * first in the game's Rooms List. */
enum { MM_IDLE = 0, MM_SEARCHING, MM_MATCHED, MM_TIMEOUT, MM_PEER_LEFT, MM_TOGETHER, MM_EXPIRED,   /* (the lobby's states) */
       MM_ASKING, MM_OLD_LOBBY, MM_OFFLINE };                               /* asked, no answer yet; an older lobby; online off / not joined */
enum { MM_ROLE_HOST = 1, MM_ROLE_JOIN = 2 };
typedef struct {
    int state, role, room_open;             /* MM_*, MM_ROLE_* (MATCHED / TOGETHER), the host's room is open (listed) */
    uint32_t peer;                          /* the opponent's virtual address */
    char peer_name[33];
    int waited_s;                           /* seconds searching, or since the match */
    int players, searching, code_players;   /* lobby counts: players of this build and code, of them searching, players of
                                               every build of this code; -1 = not known (an older lobby / not joined yet) */
    int kind;                               /* (R3 net3) 1 = a Local Wireless search (F1 > Online), 2 = a rollback-match search (rb_net.c) */
} NetMatch;
void net_match_find(void);                  /* start searching (again) */
void net_match_cancel(void);                /* stop searching, or leave the match (the other player is told) */
void net_match_get(NetMatch *out);          /* never blocks */
/* (R3 net3, lobby 1.4) a search for a ROLLBACK match (rb_net.c: Smash versus with rollback on, in lobby / LAN mode, outside
 * a Local Wireless room): paired only with another such search; MM_MATCHED / MM_TOGETHER = the opponent is known, its
 * address is where the rollback messages go (net_rb_send) until the next search. */
void net_match_find_rb(void);
void net_match_find_rb_key(uint64_t key);    /* (2026-11-02) the same, paired only with a search of the same key (a Battle Arena: its gathering id) */

/* Ranked ladder (lobby 1.5, tools/net/ladder.py): this player's standing as the lobby last said it (WELCOME, RESULT_ACK;
 * F1 > Online), and the result of a rollback match that ladder_report.c hands over at its end (sent until acknowledged). */
enum { NET_LADDER_OFF = 0, NET_LADDER_UNKNOWN, NET_LADDER_UNRANKED, NET_LADDER_RANKED };
typedef struct {
    int state;                              /* NET_LADDER_*: off (SSBU_LADDER=0 / online off), not told yet (an older lobby says nothing) */
    int rating, rd, wins, losses, place;    /* (ranked) Glicko-2 rating and deviation, sets won and lost, place in the table */
    char text[33];                          /* the ladder name (ranked) or why not ranked */
    int last_outcome;                       /* the last match's result: -1 none, 0 waiting for the other game, 1 counted, 2 draw,
                                               3 disputed, 4 not ranked */
    int set_mine, set_theirs;               /* the set's games won by each, after that result */
    /* (2026-11-07, lobby 1.8) the score shown over an online fight: wins / losses of each fighter of this match, counted by
     * the lobby per player (its ladder id or name) over the session; score_on = told for the opponent of this match */
    int score_on;
    int score_w[2], score_l[2];             /* [0] this player, [1] the opponent */
    char score_name[2][33];                 /* their names: the ladder name, else the lobby name */
    /* (2026-12-01) ranks (tools/net/ladder.py; the 'R''K' block of WELCOME and RESULT_ACK): NET_RANK_* codes */
    int rank, rating_rank;                  /* this player's rank (Leyenda included), the rank its rating alone is worth */
    int placed, placement;                  /* counted games this season, games the placement needs (10) */
    int beaten, beaten_need;                /* distinct opponents beaten this season, the distinct wins the next locked rank needs (0: none) */
    int score_rank[2];                      /* the ranks of the two fighters of this match (SCORE) */
    /* the last settled game (RESULT_ACK's 'G''M' block): game_seq goes up by one each time one comes in */
    int game_seq, game_rank_before, game_rank, game_delta, game_weight, game_why;
    char game_opp[33];
} NetLadder;
/* (2026-12-01, finding a rival without a group chat) the open Battle Arenas the lobby knows (PONG's "OA" block, lobby 2.0):
 * where a host waits alone for a rival (the longest waiting first, never this player's own), how many are being played,
 * and whether this player is in a Battle Arena now (as the lobby saw it). The public Arena ID "RIVAL" (nex_server.py)
 * sends a player to the first of them. known = 0: an older lobby (no block). */
typedef struct { unsigned gid; char code[6]; int rank, waited_s; char name[33]; } NetOpenArena;
typedef struct { int known, in_arena, waiting, playing, n, age_ms; NetOpenArena a[4]; } NetOpenArenas;
void net_open_arenas_get(NetOpenArenas *o);
/* (2026-12-01) 21 Gran Maestro came in between; Leyenda moved from 21 to 22 (no season had ended: nothing stored with 21) */
enum { NET_RANK_NONE = 0, NET_RANK_PLACEMENT = 1, NET_RANK_FIRST = 2, NET_RANK_LAST_DIV = 19, NET_RANK_MAESTRO = 20, NET_RANK_GRAN_MAESTRO = 21,
       NET_RANK_LEYENDA = 22 };
/* why a game counted the way it did (ladder.py WHY_*) */
enum { NET_WHY_COUNTED = 0, NET_WHY_SAME_NET, NET_WHY_PAIR_CAP, NET_WHY_REVIEW, NET_WHY_DISPUTED, NET_WHY_DRAW, NET_WHY_UNRANKED,
       NET_WHY_OPP_LEFT, NET_WHY_YOU_LEFT, NET_WHY_REDUCED, NET_WHY_VOID, NET_WHY_PLACEMENT_OPP /* (2026-12-01) */ };
void net_ladder_get(NetLadder *out);        /* never blocks */
/* (2026-12-09, owner: "que quiten 40 pts esos casos y que salga un warning grande al jugador ... dandole la razon") a ranked
 * game this player lost by leaving it (tools/net/ladder.py LEAVE_PENALTY): the lobby sends it (LEFT_NOTICE) until the game
 * says it showed it (net_left_notice_seen). kind: 1 quit from the pause on the last stock, 2 the game / internet dropped on
 * the last stock, 3 closed the game after losing, 4 left the match (disconnected) in the fight, 0 other */
typedef struct { unsigned gid; int kind, delta, rating; long long at; char opp[33]; } NetLeftNotice;
int net_left_notice_get(NetLeftNotice *out);   /* 1 = one waiting to be shown */
void net_left_notice_seen(unsigned gid);
/* (2026-12-09) this game is ending in an error (a crash; kind 2: an online fight left because a game error could not be
 * repaired): the lobby is told at once (CRASHED), so the game it does not report is not counted as left. Any thread, from
 * a crash handler too: no locks, no allocation. */
void net_crash_notice(int kind);
/* (2026-12-04) this game's account code ("SSBU-" + base32 of graphics.ini ladder_id / ladder_key with a check), to log in on
 * the lobby's web pages; 0 without an identity (online play or the ladder off). n >= 96. */
int net_account_code(char *out, int n);
/* (2026-11-22) a Battle Arena's table as the lobby last said it (ROOM_SCORE, every 2 s while this player is of the room):
 * every player of the room, most wins first. n = 0 or age_ms large: none to show. */
typedef struct { int n, age_ms; unsigned gid; struct { char name[33]; int w, l, me, rank, rating; } row[16]; } NetRoomScore;   /* rank: NET_RANK_* (2026-12-01) */
void net_room_score_get(NetRoomScore *out); /* never blocks */
enum { NET_LADDER_F_ABANDON = 1, NET_LADDER_F_DISCONNECT = 2, NET_LADDER_F_STOCKS_FALLS = 4,
       NET_LADDER_F_PAD_LOST = 8,           /* (2026-12-06, lobby 2.9) a controller of this PC was unplugged during the fight */
       NET_LADDER_F_PEER_STALLED = 16,
       NET_LADDER_F_PAUSED_P1 = 32, NET_LADDER_F_PAUSED_P2 = 64 };     /* (2026-12-09) an abandoned game: the player whose pause was open (his + in the final pads) */    /* (2026-12-06) the other game stopped sending its moves for 10 s (this one left the match) */   /* 4 (2026-11-07): stocks left = the rule's stocks less the falls */
typedef struct {
    uint64_t seed;                          /* the match handshake's seed: the same on both games */
    int slot;                               /* this game's player: 0 = player 1 */
    int rule_kind, stock;                   /* the agreed rules (1 = stock, stocks each) */
    int flags;                              /* NET_LADDER_F_* */
    uint32_t stage;                         /* the stage played (match block + 0x420) */
    uint64_t chara[2];                      /* the agreed ui_chara ids of player 1 and 2 */
    int stocks[2], dmg10[2];                /* stocks left, damage in tenths of a percent, at the last final frame */
    uint32_t frames, desyncs;               /* fight frames to that frame; checksum mismatches seen in the match */
} NetLadderResult;
void net_ladder_result(const NetLadderResult *r);

/* Arena (lobby 1.6, F1 > Arena, net_relay.c): a queue of players of this build and lobby code taking turns at 1-on-1
 * rollback matches (Smash versus); the winner stays. During this player's turn a Smash (versus) match searches the lobby
 * for the opponent of the turn by itself (net_session.c rbn_handshake). */
enum { NET_ARENA_OUT = 0, NET_ARENA_WAITING, NET_ARENA_TURN, NET_ARENA_PLAYING };
typedef struct { char name[33]; int streak; } NetArenaEntry;
typedef struct {
    int known;                              /* the lobby answered (0: not joined yet, or an older lobby without the arena) */
    int in;                                 /* this player asked to be in the queue */
    int status, place, streak, streak_limit, secs;   /* NET_ARENA_*, place in the queue (1 = next), wins in a row, the lobby's
                                               limit (0 none), seconds in this status */
    char opponent[33];                      /* (turn / playing) */
    int has_match, match_state;             /* the match of the arena now: NET_ARENA_TURN (not started yet) or NET_ARENA_PLAYING */
    NetArenaEntry match[2];
    int nqueue;
    NetArenaEntry queue[16];
    /* (room, 2026-10-30) a player makes the room and is its host (the lobby in its game in LAN mode); one room at a time */
    int has_room, is_host, room_players;    /* a room is open, this player is its host, players in it (queue + match) */
    char host[33];                          /* the host's name */
    int why;                                /* why this player was last taken out: 0 none, 1 removed by the host, 2 the room closed, 3 turn not started */
    int making;                             /* this game is making a room (becoming the network's lobby first) */
} NetArena;
void net_arena_get(NetArena *out);          /* never blocks; while it is called the state is asked for every second */
void net_arena_join(int in);                /* 1 = into the queue, 0 = out of the arena */
int net_arena_turn(void);                   /* 1 = this player's turn (or match) in the arena now */
int net_arena_queued(void);                 /* 1 = in the room's queue, its turn or its match (a Smash match then waits for the turn) */
void net_arena_create(void);                /* make a room and be its host (and in its queue) */
void net_arena_close(void);                 /* the host closes its room */
void net_arena_kick(const char *name);      /* the host removes a player from its room */

/* (2026-12-05, owner) TOURNAMENTS inside the game (lobby 2.6, tools/net/tournament.py; the main menu's "Tournament"):
 * double elimination, best of 3 (top 8 and the finals best of 5), 3 stocks, the 8 legal stages. What the lobby last said
 * (TOURNEY_STATE: the list and this player's set; TOURNEY_DOC: the bracket of the tournament looked at) and the requests
 * (each sent until the lobby acknowledges it). The rollback search (net_session.c) holds a tournament player at the
 * set-up until both players of its set are ready (net_tourney_turn). Ported from the feature/torneos-ladder branch. */
#define NET_T_LIST 8
#define NET_T_MAX 128
#define NET_T_SETS 256
#define NET_T_GAMES 640
#define NET_T_STAGES 12
#define NET_T_FLAGS 6
typedef struct { int id, players, signed_up, organizer; char state[12]; char name[33]; } NetTourneyItem;
typedef struct { int dq, rating; char name[33]; } NetTourneyEntrant;          /* rating -1: none yet */
typedef struct { int id, round, p[2], winner, score[2], bo; char br; char state[10];   /* br W / L / G; p: entrant, -1 a bye, -2 not known yet */
                 int live, live_game, flag; char live_phase[8], live_stage[24]; } NetTourneySet;   /* live: being played now (its game, phase, stage); flag: waits for the organizer */
typedef struct { int set, game, winner; char stage[24]; uint64_t chara[2]; } NetTourneyGame;   /* a game played: winner side, its stage, the fighters (0 unknown) */
typedef struct { int tid, set, review; char text[160]; } NetTourneyFlag;       /* a set waiting for this organizer (review 1: its game is held) */
/* (2026-12-08, owner: "a big banner in the game to sign up for Thursday's tournament"; "reusable for other announcements") a
 * main-menu banner ("an" lines; tools/net/tournament.py ads_for): the organizers write them on the web page, a tournament with a
 * start time makes its own. tid: the tournament it invites to (0 none; signed_up: this player is in it); when: a time shown in
 * this PC's own time with a countdown (0 none); style gold / red / blue / green / purple; art "stage:<id>" / "fighter:<id>" ("") */
#define NET_ADS 3
typedef struct { int id, tid, signed_up; long long when; char style[12], art[44], title[100], sub[192]; int nchips; char chips[3][64]; } NetAd;
typedef struct {
    int known, off, account, can_create, pending;  /* off: the lobby has none; pending: a request not acknowledged yet */
    char err[160];                                 /* the lobby's answer to the last request ("" = done) */
    int n; NetTourneyItem list[NET_T_LIST];
    int focus, version;                            /* the tournament looked at (0 none), its bracket's version here (0: not here yet) */
    char tstate[12], seed_mode[10], organizer[33], name[33];
    int bo, bo_top8, bo_finals, bans, stocks;
    int nstarters, ncps; char starters[NET_T_STAGES][24], cps[NET_T_STAGES][24];
    int nent; NetTourneyEntrant ent[NET_T_MAX];
    int nsets; NetTourneySet sets[NET_T_SETS];
    int ngames; NetTourneyGame games[NET_T_GAMES];
    int nplaces; int places[NET_T_MAX][2];         /* place, entrant */
    /* this player in the tournament looked at */
    int me, set, side, host;                       /* entrant (-1: not in it), its set now (-1: none), its side, it hosts the match */
    char status[8]; int place;                     /* without a set now: "wait", "out", "dq" or "done" (place) */
    char opp[33]; int mine, theirs, need, game, rule_stocks;
    char phase[8]; int my_turn, left; char stage[24];   /* phase strike / ban / pick / chars / go / playing / review; my_turn: a stage step is ours */
    int npool, nstruck; char pool[NET_T_STAGES][24], struck[NET_T_STAGES][24];
    int first;                                     /* the fighter order: 0 both blind (game 1), 1 this player first, 2 the other first */
    int ready_me, ready_them; uint64_t their_chara; char their_chara_name[33];   /* (their fighter: when they chose first) */
    int go;                                        /* both ready: the match may start */
    int own_id, own_in; char own_state[12], own_name[33];   /* the player's own tournament, whatever the list looks at ("mt"); own_in: checked in */
    char br; int round, set_bo, turn_secs;         /* its set: W / L / G, round, best of; seconds left of a stage step (-1 none) */
    char next_br; int next_round; char next_who[80];   /* without a set: the next one (next_br 0: none known) */
    /* (lobby 2.6) failures and disputes */
    int dcw_who, dcw_secs;                         /* a disconnected player's clock: -1 none, 0 this player, 1 the other one; seconds left */
    char review[120];                              /* the set's game waits for the organizer ("" no): why */
    int nlog; char log[3][160];                    /* the set's last history lines */
    int nflags; NetTourneyFlag flags[NET_T_FLAGS]; /* the organizer: sets waiting for a decision */
    /* (2026-12-05) */
    long long start_at;                            /* the tournament starts by itself then (epoch s, UTC; 0: the organizer starts it) */
    int ns_secs, ns_me;                            /* the set waits for a player to show up: seconds left (-1: no clock); ns_me 1: this player is the one awaited */
    /* (2026-12-05, lobby 2.7) a set watched from the bracket ("wt"; w_tid 0: none): its game's group, go (both its players
     * ready: the game starts now), the game's number, on (that game is being played), this game's seat among the watchers
     * (2.., 255: not waited for), "A vs B"; this player's own set: its watchers' group and how many to wait for ("sp") */
    int w_tid, w_set, w_go, w_game, w_on, w_seat; uint32_t w_gid; char w_names[80];
    uint32_t sp_gid; int sp_n;
    /* (2026-12-06, lobby 2.9) a game cut by a disconnection or a desync ("cut"; cut_secs -1: none): seconds left to choose,
     * who cut it (0 unknown, 1 this player, 2 the other), the stocks left (-1 unknown), the choices (0 none, 1 Play again,
     * 2 Dispute), why; the watchers of this player's set the game still waits for ("spw"; spw_n 0: none), seconds left */
    int cut_secs, cut_culprit, cut_mine, cut_theirs, cut_cmine, cut_ctheirs; char cut_why[80];
    int spw_n, spw_secs;
    /* (2026-12-08) the main menu's banners (every game of the build, account or not), and the prizes of the tournament looked
     * at (rating points of the 1st, 2nd, 3rd places; nprizes 0: none) */
    int nads; NetAd ads[NET_ADS];
    int nprizes, prizes[3];
} NetTourney;
void net_tourney_get(NetTourney *out);           /* never blocks; while the Tournament screen asks, the lobby is asked every second. (big: keep it static) */
void net_tourney_peek(NetTourney *out);          /* the same, without asking the lobby more often */
void net_tourney_look(int tid);
void net_tourney_create(const char *name, int bo, int bo_top8, int bo_finals, int bans, int stocks, int noshow_min);   /* noshow_min: 0 = never */
enum { NET_T_SIGNUP = 1, NET_T_WITHDRAW = 2, NET_T_START = 4, NET_T_CANCEL = 5, NET_T_CHECKIN = 13, NET_T_OPEN_CHECKIN = 14 };
void net_tourney_simple(int op, int tid);        /* NET_T_* */
void net_tourney_seed_mode(int tid, int mode);   /* 0 rating, 1 random, 2 manual */
void net_tourney_move(int tid, int from, int to);
void net_tourney_dq(int tid, int entrant);
void net_tourney_result(int tid, int set, int winner);   /* the organizer's: the set to side 0 / 1, -1 clears it */
void net_tourney_decide(int tid, int set, int side);     /* (2.6) the organizer on a set's game: side 0 / 1 wins it, -1 played again */
void net_tourney_hold(int tid, int set);                 /* (2.6) the organizer stops a set (until a decision) */
void net_tourney_cut(int tid, int choice);               /* (2.9) a cut game of this player's set: 1 Play again, 2 Dispute */
enum { NET_T_PROBLEM_LAG = 0, NET_T_PROBLEM_RULES, NET_T_PROBLEM_CHEAT, NET_T_PROBLEM_OTHER };
void net_tourney_problem(int reason);                    /* (2.6) this player reports a problem with its set (NET_T_PROBLEM_*) */
void net_tourney_stage(int tid, int set, const char *stage);
const char *net_tourney_stage_name(const char *stage);   /* "battle_field" -> "Battlefield" */
int net_tourney_queued(void);                    /* (net_session.c) this player has a set to play now */
int net_tourney_turn(void);                      /* ... and both players are ready: the match may start */
void net_tourney_ready(uint64_t chara, int confirm);     /* at the set-up with that fighter (sent until acknowledged) */
void net_tourney_unready(void);
int net_tourney_match(char *stage, int n, int *stocks);  /* the set's stage (internal name) and stocks for the host's proposal; 0: none */
int net_tourney_start(void);                     /* (2026-12-05, the Tournament screen) both ready: the fight from the main menu now (1: asked for) */
int net_tourney_in_match(void);                  /* a tournament game started here is on */
long long net_tourney_over_ms(void);             /* ms since the last tournament game here ended (-1: none) */
void net_tourney_watch(int tid, int set);        /* (lobby 2.7) watch that set of that tournament from its next game on (set -1: stop) */
void net_tourney_watch_ready(int ready);         /* (lobby 2.9) the Tournament screen's frame: a watcher able to go to the watched set's next game (sent when it changes) */
int net_tourney_watch_start(void);               /* (the Tournament screen) the watched set's game starts: the fight from the main menu, to watch it (1: asked for) */
int net_tourney_watch_pending(uint32_t *gid, int *seat);  /* (net_session.c) this game's fight is a watched set's game: its group, this game's seat */
int net_tourney_spec(uint32_t *gid, int *n);     /* (net_session.c) this player's set: its watchers' group, how many to wait for (0: no set) */

/* (2026-11-21, lobby 1.9) A HALL: a room where several pairs play rollback matches at the same time (Smash versus). It
 * has a code of 5 characters and stations of two players, who play each other until one stands up. A player sits at a
 * station (and waits there for a rival) or challenges a free player; when the other accepts both sit at a new station.
 * While this player sits at a station a Smash (versus) match waits for the rival and searches the lobby for it by itself
 * (net_session.c rbn_handshake, through net_arena_queued / net_arena_turn). */
enum { NET_HALL_OUT = 0, NET_HALL_IN, NET_HALL_NONE, NET_HALL_FULL };                 /* status */
enum { NET_HP_FREE = 0, NET_HP_SEATED, NET_HP_MATCHED, NET_HP_PLAYING, NET_HP_QUEUED /* (lobby 2.2) in a station's line: watches its matches */ };              /* a player's state */
enum { NET_HALL_LEAVE = 0, NET_HALL_ENTER = 1, NET_HALL_LOOK = 2 /* (2.1) the open halls: net_hall_list */, NET_HALL_MAKE = 3, NET_HALL_CHALLENGE, NET_HALL_ACCEPT, NET_HALL_DECLINE, NET_HALL_SIT, NET_HALL_STAND, NET_HALL_CANCEL,
       NET_HALL_READY, NET_HALL_NOT_READY /* (2026-12-04, lobby 2.1) + in the hall's screen: the match starts when both players are */,
       NET_HALL_QUEUE, NET_HALL_UNQUEUE /* (2026-12-04, lobby 2.2) in line at the station `argument` / out of the line */,
       NET_HALL_BACK /* (2026-12-04, lobby 2.3) this game is back in the hall after its match (its results over): the station's next match waits for everyone */ };
#define NET_HALL_STATIONS 30                    /* (2026-12-05, owner, lobby 2.4) stations of the one Custom Room */
typedef struct { uint32_t ip; char name[33]; int state, station; int rank, rating; } NetHallMember;      /* (lobby 2.5) rank: NET_RANK_* (0 none), rating (0 none) */
#define NET_HALL_MEMBERS 100                    /* (2026-12-05, lobby 2.5) the whole room (HALL_ROSTER) */
typedef struct { int number, playing; uint32_t p1, p2; int w1, w2; int nq; uint32_t q[6];
                 int fl[2]; uint8_t qf[6]; int fl_known, left; uint32_t ch[2]; int wmask, wa_known, nwatch, wn_known; } NetHallStation;      /* (lobby 3.1) nwatch: all its watchers (q holds the first 6 of the line only) */      /* (lobby 3.0) wmask: bit k = q[k] only watches; wa_known: the lobby sends it */
#define NET_HALL_LINE_MOST 2                    /* (2026-12-08, owner, lobby 3.0) players in a line to play / watchers of a station */
#define NET_HALL_WATCH_MOST 4
#define NET_HALL_WATCH_MANY 100                 /* (lobby 3.1, owner: "4 to play, but more spectators") with NET_HALL_MANY_WATCHERS: past the first 4 */
#define NET_HALL_MANY_WATCHERS 0x200
#define NET_HALL_AS_WATCHER 0x100               /* (lobby 3.0) NET_HALL_QUEUE's argument: station | this = only watch */      /* (2.2) nq, q: its line; (2.3) fl: its players' flags (1 ready, 2 its game at the match start), qf: its line's (2 here to watch); (2.8) ch: its players' fighters (CRC-32 of "ui_chara_<name>", 0 unknown) */
typedef struct {
    int known;                              /* the lobby answered lately (0: not yet, or an older lobby without halls) */
    int asked;                              /* this game asks to be in a hall */
    int status;                             /* NET_HALL_* */
    char code[6];
    uint32_t me;                            /* this player's lobby address */
    int state, station, secs;               /* NET_HP_*, its station (0 none), seconds in that state */
    uint32_t opp; char opp_name[33];        /* the other player of its station */
    uint32_t from; char from_name[33];      /* who challenges this player (0 nobody) */
    uint32_t to;                            /* whom this player challenges (0 nobody) */
    int nmembers; NetHallMember members[NET_HALL_MEMBERS];      /* (lobby 2.5: everyone, with rank and rating, from HALL_ROSTER) */
    int total;                              /* (lobby 2.4) everyone in the hall (members[] holds the ones that matter to this player first) */
    int nstations; NetHallStation stations[NET_HALL_STATIONS];
    int ready_me, ready_opp;                /* (lobby 2.1) this player / the other one of its station ready to start; -1: an older lobby (+ starts at once) */
    int sp_watch;                           /* (2.2) this player was in line before that match started: it watches it (a match already on: the next one) */
    int sp_known; uint32_t sp_gid; int sp_seat, sp_station, sp_playing, sp_both, sp_nq;      /* (lobby 2.2) this player's station or line: its match id, the seat (0 / 1 fighters, 2 + place in line, 255 none), playing, both ready, line length */
} NetHall;
void net_hall_get(NetHall *out);            /* never blocks */
void net_hall_op(int op, uint32_t arg, const char *code);    /* NET_HALL_*: arg = a player's address or a station number; code for ENTER */
const char *net_hall_name(const NetHall *h, uint32_t ip);    /* a member's name ("" unknown) */
/* (2026-12-08, lobby 3.4, owner: "a chat in the Ranked Room") the room's chat: the last NET_CHAT_KEEP lines, oldest first.
 * kind 0: a player's (name), 1: the room's, 2: to this player only (too fast, muted). Texts are UTF-8, bad words already
 * **** (the lobby filters them). */
#define NET_CHAT_KEEP 40
#define NET_CHAT_MOST 100                   /* characters in one message */
typedef struct { uint32_t seq; int kind; char name[33]; char text[256]; } NetChatLine;
int net_hall_chat_get(NetChatLine *out, int max);            /* never blocks; -> lines copied (the newest ones) */
long net_hall_chat_version(void);                            /* changes with every new line */
int net_hall_chat_say(const char *utf8);                     /* 1: on its way; 0: not in the room */
/* (2026-12-04, lobby 2.1) every hall is public: net_hall_op(NET_HALL_LOOK) asks the lobby for the open halls of this
 * build and lobby code (the Custom Room page's "Join a room"); the answer, the fullest first: */
typedef struct { char code[6]; int members, playing; char owner[33]; } NetHallListEntry;
typedef struct { int known; unsigned long long age_ms; int n; NetHallListEntry halls[20]; } NetHallList;      /* known 0: no answer yet (an older lobby) */
void net_hall_list(NetHallList *out);       /* never blocks */
/* the fighter chosen in the hall's screen (its internal name, as in ui_chara_<name>; "" = the one of the game's own
 * character select): used for this player's side of a hall's match (debug_mode.c hs_apply, net_session.c) */
void net_hall_pick_set(const char *internal);
const char *net_hall_pick(void);
int net_pick_colour(void);                       /* (2026-12-05, owner) the colour chosen in the Custom Room / Tournament fighter grid: 0..7, -1 none */
void net_pick_colour_set(int colour);
/* (2026-12-04) the stage chosen in the hall's screen (its internal name, as in ui_stage_<name>, one of the legal ones;
 * "" = none): this player's stage pick for the hall's matches (debug_mode.c hs_apply; the handshake draws one of the two
 * players' picks), hazards off */
/* (2026-12-04) the name-tag profile (controls) chosen in the hall's screen for this player's matches: its index in the save,
 * -1 = none (the game's default controls) */
void net_hall_ctl_set(int profile, const char *name);
int net_hall_ctl(void);
const char *net_hall_ctl_name(void);
void net_hall_stage_set(const char *internal);
const char *net_hall_stage(void);
uint64_t net_hall_stage_id(void);
uint64_t net_hall_stage_music(uint64_t stage_id);      /* (2026-12-04) a music track of that legal stage, as its Stage screen sets it (0: unknown) */          /* its ui_stage value, 0 = none (not in a hall, halls off, nothing chosen) */
uint64_t net_hall_chara(void);              /* its ui_chara value, 0 = none (not in a hall, halls off, nothing chosen) */
/* (2026-11-22) matches started from the hall's screen. net_hall_member: in a hall (halls on). net_hall_get_ready: the port
 * plays the game's screens itself until the game waits for the hall's matches (nnhid.c: the hall's pilot). After a match the
 * two of a station play again only when each has said so (net_hall_ready_set(1): "Rematch"); a new rival needs no word. */
int net_hall_member(void);
/* (2026-12-04, lobby 2.2) the match of this player's station or line: 1 = known (gid its id, seat 0 / 1 a fighter, >= 2 in its
 * line: a spectator; nq the line's length; go: it is being played or both players are ready) */
int net_hall_watch(uint32_t *gid, int *seat, int *nq, int *go);
/* (2026-12-04, owner) in line at a station whose match is already on: watch that one now (from its start, faster until the
 * view catches up) instead of the next one */
void net_hall_watch_now(void);
void net_hall_get_ready(void);
int net_hall_ready(void);
void net_hall_ready_set(int on);
void net_hall_match_over(void);             /* rollback_controller.c: a rollback match ended */
void net_hall_parked(uint64_t chara, int by_pilot);      /* net_session.c: the game waits in a hall match's handshake; its own fighter there */
int nnhid_pilot_on(void);                   /* nnhid.c: 0 off, 1 pressing through the results, 2 through the menus */
void nnhid_pilot(int mode);
#ifdef __cplusplus
}
#endif
#endif
