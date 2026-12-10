/* Ranked ladder (lobby 1.5, tools/net/ladder.py): the result of an online rollback match, handed to net_relay.c (RESULT)
 * when the fight is over. Both games send theirs; the lobby counts the game only when the two agree, so what is sent must
 * be the same on both: the state of the last FINAL frame of the fight.
 *  - net_session.c rbn_pass_hash, after every pass (re-run passes included): the stocks of both fighters (their
 *    information records) and the damage the fighters' frame line noted in that pass (fighter_host.c, the game's own
 *    getter), kept per frame; a re-run pass of a frame replaces what the pass on a guess kept;
 *  - net_session.c rbn_finalize: a frame whose pads of both players are known and that no rollback can change any more is
 *    final: its sample becomes the result;
 *  - rollback_controller.c rbg_fight_off (an agreed rollback match is over): the result goes to the lobby.
 * Flags: a match that ended with both players still holding stocks before the time limit (someone left it) is marked
 * abandoned; one where the other game went silent (5 s) disconnected. The lobby counts neither.
 * SSBU_LADDER=0: nothing kept, nothing sent. No game content in this file. SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../net_stats.h"
#include "../rollback.h"

int rbn_started(void);
int rbn_local_player(void);
int rbn_peer_gone(void);
uint64_t rbn_match_seed(void);
long long rbn_desyncs(void);
int dm_ladder_match(int *rule_kind, int *stock, uint64_t chara[2], uint32_t *stage);      /* debug_mode.c */
int dm_ladder_stocks(int entry);
int dm_ladder_deaths(int entry);
int dm_arena_fighters(int seat_of_rank[2]);            /* debug_mode.c: the seats of players 1 and 2 ({0, 1} outside a Battle Arena) */

#define LR_RING 512                                     /* frames kept (more than any rollback window) */
#define LR_TIME_LIMIT (7 * 60 * 60)                     /* the ladder's 7 minutes, in fight frames */
typedef struct { long long frame; int stocks[2], deaths[2]; float dmg[2]; } LrSample;
static int g_lr_on = -1;
static float g_lr_dmg[2];                               /* the damage noted by the pass running now */
static LrSample g_lr_ring[LR_RING], g_lr_last;
static int g_lr_have, g_lr_gone;
static NetLadderResult g_lr_result; static int g_lr_result_ok;      /* (2026-12-05) replay.c: the last match's result */
/* (2026-12-06, lobby 2.9: who caused a cut tournament game) a controller of this PC unplugged during the fight
 * (nnpad_sdl.c, nnhid.c), and the other game that stopped sending its moves (rollback_controller.c) */
static volatile int g_lr_pad_lost, g_lr_peer_stalled;
int ladder_last_result(NetLadderResult *r) { if (!g_lr_result_ok) return 0; *r = g_lr_result; return 1; }

static int lr_on(void) {
    if (g_lr_on < 0) { const char *e = getenv("SSBU_LADDER"); g_lr_on = !(e && e[0] == '0'); }
    return g_lr_on;
}
int rbn_spectating(void);
void ladder_note_pad_lost(void) {
    if (!lr_on() || !rbn_started() || rbn_spectating()) return;
    g_lr_pad_lost = 1;
    printf("[online] result: a controller of this PC was unplugged during the online fight (the tournament's lobby is told)\n"); fflush(stdout);
}
void ladder_note_peer_stalled(void) { g_lr_peer_stalled = 1; }
/* (2026-11-22) the fighter entry of player 1 / 2 of the rollback match: its seat. In a Battle Arena of three or more the
 * fighters are not always seats 0 and 1 (seats 0 and 2: entry 1 has no record, so no sample was ever final and no result
 * was sent: those matches were never counted). */
static int lr_entry(int k) { int s[2]; dm_arena_fighters(s); return s[k] >= 0 && s[k] < 8 ? s[k] : k; }
int ladder_wants_damage(void) { return lr_on() && rbn_started(); }
/* fighter_host.c, the fighters' frame line of every pass: entry 0 / 1 = player 1 / 2 */
void ladder_note_damage(int entry, float dmg) { for (int k = 0; k < 2; k++) if (entry == lr_entry(k)) g_lr_dmg[k] = dmg; }
/* net_session.c rbn_pass_hash: pass f is over */
void ladder_pass(long long f) {
    if (f <= 0 || !lr_on() || !rbn_started()) return;
    LrSample *s = &g_lr_ring[f % LR_RING];
    s->frame = f;
    for (int k = 0; k < 2; k++) { int e = lr_entry(k); s->stocks[k] = dm_ladder_stocks(e); s->deaths[k] = dm_ladder_deaths(e); s->dmg[k] = g_lr_dmg[k]; }
}
/* net_session.c rbn_finalize: frame f is final */
/* (2026-12-09, owner: "if someone leaves with pause and he has one stock left, that takes his points away") the pause
 * as the final pads show it, the same on both games: a + of player k opens it, his next + closes it (the other's + in
 * between is not his to close). A match left from the pause (abandoned) tells the lobby whose pause it was. */
/* (2026-12-09) rb_input_get, NOT rbn_pad: rbn_pad notes the read for the frame's checksum (net_session.c hash_pads), and a read
 * here, at the finalization, made this game's checksums differ from the other's from frame 4 on (runtime-a2fbb39: every game desynced) */
static int g_lr_pauser = -1;
static uint64_t g_lr_prevb[2];
void ladder_final(long long f) {
    if (f <= 0 || !lr_on()) return;
    if (rbn_started() && !rbn_spectating())
        for (int k = 0; k < 2; k++) {
            uint64_t b = rb_input_get(k, (int)f, NULL).buttons;
            if ((b & (1ull << 10)) && !(g_lr_prevb[k] & (1ull << 10))) {
                if (g_lr_pauser < 0) g_lr_pauser = k;
                else if (g_lr_pauser == k) g_lr_pauser = -1;
            }
            g_lr_prevb[k] = b;
        }
    const LrSample *s = &g_lr_ring[f % LR_RING];
    if (s->frame == f && s->stocks[0] >= 0 && s->stocks[1] >= 0) { g_lr_last = *s; g_lr_have = 1; }
    if (rbn_peer_gone()) g_lr_gone = 1;
}
static int dmg10(float d) { return d <= 0 ? 0 : d >= 6553.5f ? 65535 : (int)(d * 10.0f + 0.5f); }
/* rollback_controller.c rbg_fight_off: an agreed rollback match is over */
void ladder_fight_off(void) {
    NetLadderResult r;
    int have = g_lr_have;
    LrSample s = g_lr_last;
    g_lr_have = 0; g_lr_result_ok = 0;
    int gone = g_lr_gone, pad_lost = g_lr_pad_lost, stalled = g_lr_peer_stalled, pauser = g_lr_pauser;
    g_lr_pauser = -1; g_lr_prevb[0] = g_lr_prevb[1] = 0;
    g_lr_gone = 0; g_lr_pad_lost = 0; g_lr_peer_stalled = 0;
    memset(g_lr_ring, 0, sizeof g_lr_ring);
    memset(g_lr_dmg, 0, sizeof g_lr_dmg);
    if (!lr_on()) return;
    /* (2026-11-08) the result is the score's and the arena's too, not only the ladder's: every gate that cuts it says so */
    if (!have) { printf("[online] result: no final sample of the match (nothing sent)\n"); fflush(stdout); return; }
    {   int rbn_spectating(void); if (rbn_spectating()) { printf("[online] result: a spectator's view (nothing sent)\n"); fflush(stdout); return; } }   /* (2026-11-02) a Battle Arena's spectator: not its match */
    memset(&r, 0, sizeof r);
    if (!dm_ladder_match(&r.rule_kind, &r.stock, r.chara, &r.stage)) { printf("[online] result: not an agreed online match (nothing sent)\n"); fflush(stdout); return; }
    r.seed = rbn_match_seed();
    /* (2026-11-22) the last fall: the fight is off from the frame of the last KO on, so no pass of the fight ever sampled
     * it (the last sample said 2 falls each of 3 stocks: "no winner", and a match counted only when the winner had more
     * stocks left before the last KO). The falls as the game holds them now, the match over, have it: taken when they are
     * the sample's plus that one fall (anything else: the sample alone, as before). */
    {   int now[2] = {dm_ladder_deaths(lr_entry(0)), dm_ladder_deaths(lr_entry(1))};
        int more = now[0] >= 0 && now[1] >= 0 && s.deaths[0] >= 0 && s.deaths[1] >= 0 ? (now[0] - s.deaths[0]) + (now[1] - s.deaths[1]) : -1;
        printf("[online] result: falls at the last final frame %d / %d, now that the match is over %d / %d (%s)%c", s.deaths[0], s.deaths[1], now[0], now[1],
               more == 1 && now[0] >= s.deaths[0] && now[1] >= s.deaths[1] ? "the last fall counted" : "the last final frame's kept", 10);
        if (more == 1 && now[0] >= s.deaths[0] && now[1] >= s.deaths[1]) { s.deaths[0] = now[0]; s.deaths[1] = now[1]; }
        fflush(stdout); }
    r.slot = rbn_local_player();
    for (int k = 0; k < 2; k++) { r.stocks[k] = s.stocks[k]; r.dmg10[k] = dmg10(s.dmg[k]); }
    /* (2026-11-07, the score) a stock match: the stocks left are the rule's stocks less the falls (dead_count), so a fighter
     * KO'd on its last stock has 0 (its stock count stays 1); NET_LADDER_F_STOCKS_FALLS tells the lobby the stocks are these */
    if (r.rule_kind == 1 && r.stock > 0 && s.deaths[0] >= 0 && s.deaths[1] >= 0) {
        for (int k = 0; k < 2; k++) r.stocks[k] = s.deaths[k] >= r.stock ? 0 : r.stock - s.deaths[k];
        r.flags |= NET_LADDER_F_STOCKS_FALLS;
    }
    {   int w = r.stocks[0] != r.stocks[1] ? (r.stocks[0] > r.stocks[1] ? 0 : 1) : r.dmg10[0] != r.dmg10[1] ? (r.dmg10[0] < r.dmg10[1] ? 0 : 1) : -1;
        printf("[online] match result: %s (falls %d / %d, stock counts %d / %d, stocks left %d / %d of %d, damage %.1f / %.1f%%; this game is player %d)\n",
               w < 0 ? "no winner" : w == 0 ? "player 1 won" : "player 2 won", s.deaths[0], s.deaths[1], s.stocks[0], s.stocks[1], r.stocks[0], r.stocks[1], r.stock,
               r.dmg10[0] / 10.0, r.dmg10[1] / 10.0, r.slot + 1);
        fflush(stdout); }
    r.frames = (uint32_t)s.frame;
    r.desyncs = (uint32_t)rbn_desyncs();
    /* (2026-12-06, owner: "cuando haya un desync que no van a contar puntos avisale en un warning a los jugadores") the
     * lobby never counts a game with a desync (ladder.py check: "desync"): the players are told here, at the end of it,
     * instead of finding out from their points */
    if (r.desyncs) {
        void menu_popup(const char *title, const char *text);
        menu_popup("Desync: this game is not counted",
                   net_tourney_in_match()
                       ? "The two games stopped showing the same match (a desync).\nThis tournament game is not counted: choose Play again or Dispute on the Tournament screen."
                       : "The two games stopped showing the same match (a desync).\nThe points of this game are NOT counted: nobody wins or loses points.");
        printf("[online] result: %u desynced frames: the players are told the game is not counted\n", r.desyncs); fflush(stdout);
    }
    if (gone) r.flags |= NET_LADDER_F_DISCONNECT;
    if (pad_lost) r.flags |= NET_LADDER_F_PAD_LOST;
    if (stalled) r.flags |= NET_LADDER_F_PEER_STALLED;
    if (r.stocks[0] > 0 && r.stocks[1] > 0 && s.frame < LR_TIME_LIMIT - 60) {
        r.flags |= NET_LADDER_F_ABANDON;
        if (pauser == 0 || pauser == 1) { r.flags |= pauser ? NET_LADDER_F_PAUSED_P2 : NET_LADDER_F_PAUSED_P1;
            printf("[online] result: left from the pause of player %d (stocks left %d / %d)\n", pauser + 1, r.stocks[0], r.stocks[1]); fflush(stdout); }
    }
    g_lr_result = r; g_lr_result_ok = 1;
    net_ladder_result(&r);
}
