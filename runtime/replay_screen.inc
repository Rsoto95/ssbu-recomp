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
 * from the file: replay.c), Y: search a player's name, B: back to the Ranked Room. Down past the last row: older ones.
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
    char t[100];
    if (!older) { g_rs_n = 0; g_rs_row = 0; g_rs_more = 0; g_rs_local = 0; }
    long long before = older && g_rs_n ? g_rs_rows[g_rs_n - 1].id : 0;
    rs_remove("list.tsv"); rs_remove("list_err.txt");
    snprintf(t, sizeof t, "%lld\t%s", before, g_rs_q);
    rs_write("want_list.txt", t);
    g_rs_state = 1; g_rs_t = GetTickCount64(); g_rs_msg[0] = 0;
    printf("menu: replays: the list asked for (older than %lld, search \"%s\")\n", before, g_rs_q); fflush(stdout);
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
            if (g_rs_q[0] && !rs_has(r->name[0], g_rs_q) && !rs_has(r->name[1], g_rs_q)) continue;
            r->frames = fr; r->created = (long long)cr;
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
    if (!on) g_closed_at = g_frame;
    if (on) rs_ask_list(0);
    printf("menu: replays screen %s (%s)\n", on ? "opened" : "closed", why); fflush(stdout);
}
static DWORD WINAPI rs_search_thread(LPVOID) {
    wchar_t out[48] = L"", init[48]; MultiByteToWideChar(CP_UTF8, 0, g_rs_q, -1, init, 48);
    int r = osk_run(L"Search replays", L"A player's name (empty: every replay)", init, 32, 0, 0, out);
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
    if (qd == 1) { snprintf(g_rs_q, sizeof g_rs_q, "%s", g_rs_q_new); rs_ask_list(0); }
    if (g_rs_q_busy) return 1;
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
    if (down & BIT(B_Y)) { InterlockedExchange(&g_rs_q_busy, 1); CloseHandle(CreateThread(NULL, 0, rs_search_thread, NULL, 0, NULL)); }
    if (down & BIT(B_X)) { if (g_rs_q[0]) { g_rs_q[0] = 0; rs_ask_list(0); } }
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
    hs_text(dl, f, fs, ImVec2(x, ty), IM_COL32(255, 205, 60, 255), "REPLAY");
    x += hs_w(f, fs, "REPLAY") + W * 0.015f;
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
static void draw_replay_screen(void) {
    draw_replay_bar();
    if (!g_rs_open) return;
    ImGuiIO &io = ImGui::GetIO(); ImDrawList *dl = ImGui::GetForegroundDrawList(); ImFont *f = ImGui::GetFont();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const ImU32 white = IM_COL32(245, 245, 250, 255), dim = IM_COL32(160, 165, 185, 255), amber = IM_COL32(255, 205, 60, 255), gold = IM_COL32(255, 191, 64, 255),
                panel = IM_COL32(30, 28, 62, 235), edge = IM_COL32(110, 96, 200, 255), sel_fill = IM_COL32(120, 70, 215, 255);
    hs_background(dl, W, H);
    hs_text_outline(dl, f, H * 0.07f, ImVec2(W * 0.035f, H * 0.04f), white, IM_COL32(110, 0, 10, 255), "REPLAYS");
    {   char t[120];
        if (g_rs_q[0]) snprintf(t, sizeof t, "Fights of \"%s\"", g_rs_q); else snprintf(t, sizeof t, "%s", g_rs_local ? "The fights kept on this PC" : "Every online fight of the group, newest first");
        hs_text(dl, f, H * 0.028f, ImVec2(W * 0.035f, H * 0.125f), dim, t); }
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
        snprintf(t, sizeof t, "%s   %s", len_, when);
        hs_text(dl, f, H * 0.021f, ImVec2(lx + lw * 0.985f - hs_w(f, H * 0.021f, t), y + rh * 0.56f), dim, t);
    }
    const char *st = g_rs_msg;
    if (g_rs_q_busy) st = "Type a player's name on the keyboard...";
    else if (g_rs_state == 1 && !g_rs_n) st = "Asking the server for the replays...";
    else if (g_rs_state == 2) st = "Downloading the replay... (B: stop)";
    else if (!st[0] && !g_rs_n) st = g_rs_q[0] ? "No replays of that player." : "No replays yet: every online fight is kept here when it ends.";
    if (st[0]) { float s = H * 0.026f; hs_text(dl, f, s, ImVec2((W - hs_w(f, s, st)) * 0.5f, H * 0.87f), amber, st); }
    dl->AddRectFilledMultiColor(ImVec2(0, H * 0.918f), ImVec2(W, H), IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 200), IM_COL32(0, 0, 0, 200));
    float bx = W * 0.035f, by = H * 0.955f, bs = H * 0.026f;
    hs_button(dl, f, bs, &bx, by, "A", "Watch");
    hs_button(dl, f, bs, &bx, by, "Y", "Search a player");
    if (g_rs_q[0]) hs_button(dl, f, bs, &bx, by, "X", "Every replay");
    hs_button(dl, f, bs, &bx, by, "B", "Back");
    if (g_rs_state == 2 || (g_rs_state == 1 && !g_rs_n)) hs_spinner(dl, ImVec2(W * 0.5f, H * 0.8f), H * 0.02f, gold);
}
