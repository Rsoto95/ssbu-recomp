/* match_start.c - start a Smash fight straight from the main menu, with no menus walked (research, 2026-12-04).
 *
 * SSBU_MATCH_START=1 (or =<n>): once the main menu is up, the game is asked for Smash exactly as its own main menu asks
 * when the Smash button is pressed, and Smash then skips its Rules / Stage / Character screens and goes straight to the
 * fight. The fighters and the stage are the ones of SSBU_DEBUG_MATCH (debug_mode.c), or the save's when it is not set.
 * n = how many sequence updates (about one a frame) after the main menu appears; 1 = the default, 120 (2 s).
 * The main menu's Spirits button opens the Custom Room page instead (menu.cpp; SSBU_CUSTOM_ROOM=0: Spirits as before),
 * and the hall (net_relay.c) starts its fights with match_start_now / match_start_again.
 * SSBU_SCENE_TRACE=1: every scene request of the game is logged ([scene] lines), with or without the start.
 * Tested from the main menu only (runs s11 and s18 of plan\scene_research\NOTAS.md). From inside another mode (Spirits)
 * Smash opens fine without the jump, but with it the game closed: left out on purpose (the main menu is the use).
 *
 * How the game changes scenes (13.0.5 addresses in the notes; the ones below are 13.0.4, GA() maps them):
 *  - A scene is asked for BY NAME and queued on a request list. Its owner object keeps the list at OWNER_REQUESTS and
 *    takes the requests from the list's END: FN_SCENE_ASK_NEXT queues what runs next, FN_SCENE_ASK_LAST queues behind
 *    everything else. x0 = the list, x1 = the name, x2 = the asking scene's name, x3 = an optional parameter object.
 *    A name is {u32 hash (FNV-like: 0x811c9dc5, then * 0x89 ^ byte), u32 length, char[64]}.
 *  - FN_SCENE_END(owner, 0) ends the owner's current scene; the owner then runs its next request. BootSequenceScene does
 *    exactly that after asking for the menu (13.0.5 0x7102359548).
 *  - The root owner is the one BootSequenceScene is asked from (it is x19 of that request); the main menu runs under it
 *    as "MenuSequenceScene", and Smash replaces it as "MeleeNormalSequenceScene" ("MenuSequenceScene" again behind it,
 *    to come back to: the main menu queues the same pair, 13.0.5 0x710235f968).
 *  - Smash (MeleeNormalSequenceScene) is a state machine: FN_SMASH_STEP reads it at SMASH_MACHINE; a state is asked for
 *    by writing its number in a slot, and the step then runs that state's handler. Asking for SMASH_INGAME_CALL where it
 *    asks for SMASH_RULES skips the three select screens; IngameCallSequenceScene builds the players from the select
 *    screens' panels and asks for "MeleeScene", the fight.
 *  - With no select screen run, player 1's panel is empty and the rule is a 2:30 timed fight with items: both are filled
 *    by match_start_fix_panel (called by debug_mode.c's record hook) with what a select screen leaves there. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "runtime.h"
#include "hostrt.h"
#include "gfx_options.h"

int hook_install(uint64_t addr, void (*repl)(Ctx *, void *), void *user, ImportFn *orig);    /* fighter_sdk\hook_host.c */

/* ---- the game's functions (13.0.4; their 13.0.5 counterparts are in hostrt.c g_code_13_0_5) */
#define FN_SCENE_ASK_NEXT   0x7103726120ULL   /* queue a scene request at the list's end: it runs next */
#define FN_SCENE_ASK_LAST   0x7103725c90ULL   /* queue a scene request at the list's front: it runs after the others */
#define FN_SCENE_END        0x7103726540ULL   /* (owner, 0): the owner's current scene ends; its next request runs */
#define FN_SEQUENCE_UPDATE  0x71022defb0ULL   /* a sequence scene's update (its step, then its own requests): a place on the game's thread, every frame */
#define FN_SMASH_STEP       0x7102337060ULL   /* MeleeNormalSequenceScene's step (vtable method #12) */
#define MATCH_BLOCK         GA(0x71052c41b0ULL)   /* the game's match set-up: rule header, players at + 0x588 */

/* ---- the scene objects */
#define OWNER_REQUESTS      0x20    /* owner: its request list */
#define LIST_COUNT          0x10    /* request list: how many requests are queued */
#define NAME_SIZE           0x48    /* a scene name: hash, length, 64 chars */

/* ---- Smash's state machine (the scene + SMASH_MACHINE -> machine) */
#define SMASH_MACHINE       0xe8
#define MACHINE_HANDLERS    0x30    /* + 0x10 * state: the state's handler (pointer to member) */
#define MACHINE_ASKED       0xd0    /* + 4 * [MACHINE_ASKED_AT]: the state asked for */
#define MACHINE_ASKED_AT    0x11c
#define MACHINE_CURRENT     0x120
enum { SMASH_RULES = 2, SMASH_SPECIAL = 3, SMASH_STAGE = 4, SMASH_CHARA = 5, SMASH_INGAME_CALL = 6, SMASH_RESULTS = 7, SMASH_STATES = 10 };

/* ---- a player's panel state (what the select screens leave, read by the record builder; debug_mode.c PANEL notes) */
#define PANEL_RULE_KIND     0x05    /* u8: 0 timed, 1 stock */
#define PANEL_NUMBER        0x70    /* u32: player number, 1.. */
#define PANEL_SLOT_KIND     0x74    /* u32: 3 on a select screen's player (meaning not known) */
#define PANEL_TYPE          0x78    /* u32: 0 human, 3 none (an empty panel) */
#define PANEL_TEAM          0x7c
#define PANEL_COLOUR        0x90    /* u8 */
#define PANEL_CONTROLLER    0x210   /* u32: controller slot */
#define PANEL_PROFILE       0x214   /* u32: 1 on a select screen's player 1 */
#define PANEL_NAME_TAG      0x450   /* u8 */
#define PANEL_COPY          0x298   /* a second copy of number, slot kind, type, team (+ 0, 4, 8, 0xc) */
#define PANEL_TYPE_NONE     3

/* ---- the match block's rule header: what a Rules screen leaves (the save of test_saves: stocks, 7:00, items off);
 * without one the header says 2:30 timed with items (runs A / B, plan\scene_research\ruleA.txt / ruleB.txt) */
#define RULE_TIME_FRAMES    0x48    /* u32: 7:00 = 25200 */
#define RULE_STOCKS         0x4c    /* u32 */
#define RULE_ITEMS          0x54    /* u32: items appear, 0 = off */
#define RULE_ITEM_SWITCHES  0x58    /* 10 bytes, 0 = off */

static ImportFn g_orig_ask_next, g_orig_ask_last, g_orig_sequence_update, g_orig_smash_step;
static uint64_t g_root_owner, g_root_requests;        /* seen when BootSequenceScene is asked for */
static enum { MS_OFF, MS_WAITING, MS_COUNTING, MS_ASKED, MS_JUMPED, MS_DONE } g_state;
static volatile long long g_count, g_wait = 120;
static volatile int g_again;                          /* the hall's rematch: Smash's next Stage screen is skipped too */
static volatile int g_home, g_home_now;               /* (2026-12-05) the room was left: at Smash's next Stage screen, back to the main menu */
static int g_trace, g_hooks_on;
static char g_last_scene[64];                         /* the last scene asked for (game thread) */

static int safe_read(uint64_t addr, void *buf, size_t n) {
    SIZE_T got = 0;
    if (addr < 0x10000) return 0;
    return ReadProcessMemory(GetCurrentProcess(), (const void *)(uintptr_t)addr, buf, n, &got) && got == n;
}
static uint64_t sr64(uint64_t a) { uint64_t v = 0; return safe_read(a, &v, 8) ? v : 0; }

static void name_read(uint64_t p, char *out, size_t n) {
    out[0] = 0; if (!p) return;
    uint32_t len = rd32(p + 4); if (len > 63) len = 63; if (len + 1 > n) len = (uint32_t)n - 1;
    for (uint32_t k = 0; k < len; k++) { uint8_t ch = rd8(p + 8 + k); out[k] = ch >= 0x20 && ch < 0x7f ? (char)ch : '?'; }
    out[len] = 0;
}
static void name_write(uint64_t at, const char *name) {
    uint32_t h = 0x811c9dc5u, n = (uint32_t)strlen(name);
    for (uint32_t k = 0; k < n; k++) h = (h * 0x89u) ^ (uint8_t)name[k];
    wr32(at, h); wr32(at + 4, n);
    for (uint32_t k = 0; k < 64; k++) wr8(at + 8 + k, k < n ? (uint8_t)name[k] : 0);
}

/* SSBU_SCENE_TRACE=1: one line per request, with the guest's callers (its frame records) */
static void trace_request(Ctx *c, const char *how) {
    static long long n;
    if (!g_trace) return;
    char to[64], from[64], chain[200] = ""; size_t o = 0; uint64_t fp = c->x[29];
    name_read(c->x[1], to, sizeof to); name_read(c->x[2], from, sizeof from);
    for (int k = 0; fp && k < 6 && o < sizeof chain - 20; k++) {
        uint64_t lr = sr64(fp + 8), up = sr64(fp);
        if (!lr) break;
        o += (size_t)snprintf(chain + o, sizeof chain - o, " %llx", (unsigned long long)lr);
        if (up <= fp) break;
        fp = up;
    }
    printf("[scene] #%lld %s: \"%s\" asked by \"%s\" (list %llx, parameter %llx; callers%s)\n", ++n, how, to, from,
           (unsigned long long)c->x[0], (unsigned long long)c->x[3], chain);
    fflush(stdout);
}
static void on_request(Ctx *c) {
    char to[64]; name_read(c->x[1], to, sizeof to);
    memcpy(g_last_scene, to, sizeof g_last_scene);
    if (!strcmp(to, "MainMenuScene")) { g_again = 0; g_home = 0; g_home_now = 0; }
    if (g_trace && !strcmp(to, "MeleeScene")) { uint64_t sel = GA(0x71053097c0ULL); uint32_t cur = 0, sid = 0; uint64_t ui = 0; safe_read(GA(0x7105309968ULL), &cur, 4); if (cur > 2) cur = 0;
        safe_read(sel + 0x20ull * cur, &ui, 8); safe_read(MATCH_BLOCK + 0x420, &sid, 4);      /* (trace) the stage of this fight: its ui_stage choice and the stage id the game made of it */
        printf("[scene] the fight's stage: ui_stage %016llx, stage id 0x%x (match block + 0x420)%c", (unsigned long long)ui, sid, 10);
        for (int o = 0; o < 0x70; o += 16) { uint8_t b[16] = {0}; safe_read(MATCH_BLOCK + (uint64_t)o, b, 16);      /* (trace) the rule header */
            printf("[scene] rule +%03x", o); for (int k = 0; k < 16; k++) printf(" %02x", b[k]); printf("%c", 10); } }      /* (a rematch asked for and never played: forgotten at the main menu) */
    if (!strcmp(to, "BootSequenceScene") && sr64(c->x[19] + OWNER_REQUESTS) == c->x[0]) { g_root_owner = c->x[19]; g_root_requests = c->x[0]; }
    if (!strcmp(to, "MainMenuScene") && g_state == MS_WAITING) {
        g_state = MS_COUNTING; g_count = 0;
        printf("[match start] main menu up: Smash in %lld updates\n", g_wait); fflush(stdout);
    }
}
/* (2026-12-04, owner: "the Spirits button becomes Custom Room") the main menu's Spirits button asks for
 * "MenuSequenceScene" (to come back to) and then "SpiritsOrganizationSequenceScene" (run s19). The second is not queued:
 * the menu ends and the queued "MenuSequenceScene" brings the main menu back, and the Custom Room page opens over it
 * (menu.cpp). SSBU_CUSTOM_ROOM=0: Spirits as before. */
static int custom_room_button(Ctx *c) {
    char to[64], from[64];
    const char *e = getenv("SSBU_CUSTOM_ROOM");
    if (e && e[0] == '0') return 0;
    name_read(c->x[1], to, sizeof to); name_read(c->x[2], from, sizeof from);
    if (strncmp(to, "Spirits", 7) || !strstr(to, "SequenceScene") || strcmp(from, "MenuSequenceScene")) return 0;   /* (SpiritsOrganizationSequenceScene from the main menu; any Spirits* sequence, in case another save or the online menu asks another one) */
    int menu_custom_room_open(void);                    /* menu.cpp (menu_stub.c: 0, no menu: Spirits stays) */
    if (!menu_custom_room_open()) return 0;
    printf("[match start] the Spirits button: the Custom Room page instead (Spirits not started)\n"); fflush(stdout);
    return 1;
}
/* (2026-12-05, owner: "below Ranked Match there is Local Wireless: it should say Tournament") the side panel's Local
 * Wireless item asks for "MenuSequenceScene" and then "LocalSequenceScene" (run pl, SSBU_SCENE_TRACE): the second is not
 * queued, the main menu comes back and the Tournament screen opens over it (menu.cpp). SSBU_TOURNEY_BUTTON=0: Local
 * Wireless as before. */
static int tourney_button(Ctx *c) {
    char to[64], from[64];
    const char *e = getenv("SSBU_TOURNEY_BUTTON");
    if (e && e[0] == '0') return 0;
    name_read(c->x[1], to, sizeof to); name_read(c->x[2], from, sizeof from);
    if (strcmp(to, "LocalSequenceScene") || strcmp(from, "MenuSequenceScene")) return 0;
    int menu_tourney_open(void);                        /* menu.cpp (menu_stub.c: 0, no menu: Local Wireless stays) */
    if (!menu_tourney_open()) return 0;
    printf("[match start] the Local Wireless item: the Tournament screen instead (Local Wireless not started)%c", 10); fflush(stdout);
    return 1;
}
/* (2026-12-06) a button taken over (Spirits -> Custom Room, Local Wireless -> Tournament) leaves the main menu up: the scene
 * it asked for is forgotten, or match_start_on_main_menu() said no ("Go back to the main menu first" on a Tournament Ready) */
/* (2026-12-06, owner: "on the main menu the game goes to a waiting screen and starts a fight by itself: it gets in the way
 * of starting a fight") left alone on the main menu, the game asks for "TitleScene" (the title), and the title then for
 * "HowToPlayScene" (its demo fight) (run with SSBU_SCENE_TRACE). When no button or stick was touched for 15 s that title
 * is the main menu again (a B press back to the title is a press: the title as before). SSBU_IDLE_DEMO=1: as before. */
static int idle_title(Ctx *c) {
    const char *e = getenv("SSBU_IDLE_DEMO");
    if (e && e[0] == '1') return 0;
    char to[64]; name_read(c->x[1], to, sizeof to);
    if (strcmp(to, "TitleScene") || strcmp(g_last_scene, "MainMenuScene")) return 0;
    unsigned long long nnhid_idle_ms(void); unsigned long long idle = nnhid_idle_ms();
    if (idle < 15000) return 0;
    Ctx k = *c;
    uint64_t sp = (c->x[31] - 0x800) & ~15ull;
    name_write(sp + 0x100, "MainMenuScene");
    k.x[31] = sp; k.x[1] = sp + 0x100; k.x[3] = 0;
    printf("[match start] the main menu was left alone (%llu s without a press): the main menu again, not the title and its demo fight (SSBU_IDLE_DEMO=1: as before)%c", idle / 1000, 10); fflush(stdout);
    trace_request(&k, "next (ours)"); on_request(&k);
    g_orig_ask_next(&k);
    return 1;
}
static void ask_next_hook(Ctx *c, void *user) {
    char was[sizeof g_last_scene]; memcpy(was, g_last_scene, sizeof was);
    (void)user;
    if (g_root_owner && idle_title(c)) return;
    trace_request(c, "next"); on_request(c);
    if (custom_room_button(c) || tourney_button(c)) { memcpy(g_last_scene, was, sizeof g_last_scene); return; }
    g_orig_ask_next(c);
}
static void ask_last_hook(Ctx *c, void *user) { (void)user; trace_request(c, "last"); on_request(c); g_orig_ask_last(c); }

/* a request of ours on the root list, made on a stack area below the game's live frames */
static void ask_root(Ctx *c, const char *name, int next) {
    Ctx k = *c;
    uint64_t sp = (c->x[31] - 0x800) & ~15ull;
    name_write(sp + 0x100, name); name_write(sp + 0x100 + NAME_SIZE, "MenuSequenceScene");
    k.x[31] = sp; k.x[0] = g_root_requests; k.x[1] = sp + 0x100; k.x[2] = sp + 0x100 + NAME_SIZE; k.x[3] = 0;
    trace_request(&k, next ? "next (ours)" : "last (ours)");
    if (next) g_orig_ask_next(&k); else g_orig_ask_last(&k);
}
static void start_smash(Ctx *c) {
    if (!g_root_owner) { printf("[match start] the root scene owner was not seen: not started\n"); g_state = MS_DONE; fflush(stdout); return; }
    wr8(MATCH_BLOCK, 0);                                  /* melee mode 0, as Smash from the main menu starts */
    if (!sr64(g_root_requests + LIST_COUNT)) ask_root(c, "MenuSequenceScene", 0);    /* behind Smash: back to the menu */
    ask_root(c, "MeleeNormalSequenceScene", 1);
    {   Ctx k = *c; k.x[31] = (c->x[31] - 0x800) & ~15ull; k.x[0] = g_root_owner; k.x[1] = 0;
        call_guest(&k, GA(FN_SCENE_END)); }               /* the main menu ends; Smash runs */
    g_state = MS_ASKED;
    printf("[match start] Smash asked for, the main menu ended\n"); fflush(stdout);
}
static void sequence_update_hook(Ctx *c, void *user) {
    (void)user;
    g_orig_sequence_update(c);
    if (g_state == MS_COUNTING && ++g_count >= g_wait) start_smash(c);
    if (g_home_now && g_root_owner) {                   /* (2026-12-05) the room was left: Smash ends, the menu queued behind it comes back */
        g_home_now = 0;
        if (!sr64(g_root_requests + LIST_COUNT)) ask_root(c, "MenuSequenceScene", 0);
        Ctx k = *c; k.x[31] = (c->x[31] - 0x800) & ~15ull; k.x[0] = g_root_owner; k.x[1] = 0;
        call_guest(&k, GA(FN_SCENE_END));
        if (g_state != MS_WAITING) g_state = MS_DONE;     /* (2026-12-08, GLOW ON: "the match does not load") the hall's next fight asked meanwhile (match_start_now, still on the way back) is kept: it starts at the main menu; it was dropped here and the game stayed on the menu */
        printf("[match start] the Custom Room was left: Smash ended, back to the main menu\n"); fflush(stdout);
    }
}

static void smash_step_hook(Ctx *c, void *user) {
    (void)user;
    uint64_t m = rd64(c->x[0] + SMASH_MACHINE);
    uint32_t at = m ? rd32(m + MACHINE_ASKED_AT) : 99;
    if (at < 20) {
        uint64_t slot = m + MACHINE_ASKED + 4ull * at;
        uint32_t asked = rd32(slot), cur = rd32(m + MACHINE_CURRENT);
        if (asked != cur) {
            if (g_state == MS_ASKED && asked == SMASH_RULES && getenv("SSBU_MATCH_START_HOME_TEST")) {      /* (TEST ONLY) Smash ended at its first screen, as after a hall's match */
                g_state = MS_DONE; g_home_now = 1;
                printf("[match start] (test) Smash's first screen: back to the main menu%c", 10); fflush(stdout);
            } else if (g_state == MS_ASKED && asked == SMASH_RULES) {
                wr32(slot, SMASH_INGAME_CALL); asked = SMASH_INGAME_CALL; g_state = MS_JUMPED;
                printf("[match start] Smash's Rules / Stage / Character screens skipped: straight to the fight\n"); fflush(stdout);
            } else if (g_home && asked == SMASH_STAGE) {           /* (2026-12-05) the room was left: not this screen, the main menu */
                g_home = 0; g_home_now = 1;
            } else if (g_again && asked == SMASH_STAGE) {          /* after the results: the hall's rematch */
                wr32(slot, SMASH_INGAME_CALL); asked = SMASH_INGAME_CALL; g_again = 0; g_state = MS_JUMPED;
                printf("[match start] rematch: Smash's Stage / Character screens skipped: straight to the next fight\n"); fflush(stdout);
            } else if (g_state == MS_JUMPED && cur == SMASH_INGAME_CALL) {            /* the fight is over (results) */
                g_state = MS_DONE;
                if (getenv("SSBU_MATCH_START_AGAIN")) { g_again = 1; printf("[match start] (test) rematch asked, as the hall does after a match\n"); fflush(stdout); }
            }
            if (g_trace) { printf("[scene] Smash state %d -> %u\n", (int)cur, asked); fflush(stdout); }
        }
    }
    g_orig_smash_step(c);
}

/* debug_mode.c's record hook, for each player's panel before the game reads it: in the fight started here (no select
 * screen ran) player 1's empty panel becomes a human on controller slot 0, the rule header a Rules screen's with
 * `stock` stocks (3 when 0), and each player's rule a stock rule. 1 = the panel was changed from empty to a player. */
int match_start_fix_panel(uint64_t panel, int idx, int stock) {
    if (g_state != MS_JUMPED) return 0;
    int filled = 0;
    if (stock <= 0) stock = 3;
    if (idx == 0) {
        uint64_t r = MATCH_BLOCK;
        /* the fields a Rules screen left that the empty header had not (meaning of + 2 / 0x14 / 0x1a / 0x1e / 0x28 / 0x29 / 0x62 not known) */
        wr8(r + 0x02, 1); wr8(r + 0x14, 1); wr8(r + 0x1a, 0); wr8(r + 0x1e, 1); wr8(r + 0x28, 0); wr8(r + 0x29, 0); wr8(r + 0x62, 0x80);
        /* (2026-12-04) the bytes a title-screen DEMO fight leaves in the header (+0x00 0x1e, +0x0e 0, +0x10 0, +0x12 1, +0x1f 1):
         * a fight that kept them was a demo: 15 s long, over at the first button, no sound. As the Rules screen has them (ruleA.txt): */
        wr8(r + 0x00, 0); wr8(r + 0x0e, 1); wr8(r + 0x10, 1); wr8(r + 0x12, 0); wr8(r + 0x1f, 0);
        wr32(r + RULE_TIME_FRAMES, 25200); wr32(r + RULE_STOCKS, (uint32_t)stock); wr32(r + RULE_ITEMS, 0);
        for (int k = 0; k < 10; k++) wr8(r + RULE_ITEM_SWITCHES + (uint64_t)k, 0);
        if (rd32(panel + PANEL_TYPE) == PANEL_TYPE_NONE) {
            wr32(panel + PANEL_NUMBER, 1); wr32(panel + PANEL_SLOT_KIND, 3); wr32(panel + PANEL_TYPE, 0); wr32(panel + PANEL_TEAM, 0);
            wr32(panel + PANEL_CONTROLLER, 0); wr32(panel + PANEL_PROFILE, 1); wr8(panel + PANEL_NAME_TAG, 1); wr8(panel + PANEL_COLOUR, 0);
            wr32(panel + PANEL_COPY, 1); wr32(panel + PANEL_COPY + 4, 3); wr32(panel + PANEL_COPY + 8, 0); wr32(panel + PANEL_COPY + 0xc, 0);
            filled = 1;
        }
        {   int net_hall_ctl(void); int pc = net_hall_ctl();      /* (2026-12-04) the controls (name-tag profile) chosen in the hall's screen */
            if (pc >= 0) { wr32(panel + PANEL_PROFILE, (uint32_t)pc); wr8(panel + PANEL_NAME_TAG, 1); printf("[match start] player 1's controls: name-tag profile %d (the hall's choice)\n", pc); } }
        printf("[match start] rules: %d stock(s), 7:00, items off; player 1 %s\n", stock, filled ? "made a human on controller 1" : "as the save had it");
        fflush(stdout);
    }
    if (idx < 2 && rd8(panel + PANEL_RULE_KIND) == 0) wr8(panel + PANEL_RULE_KIND, 1);
    return filled;
}
/* The hall (net_relay.c), any thread. 1 = taken: the game is on the main menu and Smash's fight starts at its next
 * update (or already does); 0 = not possible from here (not on the main menu, or the hooks are off): the caller walks the
 * menus as before. In an online match the fight's set-up then waits in the rollback handshake for the rival. */
int match_start_now(void) {
    if (!g_hooks_on || !g_root_owner) return 0;
    {   const char *e = getenv("SSBU_MATCH_START"); if (e && e[0] == '0') return 0; }
    {   int rbn_on(void); if (!rbn_on()) return 0; }   /* (no rollback in this run: the hall's match would have no fighters; the menus are walked as before) */      /* (=0: the hall walks the menus as before, for comparisons) */
    if (g_state == MS_COUNTING || g_state == MS_ASKED || g_state == MS_JUMPED) return 1;
    if (g_home || g_home_now) {                         /* (2026-12-05) on its way back to the main menu after a match: the fight starts once it is there */
        g_wait = 1; g_count = 0; g_state = MS_WAITING;
        printf("[match start] asked by the hall on the way back to the main menu: Smash's fight once it is up\n"); fflush(stdout);
        return 1;
    }
    if (strcmp(g_last_scene, "MainMenuScene")) return 0;
    g_wait = 1; g_count = 0; g_state = MS_COUNTING;
    printf("[match start] asked by the hall: Smash's fight from the main menu\n"); fflush(stdout);
    return 1;
}
/* The hall, after a match: when Smash leaves the results for its Stage screen, it goes straight to the next fight (and
 * its handshake) instead. 1 = taken. */
/* (2026-12-05, owner: "leaving the Custom Room must clear everything and take you to the main menu") any thread: no rematch;
 * a game away from the main menu (in Smash: its fight, results or screens) goes back to it at Smash's next Stage screen.
 * SSBU_HALL_HOME=0: off (the Stage screen shows, as before). */
void match_start_home(void) {
    g_again = 0;
    if (g_state == MS_WAITING) { g_state = MS_DONE; printf("[match start] the room was left: the hall's next fight asked before is dropped%c", 10); }     /* (2026-12-08) */
    const char *e = getenv("SSBU_HALL_HOME");
    if ((e && e[0] == '0') || !g_hooks_on || !g_root_owner || !strcmp(g_last_scene, "MainMenuScene")) return;
    g_home = 1;
    printf("[match start] the Custom Room was left: back to the main menu after this fight\n"); fflush(stdout);
}
/* (2026-12-05, owner: "leaving the room puts you in a random fight: it must take you to the main menu at once"; option 1)
 * after a hall's match the game goes back to the main menu (not straight into the next fight's handshake, where it had to
 * play a fight to get out): the hall's screen is over it, and the next fight starts from there when both are ready
 * (match_start_now). SSBU_HALL_HOME=0: as before (the rematch skips the Stage screen, the game waits in the next fight). */
int match_start_home_pending(void) { return g_home || g_home_now; }
int match_start_on_main_menu(void) { return g_root_owner && !strcmp(g_last_scene, "MainMenuScene") && !g_home && !g_home_now && g_state != MS_COUNTING && g_state != MS_ASKED; }      /* (2026-12-05) the Tournament screen opens here by itself */
int match_start_back(void) {
    int match_start_again(void);
    const char *e = getenv("SSBU_HALL_HOME");
    if ((e && e[0] == '0') || !g_hooks_on || !g_root_owner) return match_start_again();
    g_again = 0; g_home = 1;
    printf("[match start] the hall's match is over: back to the main menu after the results (the next fight starts from there)\n"); fflush(stdout);
    return 1;
}
int match_start_again(void) {
    if (!g_hooks_on) return 0;
    g_again = 1;
    printf("[match start] asked by the hall: the rematch skips the Stage / Character screens\n"); fflush(stdout);
    return 1;
}
int match_start_wanted(void) { const char *e = getenv("SSBU_MATCH_START"); return e && atoi(e) > 0; }

void match_start_init(void) {
    const char *t = getenv("SSBU_SCENE_TRACE");
    g_trace = t && t[0] == '1';
    if (match_start_wanted()) { long long n = atoll(getenv("SSBU_MATCH_START")); if (n > 1) g_wait = n; g_state = MS_WAITING; }
    {   const char *e = getenv("SSBU_CUSTOM_ROOM");     /* (the Spirits button is the Custom Room's: the hooks are on for everyone; =0 and nothing else asked: none) */
        if (e && e[0] == '0' && !g_trace && g_state == MS_OFF && !gfx_hall()) return; }
    int a = hook_install(GA(FN_SCENE_ASK_NEXT), ask_next_hook, NULL, &g_orig_ask_next);
    int b = hook_install(GA(FN_SCENE_ASK_LAST), ask_last_hook, NULL, &g_orig_ask_last);
    int s = hook_install(GA(FN_SMASH_STEP), smash_step_hook, NULL, &g_orig_smash_step);
    int u = hook_install(GA(FN_SEQUENCE_UPDATE), sequence_update_hook, NULL, &g_orig_sequence_update);
    g_hooks_on = a > 0 && b > 0 && s > 0 && u > 0;          /* (hook_install: 0 = not installed) the hall's start needs all four */
    printf("[match start] %s%s: hooks on the scene requests %d / %d, Smash's step %d, the sequence update %d\n",
           g_state == MS_WAITING ? "on (Smash from the main menu)" : "ready for the Custom Room / hall", g_trace ? ", scene trace on" : "", a, b, s, u);
    fflush(stdout);
}
