/* replay_screen.inc - (2026-12-05, owner: "dentro de Ranked Room haya un boton de replays que te lleve a otra pantalla en
 * donde esten guardadas todas las peleas solo para repetir y dentro de las peleas que podas ponerlo x2 x3 x4 y ponerle
 * pausa y retroceso") THE REPLAYS SCREEN and the bar shown while a replay plays. Included by menu.cpp after the Tournament
 * screen (the same hs_* helpers, the game's font and pictures). plan/replays.md.
 *
 * Every online fight of the group is kept on the server (tools/net/replays.py); run.py's replay agent answers this screen
 * through small files in the replays folder (replay.c rpl_dir): want_list.txt -> list.tsv / list_err.txt, want_get.txt ->
 * <id>.ssbr / get_err.txt. With no server (or no answer) the list is this PC's own files.
 *
 * Opened from the Ranked Room's screen (Y, while free). A: watch (the game goes from the main menu to the fight, played
 * from the file: replay.c), Y: search a player's name, X: the filters (2026-12-07, below), B: back to the Ranked Room. Down past the last row: older ones.
 * While a replay plays: A (or +) pause, Up (or R) faster (x2 x3 x4), Down (or L) slower, Left: back 15 s, Z / ZR (or ZL):
 * back 5 s (up to 30 s), hold B: leave. (2026-12-06: the D-pad, A and Z, which a GameCube pad has too.) At its end the screen comes back.
 * (2026-12-06) The takeover: Y plays player 1, X player 2 from that moment (this PC's pad, the other fighter keeps the
 * file's moves; net_session.c rbn_replay_takeover). Then every button is the fighter's but +: + pauses, and paused:
 * A (or +) goes on, Left back 15 s, Z back 5 s (the same moment tried again, still playing), hold B: leave. */
extern "C" {
const char *rpl_dir(void);
int rpl_play_start(const char *path, char *err, int n);
int rpl_play_take_done(void);
void rpl_play_pause(int on);
int rpl_play_paused(void);
void rpl_play_set_speed(int k);
int rpl_play_speed(void);
void rpl_play_quit(void);
int rpl_play_quitting(void);
int rpl_play_info(char names[2][32], long long *frames);
void rpl_play_rewind(int frames);
int rpl_play_desynced(void);
const char *rpl_play_file(void);
int rpl_play_can_rewind(void);
void rpl_play_takeover(int player);
int rpl_play_taken(void);
long long rpl_play_taken_at(void);
void rpl_play_back(void);
int rpl_play_again_pending(void);
int rpl_play_start_again(char *err, int n);
long long rpl_play_seeking(void);
long long rpl_play_countdown_ms(void);
int rpl_fadv_get(int *adv, int *attacker, int *kind);
int rpl_fadv_events(int after, int *seq, int *att, int *adv, int *approx, int max);
int rpl_play_go_shown(void);
int rpl_file_summary(const char *path, char names[2][32], uint32_t *frames, uint64_t *created, int *winner, int stocks[2], uint64_t chara[2]);
long long rbn_cur_frame(void);
int match_start_on_main_menu(void);
}
enum { RS_MAX = 300, RS_PAGE = 50 };
typedef struct {
    long long id;                                       /* the server's id; 0: a file of this PC only (path) */
    long long created; uint32_t frames; int winner, stocks[2];
    char name[2][32], fighter[2][24], stage[40], art[2][24];
    char path[300];
    int suspect;                                        /* (2026-12-06) it did not play as the fight did (here or on another PC): POSSIBLY CORRUPTED */
} RsRow;
static RsRow g_rs_rows[RS_MAX]; static int g_rs_n, g_rs_row, g_rs_more, g_rs_local;
static volatile LONG g_rs_q_busy, g_rs_q_done;          /* (g_rs_open: menu.cpp) */
static int g_rs_state;                                  /* 0 idle, 1 the list asked for, 2 a file asked for */
static ULONGLONG g_rs_t;                                /* when it was asked */
static long long g_rs_want;                             /* the replay asked for */
static char g_rs_q[48], g_rs_q_new[48], g_rs_msg[200];
static int g_rs_reopen;                                 /* a replay is over: the screen again once the main menu is up */
static ULONGLONG g_rs_b_t0;                             /* B held while a replay plays */
static int g_rs_flagged;                                /* it was seen to differ from the fight: marked once */
/* (2026-12-07, owner: "filtros que sean faciles de usar, por usuario, por personaje, por fecha y demas") THE FILTERS. X opens
 * the panel; Up / Down a row, Left / Right its value (held: it runs), A types a name (Player, Rival) or clears all, B closes
 * it and the list comes again with them. The player is the search's name (g_rs_q); every filter is of that player's side:
 *   Player / Rival   Any, Me (this PC's ranked name), the Custom Room's players, or a typed name
 *   Player's fighter / Rival's fighter   Any or one of the hall's fighters        Stage   Any or a legal stage
 *   When   any time, the last 24 hours, 7 days, 30 days          Result   any, the player won, the player lost
 * The server applies them (replays.py ReplayStore.list, through run.py: the third field of want_list.txt); with no server,
 * this PC's own files are filtered here (the stage is not in a file's summary: that filter is left out there). */
static int rs_has(const char *s, const char *q);
static char g_rf_vs[48];                                /* the rival's name ("" any) */
static int g_rf_fighter = -1, g_rf_ofighter = -1;      /* k_hall_fighters index, -1 any */
static int g_rf_stage = -1;                             /* k_hall_stages index (not Random), -1 any */
static int g_rf_days, g_rf_result;                      /* g_rf_days: index of k_rf_days; g_rf_result: 0 any, 1 won, 2 lost */
static int g_rf_open, g_rf_row, g_rf_dirty;             /* the panel shown; its row; something changed (the list again at its close) */
static int g_rs_q_for;                                  /* the keyboard types: 0 the player, 1 the rival */
static ULONGLONG g_rf_hold_t, g_rf_rep_t;               /* Left / Right held: when, the last step */
static const struct { int days; const char *name; } k_rf_days[] = {{0, "Any time"}, {1, "Last 24 hours"}, {7, "Last 7 days"}, {30, "Last 30 days"}};
#define RF_DAYS ((int)(sizeof k_rf_days / sizeof k_rf_days[0]))
static const char *const k_rf_result[3] = {"Any result", "The player won", "The player lost"};
enum { RF_PLAYER, RF_RIVAL, RF_FIGHTER, RF_OFIGHTER, RF_STAGE, RF_WHEN, RF_RESULT, RF_CLEAR, RF_ROWS };
static int rf_nstages(void) { int n = 0; for (int i = 0; i < HALL_STAGES; i++) if (strcmp(k_hall_stages[i].id, "random")) n = i + 1; return n; }
static int rf_active(void) { return g_rs_q[0] || g_rf_vs[0] || g_rf_fighter >= 0 || g_rf_ofighter >= 0 || g_rf_stage >= 0 || g_rf_days || g_rf_result; }
static void rf_clear(void) { g_rs_q[0] = g_rf_vs[0] = 0; g_rf_fighter = g_rf_ofighter = g_rf_stage = -1; g_rf_days = g_rf_result = 0; g_rf_dirty = 1; }
static void rf_summary(char *out, size_t n) {           /* "Ana vs Beto · Mario · Battlefield · Last 7 days · won" */
    size_t o = 0; out[0] = 0;
#define RF_ADD(...) do { if (o < n) { if (o) o += (size_t)snprintf(out + o, n - o, "  |  "); if (o < n) o += (size_t)snprintf(out + o, n - o, __VA_ARGS__); } } while (0)
    if (g_rs_q[0] && g_rf_vs[0]) RF_ADD("%s vs %s", g_rs_q, g_rf_vs); else if (g_rs_q[0]) RF_ADD("%s", g_rs_q); else if (g_rf_vs[0]) RF_ADD("against %s", g_rf_vs);
    if (g_rf_fighter >= 0) RF_ADD("as %s", k_hall_fighters[g_rf_fighter].name);
    if (g_rf_ofighter >= 0) RF_ADD("against %s", k_hall_fighters[g_rf_ofighter].name);
    if (g_rf_stage >= 0) RF_ADD("%s", k_hall_stages[g_rf_stage].name);
    if (g_rf_days) RF_ADD("%s", k_rf_days[g_rf_days].name);
    if (g_rf_result) RF_ADD("%s", g_rf_result == 1 ? "won" : "lost");
#undef RF_ADD
}
/* the names Left / Right goes through: "" (any), this PC's own, then the Custom Room's players (as the lobby gives them) */
static int rf_names(char out[][33], int max) {
    static NetHall h; net_hall_get(&h);
    int n = 0;
    if (n < max) out[n++][0] = 0;
    if (h.known) {
        const char *me = net_hall_name(&h, h.me);
        if (me && me[0] && n < max) snprintf(out[n++], 33, "%s", me);
        for (int i = 0; i < h.nmembers && n < max; i++) {
            const char *m = h.members[i].name; int dup = !m[0];
            for (int k = 1; k < n && !dup; k++) if (!_stricmp(out[k], m)) dup = 1;
            if (!dup) snprintf(out[n++], 33, "%s", m);
        }
    }
    return n;
}
static void rf_step_name(char *field, size_t fn, int dir) {
    static char names[NET_HALL_MEMBERS + 2][33];
    int n = rf_names(names, NET_HALL_MEMBERS + 2), at = -1;
    for (int i = 0; i < n; i++) if (!_stricmp(names[i], field)) { at = i; break; }
    at = at < 0 ? (dir > 0 ? 1 % n : 0) : (at + dir + n) % n;           /* (a typed name not in the list: the next one is Me / Any) */
    snprintf(field, fn, "%s", names[at]);
}
static void rf_step(int row, int dir) {                 /* Left (-1) / Right (+1) on a row */
    int ns = rf_nstages();
    switch (row) {
    case RF_PLAYER: rf_step_name(g_rs_q, sizeof g_rs_q, dir); break;
    case RF_RIVAL: rf_step_name(g_rf_vs, sizeof g_rf_vs, dir); break;
    case RF_FIGHTER: g_rf_fighter = (g_rf_fighter + 1 + dir + HALL_FIGHTERS + 1) % (HALL_FIGHTERS + 1) - 1; break;
    case RF_OFIGHTER: g_rf_ofighter = (g_rf_ofighter + 1 + dir + HALL_FIGHTERS + 1) % (HALL_FIGHTERS + 1) - 1; break;
    case RF_STAGE: g_rf_stage = (g_rf_stage + 1 + dir + ns + 1) % (ns + 1) - 1; break;
    case RF_WHEN: g_rf_days = (g_rf_days + dir + RF_DAYS) % RF_DAYS; break;
    case RF_RESULT: g_rf_result = (g_rf_result + dir + 3) % 3; break;
    default: return;
    }
    g_rf_dirty = 1;
}
/* the third field of want_list.txt: key=value pairs joined by \x1f (run.py replay_agent) */
static void rf_query(char *out, size_t n) {
    size_t o = 0; out[0] = 0;
#define RF_KV(k, v) do { if (o < n) o += (size_t)snprintf(out + o, n - o, "%s%s=%s", o ? "\x1f" : "", k, v); } while (0)
    if (g_rf_vs[0]) RF_KV("vs", g_rf_vs);
    if (g_rf_fighter >= 0) RF_KV("fighter", k_hall_fighters[g_rf_fighter].id);
    if (g_rf_ofighter >= 0) RF_KV("ofighter", k_hall_fighters[g_rf_ofighter].id);
    if (g_rf_stage >= 0) RF_KV("stage", k_hall_stages[g_rf_stage].id);
    if (g_rf_days) { char d[8]; snprintf(d, sizeof d, "%d", k_rf_days[g_rf_days].days); RF_KV("days", d); }
    if (g_rf_result) RF_KV("result", g_rf_result == 1 ? "won" : "lost");
#undef RF_KV
}
/* this PC's own file against the filters (no server): a side s, the player, for which all of them hold */
static int rf_local_ok(const RsRow *r, const uint64_t ch[2]) {
    if (g_rf_days && r->created < (long long)time(NULL) - (long long)k_rf_days[g_rf_days].days * 86400) return 0;
    for (int s = 0; s < 2; s++) {
        int o = 1 - s;
        if (g_rs_q[0] && !rs_has(r->name[s], g_rs_q)) continue;
        if (g_rf_vs[0] && !rs_has(r->name[o], g_rf_vs)) continue;
        if (g_rf_fighter >= 0 && tt_fighter_of(ch[s]) != g_rf_fighter) continue;
        if (g_rf_ofighter >= 0 && tt_fighter_of(ch[o]) != g_rf_ofighter) continue;
        if ((g_rf_result == 1 && r->winner != s) || (g_rf_result == 2 && r->winner != o)) continue;
        return 1;
    }
    return 0;
}

static int rs_has(const char *s, const char *q) {      /* q in s, case ignored (ASCII) */
    for (; *s; s++) { size_t k = 0; while (q[k] && s[k] && tolower((unsigned char)s[k]) == tolower((unsigned char)q[k])) k++; if (!q[k]) return 1; }
    return !q[0];
}
static void rs_path(char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s", rpl_dir(), name); }
static int rs_exists(const char *name) { char p[400]; rs_path(p, sizeof p, name); DWORD a = GetFileAttributesA(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static void rs_remove(const char *name) { char p[400]; rs_path(p, sizeof p, name); DeleteFileA(p); }
static int rs_write(const char *name, const char *text) {
    char p[400], t[420]; rs_path(p, sizeof p, name); snprintf(t, sizeof t, "%s.tmp", p);
    CreateDirectoryA(rpl_dir(), NULL);
    FILE *f = fopen(t, "wb"); if (!f) return 0;
    fputs(text, f); fclose(f);
    DeleteFileA(p); return MoveFileExA(t, p, 1) != 0;
}
static int rs_read(const char *name, char *out, size_t n) {
    char p[400]; rs_path(p, sizeof p, name);
    FILE *f = fopen(p, "rb"); if (!f) return -1;
    size_t k = fread(out, 1, n - 1, f); fclose(f); out[k] = 0;
    return (int)k;
}
static void rs_fighter(const char *hex, char *art, size_t n) {          /* a ui_chara value (hex) -> the picture's id */
    art[0] = 0;
    int i = tt_fighter_of(strtoull(hex, NULL, 16));
    if (i >= 0) snprintf(art, n, "%s", k_hall_fighters[i].id);
}
static void rs_ask_list(int older) {
    char t[320];
    if (!older) { g_rs_n = 0; g_rs_row = 0; g_rs_more = 0; g_rs_local = 0; }
    long long before = older && g_rs_n ? g_rs_rows[g_rs_n - 1].id : 0;
    rs_remove("list.tsv"); rs_remove("list_err.txt");
    char fq[200]; rf_query(fq, sizeof fq);              /* (2026-12-07) the filters: a third field (older run.py: ignored) */
    snprintf(t, sizeof t, "%lld\t%s\t%s", before, g_rs_q, fq);
    rs_write("want_list.txt", t);
    g_rs_state = 1; g_rs_t = GetTickCount64(); g_rs_msg[0] = 0;
    for (char *p = fq; *p; p++) if (*p == '\x1f') *p = ' ';
    printf("menu: replays: the list asked for (older than %lld, search \"%s\", filters \"%s\")\n", before, g_rs_q, fq); fflush(stdout);
}
static void rs_take_list(void) {                        /* list.tsv (replays.py ReplayStore.tsv) */
    static char buf[256 * 1024];
    if (rs_read("list.tsv", buf, sizeof buf) < 0) return;
    rs_remove("list.tsv");
    int got = 0;
    for (char *line = buf, *nx; line && *line; line = nx) {
        nx = strchr(line, '\n'); if (nx) *nx++ = 0;
        char *c[16]; int k = 0;
        for (char *p = line; k < 16; ) { c[k++] = p; char *tab = strchr(p, '\t'); if (!tab) break; *tab = 0; p = tab + 1; }
        if (k < 15 || g_rs_n >= RS_MAX) continue;
        RsRow *r = &g_rs_rows[g_rs_n++]; memset(r, 0, sizeof *r);
        r->id = atoll(c[0]); r->created = atoll(c[1]); r->frames = (uint32_t)atol(c[2]); r->winner = atoi(c[3]); r->stocks[0] = atoi(c[4]); r->stocks[1] = atoi(c[5]);
        snprintf(r->name[0], 32, "%s", c[6]); snprintf(r->name[1], 32, "%s", c[7]);
        snprintf(r->fighter[0], 24, "%s", c[8]); snprintf(r->fighter[1], 24, "%s", c[9]); snprintf(r->stage, sizeof r->stage, "%s", strcmp(c[10], "?") ? c[10] : "");
        rs_fighter(c[11], r->art[0], 24); rs_fighter(c[12], r->art[1], 24);
        { char bad[48]; snprintf(bad, sizeof bad, "%lld.ssbr.bad", r->id); r->suspect = (k >= 16 && c[15][0] == '1') || rs_exists(bad); }
        got++;
    }
    g_rs_more = got >= RS_PAGE; g_rs_state = 0;
    printf("menu: replays: %d in the list (%d new)\n", g_rs_n, got); fflush(stdout);
}
static void rs_list_local(const char *why) {            /* no server: this PC's own replays (newest first) */
    char pat[400]; rs_path(pat, sizeof pat, "*.ssbr");
    g_rs_n = 0; g_rs_row = 0; g_rs_more = 0; g_rs_local = 1; g_rs_state = 0;
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (g_rs_n >= RS_MAX) break;
            RsRow *r = &g_rs_rows[g_rs_n]; memset(r, 0, sizeof *r);
            rs_path(r->path, sizeof r->path, fd.cFileName);
            uint64_t ch[2], cr; uint32_t fr;
            if (!rpl_file_summary(r->path, r->name, &fr, &cr, &r->winner, r->stocks, ch)) continue;
            r->frames = fr; r->created = (long long)cr;
            if (!rf_local_ok(r, ch)) continue;          /* (2026-12-07) the player's name and the filters */
            { char bad[300]; snprintf(bad, sizeof bad, "%s.bad", fd.cFileName); r->suspect = rs_exists(bad); }
            for (int i = 0; i < 2; i++) { int fi = tt_fighter_of(ch[i]); if (fi >= 0) { snprintf(r->art[i], 24, "%s", k_hall_fighters[fi].id); snprintf(r->fighter[i], 24, "%s", k_hall_fighters[fi].name); } }
            g_rs_n++;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    for (int i = 1; i < g_rs_n; i++) for (int j = i; j > 0 && g_rs_rows[j].created > g_rs_rows[j - 1].created; j--) { RsRow t = g_rs_rows[j]; g_rs_rows[j] = g_rs_rows[j - 1]; g_rs_rows[j - 1] = t; }
    snprintf(g_rs_msg, sizeof g_rs_msg, "%s: the replays kept on this PC (%d).", why, g_rs_n);
    printf("menu: replays: %s: this PC's own files (%d)\n", why, g_rs_n); fflush(stdout);
}
static void rs_show(int on, const char *why) {
    if (on == (g_rs_open != 0)) return;
    InterlockedExchange(&g_rs_open, on ? 1 : 0);
    InterlockedExchange(&g_guard, 1);                    /* (closing: nothing reaches the game until every button is up) */
    if (!on) { g_closed_at = g_frame; g_rf_open = 0; }   /* (the filters stay for the next visit of this session) */
    if (on) rs_ask_list(0);
    printf("menu: replays screen %s (%s)\n", on ? "opened" : "closed", why); fflush(stdout);
}
static DWORD WINAPI rs_search_thread(LPVOID) {
    wchar_t out[48] = L"", init[48]; MultiByteToWideChar(CP_UTF8, 0, g_rs_q_for ? g_rf_vs : g_rs_q, -1, init, 48);
    int r = g_rs_q_for ? osk_run(L"Filter: the rival", L"The rival's name (empty: any rival)", init, 32, 0, 0, out)
                       : osk_run(L"Search replays", L"A player's name (empty: every replay)", init, 32, 0, 0, out);
    if (r == 1) WideCharToMultiByte(CP_UTF8, 0, out, -1, g_rs_q_new, sizeof g_rs_q_new, NULL, NULL);
    InterlockedExchange(&g_rs_q_done, r == 1 ? 1 : 2);
    InterlockedExchange(&g_rs_q_busy, 0);
    return 0;
}
static void rs_start(const RsRow *r) {
    char path[400], err[200];
    if (r->path[0]) snprintf(path, sizeof path, "%s", r->path);
    else { char nm[40]; snprintf(nm, sizeof nm, "%lld.ssbr", r->id); rs_path(path, sizeof path, nm); }
    if (!match_start_on_main_menu()) { snprintf(g_rs_msg, sizeof g_rs_msg, "A replay starts from the main menu: wait for it, then press A again."); return; }
    if (!rpl_play_start(path, err, sizeof err)) { snprintf(g_rs_msg, sizeof g_rs_msg, "Could not play it: %s.", err); return; }
    rs_show(0, "a replay starts");
}
/* (menu.cpp, every frame, before the Ranked Room's screen) 1 = this screen took the pads */
static int replay_screen_tick(uint64_t b, uint64_t down) {
    if (rpl_play_take_done()) g_rs_reopen = 1;
    if (g_rs_reopen && !rpl_play_active() && rpl_play_again_pending()) {      /* (2026-12-06) played again up to the frame it was taken over at */
        if (match_start_on_main_menu() && !g_open) { g_rs_reopen = 0; char err[200];
            if (!rpl_play_start_again(err, sizeof err)) { printf("menu: replay: not played again: %s\n", err); fflush(stdout); rs_show(1, "the replay could not be played again"); snprintf(g_rs_msg, sizeof g_rs_msg, "Could not play it again: %s.", err); } }
        return 0;
    }
    if (g_rs_reopen && !rpl_play_active() && match_start_on_main_menu() && !g_open) { g_rs_reopen = 0; rs_show(1, "the replay is over"); }
    {   /* (TEST ONLY) SSBU_REPLAY_TEST=<file>: played once from the main menu by itself; SSBU_REPLAY_TEST_ACTS=<frame>:<act>,...
         * acts: x1..x4 (speed), p<ms> (pause that long), r<frames> (back), q (leave) */
        static const char *rt = getenv("SSBU_REPLAY_TEST"); static int started; static ULONGLONG t0;
        if (rt && *rt && !started && match_start_on_main_menu() && !g_open && (!t0 || GetTickCount64() - t0 > 3000)) {
            if (!t0) t0 = GetTickCount64();
            else { char err[200]; started = rpl_play_start(rt, err, sizeof err); printf("replay test: start %s: %s\n", rt, started ? "ok" : err); fflush(stdout); }
        }
        static const char *acts = getenv("SSBU_REPLAY_TEST_ACTS"); static int ai; static ULONGLONG pause_until;
        if (acts && rpl_play_active() == 2) {
            long long cur = rbn_cur_frame();
            if (pause_until && GetTickCount64() >= pause_until) { pause_until = 0; rpl_play_pause(0); printf("replay test: pause over at %lld\n", cur); fflush(stdout); }
            const char *p = acts; for (int k = 0; k < ai && p; k++) { p = strchr(p, ','); if (p) p++; }
            long long af; char ac[16];
            if (p && *p && sscanf(p, "%lld:%15[^,]", &af, ac) == 2 && cur >= af && !pause_until) {
                ai++;
                if (ac[0] == 'x') rpl_play_set_speed(atoi(ac + 1));
                else if (ac[0] == 'p') { rpl_play_pause(1); pause_until = GetTickCount64() + (ULONGLONG)atoi(ac + 1); }
                else if (ac[0] == 'r') rpl_play_rewind(atoi(ac + 1));
                else if (ac[0] == 'q') rpl_play_quit();
                else if (ac[0] == 't') rpl_play_takeover(atoi(ac + 1) - 1);      /* t1 / t2: the takeover */
                else if (ac[0] == 'P') rpl_play_pause(1);       /* P / g: pause until g (acts go on while paused) */
                else if (ac[0] == 'g') rpl_play_pause(0);
                else if (ac[0] == 'b') rpl_play_back();         /* b: back to the frame it was taken over at */
                printf("replay test: %s at frame %lld\n", ac, cur); fflush(stdout);
            }
        }
    }
    if (rpl_play_active() == 2 && rpl_play_desynced() && !g_rs_flagged) {      /* (2026-12-06, owner) not as the fight was: marked */
        g_rs_flagged = 1;
        const char *fp_ = rpl_play_file(), *nm_ = fp_;
        for (const char *q_ = fp_; *q_; q_++) if (*q_ == '/' || *q_ == '\\') nm_ = q_ + 1;
        { char bad[620]; snprintf(bad, sizeof bad, "%s.bad", fp_); FILE *bf = fopen(bad, "wb"); if (bf) { fputs("it did not play as the fight did (checksums)\n", bf); fclose(bf); } }      /* this PC's list */
        long long id_ = 0; const char *p_ = nm_; while (*p_ >= '0' && *p_ <= '9') id_ = id_ * 10 + (*p_++ - '0');
        if (id_ > 0 && !strcmp(p_, ".ssbr")) { char sn[48]; snprintf(sn, sizeof sn, "suspect_%lld.txt", id_); rs_write(sn, "1\n"); }      /* the server (run.py) */
        for (int i = 0; i < g_rs_n; i++) if (g_rs_rows[i].id == id_ && id_ > 0) g_rs_rows[i].suspect = 1;
        printf("menu: replays: %s did not play as the fight did: marked POSSIBLY CORRUPTED%s\n", nm_, id_ > 0 ? " (here and on the server)" : " (here)"); fflush(stdout);
    }
    if (rpl_play_active() == 2) {                        /* the replay's bar: its keys */
        if (g_open) return 0;
        if (rpl_play_taken() && rpl_play_countdown_ms() > 0) {      /* (2026-12-06) the 3-2-1: the buttons are not read (hold B: leave) */
            if (b & BIT(B_B)) { if (!g_rs_b_t0) g_rs_b_t0 = GetTickCount64(); else if (GetTickCount64() - g_rs_b_t0 >= 2500 && !rpl_play_quitting()) { rpl_play_quit(); printf("menu: replay left (B held)\n"); fflush(stdout); } }
            else g_rs_b_t0 = 0;
            return 0;
        }
        if (rpl_play_taken()) {                          /* (2026-12-06) taken over: the pad is the fighter's; + pauses */
            if (!rpl_play_paused()) { if (down & BIT(B_PLUS)) { rpl_play_pause(1); printf("menu: replay (taken over) paused\n"); fflush(stdout); } g_rs_b_t0 = 0; return 0; }
            if (down & (BIT(B_A) | BIT(B_PLUS))) { rpl_play_pause(0); printf("menu: replay (taken over) goes on\n"); fflush(stdout); }
            if (down & BIT(B_Y)) { rpl_play_back(); printf("menu: replay (taken over): back to the frame it was taken at\n"); fflush(stdout); }      /* (2026-12-06) */
            if ((down & BIT(B_LEFT)) && rpl_play_can_rewind()) { rpl_play_rewind(15 * 60); printf("menu: replay (taken over): back 15 s\n"); fflush(stdout); }
            if ((down & (BIT(B_ZR) | BIT(B_ZL))) && rpl_play_can_rewind()) { rpl_play_rewind(5 * 60); printf("menu: replay (taken over): back 5 s\n"); fflush(stdout); }
            if (b & BIT(B_B)) { if (!g_rs_b_t0) g_rs_b_t0 = GetTickCount64(); else if (GetTickCount64() - g_rs_b_t0 >= 800 && !rpl_play_quitting()) { rpl_play_quit(); printf("menu: replay left (B held)\n"); fflush(stdout); } }
            else g_rs_b_t0 = 0;
            return 0;
        }
        if (rpl_play_seeking()) {                        /* (2026-12-06) going back to the frame it was taken over at: hold B only */
            if (b & BIT(B_B)) { if (!g_rs_b_t0) g_rs_b_t0 = GetTickCount64(); else if (GetTickCount64() - g_rs_b_t0 >= 800 && !rpl_play_quitting()) { rpl_play_quit(); printf("menu: replay left (B held)\n"); fflush(stdout); } }
            else g_rs_b_t0 = 0;
            return 0;
        }
        if (down & (BIT(B_Y) | BIT(B_X))) { int p_ = (down & BIT(B_Y)) ? 0 : 1; rpl_play_takeover(p_); printf("menu: replay: player %d taken over (%s)\n", p_ + 1, p_ ? "X" : "Y"); fflush(stdout); }
        /* (2026-12-06, owner: "que funcionen con un control de gamecube y pro") every key on the D-pad / A / Z, which every
         * pad has: a GameCube pad has no ZL, its Z is ZR, its L / R count only clicked all the way; the old keys stay too */
        if (down & (BIT(B_A) | BIT(B_PLUS))) { rpl_play_pause(!rpl_play_paused()); printf("menu: replay %s\n", rpl_play_paused() ? "paused" : "goes on"); fflush(stdout); }
        if (down & (BIT(B_UP) | BIT(B_R))) { rpl_play_set_speed(rpl_play_speed() + 1); printf("menu: replay x%d\n", rpl_play_speed()); fflush(stdout); }
        if (down & (BIT(B_DOWN) | BIT(B_L))) { rpl_play_set_speed(rpl_play_speed() - 1); printf("menu: replay x%d\n", rpl_play_speed()); fflush(stdout); }
        if ((down & BIT(B_LEFT)) && rpl_play_can_rewind()) { rpl_play_rewind(15 * 60); printf("menu: replay: back 15 s\n"); fflush(stdout); }      /* (2026-12-06, owner: "15 s antes") */
        if ((down & (BIT(B_ZR) | BIT(B_ZL))) && rpl_play_can_rewind()) { rpl_play_rewind(5 * 60); printf("menu: replay: back 5 s\n"); fflush(stdout); }
        if (b & BIT(B_B)) { if (!g_rs_b_t0) g_rs_b_t0 = GetTickCount64(); else if (GetTickCount64() - g_rs_b_t0 >= 800 && !rpl_play_quitting()) { rpl_play_quit(); printf("menu: replay left (B held)\n"); fflush(stdout); } }
        else g_rs_b_t0 = 0;
        return 0;                                        /* (the game's pads are the file's: nothing to keep from it) */
    }
    if (!g_rs_open) return 0;
    if (g_open) { rs_show(0, "F1 opened"); return 0; }
    LONG qd = InterlockedExchange(&g_rs_q_done, 0);
    if (qd == 1) {
        if (g_rs_q_for) snprintf(g_rf_vs, sizeof g_rf_vs, "%s", g_rs_q_new); else snprintf(g_rs_q, sizeof g_rs_q, "%s", g_rs_q_new);
        if (g_rf_open) g_rf_dirty = 1; else rs_ask_list(0);      /* (2026-12-07) typed in the filters' panel: the list at its close */
    }
    if (g_rs_q_busy) return 1;
    if (g_rf_open) {                                     /* (2026-12-07) the filters' panel */
        if (down & BIT(B_UP)) g_rf_row = (g_rf_row + RF_ROWS - 1) % RF_ROWS;
        if (down & BIT(B_DOWN)) g_rf_row = (g_rf_row + 1) % RF_ROWS;
        int dir = (down & BIT(B_LEFT)) ? -1 : (down & BIT(B_RIGHT)) ? 1 : 0;
        ULONGLONG t_ = GetTickCount64();
        if (dir) g_rf_hold_t = g_rf_rep_t = t_;
        else if ((b & (BIT(B_LEFT) | BIT(B_RIGHT))) && t_ - g_rf_hold_t > 350 && t_ - g_rf_rep_t > 70) { dir = (b & BIT(B_LEFT)) ? -1 : 1; g_rf_rep_t = t_; }      /* held: it runs */
        if (dir) rf_step(g_rf_row, dir);
        if (down & BIT(B_A)) {
            if (g_rf_row == RF_PLAYER || g_rf_row == RF_RIVAL) { g_rs_q_for = g_rf_row == RF_RIVAL; InterlockedExchange(&g_rs_q_busy, 1); CloseHandle(CreateThread(NULL, 0, rs_search_thread, NULL, 0, NULL)); }
            else if (g_rf_row == RF_CLEAR) rf_clear();
            else rf_step(g_rf_row, 1);
        }
        if (down & (BIT(B_B) | BIT(B_X))) {
            g_rf_open = 0;
            char s[200]; rf_summary(s, sizeof s);
            printf("menu: replays: filters closed (%s)%s\n", s[0] ? s : "none", g_rf_dirty ? ": the list again" : ""); fflush(stdout);
            if (g_rf_dirty) { g_rf_dirty = 0; rs_ask_list(0); }
        }
        return 1;
    }
    ULONGLONG now = GetTickCount64();
    if (g_rs_state == 1) {                               /* the list asked for */
        if (rs_exists("list.tsv")) rs_take_list();
        else if (rs_exists("list_err.txt")) { char e[120]; rs_read("list_err.txt", e, sizeof e); rs_remove("list_err.txt"); char w[160]; snprintf(w, sizeof w, "No list from the server (%s)", e); rs_list_local(w); }
        else if (now - g_rs_t > 8000) { rs_remove("want_list.txt"); rs_list_local("No answer from the server"); }
    } else if (g_rs_state == 2) {                        /* a replay asked for */
        char nm[40]; snprintf(nm, sizeof nm, "%lld.ssbr", g_rs_want);
        if (rs_exists(nm)) { g_rs_state = 0; for (int i = 0; i < g_rs_n; i++) if (g_rs_rows[i].id == g_rs_want) { rs_start(&g_rs_rows[i]); break; } }
        else if (rs_exists("get_err.txt")) { char e[120]; rs_read("get_err.txt", e, sizeof e); rs_remove("get_err.txt"); g_rs_state = 0; snprintf(g_rs_msg, sizeof g_rs_msg, "Could not download it (%s): press A to try again.", e); }
        else if (now - g_rs_t > 30000) { rs_remove("want_get.txt"); g_rs_state = 0; snprintf(g_rs_msg, sizeof g_rs_msg, "The download took too long: press A to try again."); }
        if (down & BIT(B_B)) { g_rs_state = 0; g_rs_msg[0] = 0; }
        return 1;
    }
    int rows = g_rs_n + (g_rs_more ? 1 : 0);
    if (rows) {
        if (down & BIT(B_UP)) g_rs_row = (g_rs_row + rows - 1) % rows;
        if (down & BIT(B_DOWN)) g_rs_row = (g_rs_row + 1) % rows;
        if (g_rs_row >= rows) g_rs_row = rows - 1;
    }
    if (down & BIT(B_A) && g_rs_state == 0 && rows) {
        if (g_rs_row >= g_rs_n) rs_ask_list(1);          /* "Older replays" */
        else {
            RsRow *r = &g_rs_rows[g_rs_row];
            char nm[40]; snprintf(nm, sizeof nm, "%lld.ssbr", r->id);
            if (r->path[0] || rs_exists(nm)) rs_start(r);
            else {
                char t[32]; snprintf(t, sizeof t, "%lld", r->id);
                rs_remove("get_err.txt"); rs_write("want_get.txt", t);
                g_rs_state = 2; g_rs_want = r->id; g_rs_t = now; g_rs_msg[0] = 0;
                printf("menu: replays: replay %lld asked for\n", r->id); fflush(stdout);
            }
        }
    }
    if (down & BIT(B_Y)) { g_rs_q_for = 0; InterlockedExchange(&g_rs_q_busy, 1); CloseHandle(CreateThread(NULL, 0, rs_search_thread, NULL, 0, NULL)); }
    if (down & BIT(B_X)) { g_rf_open = 1; g_rf_dirty = 0; printf("menu: replays: filters opened\n"); fflush(stdout); }      /* (2026-12-07) was: X = every replay (now: the panel's Clear all) */
    if (down & BIT(B_B)) {
        rs_show(0, "B");
        NetHall h; net_hall_get(&h);
        if (h.known && h.status == NET_HALL_IN) hall_screen_show(1, "back from the replays");
    }
    return 1;
}
static void rs_time(char *out, size_t n, long long frames) { long long s = frames / 60; snprintf(out, n, "%lld:%02lld", s / 60, s % 60); }
static void rs_when(char *out, size_t n, long long t) {
    time_t tt = (time_t)t; struct tm lt; time_t now = time(NULL);
    localtime_s(&lt, &tt);
    long long ago = (long long)(now - tt);
    if (ago < 3600) snprintf(out, n, "%lld min ago", ago < 60 ? 1 : ago / 60);
    else if (ago < 86400) snprintf(out, n, "%lld h ago", ago / 3600);
    else strftime(out, n, "%d/%m %H:%M", &lt);
}
static void draw_replay_bar(void) {                     /* while a replay plays: who, where, speed, keys */
    char names[2][32]; long long frames;
    if (g_open || !rpl_play_info(names, &frames)) return;
    ImGuiIO &io = ImGui::GetIO(); ImDrawList *dl = ImGui::GetForegroundDrawList(); ImFont *f = ImGui::GetFont();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    long long cur = rbn_cur_frame(); if (cur > frames) cur = frames;
    float y0 = H * 0.905f, y1 = H;
    dl->AddRectFilledMultiColor(ImVec2(0, y0), ImVec2(W, y1), IM_COL32(0, 0, 0, 60), IM_COL32(0, 0, 0, 60), IM_COL32(0, 0, 0, 215), IM_COL32(0, 0, 0, 215));
    char t[160], a[24], z[24]; rs_time(a, sizeof a, cur); rs_time(z, sizeof z, frames);
    float fs = H * 0.026f, x = W * 0.03f, ty = y0 + H * 0.012f;
    {   char rt_[32] = "REPLAY"; const char *fp_ = rpl_play_file(), *nm_ = fp_ ? fp_ : "";      /* (2026-12-07) "REPLAY #406": the server's number (<id>.ssbr) */
        for (const char *q_ = nm_; *q_; q_++) if (*q_ == '/' || *q_ == '\\') nm_ = q_ + 1;
        long long id_ = 0; const char *p_ = nm_; while (*p_ >= '0' && *p_ <= '9') id_ = id_ * 10 + (*p_++ - '0');
        if (id_ > 0 && !strcmp(p_, ".ssbr")) snprintf(rt_, sizeof rt_, "REPLAY #%lld", id_);
        hs_text(dl, f, fs, ImVec2(x, ty), IM_COL32(255, 205, 60, 255), rt_);
        x += hs_w(f, fs, rt_) + W * 0.015f; }
    snprintf(t, sizeof t, "%s  vs  %s", names[0][0] ? names[0] : "Player 1", names[1][0] ? names[1] : "Player 2");
    hs_text(dl, f, fs, ImVec2(x, ty), IM_COL32(245, 245, 250, 255), t);
    if (rpl_play_desynced() && !rpl_play_taken()) {      /* (2026-12-06) red, over the bar */
        const char *w_ = "POSSIBLY CORRUPTED: this replay does not play exactly as the real fight did";
        float s_ = H * 0.024f; hs_text(dl, f, s_, ImVec2((W - hs_w(f, s_, w_)) * 0.5f, y0 - H * 0.035f), IM_COL32(255, 80, 70, 255), w_);
    }
    const char *state = rpl_play_quitting() ? "Leaving..." : rpl_play_paused() ? "PAUSED" : "";
    if (rpl_play_seeking() && !rpl_play_quitting()) {    /* (2026-12-06) going back to the frame it was taken over at */
        char sk[24], w_[96]; rs_time(sk, sizeof sk, rpl_play_seeking()); snprintf(w_, sizeof w_, "Going back to %s...", sk);
        float s_ = H * 0.03f; hs_text(dl, f, s_, ImVec2((W - hs_w(f, s_, w_)) * 0.5f, y0 - H * 0.042f), IM_COL32(90, 220, 255, 255), w_);
    }
    char sp[16]; snprintf(sp, sizeof sp, "x%d", rpl_play_speed());
    {   /* (2026-12-06) the frame advantage (replay.c), top left, as the Training Modpack shows it: green +, red -, white 0 */
        int adv, att, kind, seq = rpl_fadv_get(&adv, &att, &kind);
        static int seen_seq; static ULONGLONG seen_t;
        if (seq != seen_seq) { seen_seq = seq; seen_t = GetTickCount64(); }
        if (seq) {
            int fresh = GetTickCount64() - seen_t < 1500;
            const char *an = names[att][0] ? names[att] : att ? "Player 2" : "Player 1", *dn = names[1 - att][0] ? names[1 - att] : att ? "Player 1" : "Player 2";
            char v_[24], l1[96], l2[96]; snprintf(v_, sizeof v_, "%+d", adv);
            snprintf(l1, sizeof l1, "%.16s %s", an, kind == 1 ? "on shield" : "on hit");
            snprintf(l2, sizeof l2, "(%.16s %+d)", dn, -adv);
            float x0 = W * 0.025f, y0f = H * 0.11f, s1 = H * 0.022f, s2 = H * 0.06f, pw = W * 0.2f, ph = H * 0.135f;
            dl->AddRectFilled(ImVec2(x0, y0f), ImVec2(x0 + pw, y0f + ph), IM_COL32(0, 0, 0, fresh ? 190 : 120), H * 0.01f);
            hs_text(dl, f, s1, ImVec2(x0 + W * 0.008f, y0f + H * 0.008f), IM_COL32(255, 205, 60, fresh ? 255 : 170), "FRAME ADVANTAGE");
            ImU32 vc = adv > 0 ? IM_COL32(40, 210, 60, 255) : adv < 0 ? IM_COL32(230, 40, 40, 255) : IM_COL32(245, 245, 250, 255);
            if (!fresh) vc = (vc & 0x00ffffff) | (190u << 24);
            hs_text(dl, f, s2, ImVec2(x0 + W * 0.008f, y0f + H * 0.032f), vc, v_);
            float tx = x0 + W * 0.016f + hs_w(f, s2, v_);
            hs_text(dl, f, s1, ImVec2(tx, y0f + H * 0.042f), IM_COL32(245, 245, 250, fresh ? 255 : 170), l1);
            hs_text(dl, f, s1, ImVec2(tx, y0f + H * 0.07f), IM_COL32(170, 175, 195, fresh ? 255 : 150), l2);
        } }
    {   /* (2026-12-06, owner: "deberian de verse todos los que se tocan el escudo ... numeritos un poco transparentes encima de
         * el escudo de cada quien") every hit on a shield: a small number on the shielding player's side (player 1 left,
         * player 2 right, over their damage), rising and fading in 1.6 s; the attacker's advantage, as frame data says it */
        enum { FN = 12 }; static struct { int on, adv, approx, side; ULONGLONG t; } fl[FN]; static int last;
        int sq[8], at_[8], av[8], ap[8], n = rpl_fadv_events(last, sq, at_, av, ap, 8);
        ULONGLONG now = GetTickCount64();
        for (int i = 0; i < n; i++) { last = sq[i]; int s_ = 0; for (int j = 1; j < FN; j++) if (!fl[j].on || fl[j].t < fl[s_].t) s_ = j;
            fl[s_].on = 1; fl[s_].adv = av[i]; fl[s_].approx = ap[i]; fl[s_].side = 1 - at_[i]; fl[s_].t = now; }
        for (int j = 0; j < FN; j++) {
            if (!fl[j].on) continue;
            float age = (float)(now - fl[j].t) / 1600.0f; if (age >= 1.0f) { fl[j].on = 0; continue; }
            int stack = 0; for (int q = 0; q < FN; q++) if (q != j && fl[q].on && fl[q].side == fl[j].side && fl[q].t > fl[j].t) stack++;
            char v_[24]; int ax_ = fl[j].approx & 15, hx_ = fl[j].approx >> 4;      /* (several touches of one string: one number, "x<touches>") */
            if (hx_ > 1) snprintf(v_, sizeof v_, "%s%+d x%d", ax_ == 1 ? ">=" : ax_ == 2 ? "<=" : "", fl[j].adv, hx_);
            else snprintf(v_, sizeof v_, "%s%+d", ax_ == 1 ? ">=" : ax_ == 2 ? "<=" : "", fl[j].adv);
            float s_ = H * 0.05f, x_ = W * (fl[j].side ? 0.66f : 0.34f) - hs_w(f, s_, v_) * 0.5f + (stack % 2 ? W * 0.03f : 0.0f), y_ = H * (0.74f - 0.06f * age) - stack * H * 0.035f;
            int a_ = (int)(215.0f * (age < 0.7f ? 1.0f : (1.0f - age) / 0.3f));
            ImU32 c_ = fl[j].adv > 0 ? IM_COL32(60, 230, 80, a_) : fl[j].adv < 0 ? IM_COL32(255, 70, 60, a_) : IM_COL32(245, 245, 250, a_);
            hs_text_outline(dl, f, s_, ImVec2(x_, y_), c_, IM_COL32(0, 0, 0, a_ * 3 / 4), v_);
        } }
    int tk = rpl_play_taken();
    {   long long cd = tk ? rpl_play_countdown_ms() : 0;      /* (2026-12-06) the takeover's 3-2-1, then GO! */
        if (cd > 0 || (tk && rpl_play_go_shown())) {
            char n_[8]; if (cd > 0) snprintf(n_, sizeof n_, "%lld", (cd + 999) / 1000); else snprintf(n_, sizeof n_, "GO!");
            float s_ = H * 0.22f; ImVec2 at_((W - hs_w(f, s_, n_)) * 0.5f, H * 0.33f);
            hs_text_outline(dl, f, s_, at_, cd > 0 ? IM_COL32(255, 255, 255, 255) : IM_COL32(90, 220, 255, 255), IM_COL32(10, 10, 40, 255), n_);
            if (cd > 0) { const char *h_ = "Hold what you want to do: it counts at GO";
                float s2 = H * 0.032f; hs_text(dl, f, s2, ImVec2((W - hs_w(f, s2, h_)) * 0.5f, H * 0.33f + s_ * 1.05f), IM_COL32(245, 245, 250, 255), h_); }
        } }
    if (tk) {                                            /* (2026-12-06) taken over: who this pad plays; the time from the start */
        const char *nm = names[tk - 1][0] ? names[tk - 1] : tk == 1 ? "Player 1" : "Player 2";
        char w_[120]; snprintf(w_, sizeof w_, "YOU PLAY %s", nm);
        float s_ = H * 0.03f; hs_text(dl, f, s_, ImVec2((W - hs_w(f, s_, w_)) * 0.5f, y0 - H * 0.042f), IM_COL32(90, 220, 255, 255), w_);
        long long now_ = rbn_cur_frame(); rs_time(a, sizeof a, now_);
        snprintf(t, sizeof t, "%s   %s", a, state);
        hs_text(dl, f, fs, ImVec2(W * 0.97f - hs_w(f, fs, t), ty), IM_COL32(245, 245, 250, 255), t);
        float bx = W * 0.03f, by = y0 + H * 0.06f, bs = H * 0.022f;
        if (!rpl_play_paused()) { hs_button(dl, f, bs, &bx, by, "+", "Pause (go back, leave)"); return; }
        hs_button(dl, f, bs, &bx, by, "A", "Play");
        {   char bk[64], tm[24]; rs_time(tm, sizeof tm, rpl_play_taken_at()); snprintf(bk, sizeof bk, "Back to %s (watch it again)", tm);      /* (2026-12-06) */
            hs_button(dl, f, bs, &bx, by, "Y", bk); }
        if (rpl_play_can_rewind()) { hs_button(dl, f, bs, &bx, by, "Left", "Back 15 s"); hs_button(dl, f, bs, &bx, by, "Z", "Back 5 s"); }
        hs_button(dl, f, bs, &bx, by, "B", "Hold to leave");
        return;
    }
    snprintf(t, sizeof t, "%s / %s   %s   %s", a, z, sp, state);
    hs_text(dl, f, fs, ImVec2(W * 0.97f - hs_w(f, fs, t), ty), IM_COL32(245, 245, 250, 255), t);
    float px0 = W * 0.03f, px1 = W * 0.97f, py = y0 + H * 0.05f;      /* the time line */
    dl->AddRectFilled(ImVec2(px0, py), ImVec2(px1, py + H * 0.006f), IM_COL32(255, 255, 255, 50), H * 0.003f);
    dl->AddRectFilled(ImVec2(px0, py), ImVec2(px0 + (px1 - px0) * (frames ? (float)cur / frames : 0), py + H * 0.006f), IM_COL32(255, 191, 64, 255), H * 0.003f);
    float bx = px0, by = y0 + H * 0.072f, bs = H * 0.022f;
    hs_button(dl, f, bs, &bx, by, "A", rpl_play_paused() ? "Play" : "Pause");
    hs_button(dl, f, bs, &bx, by, "Up", "Faster");
    hs_button(dl, f, bs, &bx, by, "Down", "Slower");
    if (rpl_play_can_rewind()) { hs_button(dl, f, bs, &bx, by, "Left", "Back 15 s"); hs_button(dl, f, bs, &bx, by, "Z", "Back 5 s"); }
    {   char y_[48], x_[48];                             /* (2026-12-06) the takeover */
        snprintf(y_, sizeof y_, "Play as %.14s", names[0][0] ? names[0] : "Player 1"); snprintf(x_, sizeof x_, "Play as %.14s", names[1][0] ? names[1] : "Player 2");
        hs_button(dl, f, bs, &bx, by, "Y", y_); hs_button(dl, f, bs, &bx, by, "X", x_); }
    hs_button(dl, f, bs, &bx, by, "B", "Hold to leave");
}
/* (2026-12-07) the filters' panel, over the list: one row a filter, "<  value  >", the fighters with their picture */
static void draw_replay_filters(ImDrawList *dl, ImFont *f, float W, float H) {
    const ImU32 white = IM_COL32(245, 245, 250, 255), dim = IM_COL32(160, 165, 185, 255), amber = IM_COL32(255, 205, 60, 255);
    float px = W * 0.2f, pw = W * 0.6f, py = H * 0.16f, rh = H * 0.072f, ph = rh * RF_ROWS + H * 0.1f;
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H * 0.918f), IM_COL32(0, 0, 0, 120));
    hs_slant(dl, ImVec2(px, py), ImVec2(px + pw, py + ph), H * 0.012f, IM_COL32(30, 28, 62, 245), IM_COL32(20, 18, 44, 245));
    hs_slant_edge(dl, ImVec2(px, py), ImVec2(px + pw, py + ph), H * 0.012f, IM_COL32(110, 96, 200, 255), H * 0.002f);
    hs_text(dl, f, H * 0.036f, ImVec2(px + pw * 0.04f, py + H * 0.02f), amber, "FILTERS");
    static const char *const labels[RF_ROWS] = {"Player", "Rival", "Player's fighter", "Rival's fighter", "Stage", "When", "Result", ""};
    for (int i = 0; i < RF_ROWS; i++) {
        float y = py + H * 0.08f + i * rh, fs = H * 0.028f, ty = y + (rh - fs) * 0.5f;
        int sel = g_rf_row == i;
        if (sel) hs_slant(dl, ImVec2(px + pw * 0.02f, y + rh * 0.06f), ImVec2(px + pw * 0.98f, y + rh * 0.94f), H * 0.01f, IM_COL32(120, 70, 215, 255), IM_COL32(80, 40, 160, 255));
        if (i == RF_CLEAR) {
            const char *c = rf_active() ? "Clear all filters" : "Clear all filters (none on)";
            hs_text(dl, f, fs, ImVec2(px + (pw - hs_w(f, fs, c)) * 0.5f, ty), rf_active() ? white : dim, c);
            continue;
        }
        hs_text(dl, f, fs, ImVec2(px + pw * 0.05f, ty), sel ? white : dim, labels[i]);
        char v[80]; const char *art = NULL; int any = 0;
        switch (i) {
        case RF_PLAYER: any = !g_rs_q[0]; snprintf(v, sizeof v, "%s", any ? "Any" : g_rs_q); break;
        case RF_RIVAL: any = !g_rf_vs[0]; snprintf(v, sizeof v, "%s", any ? "Any" : g_rf_vs); break;
        case RF_FIGHTER: any = g_rf_fighter < 0; snprintf(v, sizeof v, "%s", any ? "Any" : k_hall_fighters[g_rf_fighter].name); if (!any) art = k_hall_fighters[g_rf_fighter].id; break;
        case RF_OFIGHTER: any = g_rf_ofighter < 0; snprintf(v, sizeof v, "%s", any ? "Any" : k_hall_fighters[g_rf_ofighter].name); if (!any) art = k_hall_fighters[g_rf_ofighter].id; break;
        case RF_STAGE: any = g_rf_stage < 0; snprintf(v, sizeof v, "%s", any ? "Any" : k_hall_stages[g_rf_stage].name); break;
        case RF_WHEN: any = !g_rf_days; snprintf(v, sizeof v, "%s", k_rf_days[g_rf_days].name); break;
        default: any = !g_rf_result; snprintf(v, sizeof v, "%s%s", k_rf_result[g_rf_result], g_rf_result && !g_rs_q[0] ? " (choose a Player)" : ""); break;
        }
        char fit[80]; hs_fit(fit, sizeof fit, f, fs, pw * 0.38f, v);
        float vx1 = px + pw * 0.93f, vw = hs_w(f, fs, fit), vx0 = vx1 - vw;
        if (art) { float sq = rh * 0.8f; float ax = vx0 - sq - pw * 0.015f; hs_slant_image(dl, ART_SQUARE, art, ImVec2(ax, y + rh * 0.1f), ImVec2(ax + sq, y + rh * 0.9f), 0, IM_COL32(255, 255, 255, 255)); }
        hs_text(dl, f, fs, ImVec2(vx0, ty), any ? dim : amber, fit);
        if (sel) { hs_text(dl, f, fs, ImVec2(px + pw * 0.45f, ty), white, "<"); hs_text(dl, f, fs, ImVec2(px + pw * 0.955f, ty), white, ">"); }
    }
    float bx = W * 0.035f, by = H * 0.955f, bs = H * 0.026f;
    hs_button(dl, f, bs, &bx, by, "Up/Down", "Choose");
    hs_button(dl, f, bs, &bx, by, "Left/Right", "Change (hold: fast)");
    if (g_rf_row == RF_PLAYER || g_rf_row == RF_RIVAL) hs_button(dl, f, bs, &bx, by, "A", "Type a name");
    else if (g_rf_row == RF_CLEAR) hs_button(dl, f, bs, &bx, by, "A", "Clear all");
    hs_button(dl, f, bs, &bx, by, "B", "Done: show the replays");
}
static void draw_replay_screen(void) {
    draw_replay_bar();
    if (!g_rs_open) return;
    ImGuiIO &io = ImGui::GetIO(); ImDrawList *dl = ImGui::GetForegroundDrawList(); ImFont *f = ImGui::GetFont();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const ImU32 white = IM_COL32(245, 245, 250, 255), dim = IM_COL32(160, 165, 185, 255), amber = IM_COL32(255, 205, 60, 255), gold = IM_COL32(255, 191, 64, 255),
                panel = IM_COL32(30, 28, 62, 235), edge = IM_COL32(110, 96, 200, 255), sel_fill = IM_COL32(120, 70, 215, 255);
    hs_background(dl, W, H);
    hs_text_outline(dl, f, H * 0.07f, ImVec2(W * 0.035f, H * 0.04f), white, IM_COL32(110, 0, 10, 255), "REPLAYS");
    {   char t[260], s[200]; rf_summary(s, sizeof s);      /* (2026-12-07) the filters in use */
        if (s[0]) snprintf(t, sizeof t, "Filters: %s", s); else snprintf(t, sizeof t, "%s", g_rs_local ? "The fights kept on this PC" : "Every online fight of the group, newest first");
        char fit[260]; hs_fit(fit, sizeof fit, f, H * 0.028f, W * 0.93f, t);
        hs_text(dl, f, H * 0.028f, ImVec2(W * 0.035f, H * 0.125f), s[0] ? amber : dim, fit); }
    const float lx = W * 0.035f, lw = W * 0.93f, rh = H * 0.082f, gap = H * 0.008f, top = H * 0.175f;
    int rows = g_rs_n + (g_rs_more ? 1 : 0), show = 8, first = g_rs_row >= show - 1 ? g_rs_row - (show - 2) : 0;
    if (first > rows - show) first = rows - show > 0 ? rows - show : 0;
    for (int v = 0; v < show && first + v < rows; v++) {
        int i = first + v, sel = g_rs_row == i;
        float y = top + v * (rh + gap);
        hs_slant(dl, ImVec2(lx, y), ImVec2(lx + lw, y + rh), H * 0.012f, sel ? sel_fill : panel, sel ? IM_COL32(80, 40, 160, 255) : IM_COL32(20, 18, 44, 235));
        hs_slant_edge(dl, ImVec2(lx, y), ImVec2(lx + lw, y + rh), H * 0.012f, sel ? white : edge, sel ? H * 0.004f : H * 0.0015f);
        float fs = H * 0.03f, ty = y + (rh - fs) * 0.5f;
        if (i >= g_rs_n) { hs_text(dl, f, fs, ImVec2(lx + lw * 0.03f, ty), white, g_rs_state == 1 ? "Loading..." : "Older replays..."); continue; }
        const RsRow *r = &g_rs_rows[i];
        float sq = rh * 0.86f, sx = lx + lw * 0.02f, sy = y + (rh - sq) * 0.5f;
        for (int p = 0; p < 2; p++) {                    /* the two fighters' pictures, the winner's name in gold */
            float px = sx + p * (lw * 0.43f);
            if (!r->art[p][0] || !hs_slant_image(dl, ART_SQUARE, r->art[p], ImVec2(px, sy), ImVec2(px + sq, sy + sq), 0, IM_COL32(255, 255, 255, 255)))
                dl->AddRectFilled(ImVec2(px, sy), ImVec2(px + sq, sy + sq), IM_COL32(60, 60, 90, 255));
            char nm[64]; hs_fit(nm, sizeof nm, f, fs, lw * 0.25f, r->name[p]);
            hs_text(dl, f, fs, ImVec2(px + sq + lw * 0.012f, y + rh * 0.14f), r->winner == p ? gold : white, nm);
            char sub[64];
            if (r->stocks[p] >= 0 && r->winner >= 0) snprintf(sub, sizeof sub, "%s   %d stock%s left", r->fighter[p], r->stocks[p], r->stocks[p] == 1 ? "" : "s");
            else snprintf(sub, sizeof sub, "%s", r->fighter[p]);
            hs_text(dl, f, H * 0.021f, ImVec2(px + sq + lw * 0.012f, y + rh * 0.56f), dim, sub);
            if (p == 0) hs_text(dl, f, H * 0.03f, ImVec2(sx + lw * 0.395f, ty), amber, "VS");
        }
        char when[40], len_[24], t[120]; rs_when(when, sizeof when, r->created); rs_time(len_, sizeof len_, r->frames);
        snprintf(t, sizeof t, "%s", r->stage[0] ? r->stage : "");
        hs_text(dl, f, H * 0.024f, ImVec2(lx + lw * 0.985f - hs_w(f, H * 0.024f, t), y + rh * 0.14f), white, t);
        if (r->suspect) {                                /* (2026-12-06) left of the stage, red */
            const char *sx_ = "POSSIBLY CORRUPTED"; float ss_ = H * 0.02f;
            hs_text(dl, f, ss_, ImVec2(lx + lw * 0.985f - hs_w(f, H * 0.024f, t) - hs_w(f, ss_, sx_) - lw * 0.02f, y + rh * 0.16f), IM_COL32(255, 80, 70, 255), sx_);
        }
        if (r->id > 0) snprintf(t, sizeof t, "#%lld   %s   %s", r->id, len_, when);      /* (2026-12-07, owner: the match number, to find the one an analysis names) */
        else snprintf(t, sizeof t, "%s   %s", len_, when);
        hs_text(dl, f, H * 0.021f, ImVec2(lx + lw * 0.985f - hs_w(f, H * 0.021f, t), y + rh * 0.56f), dim, t);
    }
    const char *st = g_rs_msg;
    if (g_rs_q_busy) st = "Type a player's name on the keyboard...";
    else if (g_rs_state == 1 && !g_rs_n) st = "Asking the server for the replays...";
    else if (g_rs_state == 2) st = "Downloading the replay... (B: stop)";
    else if (!st[0] && !g_rs_n) st = rf_active() ? "No replays with these filters: press X to change them." : "No replays yet: every online fight is kept here when it ends.";
    if (g_rf_open && !g_rs_q_busy) st = "";
    if (st[0]) { float s = H * 0.026f; hs_text(dl, f, s, ImVec2((W - hs_w(f, s, st)) * 0.5f, H * 0.87f), amber, st); }
    dl->AddRectFilledMultiColor(ImVec2(0, H * 0.918f), ImVec2(W, H), IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 200), IM_COL32(0, 0, 0, 200));
    float bx = W * 0.035f, by = H * 0.955f, bs = H * 0.026f;
    if (g_rf_open) draw_replay_filters(dl, f, W, H);
    else {
        hs_button(dl, f, bs, &bx, by, "A", "Watch");
        hs_button(dl, f, bs, &bx, by, "X", rf_active() ? "Filters (on)" : "Filters");
        hs_button(dl, f, bs, &bx, by, "Y", "Search a player");
        hs_button(dl, f, bs, &bx, by, "B", "Back");
    }
    if (g_rs_state == 2 || (g_rs_state == 1 && !g_rs_n)) hs_spinner(dl, ImVec2(W * 0.5f, H * 0.8f), H * 0.02f, gold);
}
