#include <time.h>                                      /* (2026-12-05) the start time, in this PC's own time */
/* tourney_screen.inc - (2026-12-05, owner) THE TOURNAMENT SCREEN, included by menu.cpp after the Ranked Room's screen
 * (it draws with the same hs_* helpers, the game's font and pictures).
 *
 * Opened by the main menu's side-panel item "Tournament" (the old Local Wireless: match_start.c tourney_button), by
 * Capture / F3 while this player is in a tournament, and by itself on the main menu when this player's set (or its next
 * game) is ready. The lobby runs the tournament (tools/net/tournament.py, lobby 2.6): double elimination, best of 3 (top 8
 * and the finals best of 5), 3 stocks, 7:00, items off, the 8 legal stages; the games count for the ranking.
 *
 * Four tabs (L / R):
 *   MY SET    the tournaments (A: look at one; the owner: Y creates one), sign up / check in, and this player's set: the
 *             stage strikes (game 1: 1-2-1 on the 5 starters), then the winner bans and the loser picks; the fighter (X);
 *             + ready. When both are ready the game goes from the main menu straight to the fight (net_tourney_start).
 *             Y: report a problem (lag, wrong stage or rules, cheating, other) to the organizer.
 *             (2026-12-06, lobby 2.9) a game cut by a disconnection or a desync: A play it again (both must), X dispute it
 *             (the organizer or a mod decides; nobody online or nobody in 5 min: the lobby's rule by the stocks and who
 *             cut it). A set with spectators waits up to a minute for them to be back on the main menu.
 *   BRACKET   the whole bracket as a tree: winners on top (red), losers below (blue), the grand final on the right; the
 *             sets being played pulse LIVE with their game and stage; lines join each set to the one its winner went to;
 *             this player's path is gold, X lights the path of a player of the set under the cursor. D-pad / stick:
 *             move between the sets; ZL / ZR (mouse wheel): zoom; mouse drag: pan; A: the set's games.
 *   PLAYERS   everyone with medal, rating and where they are (Winners, Losers, out and their place, champion).
 *   ORGANIZER (the organizer only) open the check-in, start, cancel; the sets waiting for a decision (disputes, problems,
 *             a held game, a cut game): give the game to one player, or play it again. Its mods (the organizer names
 *             them on the web page) see it as MOD while a set waits for them, with only the sets. */
static NetTourney g_ts;                                 /* (big: static) the lobby's last word */
enum { TT_SET = 0, TT_BRACKET, TT_PLAYERS, TT_ORG };
enum { TA_NONE = 0, TA_WITHDRAW, TA_START, TA_CANCEL, TA_DQ, TA_CHECKIN_OPEN };
static int g_tt_tab, g_tt_row, g_tt_stage_at, g_tt_pick_open, g_tt_pick_at, g_tt_prob_open, g_tt_prob_at, g_tt_dec = -1, g_tt_dec_at, g_tt_ask, g_tt_ask_arg;
static int g_tt_prow, g_tt_orow;                        /* the players' and the organizer's rows */
static char g_tt_fighter[24];                           /* the fighter chosen here (a k_hall_fighters id; "" none) */
static int g_tt_ctl_open;                               /* (2026-12-06, owner) the controls list (the Ranked Room's name tags: g_hs_ctl_*) */
static int g_tb_sel = -1, g_tb_detail, g_tb_hl = -1;    /* bracket: the set under the cursor (index in g_ts.sets), its games shown, the entrant whose path is lit (-1: this player) */
static float g_tb_cx, g_tb_cy, g_tb_zoom = 1.0f; static int g_tb_cam_ok, g_tb_free;      /* the camera (bracket units), the zoom; g_tb_free: moved by the mouse */
static volatile LONG g_tt_req, g_tt_create_busy, g_tt_create_done;      /* (g_tt_toggle: menu.cpp, F3 / Capture) */
static char g_tt_create_name[40];
static int g_tt_seen_set = -2, g_tt_seen_game = -1, g_tt_after_game;
static char g_tt_toast[160]; static double g_tt_toast_t;

static void tt_toast(const char *t) { snprintf(g_tt_toast, sizeof g_tt_toast, "%s", t); g_tt_toast_t = ImGui::GetTime(); }
static void tourney_screen_show(int on, const char *why) {
    if (on == (g_t_open != 0)) return;
    InterlockedExchange(&g_t_open, on ? 1 : 0);
    InterlockedExchange(&g_guard, 1);                    /* (closing: nothing reaches the game until every button is up) */
    if (!on) g_closed_at = g_frame;
    g_tt_pick_open = g_tt_prob_open = g_tt_ctl_open = 0; g_tt_dec = -1; g_tt_ask = TA_NONE; g_tb_detail = 0;
    if (on) { g_tt_tab = TT_SET; net_tourney_get(&g_ts); }
    if (on && !g_ts.focus && !(g_ts.set >= 0 || (g_ts.own_id && strcmp(g_ts.own_state, "done") && strcmp(g_ts.own_state, "cancelled"))))
        for (int i = 0; i < g_ts.nads && i < NET_ADS; i++) if (g_ts.ads[i].tid) { net_tourney_look(g_ts.ads[i].tid); break; }      /* (2026-12-08) on the banner's tournament: A signs up */
    printf("menu: tournament screen %s (%s)\n", on ? "opened" : "closed", why); fflush(stdout);
}
extern "C" int menu_tourney_open(void) {                /* any thread (match_start.c: the side panel's Tournament item): 1 = the screen opens */
    if (g_enabled <= 0) return 0;
    InterlockedIncrement(&g_tt_req);
    return 1;
}
static int tt_in(const NetTourney *t) {                 /* this player is in a tournament that is not over */
    return t->known && (t->set >= 0 || (t->own_id && strcmp(t->own_state, "done") && strcmp(t->own_state, "cancelled")));
}
extern "C" int match_start_on_main_menu(void);           /* match_start.c */
extern "C" int nnro_fighter_modules(void);               /* nnro.c: the fighters' script modules loaded now */

/* ---- small helpers */
static uint64_t tt_chara_value(const char *id) {       /* "mario" -> its ui_chara value (as net_hall_pick_set) */
    if (!strcmp(id, "ptrainer")) id = "pzenigame";      /* (2026-12-06) the select panel is no fighter (the match got Mario): the trainer who starts with Squirtle, as net_hall_pick_set */
    char nm[48]; snprintf(nm, sizeof nm, "ui_chara_%s", id);
    uint32_t crc = 0xffffffffu; size_t n = strlen(nm);
    for (size_t i = 0; i < n; i++) { crc ^= (uint8_t)nm[i]; for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1))); }
    return 0xc100000000000000ull | ((uint64_t)n << 32) | (uint32_t)~crc;
}
static int tt_fighter_of(uint64_t v) {                  /* the k_hall_fighters index of a ui_chara value, -1 unknown */
    if (!v) return -1;
    static uint64_t vals[HALL_FIGHTERS]; static int done;
    if (!done) { for (int i = 0; i < HALL_FIGHTERS; i++) vals[i] = tt_chara_value(k_hall_fighters[i].id); done = 1; }
    for (int i = 0; i < HALL_FIGHTERS; i++) if (vals[i] == v) return i;
    return -1;
}
static const char *tt_fighter_name(int i) { return i >= 0 && i < HALL_FIGHTERS ? k_hall_fighters[i].name : "?"; }
static int tt_rank(int rating) {                        /* the medal a rating is worth by itself (tools/net/ladder.py rank_of_rating) */
    if (rating <= 0) return NET_RANK_PLACEMENT;
    if (rating >= 2100) return NET_RANK_GRAN_MAESTRO;
    if (rating >= 1950) return NET_RANK_MAESTRO;
    int d = (rating - 1050) / 50; if (d < 0) d = 0; if (d > NET_RANK_LAST_DIV - NET_RANK_FIRST) d = NET_RANK_LAST_DIV - NET_RANK_FIRST;
    return NET_RANK_FIRST + d;
}
static const char *tt_ename(const NetTourney *t, int e) {
    if (e == -1) return "(bye)";
    if (e < 0 || e >= t->nent) return "To be decided";
    return t->ent[e].name;
}
static int tt_erating(const NetTourney *t, int e) { return e >= 0 && e < t->nent ? t->ent[e].rating : -1; }
static int tt_find_ent(const NetTourney *t, const char *name) { for (int i = 0; i < t->nent; i++) if (!strcmp(t->ent[i].name, name)) return i; return -1; }
static int tt_max_round(const NetTourney *t, char br) { int m = 0; for (int i = 0; i < t->nsets; i++) if (t->sets[i].br == br && t->sets[i].round > m) m = t->sets[i].round; return m; }
static void tt_round_name(const NetTourney *t, char br, int round, char *out, size_t n) {
    int last = tt_max_round(t, br);
    if (br == 'G') { snprintf(out, n, round > 1 ? "Grand Final (reset)" : "Grand Final"); return; }
    const char *side = br == 'L' ? "Losers" : "Winners";
    if (round == last) snprintf(out, n, "%s Final", side);
    else if (round == last - 1) snprintf(out, n, "%s Semis", side);
    else if (round == last - 2 && br == 'W') snprintf(out, n, "%s Quarters", side);
    else snprintf(out, n, "%s Round %d", side, round);
}
static const char *tt_ord(int n) {                      /* 1st, 2nd, 3rd, 4th, 5th... */
    static char b[4][12]; static int k; k = (k + 1) & 3;
    int t = n % 100, u = n % 10;
    snprintf(b[k], sizeof b[k], "%d%s", n, (t >= 11 && t <= 13) ? "th" : u == 1 ? "st" : u == 2 ? "nd" : u == 3 ? "rd" : "th");
    return b[k];
}
static int tt_is_org(const NetTourney *t) {             /* this player organizes the tournament looked at */
    for (int i = 0; i < t->n; i++) if (t->list[i].id == t->focus) return t->list[i].organizer;
    return 0;
}
static int tt_place_of(const NetTourney *t, int e) { for (int i = 0; i < t->nplaces; i++) if (t->places[i][1] == e) return t->places[i][0]; return 0; }
static int tt_live_of(const NetTourney *t, int e) { for (int i = 0; i < t->nsets; i++) if (t->sets[i].live && (t->sets[i].p[0] == e || t->sets[i].p[1] == e)) return i; return -1; }
static int tt_lost_once(const NetTourney *t, int e) {
    for (int i = 0; i < t->nsets; i++) { const NetTourneySet *s = &t->sets[i];
        if ((s->p[0] == e || s->p[1] == e) && s->winner >= 0 && s->winner != e && strcmp(s->state, "bye")) return 1; }
    return 0;
}
static const char *tt_status_of(const NetTourney *t, int e, ImU32 *col) {      /* where entrant e is now */
    static char b[48];
    if (e >= 0 && e < t->nent && t->ent[e].dq) { *col = IM_COL32(150, 150, 165, 255); return "Disqualified"; }
    int pl = tt_place_of(t, e);
    if (pl == 1) { *col = IM_COL32(255, 200, 60, 255); return "CHAMPION"; }
    if (pl) { *col = IM_COL32(170, 170, 190, 255); snprintf(b, sizeof b, "Out - %s place", tt_ord(pl)); return b; }
    if (!strcmp(t->tstate, "signup") || !strcmp(t->tstate, "checkin")) { *col = IM_COL32(120, 200, 255, 255); return "Signed up"; }
    int live = tt_live_of(t, e) >= 0;
    if (tt_lost_once(t, e)) { *col = IM_COL32(80, 160, 255, 255); return live ? "Losers - playing now" : "Losers bracket"; }
    *col = IM_COL32(255, 96, 96, 255); return live ? "Winners - playing now" : "Winners bracket";
}
static DWORD WINAPI tt_create_thread(LPVOID) {
    wchar_t out[40] = L"";
    int r = osk_run(L"New tournament", L"Its name (the players see it)", L"Weekly", 32, 1, 0, out);
    if (r == 1) WideCharToMultiByte(CP_UTF8, 0, out, -1, g_tt_create_name, sizeof g_tt_create_name, NULL, NULL);
    InterlockedExchange(&g_tt_create_done, r == 1 ? 1 : 2);
    InterlockedExchange(&g_tt_create_busy, 0);
    return 0;
}

/* ---- the bracket's layout: a column per round; winners above, losers below, the grand final at the right (bracket units) */
#define TB_CW 230.0f
#define TB_CH 58.0f
#define TB_GAP 70.0f
#define TB_ROWGAP 18.0f
typedef struct { float x, y; int shown; } TbPos;
static TbPos g_tb_pos[NET_T_SETS];
static float g_tb_wtop, g_tb_wbot, g_tb_ltop, g_tb_lbot, g_tb_right;
static int tb_shown(const NetTourneySet *s) {           /* not the byes, not a grand-final reset that is not needed */
    if (!strcmp(s->state, "skipped")) return 0;
    if (s->p[0] == -1 || s->p[1] == -1 || !strcmp(s->state, "bye")) return 0;
    return 1;
}
static void tb_layout(const NetTourney *t) {
    memset(g_tb_pos, 0, sizeof g_tb_pos);
    int wr = tt_max_round(t, 'W'), lr = tt_max_round(t, 'L');
    int most_w = 1, most_l = 1;
    for (int r = 1; r <= wr; r++) { int n = 0; for (int i = 0; i < t->nsets; i++) if (t->sets[i].br == 'W' && t->sets[i].round == r && tb_shown(&t->sets[i])) n++; if (n > most_w) most_w = n; }
    for (int r = 1; r <= lr; r++) { int n = 0; for (int i = 0; i < t->nsets; i++) if (t->sets[i].br == 'L' && t->sets[i].round == r && tb_shown(&t->sets[i])) n++; if (n > most_l) most_l = n; }
    float wh = most_w * (TB_CH + TB_ROWGAP), lh = most_l * (TB_CH + TB_ROWGAP);
    g_tb_wtop = 0; g_tb_wbot = wh; g_tb_ltop = wh + 110.0f; g_tb_lbot = g_tb_ltop + (lr ? lh : 0);
    for (int pass = 0; pass < 2; pass++) {
        char br = pass ? 'L' : 'W'; int rr = pass ? lr : wr; float top = pass ? g_tb_ltop : g_tb_wtop, h = pass ? lh : wh;
        for (int r = 1; r <= rr; r++) {
            int idx[NET_T_SETS], n = 0;
            for (int i = 0; i < t->nsets; i++) if (t->sets[i].br == br && t->sets[i].round == r && tb_shown(&t->sets[i])) idx[n++] = i;
            for (int j = 0; j < n; j++) {
                TbPos *p = &g_tb_pos[idx[j]];
                p->x = (r - 1) * (TB_CW + TB_GAP); p->y = top + (j + 0.5f) * h / n - TB_CH * 0.5f; p->shown = 1;
            }
        }
    }
    float gx = (wr > lr ? wr : lr) * (TB_CW + TB_GAP), wf = -1, lf = -1;
    for (int i = 0; i < t->nsets; i++) if (g_tb_pos[i].shown) {
        if (t->sets[i].br == 'W' && t->sets[i].round == wr) wf = g_tb_pos[i].y;
        if (t->sets[i].br == 'L' && t->sets[i].round == lr) lf = g_tb_pos[i].y;
    }
    float gy = wf >= 0 && lf >= 0 ? (wf + lf) * 0.5f : wf >= 0 ? wf : 0;
    g_tb_right = gx;
    for (int i = 0; i < t->nsets; i++) if (t->sets[i].br == 'G' && tb_shown(&t->sets[i])) {
        g_tb_pos[i].x = gx + (t->sets[i].round - 1) * (TB_CW + TB_GAP); g_tb_pos[i].y = gy; g_tb_pos[i].shown = 1;
        if (g_tb_pos[i].x > g_tb_right) g_tb_right = g_tb_pos[i].x;
    }
}
static int tb_next_of(const NetTourney *t, int i) {    /* the set the winner of set i went to (-1 none) */
    const NetTourneySet *s = &t->sets[i];
    if (s->winner < 0) return -1;
    int best = -1;
    for (int k = 0; k < t->nsets; k++) {
        const NetTourneySet *o = &t->sets[k];
        if (k == i || !g_tb_pos[k].shown || (o->p[0] != s->winner && o->p[1] != s->winner)) continue;
        int later = (o->br == s->br && o->round > s->round) || (o->br == 'G' && s->br != 'G');
        if (!later) continue;
        if (best < 0 || (t->sets[best].br != s->br && o->br == s->br) || (t->sets[best].br == o->br && o->round < t->sets[best].round)) best = k;
    }
    return best;
}
static int tb_has(const NetTourneySet *s, int e) { return e >= 0 && (s->p[0] == e || s->p[1] == e); }
/* (2026-12-05, lobby 2.7) watching a set from the bracket: Y on a LIVE set (again: stop) */
static int tt_watching(const NetTourney *t, const NetTourneySet *s) { return t->w_tid && t->w_tid == t->focus && t->w_set == s->id; }
static void tt_watch_toggle(const NetTourney *t, const NetTourneySet *s) {
    if (tt_watching(t, s)) { net_tourney_watch(t->focus, -1); tt_toast("You stopped watching this set."); printf("menu: tournament screen: stop watching set %d\n", s->id); fflush(stdout); return; }
    if (t->set >= 0) { tt_toast("You have a set to play: watch the others after it."); return; }
    if (tb_has(s, t->me)) { tt_toast("You play this set."); return; }
    if (!s->live) { tt_toast("Only a set being played (LIVE) can be watched."); return; }
    net_tourney_watch(t->focus, s->id);
    tt_toast("Watching: your game goes to their next game by itself.");
    printf("menu: tournament screen: watch set %d\n", s->id); fflush(stdout);
}
static void tb_move(const NetTourney *t, int dx, int dy) {      /* the cursor to the nearest set in that direction */
    if (g_tb_sel < 0 || g_tb_sel >= t->nsets || !g_tb_pos[g_tb_sel].shown) { for (int i = 0; i < t->nsets; i++) if (g_tb_pos[i].shown) { g_tb_sel = i; break; } return; }
    const TbPos *c = &g_tb_pos[g_tb_sel]; int best = -1; float bd = 1e30f;
    for (int i = 0; i < t->nsets; i++) {
        if (i == g_tb_sel || !g_tb_pos[i].shown) continue;
        float ddx = g_tb_pos[i].x - c->x, ddy = g_tb_pos[i].y - c->y;
        if (dx && (dx > 0 ? ddx <= 1 : ddx >= -1)) continue;
        if (dy && (dy > 0 ? ddy <= 1 : ddy >= -1)) continue;
        float d = dx ? fabsf(ddx) + fabsf(ddy) * 2.5f : fabsf(ddy) + fabsf(ddx) * 2.5f;
        if (d < bd) { bd = d; best = i; }
    }
    if (best >= 0) { g_tb_sel = best; g_tb_free = 0; }
}

/* (2026-12-06, owner: "in tournaments the players could not choose their controls") the name-tag profile, as in the Ranked
 * Room: the same list (hall_profiles), the same remembered choice per fighter (hall_controls.txt), the same net_hall_ctl()
 * that match_start.c puts on player 1's panel (each game's own controls go to the other in the handshake) */
static void tt_ctl_list(void) {
    hall_ctl_load();
    g_tt_ctl_open = 1; g_hs_ctl_at = 0;
    for (int i = 0; i < g_hs_ctl_n; i++) if (g_hs_ctl_idx[i] == net_hall_ctl()) g_hs_ctl_at = i + 1;
}
static void tt_ctl_for_fighter(const char *fighter) {   /* the fighter's remembered controls; none remembered: the list */
    char nm[64];
    hall_ctl_load();
    if (hall_ctl_saved(fighter, nm, sizeof nm)) {
        if (!nm[0]) { net_hall_ctl_set(-1, ""); return; }
        for (int i = 0; i < g_hs_ctl_n; i++) if (!strcmp(g_hs_ctl_names[i], nm)) { net_hall_ctl_set(g_hs_ctl_idx[i], nm); return; }
    }
    if (g_hs_ctl_n > 0) tt_ctl_list();                  /* (no name tag in the save: nothing to choose) */
}

/* ---------------------------------------------------------------- the keys */
static void tourney_screen_tick(uint64_t b, uint64_t down) {
    static int peek_n;
    if (g_t_open) net_tourney_get(&g_ts); else if ((++peek_n % 15) == 0) net_tourney_peek(&g_ts);
    NetTourney &t = g_ts;
    /* (2026-12-06, Fumino) the FighterManager's ready-go stays set after a local fight left from the pause menu: the screen
     * closed at once ("a fight began") on every Tournament press. A fight needs its fighters' script modules loaded too. */
    int fight = rbg_score_slot() >= 0 || (dm_fight_on() && nnro_fighter_modules() > 0);
    int asked = InterlockedExchange(&g_tt_req, 0) > 0, ask_now = InterlockedExchange(&g_t_open_ask, 0) != 0, toggle = 0;
    for (LONG k = InterlockedExchange(&g_tt_toggle, 0); k > 0; k--) toggle ^= 1;
    if (asked && !g_open) { if (g_hall_open) hall_screen_show(0, "the Tournament button"); tourney_screen_show(1, "the Tournament button"); down = 0; }
    if (ask_now && !g_open && !g_hall_open && !fight) { tourney_screen_show(1, "the start was cancelled"); down = 0; }
    if (toggle) { if (g_t_open) tourney_screen_show(0, "asked"); else if (!g_open && !g_hall_open && !fight) { tourney_screen_show(1, "asked"); down = 0; } }
    {   static int was_match;                           /* (a game just ended: the screen once the main menu is back) */
        int im = net_tourney_in_match();
        if (was_match && !im) g_tt_after_game = 1;
        was_match = im;
    }
    if (!g_t_open && !g_open && !g_hall_open && !fight && t.known && !rbn_hs_waiting() && !net_tourney_in_match() && match_start_on_main_menu()) {
        if (g_tt_after_game && (tt_in(&t) || t.w_tid)) { g_tt_after_game = 0; tourney_screen_show(1, "a tournament game is over: back on the main menu"); }
        else if (t.set >= 0 && (t.set != g_tt_seen_set || t.game != g_tt_seen_game)) tourney_screen_show(1, "this player's set (or its next game) is ready");
    }
    {   /* (test) SSBU_TOURNEY_TEST=<fighter>: this game plays its tournament by itself: signs up to the first one, strikes
         * / bans / picks the first stage left, readies with that fighter (the two-game test of the whole plumbing) */
        static const char *tst = getenv("SSBU_TOURNEY_TEST"); static ULONGLONG last;
        ULONGLONG now = GetTickCount64();
        if (tst && *tst && t.known && now - last > 1500 && !fight && !net_tourney_in_match()) {
            last = now;
            {   static const char *tc = getenv("SSBU_TOURNEY_TEST_COLOUR");      /* (test) a colour, as L / R in the grid would choose it (1..8) */
                if (tc && *tc && net_pick_colour() != atoi(tc) - 1) { net_pick_colour_set(atoi(tc) - 1); printf("tourney test: colour %d%c", atoi(tc), 10); } }
            if (!g_t_open && !g_open && match_start_on_main_menu() && !rbn_hs_waiting()) tourney_screen_show(1, "test");
            static const char *torg = getenv("SSBU_TOURNEY_TEST_ORG");      /* (=1: this game organizes: makes one, starts it with 2 players) */
            if (torg && torg[0] == '1' && !t.n && t.can_create && !t.pending) { net_tourney_create("Night Cup", 3, 5, 5, 2, 3, 10); printf("tourney test: creating one%c", 10); }
            else if (torg && torg[0] == '1' && t.focus && !strcmp(t.tstate, "signup") && t.nent >= 2 && t.me >= 0 && !t.pending) { net_tourney_simple(NET_T_START, t.focus); printf("tourney test: starting it%c", 10); }
            else if (!t.focus && t.n) { net_tourney_look(t.list[0].id); printf("tourney test: looking at %d%c", t.list[0].id, 10); }
            else if (t.focus && (!strcmp(t.tstate, "signup") || !strcmp(t.tstate, "checkin")) && t.me < 0 && !t.pending) { net_tourney_simple(NET_T_SIGNUP, t.focus); printf("tourney test: sign up%c", 10); }
            else if (t.set >= 0 && t.my_turn && (!strcmp(t.phase, "strike") || !strcmp(t.phase, "ban") || !strcmp(t.phase, "pick")) && !t.pending) {
                for (int i = 0; i < t.npool; i++) { int s_ = 0; for (int k = 0; k < t.nstruck; k++) if (!strcmp(t.pool[i], t.struck[k])) s_ = 1;
                    if (!s_) { net_tourney_stage(t.focus, t.set, t.pool[i]); printf("tourney test: %s %s%c", t.phase, t.pool[i], 10); break; } }
            } else if (t.set >= 0 && (!strcmp(t.phase, "chars") || !strcmp(t.phase, "go")) && !t.ready_me && !t.pending && (t.first != 2 || t.ready_them) && match_start_on_main_menu()) {
                snprintf(g_tt_fighter, sizeof g_tt_fighter, "%s", tst);
                net_tourney_ready(tt_chara_value(tst), t.first == 2); printf("tourney test: ready with %s (game %d, %d - %d)%c", tst, t.game, t.mine, t.theirs, 10);
            }
            fflush(stdout);
        }
    }
    if (g_t_open && (g_open || fight || g_hall_open)) tourney_screen_show(0, g_open ? "F1 opened" : fight ? "a fight began" : "the Ranked Room opened");
    if (t.w_tid && t.set < 0) net_tourney_watch_ready(!fight && !g_open && !g_hall_open && !rbn_hs_waiting() && !net_tourney_in_match() && !nnhid_pilot_on() && match_start_on_main_menu());   /* (lobby 2.9) */
    if (t.w_tid && (t.w_go || t.w_on) && t.set < 0 && !fight && !g_open && !g_hall_open && !rbn_hs_waiting() && !net_tourney_in_match() && match_start_on_main_menu()) {      /* (lobby 2.7) the watched set's game starts: off to watch it */
        if (net_tourney_watch_start()) { if (g_t_open) tourney_screen_show(0, "the watched set's game starts: off to watch it"); return; }
    }
    if (!g_t_open) return;
    if (t.set >= 0) { g_tt_seen_set = t.set; g_tt_seen_game = t.game; }
    if (t.set >= 0 && t.go && !net_tourney_in_match()) {      /* both ready: the fight */
        if (rbn_hs_waiting()) { tourney_screen_show(0, "both ready: the game finds the rival now"); return; }
        if (net_tourney_start()) { tourney_screen_show(0, "both ready: off to the fight"); return; }
    }
    if (InterlockedExchange(&g_tt_create_done, 0) == 1 && g_tt_create_name[0]) {
        net_tourney_create(g_tt_create_name, 3, 5, 5, 2, 3, 5);      /* (2026-12-05, owner: 5 min to show up; the first set 15: the lobby's rule) */
        printf("menu: tournament screen: creating \"%s\" (best of 3, top 8 and finals best of 5, 3 stocks, 2 bans, no-show 10 min)\n", g_tt_create_name); fflush(stdout);
        tt_toast("Creating the tournament...");
    }
    int org = t.focus && tt_is_org(&t), tabs = org || (t.focus && t.nflags) ? 4 : 3;      /* (lobby 2.9: a mod sees the tab while a set waits for it) */
    if (g_tt_tab >= tabs) g_tt_tab = TT_SET;
    /* ---- the questions first */
    if (g_tt_ask) {
        if (down & BIT(B_A)) {
            switch (g_tt_ask) {
            case TA_WITHDRAW: net_tourney_simple(NET_T_WITHDRAW, t.focus); break;
            case TA_START: net_tourney_simple(NET_T_START, t.focus); break;
            case TA_CANCEL: net_tourney_simple(NET_T_CANCEL, t.focus); break;
            case TA_DQ: net_tourney_dq(t.focus, g_tt_ask_arg); break;
            case TA_CHECKIN_OPEN: net_tourney_simple(NET_T_OPEN_CHECKIN, t.focus); break;
            }
            printf("menu: tournament screen: confirmed %d (%d)\n", g_tt_ask, g_tt_ask_arg); fflush(stdout);
            g_tt_ask = TA_NONE;
        } else if (down & BIT(B_B)) g_tt_ask = TA_NONE;
        return;
    }
    if (g_tt_ctl_open) {                                /* (2026-12-06) the controls list: row 0 = the default controls */
        int rows_ = g_hs_ctl_n + 1;
        if (down & BIT(B_UP)) g_hs_ctl_at = (g_hs_ctl_at + rows_ - 1) % rows_;
        if (down & BIT(B_DOWN)) g_hs_ctl_at = (g_hs_ctl_at + 1) % rows_;
        if (down & BIT(B_A)) {
            if (g_hs_ctl_at == 0) { net_hall_ctl_set(-1, ""); if (g_tt_fighter[0]) hall_ctl_save(g_tt_fighter, ""); }
            else { net_hall_ctl_set(g_hs_ctl_idx[g_hs_ctl_at - 1], g_hs_ctl_names[g_hs_ctl_at - 1]); if (g_tt_fighter[0]) hall_ctl_save(g_tt_fighter, g_hs_ctl_names[g_hs_ctl_at - 1]); }
            printf("menu: tournament screen: controls %s for %s\n", g_hs_ctl_at ? g_hs_ctl_names[g_hs_ctl_at - 1] : "(default)", g_tt_fighter[0] ? g_tt_fighter : "(no fighter yet)"); fflush(stdout);
            g_tt_ctl_open = 0;
        } else if (down & (BIT(B_B) | BIT(B_ZL))) g_tt_ctl_open = 0;
        return;
    }
    if (g_tt_pick_open) {                               /* the fighter grid */
        int rows_ = (HALL_FIGHTERS + HALL_PICK_COLS - 1) / HALL_PICK_COLS, r = g_tt_pick_at / HALL_PICK_COLS, c = g_tt_pick_at % HALL_PICK_COLS;
        if (down & BIT(B_LEFT)) c = (c + HALL_PICK_COLS - 1) % HALL_PICK_COLS;
        if (down & BIT(B_RIGHT)) c = (c + 1) % HALL_PICK_COLS;
        if (down & BIT(B_UP)) r = (r + rows_ - 1) % rows_;
        if (down & BIT(B_DOWN)) r = (r + 1) % rows_;
        g_tt_pick_at = r * HALL_PICK_COLS + c; if (g_tt_pick_at >= HALL_FIGHTERS) g_tt_pick_at = HALL_FIGHTERS - 1;
        if (down & (BIT(B_L) | BIT(B_R))) {             /* (2026-12-05, owner) L / R: the fighter's colour */
            int pc = net_pick_colour(); if (pc < 0) pc = 0;
            net_pick_colour_set((pc + ((down & BIT(B_R)) ? 1 : 7)) & 7); printf("menu: tournament screen: colour %d\n", net_pick_colour() + 1); fflush(stdout);
        }
        if (down & BIT(B_A)) {
            snprintf(g_tt_fighter, sizeof g_tt_fighter, "%s", k_hall_fighters[g_tt_pick_at].id);
            net_hall_pick_set(g_tt_fighter);            /* (the Ranked Room remembers it too) */
            printf("menu: tournament screen: fighter %s\n", g_tt_fighter); fflush(stdout);
            g_tt_pick_open = 0;
            tt_ctl_for_fighter(g_tt_fighter);           /* (2026-12-06) its remembered controls, or the list */
            if (t.set >= 0 && t.ready_me) net_tourney_ready(tt_chara_value(g_tt_fighter), t.first == 2);      /* (ready already: with the new one) */
        } else if (down & (BIT(B_B) | BIT(B_X))) g_tt_pick_open = 0;
        return;
    }
    if (g_tt_prob_open) {                               /* report a problem */
        if (down & BIT(B_UP)) g_tt_prob_at = (g_tt_prob_at + 3) % 4;
        if (down & BIT(B_DOWN)) g_tt_prob_at = (g_tt_prob_at + 1) % 4;
        if (down & BIT(B_A)) { net_tourney_problem(g_tt_prob_at); g_tt_prob_open = 0; tt_toast("Sent: the organizer sees it. Keep playing unless they pause the set."); }
        else if (down & (BIT(B_B) | BIT(B_Y))) g_tt_prob_open = 0;
        return;
    }
    if (g_tt_dec >= 0) {                                /* the organizer's decision on a flagged set */
        if (g_tt_dec >= t.nflags) { g_tt_dec = -1; return; }
        if (down & BIT(B_UP)) g_tt_dec_at = (g_tt_dec_at + 4) % 5;
        if (down & BIT(B_DOWN)) g_tt_dec_at = (g_tt_dec_at + 1) % 5;
        if (down & BIT(B_A)) {
            const NetTourneyFlag *fl = &t.flags[g_tt_dec];
            if (g_tt_dec_at <= 1) net_tourney_decide(fl->tid, fl->set, g_tt_dec_at);
            else if (g_tt_dec_at == 2) net_tourney_decide(fl->tid, fl->set, -1);
            else if (g_tt_dec_at == 3) net_tourney_hold(fl->tid, fl->set);
            if (g_tt_dec_at <= 3) printf("menu: tournament screen: organizer: set %d: choice %d\n", fl->set, g_tt_dec_at);
            fflush(stdout);
            g_tt_dec = -1;
        } else if (down & BIT(B_B)) g_tt_dec = -1;
        return;
    }
    if (g_tb_detail) {
        if ((down & BIT(B_Y)) && g_tb_sel >= 0 && g_tb_sel < t.nsets) tt_watch_toggle(&t, &t.sets[g_tb_sel]);      /* (lobby 2.7) */
        if (down & (BIT(B_A) | BIT(B_B))) g_tb_detail = 0;
        return;
    }
    if (down & BIT(B_L)) g_tt_tab = (g_tt_tab + tabs - 1) % tabs;
    if (down & BIT(B_R)) g_tt_tab = (g_tt_tab + 1) % tabs;
    if (down & (BIT(B_MINUS))) { tourney_screen_show(0, "-"); return; }
    if (g_tt_tab == TT_SET) {
        if (!t.focus) {                                  /* the list */
            if (t.n) {
                if (down & BIT(B_UP)) g_tt_row = (g_tt_row + t.n - 1) % t.n;
                if (down & BIT(B_DOWN)) g_tt_row = (g_tt_row + 1) % t.n;
                if (g_tt_row >= t.n) g_tt_row = t.n - 1;
                if (down & BIT(B_A)) { net_tourney_look(t.list[g_tt_row].id); g_tb_cam_ok = 0; g_tb_sel = -1; g_tb_hl = -1; }
            }
            if ((down & BIT(B_Y)) && t.can_create && !g_tt_create_busy) {
                InterlockedExchange(&g_tt_create_busy, 1);
                HANDLE th = CreateThread(NULL, 0, tt_create_thread, NULL, 0, NULL); if (th) CloseHandle(th); else InterlockedExchange(&g_tt_create_busy, 0);
            }
            if (down & BIT(B_B)) tourney_screen_show(0, "B");
            return;
        }
        if (down & BIT(B_ZL)) { tt_ctl_list(); if (!g_hs_ctl_n) tt_toast("No name tags in your save: make one in Smash's Options > Controls."); return; }      /* (2026-12-06) */
        int pre = !strcmp(t.tstate, "signup") || !strcmp(t.tstate, "checkin");
        if (pre) {
            if ((down & BIT(B_A)) && t.me < 0) { net_tourney_simple(NET_T_SIGNUP, t.focus); printf("menu: tournament screen: sign up\n"); fflush(stdout); }
            else if ((down & BIT(B_A)) && !strcmp(t.tstate, "checkin") && !t.own_in) { net_tourney_simple(NET_T_CHECKIN, t.focus); printf("menu: tournament screen: check in\n"); fflush(stdout); }
            if ((down & BIT(B_Y)) && t.me >= 0) g_tt_ask = TA_WITHDRAW;
        }
        if (t.set >= 0) {
            if (!strcmp(t.phase, "cut")) {              /* (2026-12-06, lobby 2.9) a cut game: A play again, X dispute */
                if ((down & BIT(B_A)) && t.cut_cmine != 1 && !t.pending) { net_tourney_cut(t.focus, 1); printf("menu: tournament screen: the cut game: play again\n"); fflush(stdout); }
                if ((down & BIT(B_X)) && t.cut_cmine != 2 && !t.pending) { net_tourney_cut(t.focus, 2); printf("menu: tournament screen: the cut game: dispute\n"); fflush(stdout); }
                if (down & BIT(B_Y)) { g_tt_prob_open = 1; g_tt_prob_at = 0; }
                if (down & BIT(B_B)) tourney_screen_show(0, "B");
                return;
            }
            int stagey = !strcmp(t.phase, "strike") || !strcmp(t.phase, "ban") || !strcmp(t.phase, "pick");
            if (stagey && t.my_turn && t.npool) {
                int free_[NET_T_STAGES], nf = 0;
                for (int i = 0; i < t.npool; i++) { int s_ = 0; for (int k = 0; k < t.nstruck; k++) if (!strcmp(t.pool[i], t.struck[k])) s_ = 1; if (!s_) free_[nf++] = i; }
                int at = 0; for (int k = 0; k < nf; k++) if (free_[k] == g_tt_stage_at) at = k;
                if (nf) {
                    if (down & (BIT(B_LEFT) | BIT(B_UP))) at = (at + nf - 1) % nf;
                    if (down & (BIT(B_RIGHT) | BIT(B_DOWN))) at = (at + 1) % nf;
                    g_tt_stage_at = free_[at];
                    if (down & BIT(B_A)) { net_tourney_stage(t.focus, t.set, t.pool[g_tt_stage_at]); printf("menu: tournament screen: %s %s\n", t.phase, t.pool[g_tt_stage_at]); fflush(stdout); }
                }
            }
            int chars = !strcmp(t.phase, "chars") || !strcmp(t.phase, "go");
            if (!g_tt_fighter[0] && net_hall_pick()[0]) snprintf(g_tt_fighter, sizeof g_tt_fighter, "%s", net_hall_pick());
            if (down & BIT(B_X)) { g_tt_pick_open = 1; for (int i = 0; g_tt_fighter[0] && i < HALL_FIGHTERS; i++) if (!strcmp(k_hall_fighters[i].id, g_tt_fighter)) g_tt_pick_at = i; }
            if ((down & BIT(B_PLUS)) && chars) {
                if (!g_tt_fighter[0]) g_tt_pick_open = 1;
                else if (t.ready_me) { net_tourney_unready(); printf("menu: tournament screen: not ready\n"); fflush(stdout); }
                else if (t.first == 2 && !t.ready_them) { char m[120]; snprintf(m, sizeof m, "%s won the last game: they choose their fighter first.", t.opp); tt_toast(m); }
                else if (!match_start_on_main_menu() && !rbn_hs_waiting()) tt_toast("Go back to the main menu first: the game starts from there.");
                else { net_tourney_ready(tt_chara_value(g_tt_fighter), t.first == 2); printf("menu: tournament screen: ready with %s\n", g_tt_fighter); fflush(stdout); }
            }
            if (down & BIT(B_Y)) { g_tt_prob_open = 1; g_tt_prob_at = 0; }
            if (down & BIT(B_B)) {
                if (t.ready_me && chars) { net_tourney_unready(); printf("menu: tournament screen: B: not ready\n"); fflush(stdout); }
                else tourney_screen_show(0, "B");
            }
            return;
        }
        if (down & BIT(B_B)) { if (tt_in(&t) && t.own_id == t.focus) tourney_screen_show(0, "B"); else net_tourney_look(0); }
        return;
    }
    if (g_tt_tab == TT_BRACKET) {
        if (!t.focus || !t.nsets) { if (down & BIT(B_B)) g_tt_tab = TT_SET; return; }
        tb_layout(&t);
        static ULONGLONG rep_t; static uint64_t held_dir;
        uint64_t dirs = b & (BIT(B_LEFT) | BIT(B_RIGHT) | BIT(B_UP) | BIT(B_DOWN));
        ULONGLONG now = GetTickCount64(); int step = 0;
        if (down & dirs) { step = 1; rep_t = now + 380; held_dir = dirs; }
        else if (dirs && dirs == held_dir && now >= rep_t) { step = 1; rep_t = now + 120; }
        if (step) {
            if (dirs & BIT(B_LEFT)) tb_move(&t, -1, 0); else if (dirs & BIT(B_RIGHT)) tb_move(&t, 1, 0);
            else if (dirs & BIT(B_UP)) tb_move(&t, 0, -1); else if (dirs & BIT(B_DOWN)) tb_move(&t, 0, 1);
        }
        if (b & BIT(B_ZL)) g_tb_zoom *= 0.97f;
        if (b & BIT(B_ZR)) g_tb_zoom *= 1.03f;
        if (g_tb_zoom < 0.35f) g_tb_zoom = 0.35f; if (g_tb_zoom > 1.8f) g_tb_zoom = 1.8f;
        if ((down & BIT(B_A)) && g_tb_sel >= 0) g_tb_detail = 1;
        if ((down & BIT(B_Y)) && g_tb_sel >= 0 && g_tb_sel < t.nsets) tt_watch_toggle(&t, &t.sets[g_tb_sel]);      /* (lobby 2.7) */
        if ((down & BIT(B_X)) && g_tb_sel >= 0) {       /* light: the set's first player, its second, this player again */
            const NetTourneySet *s = &t.sets[g_tb_sel];
            g_tb_hl = g_tb_hl == s->p[0] && s->p[1] >= 0 ? s->p[1] : g_tb_hl == s->p[1] && g_tb_hl >= 0 ? -1 : s->p[0] >= 0 ? s->p[0] : -1;
        }
        if (down & BIT(B_B)) g_tt_tab = TT_SET;
        return;
    }
    if (g_tt_tab == TT_PLAYERS) {
        int n = t.nent;
        if (n) {
            if (down & BIT(B_UP)) g_tt_prow = (g_tt_prow + n - 1) % n;
            if (down & BIT(B_DOWN)) g_tt_prow = (g_tt_prow + 1) % n;
            if (g_tt_prow >= n) g_tt_prow = n - 1;
            if ((down & BIT(B_A)) && t.nsets) { g_tb_hl = g_tt_prow; g_tt_tab = TT_BRACKET; int ls = tt_live_of(&t, g_tt_prow); if (ls >= 0) g_tb_sel = ls; g_tb_free = 0; }
            if ((down & BIT(B_Y)) && org && strcmp(t.tstate, "done") && strcmp(t.tstate, "cancelled")) { g_tt_ask = TA_DQ; g_tt_ask_arg = g_tt_prow; }
        }
        if (down & BIT(B_B)) g_tt_tab = TT_SET;
        return;
    }
    if (g_tt_tab == TT_ORG) {                           /* rows: the actions, then the flagged sets */
        int nact = org ? 3 : 0, rows_ = nact + t.nflags; if (rows_ < 1) rows_ = 1;      /* (a mod: only the sets) */
        if (down & BIT(B_UP)) g_tt_orow = (g_tt_orow + rows_ - 1) % rows_;
        if (down & BIT(B_DOWN)) g_tt_orow = (g_tt_orow + 1) % rows_;
        if (g_tt_orow >= rows_) g_tt_orow = rows_ - 1;
        if (down & BIT(B_A)) {
            int pre = !strcmp(t.tstate, "signup") || !strcmp(t.tstate, "checkin");
            if (!org) { if (g_tt_orow < t.nflags) { g_tt_dec = g_tt_orow; g_tt_dec_at = 2; } }
            else if (g_tt_orow == 0 && !strcmp(t.tstate, "signup")) g_tt_ask = TA_CHECKIN_OPEN;
            else if (g_tt_orow == 1 && pre) g_tt_ask = TA_START;
            else if (g_tt_orow == 2 && strcmp(t.tstate, "done") && strcmp(t.tstate, "cancelled")) g_tt_ask = TA_CANCEL;
            else if (g_tt_orow >= nact) { g_tt_dec = g_tt_orow - nact; g_tt_dec_at = 2; }
        }
        if (down & BIT(B_B)) g_tt_tab = TT_SET;
    }
}

/* ---------------------------------------------------------------- the drawing */
static void tt_card_bg(ImDrawList *dl, ImVec2 a, ImVec2 b, float k, ImU32 top, ImU32 bot, ImU32 edge, float th) {
    hs_slant(dl, a, b, k, top, bot); hs_slant_edge(dl, a, b, k, edge, th);
}
static void tt_box(ImDrawList *dl, ImFont *f, float W, float H, const char *title, ImU32 accent_) {      /* a question box's frame */
    ImVec2 p0(W * 0.24f, H * 0.33f), p1(W * 0.76f, H * 0.67f);
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 160));
    hs_slant(dl, p0, p1, H * 0.035f, IM_COL32(28, 30, 72, 252), IM_COL32(10, 10, 28, 252));
    hs_slant(dl, p0, ImVec2(p1.x, p0.y + H * 0.008f), H * 0.001f, accent_, accent_);
    hs_slant_edge(dl, p0, p1, H * 0.035f, hs_alpha(accent_, 0.7f + 0.3f * hs_pulse(4)), H * 0.004f);
    char cut[160]; float qs = H * 0.032f; hs_fit(cut, sizeof cut, f, qs, (p1.x - p0.x) * 0.9f, title);
    hs_text(dl, f, qs, ImVec2((W - hs_w(f, qs, cut)) * 0.5f, p0.y + H * 0.035f), IM_COL32(255, 205, 60, 255), cut);
}
static void tt_draw_set_card(ImDrawList *dl, ImFont *f, const NetTourney *t, int i, ImVec2 a, float z, int sel, int hl, int me) {
    const NetTourneySet *s = &t->sets[i];
    float w = TB_CW * z, h = TB_CH * z, k = h * 0.25f;
    ImVec2 b(a.x + w, a.y + h);
    int done = s->winner >= 0, live = s->live;
    ImU32 edge = sel ? hs_alpha(IM_COL32(255, 255, 255, 255), 0.75f + 0.25f * hs_pulse(6)) : hl ? IM_COL32(255, 196, 60, 255) : me ? IM_COL32(255, 196, 60, 160) : s->flag ? IM_COL32(255, 170, 40, 220) : IM_COL32(110, 120, 190, 160);
    ImU32 top = s->br == 'L' ? IM_COL32(26, 48, 96, 245) : s->br == 'G' ? IM_COL32(80, 60, 20, 245) : IM_COL32(70, 26, 40, 245);
    tt_card_bg(dl, a, b, k, top, IM_COL32(12, 12, 26, 245), edge, sel ? z * 3.5f : hl || me ? z * 2.6f : z * 1.3f);
    if (live) { float g = hs_pulse(5); dl->AddRect(ImVec2(a.x - z * 4, a.y - z * 4), ImVec2(b.x + z * 4, b.y + z * 4), hs_alpha(IM_COL32(255, 70, 70, 255), 0.25f + 0.5f * g), z * 4, 0, z * 2.0f); }
    float fs = h * 0.34f, es = h * 0.36f;
    for (int r = 0; r < 2; r++) {
        int e = s->p[r];
        float y = a.y + h * (r ? 0.52f : 0.06f), x = a.x + k * 0.9f;
        int won = done && e >= 0 && s->winner == e, lost = done && e >= 0 && s->winner != e;
        ImU32 col = lost ? IM_COL32(140, 140, 160, 255) : won ? IM_COL32(255, 255, 255, 255) : e >= 0 ? IM_COL32(225, 228, 245, 255) : IM_COL32(120, 125, 150, 255);
        if (e >= 0 && fs > 7.0f) { draw_emblem(dl, ImVec2(x + es * 0.42f, y + fs * 0.62f), es, tt_rank(tt_erating(t, e)), lost ? 0.45f : 1.0f); x += es * 0.95f; }
        char cut[64]; hs_fit(cut, sizeof cut, f, fs, w * 0.62f, tt_ename(t, e));
        if (fs > 5.0f) dl->AddText(f, fs, ImVec2(x, y + h * 0.02f), (hl && e == g_tb_hl) ? IM_COL32(255, 210, 90, 255) : col, cut);
        if ((done || live || !strcmp(s->state, "playing")) && fs > 5.0f) {
            char sc[8]; snprintf(sc, sizeof sc, "%d", s->score[r]);
            dl->AddText(f, fs * 1.1f, ImVec2(b.x - k - hs_w(f, fs * 1.1f, sc) - h * 0.1f, y), won ? IM_COL32(255, 200, 60, 255) : col, sc);
        }
    }
    dl->AddLine(ImVec2(a.x + k * 0.5f, a.y + h * 0.5f), ImVec2(b.x - k * 0.5f, a.y + h * 0.5f), IM_COL32(255, 255, 255, 30), 1.0f);
    if (live && fs > 6.0f) {                            /* LIVE, its game and stage */
        char lt[64]; snprintf(lt, sizeof lt, "LIVE  G%d%s%s", s->live_game, s->live_stage[0] ? "  " : "", s->live_stage[0] ? net_tourney_stage_name(s->live_stage) : "");
        float ls = fs * 0.8f, lw = hs_w(f, ls, lt) + ls;
        ImVec2 l0(b.x - lw, a.y - ls * 1.35f), l1(b.x, a.y - ls * 0.1f);
        dl->AddRectFilled(l0, l1, hs_alpha(IM_COL32(220, 40, 50, 255), 0.75f + 0.25f * hs_pulse(5)), ls * 0.3f);
        dl->AddText(f, ls, ImVec2(l0.x + ls * 0.5f, l0.y + ls * 0.12f), IM_COL32(255, 255, 255, 255), lt);
    } else if (s->flag && fs > 6.0f) {
        float ls = fs * 0.8f; const char *lt = "REVIEW"; float lw = hs_w(f, ls, lt) + ls;
        ImVec2 l0(b.x - lw, a.y - ls * 1.35f), l1(b.x, a.y - ls * 0.1f);
        dl->AddRectFilled(l0, l1, IM_COL32(230, 150, 30, 235), ls * 0.3f);
        dl->AddText(f, ls, ImVec2(l0.x + ls * 0.5f, l0.y + ls * 0.12f), IM_COL32(20, 10, 0, 255), lt);
    }
    if (s->bo && fs > 6.0f) { char bo[12]; snprintf(bo, sizeof bo, "BO%d", s->bo); float bs = fs * 0.62f; dl->AddText(f, bs, ImVec2(a.x + k * 0.6f, b.y + bs * 0.15f), IM_COL32(150, 155, 190, 200), bo); }
}
static void tt_draw_bracket(ImDrawList *dl, ImFont *f, ImFont *F, const NetTourney *t, float W, float H, ImVec2 v0, ImVec2 v1) {
    tb_layout(t);
    int mine = t->me;
    int hl = g_tb_hl >= 0 ? g_tb_hl : mine;
    if (g_tb_sel < 0 || g_tb_sel >= t->nsets || !g_tb_pos[g_tb_sel].shown) {      /* start: this player's set, else the first live one, else the first */
        g_tb_sel = -1;
        if (t->set >= 0 && t->set < t->nsets && g_tb_pos[t->set].shown) g_tb_sel = t->set;
        for (int i = 0; g_tb_sel < 0 && i < t->nsets; i++) if (g_tb_pos[i].shown && t->sets[i].live) g_tb_sel = i;
        for (int i = 0; g_tb_sel < 0 && i < t->nsets; i++) if (g_tb_pos[i].shown) g_tb_sel = i;
    }
    ImGuiIO &io = ImGui::GetIO();
    float z = g_tb_zoom * H / 900.0f;
    ImVec2 mid((v0.x + v1.x) * 0.5f, (v0.y + v1.y) * 0.5f);
    {   /* the mouse: the wheel zooms, a drag pans */
        int in_view = io.MousePos.x >= v0.x && io.MousePos.x <= v1.x && io.MousePos.y >= v0.y && io.MousePos.y <= v1.y;
        if (in_view && io.MouseWheel != 0.0f) { g_tb_zoom *= io.MouseWheel > 0 ? 1.12f : 1 / 1.12f; if (g_tb_zoom < 0.35f) g_tb_zoom = 0.35f; if (g_tb_zoom > 1.8f) g_tb_zoom = 1.8f; }
        if (in_view && io.MouseDown[0] && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) { g_tb_cx -= io.MouseDelta.x / z; g_tb_cy -= io.MouseDelta.y / z; g_tb_free = 1; }
        if (in_view && io.MouseClicked[0]) {           /* a click on a set: it is the cursor's */
            for (int i = 0; i < t->nsets; i++) if (g_tb_pos[i].shown) {
                ImVec2 a(mid.x + (g_tb_pos[i].x - g_tb_cx) * z, mid.y + (g_tb_pos[i].y - g_tb_cy) * z);
                if (io.MousePos.x >= a.x && io.MousePos.x <= a.x + TB_CW * z && io.MousePos.y >= a.y && io.MousePos.y <= a.y + TB_CH * z) g_tb_sel = i;
            }
        }
    }
    if (g_tb_sel >= 0 && !g_tb_free) {                  /* the camera follows the cursor */
        float tx = g_tb_pos[g_tb_sel].x + TB_CW * 0.5f, ty = g_tb_pos[g_tb_sel].y + TB_CH * 0.5f;
        if (!g_tb_cam_ok) { g_tb_cx = tx; g_tb_cy = ty; g_tb_cam_ok = 1; }
        g_tb_cx += (tx - g_tb_cx) * 0.18f; g_tb_cy += (ty - g_tb_cy) * 0.18f;
    }
    dl->PushClipRect(v0, v1, true);
    #define TBX(vx) (mid.x + ((vx) - g_tb_cx) * z)
    #define TBY(vy) (mid.y + ((vy) - g_tb_cy) * z)
    {   /* the bands: WINNERS / LOSERS */
        float wy0 = TBY(g_tb_wtop - 70), wy1 = TBY(g_tb_wbot + 20), ly0 = TBY(g_tb_ltop - 70), ly1 = TBY(g_tb_lbot + 20);
        dl->AddRectFilledMultiColor(ImVec2(v0.x, wy0), ImVec2(v1.x, wy1), IM_COL32(120, 20, 30, 60), IM_COL32(120, 20, 30, 10), IM_COL32(120, 20, 30, 10), IM_COL32(120, 20, 30, 60));
        if (g_tb_lbot > g_tb_ltop) dl->AddRectFilledMultiColor(ImVec2(v0.x, ly0), ImVec2(v1.x, ly1), IM_COL32(20, 60, 140, 60), IM_COL32(20, 60, 140, 10), IM_COL32(20, 60, 140, 10), IM_COL32(20, 60, 140, 60));
        float bs = 34.0f * z;
        if (bs > 8) {
            hs_text_outline(dl, F, bs, ImVec2(TBX(-20) - hs_w(F, bs, "WINNERS") - bs * 0.4f > v0.x + 8 ? TBX(-20) - hs_w(F, bs, "WINNERS") - bs * 0.4f : v0.x + 8, wy0 + bs * 0.2f), IM_COL32(255, 120, 120, 255), IM_COL32(90, 0, 10, 255), "WINNERS");
            if (g_tb_lbot > g_tb_ltop) hs_text_outline(dl, F, bs, ImVec2(TBX(-20) - hs_w(F, bs, "LOSERS") - bs * 0.4f > v0.x + 8 ? TBX(-20) - hs_w(F, bs, "LOSERS") - bs * 0.4f : v0.x + 8, ly0 + bs * 0.2f), IM_COL32(130, 180, 255, 255), IM_COL32(0, 20, 80, 255), "LOSERS");
        }
    }
    {   /* the rounds' names over their columns */
        int wr = tt_max_round(t, 'W'), lr = tt_max_round(t, 'L'); float rs = 15.0f * z; char rn[48];
        if (rs > 6) {
            for (int r = 1; r <= wr; r++) { tt_round_name(t, 'W', r, rn, sizeof rn); dl->AddText(f, rs, ImVec2(TBX((r - 1) * (TB_CW + TB_GAP)), TBY(g_tb_wtop - 40)), IM_COL32(255, 190, 190, 230), rn); }
            for (int r = 1; r <= lr; r++) { tt_round_name(t, 'L', r, rn, sizeof rn); dl->AddText(f, rs, ImVec2(TBX((r - 1) * (TB_CW + TB_GAP)), TBY(g_tb_ltop - 40)), IM_COL32(190, 215, 255, 230), rn); }
            for (int i = 0; i < t->nsets; i++) if (t->sets[i].br == 'G' && g_tb_pos[i].shown) { tt_round_name(t, 'G', t->sets[i].round, rn, sizeof rn); dl->AddText(f, rs * 1.15f, ImVec2(TBX(g_tb_pos[i].x), TBY(g_tb_pos[i].y - 48)), IM_COL32(255, 215, 120, 255), rn); }
        }
    }
    /* the lines: each set to the one its winner went to (lit: the path of the lit player) */
    for (int i = 0; i < t->nsets; i++) {
        if (!g_tb_pos[i].shown) continue;
        int n = tb_next_of(t, i); if (n < 0) continue;
        const NetTourneySet *s = &t->sets[i];
        int lit = hl >= 0 && s->winner == hl;
        ImU32 c = lit ? IM_COL32(255, 196, 60, 255) : IM_COL32(150, 160, 210, 110);
        float x0_ = TBX(g_tb_pos[i].x + TB_CW), y0_ = TBY(g_tb_pos[i].y + TB_CH * 0.5f), x1_ = TBX(g_tb_pos[n].x), y1_ = TBY(g_tb_pos[n].y + TB_CH * 0.5f);
        float xm = x0_ + (x1_ - x0_) * 0.5f; if (x1_ < x0_) xm = x0_ + TB_GAP * z * 0.5f;
        ImVec2 pts[4] = {ImVec2(x0_, y0_), ImVec2(xm, y0_), ImVec2(xm, y1_), ImVec2(x1_, y1_)};
        dl->AddPolyline(pts, 4, c, 0, lit ? z * 3.2f : z * 1.6f);
    }
    for (int i = 0; i < t->nsets; i++) {
        if (!g_tb_pos[i].shown) continue;
        ImVec2 a(TBX(g_tb_pos[i].x), TBY(g_tb_pos[i].y));
        if (a.x > v1.x + 10 || a.y > v1.y + 10 || a.x + TB_CW * z < v0.x - 10 || a.y + TB_CH * z < v0.y - 10) continue;
        const NetTourneySet *s = &t->sets[i];
        tt_draw_set_card(dl, f, t, i, a, z, i == g_tb_sel, hl >= 0 && tb_has(s, hl), mine >= 0 && tb_has(s, mine));
    }
    #undef TBX
    #undef TBY
    dl->PopClipRect();
    {   /* the corner: who is lit, the keys */
        char tt_[120]; ImU32 sc; const char *st = hl >= 0 ? tt_status_of(t, hl, &sc) : "";
        if (hl >= 0) snprintf(tt_, sizeof tt_, "Path lit: %s (%s)", tt_ename(t, hl), st); else snprintf(tt_, sizeof tt_, "X on a set: light a player's path");
        float s_ = H * 0.022f; dl->AddRectFilled(ImVec2(v0.x, v1.y - s_ * 1.7f), ImVec2(v0.x + hs_w(f, s_, tt_) + s_, v1.y), IM_COL32(0, 0, 0, 170), s_ * 0.3f);
        dl->AddText(f, s_, ImVec2(v0.x + s_ * 0.5f, v1.y - s_ * 1.35f), hl >= 0 ? IM_COL32(255, 205, 80, 255) : IM_COL32(190, 195, 220, 255), tt_);
    }
}
static void tt_stage_card(ImDrawList *dl, ImFont *f, const char *id, ImVec2 a, ImVec2 b, int on, int struck, int chosen, float H) {
    float k = (b.y - a.y) * 0.14f;
    hs_slant(dl, a, b, k, IM_COL32(50, 56, 110, 255), IM_COL32(18, 20, 46, 255));
    if (!hs_slant_image(dl, ART_STAGE, id, a, b, k, struck ? IM_COL32(110, 110, 120, 200) : IM_COL32(255, 255, 255, 255)))
        hs_spinner(dl, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.45f), (b.y - a.y) * 0.12f, IM_COL32(255, 255, 255, 120));
    ImVec2 n0(a.x, b.y - (b.y - a.y) * 0.24f);
    hs_slant(dl, n0, b, k * 0.24f, IM_COL32(0, 0, 0, 180), IM_COL32(0, 0, 0, 235));
    if (struck) {                                       /* a red cross */
        dl->AddRectFilled(a, b, IM_COL32(20, 0, 0, 90));
        float m = (b.y - a.y) * 0.18f;
        dl->AddLine(ImVec2(a.x + m * 1.6f, a.y + m), ImVec2(b.x - m * 1.6f, b.y - m * 1.6f), IM_COL32(235, 50, 60, 230), H * 0.006f);
        dl->AddLine(ImVec2(b.x - m * 1.6f, a.y + m), ImVec2(a.x + m * 1.6f, b.y - m * 1.6f), IM_COL32(235, 50, 60, 230), H * 0.006f);
    }
    hs_slant_edge(dl, a, b, k, on ? hs_alpha(IM_COL32(255, 255, 255, 255), 0.7f + 0.3f * hs_pulse(6)) : chosen ? IM_COL32(255, 196, 60, 255) : IM_COL32(255, 255, 255, 60), on ? H * 0.005f : chosen ? H * 0.004f : H * 0.0015f);
    float fs = (b.y - n0.y) * 0.62f; char cut[64];
    hs_fit(cut, sizeof cut, f, fs, (b.x - a.x) * 0.9f, net_tourney_stage_name(id));
    hs_text(dl, f, fs, ImVec2((a.x + b.x - hs_w(f, fs, cut)) * 0.5f, n0.y + (b.y - n0.y - fs) * 0.5f), struck ? IM_COL32(150, 150, 160, 255) : chosen ? IM_COL32(255, 205, 80, 255) : IM_COL32(255, 255, 255, 255), cut);
}
static void tt_fighter_card(ImDrawList *dl, ImFont *f, ImFont *F, int idx, ImVec2 a, ImVec2 b, const char *label, int ready, float H) {
    float k = (b.y - a.y) * 0.18f;
    hs_slant(dl, a, b, k, IM_COL32(30, 34, 80, 250), IM_COL32(10, 12, 30, 250));
    if (idx >= 0) hs_slant_image(dl, ART_WIDE, k_hall_fighters[idx].id, a, b, k, IM_COL32(255, 255, 255, 255));
    else { float qs = (b.y - a.y) * 0.55f; hs_text_outline(dl, F, qs, ImVec2((a.x + b.x - hs_w(F, qs, "?")) * 0.5f, a.y + (b.y - a.y) * 0.12f), IM_COL32(255, 255, 255, 200), IM_COL32(40, 40, 90, 255), "?"); }
    ImVec2 n0(a.x, b.y - (b.y - a.y) * 0.3f);
    hs_slant(dl, n0, b, k * 0.3f, IM_COL32(0, 0, 0, 170), IM_COL32(0, 0, 0, 235));
    hs_slant_edge(dl, a, b, k, ready ? IM_COL32(96, 220, 120, 255) : IM_COL32(255, 255, 255, 90), ready ? H * 0.005f : H * 0.002f);
    float fs = (b.y - n0.y) * 0.42f; char cut[64], nm[48];
    snprintf(nm, sizeof nm, "%s", idx >= 0 ? tt_fighter_name(idx) : "not chosen"); { size_t L = strlen(nm); if (L > 2 && nm[L - 1] == '*') nm[L - 2] = 0; }
    hs_fit(cut, sizeof cut, f, fs, (b.x - a.x) * 0.8f, nm);
    dl->AddText(f, fs, ImVec2(a.x + k * 1.2f, n0.y + (b.y - n0.y) * 0.08f), IM_COL32(255, 255, 255, 255), cut);
    dl->AddText(f, fs * 0.8f, ImVec2(a.x + k * 1.2f, n0.y + (b.y - n0.y) * 0.5f), ready ? IM_COL32(96, 220, 120, 255) : IM_COL32(180, 185, 210, 255), label);
}
static void draw_tourney_screen(void) {
    if (!g_t_open) return;
    NetTourney &t = g_ts;
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *f = g_font_game ? g_font_game : ImGui::GetFont(), *F = g_font_game_big ? g_font_game_big : f;
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const ImU32 white = IM_COL32(245, 245, 250, 255), dim = IM_COL32(165, 170, 195, 255), gold = IM_COL32(255, 196, 60, 255), green = IM_COL32(96, 220, 120, 255),
                amber = IM_COL32(255, 205, 60, 255), red = IM_COL32(240, 80, 80, 255), blue = IM_COL32(80, 160, 255, 255);
    char tx[256], cut[200];
    hs_background(dl, W, H);
    int org = t.focus && tt_is_org(&t), tabs = org || (t.focus && t.nflags) ? 4 : 3;      /* (lobby 2.9: a mod sees the tab while a set waits for it) */
    /* ---- the header */
    {   const float hy0 = H * 0.022f, hy1 = H * 0.118f, k = (hy1 - hy0) * 0.45f;
        dl->AddRectFilledMultiColor(ImVec2(0, hy0), ImVec2(W, hy1), IM_COL32(0, 0, 0, 170), IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 170));
        hs_slant(dl, ImVec2(-k, hy0), ImVec2(W * 0.36f, hy1), k, IM_COL32(236, 54, 62, 255), IM_COL32(150, 16, 30, 255));
        hs_slant(dl, ImVec2(W * 0.36f - k * 0.2f, hy0), ImVec2(W * 0.375f, hy1), k, IM_COL32(255, 200, 70, 255), IM_COL32(230, 140, 20, 255));
        float ts = H * 0.062f;
        hs_text_outline(dl, F, ts, ImVec2(W * 0.035f, (hy0 + hy1 - ts) * 0.5f), white, IM_COL32(110, 0, 10, 255), "TOURNAMENT");
        if (t.focus && t.name[0]) {
            float ns = H * 0.034f; hs_fit(cut, sizeof cut, F, ns, W * 0.36f, t.name);
            hs_text(dl, F, ns, ImVec2(W * 0.405f, hy0 + H * 0.012f), white, cut);
            const char *st = !strcmp(t.tstate, "signup") ? "Sign-ups open" : !strcmp(t.tstate, "checkin") ? "Check-in open" : !strcmp(t.tstate, "running") ? "In progress" : !strcmp(t.tstate, "done") ? "Finished" : !strcmp(t.tstate, "cancelled") ? "Cancelled" : t.tstate;
            snprintf(tx, sizeof tx, "%s   -   %d players   -   organizer %s", st, t.nent, t.organizer[0] ? t.organizer : "?");
            dl->AddText(f, H * 0.021f, ImVec2(W * 0.405f, hy0 + H * 0.058f), dim, tx);
        } else dl->AddText(f, H * 0.024f, ImVec2(W * 0.405f, (hy0 + hy1) * 0.5f - H * 0.012f), dim, "Double elimination  -  best of 3, top 8 and finals best of 5  -  3 stocks  -  legal stages");
        dl->AddLine(ImVec2(0, hy1), ImVec2(W, hy1), IM_COL32(255, 255, 255, 40), H * 0.002f);
        {   float lh = (hy1 - hy0) * 1.24f, lw = hs_logo_w(lh);      /* (2026-12-08) the owner's logo, at the right */
            if (lw > 0) hs_logo(dl, ImVec2(W * 0.985f - lw, hy0 - (hy1 - hy0) * 0.12f), lh, 1.0f); }
    }
    /* ---- the tabs */
    {   static const char *names[4] = {"MY SET", "BRACKET", "PLAYERS", org ? "ORGANIZER" : "MOD"};
        float x = W * 0.035f, y = H * 0.135f, s = H * 0.026f;
        dl->AddText(f, s * 0.8f, ImVec2(x, y + s * 0.22f), dim, "L"); x += s * 1.3f;
        for (int i = 0; i < tabs; i++) {
            const char *nm = i == TT_SET && !t.focus ? "TOURNAMENTS" : names[i];
            float w = hs_w(F, s, nm) + s * 2.0f; ImVec2 a(x, y), b(x + w, y + s * 1.5f);
            hs_slant(dl, a, b, s * 0.4f, i == g_tt_tab ? IM_COL32(255, 210, 90, 255) : IM_COL32(40, 44, 90, 230), i == g_tt_tab ? IM_COL32(225, 130, 30, 255) : IM_COL32(20, 22, 50, 230));
            dl->AddText(F, s, ImVec2(x + s, y + s * 0.25f), i == g_tt_tab ? IM_COL32(30, 16, 0, 255) : white, nm);
            if (i == TT_ORG && t.nflags) { char nb[8]; snprintf(nb, sizeof nb, "%d", t.nflags); dl->AddCircleFilled(ImVec2(b.x - s * 0.2f, a.y), s * 0.45f, red); dl->AddText(f, s * 0.6f, ImVec2(b.x - s * 0.2f - hs_w(f, s * 0.6f, nb) * 0.5f, a.y - s * 0.32f), white, nb); }
            x += w + s * 0.5f;
        }
        dl->AddText(f, s * 0.8f, ImVec2(x, y + s * 0.22f), dim, "R");
        if (t.err[0]) { float es = H * 0.021f; hs_fit(cut, sizeof cut, f, es, W * 0.4f, t.err); dl->AddText(f, es, ImVec2(W * 0.965f - hs_w(f, es, cut), y + s * 0.3f), amber, cut); }
    }
    const ImVec2 v0(W * 0.035f, H * 0.2f), v1(W * 0.965f, H * 0.9f);
    float bx = W * 0.035f, by = H * 0.935f, bs = H * 0.026f;
    if (!t.known) {
        const char *m = net_online() <= 0 ? "Online play is off: turn it on in F1 > Online." : "Asking the lobby for the tournaments...";
        float ms = H * 0.03f; dl->AddText(f, ms, ImVec2((W - hs_w(f, ms, m)) * 0.5f, H * 0.5f), amber, m);
        hs_button(dl, f, bs, &bx, by, "B", "Back");
        return;
    }
    if (t.off) {
        const char *m = "This lobby server has no tournaments (an older version).";
        float ms = H * 0.03f; dl->AddText(f, ms, ImVec2((W - hs_w(f, ms, m)) * 0.5f, H * 0.5f), amber, m);
        hs_button(dl, f, bs, &bx, by, "B", "Back");
        return;
    }
    if (g_tt_tab == TT_SET && !t.focus) {               /* ---- the list */
        float y = v0.y + H * 0.02f, rh = H * 0.085f;
        if (!t.n) {
            const char *m1 = "No tournaments right now.", *m2 = t.can_create ? "Y: create one. The players sign up here; you start it when everyone is in." : "When the organizer opens one it appears here: press A on it to sign up.";
            dl->AddText(F, H * 0.04f, ImVec2((W - hs_w(F, H * 0.04f, m1)) * 0.5f, H * 0.42f), white, m1);
            dl->AddText(f, H * 0.025f, ImVec2((W - hs_w(f, H * 0.025f, m2)) * 0.5f, H * 0.5f), dim, m2);
        }
        for (int i = 0; i < t.n; i++) {
            const NetTourneyItem *it = &t.list[i];
            int on = i == g_tt_row;
            ImVec2 a(v0.x + W * 0.05f, y + rh * i), b(v1.x - W * 0.05f, y + rh * i + rh * 0.85f);
            tt_card_bg(dl, a, b, rh * 0.2f, on ? IM_COL32(120, 70, 215, 255) : IM_COL32(40, 44, 96, 240), on ? IM_COL32(60, 30, 120, 255) : IM_COL32(16, 18, 44, 240), on ? white : IM_COL32(110, 120, 190, 140), on ? H * 0.004f : H * 0.0015f);
            float ns = rh * 0.38f; hs_fit(cut, sizeof cut, F, ns, (b.x - a.x) * 0.45f, it->name);
            hs_text(dl, F, ns, ImVec2(a.x + rh * 0.45f, a.y + rh * 0.2f), white, cut);
            const char *st = !strcmp(it->state, "signup") ? "SIGN-UPS OPEN" : !strcmp(it->state, "checkin") ? "CHECK-IN" : !strcmp(it->state, "running") ? "IN PROGRESS" : !strcmp(it->state, "done") ? "FINISHED" : "CANCELLED";
            ImU32 sc = !strcmp(it->state, "running") ? red : !strcmp(it->state, "done") ? dim : green;
            hs_pill(dl, f, rh * 0.26f, a.x + (b.x - a.x) * 0.62f, a.y + rh * 0.42f, st, sc, IM_COL32(10, 10, 20, 255), 0);
            snprintf(tx, sizeof tx, "%d players%s%s", it->players, it->signed_up ? "   -   you are in" : "", it->organizer ? "   -   yours" : "");
            dl->AddText(f, rh * 0.25f, ImVec2(a.x + (b.x - a.x) * 0.72f, a.y + rh * 0.29f), it->signed_up ? gold : dim, tx);
        }
        if (t.n) hs_button(dl, f, bs, &bx, by, "A", "Look");
        if (t.can_create) hs_button(dl, f, bs, &bx, by, "Y", "Create a tournament");
        hs_button(dl, f, bs, &bx, by, "B", "Close");
    } else if (g_tt_tab == TT_SET) {                   /* ---- the tournament looked at: this player's place in it */
        int pre = !strcmp(t.tstate, "signup") || !strcmp(t.tstate, "checkin");
        if (t.set < 0) {
            float y = v0.y + H * 0.03f, s = H * 0.03f;
            dl->AddText(f, s * 0.8f, ImVec2(v0.x, y), dim, "Rules: double elimination (lose two sets and you are out)  -  best of 3, top 8 and the finals best of 5");
            dl->AddText(f, s * 0.8f, ImVec2(v0.x, y + s * 1.2f), dim, "3 stocks, 7:00, items off  -  game 1: strike the starter stages; then the winner bans 2 and the loser picks  -  the games count for your rating");
            y += s * 3.2f;
            const char *head = "", *line = "";
            ImU32 hc = white;
            if (pre && t.me < 0) { head = "You are not signed up"; line = "A: sign up. The bracket is seeded by rating when it starts."; }
            else if (pre && !strcmp(t.tstate, "checkin") && !t.own_in) { head = "Check in now!"; line = "A: check in, or you are left out when the organizer starts."; hc = amber; }
            else if (pre) { head = "You are in"; line = "Keep the game open: when it starts, your first set appears here by itself. Y: withdraw."; hc = green; }
            else if (!strcmp(t.status, "wait")) {
                head = "Waiting for your next set"; hc = green;
                if (t.next_br) { char rn[48]; tt_round_name(&t, t.next_br, t.next_round, rn, sizeof rn); snprintf(tx, sizeof tx, "Next: %s against %s. It appears here by itself when it is ready.", rn, t.next_who[0] ? t.next_who : "the winner of another set"); line = tx; }
                else line = "It appears here by itself when it is ready: keep the game open. R: the bracket.";
            }
            else if (!strcmp(t.status, "out")) { head = "You are out of the tournament"; snprintf(tx, sizeof tx, "%s%s  -  thanks for playing! R: see how it goes.", t.place ? "Your place: " : "", t.place ? tt_ord(t.place) : ""); line = tx; hc = dim; }
            else if (!strcmp(t.status, "dq")) { head = "You were disqualified by the organizer"; line = ""; hc = red; }
            else if (!strcmp(t.status, "done")) { head = t.place == 1 ? "CHAMPION!" : "The tournament is over"; snprintf(tx, sizeof tx, "Your place: %s. R: the final standings.", t.place ? tt_ord(t.place) : "-"); line = tx; hc = t.place == 1 ? gold : white; }
            else if (!strcmp(t.tstate, "running")) { head = "You are watching"; line = "R: the bracket, live."; }
            else if (!strcmp(t.tstate, "done")) { head = "The tournament is over"; line = "R: the bracket and the final standings."; }
            hs_text_outline(dl, F, H * 0.05f, ImVec2(v0.x, y), hc, IM_COL32(20, 20, 50, 255), head);
            dl->AddText(f, H * 0.026f, ImVec2(v0.x, y + H * 0.075f), white, line);
            if (pre && t.start_at > 0) {                /* (2026-12-05) a start time: in this PC's own time, and how long until then */
                time_t st = (time_t)t.start_at; struct tm lt; char when[64], tl[48];
#ifdef _WIN32
                localtime_s(&lt, &st);
#else
                localtime_r(&st, &lt);
#endif
                strftime(when, sizeof when, "%A %d %B, %I:%M %p", &lt);
                long long left = t.start_at - (long long)time(NULL);
                if (left > 86400) snprintf(tl, sizeof tl, "in %lld d %lld h", left / 86400, left % 86400 / 3600);
                else if (left > 3600) snprintf(tl, sizeof tl, "in %lld h %lld min", left / 3600, left % 3600 / 60);
                else if (left > 0) snprintf(tl, sizeof tl, "in %lld min", (left + 59) / 60);
                else snprintf(tl, sizeof tl, "now");
                snprintf(tx, sizeof tx, "Starts by itself %s (%s)", when, tl);
                dl->AddText(F, H * 0.03f, ImVec2(v0.x, y + H * 0.115f), gold, tx);
            }
            if (pre && t.nprizes > 0) {                 /* (2026-12-08) the prizes: rating points of the top 3 */
                char pz[160]; int o = snprintf(pz, sizeof pz, "Prizes (ranking points):");
                for (int i = 0; i < t.nprizes && i < 3; i++) if (t.prizes[i] > 0) o += snprintf(pz + o, sizeof pz - (size_t)o, "   %s +%d", tt_ord(i + 1), t.prizes[i]);
                dl->AddText(F, H * 0.028f, ImVec2(v0.x, y + H * 0.155f), gold, pz);
            }
            if (t.nplaces) {                            /* the standings so far */
                float sy = y + H * 0.14f; dl->AddText(F, H * 0.03f, ImVec2(v0.x, sy), gold, "STANDINGS"); sy += H * 0.05f;
                for (int i = 0; i < t.nplaces && i < 8; i++) {
                    int e = t.places[i][1], p = t.places[i][0];
                    snprintf(tx, sizeof tx, "%s", tt_ord(p));
                    dl->AddText(F, H * 0.028f, ImVec2(v0.x, sy), p == 1 ? gold : white, tx);
                    draw_emblem(dl, ImVec2(v0.x + W * 0.07f, sy + H * 0.016f), H * 0.034f, tt_rank(tt_erating(&t, e)));
                    dl->AddText(f, H * 0.026f, ImVec2(v0.x + W * 0.09f, sy + H * 0.002f), white, tt_ename(&t, e));
                    if (p >= 1 && p <= t.nprizes && t.prizes[p - 1] > 0) {      /* (2026-12-08) its prize */
                        char pz[24]; snprintf(pz, sizeof pz, "+%d pts", t.prizes[p - 1]);
                        dl->AddText(F, H * 0.024f, ImVec2(v0.x + W * 0.09f + hs_w(f, H * 0.026f, tt_ename(&t, e)) + W * 0.015f, sy + H * 0.003f), gold, pz);
                    }
                    sy += H * 0.042f;
                }
            }
            if (pre && t.me < 0) hs_button(dl, f, bs, &bx, by, "A", "Sign up");
            if (pre && !strcmp(t.tstate, "checkin") && t.me >= 0 && !t.own_in) hs_button(dl, f, bs, &bx, by, "A", "Check in");
            if (pre && t.me >= 0) hs_button(dl, f, bs, &bx, by, "Y", "Withdraw");
            hs_button(dl, f, bs, &bx, by, "L/R", "Bracket / Players");
            hs_button(dl, f, bs, &bx, by, "B", tt_in(&t) && t.own_id == t.focus ? "Close" : "All tournaments");
        } else {                                        /* ---- this player's set */
            char rn[48]; tt_round_name(&t, t.br ? t.br : 'W', t.round, rn, sizeof rn);
            int oe = tt_find_ent(&t, t.opp), orat = tt_erating(&t, oe), me_rat = tt_erating(&t, t.me);
            /* the top: round, me vs them, score */
            {   float y = v0.y, s = H * 0.03f;
                snprintf(tx, sizeof tx, "%s  -  best of %d  -  game %d", rn, t.set_bo ? t.set_bo : 3, t.game);
                hs_text(dl, F, s, ImVec2(v0.x, y), t.br == 'L' ? IM_COL32(140, 190, 255, 255) : t.br == 'G' ? gold : IM_COL32(255, 140, 140, 255), tx);
                float cy = y + H * 0.055f, ch = H * 0.1f;
                ImVec2 a0(v0.x, cy), a1(W * 0.42f, cy + ch), b0(W * 0.58f, cy), b1(v1.x, cy + ch);
                tt_card_bg(dl, a0, a1, ch * 0.25f, IM_COL32(110, 40, 60, 245), IM_COL32(30, 10, 20, 245), gold, H * 0.003f);
                tt_card_bg(dl, b0, b1, ch * 0.25f, IM_COL32(40, 50, 110, 245), IM_COL32(10, 12, 32, 245), IM_COL32(255, 255, 255, 120), H * 0.002f);
                draw_emblem(dl, ImVec2(a0.x + ch * 0.6f, cy + ch * 0.5f), ch * 0.7f, tt_rank(me_rat));
                draw_emblem(dl, ImVec2(b1.x - ch * 0.6f, cy + ch * 0.5f), ch * 0.7f, tt_rank(orat));
                const char *myname = t.me >= 0 ? tt_ename(&t, t.me) : "You";
                hs_fit(cut, sizeof cut, F, ch * 0.36f, (a1.x - a0.x) * 0.6f, myname); hs_text(dl, F, ch * 0.36f, ImVec2(a0.x + ch * 1.1f, cy + ch * 0.12f), white, cut);
                if (me_rat > 0) { snprintf(tx, sizeof tx, "Rating %d", me_rat); dl->AddText(f, ch * 0.22f, ImVec2(a0.x + ch * 1.1f, cy + ch * 0.6f), dim, tx); }
                hs_fit(cut, sizeof cut, F, ch * 0.36f, (b1.x - b0.x) * 0.6f, t.opp); hs_text(dl, F, ch * 0.36f, ImVec2(b1.x - ch * 1.1f - hs_w(F, ch * 0.36f, cut), cy + ch * 0.12f), white, cut);
                if (orat > 0) { snprintf(tx, sizeof tx, "Rating %d", orat); dl->AddText(f, ch * 0.22f, ImVec2(b1.x - ch * 1.1f - hs_w(f, ch * 0.22f, tx), cy + ch * 0.6f), dim, tx); }
                snprintf(tx, sizeof tx, "%d - %d", t.mine, t.theirs);
                float ss = ch * 0.75f; hs_text_outline(dl, F, ss, ImVec2((W - hs_w(F, ss, tx)) * 0.5f, cy + ch * 0.05f), white, IM_COL32(40, 20, 80, 255), tx);
                snprintf(tx, sizeof tx, "first to %d", t.need ? t.need : 2); dl->AddText(f, ch * 0.2f, ImVec2((W - hs_w(f, ch * 0.2f, tx)) * 0.5f, cy + ch * 0.82f), dim, tx);
            }
            float py = v0.y + H * 0.185f;
            if (t.dcw_who >= 0) {                       /* a disconnected player's clock */
                if (t.dcw_who == 1) snprintf(tx, sizeof tx, "%s lost the connection. If they are not back in %d:%02d, the game is yours.", t.opp, t.dcw_secs / 60, t.dcw_secs % 60);
                else snprintf(tx, sizeof tx, "You lost the connection. Get back within %d:%02d or the game goes to %s.", t.dcw_secs / 60, t.dcw_secs % 60, t.opp);
                float s = H * 0.026f; ImVec2 a(v0.x, py), b(v1.x, py + s * 1.8f);
                dl->AddRectFilled(a, b, hs_alpha(IM_COL32(200, 60, 30, 255), 0.55f + 0.3f * hs_pulse(3)), s * 0.4f);
                dl->AddText(f, s, ImVec2(a.x + s, a.y + s * 0.4f), white, tx);
                py += s * 2.4f;
            }
            if (t.ns_secs >= 0 && t.dcw_who < 0) {      /* (2026-12-05) the set waits for a player to show up */
                if (t.ns_me) snprintf(tx, sizeof tx, "Get ready (+) within %d:%02d or you lose the set. If neither of you is ready, one of you goes on at random.", t.ns_secs / 60, t.ns_secs % 60);
                else snprintf(tx, sizeof tx, "%s has %d:%02d to show up and get ready. If not, the set is yours.", t.opp, t.ns_secs / 60, t.ns_secs % 60);
                float s = H * 0.026f; ImVec2 a(v0.x, py), b(v1.x, py + s * 1.8f);
                dl->AddRectFilled(a, b, hs_alpha(t.ns_me ? IM_COL32(200, 140, 20, 255) : IM_COL32(40, 120, 200, 255), 0.55f + 0.3f * hs_pulse(3)), s * 0.4f);
                dl->AddText(f, s, ImVec2(a.x + s, a.y + s * 0.4f), white, tx);
                py += s * 2.4f;
            }
            if (t.spw_n > 0 && (!strcmp(t.phase, "chars") || !strcmp(t.phase, "go"))) {      /* (lobby 2.9) the game waits for its watchers */
                snprintf(tx, sizeof tx, "Waiting for %d spectator%s to get back to the main menu (at most %d:%02d more): then the game starts.", t.spw_n, t.spw_n == 1 ? "" : "s", t.spw_secs / 60, t.spw_secs % 60);
                float s = H * 0.026f; ImVec2 a(v0.x, py), b(v1.x, py + s * 1.8f);
                dl->AddRectFilled(a, b, hs_alpha(IM_COL32(40, 120, 200, 255), 0.55f + 0.3f * hs_pulse(3)), s * 0.4f);
                dl->AddText(f, s, ImVec2(a.x + s, a.y + s * 0.4f), white, tx);
                py += s * 2.4f;
            }
            const char *ph = t.phase;
            int stagey = !strcmp(ph, "strike") || !strcmp(ph, "ban") || !strcmp(ph, "pick");
            if (stagey) {                               /* ---- the stages: strike / ban / pick */
                const char *title = !strcmp(ph, "strike") ? "GAME 1: STRIKE THE STAGES" : !strcmp(ph, "ban") ? "BAN STAGES" : "PICK THE STAGE";
                hs_text_outline(dl, F, H * 0.04f, ImVec2(v0.x, py), white, IM_COL32(110, 0, 10, 255), title);
                const char *how = !strcmp(ph, "strike") ? "Take turns removing stages (1, then 2, then 1): the stage left is game 1's." :
                                  !strcmp(ph, "ban") ? "The winner of the last game bans stages the loser may not pick." : "The loser of the last game picks the stage of this one.";
                dl->AddText(f, H * 0.022f, ImVec2(v0.x + hs_w(F, H * 0.04f, title) + W * 0.02f, py + H * 0.012f), dim, how);
                if (t.my_turn) snprintf(tx, sizeof tx, "YOUR TURN: %s %d stage%s%s", !strcmp(ph, "pick") ? "pick" : !strcmp(ph, "ban") ? "ban" : "strike", t.left > 0 ? t.left : 1, t.left == 1 || t.left <= 0 ? "" : "s", "  (A)");
                else snprintf(tx, sizeof tx, "%s %s...", t.opp, !strcmp(ph, "pick") ? "picks the stage" : !strcmp(ph, "ban") ? "bans" : "strikes");
                float ts_ = H * 0.03f;
                hs_text(dl, F, ts_, ImVec2(v0.x, py + H * 0.055f), t.my_turn ? hs_alpha(gold, 0.75f + 0.25f * hs_pulse(5)) : dim, tx);
                if (t.turn_secs >= 0) { snprintf(tx, sizeof tx, "%d s", t.turn_secs); dl->AddText(F, ts_, ImVec2(v1.x - hs_w(F, ts_, tx), py + H * 0.055f), t.turn_secs <= 10 ? red : white, tx); }
                int n = t.npool; int cols = n > 5 ? 4 : n; if (cols < 1) cols = 1;
                int rows_ = (n + cols - 1) / cols;
                float gy = py + H * 0.11f, gw = (v1.x - v0.x) / cols, gh = (v1.y - gy - H * 0.01f) / (rows_ ? rows_ : 1); if (gh > gw * 0.5f) gh = gw * 0.5f;
                for (int i = 0; i < n; i++) {
                    int struck = 0; for (int k = 0; k < t.nstruck; k++) if (!strcmp(t.pool[i], t.struck[k])) struck = 1;
                    float cx = v0.x + gw * (i % cols), cy = gy + gh * (i / cols);
                    int on = t.my_turn && i == g_tt_stage_at && !struck;
                    float g_ = on ? gw * 0.01f * (0.6f + 0.4f * hs_pulse(6)) : 0;
                    tt_stage_card(dl, f, t.pool[i], ImVec2(cx + gw * 0.03f - g_, cy + gh * 0.05f - g_), ImVec2(cx + gw * 0.97f + g_, cy + gh * 0.95f + g_), on, struck, 0, H);
                }
                if (t.my_turn) hs_button(dl, f, bs, &bx, by, "A", !strcmp(ph, "pick") ? "Pick" : !strcmp(ph, "ban") ? "Ban" : "Strike");
            } else if (!strcmp(ph, "chars") || !strcmp(ph, "go")) {      /* ---- the fighters, ready */
                float sw = (v1.x - v0.x) * 0.36f, sh = sw * 0.5f;
                if (sh > v1.y - py - H * 0.1f) { sh = v1.y - py - H * 0.1f; sw = sh * 2; }
                ImVec2 s0(v0.x, py + H * 0.05f), s1(v0.x + sw, py + H * 0.05f + sh);
                dl->AddText(F, H * 0.028f, ImVec2(v0.x, py), gold, "STAGE");
                tt_stage_card(dl, f, t.stage[0] ? t.stage : "battle_field", s0, s1, 0, 0, 1, H);
                float fx = v0.x + sw + W * 0.03f, fw = (v1.x - fx - W * 0.02f) * 0.5f, fh = fw * 0.5f; if (fh > sh) { fh = sh; fw = fh * 2; }
                int mi = -1; for (int i = 0; g_tt_fighter[0] && i < HALL_FIGHTERS; i++) if (!strcmp(k_hall_fighters[i].id, g_tt_fighter)) mi = i;
                int oi = tt_fighter_of(t.their_chara);
                dl->AddText(F, H * 0.028f, ImVec2(fx, py), gold, "YOU");
                tt_fighter_card(dl, f, F, mi, ImVec2(fx, py + H * 0.05f), ImVec2(fx + fw, py + H * 0.05f + fh), t.ready_me ? "READY" : mi < 0 ? "X: choose" : "+ when ready", t.ready_me, H);
                dl->AddText(F, H * 0.028f, ImVec2(fx + fw + W * 0.02f, py), dim, t.opp);
                tt_fighter_card(dl, f, F, oi, ImVec2(fx + fw + W * 0.02f, py + H * 0.05f), ImVec2(fx + fw * 2 + W * 0.02f, py + H * 0.05f + fh), t.ready_them ? "READY" : "choosing...", t.ready_them, H);
                float iy = py + H * 0.07f + (sh > fh ? sh : fh);
                const char *msg;
                if (t.first == 2 && !t.ready_them) { snprintf(tx, sizeof tx, "%s won the last game: they choose their fighter first, then you.", t.opp); msg = tx; }
                else if (t.first == 1 && !t.ready_me) msg = "You won the last game: choose your fighter first (+), then the other player chooses.";
                else if (t.ready_me && t.ready_them) msg = "Both ready: the game starts now...";
                else if (t.ready_me) { snprintf(tx, sizeof tx, "Waiting for %s to be ready. B: not ready (change your fighter).", t.opp); msg = tx; }
                else msg = "X: choose your fighter   +: ready. The game starts from the main menu when both players are ready.";
                dl->AddText(f, H * 0.026f, ImVec2(v0.x, iy), t.ready_me && t.ready_them ? green : white, msg);
                if (!match_start_on_main_menu() && !rbn_hs_waiting()) dl->AddText(f, H * 0.022f, ImVec2(v0.x, iy + H * 0.04f), amber, "Go back to the main menu: the game starts from there.");
                {   char cl[96]; snprintf(cl, sizeof cl, "Your controls: %s", net_hall_ctl() >= 0 ? net_hall_ctl_name() : "the default ones (ZL: choose)");      /* (2026-12-06) */
                    dl->AddText(f, H * 0.022f, ImVec2(v0.x, iy + H * 0.075f), net_hall_ctl() >= 0 ? gold : dim, cl); }
                hs_button(dl, f, bs, &bx, by, "X", "Fighter");
                hs_button(dl, f, bs, &bx, by, "ZL", "Controls");
                hs_button(dl, f, bs, &bx, by, "+", t.ready_me ? "Not ready" : "Ready");
            } else if (!strcmp(ph, "playing")) {
                snprintf(tx, sizeof tx, "Game %d is being played%s%s", t.game, t.stage[0] ? " on " : "", t.stage[0] ? net_tourney_stage_name(t.stage) : "");
                hs_spinner(dl, ImVec2(v0.x + H * 0.02f, py + H * 0.03f), H * 0.018f, green);
                hs_text(dl, F, H * 0.035f, ImVec2(v0.x + H * 0.05f, py + H * 0.01f), white, tx);
                dl->AddText(f, H * 0.022f, ImVec2(v0.x + H * 0.05f, py + H * 0.065f), dim, "Its result comes by itself from both games. If something went wrong, Y: report a problem.");
            } else if (!strcmp(ph, "cut")) {           /* (2026-12-06, lobby 2.9) a cut game: Play again / Dispute */
                float s = H * 0.03f; ImVec2 a(v0.x, py), b(v1.x, py + H * 0.30f);
                hs_slant(dl, a, b, H * 0.02f, IM_COL32(120, 30, 20, 245), IM_COL32(50, 10, 5, 245));
                snprintf(tx, sizeof tx, "GAME %d WAS CUT", t.game);
                hs_text(dl, F, s * 1.2f, ImVec2(a.x + s, a.y + s * 0.4f), amber, tx);
                if (t.cut_secs >= 0) { snprintf(tx, sizeof tx, "%d:%02d", t.cut_secs / 60, t.cut_secs % 60); hs_text(dl, F, s * 1.2f, ImVec2(b.x - s - hs_w(F, s * 1.2f, tx), a.y + s * 0.4f), t.cut_secs <= 30 ? red : white, tx); }
                float ly = a.y + s * 2.0f, ls = s * 0.75f;
                snprintf(tx, sizeof tx, "Why: %s.", t.cut_why[0] ? t.cut_why : "the connection was lost");
                hs_fit(cut, sizeof cut, f, ls, b.x - a.x - s * 2, tx); dl->AddText(f, ls, ImVec2(a.x + s, ly), white, cut); ly += ls * 1.4f;
                if (t.cut_culprit == 1) snprintf(tx, sizeof tx, "The lobby saw the cut on your side (your game or your controller).");
                else if (t.cut_culprit == 2) snprintf(tx, sizeof tx, "The lobby saw the cut on %s's side.", t.opp);
                else snprintf(tx, sizeof tx, "The lobby could not tell whose side cut the game.");
                dl->AddText(f, ls, ImVec2(a.x + s, ly), t.cut_culprit == 1 ? red : white, tx); ly += ls * 1.4f;
                if (t.cut_mine >= 0 && t.cut_theirs >= 0) snprintf(tx, sizeof tx, "Stocks when it was cut: you %d, %s %d.", t.cut_mine, t.opp, t.cut_theirs);
                else snprintf(tx, sizeof tx, "The stocks when it was cut are not known.");
                dl->AddText(f, ls, ImVec2(a.x + s, ly), white, tx); ly += ls * 1.4f;
                static const char *chs[3] = {"not chosen yet", "play again", "dispute"};
                snprintf(tx, sizeof tx, "You: %s     %s: %s", chs[t.cut_cmine >= 0 && t.cut_cmine <= 2 ? t.cut_cmine : 0], t.opp, chs[t.cut_ctheirs >= 0 && t.cut_ctheirs <= 2 ? t.cut_ctheirs : 0]);
                dl->AddText(F, ls, ImVec2(a.x + s, ly), gold, tx); ly += ls * 1.6f;
                dl->AddText(f, ls * 0.85f, ImVec2(a.x + s, ly), dim, "A: play it again (when both choose it).  X: dispute (the organizer or a mod decides; with nobody online, the lobby's rule).");
                ly += ls * 1.2f;
                dl->AddText(f, ls * 0.85f, ImVec2(a.x + s, ly), dim, "Nobody chooses in time: no stock lost yet = played again; else whoever cut it loses if not ahead; or more stocks wins.");
                if (t.cut_cmine != 1) hs_button(dl, f, bs, &bx, by, "A", "Play again");
                if (t.cut_cmine != 2) hs_button(dl, f, bs, &bx, by, "X", "Dispute");
            } else if (!strcmp(ph, "review")) {
                float s = H * 0.03f; ImVec2 a(v0.x, py), b(v1.x, py + H * 0.12f);
                hs_slant(dl, a, b, H * 0.02f, IM_COL32(110, 70, 10, 245), IM_COL32(50, 30, 0, 245));
                hs_text(dl, F, s * 1.2f, ImVec2(a.x + s, a.y + s * 0.4f), amber, "IN REVIEW BY THE ORGANIZER");
                if (t.cut_secs >= 0) { snprintf(tx, sizeof tx, "%d:%02d", t.cut_secs / 60, t.cut_secs % 60); hs_text(dl, F, s * 1.2f, ImVec2(b.x - s - hs_w(F, s * 1.2f, tx), a.y + s * 0.4f), white, tx); }
                if (t.cut_secs >= 0) snprintf(tx, sizeof tx, "%s. The organizer or a mod gives the game to one of you or has it played again; if nobody decides before the clock ends, the lobby's rule does.", t.review[0] ? t.review : "This game is disputed");
                else snprintf(tx, sizeof tx, "%s. The organizer gives the game to one of you or has it played again: wait here.", t.review[0] ? t.review : "This game waits for the organizer");
                hs_fit(cut, sizeof cut, f, s * 0.8f, b.x - a.x - s * 2, tx); dl->AddText(f, s * 0.8f, ImVec2(a.x + s, a.y + s * 2.0f), white, cut);
            } else {
                snprintf(tx, sizeof tx, "Your set against %s is about to begin...", t.opp);
                hs_text(dl, F, H * 0.035f, ImVec2(v0.x, py + H * 0.01f), white, tx);
            }
            if (t.nlog) {                               /* the set's history */
                float ly = v1.y - H * 0.025f * t.nlog;
                for (int i = 0; i < t.nlog; i++) { hs_fit(cut, sizeof cut, f, H * 0.019f, v1.x - v0.x, t.log[i]); dl->AddText(f, H * 0.019f, ImVec2(v0.x, ly + H * 0.025f * i), IM_COL32(190, 195, 220, 220), cut); }
            }
            hs_button(dl, f, bs, &bx, by, "Y", "Report a problem");
            hs_button(dl, f, bs, &bx, by, "L/R", "Bracket");
            hs_button(dl, f, bs, &bx, by, "B", t.ready_me ? "Not ready" : "Close");
        }
    } else if (g_tt_tab == TT_BRACKET) {
        if (!t.focus || !t.nsets) {
            const char *m = !t.focus ? "Look at a tournament first (MY SET: A on one)." : "The bracket is made when the organizer starts the tournament.";
            dl->AddText(f, H * 0.03f, ImVec2((W - hs_w(f, H * 0.03f, m)) * 0.5f, H * 0.5f), dim, m);
        } else tt_draw_bracket(dl, f, F, &t, W, H, v0, v1);
        if (t.w_tid && t.w_tid == t.focus) {             /* (lobby 2.7) the set this player watches */
            snprintf(tx, sizeof tx, "WATCHING %s%s", t.w_names, t.w_on ? "  -  their game is on: your game joins it (or their next one)" : "  -  your game goes to their game by itself");
            dl->AddText(f, H * 0.024f, ImVec2(v0.x, v1.y - H * 0.005f), green, tx);
        }
        if (t.nsets) { hs_button(dl, f, bs, &bx, by, "A", "Set details"); hs_button(dl, f, bs, &bx, by, "X", "Light a path"); hs_button(dl, f, bs, &bx, by, "ZL/ZR", "Zoom"); }
        if (t.nsets && g_tb_sel >= 0 && g_tb_sel < t.nsets && (t.sets[g_tb_sel].live || tt_watching(&t, &t.sets[g_tb_sel])) && t.set < 0 && !tb_has(&t.sets[g_tb_sel], t.me))
            hs_button(dl, f, bs, &bx, by, "Y", tt_watching(&t, &t.sets[g_tb_sel]) ? "Stop watching" : "Spectate");
        hs_button(dl, f, bs, &bx, by, "B", "Back");
    } else if (g_tt_tab == TT_PLAYERS) {
        float y = v0.y, rh = H * 0.052f; int vis = (int)((v1.y - y) / rh), first = g_tt_prow >= vis ? g_tt_prow - vis + 1 : 0;
        if (!t.nent) dl->AddText(f, H * 0.03f, ImVec2(v0.x, y), dim, t.focus ? "Nobody has signed up yet." : "Look at a tournament first.");
        for (int v = 0; v < vis && first + v < t.nent; v++) {
            int e = first + v, on = e == g_tt_prow; float ry = y + rh * v;
            ImVec2 a(v0.x, ry), b(v1.x, ry + rh * 0.88f);
            tt_card_bg(dl, a, b, rh * 0.2f, on ? IM_COL32(120, 70, 215, 255) : IM_COL32(36, 40, 88, 230), on ? IM_COL32(60, 30, 120, 255) : IM_COL32(14, 16, 40, 230), on ? white : e == t.me ? gold : IM_COL32(110, 120, 190, 90), on ? H * 0.003f : H * 0.0015f);
            snprintf(tx, sizeof tx, "%d", e + 1); dl->AddText(F, rh * 0.45f, ImVec2(a.x + rh * 0.4f, ry + rh * 0.18f), dim, tx);
            draw_emblem(dl, ImVec2(a.x + rh * 1.6f, ry + rh * 0.44f), rh * 0.72f, tt_rank(tt_erating(&t, e)));
            dl->AddText(F, rh * 0.42f, ImVec2(a.x + rh * 2.2f, ry + rh * 0.18f), e == t.me ? gold : white, tt_ename(&t, e));
            if (tt_erating(&t, e) > 0) { snprintf(tx, sizeof tx, "%d", tt_erating(&t, e)); dl->AddText(f, rh * 0.36f, ImVec2(a.x + (b.x - a.x) * 0.45f, ry + rh * 0.22f), dim, tx); }
            ImU32 sc; const char *st = tt_status_of(&t, e, &sc);
            hs_pill(dl, f, rh * 0.34f, a.x + (b.x - a.x) * 0.75f, ry + rh * 0.44f, st, sc, IM_COL32(10, 10, 20, 255), 0);
        }
        if (t.nent && t.nsets) hs_button(dl, f, bs, &bx, by, "A", "Their path in the bracket");
        if (t.nent && org && strcmp(t.tstate, "done") && strcmp(t.tstate, "cancelled")) hs_button(dl, f, bs, &bx, by, "Y", "Disqualify");
        hs_button(dl, f, bs, &bx, by, "B", "Back");
    } else if (g_tt_tab == TT_ORG) {
        int pre = !strcmp(t.tstate, "signup") || !strcmp(t.tstate, "checkin");
        const char *acts[3] = {!strcmp(t.tstate, "signup") ? "Open the check-in (players confirm they are here)" : "Check-in: already open or over",
                               pre ? "Start the tournament (seeded by rating)" : "Started", strcmp(t.tstate, "done") && strcmp(t.tstate, "cancelled") ? "Cancel the tournament" : "Over"};
        int act_ok[3] = {!strcmp(t.tstate, "signup"), pre, strcmp(t.tstate, "done") && strcmp(t.tstate, "cancelled")};
        float y = v0.y, rh = H * 0.062f;
        int nact = org ? 3 : 0;                          /* (lobby 2.9: a mod sees only the sets) */
        for (int i = 0; i < nact; i++) {
            int on = g_tt_orow == i; ImVec2 a(v0.x, y + rh * i), b(v0.x + (v1.x - v0.x) * 0.55f, y + rh * i + rh * 0.85f);
            tt_card_bg(dl, a, b, rh * 0.2f, on ? IM_COL32(120, 70, 215, 255) : IM_COL32(36, 40, 88, 230), on ? IM_COL32(60, 30, 120, 255) : IM_COL32(14, 16, 40, 230), on ? white : IM_COL32(110, 120, 190, 90), on ? H * 0.003f : H * 0.0015f);
            dl->AddText(f, rh * 0.38f, ImVec2(a.x + rh * 0.4f, a.y + rh * 0.2f), act_ok[i] ? (i == 2 ? red : white) : dim, acts[i]);
        }
        float fy = org ? y + rh * 3.4f : y;
        hs_text(dl, F, H * 0.03f, ImVec2(v0.x, fy), amber, t.nflags ? (org ? "SETS WAITING FOR YOU" : "SETS WAITING FOR YOU (YOU ARE A MOD OF THIS TOURNAMENT)") : "No set needs you now. Disputes, problems and held games appear here.");
        fy += H * 0.05f;
        for (int i = 0; i < t.nflags; i++) {
            int on = g_tt_orow == nact + i; ImVec2 a(v0.x, fy + rh * i), b(v1.x, fy + rh * i + rh * 0.85f);
            tt_card_bg(dl, a, b, rh * 0.2f, on ? IM_COL32(150, 90, 20, 255) : IM_COL32(70, 46, 14, 230), IM_COL32(24, 16, 4, 230), on ? white : amber, on ? H * 0.003f : H * 0.0015f);
            snprintf(tx, sizeof tx, "%s%s", t.flags[i].review ? "[HELD] " : "", t.flags[i].text);
            hs_fit(cut, sizeof cut, f, rh * 0.36f, b.x - a.x - rh, tx); dl->AddText(f, rh * 0.36f, ImVec2(a.x + rh * 0.4f, a.y + rh * 0.22f), white, cut);
        }
        hs_button(dl, f, bs, &bx, by, "A", g_tt_orow >= nact ? "Decide" : "Do it");
        hs_button(dl, f, bs, &bx, by, "B", "Back");
        dl->AddText(f, H * 0.019f, ImVec2(v0.x, v1.y - H * 0.01f), dim, "Also on the web: the lobby's /tournament page (seeds, results, disqualifications).");
    }
    /* ---- the boxes over everything */
    if (g_tb_detail && g_tb_sel >= 0 && g_tb_sel < t.nsets) {
        const NetTourneySet *s = &t.sets[g_tb_sel];
        ImVec2 p0(W * 0.18f, H * 0.18f), p1(W * 0.82f, H * 0.86f);
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 160));
        hs_slant(dl, p0, p1, H * 0.035f, IM_COL32(28, 30, 72, 252), IM_COL32(10, 10, 28, 252));
        hs_slant_edge(dl, p0, p1, H * 0.035f, IM_COL32(255, 255, 255, 160), H * 0.003f);
        char rn[48]; tt_round_name(&t, s->br, s->round, rn, sizeof rn);
        snprintf(tx, sizeof tx, "%s  -  best of %d", rn, s->bo ? s->bo : 3);
        hs_text(dl, F, H * 0.034f, ImVec2(p0.x + W * 0.03f, p0.y + H * 0.025f), gold, tx);
        float y = p0.y + H * 0.085f;
        for (int r = 0; r < 2; r++) {
            int e = s->p[r];
            draw_emblem(dl, ImVec2(p0.x + W * 0.05f, y + H * 0.025f), H * 0.05f, tt_rank(tt_erating(&t, e)));
            snprintf(tx, sizeof tx, "%s%s", tt_ename(&t, e), s->winner >= 0 && s->winner == e ? "   (won)" : "");
            dl->AddText(F, H * 0.032f, ImVec2(p0.x + W * 0.08f, y + H * 0.006f), s->winner >= 0 && s->winner == e ? gold : white, tx);
            snprintf(tx, sizeof tx, "%d", s->score[r]); dl->AddText(F, H * 0.04f, ImVec2(p1.x - W * 0.05f, y), white, tx);
            y += H * 0.06f;
        }
        y += H * 0.015f;
        int ng = 0;
        for (int i = 0; i < t.ngames; i++) {
            const NetTourneyGame *g = &t.games[i];
            if (g->set != s->id) continue;
            ng++;
            snprintf(tx, sizeof tx, "Game %d:  %s  won%s%s", g->game, g->winner >= 0 ? tt_ename(&t, s->p[g->winner & 1]) : "nobody", g->stage[0] ? "  on  " : "", g->stage[0] ? net_tourney_stage_name(g->stage) : "");
            dl->AddText(f, H * 0.026f, ImVec2(p0.x + W * 0.03f, y), white, tx);
            for (int k = 0; k < 2; k++) { int fi = tt_fighter_of(g->chara[k]); if (fi >= 0) hs_slant_image(dl, ART_SQUARE, k_hall_fighters[fi].id, ImVec2(p1.x - W * (0.12f - 0.045f * k), y - H * 0.008f), ImVec2(p1.x - W * (0.08f - 0.045f * k), y + H * 0.035f), H * 0.006f, IM_COL32(255, 255, 255, 255)); }
            y += H * 0.048f;
        }
        if (!ng) dl->AddText(f, H * 0.024f, ImVec2(p0.x + W * 0.03f, y), dim, s->live ? "Game 1 is being played." : s->p[0] < 0 || s->p[1] < 0 ? "Waiting for its players (from earlier sets)." : "No game played yet.");
        if (s->live) { snprintf(tx, sizeof tx, "LIVE: game %d, %s%s%s", s->live_game, s->live_phase, s->live_stage[0] ? ", " : "", s->live_stage[0] ? net_tourney_stage_name(s->live_stage) : ""); dl->AddText(f, H * 0.024f, ImVec2(p0.x + W * 0.03f, p1.y - H * 0.09f), red, tx); }
        if (s->flag) dl->AddText(f, H * 0.024f, ImVec2(p0.x + W * 0.03f, p1.y - H * 0.06f), amber, "This set waits for the organizer.");
        else if (tt_watching(&t, s)) dl->AddText(f, H * 0.024f, ImVec2(p0.x + W * 0.03f, p1.y - H * 0.06f), green, t.w_on ? "You are watching this set: your game joins the game in progress (or their next one)." : "You are watching this set: your game goes to their next game by itself.");
        float bx2 = p0.x + W * 0.03f, by2 = p1.y - H * 0.04f; hs_button(dl, f, bs, &bx2, by2, "B", "Close");
        if ((s->live || tt_watching(&t, s)) && t.set < 0 && !tb_has(s, t.me)) hs_button(dl, f, bs, &bx2, by2, "Y", tt_watching(&t, s) ? "Stop watching" : "Spectate");      /* (lobby 2.7) */
    }
    if (g_tt_ask) {
        const char *q = g_tt_ask == TA_WITHDRAW ? "Withdraw from the tournament?" : g_tt_ask == TA_START ? "Start the tournament now?" : g_tt_ask == TA_CANCEL ? "Cancel the whole tournament?" :
                        g_tt_ask == TA_DQ ? "Disqualify this player?" : "Open the check-in?";
        tt_box(dl, f, W, H, q, g_tt_ask == TA_CANCEL || g_tt_ask == TA_DQ ? red : gold);
        const char *t2 = g_tt_ask == TA_START ? "The bracket is made now (seeded by rating): nobody else can sign up." : g_tt_ask == TA_CANCEL ? "Every set ends; the games already played still count for the ratings." :
                         g_tt_ask == TA_DQ ? tt_ename(&t, g_tt_ask_arg) : g_tt_ask == TA_WITHDRAW ? "You can sign up again while the sign-ups are open." : "Who does not check in is left out at the start.";
        float ts2 = H * 0.024f; dl->AddText(f, ts2, ImVec2((W - hs_w(f, ts2, t2)) * 0.5f, H * 0.33f + H * 0.1f), white, t2);
        float bx2 = W * 0.36f, by2 = H * 0.67f - H * 0.06f; hs_button(dl, f, H * 0.026f, &bx2, by2, "A", "Yes"); hs_button(dl, f, H * 0.026f, &bx2, by2, "B", "No");
    }
    if (g_tt_prob_open) {
        tt_box(dl, f, W, H, "Report a problem to the organizer", amber);
        static const char *why[4] = {"Lag (the game ran badly)", "Wrong stage or rules", "Cheating", "Something else"};
        for (int i = 0; i < 4; i++) dl->AddText(f, H * 0.028f, ImVec2(W * 0.32f, H * 0.42f + H * 0.045f * i), i == g_tt_prob_at ? gold : white, why[i]);
        dl->AddText(f, H * 0.028f, ImVec2(W * 0.295f, H * 0.42f + H * 0.045f * g_tt_prob_at), gold, ">");
        float bx2 = W * 0.36f, by2 = H * 0.67f - H * 0.045f; hs_button(dl, f, H * 0.024f, &bx2, by2, "A", "Send"); hs_button(dl, f, H * 0.024f, &bx2, by2, "B", "Back");
    }
    if (g_tt_dec >= 0 && g_tt_dec < t.nflags) {
        const NetTourneyFlag *fl = &t.flags[g_tt_dec];
        tt_box(dl, f, W, H, fl->text, amber);
        char a_[80] = "side A", b_[80] = "side B";
        {   const char *vs = strstr(fl->text, " vs "), *co = vs ? strchr(vs + 4, ':') : NULL;
            if (vs) { snprintf(a_, sizeof a_, "%.*s", (int)(vs - fl->text), fl->text); if (co) snprintf(b_, sizeof b_, "%.*s", (int)(co - vs - 4), vs + 4); } }
        char o0[120], o1[120]; snprintf(o0, sizeof o0, "The game to %s", a_); snprintf(o1, sizeof o1, "The game to %s", b_);
        const char *opts[5] = {o0, o1, "Play the game again", "Hold the set (until you decide)", "Back"};
        for (int i = 0; i < 5; i++) dl->AddText(f, H * 0.026f, ImVec2(W * 0.32f, H * 0.41f + H * 0.04f * i), i == g_tt_dec_at ? gold : white, opts[i]);
        dl->AddText(f, H * 0.026f, ImVec2(W * 0.295f, H * 0.41f + H * 0.04f * g_tt_dec_at), gold, ">");
    }
    if (g_tt_ctl_open) {                                /* (2026-12-06) the controls list (the Ranked Room's look) */
        ImVec2 p0(W * 0.3f, H * 0.14f), p1(W * 0.7f, H * 0.91f);
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 150));
        hs_slant(dl, p0, p1, H * 0.03f, IM_COL32(28, 30, 72, 252), IM_COL32(10, 10, 28, 252));
        hs_slant_edge(dl, p0, p1, H * 0.03f, white, H * 0.004f);
        int mi_ = -1; for (int i = 0; g_tt_fighter[0] && i < HALL_FIGHTERS; i++) if (!strcmp(k_hall_fighters[i].id, g_tt_fighter)) mi_ = i;
        char tt[96]; snprintf(tt, sizeof tt, "Controls for %s", mi_ >= 0 ? tt_fighter_name(mi_) : "your fighter");
        dl->AddText(f, H * 0.034f, ImVec2(p0.x + W * 0.02f, p0.y + H * 0.012f), gold, tt);
        dl->AddText(f, H * 0.02f, ImVec2(p0.x + W * 0.02f, p1.y - H * 0.062f), dim, "Your name tags (their controls). Remembered for this");
        dl->AddText(f, H * 0.02f, ImVec2(p0.x + W * 0.02f, p1.y - H * 0.036f), dim, "fighter.   A: choose   B: back");
        int rows_ = g_hs_ctl_n + 1, vis = 12, first = g_hs_ctl_at >= vis ? g_hs_ctl_at - vis + 1 : 0;
        float gy = p0.y + H * 0.065f, gh = (p1.y - gy - H * 0.075f) / vis, gx = p0.x + W * 0.02f, gw = p1.x - p0.x - W * 0.04f;
        for (int v = 0; v < vis && first + v < rows_; v++) {
            int i = first + v; float cy = gy + gh * v;
            int on = i == g_hs_ctl_at, chosen = i == 0 ? net_hall_ctl() < 0 : g_hs_ctl_idx[i - 1] == net_hall_ctl();
            ImVec2 c0(gx, cy + 2), c1(gx + gw, cy + gh - 2);
            dl->AddRectFilled(c0, c1, on ? IM_COL32(60, 70, 140, 240) : IM_COL32(20, 22, 50, 230));
            if (on || chosen) dl->AddRect(c0, c1, on ? white : gold, 0.0f, 0, H * 0.003f);
            float fs = gh * 0.55f; if (fs > H * 0.03f) fs = H * 0.03f;
            dl->AddText(f, fs, ImVec2(gx + gw * 0.05f, cy + (gh - fs) * 0.5f), chosen ? gold : white, i == 0 ? "Default controls (no name tag)" : g_hs_ctl_names[i - 1]);
        }
    }
    if (g_tt_pick_open) {                               /* the fighter grid (the Ranked Room's look) */
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 200));
        ImVec2 p0(W * 0.03f, H * 0.05f), p1(W * 0.97f, H * 0.95f);
        hs_slant(dl, ImVec2(p0.x - H * 0.03f, p0.y), ImVec2(W * 0.42f, p0.y + H * 0.075f), H * 0.03f, IM_COL32(236, 54, 62, 255), IM_COL32(150, 16, 30, 255));
        hs_text_outline(dl, F, H * 0.05f, ImVec2(p0.x + W * 0.01f, p0.y + H * 0.012f), white, IM_COL32(110, 0, 10, 255), "CHOOSE YOUR FIGHTER");
        dl->AddText(f, H * 0.026f, ImVec2(W * 0.45f, p0.y + H * 0.025f), gold, tt_fighter_name(g_tt_pick_at));
        {   char cl[48]; snprintf(cl, sizeof cl, "Colour %d / 8  (L / R)", (net_pick_colour() < 0 ? 0 : net_pick_colour()) + 1);      /* (2026-12-05) */
            dl->AddText(f, H * 0.026f, ImVec2(W * 0.72f, p0.y + H * 0.025f), IM_COL32(140, 220, 255, 255), cl); }
        int rows_ = (HALL_FIGHTERS + HALL_PICK_COLS - 1) / HALL_PICK_COLS;
        float gx = p0.x, gy = p0.y + H * 0.1f, gw = (p1.x - p0.x) / HALL_PICK_COLS, gh = (p1.y - gy - H * 0.05f) / rows_; const float kt = gh * 0.16f;
        for (int i = 0; i < HALL_FIGHTERS; i++) {
            float cx = gx + gw * (i % HALL_PICK_COLS), cy = gy + gh * (i / HALL_PICK_COLS);
            int on = i == g_tt_pick_at, chosen = !strcmp(g_tt_fighter, k_hall_fighters[i].id);
            ImVec2 c0(cx + gw * 0.03f, cy + gh * 0.04f), c1(cx + gw * 0.97f, cy + gh * 0.96f);
            hs_slant(dl, c0, c1, kt, on ? IM_COL32(255, 210, 90, 255) : IM_COL32(58, 64, 120, 255), on ? IM_COL32(220, 120, 30, 255) : IM_COL32(22, 24, 56, 255));
            if (!hs_slant_image(dl, ART_SQUARE, k_hall_fighters[i].id, c0, ImVec2(c1.x, c1.y - (c1.y - c0.y) * 0.2f), kt * 0.8f, IM_COL32(255, 255, 255, 255), 1.0f))
                hs_spinner(dl, ImVec2((c0.x + c1.x) * 0.5f, (c0.y + c1.y) * 0.4f), gh * 0.12f, IM_COL32(255, 255, 255, 120));
            hs_slant_edge(dl, c0, c1, kt, on ? white : chosen ? gold : IM_COL32(255, 255, 255, 60), on ? H * 0.004f : chosen ? H * 0.003f : H * 0.0015f);
            float fs = (c1.y - c0.y) * 0.16f; char nm[48]; snprintf(nm, sizeof nm, "%s", k_hall_fighters[i].name); { size_t L = strlen(nm); if (L > 2 && nm[L - 1] == '*') nm[L - 2] = 0; }
            hs_fit(cut, sizeof cut, f, fs, (c1.x - c0.x) * 0.92f, nm);
            dl->AddText(f, fs, ImVec2((c0.x + c1.x - hs_w(f, fs, cut)) * 0.5f, c1.y - fs * 1.15f), chosen ? gold : white, cut);
        }
        float bx2 = p0.x, by2 = p1.y + H * 0.005f; hs_button(dl, f, bs, &bx2, by2, "A", "Choose"); hs_button(dl, f, bs, &bx2, by2, "L/R", "Colour"); hs_button(dl, f, bs, &bx2, by2, "B", "Back");
    }
    if (g_tt_toast[0] && ImGui::GetTime() - g_tt_toast_t < 4.0) {
        float s = H * 0.026f;
        float tw = hs_w(f, s, g_tt_toast) + s * 2; ImVec2 a((W - tw) * 0.5f, H * 0.84f), b2((W + tw) * 0.5f, H * 0.84f + s * 1.9f);
        dl->AddRectFilled(a, b2, IM_COL32(16, 14, 36, 245), s * 0.5f); dl->AddRect(a, b2, amber, s * 0.5f, 0, H * 0.003f);
        dl->AddText(f, s, ImVec2(a.x + s, a.y + s * 0.45f), amber, g_tt_toast);
    }
}
