/* Replays (2026-12-05, owner: "guardar los botones de todas las peleas ... las de todos", plan/replays.md).
 * RECORDING: every agreed rollback match of the Smash kind (ranked, hall, tournament) on both fighters' games is kept as
 * the match a spectator gets (the handshake's RbhMatch, both players' layouts and controls), both players' FINAL pads of
 * every frame, the settled checksum of every 30th frame and the result, and written at the fight-off to
 * <replays dir>/outbox/<unix>_<match id>_p<n>.ssbr; run.py uploads it to the group's server (which keeps one of the two).
 *  - debug_mode.c, at player 2's record of an agreed match: rpl_note_match (both layouts and controls as built here);
 *  - net_session.c rbn_start: rpl_rec_start; rbn_finalize: rpl_rec_frame for each final frame, rpl_rec_check for the
 *    settled checksums;
 *  - rollback_controller.c rbg_fight_off (an agreed match is over): rpl_rec_end, after ladder_report.c's result.
 * PLAYBACK (rpl_play_*): see below. The replays folder: SSBU_REPLAYS_DIR (run.py), else ./replays. SSBU_REPLAYS=0: no
 * recording. The file format is replay.h's. No game content in this file. SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>
#include "../rollback.h"
#include "handshake.h"
#include "replay.h"
#include "../../net_stats.h"

int rbn_local_player(void);
int rbn_spectating(void);
const char *rbn_opp_name(void);                          /* net_session.c: the opponent the lobby found ("" not known) */
const char *net_my_name(void);                           /* net_relay.c: this player's name in the lobby */
int net_hall_fighter_name(int idx, char out[33]);         /* net_relay.c: a hall station's player 1 / 2 */
const char *net_build_id(void);
int ladder_last_result(NetLadderResult *r);              /* ladder_report.c: the result of the match just over (0: none) */

static int rpl_on(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("SSBU_REPLAYS"); on = !(e && e[0] == '0'); }
    return on;
}
const char *rpl_dir(void) {
    static char d[512];
    if (!d[0]) { const char *e = getenv("SSBU_REPLAYS_DIR"); snprintf(d, sizeof d, "%s", e && *e ? e : "replays"); }
    return d;
}

/* ---------------------------------------------------------------- recording */
static CRITICAL_SECTION g_rr_lock; static int g_rr_lock_ok;
static void rr_lock(void) { if (!g_rr_lock_ok) { InitializeCriticalSection(&g_rr_lock); g_rr_lock_ok = 1; } EnterCriticalSection(&g_rr_lock); }
static void rr_unlock(void) { LeaveCriticalSection(&g_rr_lock); }
static RplMatch g_rr_match; static int g_rr_armed, g_rr_on;  /* armed: a match noted at its set-up; on: recording since rbn_start */
static RbPad (*g_rr_pads)[2]; static long long g_rr_cap, g_rr_n;      /* frame f (1 ..) at index f - 1 */
static RplCheck *g_rr_ck; static int g_rr_nck, g_rr_ckcap; static long long g_rr_ck_last;
static long long g_rr_f0;
static char g_rr_names[2][RPL_NAME];

/* debug_mode.c: an agreed match, as this game builds it (kind 0: a Smash match; 1: a room's / Battle Arena's) */
void rpl_note_match(const RbhMatch *m, const uint16_t lay[2][11], const uint8_t ctl[2][RPL_LCTL], int ctl_ok, int kind) {
    if (!rpl_on() || rbn_spectating()) return;
    rr_lock();
    memset(&g_rr_match, 0, sizeof g_rr_match);
    g_rr_match.m = *m; memcpy(g_rr_match.lay, lay, sizeof g_rr_match.lay); memcpy(g_rr_match.ctl, ctl, sizeof g_rr_match.ctl);
    g_rr_match.ctl_ok = (uint8_t)(ctl_ok != 0); g_rr_match.kind = (uint8_t)kind;
    g_rr_armed = 1;
    /* the names now, while the set-up's opponent and the hall's station are still this match's */
    int me = rbn_local_player(); char hn[33];
    memset(g_rr_names, 0, sizeof g_rr_names);
    for (int i = 0; i < 2; i++) {
        if (net_hall_fighter_name(i, hn)) snprintf(g_rr_names[i], RPL_NAME, "%s", hn);
        else if (i == me) snprintf(g_rr_names[i], RPL_NAME, "%s", net_my_name());
        else snprintf(g_rr_names[i], RPL_NAME, "%s", rbn_opp_name());
    }
    rr_unlock();
    printf("[replay] match noted for recording (%s, players %s / %s)\n", kind ? "a room's match" : "a Smash match", g_rr_names[0], g_rr_names[1]); fflush(stdout);
}
void rpl_rec_start(long long f0) {
    rr_lock();
    g_rr_on = g_rr_armed && rpl_on() && !rbn_spectating() && rpl_play_active() == 0;
    g_rr_armed = 0; g_rr_n = 0; g_rr_nck = 0; g_rr_ck_last = 0; g_rr_f0 = f0;
    rr_unlock();
}
/* net_session.c rbn_finalize: frame f is final with these pads */
void rpl_rec_frame(long long f, const RbPad *p0, const RbPad *p1) {
    if (!g_rr_on || f < 1) return;
    if (f > g_rr_cap) {
        long long nc = g_rr_cap ? g_rr_cap * 2 : 60 * 60 * 8;
        while (nc < f) nc *= 2;
        if (nc > RPL_MAX_FRAMES) nc = RPL_MAX_FRAMES;
        if (f > nc) return;                              /* (a fight longer than RPL_MAX_FRAMES: the rest not kept) */
        void *q = realloc(g_rr_pads, (size_t)nc * sizeof *g_rr_pads);
        if (!q) { g_rr_on = 0; printf("[replay] out of memory: this match is not recorded\n"); fflush(stdout); return; }
        memset((RbPad (*)[2])q + g_rr_cap, 0, (size_t)(nc - g_rr_cap) * sizeof *g_rr_pads);
        g_rr_pads = q; g_rr_cap = nc;
    }
    g_rr_pads[f - 1][0] = *p0; g_rr_pads[f - 1][1] = *p1;
    if (f > g_rr_n) g_rr_n = f;
}
/* net_session.c: the settled checksum of frame f (frames a multiple of RPL_CHECK_EVERY) */
void rpl_rec_check(long long f, uint32_t ck) {
    if (!g_rr_on || f <= g_rr_ck_last || f % RPL_CHECK_EVERY) return;
    if (g_rr_nck == g_rr_ckcap) {
        int nc = g_rr_ckcap ? g_rr_ckcap * 2 : 1024;
        void *q = realloc(g_rr_ck, (size_t)nc * sizeof *g_rr_ck);
        if (!q) return;
        g_rr_ck = q; g_rr_ckcap = nc;
    }
    g_rr_ck[g_rr_nck].frame = (uint32_t)f; g_rr_ck[g_rr_nck].check = ck; g_rr_nck++; g_rr_ck_last = f;
}
static void rr_mkdirs(void) {
    char p[600]; CreateDirectoryA(rpl_dir(), NULL);
    snprintf(p, sizeof p, "%s/outbox", rpl_dir()); CreateDirectoryA(p, NULL);
}
/* rollback_controller.c rbg_fight_off: the match is over (agreed: it ended as an agreed match) */
void rpl_rec_end(int agreed) {
    rr_lock();
    int on = g_rr_on; g_rr_on = 0; g_rr_armed = 0;
    rr_unlock();
    if (!on) return;
    if (!agreed || g_rr_n < 60) { printf("[replay] %s: not kept\n", agreed ? "a match under one second" : "the match was not played to its end as agreed"); fflush(stdout); return; }
    RplHead h; memset(&h, 0, sizeof h);
    memcpy(h.magic, RPL_MAGIC, 4); h.version = RPL_VERSION; h.head_size = sizeof h; h.match_size = sizeof g_rr_match; h.pad_size = sizeof(RbPad);
    h.seed = g_rr_match.m.seed; h.match_id = (uint32_t)(h.seed ^ (h.seed >> 32)) | 1u;
    h.created = (uint64_t)time(NULL); h.kind = g_rr_match.kind; h.recorder = (uint8_t)rbn_local_player();
    h.f0 = (uint32_t)g_rr_f0; h.frames = (uint32_t)g_rr_n; h.nchecks = (uint32_t)g_rr_nck;
    for (int i = 0; i < 2; i++) { h.chara[i] = g_rr_match.m.chara[i]; h.colour[i] = g_rr_match.m.colour[i]; memcpy(h.names[i], g_rr_names[i], RPL_NAME - 1); }
    memcpy(&h.stage, g_rr_match.m.stage, 8); h.rule_kind = g_rr_match.m.rule_kind; h.stock = g_rr_match.m.stock;
    snprintf(h.build, sizeof h.build, "%s", net_build_id());
    h.winner = 255;
    {   NetLadderResult r;
        if (ladder_last_result(&r) && r.seed == h.seed) {
            h.has_result = 1; h.result_flags = (uint32_t)r.flags;
            for (int k = 0; k < 2; k++) { h.stocks[k] = (int8_t)r.stocks[k]; h.dmg10[k] = (uint16_t)r.dmg10[k]; }
            h.winner = r.stocks[0] != r.stocks[1] ? (r.stocks[0] > r.stocks[1] ? 0 : 1) : r.dmg10[0] != r.dmg10[1] ? (r.dmg10[0] < r.dmg10[1] ? 0 : 1) : 255;
        } }
    rr_mkdirs();
    char tmp[700], fin[700];
    snprintf(fin, sizeof fin, "%s/outbox/%llu_%08x_p%d.ssbr", rpl_dir(), (unsigned long long)h.created, h.match_id, h.recorder + 1);
    snprintf(tmp, sizeof tmp, "%s.tmp", fin);
    FILE *f = fopen(tmp, "wb"); int ok = 0;
    if (f) {
        ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(&g_rr_match, sizeof g_rr_match, 1, f) == 1
          && fwrite(g_rr_pads, sizeof *g_rr_pads, (size_t)g_rr_n, f) == (size_t)g_rr_n
          && (!g_rr_nck || fwrite(g_rr_ck, sizeof *g_rr_ck, (size_t)g_rr_nck, f) == (size_t)g_rr_nck);
        ok = fclose(f) == 0 && ok;
    }
    if (ok) { DeleteFileA(fin); ok = MoveFileExA(tmp, fin, 1 /* MOVEFILE_REPLACE_EXISTING */) != 0; }
    if (!ok) DeleteFileA(tmp);
    printf("[replay] %s: %s (%u frames, %d checks, %s / %s, %s)\n", ok ? "match recorded" : "could NOT write the replay", fin, h.frames, g_rr_nck, h.names[0], h.names[1],
           !h.has_result ? "no result" : h.winner == 255 ? "no winner" : h.winner == 0 ? "player 1 won" : "player 2 won");
    fflush(stdout);
}

/* ---------------------------------------------------------------- playback
 * (2026-12-05) A replay is played as a hall spectator watches a match (net_session.c), with the pads and checksums read from
 * the file instead of the fighters' group messages:
 *  - menu.cpp (the Replays screen, from the main menu): rpl_play_start(file) loads it and asks for Smash's fight
 *    (match_start.c match_start_now, as the hall does);
 *  - net_session.c rbn_handshake: rpl_play_match gives the file's match as player 1's MATCH would (g_spec, g_spec_hall);
 *  - net_session.c rbn_drain: the pads of the frames up to the input ring's reach (rpl_play_pads) and the checksums
 *    (rpl_play_check, compared as a spectator compares the fighters');
 *  - rollback_controller.c: pause (no pass), x2..x4 (hidden passes between shown ones), the end (rbg_fight_off ->
 *    rpl_play_over), then back to the main menu and the Replays screen (menu.cpp: rpl_play_take_done).
 * Nothing is sent to anyone: the group id is 0 (rbs_send sends nothing) and a spectator sends no pads. */
static volatile LONG g_rp_on;                            /* 1: loaded, its fight asked for; 2: playing (its handshake taken) */
static volatile LONG g_rp_paused, g_rp_speed = 1, g_rp_quit, g_rp_done, g_rp_desync;
static volatile LONG g_rp_rewind, g_rp_ring;             /* frames to go back (asked, not done yet); the snapshot ring keeps points to go back to */
static volatile LONG g_rp_tk_want, g_rp_tk, g_rp_tk_relatch;
static volatile LONG64 g_rp_tk_at, g_rp_seek;            /* (2026-12-06) the frame it was taken at; a seek: hidden passes up to that frame, then paused */
static volatile LONG g_rp_back;
/* (2026-12-06) the frame advantage (rpl_fadv_note, below) */
/* (2026-12-06) every hit on a shield: its own count (by attacker), from the hit to when each fighter can act */
typedef struct { int on, n, a_at, d_at, hits; } FaHit;      /* hits: touches of one string the one on shield could not act between: one number, "x<hits>" */
static FaHit g_fsh[2]; static int g_fa_sh[2], g_fa_shwas[2], g_fa_stwas[2];
typedef struct { int seq, att, adv, approx; } FaEv;
static FaEv g_fev[16]; static volatile LONG g_fev_n;
static int g_fa_lost[2], g_fa_seen, g_fa_act[2], g_fa_was[2], g_fa_st[2], g_fa_count, g_fa_n, g_fa_at[2], g_fa_def, g_fa_kind;
static volatile LONG g_fa_seq; static int g_fa_adv, g_fa_att, g_fa_shown_kind;
static volatile LONG64 g_rp_cd_until, g_rp_go_until;    /* (2026-12-06) taken over: the 3-2-1 before the fighter is this pad's (GetTickCount64 ms); GO! shown until */
static volatile LONG g_rp_go;                            /* the countdown is over: the pad held now is the next frame's */                          /* back to the frame it was taken at, asked for */
static char g_rp_again[600]; static long long g_rp_again_at;      /* the replay played again from its start up to that frame (too far back for the ring) */              /* (2026-12-06) the takeover: asked for (player + 1), taken (player + 1) */
static RplHead g_rp_h; static RplMatch g_rp_m;
static RbPad (*g_rp_pads)[2]; static RplCheck *g_rp_ck;
static char g_rp_file[600];
int rpl_play_active(void) { return (int)g_rp_on; }

static void rp_free(void) { free(g_rp_pads); g_rp_pads = NULL; free(g_rp_ck); g_rp_ck = NULL; }
/* the file at `path` read and checked: 1 = ready (err "" or a note), 0 = refused (err says why) */
static int rp_load(const char *path, char *err, int n) {
    err[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(err, n, "the file could not be opened"); return 0; }
    RplHead h; RplMatch m; long long len = -1;
    if (fseek(f, 0, SEEK_END) == 0) len = ftell(f);
    fseek(f, 0, SEEK_SET);
    int ok = fread(&h, sizeof h, 1, f) == 1;
    if (!ok || memcmp(h.magic, RPL_MAGIC, 4)) { fclose(f); snprintf(err, n, "not a replay file"); return 0; }
    if (h.version != RPL_VERSION || h.head_size != sizeof h || h.match_size != sizeof m || h.pad_size != sizeof(RbPad)) {
        fclose(f); snprintf(err, n, "a replay of another version (%u; this game reads %d)", h.version, RPL_VERSION); return 0; }
    if (h.kind != 0) { fclose(f); snprintf(err, n, "a room's match: not playable"); return 0; }
    if (h.frames < 60 || h.frames > RPL_MAX_FRAMES || h.nchecks > h.frames / RPL_CHECK_EVERY + 1
        || len != (long long)sizeof h + (long long)sizeof m + (long long)h.frames * 2 * (long long)sizeof(RbPad) + (long long)h.nchecks * (long long)sizeof(RplCheck)) {
        fclose(f); snprintf(err, n, "the file is damaged (its size does not match)"); return 0; }
    RbPad (*pads)[2] = malloc((size_t)h.frames * sizeof *pads);
    RplCheck *ck = malloc(((size_t)h.nchecks + 1) * sizeof *ck);
    ok = pads && ck && fread(&m, sizeof m, 1, f) == 1 && fread(pads, sizeof *pads, h.frames, f) == h.frames
      && (!h.nchecks || fread(ck, sizeof *ck, h.nchecks, f) == h.nchecks);
    fclose(f);
    if (!ok) { free(pads); free(ck); snprintf(err, n, "the file could not be read"); return 0; }
    rp_free();
    g_rp_h = h; g_rp_m = m; g_rp_pads = pads; g_rp_ck = ck;
    g_rp_h.names[0][RPL_NAME - 1] = g_rp_h.names[1][RPL_NAME - 1] = 0;
    if (strncmp(h.build, net_build_id(), sizeof h.build)) snprintf(err, n, "recorded with another build of the game (%.12s; this one %.12s): it may not play the same", h.build, net_build_id());
    return 1;
}
/* menu.cpp, from the main menu: 1 = the replay's fight is on its way; 0 = not (err says why) */
int rpl_play_start(const char *path, char *err, int n) {
    int match_start_now(void);
    if (g_rp_on) { snprintf(err, n, "a replay is already playing"); return 0; }
    if (!rp_load(path, err, n)) { printf("[replay] %s: not played: %s\n", path, err); fflush(stdout); return 0; }
    snprintf(g_rp_file, sizeof g_rp_file, "%s", path);
    InterlockedExchange(&g_rp_paused, 0); InterlockedExchange(&g_rp_speed, 1); InterlockedExchange(&g_rp_quit, 0); InterlockedExchange(&g_rp_done, 0); InterlockedExchange(&g_rp_desync, 0);
    InterlockedExchange(&g_rp_rewind, 0); InterlockedExchange(&g_rp_ring, 0);
    InterlockedExchange(&g_rp_tk_want, 0); InterlockedExchange(&g_rp_tk, 0); InterlockedExchange(&g_rp_back, 0);
    InterlockedExchange64(&g_rp_tk_at, 0); InterlockedExchange64(&g_rp_seek, 0); g_rp_again[0] = 0;
    InterlockedExchange64(&g_rp_cd_until, 0); InterlockedExchange64(&g_rp_go_until, 0); InterlockedExchange(&g_rp_go, 0);
    g_fa_seen = g_fa_count = 0; InterlockedExchange(&g_fa_seq, 0); memset(g_fsh, 0, sizeof g_fsh);
    InterlockedExchange(&g_rp_on, 1);
    if (!match_start_now()) {
        InterlockedExchange(&g_rp_on, 0); rp_free();
        snprintf(err, n, "the fight could not be started from here (go to the main menu first)");
        printf("[replay] %s: not played: %s\n", path, err); fflush(stdout);
        return 0;
    }
    printf("[replay] playing %s: %s vs %s, %u frames (%.0f s), %u checksums%s%s\n", path, g_rp_h.names[0], g_rp_h.names[1], g_rp_h.frames, g_rp_h.frames / 60.0, g_rp_h.nchecks, err[0] ? "; NOTE: " : "", err);
    fflush(stdout);
    return 1;
}
/* net_session.c rbn_handshake: the replay's match (1), as a hall spectator gets it from player 1; 0 = no replay asked */
int rpl_play_match(RbhMatch *out, uint16_t lay[2][11], uint8_t ctl[2][RPL_LCTL], int *ctl_ok) {
    if (g_rp_on == 2) {                                  /* (a second fight after the replay's: not a replay; the Replays screen comes back) */
        rpl_play_over();
        return 0;
    }
    if (g_rp_on != 1) return 0;
    *out = g_rp_m.m; memcpy(lay, g_rp_m.lay, sizeof g_rp_m.lay); memcpy(ctl, g_rp_m.ctl, sizeof g_rp_m.ctl); *ctl_ok = g_rp_m.ctl_ok;
    InterlockedExchange(&g_rp_on, 2);
    {   void match_start_home(void); match_start_home(); }      /* (after its results: back to the main menu, not to Smash's screens) */
    return 1;
}
long long rpl_play_frames(void) { return g_rp_on == 2 ? (long long)g_rp_h.frames : 0; }
int rpl_play_pads(long long f, RbPad out[2]) {
    if (g_rp_on != 2 || !g_rp_pads || f < 1 || f > (long long)g_rp_h.frames) return 0;
    out[0] = g_rp_pads[f - 1][0]; out[1] = g_rp_pads[f - 1][1];
    return 1;
}
int rpl_play_check(int k, long long *f, uint32_t *ck) {
    if (g_rp_on != 2 || !g_rp_ck || k < 0 || k >= (int)g_rp_h.nchecks) return 0;
    *f = g_rp_ck[k].frame; *ck = g_rp_ck[k].check;
    return 1;
}
/* rollback_controller.c rbg_fight_off (and a fight after the replay's): the replay is over */
void rpl_play_over(void) {
    if (g_rp_on != 2) return;
    /* (2026-12-06, owner: "cuando terminamos el take over queremos volver al punto donde lo teniamos en pausa") a fight that
     * ended while taken over (not left with B): played again up to the frame it was taken at */
    if (g_rp_tk && !g_rp_quit && g_rp_tk_at > 1 && !g_rp_again[0]) { snprintf(g_rp_again, sizeof g_rp_again, "%s", g_rp_file); g_rp_again_at = g_rp_tk_at; }
    InterlockedExchange(&g_rp_on, 0); rp_free();
    InterlockedExchange(&g_rp_tk_want, 0); InterlockedExchange(&g_rp_tk, 0); InterlockedExchange64(&g_rp_seek, 0);
    InterlockedExchange(&g_rp_done, 1);
    printf("[replay] %s: over%s\n", g_rp_file, g_rp_desync ? " (it did NOT play the same as the match: checksum mismatch)" : ""); fflush(stdout);
}
int rpl_play_take_done(void) { return (int)InterlockedExchange(&g_rp_done, 0); }
/* the controls (menu.cpp's replay bar): pause, speed 1..4, leave */
/* (2026-12-06, owner: "cuando le de play as fumino que haya un timer de 3 2 1 ... y que los botones que apriete en el control
 * en ese momento no afecten para poder usarlos proactivamente") taken over: the fight stays stopped 3 s (3, 2, 1 on the
 * screen), then the pad held at that moment is the fighter's in the very next frame (nothing pressed during the count
 * reaches the game before) */
static void rp_countdown(void) { InterlockedExchange(&g_rp_paused, 1); InterlockedExchange(&g_rp_go, 0); InterlockedExchange64(&g_rp_cd_until, (LONG64)GetTickCount64() + 3000); }
void rpl_play_pause(int on) {
    if (!on && g_rp_paused && g_rp_tk && g_rp_on == 2) { if (!g_rp_cd_until) rp_countdown(); return; }      /* taken over: going on = the countdown */
    if (on) InterlockedExchange64(&g_rp_cd_until, 0);
    InterlockedExchange(&g_rp_paused, on ? 1 : 0);
}
long long rpl_play_countdown_ms(void) {                  /* > 0: the countdown's time left; 0: none */
    LONG64 u = g_rp_cd_until; if (!u || g_rp_on != 2) return 0;
    long long left = (long long)(u - (LONG64)GetTickCount64());
    return left > 0 ? left : 0;
}
int rpl_play_go_shown(void) { return g_rp_on == 2 && g_rp_go_until && (LONG64)GetTickCount64() < g_rp_go_until; }
int rpl_play_take_go(void) { return (int)InterlockedExchange(&g_rp_go, 0); }
int rpl_play_take_relatch(void) { return (int)InterlockedExchange(&g_rp_tk_relatch, 0); }      /* (2026-12-06) taken over and the pause over: the buttons held count once let go */
void rpl_play_set_speed(int k) { InterlockedExchange(&g_rp_speed, k < 1 ? 1 : k > 4 ? 4 : k); }
void rpl_play_quit(void) { if (g_rp_on) { InterlockedExchange(&g_rp_quit, 1); InterlockedExchange(&g_rp_paused, 0); } }
int rpl_play_paused(void) {
    LONG64 u = g_rp_cd_until;
    if (u && (LONG64)GetTickCount64() >= u && InterlockedExchange64(&g_rp_cd_until, 0)) {      /* the countdown is over: GO (once: the exchange) */
        InterlockedExchange64(&g_rp_go_until, (LONG64)GetTickCount64() + 700);
        InterlockedExchange(&g_rp_go, 1); InterlockedExchange(&g_rp_paused, 0);
    }
    return g_rp_on == 2 && g_rp_paused && !g_rp_quit;
}
int rpl_play_speed(void) { return g_rp_on != 2 ? 1 : g_rp_quit ? 4 : g_rp_tk ? 1 : (int)g_rp_speed; }      /* (taken over: x1) */
int rpl_play_quitting(void) { return g_rp_on == 2 && g_rp_quit; }
void rpl_play_desync(void) { InterlockedExchange(&g_rp_desync, 1); }
const char *rpl_play_file(void) { return g_rp_file; }      /* (2026-12-06) the file playing (or played last) */
int rpl_play_desynced(void) { return g_rp_on == 2 && g_rp_desync; }      /* (2026-12-06) this replay played differently from the fight */
/* the rewind: menu.cpp asks (frames back, added up), rollback_controller.c takes it at its next safe point */
void rpl_play_rewind(int frames) { if (g_rp_on == 2 && g_rp_ring && !g_rp_quit && frames > 0) InterlockedExchangeAdd(&g_rp_rewind, frames); }
int rpl_play_take_rewind(void) { return (int)InterlockedExchange(&g_rp_rewind, 0); }
void rpl_play_ring_set(int on) { InterlockedExchange(&g_rp_ring, on ? 1 : 0); }
int rpl_play_can_rewind(void) { return g_rp_on == 2 && g_rp_ring; }
/* (2026-12-06, owner: "un player takeover osea que podas agarrar el personaje en ese momento para probar diferentes
 * cosas") from the frame after this one, player `player`'s pads are this PC's port 1 pad (net_session.c
 * rbn_replay_takeover); the other fighter keeps the file's. For the rest of this replay (a rewind keeps it: the same
 * moment tried again). menu.cpp asks, rollback_controller.c takes it at its next safe point. */
void rpl_play_takeover(int player) { if (g_rp_on == 2 && !g_rp_quit && !g_rp_tk && (player == 0 || player == 1)) InterlockedExchange(&g_rp_tk_want, player + 1); }
int rpl_play_take_takeover(void) { return (int)InterlockedExchange(&g_rp_tk_want, 0); }
void rpl_play_set_taken(int player, long long at) {     /* player -1: given back to the file */
    InterlockedExchange(&g_rp_tk, player < 0 ? 0 : player + 1); InterlockedExchange(&g_rp_speed, 1);
    if (player >= 0) { InterlockedExchange64(&g_rp_tk_at, at); rp_countdown(); }
    else InterlockedExchange64(&g_rp_cd_until, 0);
}
long long rpl_play_taken_at(void) { return g_rp_tk_at; }
/* (2026-12-06) back to the frame it was taken at (paused there, the file's pads again): rollback_controller.c, from the ring
 * when it still holds a state from before it; otherwise rpl_play_again_at */
void rpl_play_back(void) { if (g_rp_on == 2 && g_rp_tk && !g_rp_quit) InterlockedExchange(&g_rp_back, 1); }
int rpl_play_take_back(void) { return (int)InterlockedExchange(&g_rp_back, 0); }
void rpl_play_again_at(long long at) {                   /* left now, played again from its start up to frame `at` (paused there) */
    if (g_rp_on != 2) return;
    snprintf(g_rp_again, sizeof g_rp_again, "%s", g_rp_file); g_rp_again_at = at;
    printf("[replay] %s: played again from its start up to frame %lld (the frame it was taken over at: further back than the ring)\n", g_rp_file, at); fflush(stdout);
    rpl_play_quit();
}
int rpl_play_again_pending(void) { return g_rp_again[0] != 0; }
int rpl_play_start_again(char *err, int n) {             /* menu.cpp, at the main menu */
    char p[600]; long long at = g_rp_again_at;
    snprintf(p, sizeof p, "%s", g_rp_again); g_rp_again[0] = 0;
    if (!rpl_play_start(p, err, n)) return 0;
    InterlockedExchange64(&g_rp_seek, at);
    printf("[replay] seeking to frame %lld (hidden passes, then paused)\n", at); fflush(stdout);
    return 1;
}
long long rpl_play_seeking(void) { return g_rp_on == 2 ? (long long)g_rp_seek : 0; }
/* rollback_controller.c, after the real pass of frame i: the hidden passes to run next (a seek: up to the frame before its
 * target, at most 14 a frame; else the speed's) */
int rpl_play_hidden(long long i) {
    long long s = g_rp_seek;
    if (g_rp_on == 2 && s > 0 && !g_rp_quit) { long long k = s - i - 1; return k > 14 ? 14 : k < 0 ? 0 : (int)k; }
    return rpl_play_speed() - 1;
}
int rpl_play_seek_reached(long long i) {                 /* the seek's frame shown: paused there */
    long long s = g_rp_seek;
    if (g_rp_on != 2 || s <= 0 || i < s) return 0;
    InterlockedExchange64(&g_rp_seek, 0); InterlockedExchange(&g_rp_paused, 1);
    printf("[replay] at frame %lld: paused (the frame it was taken over at)\n", i); fflush(stdout);
    return 1;
}
int rpl_play_taken(void) { return g_rp_on == 2 ? (int)g_rp_tk : 0; }      /* 0: watching; 1 / 2: this PC plays that player */
/* (2026-12-06, owner: "las frames de ventaja ... al momento de escudar o estar en tumble") THE FRAME ADVANTAGE, as the
 * Training Modpack counts it (src/training/combo.rs): when either fighter cannot act, a count starts; the frame on which
 * each can act again is noted; when both can, the advantage is the difference. Shown only when one of them was on shield
 * (shieldstun) or hit (hitstun, tumble) in that time, from the other's side: "+3 on shield" = the attacker acts 3 frames
 * before the defender. fighter_host.c gives each fighter's state every frame (both: one step). */
void rpl_fadv_reset(void) { g_fa_seen = g_fa_count = 0; g_fa_was[0] = g_fa_was[1] = 1; memset(g_fsh, 0, sizeof g_fsh); g_fa_shwas[0] = g_fa_shwas[1] = 0; g_fa_stwas[0] = g_fa_stwas[1] = 0; }
static void fa_publish(int att, int adv, int kind, int approx) {
    g_fa_att = att; g_fa_adv = adv; g_fa_shown_kind = kind;
    InterlockedIncrement(&g_fa_seq);
    int hits = kind == 1 && g_fsh[att].hits > 1 ? g_fsh[att].hits : 1;
    if (kind == 1) { LONG k = g_fev_n; FaEv *e = &g_fev[k % 16]; e->att = att; e->adv = adv; e->approx = approx | (hits << 4); e->seq = (int)k + 1; InterlockedExchange(&g_fev_n, k + 1); }
    if (g_fa_seq <= 400) { printf("[replay] frame advantage: player %d %s%+d on %s (%d touch%s)\n", att + 1, approx == 1 ? ">=" : approx == 2 ? "<=" : "", adv, kind == 1 ? "shield" : "hit", hits, hits > 1 ? "es" : ""); fflush(stdout); }
}
/* the shield hits' counts, one step (both fighters' state of this frame in g_fa_act / g_fa_st / g_fa_sh) */
static void fa_shield_step(void) {
    for (int p = 0; p < 2; p++) {                        /* p: the attacker; 1 - p: on shield */
        int d = 1 - p, s = g_fa_st[d];
        int ev = (g_fa_sh[p] && !g_fa_shwas[p]) || (s == 0x1E && g_fa_stwas[d] != 0x1E && !g_fa_sh[p] && !g_fa_shwas[p]);      /* touched a shield / shieldstun began */
        FaHit *t = &g_fsh[p];
        if (ev) {
            {   static int nlog; if (++nlog <= 200) { printf("[replay] shield touched: player %d on player %d's shield (%s)\n", p + 1, d + 1, g_fa_sh[p] && !g_fa_shwas[p] ? "the attack's hit" : "shieldstun began"); fflush(stdout); } }
            int chain = t->on && t->a_at < 0;      /* the attacker could not act since the last touch: the same move / string (frame data: the last hit's number) */
            if (t->on && t->a_at >= 0 && t->d_at < 0) fa_publish(p, t->n - t->a_at, 1, 1);      /* the next hit came first: at least this */
            t->hits = chain ? t->hits + 1 : 1;
            t->on = 1; t->n = 0; t->a_at = t->d_at = -1;  /* (a hit of the same move before the attacker could act: only the last counts) */
            continue;
        }
        if (!t->on) continue;
        t->n++;
        {   static int nl; if (t->n <= 40 && (g_fa_st[d] != g_fa_stwas[d] || g_fa_st[p] != g_fa_stwas[p]) && ++nl <= 600) { printf("[replay] shield diag: p%d frame +%d: attacker status 0x%X act %d, on shield status 0x%X act %d\n", p + 1, t->n, g_fa_st[p], g_fa_act[p], g_fa_st[d], g_fa_act[d]); fflush(stdout); } }
        if (t->a_at < 0 && g_fa_act[p]) t->a_at = t->n;
        if (t->d_at < 0 && g_fa_act[d] && s != 0x1E) t->d_at = t->n;
        if (t->a_at < 0 && ((g_fa_st[p] >= 0x47 && g_fa_st[p] <= 0x4F) || g_fa_st[p] == 0x1E)) {      /* the attacker hit (punished) before it could act */
            if (t->d_at >= 0 && t->d_at - t->n >= -60) fa_publish(p, t->d_at - t->n, 1, 2);      /* at most this */
            else { printf("[replay] shield: p%d no number: attacker hit at +%d (status 0x%X), the other not seen acting\n", p + 1, t->n, g_fa_st[p]); fflush(stdout); }
            t->on = 0; continue;
        }
        if (t->d_at < 0 && g_fa_st[d] >= 0x47 && g_fa_st[d] <= 0x4F) {      /* the one on shield hit before it could act (a true string) */
            if (t->a_at >= 0 && t->n - t->a_at <= 60) fa_publish(p, t->n - t->a_at, 1, 1);      /* at least this */
            else { printf("[replay] shield: p%d no number: the one on shield hit at +%d, attacker act %d\n", p + 1, t->n, t->a_at); fflush(stdout); }
            t->on = 0; continue;
        }
        if (t->a_at >= 0 && t->d_at >= 0) { int v = t->d_at - t->a_at; if (v >= -60 && v <= 60) fa_publish(p, v, 1, 0); t->on = 0; }      /* (beyond 60: not a shield's advantage any more: a shield break, a late punish) */
        else if (t->n > 180) { printf("[replay] shield: p%d no number: 180 frames (attacker act %d, the other %d)\n", p + 1, t->a_at, t->d_at); fflush(stdout); t->on = 0; }
    }
    for (int p = 0; p < 2; p++) { g_fa_shwas[p] = g_fa_sh[p]; g_fa_stwas[p] = g_fa_st[p]; }
}
int rpl_fadv_events(int after, int *seq, int *att, int *adv, int *approx, int max) {      /* menu.cpp: the shield hits after number `after` */
    int n = 0; LONG k = g_fev_n;
    for (LONG i = k - 16 > after ? k - 16 : after; i < k && n < max; i++) { FaEv e = g_fev[i % 16]; if (e.seq != (int)i + 1) continue; seq[n] = e.seq; att[n] = e.att; adv[n] = e.adv; approx[n] = e.approx; n++; }
    return n;
}
void rpl_fadv_note(int entry, int actionable, int status, int shield_hit) {
    if (g_rp_on != 2 || entry < 0 || entry > 1) return;
    g_fa_act[entry] = actionable; g_fa_st[entry] = status; g_fa_sh[entry] = shield_hit; g_fa_seen |= 1 << entry;
    if (g_fa_seen != 3) return;
    g_fa_seen = 0;
    fa_shield_step();                                   /* (2026-12-06) every hit on a shield; the count below: hits (hitstun, tumble) */
    int a0 = g_fa_act[0], a1 = g_fa_act[1];
    if (!g_fa_count) {
        g_fa_was[0] = a0; g_fa_was[1] = a1;
        if (a0 && a1) return;
        g_fa_count = 1; g_fa_n = 0; g_fa_at[0] = a0 ? 0 : -1; g_fa_at[1] = a1 ? 0 : -1; g_fa_def = -1; g_fa_kind = 0; g_fa_lost[0] = !a0; g_fa_lost[1] = !a1;
    } else {
        g_fa_n++;
        for (int p = 0; p < 2; p++) { if (!g_fa_was[p] && g_fa_act[p]) g_fa_at[p] = g_fa_n; if (!g_fa_act[p]) g_fa_lost[p] = 1; g_fa_was[p] = g_fa_act[p]; }      /* (as combo.rs: each time it becomes able to act) */
    }
    for (int p = 0; p < 2; p++) {
        int s = g_fa_st[p];
        if (s >= 0x47 && s <= 0x4F) { g_fa_def = p; g_fa_kind = 2; }          /* DAMAGE .. DAMAGE_FALL: hitstun, tumble */
        /* (shieldstun: counted hit by hit in fa_shield_step) */
    }
    if (g_fa_n > 60 * 20) { g_fa_count = 0; return; }   /* (20 s: not one exchange) */
    if (!(a0 && a1)) return;
    g_fa_count = 0;
    if (g_fa_def < 0 || g_fa_at[0] < 0 || g_fa_at[1] < 0 || !g_fa_lost[g_fa_def]) return;      /* (the one hit / on shield could not act at some point) */
    g_fa_att = 1 - g_fa_def; g_fa_adv = g_fa_at[g_fa_def] - g_fa_at[g_fa_att]; g_fa_shown_kind = g_fa_kind;
    fa_publish(g_fa_att, g_fa_adv, g_fa_kind, 0);
}
int rpl_fadv_get(int *adv, int *attacker, int *kind) {   /* menu.cpp: the last one (its number: a new one when it changes); 0 none */
    if (g_rp_on != 2 || !g_fa_seq) return 0;
    *adv = g_fa_adv; *attacker = g_fa_att; *kind = g_fa_shown_kind;
    return (int)g_fa_seq;
}
int rpl_rewind_wanted(void) { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_REPLAY_REWIND"); on = !(e && e[0] == '0'); } return on; }
int rpl_play_info(char names[2][RPL_NAME], long long *frames) {      /* (menu.cpp's bar) 1 = a replay is playing */
    if (g_rp_on != 2) return 0;
    memcpy(names, g_rp_h.names, sizeof g_rp_h.names); *frames = g_rp_h.frames;
    return 1;
}
/* (menu.cpp's list when the server has none: this PC's own files) a replay file's summary: 1 = a playable replay */
int rpl_file_summary(const char *path, char names[2][RPL_NAME], uint32_t *frames, uint64_t *created, int *winner, int stocks[2], uint64_t chara[2]) {
    RplHead h; FILE *f = fopen(path, "rb"); if (!f) return 0;
    int ok = fread(&h, sizeof h, 1, f) == 1; fclose(f);
    if (!ok || memcmp(h.magic, RPL_MAGIC, 4) || h.version != RPL_VERSION || h.head_size != sizeof h || h.kind != 0) return 0;
    for (int i = 0; i < 2; i++) { memcpy(names[i], h.names[i], RPL_NAME); names[i][RPL_NAME - 1] = 0; stocks[i] = h.has_result ? h.stocks[i] : -1; chara[i] = h.chara[i]; }
    *frames = h.frames; *created = h.created; *winner = h.has_result && h.winner < 2 ? h.winner : -1;
    return 1;
}
