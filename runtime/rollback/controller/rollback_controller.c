/* R3 (TEST ONLY, default OFF): the GAME SIDE of online rollback (plan\phases\R3_online_rollback.md). Included by
 * r1_state.c after r1_ring.c: it drives R2's snapshot ring (r1_ring_capture / r1_ring_load) and its re-run passes
 * (g_ra_phase 2, the input sequence held, nothing presented) from rb_net.c's input queues instead of the SSBU_RB_SIM
 * schedule. Cut point: both games run the match as a LOCAL versus match (same start: same match settings and seeds), the
 * game's own Local Wireless netcode is not used in the match; only the pads of ports 1 and 2 are exchanged:
 *  - nnhid.c fill_pad, ports 1 / 2, while the match is on: the local player's pad of a real pass is handed to the input
 *    queue (kept for frame + delay, sent); the game gets rb_net's pad of each player for the frame of the pass (a remote
 *    pad not received yet = the last one received, repeated);
 *  - the safe point after each pass (the kick after the submission 0x7103749b24, the same as run-ahead / SSBU_RB_SIM):
 *    received messages are applied; a wrong guess at frame m -> the ring state of frame m - 1 is loaded and the passes
 *    m .. now are run again with the corrected pads (re-run passes but the last skip presentation work: SSBU_RB_SIM_SKIP /
 *    SSBU_RB_SIM_LITE, default 49 / 127 here); then the next real pass waits for its 60 Hz tick (SSBU_RB_NET_PACE=0: no
 *    wait), and for the other player when it is more than SSBU_RB_NET_AHEAD frames behind.
 * Frames: the ring's base capture (the first safe point of the fight) is frame 0; real pass n is frame n.
 * No game content in this file. SPDX-License-Identifier: GPL-3.0-or-later */
#include "../model/game_state_internal.h"
#include <psapi.h>
static void rb_mem_report(const char *when); static int g_mem_nprev;      /* (below, at rbg_fight_off) */
/* (2026-10-30) the host fibers os_threads.c keeps for ring loads, deleted once nothing can use them: not a state the ring
 * holds (snapshot_ring.c), not the fiber a guest thread runs now (threads.c, read again first) */
int os_r1_fibers_reap(int (*in_use)(void *fiber)); int r1_ring_fiber_in_use(void *fiber); void r1_live_fibers_refresh(void); int r1_fiber_running(void *fiber);
static int rbg_fiber_in_use(void *f) { return r1_fiber_running(f) || r1_ring_fiber_in_use(f); }
static void rbg_fibers_reap(void) { r1_live_fibers_refresh(); os_r1_fibers_reap(rbg_fiber_in_use); }
/* (2026-11-02) the same reap OUTSIDE a fight and in the simulation (ring_simulation.c rgs_step, every safe point): before, it ran
 * only in an online fight (every 2 s) and at a match end, so with rollback on the host fibers the game replaced in the menus,
 * the room and the loading screens piled up (1 MB each): an online log of the owner's PC, 5 minutes in the room, private
 * 11974 -> 16361 MB, then 4164 fibers deleted at once at the match end; a PC with 16 GB of RAM went to the page file. The
 * simulation (SSBU_RB_SIM) never reaped: ~25 MB a second in its fights (Test_G_mem, 2026-11-02). Every 120 safe points. */
void rb_fibers_reap_tick(void) {
    static unsigned n;
    extern int g_r1_keep_fibers;
    if (!g_r1_keep_fibers || ++n % 120) return;
    rbg_fibers_reap();
}
/* Functions and variables of other runtime files that only this file uses: */
void rbn_start(long long f0);
int rbn_started(void);
int rbn_local_player(void);
int rbn_ahead(void);
void rbn_local_pad(long long f, RbPad now);
RbPad rbn_pad(int player, long long f);
void rbn_drain(long long cur);
int rbn_take_mismatch(void);
long long rbn_confirmed(void);
int rbn_peer_gone(void);
void rbn_pass_hash(long long f);
void rbn_finalize(long long cur);
double rbn_pace_extra(long long f);
void rbn_report(FILE *o, long long frames);
int rbn_delay(void);
int rbn_rtt_ms(void);
double rbn_offset_ms(void);
void rbn_resend(void);
void rbn_status(char *out, size_t n);
void rbn_hello(void);
int rbn_peer_started(void);
void rbn_choose_delay(void);
int rbn_match_cancelled(void);
void rbn_match_reset(void);
int rbn_match_number(void);
void rbn_set_lockstep(int on);
int rbn_loop(void);
void input_mark(const char *what);
void rbn_put_mismatch(int m);
int rb_maybe_rebase(long long i, Ctx *c);      /* snapshot_ring.c (OPTION 1) */
#include "../rollback.h"
#include "../services/replay.h"                         /* (2026-12-05) RPL_KEY: a replay's rewind points */
int rbn_handshake_wanted(void); long rbn_setup_round(void);      /* (2026-11-07) net_session.c: a fight with no set-up of its own (a replay) is local */
int rbn_on(void); void rbn_init(void); void rbn_start(long long f0); int rbn_started(void); int rbn_local_player(void); int rbn_ahead(void);
void rbn_local_pad(long long f, RbPad now); RbPad rbn_pad(int player, long long f);
void rbn_drain(long long cur); int rbn_take_mismatch(void); long long rbn_confirmed(void); int rbn_peer_gone(void);
void rbn_pass_hash(long long f); void rbn_finalize(long long cur); double rbn_pace_extra(long long f); void rbn_report(FILE *o, long long frames);
int rbn_delay(void); int rbn_rtt_ms(void); double rbn_offset_ms(void); void rbn_resend(void); void rbn_status(char *out, size_t n); void rbn_hello(void); int rbn_peer_started(void); void rbn_choose_delay(void);

int rbn_match_cancelled(void); void rbn_match_reset(void); int rbn_match_number(void);      /* (hs12) */
int rbn_spectating(void); int rbn_spec_wait(double waited_ms); void rbn_spec_wait_done(double waited_ms); void rbn_spec_give_up(const char *why);      /* (2026-11-02) net_session.c: a Battle Arena's spectator */
void rbn_set_lockstep(int on); int rbn_loop(void);      /* (hs13) */
/* (hs13) a match WITHOUT the ring (r1_ring.c g_rg_nomem: not enough memory for the snapshot ring, e.g. a PC short of commit
 * memory: tw1j crashed there): the pads are still exchanged, but every real pass waits until the other player's pad of
 * its frame has arrived (delay-based; the input delay is chosen for that: rb_net.c lockstep), so no frame ever runs on a
 * guess and the two games stay identical; the other game may still roll back. SSBU_RB_NET_TEST_NOMEM forces it (test). */
static int g_rbg_noring; static long long g_rbg_noring_matches;
int rbg_noring_now(void) { return g_rbg_noring; }

/* ---------------------------------------------------------------- falling back to delay-only play in the middle of a match
 * A rollback that cannot be done safely used to leave the match stuck or dead (loads refused again and again, captures skipped for ever, the
 * ring broken). Now the controller counts those failures and, when they pile up, ends rollback FOR THE REST OF THE MATCH: the match goes on as
 * a match without the ring (g_rbg_noring, see above): every pass waits for the other player's pad of its frame, so no frame runs on a guess and
 * the two games stay identical; the other game may still roll back. The switch is made only at a moment with no guess outstanding (every pad
 * up to the current frame has arrived and no wrong guess is pending), because after it a wrong guess could not be undone any more.
 * This catches what the controller can SEE: refused loads, skipped captures, a ring that broke. It does not catch a fault inside the game's code.
 * SSBU_RB_NET_FALLBACK=0 turns it off (test). */
static const char *g_rbg_fb_why;                         /* why the fallback was asked for (NULL = not asked) */
static long long g_rbg_fb_refused0, g_rbg_fb_caps, g_rbg_fb_fail, g_rbg_fb_rb; static int g_rbg_fb_run, g_rbg_fb_on = -1;
long long g_rbg_rb_count(void);
/* (2026-11-29, owner: "un pico es normal y deberia de ser tolerante") refused loads IN A ROW, with no rollback made in between: a
 * refused load is tried again next tick, so a thread that was busy for a moment only makes that rollback a frame longer. Before:
 * 8 in the whole match turned rollback off (owner vs Lenzzz at delay 1: 9 scattered refusals at the start of the match, rollback
 * off at frame 178, then a wait on every frame: 2677 stalls, 54 s). */
enum { RBG_FB_REFUSED = 8, RBG_FB_CAPTURE_RUN = 20 };     /* refused loads in a row; skipped captures in a row */
/* Called every tick of a ring match: looks at the failure counters and records the reason when one has reached its limit. */
static void rbg_fallback_watch(void) {
    if (g_rbg_fb_on < 0) { const char *e = getenv("SSBU_RB_NET_FALLBACK"); g_rbg_fb_on = !(e && e[0] == '0'); }
    if (!g_rbg_fb_on || g_rbg_noring || g_rbg_fb_why) return;
    if (g_rg_nomem == 2) { g_rbg_fb_why = "the snapshot ring broke during the match"; return; }
    if (g_rbg_rb_count() != g_rbg_fb_rb) { g_rbg_fb_rb = g_rbg_rb_count(); g_rbg_fb_refused0 = g_rg_refused; }      /* a rollback was made: the run starts again */
    if (g_rg_refused - g_rbg_fb_refused0 >= RBG_FB_REFUSED) { g_rbg_fb_why = "loads were refused again and again (a thread kept running guest code)"; return; }
    if (g_rg_caps != g_rbg_fb_caps) { g_rbg_fb_caps = g_rg_caps; g_rbg_fb_fail = g_rg_cap_fail; g_rbg_fb_run = 0; }       /* a capture worked: the run starts again */
    else if (g_rg_cap_fail != g_rbg_fb_fail) { g_rbg_fb_run += (int)(g_rg_cap_fail - g_rbg_fb_fail); g_rbg_fb_fail = g_rg_cap_fail; }
    if (g_rbg_fb_run >= RBG_FB_CAPTURE_RUN) g_rbg_fb_why = "captures were skipped one after another (a thread never reached a wait)";
}
static long long g_rbg_fb_at = -1;                       /* the frame where the fallback was made (-1 = rollback is on, or it was off from the start of the match) */
static int g_rbg_fb_n;                                    /* fallbacks in this match */
enum { RBG_FB_RETRY_FRAMES = 900, RBG_FB_MAX = 3 };       /* frames to wait before trying rollback again (x the number of fallbacks: 15 s, 30 s, 45 s at 60 fps); fallbacks after which it stays off */
/* Zeroes the failure counters (a match starts, or rollback has just come back). */
static void rbg_fallback_counters(void) { g_rbg_fb_why = NULL; g_rbg_fb_refused0 = g_rg_refused; g_rbg_fb_rb = g_rbg_rb_count(); g_rbg_fb_caps = g_rg_caps; g_rbg_fb_fail = g_rg_cap_fail; g_rbg_fb_run = 0; }
/* Starts a match with the failure counters at zero and no fallback made yet. */
static void rbg_fallback_reset(void) { rbg_fallback_counters(); g_rbg_fb_at = -1; g_rbg_fb_n = 0; }
/* Ends rollback for the rest of this match (call it only when no guess is outstanding): the ring is let go, page tracking stops, and the
 * passes wait for the other player's pad from here on. */
static void rbg_fallback_go(long long frame) {
    g_rbg_noring = 1; g_rbg_noring_matches++;
    g_rbg_fb_at = frame; g_rbg_fb_n++;
    rbn_set_lockstep(1);
    r1_ring_let_go();
    ls_fight_over();                                      /* no more captures: the page protection and the write watch are not needed */
    LOG("r1: RB NET: ROLLBACK OFF FOR THE REST OF THIS MATCH at frame %lld: %s; every pass now waits for the other player's pad\n", frame, g_rbg_fb_why);
    printf("[rbnet] rollback OFF for the rest of this match at frame %lld (%s): delay-based from here\n", frame, g_rbg_fb_why); fflush(stdout);
}
/* Called after every real pass of a match that fell back: after a quiet stretch (RBG_FB_RETRY_FRAMES frames per earlier fallback) the ring's
 * base is made again right here (r1_ring_rebase: every page copied, tracking started from nothing, slot 0 = this frame) and rollback goes on.
 * A fresh base also drops whatever stale state the tracking had built up. Done only when every pad up to this frame is known (no guess is
 * outstanding, as in the other direction); a rebase that finds no quiet moment is tried again on the next pass. After RBG_FB_MAX fallbacks
 * the match stays delay-only: if the cause is still there, going back and forth would only make hitches (each rebase costs about a second). */
static void rbg_fallback_try_recover(long long i, Ctx *c) {
    if (g_rbg_fb_at < 0 || g_rbg_fb_n >= RBG_FB_MAX || g_rg_nomem) return;
    if (i - g_rbg_fb_at < (long long)RBG_FB_RETRY_FRAMES * g_rbg_fb_n) return;
    if (rbn_confirmed() < i) return;
    double t0 = now_ms();
    if (!r1_ring_rebase(i, c)) return;
    g_rbg_noring = 0; g_rbg_fb_at = -1;
    rbn_set_lockstep(0);
    rbg_fallback_counters();
    LOG("r1: RB NET: ROLLBACK IS BACK at frame %lld (a new base state, %.0f ms), after %d fallback(s) in this match\n", i, now_ms() - t0, g_rbg_fb_n);
    printf("[rbnet] rollback is back at frame %lld (new base state)\n", i); fflush(stdout);
}
            /* r1_ring.c (hs12) */
void input_mark(const char *what);                      /* nnhid.c: the input sequence can wait for it (@match1on, @match1over, ...) */
/* (hs12) matches in one session: 0 = between matches, 1 = an online match runs (its base state made), 2 = a match that was
 * not agreed (handshake failed / given up) runs locally (Final Destination, one stock): no ring, and rbg_pad walks player 1 off the stage */
static int g_rbg_in_match, g_rbg_rebase; static double g_rbg_quit_t0;
static int g_rbg_ff, g_rbg_ff_told, g_rbg_ff_done; static long long g_rbg_ff_frames;
extern int g_rgs_noskip;                        /* (2026-12-06) ring_simulation.c: a replay's x2..x4 hidden passes skip nothing */      /* (2026-12-04) a spectator catching up: hidden passes */
static long g_rbg_round_last; static int g_rbg_round_checked;      /* the set-up the last fight came from; this fight checked (rbg_step_body) */
int rbg_in_online_match(void) { return g_rbg_in_match != 0; }
/* (2026-11-07) menu.cpp's score over an online fight: this game's player (0 / 1) while an agreed rollback match's fight is on
 * and this game fights in it (not a Battle Arena's spectator), else -1 */
int rbg_score_slot(void) { int rbn_spectating(void), rbn_local_player(void); return g_rbg_in_match == 1 && !rbn_spectating() ? rbn_local_player() : -1; }      /* (2026-11-07) the periodic report waits for the match's end: it froze the game */
/* (R3 net3, runs pe3 / pe4: DESYNC from frame 2) the base state is the first capture of the fight; when it cannot be made at the
 * first safe point with the fight on ("RA: first save: no quiet moment within 200 ms: not now"), it was made one pass later, and
 * that game called fight frame 218 "frame 0" while the other called 217 so: every frame one apart. Now the frames are counted
 * from the first safe point with the fight on (g_rbg_ff_first) on both games: a base made `late` passes later is frame `late`,
 * and the passes before it get no pad (as frames 1..delay on the other game). SSBU_RB_NET_BASEFIX=0: the old way (test). */
static long long g_rbg_ff_first = -1; static int g_rbg_basefix = -1;
/* (2026-11-04) the fight frame counter where the last match ended (it counts on across fights): the frames after it and
 * before the first safe point of the next fight are its countdown, before the match start. rbg_pad gives both players no pad
 * there in an agreed match: they ran on each game's own pads. 1996z (joiner) and Dekaeme: the 216 frames before the base,
 * the host's fighter got the HOST's pad on the host's game and the JOINER's (every pad of a PC plays port 1) on the
 * joiner's; whatever was pressed in the countdown made it start a move at frame 1 on one game only: desync from frame 1,
 * every checksum after it (also 1996z vs Hitboy x3, a player vs the owner, Dekaeme vs Player-1092). SSBU_RB_NET_PREPAD=0: off. */
static long long g_rbg_ff_reset; static int g_rbg_prepad = -1, g_rbg_prepad_told, g_rbg_agreed_done;     /* (g_rbg_agreed_done: the agreement whose match is over) */
static long long g_rbg_seen_ff = -1; static double g_rbg_seen_t;
static int rbg_fight_moving(void) { return g_rbg_seen_t > 0 && now_ms() - g_rbg_seen_t < 250.0; }     /* (not in the menus or the results: the counter stands there) */
static int g_rbg = -1;
int rbg_on(void) { if (g_rbg < 0) g_rbg = rbn_on() > 0; return g_rbg; }
static long long g_rbg_rb, g_rbg_k[RG_MAXSLOT + 2], g_rbg_rerun, g_rbg_miss, g_rbg_stalls, g_rbg_capfail, g_rbg_capskip, g_rbg_lastlocal, g_rbg_real, g_rbg_gone;
static double g_rbg_stall_ms, g_rbg_load_ms, g_rbg_tick0, g_rbg_next, g_rbg_last_go;
static double g_rbg_disp_debt; static long long g_rbg_disp_n, g_rbg_disp_held, g_rbg_disp_free, g_rbg_disp_lock;      /* (2026-11-07) passes paced on the display's ticks (rbg_step) */
/* (2026-11-19, display.c "THE TICK WAITS FOR THE FRAME AFTER A ROLLBACK") 1 = a rollback was made and the first real pass after
 * it has not ended (its picture is still to come: the display may move a tick for it), 2 = that pass ended and gave its
 * picture (rbg_step then starts the next pass at the tick that shows it), 0 = nothing owed. Read by the display's tick thread:
 * only for 60 ms after the rollback, so a pass that never comes (a wait for the other player) holds no tick back. */
static volatile LONG g_rbg_owe; static volatile double g_rbg_owe_t; static long long g_rbg_slip_waits;
int rbg_frame_owed(void) { return g_rbg_owe && g_rbg_in_match == 1 && now_ms() - g_rbg_owe_t < 60.0; }
static volatile LONG g_rbg_last_k, g_rbg_max_k;

static float *g_rbg_work, *g_rbg_gap, *g_rbg_wcyc; static ULONG64 g_rbg_cyc_go; static unsigned char *g_rbg_wk; static int g_rbg_nw, g_rbg_ng, g_rbg_pace = -1, g_rbg_tick_k;
static HANDLE g_rbg_timer;
/* (hs10) the task workers at the safe point H2: r1_state.c holds them from the kick H1 to H2, so at H2 the kick's jobs are
 * queued and their (host-side) wake-up event is signaled and not consumed; a ring load relies on that, since the nn::os
 * objects are not part of the ring. The 200 ms watchdog of that hold let them go while this file waited at H2 (a stall for
 * the other player, the start barrier): they consumed the event and ran the jobs, and a rollback loaded right after left the
 * game's job counters waiting for jobs no worker would ever be woken for: the main thread spun in the job wait f_710354a120
 * forever (rnh2 / rnh3 / hs7). Now the watchdog is paused while this file runs at H2 (SSBU_RB_NET_WDFIX=0: the old way). */
static int g_rbg_wdfix = -1; static long long g_rbg_wd_before, g_rbg_rb_unheld;
static int g_rbg_detail = -1;
static long long g_rbg_test_f = -2; static int g_rbg_test_ms, g_rbg_test_k;    /* SSBU_RB_NET_TEST=<frame>,<ms>[,<k>]: a stall of ms at frame's H2, then a rollback of k */
/* (hs11) frame time of rollback ticks. SSBU_RB_NET_RECAP: which re-run passes capture their state: 0 = every one from the
 * newest frame with both pads known on (the old way), 1 = only that frame (the oldest any later rollback can need) and the
 * last one, 2 = every other one from that frame, and the last; 3 = the last one only; 4 = (hs16, option) that frame
 * only, NOT the last one (unless it is that frame): the last state (frame i) is loaded only by a later wrong guess at exactly
 * frame i + 1 with no other rollback in between; that one then loads frame cf and runs i - cf frames more (loop,4 bot 7: 18 of
 * 161 rollbacks became k 5; one capture of the two saved per rollback; median a little lower, p90 / p99 higher: not default).
 * 5 = (R3 net3, DEFAULT) 4 for a rollback of exactly 3 frames, 1 for the others: the 3-frame rollback ticks (just over the frame
 * time; 4 or more are over it anyway and doing the same there made the later rollbacks longer: fz5 k 4 -> 7) save a capture; a
 * later wrong guess at exactly the next frame then runs at most as many frames as this one.
 * 6 = (2026-11-05, branch rollback-rerun-lite, DEFAULT there) 5, and a rollback of exactly 1 frame captures nothing: its one
 * re-run pass (the last) is the frame the next real pass follows and captures anyway; only a wrong guess at exactly the next
 * frame needs it, and that one loads the state this rollback loaded and runs 2 frames instead of 1. The capture was a few ms
 * of every 1-frame rollback tick (the most common rollback): those ticks get nearer to the frame time.
 * In mode 6 the last re-run pass also captures nothing when its frame is older than the newest frame with both pads known
 * (no later wrong guess can load it).
 * A later rollback whose state was not captured loads
 * the newest older one and runs a frame or two more. SSBU_RB_NET_KEEP: before a load, 1 = a capture with the threads kept
 * held (the old way), 2 = the threads held without a capture (default; the capture was thrown away by the load), 0 = neither. */
static int g_rbg_recap = -1, g_rbg_keep = -1, g_rbg_cur_k; static long long g_rbg_recap_first;
static double g_rbg_t_pre, g_rbg_t_load, g_rbg_t_rerun, g_rbg_t_recap, g_rbg_t_pass0; static long long g_rbg_n_rerun, g_rbg_n_recap;
/* (2026-11-29, owner: "varios amigos reportan que las primeras partidas van con muchos rollback pero despues se estabiliza")
 * the start window: the logs of 74 sessions had 6.6 rollbacks in the first 600 frames of a session's FIRST match against
 * 1.9 in the later ones (the rest of every match ~0.5 per 600), with the other game's pads late after gaps of 33+ ms: a game
 * hitching at its first fight. This says where the time of this game's slow frames goes in the first 1200 frames of every
 * match: the game's own pass (its logic, loading, the frame end), the capture and the rest after it, a rollback; and the
 * ticks that started late. Lines for the worst frames, a summary at frames 600 and 1200. SSBU_RB_NET_STARTLOG=0: off */
static int g_sw_on = -1, g_sw_match, g_sw_lines; static double g_sw_sp, g_sw_rb0, g_sw_pass, g_sw_cap, g_sw_rbt, g_sw_worst, g_sw_gapmax;
static long long g_sw_n17, g_sw_n33, g_sw_gap25, g_sw_gapw, g_sw_worst_f;
static double rbg_sw_rb_now(void) { return g_rbg_t_pre + g_rbg_t_load + g_rbg_t_rerun + g_rbg_t_recap; }
static void rbg_sw_clear(void) { g_sw_pass = g_sw_cap = g_sw_rbt = g_sw_worst = g_sw_gapmax = 0; g_sw_n17 = g_sw_n33 = g_sw_gap25 = g_sw_gapw = g_sw_worst_f = 0; }
static void rbg_sw_frame(long long i, double tw) {
    if (g_sw_on < 0) { const char *e = getenv("SSBU_RB_NET_STARTLOG"); g_sw_on = !(e && e[0] == '0'); }
    if (!g_sw_on || g_rbg_real > 1200) return;
    double work = tw - g_rbg_tick0, rb = rbg_sw_rb_now() - g_sw_rb0;
    double pass = g_sw_sp >= g_rbg_tick0 && g_sw_sp <= tw ? g_sw_sp - g_rbg_tick0 : 0, rest = work - pass - rb;
    if (rb < 0) rb = 0;
    if (rest < 0) rest = 0;
    if (work > 1000.0 / 60.0) { g_sw_n17++; g_sw_pass += pass; g_sw_cap += rest; g_sw_rbt += rb; }
    if (work > 33.3) g_sw_n33++;
    if (work > g_sw_worst) { g_sw_worst = work; g_sw_worst_f = i; }
    if (work > 25.0 && g_sw_lines < 30) { g_sw_lines++;
        LOG("r1: RB NET start: match %d frame %lld: %.1f ms of work (the game's pass %.1f, capture and the rest %.1f, rollback %.1f)\n", g_sw_match, i, work, pass, rest, rb); }
    if (g_rbg_real == 600 || g_rbg_real == 1200) {
        LOG("r1: RB NET start window (match %d of this session, frames %lld-%lld): frames with over 16.7 ms of work %lld (in them: the game's pass %.0f ms, capture and the rest %.0f, rollback %.0f), over 33 ms %lld, worst %.1f ms at frame %lld; ticks started over 25 ms after the one before %lld (%lld after waiting for the other player), longest %.1f ms\n",
            g_sw_match, g_rbg_real - 599, g_rbg_real, g_sw_n17, g_sw_pass, g_sw_cap, g_sw_rbt, g_sw_n33, g_sw_worst, g_sw_worst_f, g_sw_gap25, g_sw_gapw, g_sw_gapmax);
        rbg_sw_clear();
    }
}
static void rbg_sw_go(double gap, int stalled) {
    if (!g_sw_on || g_rbg_real > 1200 || gap <= 25.0) return;
    g_sw_gap25++; if (stalled) g_sw_gapw++;
    if (gap > g_sw_gapmax) g_sw_gapmax = gap;
    if (gap > 40.0 && g_sw_lines < 30) { g_sw_lines++; LOG("r1: RB NET start: match %d frame %lld: tick started %.1f ms after the one before%s\n", g_sw_match, g_rbg_real, gap, stalled ? " (waited for the other player)" : ""); }
}

/* (hs14) every capture of the match tells the ring the oldest frame a rollback may still need (r1_ring.c g_rg_need): the
 * newest frame with both players' pads known (a wrong guess can only be at a later frame, and loads the state before it) */
static long long g_rbg_short_waits;
/* (R3 pub1) a load refused at a wrong guess at frame g_rbg_pend (r1_ring_load -1): the state before it must stay in the ring
 * until the rollback is made next tick; g_rbg_refused_tick: no second try in the same tick (each try may hold for 500 ms) */
static int g_rbg_pend, g_rbg_refused_tick;
void rbn_put_mismatch(int m);
int rb_maybe_rebase(long long i, Ctx *c);      /* snapshot_ring.c (OPTION 1) */
static int g_rbg_rpl, g_rbg_rpl_step, g_rbg_rpl_real;    /* (2026-12-05) a replay with the ring (its rewind); one pass to show while paused (after a rewind); a real pass just ended */
static int rbg_capture(long long i, Ctx *c) { g_rg_need = g_rbg_rpl ? -1 : rbn_confirmed();      /* (a replay: every state kept until the ring is full: its rewind's points) */ if (g_rbg_pend > 0 && g_rbg_pend - 1 < g_rg_need) g_rg_need = g_rbg_pend - 1; return r1_ring_capture(i, c); }
/* (2026-11-29, owner: "hay que hacer la 3" = rollbacks as cheap as Street Fighter 6's) a real pass's capture (~2.1 ms median,
 * p99 ~8 ms in the uploaded logs, paid EVERY frame) is needed only when the NEXT pass will run on a guess: a wrong guess at
 * frame m loads the state of frame m - 1, and pass m runs on a guess only if the other player's pad of frame m has not
 * arrived. When it has already arrived at this safe point (the usual case when the input delay covers the trip), the
 * state of frame i can never be loaded: the ring keeps its newest state at or before the newest frame with both pads known
 * (g_rg_need), and a later guess is preceded by a capture at its own safe point. Every RBG_CAP_EVERY-th frame is captured
 * anyway, so the pages written since the last capture stay few (a capture after a long quiet stretch would be a spike), and
 * a pending refused load (g_rbg_pend) keeps capturing. A skipped capture still gives the mixer its turn (snapshot_ring.c
 * r1_ring_nocap_step; without it the sound thread fell behind and the next capture's hold waited for it, up to 30 ms). Loop test
 * (delay 4, pads 2 frames late, 3600 frames, same fight hash): work per frame mean 5.72 -> 4.05 ms, p99 8.38 -> 7.11, none
 * over 16.7 ms; holding the threads at a skipped capture too (SSBU_RB_NET_CAPSKIP=2) gave 4.56. SSBU_RB_NET_CAPSKIP=0: every real pass captures (as before). */
enum { RBG_CAP_EVERY = 8 };
static int g_rbg_capskip_on = -1; static long long g_rbg_realskip;
static int rbg_capture_not_needed(long long i) {
    if (g_rbg_capskip_on < 0) { const char *e = getenv("SSBU_RB_NET_CAPSKIP"); g_rbg_capskip_on = e && *e ? atoi(e) : 1; }      /* 2: a skipped capture still holds the threads (test) */
    if (g_rbg_rpl) return i % RPL_KEY != 0;             /* (2026-12-05) a replay: a state every RPL_KEY frames (its rewind's points) */
    if (!g_rbg_capskip_on || g_rbg_pend > 0 || i % RBG_CAP_EVERY == 0) return 0;
    return rbn_confirmed() >= i + 1;
}
long long g_rbg_rb_count(void) { return g_rbg_rb; }
void rbn_stats(int *delay, int *last, int *maxk) { *delay = rbn_delay(); *last = (int)g_rbg_last_k; *maxk = (int)g_rbg_max_k; }   /* net_relay.c net_stats_get (F2) */

static void rbg_wait_until(double t) {                  /* a high-resolution timer for the long part, a spin for the last 0.3 ms */
    for (;;) {
        double now = now_ms(), left = t - now;
        if (left <= 0) return;
        if (left > 1.3 && g_rbg_timer) { LARGE_INTEGER due; due.QuadPart = -(LONGLONG)((left - 1.0) * 10000.0); SetWaitableTimer(g_rbg_timer, &due, 0, NULL, NULL, FALSE); WaitForSingleObject(g_rbg_timer, 100); }
        else if (left > 0.3) Sleep(0);
        else YieldProcessor();
    }
}
static int rbg_rollback(Ctx *c, long long i, int m) {
    long long target = m - 1, best = -1;
    best = rg_best_state(target);                          /* the newest QUIET state at or before target (snapshot_ring.c) */
    if (best < 0) {
        g_rbg_miss++; g_rbg_pend = 0;
        if (g_rbg_miss <= 10) LOG("r1: RB NET: wrong guess at frame %lld but no state at or before frame %lld in the ring (oldest %lld): NOT rolled back (desync)\n", (long long)m, target, r1_ring_oldest());
        return 0;
    }
    double t0 = now_ms();
    if (!g_ra_wh_on) { g_rbg_rb_unheld++; if (g_rbg_rb_unheld <= 10) LOG("r1: RB NET: rollback at frame %lld while the task workers are NOT held (watchdog releases so far %lld): the load may leave the job system waiting\n", i, g_ra_wd_fired); }
    if (g_rbg_refused_tick) { rbn_put_mismatch(m); return 0; }      /* (R3 pub1) refused once this tick: next tick */
    int lr = r1_ring_load(best, c);
    if (lr < 0) { g_rbg_refused_tick = 1; g_rbg_pend = m; rbn_put_mismatch(m); return 0; }      /* (R3 pub1) refused (a thread running): the wrong guess stays pending */
    if (!lr) { g_rbg_miss++; return 0; }
    g_rbg_pend = 0;
    g_rbg_load_ms += now_ms() - t0; g_rbg_t_load += now_ms() - t0; g_rbg_recap_first = -1; g_rbg_t_pass0 = now_ms();
    int k = (int)(i - best);
    g_rgs_left = k; g_rgs_next = best + 1; g_ra_phase = 2; g_rbg_cur_k = k;
    g_rbg_owe_t = now_ms(); InterlockedExchange(&g_rbg_owe, 1);      /* the next real pass's picture is late by this rollback: its tick may wait for it */
    g_rbg_rb++; g_rbg_k[k < RG_MAXSLOT + 1 ? k : RG_MAXSLOT + 1]++; g_rbg_rerun += k; g_rbg_tick_k += k;
    InterlockedExchange(&g_rbg_last_k, k); if (k > g_rbg_max_k) InterlockedExchange(&g_rbg_max_k, k);
    if (g_rbg_rb <= 20 || g_rbg_rb % 200 == 0 || g_rbg_detail > 0) LOG("r1: RB NET: rollback %lld at frame %lld: wrong guess at %d, state of frame %lld loaded in %.3f ms, %d frames again\n", g_rbg_rb, i, m, best, now_ms() - t0, k);
    return 1;
}
/* (2026-12-05) a replay rewound by `back` frames from frame i: the newest kept state at or before the frame wanted (the
 * oldest one when it is older than the ring), then hidden passes up to that frame, then one pass shown (also when paused).
 * 1 = done (the passes follow); 0 = not now. */
static int rbg_rpl_rewind(Ctx *c, long long i, int back) {
    void rpl_play_rewind(int frames); void rbn_replay_seek(long long from, long long target);
    long long target = i - back, best;
    if (target < 1) target = 1;
    best = rg_best_state(target - 1);
    for (long long t = r1_ring_oldest(); best < 0 && t >= 0 && t < i; t += RPL_KEY) best = rg_best_state(t);
    if (best < 0) { LOG("r1: RB NET: replay: no state to go back to from frame %lld (ring %lld .. %lld)\n", i, r1_ring_oldest(), r1_ring_newest()); return 0; }
    if (target <= best) target = best + 1;
    double t0 = now_ms();
    int lr = r1_ring_load(best, c);
    if (lr < 0) { rpl_play_rewind(back); return 0; }   /* (refused for now: a thread running) the next safe point */
    if (!lr) return 0;
    rbn_replay_seek(best + 1, target);
    int k = (int)(target - best);
    g_rgs_left = k; g_rgs_next = best + 1; g_ra_phase = 2; g_rbg_cur_k = k; g_rbg_ff = 1; g_rbg_rpl_step = 1;
    LOG("r1: RB NET: replay: rewound from frame %lld to %lld (state of frame %lld loaded in %.1f ms, %d frames run hidden)\n", i, target, best, now_ms() - t0, k);
    return 1;
}
/* (2026-12-06) a replay taken over, back to the frame `at` it was taken at: the newest state of the fight's own timeline 2
 * frames or more before it loaded, the file's pads for both from there, the frames up to at - 1 run hidden, `at` shown and
 * paused. 1: done; 0: no such state in the ring (rpl_play_again_at); -1: the load refused for now (asked again) */
static int rbg_rpl_return(Ctx *c, long long i, long long at) {
    long long rbn_replay_original_upto(void); void rbn_replay_untake(void); void rbn_replay_seek(long long from, long long target); void rpl_play_pause(int on);
    long long lim = at - 2, ou = rbn_replay_original_upto();
    if (lim > ou) lim = ou;
    long long best = lim >= 0 ? rg_best_state(lim) : -1;
    if (best < 0) { LOG("r1: RB NET: replay: back to frame %lld (taken over there): no state before it in the ring (%lld .. %lld)\n", at, r1_ring_oldest(), r1_ring_newest()); return 0; }
    double t0 = now_ms();
    int lr = r1_ring_load(best, c);
    if (lr < 0) return -1;
    if (!lr) return 0;
    rbn_replay_untake();
    rbn_replay_seek(best + 1, at - 1);
    int k = (int)(at - 1 - best);
    g_rgs_left = k; g_rgs_next = best + 1; g_ra_phase = 2; g_rbg_cur_k = k; g_rbg_ff = 1; g_rbg_rpl_step = 1;
    rpl_play_pause(1);
    LOG("r1: RB NET: replay: back from frame %lld to frame %lld, where it was taken over (state of frame %lld loaded in %.1f ms, %d frames run hidden): the file's pads again, paused\n", i, at, best, now_ms() - t0, k);
    return 1;
}
/* (hs15, TEST ONLY) SSBU_RB_NET_TEST_SCHED=<frame>:<state>,... : at the real safe point of that frame, a rollback that loads
 * that state (same pads), taken like a wrong guess: replays a pair's rollback schedule in one loop game */
static int rbg_sched(long long i, int m) {
    static int sn = -1; static long long sf[64], sl[64];
    if (sn < 0) { sn = 0; const char *e = getenv("SSBU_RB_NET_TEST_SCHED"); while (e && *e && sn < 64) { long long a, b; if (sscanf(e, "%lld:%lld", &a, &b) != 2) break; sf[sn] = a; sl[sn] = b; sn++; e = strchr(e, ','); if (e) e++; } }
    for (int q = 0; q < sn; q++) if (sf[q] == i) { sf[q] = -1; LOG("r1: RB NET TEST_SCHED: rollback at frame %lld to the state of frame %lld\n", i, sl[q]); if (m <= 0 || m > sl[q] + 1) m = (int)(sl[q] + 1); }
    return m;
}
/* at the safe point (H2) of every pass while the fight runs (r1_ring.c rgs_step) */
static void rbg_step_body(Ctx *c) {
    long long i = g_rgs_next;
    g_rbg_refused_tick = 0;
    if (g_rbg_wdfix < 0) { const char *e = getenv("SSBU_RB_NET_WDFIX"); g_rbg_wdfix = !e || atoi(e) != 0; e = getenv("SSBU_RB_NET_DETAIL"); g_rbg_detail = e && atoi(e) > 0;
        e = getenv("SSBU_RB_NET_RECAP"); g_rbg_recap = e ? atoi(e) : 6; e = getenv("SSBU_RB_NET_KEEP"); g_rbg_keep = e ? atoi(e) : 2; }
    if (g_rbg_wdfix) g_ra_wd_pause = 1;                 /* (until H2 lets the workers go: r1_state.c ra_kick2) */
    if (g_rbg_wd_before != g_ra_wd_fired) { if (g_rg_ready) LOG("r1: RB NET: the task-worker watchdog let them go before the safe point of frame %lld (%lld times so far)\n", i, g_ra_wd_fired); g_rbg_wd_before = g_ra_wd_fired; }
    /* (2026-11-07) a replay starts a fight without the select screens' set-up, so no handshake ran for it and the last one's
     * answer (or the start-up default: "agreed") was taken: a match started against nobody and the game waited for the other
     * player's pad for ever. A fight with no set-up since the last fight is played as a room fight: no rollback, pads untouched. */
    if (!g_rbg_in_match && !g_rbg_round_checked && rbn_handshake_wanted()) {
        long r = rbn_setup_round();
        g_rbg_round_checked = 1;
        if (r == g_rbg_round_last) { g_rbg_in_match = 3; LOG("r1: RB NET: a fight with no set-up of its own (a replay): no rollback\n"); return; }
        g_rbg_round_last = r;
    }
    if (g_rbg_in_match == 3) return;                    /* (R3 lwr, run lwr2: both games crashed here) a room fight already running stays one until its fight-off:
                                                         * the room's match is set up (handshake, rbn_match_cancelled() 0 again) while the waiting-stage fight still runs */
    if (rbn_match_cancelled() == 2) {                   /* (R3 pub2) a Local Wireless room fight: the game's own netcode, no ring, pads untouched */
        if (!g_rbg_in_match) {
            g_rbg_in_match = 3; LOG("r1: RB NET: a Local Wireless room fight: no rollback (the game's own netcode)\n");
            /* (2026-11-05, owner) a match that should have had rollback (its handshake failed): said on the screen as the fight starts */
            {   int rbn_take_norb(char *why, int n); void menu_popup(const char *title, const char *text); char why[300], t[512];
                if (rbn_take_norb(why, sizeof why)) {
                    snprintf(t, sizeof t, "Rollback is not on: this fight is played with the game's normal online netcode.\nWhy: %s.", why);
                    menu_popup("NO ROLLBACK IN THIS FIGHT", t);
                    LOG("r1: RB NET: told on the screen: no rollback in this fight (%s)\n", why);
                }
            }
        }
        return;
    }
    if (rbn_match_cancelled()) {                        /* (hs12) not agreed with the other game: no rollback; rbg_pad leaves this match */
        if (!g_rbg_in_match) { g_rbg_in_match = 2; g_rbg_quit_t0 = now_ms(); LOG("r1: RB NET: this match was not agreed with the other game: no rollback, leaving it (player 1 walks off the stage)\n"); }
        return;
    }
    if (!g_rbg_in_match) {                              /* the base state: r1's full save (one hitch); (hs12) from the second match on: the ring's base made again */
        rb_fault_match_start();                         /* the ring is rebuilt for this match: the fault recovery starts fresh (a give-up must not end the next match) */
        if (g_rbg_basefix < 0) { const char *e = getenv("SSBU_RB_NET_BASEFIX"); g_rbg_basefix = !(e && e[0] == '0'); }
        if (g_rbg_ff_first < 0) g_rbg_ff_first = g_session.fight_frame;
        {   static int tl = -1; if (tl < 0) { const char *e = getenv("SSBU_RB_NET_TEST_LATEBASE"); tl = e ? atoi(e) : 0; }     /* (net3, TEST ONLY) the base made n passes late */
            if (tl > 0 && g_session.fight_frame - g_rbg_ff_first < tl) { LOG("r1: RB NET TEST_LATEBASE: no base state at fight frame %lld\n", g_session.fight_frame); return; } }
        if (g_rbg_basefix) g_rgs_next = i = g_session.fight_frame - g_rbg_ff_first;      /* (net3) the base's frame number: 0, or the passes it came late */
        /* (2026-11-02) a Battle Arena's spectator: no ring and no full save (it never runs a frame on a guess: every pass waits
         * for both fighters' final pads, the g_rbg_noring path below) */
        int rpl_play_active(void), rpl_rewind_wanted(void); void rpl_play_ring_set(int on); int r1_ring_set_depth(int depth);
        g_rbg_rpl = rbn_spectating() && rpl_play_active() == 2 && rpl_rewind_wanted();      /* (2026-12-05) a replay: the ring, for its rewind */
        int spect = rbn_spectating() && !g_rbg_rpl;
        r1_ring_set_depth(g_rbg_rpl ? RG_MAXSLOT - 1 : 0);
        /* (2026-11-07, owner) F1 > Online > "Rollback: delay only" (graphics.ini rollback_delay_only, read at the start): no
         * full save and no ring, as a spectator: this game plays delay-based (the other keeps its rollback) with ~3 GB less */
        int gfx_rb_delay_only(void); int donly = !spect && gfx_rb_delay_only();
        if (spect || donly) { /* nothing to capture: the base is this frame */ }
        else if (g_rbg_rebase) { if (!g_rbg_basefix) g_rgs_next = i = 0; if (!r1_ring_rebase(i, c) && !g_rg_nomem) return; }
        else { r1_ring_capture(i, c); if (g_rbg_wdfix) g_ra_wd_pause = 1; if (!g_rg_ready && !g_rg_nomem) return; }   /* (the full save sets the pause back to 0) */
        g_rbg_noring = g_rg_nomem != 0 || spect || donly;
        if (g_rbg_rpl && g_rbg_noring) g_rbg_rpl = 0;   /* (no memory for the ring: played without the rewind) */
        rpl_play_ring_set(g_rbg_rpl);
        if (g_rbg_rpl) LOG("r1: RB NET: replay: with the snapshot ring (a state every %d frames, %d kept: the rewind goes back up to %.0f s)\n", RPL_KEY, RG_MAXSLOT - 1, (RG_MAXSLOT - 1) * RPL_KEY / 60.0);
        rbn_set_lockstep(g_rbg_noring);
        rbg_fallback_reset();                           /* the failure counters of the fallback start at zero for this match */
        if (g_rbg_noring && spect) {
            g_rbg_noring_matches++;
            LOG("r1: RB NET: a Battle Arena spectator: no snapshot ring for this match (no full save); every pass waits for both fighters' final pads\n");
        } else if (g_rbg_noring) {
            g_rbg_noring_matches++;
            LOG("r1: RB NET: ROLLBACK OFF FOR THIS MATCH: %s; the match goes on delay-based: every frame waits for the other player's pad\n",
                donly ? "F1 > Online > Rollback: delay only (graphics.ini rollback_delay_only = on)" : rb_norollback_asked() ? "asked for by SSBU_RB_NET_NOROLLBACK" : g_rg_nomem == 1 ? "not enough memory for the snapshot ring (the base state needs about one copy of the game's memory in free commit)" : "the ring broke on the way: off for the rest of this session");
            printf("[rbnet] rollback OFF for this match (%s): delay-based, the game waits for the other player's input every frame\n", donly ? "F1: Low memory" : rb_norollback_asked() ? "SSBU_RB_NET_NOROLLBACK" : "not enough memory"); fflush(stdout);
            if (!donly && !rb_norollback_asked()) {     /* (2026-12-01, owner: say it when rollback is off; Low memory is said by menu.cpp) */
                void menu_popup(const char *title, const char *text);
                menu_popup("Rollback is OFF in this fight", g_rg_nomem == 1 ? "Not enough free memory for rollback: this fight is delay-based.\nClose other programs, or choose F1 > Online > Rollback mode > Low memory."
                                                                            : "Rollback stopped working in this session: the fights are delay-based until the game starts again.");
            }
        }
        if (g_rbg_wdfix) g_ra_wd_pause = 1;
        g_rbg_in_match = 1;
        { void wp_snapshot(void); wp_snapshot(); }      /* (winprobe, SSBU_WIN_PROBE=1 only) the match block at the start */
        if (i > 0) LOG("r1: RB NET: the base state was made %lld passes after the first safe point with the fight on (fight frame %lld): it is frame %lld, as on the other game (net3)\n", i, g_rbg_ff_first, i);
        rbn_start(i);
        rbn_pass_hash(0);                               /* (hs12) the checksum of frame 1 starts here (run tw8: frame-line lines from before the base, a different number on the two games, made frame 1 of match 2 differ) */
        { char mk[24]; snprintf(mk, sizeof mk, "match%don", rbn_match_number()); input_mark(mk); }
        if (g_rbg_wdfix) g_ra_wd_base = 2;              /* from now on the hold watchdog has the long limit (H2 sets it back to this) */
        g_rbg_wd_before = g_ra_wd_fired;                /* (releases before the match, e.g. at its slow first passes, are harmless: no state in the ring yet) */
        g_rgs_next = i + 1;
        if (g_rbg_pace < 0) { const char *e = getenv("SSBU_RB_NET_PACE"); g_rbg_pace = !e || atoi(e) != 0; }
        { const char *e = getenv("SSBU_RB_NET_LASTLITE"); g_rgs_lastlite = !e || atoi(e) != 0; }      /* default on here: proven exact (rl4L, rl4K); =0 runs the last re-run pass fully */
        if (!g_rbg_timer) g_rbg_timer = CreateWaitableTimerExW(NULL, NULL, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        if (!g_rbg_timer) g_rbg_timer = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS);
        if (!g_rbg_work) { g_rbg_work = calloc(RBG_NT, sizeof *g_rbg_work); g_rbg_gap = calloc(RBG_NT, sizeof *g_rbg_gap); g_rbg_wcyc = calloc(RBG_NT, sizeof *g_rbg_wcyc); g_rbg_wk = calloc(RBG_NT, 1); }
        if (g_mem_nprev < 0) rb_mem_report("first match start");      /* (the baseline of the per-match memory report) */
        LOG("r1: RB NET: match start, base state = frame %lld (fight frame %lld); pacing %s; re-run skip mask %d, lite mask %d%s\n", i, g_session.fight_frame, g_rbg_pace ? "60 Hz" : "off", g_rgs_skip, g_rgs_lite, g_rgs_lastlite ? " (the last re-run pass too)" : "");
        {   /* start barrier: both games begin frame 1 together (the one that finished loading first waits here, at frame 0,
             * instead of stalling seconds at frame 8 with states it might have to roll back to: rnh2 / rnh3 hung after that) */
            double tb = now_ms(), lastx = 0, blim = spect ? 30000.0 : 120000.0;      /* (2026-11-02) a spectator: both fighters' first pads, at most 30 s */
            while (!rbn_peer_started() && now_ms() - tb < blim) {
                if (now_ms() - lastx >= 50) { lastx = now_ms(); rbn_hello(); if (spect) rbn_resend(); }
                rbn_drain(i);
                rbg_wait_until(now_ms() + 1.0);
            }
            if (spect && !rbn_peer_started()) {
                LOG("r1: RB NET: spectator: no pads from both fighters in %.0f ms at the match start: this view is given up (player 1 walks off)\n", now_ms() - tb);
                rbn_spec_give_up("no pads from the fighters at the match start for 30 s");
                g_rbg_in_match = 2; g_rbg_quit_t0 = now_ms();
                return;
            }
            rbn_hello(); rbn_choose_delay();
            if (i > rbn_delay()) LOG("r1: RB NET: WARNING: the base state is frame %lld, later than the input delay (%d): the other player's first pads may differ (desync risk)\n", i, rbn_delay());
            LOG("r1: RB NET: start barrier: the other game %s after %.0f ms\n", rbn_peer_started() ? "is in the match" : "DID NOT ANSWER (going on)", now_ms() - tb);
        }
        if (g_rbg_noring && rbn_loop()) {               /* (hs13) loop test: the bot's pads start at frame 1 (on a network frames 1..delay are empty on both sides) */
            double tw = now_ms(); while (rbn_confirmed() < 1 && now_ms() - tw < 5000) { rbn_drain(i); rbg_wait_until(now_ms() + 0.5); }
        }
        g_rbg_tick0 = now_ms(); g_rbg_next = 0; g_rbg_cyc_go = rgs_cyc_now();
        g_sw_match++; g_sw_lines = 0; rbg_sw_clear(); g_sw_rb0 = rbg_sw_rb_now(); g_sw_sp = 0;
        return;
    }
    rb_fault_test_tick();                               /* (SSBU_RB_FAULT_TEST=<n>: a deliberate fault in a leaf read every n real passes) */
    if (rb_fault_pending()) {                           /* (fault_recovery.c) this pass had a fault absorbed: it is not hashed nor captured; the newest healthy state before it is loaded and it runs again with the same pads */
        long long best;
        /* (2026-12-06, let's talk7 and Porky: a frozen fight) online, a re-run that faults AGAIN after a recovery: the second reload
         * loaded the same state and the job system then waited for ever (80 s with no picture, the window closed by hand). The match is
         * left instead (the tested way below: the other player is told, this game goes back to the menu). SSBU_RB_FAULT_RETRY=1: try again as before. */
        static int retry = -1; if (retry < 0) { const char *e = getenv("SSBU_RB_FAULT_RETRY"); retry = e && e[0] == '1'; }
        int online = rbn_on() && rbn_started() && !rbn_spectating();
        int again = online && !retry && rb_fault_walk_depth() > 0;
        if (again) LOG("r1: FAULT RECOVERY: pass %lld faulted again after a recovery: online, the match is left instead of a second reload (it froze the game; SSBU_RB_FAULT_RETRY=1: reload again)\n", i);
        if (again) {
            rb_fault_give_up();                         /* (as a failed reload leaves it: the pending mark dropped, the net off until rb_fault_contain below) */
            void menu_popup(const char *title, const char *text);
            menu_popup("THIS FIGHT WAS STOPPED (A GAME ERROR)", "A game error happened in this online fight and it could not be repaired.\nThe fight is left so the game does not freeze: you are taken back by yourself.\nPlay the next match normally.");
        }
        if (!again && !g_rbg_noring && rb_fault_recover(i, c, &best)) {
            int k = (int)(i - best);
            g_rbg_pend = 0; g_rbg_recap_first = -1; g_rbg_t_pass0 = now_ms();
            g_rgs_left = k; g_rgs_next = best + 1; g_ra_phase = 2; g_rbg_cur_k = k;
            return;
        }
        if (rbn_on() && rbn_started() && !rbn_spectating()) {   /* the match is lost already: leave it, do not end the process */
            void rbn_give_up(const char *why);
            rbn_give_up("the rollback state could not be repaired");
            rb_fault_contain();                            /* absorb the bad calls until player 1 has walked off (rb_fault_contain_off at the fight-off) */
            g_rbg_in_match = 2; g_rbg_quit_t0 = now_ms();
            LOG("r1: FAULT RECOVERY: no healthy state in the ring: leaving the online match instead of ending the process (player 1 walks off)\n");
            return;
        }
        rb_fault_give_up();                             /* no ring to go back to (or none older): faults end the game again */
    } else rb_fault_pass_clean(i);
    rbn_pass_hash(i);
    { extern volatile long long g_unwind_trace_frame; g_unwind_trace_frame = i + 1; }      /* (hs15) the frame the next pass simulates, for SSBU_UNWIND_TRACE */
    { static int tr = -1; if (tr < 0) tr = getenv("SSBU_RB_NET_TRACE") ? atoi(getenv("SSBU_RB_NET_TRACE")) : 0;
      if (tr > 0 && i <= tr) LOG("r1: RB NET trace: safe point after pass %lld, phase %d, left %d, remote pads up to %lld, %.3f ms\n", i, g_ra_phase, g_rgs_left, rbn_confirmed(), now_ms()); }
    if (g_ra_phase == 2 && g_rbg_ff) {                  /* (2026-12-04) a spectator's catch-up pass ended (no ring: nothing captured) */
        if (g_rbg_rpl && i % RPL_KEY == 0 && !rbg_capture(i, c)) g_rbg_capfail++;      /* (2026-12-05) a replay at x2..x4 / rewound: its points */
        g_rgs_next = i + 1; g_rbg_ff_frames++;
        if (--g_rgs_left > 0) return;
        g_ra_phase = 0; g_ra_after_quiet = 1; g_rgs_left = 0; g_rbg_ff = 0; g_rgs_noskip = 0;
    } else if (g_ra_phase == 2) {                       /* a re-run pass ended: its state is needed only from the newest frame with every pad known on */
        long long cf = rbn_confirmed(); int want;
        if (g_rbg_recap_first < 0 && i >= cf) g_rbg_recap_first = i;          /* the first re-run frame a later rollback may load */
        g_rbg_t_rerun += now_ms() - g_rbg_t_pass0; g_rbg_n_rerun++;
        int r4 = g_rbg_recap == 4 || (g_rbg_recap >= 5 && g_rbg_cur_k == 3);
        if (g_rgs_left <= 1 && g_rbg_recap >= 6 && (g_rbg_cur_k == 1 || i < cf)) want = 0;       /* (6: see above) */
        else if (g_rgs_left <= 1) want = !r4 || g_rbg_recap_first < 0 || g_rbg_recap_first == i;     /* (4: not the last, see above) */
        else if (i < cf) want = 0;
        else if (g_rbg_recap == 0) want = 1;
        else if (g_rbg_recap == 2) want = ((i - g_rbg_recap_first) & 1) == 0;
        else if (g_rbg_recap == 3) want = 0;                                  /* (3: the last one only; a later rollback may load the state this one loaded) */
        else if (r4) want = i == g_rbg_recap_first;
        else want = i == g_rbg_recap_first;
        if (want) { double tc = now_ms(); if (!rbg_capture(i, c)) g_rbg_capfail++; g_rbg_t_recap += now_ms() - tc; g_rbg_n_recap++; } else g_rbg_capskip++;
        g_rgs_next = i + 1;
        if (--g_rgs_left > 0) { g_rbg_t_pass0 = now_ms(); return; }
        g_ra_phase = 0; g_ra_after_quiet = 1; g_rgs_left = 0;
    } else if (g_rbg_noring) {                          /* (hs13) a real pass ended, no ring: nothing to capture, nothing ran on a guess */
        g_rgs_next = i + 1; g_rbg_real++; g_sw_sp = now_ms();
        rbn_drain(i);
        int m = rbn_take_mismatch();
        if (m > 0 && m <= i) { g_rbg_miss++; if (g_rbg_miss <= 10) LOG("r1: RB NET: wrong guess at frame %d WITHOUT the ring (frame %lld): cannot be rolled back (desync)\n", m, i); }
        else rbg_fallback_try_recover(i, c);              /* after a fallback: rollback comes back once things have been quiet for a while */
        /* (2026-12-04, owner: "the spectator should fast-forward a lot to catch up") a spectator far behind the fighters (it came
         * late, or a hitch): the next passes run as re-run passes (nothing shown, as a rollback's), and only every
         * (k + 1)-th frame is shown: the view runs up to 5 x until it is a few frames behind. Its pads are final (no guesses).
         * SSBU_RB_SPEC_FF=0: off; =<k>: at most k hidden frames per shown one (default 4). */
        {   /* (2026-12-05) a replay at x2..x4 (replay.c, its bar in menu.cpp): k - 1 hidden passes after each shown one; leaving it: x4 */
            int rpl_play_active(void), rpl_play_hidden(long long i); int k = rpl_play_active() == 2 ? rpl_play_hidden(i) : 0;      /* (2026-12-06: or a seek's) */
            if (k > 0 && i < rbn_confirmed()) {
                if (k > rbn_confirmed() - i) k = (int)(rbn_confirmed() - i);
                g_rgs_left = k; g_rgs_next = i + 1; g_ra_phase = 2; g_rbg_cur_k = k; g_rbg_ff = 1; g_rgs_noskip = 1;
                return;
            }
        }
        /* (2026-12-08, owner: "join a match already on, at x4 as in the replays, until ~5 s before the fighters") on by default:
         * x4 (3 hidden passes per shown one) while more than 5 s (300 frames) behind the newest pads seen; the hidden passes run
         * WHOLE (g_rgs_noskip, as a replay's x2..x4, which plays with 0 mismatches: the 2026-12-04 catch-up skipped parts of
         * them). The last 5 s close at a gentle pace (spec_pace). A view that still differs leaves at once (spec_compare): the
         * fighters never wait for it. SSBU_RB_SPEC_FF=0: off; =<k>: k hidden passes per shown one. */
        {   static int ffk = -1; if (ffk < 0) { const char *e = getenv("SSBU_RB_SPEC_FF"); ffk = e && *e ? atoi(e) : 3; }
            int rbn_spectating(void), rpl_play_active(void); long long rbn_spec_behind(long long f); void rbn_spec_catchup_note(int on);
            long long lead = rbn_confirmed() - i, behind = rbn_spec_behind(i);
            if (ffk > 0 && rbn_spectating() && behind > 300 && lead > 30 && !rpl_play_active()) {
                int k = (int)(lead - 12); if (k > ffk) k = ffk;
                if (k > 0) {
                    if (!g_rbg_ff_told++) { LOG("r1: RB NET: spectator: %lld frames behind the fighters at frame %lld: catching up (%d hidden frames per frame shown, run whole)\n", behind, i, k); rbn_spec_catchup_note(1); }
                    g_rgs_left = k; g_rgs_next = i + 1; g_ra_phase = 2; g_rbg_cur_k = k; g_rbg_ff = 1; g_rgs_noskip = 1;
                    return;
                }
            } else if (g_rbg_ff_told && behind <= 300 && rbn_spectating() && !g_rbg_ff_done) { g_rbg_ff_done = 1; rbn_spec_catchup_note(0); LOG("r1: RB NET: spectator: 5 s behind the fighters at frame %lld (%lld frames run hidden): normal speed now\n", i, g_rbg_ff_frames); }
        }
    } else {                                            /* a real pass ended */
        g_rgs_next = i + 1; g_rbg_real++; g_sw_sp = now_ms(); g_rbg_rpl_real = g_rbg_rpl;
        if (g_rbg_owe == 1) InterlockedExchange(&g_rbg_owe, 2);      /* the first one after a rollback: its picture was given at its submission, just before this safe point */
        rbn_drain(i);
        int m = rbg_sched(i, rbn_take_mismatch());
        if (m > 0 && m <= i) {
            /* captured anyway, with the threads kept held for the load that follows (R2 round 2: load hold 3.5 -> 0.2 ms);
             * SSBU_RB_NET_KEEP=0: no capture, the load holds the threads itself */
            double tp = now_ms();
            if (g_rbg_keep == 1) { g_rg_keep = 1; if (!rbg_capture(i, c)) g_rbg_capfail++; g_rg_keep = 0; }
            else if (g_rbg_keep == 2) r1_ring_hold();
            g_rbg_t_pre += now_ms() - tp;
            if (rbg_rollback(c, i, m)) return;
            r1_ring_let_go();
            if (g_rbg_keep != 1 && !rbg_capture(i, c)) g_rbg_capfail++;
        } else if (rbg_capture_not_needed(i)) { void r1_ring_nocap_step(int hold); r1_ring_nocap_step(g_rbg_capskip_on == 2); g_rbg_realskip++; }
        else if (!rb_maybe_rebase(i, c) && !rbg_capture(i, c)) g_rbg_capfail++;   /* OPTION 1: when enough pages have been committed outside the ring, the base is remade here instead of a normal capture (snapshot_ring.c) */
        if (g_rbg_test_f == -2) { const char *e = getenv("SSBU_RB_NET_TEST"); g_rbg_test_f = -1; if (e && *e) { long long tf = -1; int ms = 0, k = 0; sscanf(e, "%lld,%d,%d", &tf, &ms, &k); g_rbg_test_f = tf; g_rbg_test_ms = ms; g_rbg_test_k = k; } }
        if (g_rbg_test_f > 0 && i >= g_rbg_test_f && !g_rbg_noring) {    /* (the first real pass from that frame on without a rollback of its own) */
            g_rbg_test_f = -1;                        /* test: a long stall at this safe point, then a rollback (same pads: the timeline must not change) */
            double ts = now_ms(); rbg_wait_until(ts + g_rbg_test_ms);
            LOG("r1: RB NET TEST: stalled %.0f ms at frame %lld (watchdog releases so far %lld, workers held %d); rollback of %d frames\n", now_ms() - ts, i, g_ra_wd_fired, (int)g_ra_wh_on, g_rbg_test_k);
            if (g_rbg_test_k > 0 && rbg_rollback(c, i, (int)(i - g_rbg_test_k + 1))) return;
        }
        {   /* (hs15, TEST ONLY) SSBU_RB_NET_TEST_EH=<k>[,<from frame>]: after a real pass in which a C++ throw or the entry of a
             * catch frame happened (lua2cpp coroutines: nnunwind.c), a rollback of k frames (k 0: 1..6 in turn) with the same pads:
             * the throw / entry runs again in the re-run passes (pp3h crashed at such a throw); the timeline must not change */
            static int eh_k = -2; static long long eh_from; static long eh_last; static int eh_turn; static long long eh_n;
            long nnunwind_events(void);
            if (eh_k == -2) { const char *e = getenv("SSBU_RB_NET_TEST_EH"); eh_k = -1; if (e && *e) { eh_from = 8; sscanf(e, "%d,%lld", &eh_k, &eh_from); } eh_last = nnunwind_events(); }
            if (eh_k >= 0 && !g_rbg_noring) {
                long ev = nnunwind_events();
                if (ev != eh_last && i >= eh_from) {
                    int k = eh_k > 0 ? eh_k : 1 + (eh_turn++ % 6);
                    if (k > i - 1) k = (int)(i - 1);
                    eh_last = ev; eh_n++;
                    if (eh_n <= 20 || eh_n % 100 == 0) LOG("r1: RB NET TEST_EH: %lld: throws / catch entries at frame %lld: rollback of %d frames\n", eh_n, i, k);
                    if (k > 0 && rbg_rollback(c, i, (int)(i - k + 1))) return;
                }
                eh_last = ev;
            }
        }
    }
    if (g_rbg_rpl_real) {                               /* (2026-12-05) a replay with the ring at x2..x4: k - 1 hidden passes after each shown one */
        int rpl_play_hidden(long long i); int k = rpl_play_hidden(i); g_rbg_rpl_real = 0;      /* (2026-12-06: or a seek's) */
        if (k > rbn_confirmed() - i) k = (int)(rbn_confirmed() - i);
        if (k > 0 && g_ra_phase == 0) { g_rgs_left = k; g_rgs_next = i + 1; g_ra_phase = 2; g_rbg_cur_k = k; g_rbg_ff = 1; g_rgs_noskip = 1; return; }
    }
    if (g_rbg_real % 120 == 0) rbg_fibers_reap();      /* every 2 s of real frames: the kept host fibers nothing can use any more */
    /* the next pass is a real one (frame i + 1): pending wrong guesses first, then the other player, then the tick */
    double tw = now_ms();
    if (g_rbg_tick0 > 0) rbg_sw_frame(i, tw);
    if (g_rbg_tick0 > 0 && g_rbg_nw < RBG_NT) { g_rbg_work[g_rbg_nw] = (float)(tw - g_rbg_tick0); g_rbg_wcyc[g_rbg_nw] = (float)((rgs_cyc_now() - g_rbg_cyc_go) / 1e6); g_rbg_wk[g_rbg_nw] = (unsigned char)(g_rbg_tick_k > 255 ? 255 : g_rbg_tick_k); g_rbg_nw++; }
    g_rbg_tick0 = 0;
    int stalled = 0; double ts = 0;
    for (;;) {
        rbn_drain(i);
        {   /* (2026-12-05) a replay left from its bar: player 1 walks off at x4 (the game's own end of the match) */
            int rpl_play_quitting(void); void rbn_spec_give_up(const char *why);
            if (g_rbg_in_match == 1 && rpl_play_quitting()) {
                if (stalled) { g_rbg_stall_ms += now_ms() - ts; stalled = 0; }
                rbn_spec_give_up("the replay was left");
                LOG("r1: RB NET: replay: left at frame %lld (player 1 walks off, x4)\n", i);
                g_rbg_in_match = 2; g_rbg_quit_t0 = now_ms();
                break;
            } }
        {   int rbn_spec_quit_wanted(void); void rbn_spec_give_up(const char *why);      /* (2026-12-04) a hall spectator that desynced: left at once */
            int rpl_play_active(void);
            if (rbn_spec_quit_wanted() && !rpl_play_active()) {
                void menu_hall_screen_open_now(void);
                if (stalled) { g_rbg_stall_ms += now_ms() - ts; stalled = 0; }
                int rbn_spec_left_by_player(void); int byp = rbn_spec_left_by_player();
                rbn_spec_give_up(byp ? "the player stopped watching (B / Esc held)" : "this view differs from the fight (desync)");
                LOG("r1: RB NET: spectator: %s at frame %lld: this view is left at once (player 1 walks off), the hall's screen opens\n", byp ? "B / Esc held" : "desync", i);
                menu_hall_screen_open_now();
                g_rbg_in_match = 2; g_rbg_quit_t0 = now_ms();
                break;
            } }
        int m = rbn_take_mismatch();
        if (m > 0 && m <= i) { if (g_rbg_noring) { g_rbg_miss++; if (g_rbg_miss <= 10) LOG("r1: RB NET: wrong guess at frame %d WITHOUT the ring: cannot be rolled back (desync)\n", m); }
                               else { if (stalled) { g_rbg_stall_ms += now_ms() - ts; } if (rbg_rollback(c, i, m)) return; } }
        rbg_fallback_watch();                       /* failures piling up: no rollback for the rest of the match, once no guess is outstanding */
        if (g_rbg_fb_why && !g_rbg_noring && m == 0 && rbn_confirmed() >= i) rbg_fallback_go(i);
        /* (hs14) the ring short of pool memory (its last capture given up): no frame on a guess until a capture succeeds */
        {   int rpl_play_take_takeover(void); void rbn_replay_takeover(int p, long long i);      /* (2026-12-06) a replay taken over (menu.cpp's bar) */
            int tk = rbn_spectating() ? rpl_play_take_takeover() : 0;
            if (tk) { rbn_replay_takeover(tk - 1, i); LOG("r1: RB NET: replay: player %d taken over after frame %lld\n", tk, i); } }
        {   int rpl_play_take_back(void), rpl_play_seek_reached(long long i); long long rpl_play_taken_at(void); void rpl_play_again_at(long long at), rpl_play_back(void);
            if (rbn_spectating() && rpl_play_take_back()) {      /* (2026-12-06) taken over: back to the frame it was taken at */
                long long at = rpl_play_taken_at();
                int r = g_rbg_rpl ? rbg_rpl_return(c, i, at) : 0;
                if (r == 1) { if (stalled) { g_rbg_stall_ms += now_ms() - ts; stalled = 0; } return; }
                if (r < 0) rpl_play_back(); else rpl_play_again_at(at);
            }
            if (rbn_spectating()) rpl_play_seek_reached(i); }
        if (g_rbg_rpl) {                                /* (2026-12-05) a replay: back n frames (menu.cpp's bar) */
            int rpl_play_take_rewind(void); int back = rpl_play_take_rewind();
            if (back > 0) { if (stalled) { g_rbg_stall_ms += now_ms() - ts; stalled = 0; } if (rbg_rpl_rewind(c, i, back)) return; }
        }
        {   int rpl_play_paused(void);                   /* (2026-12-05) a replay paused: no pass (its picture stays; after a rewind, its new one first) */
            if (rpl_play_paused() && !g_rbg_rpl_step) { if (!stalled) { stalled = 1; ts = now_ms(); } rbg_wait_until(now_ms() + 2.0); continue; }
            g_rbg_rpl_step = 0;
            {   int rpl_play_take_go(void); void rbn_replay_takeover_go(long long i);      /* (2026-12-06) a takeover's countdown over: the pad held now */
                if (rbn_spectating() && rpl_play_take_go()) rbn_replay_takeover_go(i); } }
        if (g_rgs_next - rbn_confirmed() <= (g_rbg_noring || g_rg_short ? 0 : rbn_ahead())) break;
        if (!g_rbg_noring && g_rg_short && g_rgs_next - rbn_confirmed() <= rbn_ahead() && !stalled) g_rbg_short_waits++;
        if (rbn_peer_gone()) { if (!g_rbg_gone++) LOG("r1: RB NET: no message from the other player for 5 s at frame %lld: going on alone (guesses)\n", i); break; }
        if (!stalled) { stalled = 1; ts = now_ms(); g_rbg_stalls++; r1_ring_let_go(); InterlockedExchange(&g_rbg_owe, 0); }      /* (waiting for the other player: no tick waits for a pass that is not running) */
        if (rbn_spectating() && rbn_spec_wait(now_ms() - ts)) {     /* (2026-11-02) a spectator: a notice after 1 s; after 30 s this view is given up */
            g_rbg_stall_ms += now_ms() - ts; stalled = 0;
            LOG("r1: RB NET: spectator: no pads from the fighters at frame %lld: this view is given up (player 1 walks off)\n", i);
            g_rbg_in_match = 2; g_rbg_quit_t0 = now_ms();
            break;
        }
        if (!rbn_spectating() && now_ms() - ts >= 10000) {     /* (2026-11-03) the other game answers but sends no moves for 10 s: */
            void rbn_give_up(const char *why);                     /* its fight is over (a desync): leave this one instead of waiting for ever */
            g_rbg_stall_ms += now_ms() - ts; stalled = 0;
            LOG("r1: RB NET: no moves from the other player for 10 s at frame %lld while it still answers: the two games no longer show the same fight; leaving the match (player 1 walks off)\n", i);
            rbn_give_up("the other game stopped sending its moves for 10 s (the two games no longer showed the same fight)");
            { void ladder_note_peer_stalled(void); ladder_note_peer_stalled(); }      /* (2026-12-06, lobby 2.9) the other game caused the cut */
            g_rbg_in_match = 2; g_rbg_quit_t0 = now_ms();
            break;
        }
        {   /* while waiting: our newest pads again every 50 ms (a lost datagram must not leave both games waiting), a line every 2 s */
            static double last_tx, last_log; double now = now_ms();
            if (now - last_tx >= 50) { last_tx = now; rbn_resend(); }
            if (now - ts >= 2000 && now - last_log >= 2000) { last_log = now; char st[200]; rbn_status(st, sizeof st);
                LOG("r1: RB NET: waiting for the other player at frame %lld for %.0f ms: %s\n", i, now - ts, st); }
        }
        rbg_wait_until(now_ms() + 0.5);
    }
    if (stalled) { g_rbg_stall_ms += now_ms() - ts; rbn_spec_wait_done(now_ms() - ts); }
    r1_ring_let_go();
    rbn_finalize(g_rbg_pend > 0 && g_rbg_pend - 1 < i ? g_rbg_pend - 1 : i);      /* (R3 pub1) a refused load: its frames are not final yet */
    if (g_rbg_pace) {
        double extra = rbn_pace_extra(g_rgs_next), period = 1000.0 / 60.0 + extra, now = now_ms();
        /* (far behind: no catching up in a burst) (2026-11-07) "far" is 150 ms now, not 3 frames (50 ms): a hitch of 78 ms threw
         * away this game's place, it stayed ~5 frames behind and the other game, ahead, got every pad of it 2-4 frames late and
         * rolled back for ~1 s until the time sync had slowed it down (the owner's log: ~50 frames of rollbacks after each of a
         * friend's hitches). Now the passes after a hitch run back to back (~7 ms of work each) until the schedule is met again:
         * ~8 frames for a 78 ms hitch. Not after waiting for the other player: behind the schedule is then the right place */
        if (g_rbg_next <= 0 || stalled || now - g_rbg_next > 9 * period) g_rbg_next = now;
        /* (2026-11-05) the time sync's extra wait is really waited: a game a little behind its own schedule (passes of 17+ ms)
         * waited nothing at all, the extra only shortened its catching up, and a game 40 ms ahead of the other stayed so for
         * ~20 s (a friend's log: 38 / 43 ms ahead at frames 600 / 1200) */
        double tick, tper; int display_lock_tick_near(double t_ms, double *tick_ms, double *period_ms);
        int dk = display_lock_tick_near(g_rbg_next, &tick, &tper);
        if (dk) {
            /* (2026-11-07, owner: "a little stuttering", no rollbacks) the pass starts at the display lock's tick nearest to
             * the schedule, as in the menus (display.c display_lock_tick_near): on a 120 Hz screen every frame is then on it
             * for 2 refreshes. Before, this schedule ran on a 60.000 Hz clock of its own beside the display's 60.018 and the
             * frames reached the window 11-21 ms apart (1 % low 48 fps in the fights, 53 in the menus). A game behind its
             * schedule (after a hitch) still runs its passes back to back.
             * (2026-11-07, second form) the time sync: one whole tick held when a correction is decided on a lead of 3/4 of a
             * tick or more; a smaller lead is let be (the delay's margin covers it). The first form added the extra waits up
             * and held a tick at half a tick: 16.7 ms given back for a lead of ~4-8 ms, the other game then ahead by the rest,
             * and both kept correcting each other: 6-28 ticks held per match on both sides (a frame shown twice each), the
             * corrections from ~4 per match to 17-149 (the owner's and Falsewolf's logs). A spectator keeps the first form
             * (its extra paces its buffer of the fighters' pads, not a lead) */
            if (rbn_spectating()) {
                if (extra > 0) g_rbg_disp_debt += extra;
                if (g_rbg_disp_debt >= tper * 0.5) { tick += tper; g_rbg_disp_debt -= tper; g_rbg_disp_held++; }
            } else {
                static long long seen = -1; double lead; long long rbn_ts_decision(double *lead_ms); long long nd = rbn_ts_decision(&lead);
                if (seen < 0 || g_rbg_disp_n == 0 || nd < seen) seen = nd;       /* (a new match: its own count from 0) */
                if (nd != seen) { seen = nd; if (lead >= tper * 0.75) { tick += tper; g_rbg_disp_held++; } }
            }
            /* (2026-11-19) the first real pass after a rollback ended after its tick: the display moved that tick for its
             * picture (display.c g_slip_n). The next pass starts at the moved tick and the schedule goes on from there, the
             * fight that much behind: before, the passes ran back to back to meet the old schedule again, and the late
             * picture and the next one came to the same tick (one of them never shown) */
            if (g_rbg_owe == 2 && tick < now) {
                double display_wait_planned_tick(double max_ms);
                double shown = display_wait_planned_tick(2.0 * tper);
                if (shown > 0) { tick = shown; g_rbg_slip_waits++; }
            }
            if (tick < now_ms()) g_rbg_disp_free++;
            rbg_wait_until(tick);
            g_rbg_next = tick + tper; g_rbg_disp_n++; if (dk == 2) g_rbg_disp_lock++;
        } else {
        if (extra > 0 && g_rbg_next < now + extra) g_rbg_next = now + extra;
        rbg_wait_until(g_rbg_next);
        g_rbg_next += period;
        }
        if (g_rbg_owe == 2) InterlockedExchange(&g_rbg_owe, 0);
        /* (2026-11-05) the other player's messages that came during the wait are taken now, before the next pass reads its pad:
         * before, they waited for the next safe point (up to a frame), and a pad there in time was guessed and rolled back */
        if (!rbn_loop()) rbn_drain(i);
    }
    double go = now_ms();
    if (g_rbg_last_go > 0 && g_rbg_ng < RBG_NT) g_rbg_gap[g_rbg_ng++] = (float)(go - g_rbg_last_go);
    if (g_rbg_last_go > 0) rbg_sw_go(go - g_rbg_last_go, stalled);
    g_rbg_last_go = go; g_rbg_tick0 = go; g_sw_rb0 = rbg_sw_rb_now(); g_rbg_tick_k = 0; g_rbg_cyc_go = rgs_cyc_now();
    if (g_rbg_real % 600 == 0) LOG("r1: RB NET: frame %lld: %lld rollbacks (%lld frames again), %lld stalls (%.0f ms), round trip %d ms, delay %d, remote pads up to %lld, clock ahead of the other game by %.1f ms\n",
                                   i, g_rbg_rb, g_rbg_rerun, g_rbg_stalls, g_rbg_stall_ms, rbn_rtt_ms(), rbn_delay(), rbn_confirmed(), rbn_offset_ms());
}
/* (hs11, TEST ONLY) SSBU_RB_NET_TEST_STK=1: the hs13 crash on purpose. Everything this file does at H2 runs on a host stack
 * of 1 MB placed at a fixed free address inside window 2 (0x7180000000 or above; in hs13 it was main's own Windows stack at
 * 0x72659f4000), set up before the first save (TEB stack limits switched with it); at every H2 the page under the stack
 * pointer is marked as written (what an instrumented write through a pointer to a host local did in hs13). Normally that
 * stack is left out of the state (r1_host_stack_note); with SSBU_R1_HOST_STACKS=0 a load copies an old page of it back
 * while H2 waits for the copy threads (hs13: c0000005 at rip 0). */
static int g_rbt = -1; static uint8_t *g_rbt_stk; static Ctx *g_rbt_c; static long long g_rbt_marks;
static void rbt_body(void) {
    volatile uint8_t probe[64]; probe[0] = 1;
    void r1_wrote(uint64_t a, uint64_t n);
    r1_wrote((uint64_t)(uintptr_t)probe & ~0xfffull, 0x1000); g_rbt_marks++;
    rbg_step_body(g_rbt_c);
}
void rbg_step(Ctx *c) {
#ifndef _WIN32
    rbg_step_body(c);                       /* SSBU_RB_NET_TEST_STK is a Windows-only diagnosis */
    return;
#else
    if (g_rbt < 0) {
        const char *e = getenv("SSBU_RB_NET_TEST_STK"); g_rbt = e && atoi(e) > 0;
        for (uint64_t a = 0x7180000000ull; g_rbt && !g_rbt_stk && a < 0x7300000000ull; a += 0x10000000ull)
            g_rbt_stk = VirtualAlloc((void *)(uintptr_t)a, 1u << 20, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (g_rbt && !g_rbt_stk) g_rbt = 0;
        if (g_rbt) { r1_host_stack_note((uint64_t)(uintptr_t)g_rbt_stk, (uint64_t)(uintptr_t)g_rbt_stk + (1u << 20));
            LOG("r1: RB NET TEST_STK: H2 runs on a host stack at %p..%p (inside window 2)\n", (void *)g_rbt_stk, (void *)(g_rbt_stk + (1u << 20))); }
    }
    if (!g_rbt) { rbg_step_body(c); return; }
    g_rbt_c = c;
    NT_TIB *tib = (NT_TIB *)NtCurrentTeb(); void *ob = tib->StackBase, *ol = tib->StackLimit;
    uint8_t *top = g_rbt_stk + (1u << 20) - 256;
    tib->StackBase = g_rbt_stk + (1u << 20); tib->StackLimit = g_rbt_stk;
    __asm__ volatile("movq %%rsp, %%rbx\n\t"
                     "movq %0, %%rsp\n\t"
                     "subq $32, %%rsp\n\t"
                     "callq *%1\n\t"
                     "movq %%rbx, %%rsp\n\t"
                     : : "r"(top), "r"(rbt_body)
                     : "rbx", "rax", "rcx", "rdx", "r8", "r9", "r10", "r11", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "cc", "memory");
    tib->StackBase = ob; tib->StackLimit = ol;
#endif
}
/* (v12, owner 2026-10-28: "no me deja cerrar el de mi amigo") THE RESULTS SCREEN after an agreed match: the session is reset
 * at the end of the fight, so port 2 (the other player) gets no input any more and its card waits for an A that never comes.
 * The owner chose to close it automatically: from the end of the match, every A this PC's player presses is pressed for
 * port 2 too (its card closes with ours), at most RBG_AFTER_PRESSES times, for RBG_AFTER_MS, and never once the next match
 * is on. Only A: port 2's stick and other buttons stay idle (on the character select they would act for player 2).
 * SSBU_RB_NET_AFTER=0: off. (v13, owner 2026-10-28: with 3 presses the A's pressed through "GAME!" and the winner's
 * animation used them all up before the cards came: 10 presses and 60 s; each press given is logged with its time.)
 * (owner 2026-10-29: 10 were still used up before the cards closed: 100 presses and 3 minutes.) */
#define RBG_AFTER_MS 180000.0
#define RBG_AFTER_PRESSES 100
static double g_rbg_after_t0; static int g_rbg_after_n, g_rbg_after_hold, g_rbg_after_down, g_rbg_after_polls, g_rbg_after_left;
static void rbg_after_begin(void) {
    const char *e = getenv("SSBU_RB_NET_AFTER");
    if (e && e[0] == '0') return;
    g_rbg_after_t0 = now_ms(); g_rbg_after_n = g_rbg_after_hold = g_rbg_after_polls = 0; g_rbg_after_down = 1;      /* (an A held at the end of the fight is not a press) */
    { int l = rbn_local_player();
      LOG("r1: RB NET: results screen: the other player's card is closed with this PC's A (this PC player %d; at most %d presses, %.0f s)\n", l + 1, RBG_AFTER_PRESSES, RBG_AFTER_MS / 1000.0); }
}
/* (2026-11-03, owner's game crashed mid-fight: the game's NetSystem thread read a list with a null link 12 frames after a
 * load and died copying from address 0x10) The game's network threads (NetSystem, Pia: Battle Arenas keep their session
 * open under the fight) are in the ring's state, but their sockets and the other side are not: work such a thread did
 * after a capture is undone by a load to that capture while the packets it took are gone. os_threads.c SleepThread asks
 * this before such a thread goes on after a sleep: in a rollback fight, only once the frame now on is final (both players'
 * pads known up to it), so no load can go back before this point. 1 = it may go on. */
int rbg_net_thread_may_run(void) {
    if (g_rbg_in_match != 1 || !g_rg_ready || g_ra_off || !rbn_started()) return 1;
    long long f = g_rgs_next;
    return f < 1 || rb_input_finalized() >= f;
}
static int rbg_after(int id, uint64_t *b, int *lx, int *ly, int *rx, int *ry) {   /* 1 = port id's pad was given */
    if (now_ms() - g_rbg_after_t0 > RBG_AFTER_MS || rbn_started() || (g_rbg_after_n >= RBG_AFTER_PRESSES && !g_rbg_after_hold)) {
        LOG("r1: RB NET: results screen: player 2's A given %d times (port 2 read %d times with A down), done\n", g_rbg_after_n, g_rbg_after_polls);
        g_rbg_after_t0 = 0; return 0;
    }
    /* Port 1 is this PC's player on both PCs (nnhid.c merges this PC's pads into port 1 while online). (2026-11-03, a friend:
     * "se trabó en la result screen pero a mí no": the merge ends with the session at the fight's end, so his GameCube
     * controller - adapter port 4 - went back to port 4, which nobody read here, and neither card closed. Its A is now read
     * directly (nnhid_local_a_elsewhere) and pressed on port 1 too: one A closes both cards. 9345a93 kept the pads merged
     * instead, into the next arena match's set-up, which then gave him his GameCube controls instead of his Pro ones.) */
    if (rbn_local_player() < 0 && !g_rbg_after_left) return 0;      /* (a spectator: nobody's card is this PC's) */
    if (id == 0) {
        int nnhid_local_a_elsewhere(void);
        if (nnhid_local_a_elsewhere()) *b |= 1;         /* (A of this PC's other pads, on port 1) */
        int down = (*b & 1) != 0;                       /* A (nnhid.c BTN_A) */
        if (down && !g_rbg_after_down && g_rbg_after_n < RBG_AFTER_PRESSES) {
            g_rbg_after_n++; g_rbg_after_hold = 6;
            LOG("r1: RB NET: results screen: A %d of this PC (player %d) at %.1f s after the match: given to port 2 too\n", g_rbg_after_n, rbn_local_player() < 0 ? 1 : rbn_local_player() + 1,
                (now_ms() - g_rbg_after_t0) / 1000.0);
        }
        g_rbg_after_down = down;
        return 0;                                       /* this PC's own pad is untouched */
    }
    /* (2026-11-05, a friend: "después de la primera partida mi control solo le deja darle la A") his keyboard is player 1,
     * so his pad is port 2 on his own PC: once the fight's merge ended, port 2 was this override (A only) until the select
     * screen or 3 minutes. A pad of this PC on port 2 keeps its own input, with the A's given added to it.
     * (2026-11-05, owner: "no pude pasar de la pantalla de results") the first version left such a port alone, but a GameCube
     * adapter shows all four of its ports as pads (players 1..4) even when only one is plugged in: port 2's A was never
     * given and the other player's card never closed. */
    { int nnpad_present(int player);
      if (nnpad_present(1)) {
          if (g_rbg_after_hold > 0) { *b |= 1; g_rbg_after_hold--; g_rbg_after_polls++; }
          return 1;
      } }
    *b = 0; *lx = *ly = *rx = *ry = 0;
    if (g_rbg_after_hold > 0) { *b = 1; g_rbg_after_hold--; g_rbg_after_polls++; }
    return 1;
}
/* (owner 2026-10-31: "mi control abre el otro P3 en la selección de personaje") the A's were still given 95 s after the match,
 * on the character select, where port 2's A opens a panel of a player who is not there (P3 on a Local Wireless room's
 * screen, the room's other player being P2). debug_mode.c: the select screen opening ends them.
 * (owner 2026-10-31: "ahora no puedo pasar de la pantalla de win") the same panel copy also runs right after the match,
 * results screen still up: the A's ended there after 0 given and port 2's card never closed. The select screen cannot
 * open before port 2's card is closed, so a call before the first A given is not it. */
void rbg_after_stop(void) {
    if (g_rbg_after_t0 <= 0) return;
    if (g_rbg_after_n == 0) {
        static int said;
        if (!said++) LOG("r1: RB NET: results screen: a select-screen panel before any A was given: not the character select, the A's go on\n");
        return;
    }
    LOG("r1: RB NET: results screen: player 2's A given %d times (port 2 read %d times with A down), done: the character select opened\n", g_rbg_after_n, g_rbg_after_polls);
    g_rbg_after_t0 = 0;
}
/* nnhid.c (through r1_pad / r1_pad_id): the pad of port id (0 / 1) in the pass now running */
/* (2026-11-04) whether rbg_pad gave this port the same pad as on the other game at its last call (the countdown's empty pad
 * or the match's pad): nnhid.c then makes a GameCube port's analog triggers from the synced L / R (the pad carries none) */
static int g_rbg_synced[2];
int rbg_pad_synced(int id) { return (id == 0 || id == 1) && g_rbg_synced[id]; }

/* (2026-11-06, owner: "no pude hacer fast fall" / "caminaba pero no podia correr a la izquierda", twice in many matches,
 * 0 desyncs: both games ran the same pads, so the pads this PC read were the question) this game's own pad of every
 * real pass of an agreed match, kept in memory and written to the log when the match ends: the frames where the pad
 * changed or the pass came 20 ms or more after the one before (frame:buttons/lx/ly, +gap ms). A dash or a fast fall
 * needs the stick from the centre to the edge within a few frames; this shows what the game got. SSBU_RB_PADLOG=0: off. */
typedef struct { int f; uint16_t b; int16_t lx, ly; uint16_t gap10; } PadLogRec;
enum { PADLOG_CAP = 1 << 17 };                    /* 36 min of frames, 12 bytes each */
static PadLogRec *g_padlog; static int g_padlog_n; static double g_padlog_t;
static int padlog_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_RB_PADLOG"); on = !(e && e[0] == '0'); } return on; }
static void padlog_add(long long f, RbPad p) {
    if (!padlog_on()) return;
    if (!g_padlog) g_padlog = malloc(PADLOG_CAP * sizeof *g_padlog);
    double t = now_ms(), gap = g_padlog_n ? t - g_padlog_t : 0; g_padlog_t = t;
    if (!g_padlog || g_padlog_n >= PADLOG_CAP) return;
    PadLogRec *r = &g_padlog[g_padlog_n++];
    r->f = (int)f; r->b = (uint16_t)p.buttons; r->lx = p.lx; r->ly = p.ly;
    r->gap10 = gap * 10 > 65535 ? 65535 : (uint16_t)(gap * 10);
}
static void padlog_dump(int match) {
    if (!padlog_on() || !g_padlog || !g_padlog_n) { g_padlog_n = 0; return; }
    char line[1200]; int o = 0, shown = 0, slow = 0;
    for (int i = 0; i < g_padlog_n; i++) {
        const PadLogRec *r = &g_padlog[i], *q = i ? &g_padlog[i - 1] : NULL;
        int changed = !q || r->b != q->b || r->lx != q->lx || r->ly != q->ly, late = r->gap10 >= 200;
        if (late) slow++;
        if (!changed && !late) continue;
        if (!o) o = snprintf(line, sizeof line, "[rbnet] my pads (match %d, frame:buttons/lx/ly +ms since the pass before):", match);
        o += late ? snprintf(line + o, sizeof line - (size_t)o, " %d:%x/%d/%d+%.0f", r->f, r->b, r->lx, r->ly, r->gap10 / 10.0)
                  : snprintf(line + o, sizeof line - (size_t)o, " %d:%x/%d/%d", r->f, r->b, r->lx, r->ly);
        shown++;
        if (o > (int)sizeof line - 80) { LOG("%s\n", line); o = 0; }
    }
    if (o) LOG("%s\n", line);
    LOG("[rbnet] my pads (match %d): %d frames read, %d lines of change, %d passes 20 ms or more after the one before\n", match, g_padlog_n, shown, slow);
    g_padlog_n = 0;
}
void rbg_pad(int id, uint64_t *b, int *lx, int *ly, int *rx, int *ry) {
    if (id == 0 || id == 1) g_rbg_synced[id] = 0;
    if (g_session.fight_frame != g_rbg_seen_ff) { g_rbg_seen_ff = g_session.fight_frame; g_rbg_seen_t = now_ms(); }     /* (2026-11-04) the counter moving now: a fight runs */
    if (!g_rbg_in_match && g_rbg_ff_first < 0 && (id == 0 || id == 1) && g_session.fight_frame > g_rbg_ff_reset && rbg_fight_moving()) {    /* (2026-11-04) the countdown, see above */
        int rbn_agreed(void);
        if (g_rbg_prepad < 0) { const char *e = getenv("SSBU_RB_NET_PREPAD"); g_rbg_prepad = !(e && e[0] == '0'); }
        /* (2026-11-04, second version) only for an agreement whose match has not ended yet: the fight frame counter also moves
         * after the fight (the results screen), and the first version took that for the next countdown: no pad there, the
         * results screen's A did nothing and the cards stayed closed */
        int ag = rbn_agreed();
        if (g_rbg_prepad && ag && ag != g_rbg_agreed_done && !rbn_spectating()) {
            if (!g_rbg_prepad_told) { g_rbg_prepad_told = 1; LOG("r1: RB NET: the fight's frames before the match start (from fight frame %lld): no pad on either player, on both games\n", g_session.fight_frame); }
            *b = 0; *lx = *ly = *rx = *ry = 0; g_rbg_synced[id] = 1; return;
        }
    }
    if (!g_rbg_in_match && g_rbg_after_t0 > 0 && (id == 0 || id == 1) && rbg_after(id, b, lx, ly, rx, ry)) return;
    if (g_rbg_in_match == 2 && (id == 0 || id == 1)) {  /* (hs12) a match that was not agreed: this PC's player 1 pauses, then holds L + R + A (the game's own way out of a match), again every 4 s */
        /* (debug_mode.c makes it Final Destination with one stock) player 1 walks off the left edge for 20 s, which ends the
         * match the game's own way (results, then the stage select and the character select: run hw2 showed that pause +
         * L + R + A did NOT end it); after that the pause / L + R + A cycle as a last resort */
        uint64_t bb = 0; int stick = 0; double el = now_ms() - g_rbg_quit_t0;
        /* (R3 pub1, testers 2026-10-20: "controls spazzing, moving by itself, can't press anything", then "fighting myself") the
         * player is told on screen for the whole time that this game is leaving the match by itself, and after 60 s the pad is
         * HIS again (the notice says how to quit: + then L + R + A) instead of being driven for ever. SSBU_RB_NET_LEAVE_MS: the
         * 60 s (test). */
        /* (2026-12-05, owner: "cuando una pelea se va a la cpu que no lo podes mover se deberia de cerrar desde el menu de
         * pausa: a veces los jugadores se traban entre ellos y no se matan") the walk-off can fail (the fighters stuck on each
         * other) and the pause / L + R + A given by this game does not reach the pause screen: the player's own + now gives
         * the controls back at once (that + pauses the game: then L + R + A ends the match), and they come back by themselves
         * after 25 s instead of 60. */
        {   static double next_note, seen_t0; static int given_back, plus_was; static double leave_ms = -1; extern void menu_notice(const char *text); const char *rbn_hs_why(void);
            if (leave_ms < 0) { const char *e = getenv("SSBU_RB_NET_LEAVE_MS"); leave_ms = e && atof(e) > 0 ? atof(e) : 25000.0; }
            if (seen_t0 != g_rbg_quit_t0) { seen_t0 = g_rbg_quit_t0; next_note = 0; given_back = 0; plus_was = 1; }
            if (id == 0 && !given_back) {               /* the player's own pad (port 1) as read: a new press of + */
                int plus = (*b & (1ull << 10)) != 0;
                if (plus && !plus_was && el >= 1000) {
                    given_back = 1; LOG("r1: RB NET: the match that was not agreed: the player pressed + after %.1f s: the controls are the player's again (pause, then L + R + A)\n", el / 1000.0);
                    char t[400]; snprintf(t, sizeof t, "No online match (%s).\nThe controls are yours: the game is paused.\nTo end this match: hold L + R + A.", rbn_hs_why()); menu_notice(t);
                    return;                               /* (this + reaches the game: it pauses) */
                }
                plus_was = plus;
            }
            if (given_back) return;                       /* the player's own pad from now on */
            if (el >= leave_ms) {
                if (!given_back) { given_back = 1; LOG("r1: RB NET: the match that was not agreed did not end by itself in %.0f s: the controls are the player's again\n", leave_ms / 1000.0);
                    char t[400]; snprintf(t, sizeof t, "No online match (%s).\nThis game could not leave the match by itself: the controls are yours again.\nTo end it: press + (pause), then hold L + R + A.", rbn_hs_why()); menu_notice(t); }
                return;                                   /* the player's own pad from now on */
            }
            if (el >= next_note) { next_note = el + 500;
                char t[400]; snprintf(t, sizeof t, "No online match (%s).\nLeaving this match automatically (%.0f s): your fighter walks off the stage by itself.\nStuck? Press + (pause), then hold L + R + A to end it now.", rbn_hs_why(), el / 1000.0);
                menu_notice(t); }
        }
        if (id == 0 && el < 20000) stick = -32767;
        else if (id == 0) { long long t = (long long)(el - 20000) % 4000; if (t >= 300 && t < 450) bb = 1ull << 10; else if (t >= 1200 && t < 3600) bb = (1ull << 6) | (1ull << 7) | 1ull; }
        *b = bb; *lx = stick; *ly = *rx = *ry = 0; return;
    }
    if (!g_rbg_in_match && g_rbg_ff_first >= 0 && g_rbg_basefix > 0 && (id == 0 || id == 1)) { *b = 0; *lx = *ly = *rx = *ry = 0; return; }   /* (net3) a pass before a late base: no pad */
    if ((!g_rg_ready && !g_rbg_noring) || g_ra_off || !rbn_started() || id < 0 || id > 1) return;
    long long f = g_rgs_next;
    if (f < 1) return;
    if (id == 0 && g_ra_phase != 2 && f > g_rbg_lastlocal) {          /* a real pass: this game's own pad (port 1's devices / input sequence) */
        RbPad now; now.buttons = *b & 0xffffull; now.lx = (int16_t)*lx; now.ly = (int16_t)*ly; now.rx = (int16_t)*rx; now.ry = (int16_t)*ry;
        {   int ladder_on_last_stock(void);              /* (2026-12-09, owner) no pause on the last stock (a pause photo desynced a lost game: not counted) */
            static long long told_at = -1000000;
            if ((now.buttons & (1ull << 10)) && g_rbg_in_match == 1 && ladder_on_last_stock()) {
                now.buttons &= ~(1ull << 10); *b &= ~(1ull << 10);
                if (f - told_at > 600) { told_at = f; void menu_toast(const char *text, int ms); menu_toast("No pause on your last stock", 2500);
                    LOG("r1: RB NET: + taken out of this player's pad at frame %lld: the last stock (no pause)\n", f); }
            } }
        rbn_local_pad(f, now); g_rbg_lastlocal = f;
        if (g_rbg_in_match == 1) padlog_add(f, rb_pad_rest(now));
    }
    if (id == 0 && g_ra_phase != 2) {                   /* (2026-12-06) a replay taken over: this pad plays its fighter */
        void rbn_replay_takeover_pad(long long f, RbPad raw);
        RbPad now; now.buttons = *b & 0xffffull; now.lx = (int16_t)*lx; now.ly = (int16_t)*ly; now.rx = (int16_t)*rx; now.ry = (int16_t)*ry;
        rbn_replay_takeover_pad(f, now);
    }
    RbPad p = rbn_pad(id, f);
    g_rbg_synced[id] = 1;
    *b = p.buttons; *lx = p.lx; *ly = p.ly; *rx = p.rx; *ry = p.ry;
}

/* (2026-10-30) the process's private memory grew by 5-7 GB with every online match of a session (12 GB after one, 26-29 GB
 * after three, on two PCs) and the ring's own buffers do not explain it. At the start of the first match and at the end of
 * each one: the committed private memory per allocation (a VirtualQuery walk, grouped by allocation base) and every
 * allocation that grew, appeared, shrank or went by 32 MB or more since the last report. SSBU_RB_MEMLOG=0: off. */
typedef struct { uintptr_t base; size_t com; } MemAlloc;
static MemAlloc *g_mem_prev; static int g_mem_nprev = -1;
static void rb_mem_report(const char *when) {
    static int on = -1; if (on < 0) { const char *e = getenv("SSBU_RB_MEMLOG"); on = !(e && e[0] == '0'); }
    enum { CAP = 1 << 16 };
    static MemAlloc *cur; static MemAlloc top[8];
    if (!on) return;
    if (!cur) cur = malloc(CAP * sizeof *cur);
    if (!g_mem_prev) g_mem_prev = malloc(CAP * sizeof *g_mem_prev);
    if (!cur || !g_mem_prev) return;
    double t0 = now_ms();
    int ncur = 0; size_t total = 0;
    MEMORY_BASIC_INFORMATION m; uint8_t *a = NULL;
    while (VirtualQuery(a, &m, sizeof m) == sizeof m) {
        if (m.State == MEM_COMMIT && m.Type == MEM_PRIVATE) {
            uintptr_t b = (uintptr_t)m.AllocationBase;
            if (ncur && cur[ncur - 1].base == b) cur[ncur - 1].com += m.RegionSize;
            else if (ncur < CAP) { cur[ncur].base = b; cur[ncur].com = m.RegionSize; ncur++; }
            total += m.RegionSize;
        }
        uint8_t *next = (uint8_t *)m.BaseAddress + m.RegionSize;
        if (next <= a) break;
        a = next;
    }
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pc; memset(&pc, 0, sizeof pc); pc.cb = sizeof pc;
    K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pc, sizeof pc);
    double private_mb = pc.PrivateUsage / 1048576.0;
#else
    double private_mb = 0;
    { FILE *f = fopen("/proc/self/status", "r"); char line[256];
      while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "VmRSS:", 6)) { private_mb = atof(line + 6) / 1024.0; break; }
      if (f) fclose(f); }
#endif
    memset(top, 0, sizeof top);
    for (int i = 0; i < ncur; i++) for (int k = 0; k < 8; k++) if (cur[i].com > top[k].com) { memmove(top + k + 1, top + k, (7 - k) * sizeof *top); top[k] = cur[i]; break; }
    char buf[900]; int o = 0;
    for (int k = 0; k < 8 && top[k].com; k++) o += snprintf(buf + o, sizeof buf - (size_t)o, " %llx:%.0f", (unsigned long long)top[k].base, top[k].com / 1048576.0);
    LOG("r1: MEM %s: private %.0f MB (process), %.0f MB committed private in %d allocations (walk %.0f ms); largest (base:MB):%s\n",
        when, private_mb, total / 1048576.0, ncur, now_ms() - t0, buf);
    if (g_mem_nprev >= 0) {          /* both lists are in address order: a merge */
        const size_t BIG = 32u << 20; int i = 0, j = 0, shown = 0; long long grown = 0;
        while (i < ncur || j < g_mem_nprev) {
            uintptr_t b; size_t now = 0, was = 0;
            if (j >= g_mem_nprev || (i < ncur && cur[i].base < g_mem_prev[j].base)) { b = cur[i].base; now = cur[i++].com; }
            else if (i >= ncur || g_mem_prev[j].base < cur[i].base) { b = g_mem_prev[j].base; was = g_mem_prev[j++].com; }
            else { b = cur[i].base; now = cur[i++].com; was = g_mem_prev[j++].com; }
            long long d = (long long)now - (long long)was;
            if (d >= (long long)BIG || -d >= (long long)BIG) {
                grown += d;
                if (shown++ < 40) LOG("r1: MEM   %llx: %.0f -> %.0f MB (%+.0f)%s\n", (unsigned long long)b, was / 1048576.0, now / 1048576.0, d / 1048576.0, !was ? " NEW" : !now ? " GONE" : "");
            }
        }
        LOG("r1: MEM %s: %d allocations changed by 32 MB or more, %+.0f MB in all\n", when, shown, grown / 1048576.0);
    }
    memcpy(g_mem_prev, cur, (size_t)ncur * sizeof *cur); g_mem_nprev = ncur;
}

/* (hs12) r1_ring.c rgs_step, every safe point while no fight is on: the end of a match (once): its report, the ring
 * emptied, the session reset for the next match (whose first safe point makes the ring's base again: r1_ring_rebase) */
void rbg_fight_off(void) {
    g_rbg_round_checked = 0;
    { void host_match_clock_off(void); host_match_clock_off(); }        /* (2026-12-06, nntime.c) the PC's own clock again */
    if (!g_rbg_in_match) return;
    rb_fault_report();                                  /* once per match: the safety net and the quiet states (fault_recovery.c, snapshot_ring.c) */
    rb_fault_contain_off();                             /* a match left over a fault: the next match gets the safety net again */
    { void wp_report(void); if (g_rbg_in_match == 1) wp_report(); }                 /* (winprobe, SSBU_WIN_PROBE=1 only) the changes by the end */
    { void ladder_fight_off(void); if (g_rbg_in_match == 1) ladder_fight_off(); }   /* (lobby 1.5) an agreed rollback match: its result to the ladder (ladder_report.c) */
    { void rpl_rec_end(int agreed); rpl_rec_end(g_rbg_in_match == 1); }             /* (2026-12-05) its replay written (replay.c; a match left: dropped) */
    int was_replay; { int rpl_play_active(void); void rpl_play_over(void); was_replay = rpl_play_active() == 2; rpl_play_over(); }      /* (2026-12-05) a replay played: over (back to the Replays screen) */
    if (g_rbg_in_match == 1 && !rbn_spectating()) {    /* (2026-11-05) a PC at its limit: the sound off from the next fight (never over a choice in F1); (2026-12-08, owner: "my sound does not work") not from a watched match: a late view's x4 catch-up (hidden passes) counted as a PC at its limit and turned the sound off; a spectator's load never slows the fighters */
        int over = 0, n = 0;
        for (int k = 0; k < g_rbg_nw; k++) if (!g_rbg_wk[k]) { n++; if (g_rbg_work[k] > 1000.0f / 60.0f) over++; }
        static int off = -1; if (off < 0) { const char *e = getenv("SSBU_AUTO_SOUND_OFF"); off = e && e[0] == '0'; }
        if (!off && n >= 1800 && over * 100 >= n * 8) {
            int gfx_fight_sound_auto_off(void); void menu_popup(const char *title, const char *text);
            if (gfx_fight_sound_auto_off()) {
                LOG("r1: RB NET: this PC was at its limit in the fight (%d of %d frames' work over 16.7 ms, %.1f%%): the sound of online fights is turned OFF for this session (F1 > Gameplay turns it on again)\n", over, n, 100.0 * over / n);
                menu_popup("SOUND TURNED OFF IN ONLINE FIGHTS", "Your PC was at its limit in that fight, which makes it stutter for both players.\n"
                           "The sound of online fights is off until you close the game, to free the processor.\n"
                           "To turn it on again: F1 > Gameplay > Sound in online fights.");
            }
        } else if (n >= 1800) LOG("r1: RB NET: this PC's work per frame: %d of %d frames over 16.7 ms (%.1f%%)\n", over, n, 100.0 * over / n);
    }
    if (g_rbg_in_match == 1 && g_rbg_disp_n) LOG("r1: RB NET: pacing on the display's ticks: %lld passes (%lld on the display lock's vblanks, the rest on its own 60 Hz clock), %lld ticks held for the time sync, %lld passes already late at their tick (after a hitch or a slow pass), %lld passes after a rollback started at the tick the display moved for their picture (SSBU_RB_TICK_SLIP=0: never)\n", g_rbg_disp_n, g_rbg_disp_lock, g_rbg_disp_held, g_rbg_disp_free, g_rbg_slip_waits);
    if (g_rbg_in_match == 1) padlog_dump(rbn_match_number());
    else g_padlog_n = 0;
    { void nnpad_stick_report(const char *when); char w[32]; snprintf(w, sizeof w, "up to the end of match %d", rbn_match_number()); nnpad_stick_report(w); }     /* (2026-11-07) the sticks as SDL gave them in the match (nnpad_sdl.c) */
    g_rbg_after_left = 0;
    if (g_rbg_in_match == 1) { rbg_report(); r1_ring_let_go(); if (g_rg_ready) r1_ring_release(); g_rbg_rebase = 1; rbg_after_begin(); }
    else if (g_rbg_in_match == 3) LOG("r1: RB NET: the fight without rollback (Local Wireless room or replay) is over\n");
    else { r1_ring_let_go(); if (g_rg_ready) r1_ring_release(); g_rbg_rebase = 1;   /* a match left over a fault had the ring made: let it go and free it */
           LOG("r1: RB NET: the match that was not agreed (or was left over a fault) is over after %.1f s (player 1 walked off)\n", (now_ms() - g_rbg_quit_t0) / 1000.0);
           /* (2026-12-05, owner: "cuando llega a la scoreboard no puedo pasar de ahi") such a match ends on the results screen
            * too, and its player 2's card waited for an A nobody gave (a hall spectator's view given up: restart needed) */
           g_rbg_after_left = 1; rbg_after_begin(); }
    if (g_rg_nomem == 1) g_rg_nomem = 0;                /* (hs13) nothing was kept: the next match tries the ring again */
    g_rbg_noring = 0;
    LOG("r1: RB NET: match %d over: ring emptied, session reset for the next match\n", rbn_match_number());
    rbg_fibers_reap();                                  /* (the ring is empty: only running fibers and live objects keep theirs) */
    { char w[48]; snprintf(w, sizeof w, "match %d over", rbn_match_number()); rb_mem_report(w); }
    { char mk[24]; snprintf(mk, sizeof mk, "match%dover", g_rbg_in_match == 1 ? rbn_match_number() : 0); if (g_rbg_in_match == 1) input_mark(mk); else input_mark("localmatchover"); }
    {   int rbn_spectating(void);                       /* (2026-12-04) a hall spectator's view left early (desync, the fighters gone) goes back to waiting too */
        (void)rbn_spectating;                           /* (any match of a hall member, played or left: back to waiting in the hall) */
        if ((g_rbg_in_match == 1 || g_rbg_in_match == 2) && !was_replay) { void net_hall_match_over(void); net_hall_match_over(); } }      /* (a replay: not a hall match) */      /* (2026-11-22) in a hall: back to waiting for the next match by itself (nothing without hall = on) */
    { int rbn_agreed(void); int ag = rbn_agreed(); if (ag) g_rbg_agreed_done = ag; }
    g_rbg_in_match = 0; g_rbg_ff_first = -1; g_rbg_ff_reset = g_session.fight_frame; g_rbg_prepad_told = 0;
    g_rbg_rb = 0; memset(g_rbg_k, 0, sizeof g_rbg_k); g_rbg_rerun = g_rbg_miss = g_rbg_stalls = g_rbg_capfail = g_rbg_capskip = g_rbg_lastlocal = g_rbg_real = g_rbg_gone = g_rbg_realskip = 0;
    g_rbg_stall_ms = g_rbg_load_ms = g_rbg_tick0 = g_rbg_next = g_rbg_last_go = 0;
    g_rbg_disp_debt = 0; g_rbg_disp_n = g_rbg_disp_held = g_rbg_disp_free = g_rbg_disp_lock = 0; g_rbg_slip_waits = 0; InterlockedExchange(&g_rbg_owe, 0);
    if (g_rbg_ff_told && !g_rbg_ff_done) { void rbn_spec_catchup_note(int on); rbn_spec_catchup_note(0); }      /* (2026-12-08) the view ended while catching up: its notice goes */
    g_rbg_ff = g_rbg_ff_told = g_rbg_ff_done = 0; g_rbg_ff_frames = 0; g_rbg_rpl = g_rbg_rpl_step = g_rbg_rpl_real = 0;
    g_rbg_last_k = 0; g_rbg_max_k = 0; g_rbg_short_waits = 0; g_rg_short = 0; g_rg_need = -1; g_rbg_nw = g_rbg_ng = g_rbg_tick_k = 0; g_rbg_rb_unheld = 0; g_rbg_recap_first = 0;
    g_rbg_t_pre = g_rbg_t_load = g_rbg_t_rerun = g_rbg_t_recap = g_rbg_t_pass0 = 0; g_rbg_n_rerun = g_rbg_n_recap = 0;
    g_rbg_wd_before = g_ra_wd_fired;
    g_rbg_pend = 0;
    rbn_match_reset();
}
static int cmp_f(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
static void rbg_dist(const char *what, const float *v, int n, const unsigned char *kk, int want) {
    float *w = malloc((size_t)(n ? n : 1) * sizeof *w); int m = 0; double s = 0, over = 0;
    for (int j = 0; j < n; j++) if (!kk || want < 0 || (want == 0 ? kk[j] == 0 : kk[j] > 0)) { w[m++] = v[j]; s += v[j]; over += v[j] > 1000.0 / 60.0; }
    if (m) { qsort(w, (size_t)m, sizeof *w, cmp_f);
        LOG("r1: RB NET TIMING %s: %d, mean %.2f median %.2f p90 %.2f p99 %.2f max %.2f ms; over 16.67 ms: %.0f (%.2f%%)\n", what, m, s / m, w[m / 2], w[m * 9 / 10], w[m * 99 / 100], w[m - 1], over, 100.0 * over / m); }
    free(w);
}
void rbg_report(void) {
    if (g_rbg <= 0 || (!g_rg_ready && !g_rbg_noring) || !g_rbg_real) return;
    if (g_rbg_noring && rbn_spectating()) LOG("r1: RB NET report: a Battle Arena spectator: this match was shown from both fighters' final pads, without the ring\n");
    else if (g_rbg_noring && !g_rg_nomem) { int gfx_rb_delay_only(void); LOG("r1: RB NET report: this match ran WITHOUT rollback (%s); matches without the ring so far %lld\n", gfx_rb_delay_only() ? "F1: delay only" : "no ring", g_rbg_noring_matches); }
    else if (g_rbg_noring) LOG("r1: RB NET report: this match ran WITHOUT rollback (not enough memory for the ring: %s); matches without the ring so far %lld\n", g_rg_nomem == 2 ? "broken for the session" : "base not made", g_rbg_noring_matches);
    LOG("r1: RB NET report: %lld real frames, %lld rollbacks, %lld frames run again (k: 1 %lld, 2 %lld, 3 %lld, 4 %lld, 5 %lld, 6 %lld, 7 %lld, more %lld); rollbacks impossible (state not in the ring) %lld\n",
        g_rbg_real, g_rbg_rb, g_rbg_rerun, g_rbg_k[1], g_rbg_k[2], g_rbg_k[3], g_rbg_k[4], g_rbg_k[5], g_rbg_k[6], g_rbg_k[7], g_rbg_k[RG_MAXSLOT + 1] + g_rbg_k[8], g_rbg_miss);
    LOG("r1: RB NET report: stalls for the other player %lld (%.1f ms in all; %lld of them because the ring was short of memory); captures failed %lld, re-run captures not needed %lld; load mean %.3f ms; peer silent %lld\n",
        g_rbg_stalls, g_rbg_stall_ms, g_rbg_short_waits, g_rbg_capfail, g_rbg_capskip, g_rbg_rb ? g_rbg_load_ms / g_rbg_rb : 0.0, g_rbg_gone);
    LOG("r1: RB NET report: real-pass captures not needed (the next pass's pads were known: SSBU_RB_NET_CAPSKIP %s) %lld of %lld\n", g_rbg_capskip_on ? "on" : "off", g_rbg_realskip, g_rbg_real);
    LOG("r1: RB NET report: ring memory (hs14, fix %s): captures given up %lld, old states freed early %lld, captures skipped to keep the oldest needed state %lld\n",
        g_rg_poolfix ? "on" : "OFF", g_rg_short_n, g_rg_freed_slots, g_rg_skip_full);
    LOG("r1: RB NET report: task-worker watchdog releases %lld (since the process start), rollbacks with the workers not held %lld (watchdog paused at H2: %s)\n", g_ra_wd_fired, g_rbg_rb_unheld, g_rbg_wdfix ? "yes" : "NO");
    LOG("r1: RB NET report: loads that took the sound thread at another wait after 5 ms %lld; threads taken at another wait %d (last load, registers not restored); loads refused, a thread still running (pub1) %lld\n", g_guest_threads.audio_other, g_guest_threads.mismatch, g_rg_refused);
    { extern long long g_nex_holds, g_nex_waits, g_nex_busy, g_nex_forced; extern double g_nex_wait_ms, g_nex_wait_max;
      if (g_nex_holds || g_nex_busy) LOG("r1: RB NET report: NEX threads (the arena's connection) held at loads %lld; of them %lld had to be waited for (%.2f ms mean, %.2f ms longest); still running after 4 ms %lld (load refused), loaded anyway after 3 refusals %lld (since the process start)\n",
          g_nex_holds, g_nex_waits, g_nex_waits ? g_nex_wait_ms / g_nex_waits : 0.0, g_nex_wait_max, g_nex_busy, g_nex_forced); }
    { extern long long g_nex_cap_holds, g_nex_cap_waits, g_nex_cap_busy, g_nex_ran_loads, g_nex_ran_small; extern double g_nex_cap_wait_max; extern unsigned long long g_nex_ran_max;
      if (g_nex_cap_holds || g_nex_cap_busy) LOG("r1: RB NET report: NEX threads held at captures %lld; of them %lld had to be waited for (%.2f ms longest); still running after 1 ms %lld (captured without them); loads after which they had worked since the capture %lld (under 200 thousand cycles: %lld; most %llu thousand) (since the process start)\n",
          g_nex_cap_holds, g_nex_cap_waits, g_nex_cap_wait_max, g_nex_cap_busy, g_nex_ran_loads, g_nex_ran_small, g_nex_ran_max / 1000); }
    LOG("r1: RB NET report: fiber host stacks in use at a load (not copied back) %lld, seen %lld; fibers found running by their thread (TEB) at a capture %lld; catch table at loads: entries dropped %lld, live entries put back %lld, loads changed %lld (hs13)\n", g_guest_fibers.live_skipped, g_guest_fibers.live_seen, g_guest_fibers.teb_running, g_rgc_dropped, g_rgc_kept, g_rgc_loads_changed);
    { void nnunwind_catch_stats(long long *, long long *, long long *, long long *, long long *); long long l, d, cr, fu, mp; nnunwind_catch_stats(&l, &d, &cr, &fu, &mp);
      LOG("r1: RB NET report: catch table (hs15): %lld live records, %lld removed slots, %lld puts found no free slot in their window, %lld table full, longest probe %lld; dead records dropped at loads %lld (host fiber stacks known %zu)\n", l, d, cr, fu, mp, g_rgc_dead, g_nbf); }
    LOG("r1: RB NET report: host stack pages inside the guest windows left out of the state %lld (%lld ranges, %lld from fibers made later)\n", g_hs_pages, g_hs_ranges, g_hs_fibers_later);
    if (g_rbg_rb) LOG("r1: RB NET report: rollback parts (ms per rollback): before the load %.3f (keep mode %d), load %.3f, re-run passes %.3f (%.2f per rollback, %.3f each), re-run captures %.3f (%.2f per rollback, recap mode %d)\n",
        g_rbg_t_pre / g_rbg_rb, g_rbg_keep, g_rbg_t_load / g_rbg_rb, g_rbg_t_rerun / g_rbg_rb, (double)g_rbg_n_rerun / g_rbg_rb, g_rbg_n_rerun ? g_rbg_t_rerun / g_rbg_n_rerun : 0.0, g_rbg_t_recap / g_rbg_rb, (double)g_rbg_n_recap / g_rbg_rb, g_rbg_recap);
    r1_hold_prof_report(); rg_meta_prof_report();
    LOG("r1: RB NET report: live host stack check (hs16): thread contexts taken from the hold %lld, asked again %lld (SSBU_R1_LIVECACHE %s)\n", g_guest_fibers.live_cached, g_guest_fibers.live_asked, g_guest_fibers.live_cache ? "on" : "OFF");
    rbg_dist("work per tick (real pass + its rollback, without waits)", g_rbg_work, g_rbg_nw, g_rbg_wk, -1);
    rbg_dist("work per tick without rollback", g_rbg_work, g_rbg_nw, g_rbg_wk, 0);
    rbg_dist("work per tick with rollback", g_rbg_work, g_rbg_nw, g_rbg_wk, 1);
    rbg_dist("time between real passes (tick to tick)", g_rbg_gap, g_rbg_ng, NULL, -1);
    rbg_dist("main-thread CPU per tick with rollback (million cycles, shown as ms)", g_rbg_wcyc, g_rbg_nw, g_rbg_wk, 1);
    rbg_dist("main-thread CPU per tick without rollback (million cycles, shown as ms)", g_rbg_wcyc, g_rbg_nw, g_rbg_wk, 0);
    rbn_report(g_log, g_rbg_real);
}
/* (2026-11-05) display.c: 1 while an agreed online rollback match runs with this file's 60 Hz pacing (rbg_step: the
 * schedule plus the time sync's extra wait); the display then does not hold the game for its own refresh tick as well.
 * SSBU_RB_PACE_ONLY=0: both clocks as before. */
int rbg_owns_pacing(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("SSBU_RB_PACE_ONLY"); on = !(e && e[0] == '0'); }
    return on && g_rbg_pace > 0 && g_rbg_in_match == 1;
}
