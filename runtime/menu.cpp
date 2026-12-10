/* U1: the in-game settings menu, in the style of Ship of Harkinian (the Ocarina of Time PC port): Dear ImGui (MIT,
 * reference\upstream\imgui-1.91.9b) drawn over the game's picture. Design, keys, proofs: plan\phases\U1_settings_menu.md.
 *
 * Open / close: F1 on the keyboard; on a controller the Home / Guide button (like the Switch's HOME menu), or the
 * Capture / Share button; + or Esc also close it. Those two buttons never reach the game while the menu exists (nnpad_sdl.c).
 * While it is open the game gets nothing from the real pads and keyboard
 * (nnhid.c asks menu_input_blocked), and after it closes, nothing until every pad button is released.
 * The game is not paused: it keeps running under the menu (a fight goes on; the players' inputs are held).
 *
 * Threads: the window thread (display.c wndproc) queues mouse and key messages here; the render thread (nvn_vk_menu.c,
 * included by nvn_vk_draw.c) calls menu_frame once per presented frame: the ImGui frame is built and drawn there.
 * Settings are written to config\graphics.ini (gfx_ini_set), the keyboard bindings to controllers.ini (nnpad_sdl.c),
 * the add-on content list to config\dlc.txt. Each control says whether it acts at once [live] or at the next start [restart].
 *
 * Log page: the runtime's own output, read back from the file stdout is redirected to (gioca.bat, the test runners):
 * the last LOG_MAX lines in memory, a filter, auto-scroll, "Export log" (logs\ssbu_log_<time>.txt beside the exe, then the
 * folder is opened in Explorer: from that button only). Stats overlay (F2 or the menu; graphics.ini stats_overlay):
 * frames per second, frame time, the online state of net_stats.h, run-ahead.
 *
 * Off unless SSBU_MENU=1 or graphics.ini menu = on (SSBU_MENU=0 wins). SSBU_MENU_TEST=<presented frame>: the test hook
 * (opens the menu, changes frame_time_overlay through the same code as the control, pictures of the Graphics and Log
 * pages and of the stats overlay with the menu closed, read back from the swapchain image into BMPs; "menu: test:" lines). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include <float.h>
#include <time.h>
#ifdef _WIN32
#include <shellapi.h>
#include <psapi.h>
#else
/* U2 (plan\phases\U2_menu_linux.md): Linux and macOS. The window is SDL's (display.c): its events reach the menu through
 * an SDL event watch (menu_sdl_attach) instead of window messages, and the few calls SDL wants on the window's thread
 * (text input on / off, the clipboard) are made by that thread (menu_sdl_service). The drawing is the same Vulkan pass
 * (nvn_vk_menu.c). Text boxes for a controller player: the in-game keyboard (osk.c); the desktop's prompt is the fallback. */
#include <SDL3/SDL.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <spawn.h>
#ifdef __APPLE__
#include <sys/param.h>
#include <mach-o/dyld.h>
#else
#include <link.h>
#endif
extern char **environ;
#endif
#include "imgui.h"
#include "net_stats.h"
#include "inflate_mini.h"
#include "rank_badges.h"             /* (2026-12-01) the rank emblems' pictures (media/ranks; tools/make_rank_badges.py) */
extern "C" int online_menu_status(int *players, int *ms, int *narenas, char codes[][6], int *members, int *most, int cap);   /* online_menu.inc (nnnet.c) */
extern "C" const char *online_menu_server(void);
typedef struct { int number; uint32_t gid; char code[6]; int members, most, n; int seat[8]; char name[8][11]; } OmStation;      /* online_menu.inc: the same */
extern "C" void online_menu_sala_set(int op, const char *code);
extern "C" int online_menu_sala(char code[6], int *stations, int *members);
extern "C" int online_menu_stations(char sala[6], OmStation *rows, int cap, int *n);
extern "C" int nnpad_rumble_on(void); extern "C" void nnpad_rumble_set(int on);      /* nnpad_sdl.c: F1 > Controls > Vibration */
extern "C" int latency_mode(void);             /* display.c: the input latency mode in use (SSBU_LATENCY from the launcher wins over graphics.ini) */
extern "C" uint32_t net_match_host(void);      /* net_relay.c / net_off.c: the matched host (the F1 table marks its room) */
extern "C" {
#include "gfx_options.h"
#include "menu.h"
#include "nnpad.h"
#include "hall_art.h"                  /* (2026-12-04) the hall screen's pictures from the game's own files */
uint64_t nnhid_preview(int id, int st[4]); void nnhid_kb_player_refresh(void); int nnhid_kb_player(void);      /* nnhid.c */
void nnhid_test_key(int vk); long nnhid_test_result(uint64_t *buttons); int nnpad_kb_default(int idx);
uint64_t nnhid_menu_buttons(void);                                   /* nnhid.c: every pad, Npad bit order, no effect on the game */
uint64_t nnhid_menu_kb_buttons(void); const char *nnhid_kb_key_name(int idx);      /* nnhid.c (2026-12-08): the keyboard on the screens */
static int g_menu_kb;                                                 /* (2026-12-08) the last press on the screens came from the keyboard: the hints show its keys */
void display_set_window_mode(int mode); void display_set_client_size(int w, int h); int display_window_mode(void);      /* display.c */
int nnaudio_volume(void); void nnaudio_set_volume(int percent);     /* nnaudio.c */
int nnpad_kb_vk(int idx); void nnpad_kb_bind(int idx, int vk); void nnpad_kb_player_set(int p); int nnpad_kb_player_cfg(void);      /* nnpad_sdl.c */
const char *nnpad_kb_label(int idx); void nnpad_vk_name(int vk, char *o, int n); int nnpad_describe(char *out, int n); const char *nnpad_config_path(void);
int nnaoc_owned(const int **list);                                   /* nnmisc.c */
long long nvn_front_presents(void); void nvn_front_osk_redraw(void); /* nvn_gl.c */
void display_fit(int sw, int sh, int dw, int dh, int out[4]);        /* display.c: the picture's rectangle in the window */
const char *nvn_vk_device_name(void);                                /* nvn_vk_menu.c */
const char *ssbu_version(void);                                      /* boot.c */
int osk_active(void);                                               /* osk.c */
int osk_run(const wchar_t *header, const wchar_t *guide, const wchar_t *initial, int max_len, int min_len, int password, wchar_t *out);      /* osk.c */
extern "C" void display_refresh_info(double *hz, int *lock_k);      /* display.c */
extern "C" void display_refresh_switched(int *from, int *to);       /* display.c: refresh_switch (0, 0 = not switched) */
int net_online(void); int net_mode(void); const char *net_room_code(void); const char *net_lan_code(void); const char *net_upnp_result(void);      /* net_relay.c */
int r1_ra_phase(void);                                               /* r1_state.c (read only): 0 = run-ahead not running now */
int rbg_score_slot(void);                                            /* rollback_controller.c: this game's player in an online fight, -1 = none */
int dm_fight_on(void);                                               /* debug_mode.c: a fight is on (this game's or one it watches) */
}

enum { B_A = 0, B_B, B_X, B_Y, B_LS, B_RS, B_L, B_R, B_ZL, B_ZR, B_PLUS, B_MINUS, B_LEFT, B_UP, B_RIGHT, B_DOWN, B_HOME, B_CAPTURE,
       B_RS_LEFT, B_RS_UP, B_RS_RIGHT, B_RS_DOWN };      /* (2026-12-08) the right stick pushed (nnhid_menu_buttons): the Ranked Room's chat */
#define BIT(b) (1ull << (b))
enum { NET_MODE_LOBBY, NET_MODE_LAN, NET_MODE_HOST, NET_MODE_JOIN };      /* net_relay.h */

/* ------------------------------------------------------------------ state shared between threads */
static volatile LONG g_open, g_guard, g_toggle_req;
static int g_enabled = -1;
extern "C" int menu_enabled(void) {
    if (g_enabled < 0) {
        const char *e = getenv("SSBU_MENU"), *t = getenv("SSBU_MENU_TEST");
        int on = e && e[0] ? atoi(e) != 0 : gfx_menu();
        if (t && t[0]) on = 1;
        g_enabled = on;
        if (on) { printf("menu: settings menu on (F1, or the Home / Guide or Capture / Share button of a controller, or hold - and + together for 1 s; %s)\n", e && e[0] ? "SSBU_MENU" : t && t[0] ? "SSBU_MENU_TEST" : "graphics.ini menu = on"); fflush(stdout); }
    }
    return g_enabled;
}
extern "C" int menu_is_open(void) { return g_enabled > 0 && g_open; }
static volatile LONG g_hall_open, g_hall_req, g_room_open, g_t_open, g_tt_toggle;   /* (g_t_open: 2026-12-05, the Tournament screen: tourney_screen.inc) */   /* (g_room_open: the Custom Room page, below) */         /* (2026-11-21) the hall's own screen is shown; F3 / Capture asked to open or close it */
static volatile LONG g_rs_open;                         /* (2026-12-05) the Replays screen is shown (replay_screen.inc) */
extern "C" int rpl_play_paused(void);                   /* (replay.c) a replay paused: the redraw thread keeps the bar (its keys) alive */
extern "C" int rpl_play_active(void);                   /* (replay.c) 2: a replay plays */
static void rs_show(int on, const char *why);
extern "C" int menu_input_blocked(void) { return g_enabled > 0 && (g_open || g_guard || g_hall_open || g_room_open || g_t_open || g_rs_open); }
extern "C" int menu_hall_screen_open(void) { return g_enabled > 0 && g_hall_open; }
/* (2026-12-08, lobby 3.4, owner: "a chat in the Ranked Room") T (keyboard) asks to write a message; the right stick opens
 * the quick messages (hall_screen_tick) */
static volatile LONG g_chat_type_req, g_chat_osk, g_chat_fail;
static int g_chat_eat_t;                                 /* (window thread) the T's own character is not typed into the message */
/* (2026-12-09, owner: "el teclado sale atras del overlay ... que cuando estas escribiendo salga en el chat lo que estas
 * escribiendo") T types the message right in the chat box, as in any chat: the window thread takes the PC keyboard's
 * characters (Enter sends, Esc cancels, Backspace deletes), the render thread draws the line and sends it. The on-screen
 * keyboard stays only for a controller ("Write a message" in the quick messages), and the room's screen hides while it is up. */
static volatile LONG g_ct_on, g_ct_send, g_ct_end;      /* typing; a message to send; the typing just ended (its Enter is no +) */
static SRWLOCK g_ct_lock = SRWLOCK_INIT;
static wchar_t g_ct_buf[NET_CHAT_MOST + 1];
static int g_ct_len;
static void ct_start(void) {
    AcquireSRWLockExclusive(&g_ct_lock); g_ct_len = 0; g_ct_buf[0] = 0; ReleaseSRWLockExclusive(&g_ct_lock);
    InterlockedExchange(&g_ct_send, 0); InterlockedExchange(&g_ct_on, 1);
    printf("menu: hall screen: typing a chat message in the chat box%c", 10); fflush(stdout);
}
static void ct_stop(const char *why) {
    if (!InterlockedExchange(&g_ct_on, 0)) return;
    InterlockedExchange(&g_ct_end, 1);
    printf("menu: hall screen: chat typing ended (%s)%c", why, 10); fflush(stdout);
}
static void ct_char(unsigned c) {                       /* (window thread) one character, or 8 / 13 / 27 */
    if (!g_ct_on) return;
    if (c == 13) { int n; AcquireSRWLockShared(&g_ct_lock); n = g_ct_len; ReleaseSRWLockShared(&g_ct_lock); if (n) InterlockedExchange(&g_ct_send, 1); ct_stop(n ? "Enter" : "Enter, nothing typed"); return; }
    if (c == 27) { ct_stop("Esc"); return; }
    AcquireSRWLockExclusive(&g_ct_lock);
    if (c == 8) { if (g_ct_len) g_ct_len--; }
    else if (c >= 32 && c != 127 && c < 0x10000 && g_ct_len < NET_CHAT_MOST) g_ct_buf[g_ct_len++] = (wchar_t)c;
    g_ct_buf[g_ct_len] = 0;
    ReleaseSRWLockExclusive(&g_ct_lock);
}
static void ct_text(char *out, size_t n) {              /* the line typed so far, UTF-8 */
    wchar_t w[NET_CHAT_MOST + 1];
    AcquireSRWLockShared(&g_ct_lock); memcpy(w, g_ct_buf, sizeof w); ReleaseSRWLockShared(&g_ct_lock);
    w[NET_CHAT_MOST] = 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL)) out[0] = 0;
}
static int chat_t_bound(void) { for (int i = 0; i < 20; i++) if (nnpad_kb_vk(i) == 'T') return 1; return 0; }      /* (T is a key of the keyboard player's: it is not the chat's) */
extern "C" void match_start_home(void);                /* match_start.c: (2026-12-05) after leaving the room: back to the main menu */
static void hall_leave_all(const char *code);
extern "C" void rbn_hs_stop(void);                      /* net_session.c: (2026-12-05) the wait in a match's handshake ends now (the room was left) */
extern "C" int rbn_hs_waiting(void);                   /* net_session.c: the game waits in a match's handshake */
extern "C" void menu_request_toggle(void) { InterlockedIncrement(&g_toggle_req); }
/* R3: the online match's message (any thread; copied under a lock, read by the render thread) */
static SRWLOCK g_notice_lock = SRWLOCK_INIT;
static char g_notice[512];
static volatile LONG g_notice_on, g_notice_drawn;
extern "C" void menu_notice(const char *text) {
    AcquireSRWLockExclusive(&g_notice_lock);
    snprintf(g_notice, sizeof g_notice, "%s", text ? text : "");
    InterlockedExchange(&g_notice_on, g_notice[0] != 0);
    if (!g_notice[0]) InterlockedExchange(&g_notice_drawn, 0);
    ReleaseSRWLockExclusive(&g_notice_lock);
}
/* O1: a short message at the top of the picture ("Cannot join this room" + the cause), any thread, for 7 s */
static SRWLOCK g_popup_lock = SRWLOCK_INIT;
static char g_popup_title[96], g_popup_text[512];
static volatile LONG64 g_popup_until;
static volatile LONG g_popup_drawn;
static void popup_for(const char *title, const char *text, int ms);
extern "C" void menu_popup(const char *title, const char *text) { popup_for(title, text, 7000); }
static void popup_for(const char *title, const char *text, int ms) {
    AcquireSRWLockExclusive(&g_popup_lock);
    snprintf(g_popup_title, sizeof g_popup_title, "%s", title ? title : "");
    snprintf(g_popup_text, sizeof g_popup_text, "%s", text ? text : "");
    InterlockedExchange(&g_popup_drawn, 0);
    InterlockedExchange64(&g_popup_until, (LONG64)GetTickCount64() + ms);
    ReleaseSRWLockExclusive(&g_popup_lock);
}
/* (2026-12-06, owner: "el online mode ya no deberia de ser accesible para los jugadores ya que esta ranked room bloquealo y
 * cuando lo abran da instrucciones para ir a ranked") the game's own Online mode is closed: nn::nifm says "no internet"
 * (the game's own offline path) and, on the main menu, a message points to the Ranked Room. (The answer is asked at the
 * start too, before the main menu: no message then.) SSBU_ONLINE_MODE_OPEN=1: the old way (tests of the arenas). */
extern "C" int match_start_on_main_menu(void);           /* match_start.c */
static int online_mode_open(void) { static int v = -1; if (v < 0) { const char *e = getenv("SSBU_ONLINE_MODE_OPEN"); v = e && e[0] == '1'; } return v; }
extern "C" int menu_online_mode_closed(void) { return !online_mode_open(); }
extern "C" unsigned long long nnhid_idle_ms(void);     /* nnhid.c: since the last button or stick touch */
extern "C" int menu_custom_room_open(void);
static int rr_env_off(const char *name);
static int online_mode_closed_tell(void) {      /* 1 = closed (the message on the main menu, at most every 15 s) */
    if (!online_mode_open()) {
        static ULONGLONG told; static int n;
        ULONGLONG t = GetTickCount64();
        if (match_start_on_main_menu() && t - told > 15000 && nnhid_idle_ms() < 3000 && !rr_env_off("SSBU_RR_ONLINE_BUTTON") && menu_custom_room_open()) {
            told = t;      /* (2026-12-09, owner: the Ranked Room easier to find) the Online button just pressed: the Ranked Room itself */
            printf("menu: the game's Online button: the Ranked Room instead%c", 10); fflush(stdout);
        } else if (match_start_on_main_menu() && t - told > 15000) {
            told = t;
            popup_for("ONLINE IS CLOSED: PLAY IN THE RANKED ROOM",
                "The game's Online mode is not used any more: everybody plays in the Ranked Room.\n"
                "On the main menu choose \"Ranked Room\": the green button at the bottom left.\n"
                "There: ranked matches, tournaments, replays and watching fights.", 15000);
        }
        if (++n <= 20) { printf("menu: Online mode: closed (the Ranked Room instead)%s\n", match_start_on_main_menu() ? ", the message shown" : ", not on the main menu: no message"); fflush(stdout); }
        return 1;
    }
    return 0;
}
static int popup_on(void) { return (ULONGLONG)g_popup_until > GetTickCount64(); }
/* A short note at the bottom of the picture that goes by itself after ms (the screenshot key, nvn_vk_draw.c), any thread;
 * its own slot, so it never replaces the online notice or popup above. Takes no input. */
static SRWLOCK g_toast_lock = SRWLOCK_INIT;
static char g_toast[256];
static volatile LONG64 g_toast_until;
extern "C" void menu_toast(const char *text, int ms) {
    AcquireSRWLockExclusive(&g_toast_lock);
    snprintf(g_toast, sizeof g_toast, "%s", text ? text : "");
    InterlockedExchange64(&g_toast_until, (LONG64)GetTickCount64() + (ms > 0 ? ms : 3000));
    ReleaseSRWLockExclusive(&g_toast_lock);
}
static int toast_on(void) { return (ULONGLONG)g_toast_until > GetTickCount64(); }
/* net_stats.h: the default answer until the online code defines net_stats_get itself */
extern "C" void net_stats_get_default(NetStats *o) { memset(o, 0, sizeof *o); o->state = NET_OFFLINE; o->ping_ms = -1; }
#ifdef _WIN32
#pragma comment(linker, "/alternatename:net_stats_get=net_stats_get_default")
#endif                                               /* (Linux / macOS: net_off.c or net_relay.c defines net_stats_get) */
static volatile LONG g_stats_req;                    /* F2 */
static int g_asserts;
extern "C" void menu_assert_fail(const char *what, const char *file, int line) {
    if (g_asserts++ < 10) { const char *f = strrchr(file, '\\'); printf("menu: ImGui check failed: %s (%s:%d)\n", what, f ? f + 1 : file, line); fflush(stdout); }
}

/* the window's messages, queued by the window thread, read by the render thread */
enum { EV_MOVE = 1, EV_BTN, EV_WHEEL, EV_KEY, EV_CHAR };
struct Ev { int type, a, b; };
static CRITICAL_SECTION g_qcs;
static INIT_ONCE g_qonce = INIT_ONCE_STATIC_INIT;
static Ev g_q[256];
static int g_qn;
static BOOL CALLBACK q_init(PINIT_ONCE, PVOID, PVOID *) { InitializeCriticalSection(&g_qcs); return TRUE; }
static void q_push(int type, int a, int b) {
    InitOnceExecuteOnce(&g_qonce, q_init, NULL, NULL);
    EnterCriticalSection(&g_qcs);
    if (g_qn < 256) { g_q[g_qn].type = type; g_q[g_qn].a = a; g_q[g_qn].b = b; g_qn++; }
    LeaveCriticalSection(&g_qcs);
}
static int q_take(Ev *out, int max) {
    InitOnceExecuteOnce(&g_qonce, q_init, NULL, NULL);
    EnterCriticalSection(&g_qcs);
    int n = g_qn < max ? g_qn : max;
    memcpy(out, g_q, sizeof(Ev) * (size_t)n);
    g_qn = 0;
    LeaveCriticalSection(&g_qcs);
    return n;
}

#ifdef _WIN32
extern "C" int menu_wndproc(void *hwnd, unsigned m, uintptr_t w, intptr_t l) {
    (void)hwnd;
    if (!menu_enabled()) return 0;
    if (m == WM_KEYDOWN && w == VK_F1) { if (!(l & (1 << 30))) menu_request_toggle(); return 1; }
    if (m == WM_KEYDOWN && w == VK_F3) { if (!(l & (1 << 30))) InterlockedIncrement(&g_hall_req); return 1; }      /* the hall's screen */
    if (m == WM_KEYDOWN && w == VK_F2) { if (!(l & (1 << 30))) InterlockedIncrement(&g_stats_req); return 1; }      /* the stats overlay */
    if (g_ct_on) {                                     /* (2026-12-09) typing in the chat box: the keyboard is the message's */
        if (m == WM_CHAR) {
            if (g_chat_eat_t && (w == 't' || w == 'T')) { g_chat_eat_t = 0; return 1; }
            char a = (char)w; wchar_t u = 0;
            if (w < 0x80 || MultiByteToWideChar(CP_ACP, 0, &a, 1, &u, 1) != 1) u = (wchar_t)w;
            ct_char((unsigned)u); return 1;
        }
        if (m == WM_KEYDOWN || m == WM_KEYUP) return 1;
    }
    if (m == WM_KEYDOWN && w == 'T' && g_hall_open && !g_open && !osk_active() && !g_ct_on && !chat_t_bound()) {      /* (2026-12-08) the Ranked Room's chat */
        if (!(l & (1 << 30))) { InterlockedIncrement(&g_chat_type_req); g_chat_eat_t = 1; }
        return 1;
    }
    if (m == WM_CHAR && g_chat_eat_t && (w == 't' || w == 'T')) { g_chat_eat_t = 0; return 1; }
    if (!g_open || osk_active()) return 0;
    switch (m) {
    case WM_MOUSEMOVE: q_push(EV_MOVE, (short)LOWORD(l), (short)HIWORD(l)); return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: q_push(EV_BTN, 0, m == WM_LBUTTONDOWN); return 1;
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: q_push(EV_BTN, 1, m == WM_RBUTTONDOWN); return 1;
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: q_push(EV_BTN, 2, m == WM_MBUTTONDOWN); return 1;
    case WM_MOUSEWHEEL: q_push(EV_WHEEL, GET_WHEEL_DELTA_WPARAM(w), 0); return 1;
    case WM_KEYDOWN: case WM_KEYUP: q_push(EV_KEY, (int)w, m == WM_KEYDOWN); return 1;
    case WM_CHAR: {                                   /* the window is an ANSI one: a character of the system code page */
        char a = (char)w; wchar_t u = 0;
        if (w < 0x80 || MultiByteToWideChar(CP_ACP, 0, &a, 1, &u, 1) != 1) u = (wchar_t)w;
        q_push(EV_CHAR, (int)u, 0); return 1; }
    }
    return 0;
}
#else
extern "C" int menu_wndproc(void *hwnd, unsigned m, uintptr_t w, intptr_t l) { (void)hwnd; (void)m; (void)w; (void)l; return 0; }      /* (no window messages here) */
/* the SDL window's events, as the window procedure above takes the Windows ones. An event watch sees every event on the
 * thread that pumps it (display.c's window thread, or nnpad_sdl.c's), whoever empties the queue afterwards. */
static SDL_Window *g_sdl_win;
static float g_sdl_density = 1.0f;                   /* window pixels per SDL window coordinate (2 on a Retina screen) */
static volatile LONG g_text_want, g_text_on;         /* render thread: an ImGui text box is active; window thread: SDL_StartTextInput done */
static SRWLOCK g_clip_lock = SRWLOCK_INIT;
static char *g_clip_set, *g_clip_got;                /* text to put on the clipboard / what the window thread read from it */
static volatile LONG g_clip_get_req, g_clip_get_done;
static int sdl_vk(SDL_Scancode sc) {                 /* the Windows key code of a key, as plat_posix.c's vk_scancode maps them back */
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return 'A' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return '1' + (sc - SDL_SCANCODE_1);
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return VK_F1 + (sc - SDL_SCANCODE_F1);
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) return VK_NUMPAD0 + 1 + (sc - SDL_SCANCODE_KP_1);
    switch (sc) {
    case SDL_SCANCODE_0: return '0';
    case SDL_SCANCODE_KP_0: return VK_NUMPAD0;
    case SDL_SCANCODE_BACKSPACE: return VK_BACK;
    case SDL_SCANCODE_TAB: return VK_TAB;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return VK_RETURN;
    case SDL_SCANCODE_ESCAPE: return VK_ESCAPE;
    case SDL_SCANCODE_SPACE: return VK_SPACE;
    case SDL_SCANCODE_PAGEUP: return VK_PRIOR;
    case SDL_SCANCODE_PAGEDOWN: return VK_NEXT;
    case SDL_SCANCODE_END: return VK_END;
    case SDL_SCANCODE_HOME: return VK_HOME;
    case SDL_SCANCODE_LEFT: return VK_LEFT;
    case SDL_SCANCODE_UP: return VK_UP;
    case SDL_SCANCODE_RIGHT: return VK_RIGHT;
    case SDL_SCANCODE_DOWN: return VK_DOWN;
    case SDL_SCANCODE_INSERT: return VK_INSERT;
    case SDL_SCANCODE_DELETE: return VK_DELETE;
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return VK_SHIFT;      /* as Windows sends them (WM_KEYDOWN VK_SHIFT) */
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return VK_CONTROL;
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return VK_MENU;
    case SDL_SCANCODE_EQUALS: return VK_OEM_PLUS;
    case SDL_SCANCODE_MINUS: return VK_OEM_MINUS;
    case SDL_SCANCODE_SEMICOLON: return 0xBA;
    case SDL_SCANCODE_COMMA: return 0xBC;
    case SDL_SCANCODE_PERIOD: return 0xBE;
    case SDL_SCANCODE_SLASH: return 0xBF;
    case SDL_SCANCODE_GRAVE: return 0xC0;
    case SDL_SCANCODE_LEFTBRACKET: return 0xDB;
    case SDL_SCANCODE_BACKSLASH: return 0xDC;
    case SDL_SCANCODE_RIGHTBRACKET: return 0xDD;
    case SDL_SCANCODE_APOSTROPHE: return 0xDE;
    default: return 0;
    }
}
static void osk_sdl_text(const char *text) {         /* SDL's UTF-8: one WM_CHAR per character (a code point) */
    const unsigned char *s = (const unsigned char *)text;
    while (s && *s) {
        unsigned c = *s++, more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if (more) c &= 0x3f >> more;
        for (; more && (*s & 0xc0) == 0x80; more--) c = c << 6 | (*s++ & 0x3f);
        if (!more) osk_key(WM_CHAR, (WPARAM)c);
    }
}
static bool SDLCALL menu_sdl_watch(void *user, SDL_Event *e) {
    (void)user;
    if (osk_active()) {                              /* the on-screen keyboard takes the PC keyboard while it is open */
        if (e->type == SDL_EVENT_KEY_DOWN) {
            if (e->key.repeat && (e->key.scancode == SDL_SCANCODE_RETURN || e->key.scancode == SDL_SCANCODE_KP_ENTER || e->key.scancode == SDL_SCANCODE_ESCAPE)) return true;
            int vk = sdl_vk(e->key.scancode);
            if (vk == VK_BACK) osk_key(WM_CHAR, 8);
            else if (vk == VK_RETURN) osk_key(WM_CHAR, 13);
            else if (vk == VK_ESCAPE) osk_key(WM_CHAR, 27);
            else if (vk) osk_key(WM_KEYDOWN, (WPARAM)vk);
        } else if (e->type == SDL_EVENT_TEXT_INPUT && e->text.text) osk_sdl_text(e->text.text);
        return true;
    }
    if (g_ct_on && !g_open) {                        /* (2026-12-09) typing in the chat box */
        if (e->type == SDL_EVENT_KEY_DOWN) {
            SDL_Scancode sc = e->key.scancode;
            if (sc == SDL_SCANCODE_BACKSPACE) ct_char(8);
            else if ((sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) && !e->key.repeat) ct_char(13);
            else if (sc == SDL_SCANCODE_ESCAPE && !e->key.repeat) ct_char(27);
            return true;
        }
        if (e->type == SDL_EVENT_KEY_UP) return true;
        if (e->type == SDL_EVENT_TEXT_INPUT && e->text.text) {
            const unsigned char *s = (const unsigned char *)e->text.text;
            while (*s) {
                unsigned c = *s++, more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
                if (more) c &= 0x3f >> more;
                for (; more && (*s & 0xc0) == 0x80; more--) c = c << 6 | (*s++ & 0x3f);
                if (!more) ct_char(c);
            }
            return true;
        }
    }
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
        int down = e->type == SDL_EVENT_KEY_DOWN;
        if (down && e->key.scancode == SDL_SCANCODE_F1) { if (!e->key.repeat && menu_enabled()) menu_request_toggle(); return true; }
        if (down && e->key.scancode == SDL_SCANCODE_F2) { if (!e->key.repeat && menu_enabled()) InterlockedIncrement(&g_stats_req); return true; }      /* the stats overlay */
        if (down && e->key.scancode == SDL_SCANCODE_T && g_hall_open && !g_open && !g_ct_on && !chat_t_bound()) { if (!e->key.repeat) InterlockedIncrement(&g_chat_type_req); return true; }      /* (2026-12-08) the Ranked Room's chat */
        if (!g_open) return true;
        int vk = sdl_vk(e->key.scancode);
        if (vk) q_push(EV_KEY, vk, down);
        return true; }
    case SDL_EVENT_TEXT_INPUT: {                     /* UTF-8: one EV_CHAR per character (a code point, not UTF-16 as on Windows) */
        if (!g_open || !e->text.text) return true;
        const unsigned char *s = (const unsigned char *)e->text.text;
        while (*s) {
            unsigned c = *s++, more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
            if (more) c &= 0x3f >> more;
            for (; more && (*s & 0xc0) == 0x80; more--) c = c << 6 | (*s++ & 0x3f);
            if (!more) q_push(EV_CHAR, (int)c, 0);
        }
        return true; }
    case SDL_EVENT_MOUSE_MOTION:
        if (g_open && !osk_active()) q_push(EV_MOVE, (int)(e->motion.x * g_sdl_density), (int)(e->motion.y * g_sdl_density));
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: {
        int b = e->button.button == SDL_BUTTON_LEFT ? 0 : e->button.button == SDL_BUTTON_RIGHT ? 1 : e->button.button == SDL_BUTTON_MIDDLE ? 2 : -1;
        if (g_open && !osk_active() && b >= 0) q_push(EV_BTN, b, e->type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        return true; }
    case SDL_EVENT_MOUSE_WHEEL: {
        float y = e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e->wheel.y : e->wheel.y;
        if (g_open && !osk_active() && y != 0.0f) q_push(EV_WHEEL, (int)(y * WHEEL_DELTA), 0);
        return true; }
    }
    return true;
}
/* display.c (Linux / macOS), window thread: the window is made / once per turn of its event loop (at least every 8 ms) */
extern "C" void menu_sdl_attach(void *window) {
    if (!window) return;
    g_sdl_win = (SDL_Window *)window;
    float d = SDL_GetWindowPixelDensity(g_sdl_win);
    if (d > 0.0f) g_sdl_density = d;
    SDL_AddEventWatch(menu_sdl_watch, NULL);         /* also when the menu is off: the on-screen keyboard needs it */
}
extern "C" void menu_sdl_service(void) {
    if (!g_sdl_win) return;
    float d = SDL_GetWindowPixelDensity(g_sdl_win);
    if (d > 0.0f) g_sdl_density = d;
    int osk = osk_active();
    static int osk_was;
    static char kb_hint[16] = "auto", steam_hint[16] = "1";
    if (osk != osk_was) {                            /* the keyboard draws the text itself: no system / Steam keyboard over it */
        if (osk) {
            const char *h = SDL_GetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD);
            if (h && *h) snprintf(kb_hint, sizeof kb_hint, "%s", h);
#ifdef SDL_HINT_ENABLE_STEAM_SCREEN_KEYBOARD
            h = SDL_GetHint(SDL_HINT_ENABLE_STEAM_SCREEN_KEYBOARD);
            if (h && *h) snprintf(steam_hint, sizeof steam_hint, "%s", h);
#endif
            SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");
#ifdef SDL_HINT_ENABLE_STEAM_SCREEN_KEYBOARD
            SDL_SetHintWithPriority(SDL_HINT_ENABLE_STEAM_SCREEN_KEYBOARD, "0", SDL_HINT_OVERRIDE);
#endif
            if (g_text_on) { SDL_StopTextInput(g_sdl_win); g_text_on = 0; }      /* hide one a menu text box opened */
            printf("menu: on-screen keyboard: SDL text input on, the system keyboard off\n"); fflush(stdout);
        } else {
            SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, kb_hint);
#ifdef SDL_HINT_ENABLE_STEAM_SCREEN_KEYBOARD
            SDL_SetHintWithPriority(SDL_HINT_ENABLE_STEAM_SCREEN_KEYBOARD, steam_hint, SDL_HINT_OVERRIDE);
#endif
        }
        osk_was = osk;
    }
    LONG want = g_text_want || osk || g_ct_on;
    if (want != g_text_on) {                         /* text input only while a text box or the on-screen keyboard is active */
        if (want) SDL_StartTextInput(g_sdl_win); else SDL_StopTextInput(g_sdl_win);
        g_text_on = want;
    }
    char *set = NULL;
    AcquireSRWLockExclusive(&g_clip_lock); set = g_clip_set; g_clip_set = NULL; ReleaseSRWLockExclusive(&g_clip_lock);
    if (set) { SDL_SetClipboardText(set); free(set); }
    if (InterlockedExchange(&g_clip_get_req, 0)) {
        char *t = SDL_GetClipboardText();
        AcquireSRWLockExclusive(&g_clip_lock); free(g_clip_got); g_clip_got = strdup(t ? t : ""); ReleaseSRWLockExclusive(&g_clip_lock);
        SDL_free(t);
        InterlockedExchange(&g_clip_get_done, 1);
    }
}
/* ImGui's clipboard (render thread): handed to the window thread; a paste waits for it at most 100 ms */
static void clip_set(ImGuiContext *, const char *text) {
    AcquireSRWLockExclusive(&g_clip_lock); free(g_clip_set); g_clip_set = strdup(text ? text : ""); ReleaseSRWLockExclusive(&g_clip_lock);
}
static const char *clip_get(ImGuiContext *) {
    static char *ret;
    if (!g_sdl_win) return "";
    InterlockedExchange(&g_clip_get_done, 0);
    InterlockedExchange(&g_clip_get_req, 1);
    for (int i = 0; i < 25 && !g_clip_get_done; i++) Sleep(4);
    AcquireSRWLockExclusive(&g_clip_lock); free(ret); ret = strdup(g_clip_got ? g_clip_got : ""); ReleaseSRWLockExclusive(&g_clip_lock);
    return ret;
}
/* a line of text from the desktop's own prompt (a controller player cannot type in the menu's boxes): kdialog, else zenity
 * (as nnapplet.c's software keyboard); osascript on a Mac. 1 = OK (out), 0 = cancelled, -1 = no prompt program. Blocks. */
static void shq(const char *in, char *out, size_t n) {      /* '...' for the shell, a ' inside becomes '\'' */
    size_t k = 0;
    if (n < 3) { if (n) out[0] = 0; return; }
    out[k++] = '\'';
    for (; *in && k + 6 < n; in++) { if (*in == '\'') { memcpy(out + k, "'\\''", 4); k += 4; } else out[k++] = *in; }
    out[k++] = '\''; out[k] = 0;
}
static int text_prompt(const char *title, const char *text, const char *initial, char *out, int n) {
    char qt[256], qx[512], qi[256], cmd[1400];
#ifdef __APPLE__
    char as[900], a1[300], a2[300];             /* AppleScript strings: \ and " escaped, then the whole script quoted for the shell */
    size_t k = 0;
    for (const char *p = text; *p && k + 3 < sizeof a1; p++) { if (*p == '"' || *p == '\\') a1[k++] = '\\'; a1[k++] = *p; } a1[k] = 0; k = 0;
    for (const char *p = initial; *p && k + 3 < sizeof a2; p++) { if (*p == '"' || *p == '\\') a2[k++] = '\\'; a2[k++] = *p; } a2[k] = 0;
    snprintf(as, sizeof as, "text returned of (display dialog \"%s\" default answer \"%s\" with title \"%s\")", a1, a2, title);
    shq(as, qx, sizeof qx);
    snprintf(cmd, sizeof cmd, "osascript -e %s 2>/dev/null", qx);
    (void)qt; (void)qi;
#else
    shq(title, qt, sizeof qt); shq(text, qx, sizeof qx); shq(initial, qi, sizeof qi);
    int kd = system("command -v kdialog >/dev/null 2>&1") == 0, zn = !kd && system("command -v zenity >/dev/null 2>&1") == 0;
    if (kd) snprintf(cmd, sizeof cmd, "kdialog --title %s --inputbox %s %s", qt, qx, qi);
    else if (zn) snprintf(cmd, sizeof cmd, "zenity --entry --title=%s --text=%s --entry-text=%s", qt, qx, qi);
    else { printf("menu: no text prompt program (kdialog or zenity): type in the box with a keyboard\n"); fflush(stdout); return -1; }
#endif
    FILE *f = popen(cmd, "r");
    if (!f) return -1;
    size_t got = fread(out, 1, (size_t)n - 1, f);
    int st = pclose(f);
    out[got] = 0;
    out[strcspn(out, "\r\n")] = 0;
    if (st == -1 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) return 0;      /* cancelled or closed */
    return 1;
}
static void utf8_cut(char *s, int max_bytes) {        /* at most max_bytes bytes, not in the middle of a character */
    int n = (int)strlen(s);
    if (n <= max_bytes) return;
    n = max_bytes;
    while (n > 0 && ((unsigned char)s[n] & 0xc0) == 0x80) n--;
    s[n] = 0;
}
#endif

/* ------------------------------------------------------------------ the settings */
static const char *const k_window[] = {"windowed", "borderless", "fullscreen"};
static const char *const k_vsync[] = {"clock", "on", "off", "mailbox", "display", "auto", "vrr"};      /* GfxOptions.present */
static const char *const k_latency[] = {"normal", "low", "lowest"};
static const char *const k_renderer[] = {"vulkan", "opengl"};
static const int k_aniso_v[] = {0, 2, 4, 8, 16};
static const char *const k_aniso[] = {"game", "2", "4", "8", "16"};
static const char *const k_profile[] = {"custom", "low"};
static const char *const k_wait[] = {"hold", "skip"};
static const char *const k_prepare[] = {"first_run", "background", "off"};
static const char *const k_load[] = {"start", "loading", "background", "auto"};      /* GfxOptions.shader_load 0, 1, 2; 3 = shader_load_auto (2026-11-02) */
static const char *const k_console[] = {"docked", "handheld"};
static const char *const k_onoff[] = {"off", "on"};
static const char *const k_lang[] = {"auto", "ja", "en-US", "en-GB", "fr", "fr-CA", "de", "it", "es", "es-419", "zh-Hans", "zh-Hant", "ko", "nl", "ru"};
static const char *const k_lang_name[] = {"auto (Windows display language)", "Japanese", "English (US)", "English (UK)", "French", "French (Canada)", "German", "Italian",
                                          "Spanish (Spain)", "Spanish (Latin America)", "Chinese (simplified)", "Chinese (traditional)", "Korean", "Dutch", "Russian"};
static const int k_sizes[][2] = {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
static const char *const k_size_name[] = {"1280 x 720", "1600 x 900", "1920 x 1080", "2560 x 1440", "3840 x 2160"};
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

struct Settings {
    int window, size, vsync, latency, renderer, aniso, profile, wait, prepare, load, console, overlay, volume, runahead, lang, kb_player, stats, unlock, lowmem;
    float scale;
    char gpu[64];
};
static Settings S, S0;               /* S0 = what this run started with (restart marks) */
static char g_lang_start[16];
static int g_sections_inited;

static int idx_of(const char *const *names, int n, const char *v) { for (int i = 0; i < n; i++) if (!_stricmp(names[i], v)) return i; return 0; }
static void settings_init(int cw, int ch) {
    const GfxOptions *o = gfx_options();
    memset(&S, 0, sizeof S);
    S.window = o->window_mode; S.vsync = o->present >= 0 && o->present < N(k_vsync) ? o->present : 5; S.latency = gfx_latency(); S.renderer = o->renderer;
    S.aniso = 0; for (int i = 0; i < N(k_aniso_v); i++) if (k_aniso_v[i] == o->aniso) S.aniso = i;
    S.profile = o->profile; S.wait = o->shader_skip; S.prepare = o->shader_prepare; S.load = o->shader_load_auto ? 3 : o->shader_load; S.console = o->handheld; S.overlay = o->overlay;
    S.volume = gfx_volume(); S.runahead = gfx_runahead(); S.scale = o->scale;
    snprintf(S.gpu, sizeof S.gpu, "%s", o->gpu[0] ? o->gpu : "auto");
    S.lang = idx_of(k_lang, N(k_lang), gfx_language()[0] ? gfx_language() : "auto");
    snprintf(g_lang_start, sizeof g_lang_start, "%s", k_lang[S.lang]);
    S.size = -1; for (int i = 0; i < N(k_sizes); i++) if (k_sizes[i][0] == o->width && k_sizes[i][1] == o->height) S.size = i;
    S.kb_player = nnpad_kb_player_cfg();
    S.stats = gfx_stats_overlay();
    S.unlock = gfx_unlock_all();
    S.lowmem = gfx_options()->low_mem;
    S0 = S;
    (void)cw; (void)ch;
}
static void ini(const char *key, const char *value) { gfx_ini_set(key, value); }
static int restart_pending(void) {
    return S.vsync != S0.vsync || S.latency != S0.latency || S.renderer != S0.renderer || S.aniso != S0.aniso || S.profile != S0.profile || S.wait != S0.wait ||
           S.prepare != S0.prepare || S.load != S0.load || S.console != S0.console || S.runahead != S0.runahead || S.lang != S0.lang || S.unlock != S0.unlock ||
           fabsf(S.scale - S0.scale) > 0.001f || strcmp(S.gpu, S0.gpu);
}
static void apply_stats(int on) {            /* live: the stats box (F2) */
    S.stats = on;
    ini("stats_overlay", k_onoff[on]);
}
static void apply_overlay(int on) {          /* live: title bar + log line (display.c reads it every second) + the picture (below) */
    S.overlay = on;
    gfx_set_overlay(on);
    ini("frame_time_overlay", k_onoff[on]);
}

/* ------------------------------------------------------------------ add-on content list (config\dlc.txt) */
struct DlcLine { char text[160]; int index, entry, on; };
static DlcLine *g_dlc;
static int g_dlc_n, g_dlc_loaded, g_dlc_dirty;
static char g_dlc_path[MAX_PATH];
static int dlc_entry(const char *p) {        /* the index of an entry line (nnmisc.c aoc_parse, simplified: 0x.., decimal or the 16-digit id), 0 = none */
    while (*p == ' ' || *p == '\t') p++;
    char *e = NULL;
    unsigned long long v;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) v = strtoull(p + 2, &e, 16);
    else { size_t nd = strspn(p, "0123456789abcdefABCDEF"); v = nd == 16 ? strtoull(p, &e, 16) : strtoull(p, &e, 10); }
    if (!e || e == p) return 0;
    if (v > 0xfff) v = v > 0x01006A800016E000ULL + 0x1000 && v < 0x01006A800016E000ULL + 0x2000 ? v - 0x01006A800016E000ULL - 0x1000 : 0;
    return v > 0 && v < 0x1000 ? (int)v : 0;
}
static void dlc_load(void) {
    const char *e = getenv("SSBU_DLC_LIST");
    if (e && e[0]) snprintf(g_dlc_path, sizeof g_dlc_path, "%s", e);
    else { char exe[MAX_PATH], tmp[MAX_PATH + 32]; GetModuleFileNameA(NULL, exe, MAX_PATH); char *s = strrchr(exe, '\\'); if (s) *s = 0; snprintf(tmp, sizeof tmp, "%s\\..\\config\\dlc.txt", exe); if (!_fullpath(g_dlc_path, tmp, MAX_PATH)) snprintf(g_dlc_path, sizeof g_dlc_path, "%s", tmp); }
    free(g_dlc); g_dlc = NULL; g_dlc_n = 0;
    FILE *f = fopen(g_dlc_path, "r");
    char ln[256];
    int cap = 0;
    while (f && fgets(ln, sizeof ln, f)) {
        ln[strcspn(ln, "\r\n")] = 0;
        if (g_dlc_n == cap) { cap = cap ? cap * 2 : 64; g_dlc = (DlcLine *)realloc(g_dlc, sizeof(DlcLine) * (size_t)cap); }
        DlcLine *d = &g_dlc[g_dlc_n++];
        memset(d, 0, sizeof *d);
        snprintf(d->text, sizeof d->text, "%s", ln);
        const char *p = ln;
        while (*p == ' ' || *p == '\t') p++;
        if (!strncmp(p, "#off ", 5) && dlc_entry(p + 5)) { d->entry = 1; d->on = 0; d->index = dlc_entry(p + 5); }
        else if (*p != '#' && dlc_entry(p)) { d->entry = 1; d->on = 1; d->index = dlc_entry(p); }
    }
    if (f) fclose(f);
    g_dlc_loaded = 1; g_dlc_dirty = 0;
}
static void dlc_save(void) {
    char bak[MAX_PATH + 8];
    snprintf(bak, sizeof bak, "%s.bak", g_dlc_path);
    CopyFileA(g_dlc_path, bak, FALSE);
    FILE *f = fopen(g_dlc_path, "w");
    if (!f) { printf("menu: %s could NOT be written\n", g_dlc_path); return; }
    for (int i = 0; i < g_dlc_n; i++) {
        DlcLine *d = &g_dlc[i];
        const char *p = d->text;
        while (*p == ' ' || *p == '\t') p++;
        if (!d->entry) fprintf(f, "%s\n", d->text);
        else if (!strncmp(p, "#off ", 5)) fprintf(f, d->on ? "%s\n" : "#off %s\n", p + 5);
        else fprintf(f, d->on ? "%s\n" : "#off %s\n", p);
    }
    fclose(f);
    printf("menu: %s written (old copy: %s); the game reads it at the next start\n", g_dlc_path, bak);
    fflush(stdout);
    dlc_load();
}

/* ------------------------------------------------------------------ the ImGui side */
static int g_im_ready, g_section, g_section_req = -1, g_capture = -1;
static char g_main_font[MAX_PATH];                    /* (2026-12-04) the system font file im_init took (the game font's base) */
static float g_menu_px;
static float g_base_h;
static unsigned char *g_font_px;
static ImFont *g_font_score;                          /* (the score) digits, big; NULL: the main font scaled */
#ifndef _WIN32
static ImFont *g_font_osk;                            /* the on-screen keyboard, big: the header, the text field, the keys */
#endif
static int g_font_w, g_font_h;
static ImVector<ImDrawVert> g_vtx;
static ImVector<ImDrawIdx> g_idx;
static ImVector<MenuCmd> g_cmd;
static LARGE_INTEGER g_qpf, g_last_t;
static float g_ft[120];
static int g_ft_pos;
static uint64_t g_pad_prev;
static long long g_closed_at, g_frame;
static char g_pads[1024];
static ULONGLONG g_pads_at;
enum { SEC_DISPLAY, SEC_GRAPHICS, SEC_AUDIO, SEC_CONTROLS, SEC_GAMEPLAY, SEC_EXPERIMENTAL, SEC_ROOMS, SEC_ARENA, SEC_DLC, SEC_LANG, SEC_LOG, SEC_ABOUT, SEC_N };
static const char *const k_sections[SEC_N] = {"Display", "Graphics", "Audio", "Controls", "Gameplay", "Experimental", "Online", "Arena", "Add-on content", "Language", "Log", "About"};

static ImGuiKey vk_key(int vk) {
    if (vk >= 'A' && vk <= 'Z') return (ImGuiKey)(ImGuiKey_A + (vk - 'A'));
    if (vk >= '0' && vk <= '9') return (ImGuiKey)(ImGuiKey_0 + (vk - '0'));
    if (vk >= VK_F1 && vk <= VK_F12) return (ImGuiKey)(ImGuiKey_F1 + (vk - VK_F1));
    switch (vk) {
    case VK_TAB: return ImGuiKey_Tab; case VK_LEFT: return ImGuiKey_LeftArrow; case VK_RIGHT: return ImGuiKey_RightArrow; case VK_UP: return ImGuiKey_UpArrow;
    case VK_DOWN: return ImGuiKey_DownArrow; case VK_PRIOR: return ImGuiKey_PageUp; case VK_NEXT: return ImGuiKey_PageDown; case VK_HOME: return ImGuiKey_Home;
    case VK_END: return ImGuiKey_End; case VK_INSERT: return ImGuiKey_Insert; case VK_DELETE: return ImGuiKey_Delete; case VK_BACK: return ImGuiKey_Backspace;
    case VK_SPACE: return ImGuiKey_Space; case VK_RETURN: return ImGuiKey_Enter; case VK_ESCAPE: return ImGuiKey_Escape;
    case VK_SHIFT: return ImGuiKey_LeftShift; case VK_CONTROL: return ImGuiKey_LeftCtrl; case VK_MENU: return ImGuiKey_LeftAlt;
    }
    return ImGuiKey_None;
}

/* (2026-12-01) the rank emblems' pictures (media/ranks, baked into rank_badges.h) live in the font atlas: each badge at
 * three sizes (128, 64, 32 px; draw_emblem takes the smallest at least as big as it draws, so the linear filter never
 * shrinks one by more than half). The renderers need nothing new: it is the same texture as the text. */
static int g_badge_rect[RANK_BADGE_COUNT][RANK_BADGE_MIPS];
static ImVec2 g_badge_uv[RANK_BADGE_COUNT][RANK_BADGE_MIPS][2];
static int g_badges_ok;
static void badges_reserve(ImFontAtlas *a) {
    for (int b = 0; b < RANK_BADGE_COUNT; b++)
        for (int m = 0; m < RANK_BADGE_MIPS; m++) g_badge_rect[b][m] = a->AddCustomRectRegular(k_rank_badge_sizes[m], k_rank_badge_sizes[m]);
}
static void badges_fill(ImFontAtlas *a, unsigned char *px, int w) {     /* after the atlas was built: the pictures into their rectangles */
    unsigned char *raw = px ? (unsigned char *)malloc(RANK_BADGE_RAW) : NULL;
    long n = raw ? inflate_mini(k_rank_badges_z, RANK_BADGE_Z, raw, RANK_BADGE_RAW) : -1;
    const unsigned char *p = raw;
    int ok = n == RANK_BADGE_RAW;
    for (int b = 0; b < RANK_BADGE_COUNT && ok; b++)
        for (int m = 0; m < RANK_BADGE_MIPS && ok; m++) {
            int sz = k_rank_badge_sizes[m];
            const ImFontAtlasCustomRect *r = a->GetCustomRectByIndex(g_badge_rect[b][m]);
            if (!r->IsPacked()) { ok = 0; break; }
            for (int y = 0; y < sz; y++) memcpy(px + ((size_t)(r->Y + y) * (size_t)w + r->X) * 4, p + (size_t)y * sz * 4, (size_t)sz * 4);
            p += (size_t)sz * sz * 4;
            a->CalcCustomRectUV(r, &g_badge_uv[b][m][0], &g_badge_uv[b][m][1]);
        }
    free(raw);
    g_badges_ok = ok;
    if (!ok) printf("menu: rank emblems: the pictures could not be unpacked (%ld bytes); simple shapes drawn instead\n", n);
}

static void im_init(int h) {
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = NULL; io.LogFilename = NULL;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.BackendPlatformName = "ssbu_menu (display.c window messages)";
    io.BackendRendererName = "nvn_vk_menu (Vulkan, dynamic rendering)";
    ImGui::StyleColorsDark();
    ImGuiStyle &st = ImGui::GetStyle();
    st.WindowRounding = 6.0f; st.FrameRounding = 4.0f; st.GrabRounding = 4.0f; st.WindowBorderSize = 1.0f;
    st.Colors[ImGuiCol_WindowBg].w = 0.92f;
    float px = (float)h / 40.0f;
    if (px < 15.0f) px = 15.0f;
    if (px > 40.0f) px = 40.0f;
    g_base_h = (float)h;
#ifdef _WIN32
    char font[MAX_PATH];
    UINT n = GetWindowsDirectoryA(font, MAX_PATH);
    snprintf(font + n, sizeof font - n, "\\Fonts\\segoeui.ttf");
    ImFont *f = GetFileAttributesA(font) != INVALID_FILE_ATTRIBUTES ? io.Fonts->AddFontFromFileTTF(font, px) : NULL;
#else
    /* a sans-serif font of the system (Debian / Ubuntu, Fedora, Arch / SteamOS, macOS), else ImGui's own */
    static const char *const fonts[] = {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/google-noto/NotoSans-Regular.ttf", "/usr/share/fonts/google-noto-vf/NotoSans[wght].ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf", "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", "/System/Library/Fonts/Supplemental/Arial.ttf", "/Library/Fonts/Arial.ttf"};
    char font[MAX_PATH] = "";
    ImFont *f = NULL;
    for (size_t i = 0; i < sizeof fonts / sizeof fonts[0] && !f; i++) {
        struct stat st;
        if (stat(fonts[i], &st) == 0 && S_ISREG(st.st_mode)) { snprintf(font, sizeof font, "%s", fonts[i]); f = io.Fonts->AddFontFromFileTTF(font, px); }
    }
    ImGui::GetPlatformIO().Platform_SetClipboardTextFn = clip_set;      /* the system clipboard, through the window thread */
    ImGui::GetPlatformIO().Platform_GetClipboardTextFn = clip_get;
#endif
    if (!f) { ImFontConfig c; c.SizePixels = px; io.Fonts->AddFontDefault(&c); }
    else snprintf(g_main_font, sizeof g_main_font, "%s", font);
    g_menu_px = px;
    {   /* (2026-11-07) the score over online fights: digits only, big and bold (a bold system font, else the font above) */
        static const ImWchar digits[] = {0x20, 0x20, 0x30, 0x39, 0};
#ifdef _WIN32
        char bold[MAX_PATH]; UINT bn = GetWindowsDirectoryA(bold, MAX_PATH); snprintf(bold + bn, sizeof bold - bn, "\\Fonts\\segoeuib.ttf");
        const char *const bolds[] = {bold};
#else
        const char *const bolds[] = {"/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Bold.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf", "/System/Library/Fonts/Supplemental/Arial Bold.ttf", font};
#endif
        for (size_t i = 0; i < sizeof bolds / sizeof bolds[0] && !g_font_score; i++) {
            FILE *t = bolds[i][0] ? fopen(bolds[i], "rb") : NULL;
            if (t) { fclose(t); g_font_score = io.Fonts->AddFontFromFileTTF(bolds[i], px * 2.6f, NULL, digits); }
        }
    }
#ifndef _WIN32
    {   /* the on-screen keyboard (osk.c): the same sans font, big, with the symbols its keys and typed text use */
        static const ImWchar osk_ranges[] = {0x20, 0x17f, 0x2000, 0x20cf, 0x2190, 0x21ff, 0x2300, 0x23ff, 0x2460, 0x24ff, 0};
        float opx = px * 2.4f;
        if (opx < 30.0f) opx = 30.0f;
        if (f) g_font_osk = io.Fonts->AddFontFromFileTTF(font, opx, NULL, osk_ranges);
        if (!g_font_osk) { ImFontConfig c; c.SizePixels = opx; g_font_osk = io.Fonts->AddFontDefault(&c); }
    }
#endif
    st.ScaleAllSizes(px / 15.0f);
    int bpp = 0;
    badges_reserve(io.Fonts);
    io.Fonts->GetTexDataAsRGBA32(&g_font_px, &g_font_w, &g_font_h, &bpp);
    badges_fill(io.Fonts, g_font_px, g_font_w);
    io.Fonts->SetTexID((ImTextureID)1);
    QueryPerformanceFrequency(&g_qpf);
    g_im_ready = 1;
    printf("menu: Dear ImGui %s ready: font %s %.0f px, atlas %dx%d\n", ImGui::GetVersion(), f ? font : "(built-in)", px, g_font_w, g_font_h);
    fflush(stdout);
}
extern "C" const unsigned char *menu_font_rgba(int *w, int *h) { *w = g_font_w; *h = g_font_h; return g_font_px; }
static volatile LONG g_font_gen;                      /* (2026-12-04) the atlas was built again: nvn_vk_menu.c uploads it again */
extern "C" int menu_font_gen(void) { return (int)g_font_gen; }
extern "C" int menu_image_take(int *id, unsigned char **rgba, int *w, int *h) { return hall_art_take(id, rgba, w, h); }

/* (2026-12-04) the game's own menu font (Rodin NTLG, the one the game draws its menus with; CFF outlines, which ImGui's
 * TrueType reader cannot take) for the hall screen: once the game has loaded it (nnfontll.c keeps every font the game
 * loads), its Latin characters are drawn by nnfontll's rasteriser into custom glyphs of two new fonts of the atlas (the
 * system font underneath for everything else), the atlas is built again and uploaded again (menu_font_gen).
 * SSBU_MENU_GAME_FONT=0: off. */
extern "C" int nnfont_has(const char *family);
extern "C" int nnfont_glyph(const char *family, uint32_t code, float px, uint8_t **bits, int *w, int *h, int *lo_x, int *top, float *advance);
static ImFont *g_font_game, *g_font_game_big;          /* NULL until the game's font came (ImGui::GetFont() then) */
static int g_game_font_state;                          /* 0 waiting, 1 in use, -1 off / failed */
static ULONGLONG g_game_font_check;
struct GameGlyph { ImFont *font; ImWchar code; int rect, w, h, lo_x, top; float adv; uint8_t *bits; };
static ImVector<GameGlyph> g_game_glyphs;
static ImFont *game_font_add(const char *family, float px) {
    ImGuiIO &io = ImGui::GetIO();
    ImFontConfig c; c.SizePixels = px;
    ImFont *f = g_main_font[0] ? io.Fonts->AddFontFromFileTTF(g_main_font, px, &c) : io.Fonts->AddFontDefault(&c);
    if (!f) return NULL;
    const float em = px * 0.80f;                        /* (ImGui's size is the line height; an em is about 4/5 of it) */
    static const ImWchar ranges[][2] = {{0x20, 0x7e}, {0xa0, 0xff}, {0x2013, 0x2014}, {0x2018, 0x201d}, {0x2022, 0x2022}, {0x2026, 0x2026}};
    for (size_t r = 0; r < sizeof ranges / sizeof ranges[0]; r++)
        for (int ch = ranges[r][0]; ch <= ranges[r][1]; ch++) {
            GameGlyph g; memset(&g, 0, sizeof g);
            if (!nnfont_glyph(family, (uint32_t)ch, em, &g.bits, &g.w, &g.h, &g.lo_x, &g.top, &g.adv)) continue;
            g.font = f; g.code = (ImWchar)ch; g.rect = -1;
            if (g.bits && g.w > 0 && g.h > 0) g.rect = io.Fonts->AddCustomRectFontGlyph(f, (ImWchar)ch, g.w, g.h, g.adv, ImVec2((float)g.lo_x, 0));
            g_game_glyphs.push_back(g);
        }
    return f;
}
static void game_font_try(void) {
    if (g_game_font_state || !g_im_ready) return;
    ULONGLONG now = GetTickCount64();
    if (now < g_game_font_check) return;
    g_game_font_check = now + 1000;
    const char *e = getenv("SSBU_MENU_GAME_FONT");
    if (e && e[0] == '0') { g_game_font_state = -1; return; }
    static const char *const body = "nintendoP_RodinNTLG-EB", *const big = "nintendoP_RodinNTLG-UB";
    if (!nnfont_has(body) || !nnfont_has(big)) return;
    ImGuiIO &io = ImGui::GetIO();
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    g_font_game = game_font_add(body, g_menu_px * 1.5f);
    g_font_game_big = game_font_add(big, g_menu_px * 3.2f);
    io.Fonts->ClearTexData();
    int bpp = 0;
    io.Fonts->GetTexDataAsRGBA32(&g_font_px, &g_font_w, &g_font_h, &bpp);
    badges_fill(io.Fonts, g_font_px, g_font_w);
    int placed = 0;
    for (int i = 0; i < g_game_glyphs.Size; i++) {
        GameGlyph &g = g_game_glyphs[i];
        float base = floorf(g.font->Ascent + 0.5f);
        if (g.rect >= 0) {
            const ImFontAtlasCustomRect *r = io.Fonts->GetCustomRectByIndex(g.rect);
            if (r->IsPacked()) {
                for (int y = 0; y < g.h; y++) for (int x = 0; x < g.w; x++) {
                    unsigned char *q = g_font_px + ((size_t)(r->Y + y) * (size_t)g_font_w + r->X + x) * 4;
                    q[0] = q[1] = q[2] = 255; q[3] = g.bits[y * g.w + x];
                }
                placed++;
            }
        }
        ImFontGlyph *fg = (ImFontGlyph *)g.font->FindGlyphNoFallback(g.code);
        if (fg) {                                       /* the custom glyph's place under the line's top: the base font's ascent */
            if (g.rect >= 0) { fg->Y0 = base - (float)g.top; fg->Y1 = fg->Y0 + (float)g.h; }
            fg->AdvanceX = g.adv;
        }
        free(g.bits); g.bits = NULL;
    }
    if (g_font_game) g_font_game->BuildLookupTable();
    if (g_font_game_big) g_font_game_big->BuildLookupTable();
    g_game_glyphs.clear();
    io.Fonts->SetTexID((ImTextureID)1);
    InterlockedIncrement(&g_font_gen);
    g_game_font_state = placed ? 1 : -1;
    QueryPerformanceCounter(&t1);
    printf("menu: game font %s / %s in use: %d characters, atlas %dx%d (%.0f ms)\n", body, big, placed, g_font_w, g_font_h,
           (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)g_qpf.QuadPart);
    fflush(stdout);
}

/* the pad, read every frame (also while the menu is closed: the combination that opens it) */
static void pad_feed(ImGuiIO &io, uint64_t b) {
    struct { int bit; ImGuiKey k; } m[] = {
        {B_A, ImGuiKey_GamepadFaceDown}, {B_B, ImGuiKey_GamepadFaceRight}, {B_Y, ImGuiKey_GamepadFaceLeft}, {B_X, ImGuiKey_GamepadFaceUp},
        {B_ZL, ImGuiKey_GamepadL2}, {B_ZR, ImGuiKey_GamepadR2}, {B_LEFT, ImGuiKey_GamepadDpadLeft}, {B_RIGHT, ImGuiKey_GamepadDpadRight},
        {B_UP, ImGuiKey_GamepadDpadUp}, {B_DOWN, ImGuiKey_GamepadDpadDown}};
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) io.AddKeyEvent(m[i].k, (b & BIT(m[i].bit)) != 0);
}

static void tag(int restart, int changed) {
    ImGui::SameLine();
    if (!restart) ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f), "[live]");
    else ImGui::TextColored(changed ? ImVec4(1.0f, 0.75f, 0.2f, 1.0f) : ImVec4(0.6f, 0.6f, 0.6f, 1.0f), changed ? "[restart: changed]" : "[restart]");
}
static bool combo(const char *label, int *v, const char *const *names, int n) { return ImGui::Combo(label, v, names, n); }
static void help(const char *s) { ImGui::PushTextWrapPos(0.0f); ImGui::TextDisabled("%s", s); ImGui::PopTextWrapPos(); }

/* ------------------------------------------------------------------ ranks (2026-12-01, tools/net/ladder.py)
 * The rank codes the lobby sends (NET_RANK_*): 1 placement, 2..19 Hierro III .. Diamante I, 20 Maestro, 21 Gran Maestro,
 * 22 Leyenda. The emblem is the rank's picture (media/ranks, the same files as the web page /ladder; badges_fill); placement
 * has one too (unranked.png, a grey shield with "?"; a dashed outline with "?" without the pictures). Without the pictures (they could not be unpacked) a shield in the rank's colour is
 * drawn: one to three pips for the division (I = three), a star for Maestro and above. */
static const char *const k_rank_metal[6] = {"Hierro", "Bronce", "Plata", "Oro", "Platino", "Diamante"};
static const ImU32 k_rank_dark[6] = {IM_COL32(0x6b, 0x6f, 0x76, 255), IM_COL32(0x9a, 0x5a, 0x2c, 255), IM_COL32(0x8d, 0x98, 0xa5, 255),
                                     IM_COL32(0xb8, 0x86, 0x0b, 255), IM_COL32(0x2a, 0x9d, 0x8f, 255), IM_COL32(0x3b, 0x6f, 0xd8, 255)};
static const ImU32 k_rank_light[6] = {IM_COL32(0x9a, 0xa0, 0xa8, 140), IM_COL32(0xd0, 0x8a, 0x52, 140), IM_COL32(0xdf, 0xe5, 0xec, 140),
                                      IM_COL32(0xf5, 0xcf, 0x55, 140), IM_COL32(0x7f, 0xe0, 0xd3, 140), IM_COL32(0x9c, 0xc0, 0xff, 140)};
static const char *rank_name(int code, char *buf, size_t n) {
    if (code == NET_RANK_LEYENDA) snprintf(buf, n, "Leyenda");
    else if (code == NET_RANK_GRAN_MAESTRO) snprintf(buf, n, "Gran Maestro");
    else if (code == NET_RANK_MAESTRO) snprintf(buf, n, "Maestro");
    else if (code >= NET_RANK_FIRST && code <= NET_RANK_LAST_DIV) { int i = code - NET_RANK_FIRST; snprintf(buf, n, "%s %s", k_rank_metal[i / 3], i % 3 == 0 ? "III" : i % 3 == 1 ? "II" : "I"); }
    else if (code == NET_RANK_PLACEMENT) snprintf(buf, n, "Placement");
    else snprintf(buf, n, "%s", "");
    return buf;
}
static ImU32 rank_color(int code) {                    /* the rank's main colour (text next to the emblem) */
    if (code == NET_RANK_LEYENDA) return IM_COL32(0xff, 0xe3, 0x8f, 255);      /* (its picture: white gold with a halo) */
    if (code == NET_RANK_GRAN_MAESTRO) return IM_COL32(0xd9, 0x8c, 0xff, 255); /* (royal purple and gold, winged) */
    if (code == NET_RANK_MAESTRO) return IM_COL32(0xb3, 0x86, 0xff, 255);
    if (code >= NET_RANK_FIRST && code <= NET_RANK_LAST_DIV) return k_rank_light[(code - NET_RANK_FIRST) / 3] | IM_COL32(0, 0, 0, 255);
    return IM_COL32(0x9a, 0x9a, 0x93, 255);
}
static void draw_emblem(ImDrawList *dl, ImVec2 c, float s, int code, float alpha = 1.0f) {
    if (code <= NET_RANK_NONE || code > NET_RANK_LEYENDA) return;
    if ((code >= NET_RANK_FIRST || code == NET_RANK_PLACEMENT) && g_badges_ok) {        /* the picture: the smallest size at least as big as drawn */
        int b = code == NET_RANK_PLACEMENT ? RANK_BADGE_UNRANKED : code - NET_RANK_FIRST, m = 0;     /* (2026-12-01, owner: placement has its picture too) */
        for (int k = RANK_BADGE_MIPS - 1; k >= 0; k--) if ((float)k_rank_badge_sizes[k] >= s) { m = k; break; }
        float h = s * 0.5f;
        dl->AddImage((ImTextureID)1, ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), g_badge_uv[b][m][0], g_badge_uv[b][m][1],
                     IM_COL32(255, 255, 255, (int)(255 * alpha)));
        return;
    }
    static const float shape[][2] = {{-0.40f, -0.46f}, {0.40f, -0.46f}, {0.40f, 0.02f}, {0.36f, 0.18f}, {0.25f, 0.32f}, {0.12f, 0.42f}, {0.0f, 0.48f},
                                     {-0.12f, 0.42f}, {-0.25f, 0.32f}, {-0.36f, 0.18f}, {-0.40f, 0.02f}};
    const int np = (int)(sizeof shape / sizeof shape[0]);
    ImVec2 outer[16], inner[16];
    for (int i = 0; i < np; i++) {
        outer[i] = ImVec2(c.x + shape[i][0] * s, c.y + shape[i][1] * s);
        inner[i] = ImVec2(c.x + shape[i][0] * s * 0.68f, c.y + (shape[i][1] * 0.68f + 0.02f) * s);
    }
    auto fade = [alpha](ImU32 col) { return (col & 0x00FFFFFF) | ((ImU32)(((col >> 24) & 255) * alpha) << 24); };
    if (code == NET_RANK_PLACEMENT) {
        for (int i = 0; i < np; i += 1) if (i % 2 == 0) dl->AddLine(outer[i], outer[(i + 1) % np], fade(IM_COL32(0x8a, 0x8a, 0x85, 255)), s * 0.07f);
        ImFont *f = ImGui::GetFont();
        ImVec2 ts = f->CalcTextSizeA(s * 0.5f, FLT_MAX, 0.0f, "?");
        dl->AddText(f, s * 0.5f, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), fade(IM_COL32(0x8a, 0x8a, 0x85, 255)), "?");
        return;
    }
    ImU32 dark, light, rim;
    if (code >= NET_RANK_FIRST && code <= NET_RANK_LAST_DIV) { int m = (code - NET_RANK_FIRST) / 3; dark = k_rank_dark[m]; light = k_rank_light[m]; rim = dark; }
    else if (code == NET_RANK_MAESTRO) { dark = IM_COL32(0x6d, 0x28, 0xd9, 255); light = IM_COL32(0xc4, 0xa1, 0xff, 140); rim = dark; }
    else if (code == NET_RANK_GRAN_MAESTRO) { dark = IM_COL32(0x5b, 0x16, 0x9e, 255); light = IM_COL32(0xd9, 0x8c, 0xff, 140); rim = IM_COL32(0xff, 0xd5, 0x4a, 255); }
    else { dark = IM_COL32(0xb9, 0x1c, 0x1c, 255); light = IM_COL32(0xff, 0x8a, 0x7a, 140); rim = IM_COL32(0xff, 0xd5, 0x4a, 255); }
    dl->AddConvexPolyFilled(outer, np, fade(dark));
    dl->AddPolyline(outer, np, fade(rim), ImDrawFlags_Closed, s * 0.05f);
    dl->AddConvexPolyFilled(inner, np, fade(light));
    if (code >= NET_RANK_FIRST && code <= NET_RANK_LAST_DIV) {
        int pips = (code - NET_RANK_FIRST) % 3 + 1;
        for (int k = 0; k < pips; k++) dl->AddCircleFilled(ImVec2(c.x + (k - (pips - 1) * 0.5f) * s * 0.175f, c.y + s * 0.02f), s * 0.067f, fade(IM_COL32(255, 255, 255, 235)), 12);
    } else {                                             /* a five-pointed star: the centre pentagon and five triangles */
        ImU32 sc = fade(code == NET_RANK_LEYENDA ? IM_COL32(0xff, 0xd5, 0x4a, 255) : IM_COL32(255, 255, 255, 255));
        ImVec2 o[5], in[5];
        for (int k = 0; k < 5; k++) {
            float a0 = -1.5707963f + k * 1.2566371f, a1 = a0 + 0.6283185f;
            o[k] = ImVec2(c.x + cosf(a0) * s * 0.23f, c.y + s * 0.03f + sinf(a0) * s * 0.23f);
            in[k] = ImVec2(c.x + cosf(a1) * s * 0.095f, c.y + s * 0.03f + sinf(a1) * s * 0.095f);
        }
        dl->AddConvexPolyFilled(in, 5, sc);
        for (int k = 0; k < 5; k++) dl->AddTriangleFilled(o[k], in[k], in[(k + 4) % 5], sc);
    }
}
/* an emblem as an ImGui item of size s at the cursor (tables, the F1 page) */
static void emblem_item(int code, float s) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(s * 0.85f, s));
    draw_emblem(ImGui::GetWindowDrawList(), ImVec2(p.x + s * 0.425f, p.y + s * 0.5f), s, code);
}
/* one sentence: why the last game counted the way it did (NET_WHY_*), for this player */
static const char *rank_why(const NetLadder &ld, char *buf, size_t n) {
    const char *o = ld.game_opp[0] ? ld.game_opp : "your rival";
    switch (ld.game_why) {
    case NET_WHY_SAME_NET: snprintf(buf, n, "Not counted: you and %s play from the same network.", o); break;
    case NET_WHY_PAIR_CAP: snprintf(buf, n, "Daily limit against %s reached: no more points from them until tomorrow. Play other people!", o); break;
    case NET_WHY_REVIEW: snprintf(buf, n, "Waiting for review: the game was won without losing a stock, very fast."); break;
    case NET_WHY_DISPUTED: snprintf(buf, n, "Not counted: the two games did not agree (a desync or a cut connection)."); break;
    case NET_WHY_DRAW: snprintf(buf, n, "A draw: not counted."); break;
    case NET_WHY_UNRANKED: snprintf(buf, n, "Not counted: %s has no ranked account.", o); break;
    case NET_WHY_OPP_LEFT: snprintf(buf, n, "%s left the game: it counts as your win.", o); break;
    case NET_WHY_YOU_LEFT: snprintf(buf, n, "You left the game: it counts as a loss."); break;
    case NET_WHY_REDUCED: snprintf(buf, n, "Counted at %d%%: many games in a row against %s today.", ld.game_weight, o); break;
    case NET_WHY_VOID: snprintf(buf, n, "Taken back by the admin."); break;
    case NET_WHY_PLACEMENT_OPP: snprintf(buf, n, "Counted at %d%%: %s is still in placement (their first 10 games).", ld.game_weight, o); break;
    default: buf[0] = 0; break;
    }
    return buf;
}

static void sec_display(int cw, int ch) {
    int wm = display_window_mode();
    S.window = wm;
    if (combo("Window", &S.window, k_window, N(k_window))) { display_set_window_mode(S.window); ini("window", k_window[S.window]); }
    tag(0, 0);
    {   /* a screen that is not k x 60 Hz (75, 144, 165 Hz ...): the game is 60 frames per second, so frames cannot all stay
         * on screen equally long and motion stutters (testers, 2026-10-20: "frame pacing is terrible, 144 Hz screen") */
        double hz; int k; display_refresh_info(&hz, &k);
        int rs_from, rs_to; display_refresh_switched(&rs_from, &rs_to);
        if (rs_to) {       /* (2026-11-06) refresh_switch = auto set the screen to a k x 60 Hz mode while the game runs */
            ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), "Screen set from %d Hz to %d Hz while the game runs: every frame is shown equally long.", rs_from, rs_to);
            help("Windows puts the old rate back when the game closes. graphics.ini refresh_switch = off: the screen is never changed.");
        }
        if (hz > 30 && k == 0) {
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1), "Your screen runs at %.0f Hz: not a multiple of 60, so motion is uneven.", hz);
#ifdef _WIN32
            help("The game runs at 60 frames per second. Set the screen to 120 Hz (or 60 Hz) in Windows Settings > Display > "
                 "Advanced display > Refresh rate, and the game locks to it: every frame is shown equally long. "
                 "Or turn on G-Sync / FreeSync and play in fullscreen.");
#else
            help("The game runs at 60 frames per second. Set the screen to 120 Hz (or 60 Hz) in the system's display settings, "
                 "and the game locks to it: every frame is shown equally long. Or turn on G-Sync / FreeSync (VRR) and play in fullscreen.");
#endif
        } else if (hz > 30) ImGui::TextDisabled("Screen %.0f Hz: locked, %d refresh%s per game frame.", hz, k, k > 1 ? "es" : "");
    }
#ifdef _WIN32
    help("F11 also switches between the window and borderless at any time, Alt+Enter between the window and fullscreen. Fullscreen = borderless and always on top (no display mode change).");
#else
    help("Borderless = a window without a frame over the whole screen; fullscreen = the desktop's fullscreen (no display mode change).");
#endif
    int sz = S.size < 0 ? 0 : S.size;
    if (combo("Window size", &sz, k_size_name, N(k_size_name))) {
        S.size = sz;
        char v[16];
        display_set_client_size(k_sizes[sz][0], k_sizes[sz][1]);
        snprintf(v, sizeof v, "%d", k_sizes[sz][0]); ini("width", v);
        snprintf(v, sizeof v, "%d", k_sizes[sz][1]); ini("height", v);
    }
    tag(0, 0);
    ImGui::TextDisabled("now %d x %d (the windowed size is kept for later when borderless)", cw, ch);
    ImGui::Separator();
    if (combo("Vsync / pacing", &S.vsync, k_vsync, N(k_vsync))) ini("vsync", k_vsync[S.vsync]);
    tag(1, S.vsync != S0.vsync);
    help("auto: 'display' on a 60/120/240 Hz monitor, else 'clock'. display: the game's clock is the monitor's refresh. clock: our own 60 Hz clock. off: no wait, tearing. on: FIFO (two clocks). mailbox: as clock, mailbox only.");
    if (combo("Input latency", &S.latency, k_latency, N(k_latency))) ini("latency", k_latency[S.latency]);
    tag(1, S.latency != S0.latency);
    {   /* (2026-11-05, owner: "dice input latency normal y yo pense que la teniamos en lowest") "Play SSBU" runs at least 'low'
         * (run.py PLAY_DEFAULTS: 'lowest' by default since 2026-11-05, 'low' when chosen here): the mode IN USE is shown, not only the file's value.
         * (2026-11-28) the launcher no longer sets it: normal is the default (gfx_options.c ini_migrate_latency), this file's choice is the one in use. */
        int lm = latency_mode(); if (lm < 0 || lm > 2) lm = 0;
        if (lm != gfx_latency()) ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), "in use now: %s (SSBU_LATENCY is set: it wins over this choice)", k_latency[lm]);
        else ImGui::TextDisabled("in use now: %s", k_latency[lm]);
        help("normal: the game reads the controller at the start of the frame. low: it reads it a few ms later, just in time for the frame to be ready (same smoothness). lowest: as low, and each picture is shown as soon as it is ready (about 4 ms less; frames may be shown unevenly, best with G-Sync / FreeSync).");
    }
    if (combo("Renderer", &S.renderer, k_renderer, N(k_renderer))) ini("renderer", k_renderer[S.renderer]);
    tag(1, S.renderer != S0.renderer);
    ImGui::InputText("GPU", S.gpu, sizeof S.gpu);
    if (ImGui::IsItemDeactivatedAfterEdit()) ini("gpu", S.gpu[0] ? S.gpu : "auto");
    tag(1, strcmp(S.gpu, S0.gpu) != 0);
    ImGui::TextDisabled("in use: %s   (auto, a number of the list in the log, or a part of the name)", nvn_vk_device_name());
}
static void sec_graphics(void) {
    if (ImGui::SliderFloat("Resolution scale", &S.scale, 0.25f, 2.0f, "%.2f")) S.scale = floorf(S.scale * 20.0f + 0.5f) / 20.0f;
    if (ImGui::IsItemDeactivatedAfterEdit()) { char v[16]; snprintf(v, sizeof v, "%.2f", S.scale); ini("resolution_scale", v); }
    tag(1, fabsf(S.scale - S0.scale) > 0.001f);
    ImGui::TextDisabled("1.00 = 1920 x 1080 inside; 0.50 = 960 x 540 (weak GPU); above 1 = supersampling (strong GPU)");
    if (combo("Anisotropic filtering", &S.aniso, k_aniso, N(k_aniso))) ini("anisotropic_filtering", k_aniso[S.aniso]);
    tag(1, S.aniso != S0.aniso);
    if (combo("Profile", &S.profile, k_profile, N(k_profile))) ini("profile", k_profile[S.profile]);
    tag(1, S.profile != S0.profile);
    ImGui::TextDisabled("low = scale 0.50, filtering game, vsync clock (those three keys are then not used)");
    if (combo("Shader wait", &S.wait, k_wait, N(k_wait))) ini("shader_wait", k_wait[S.wait]);
    tag(1, S.wait != S0.wait);
    if (combo("Shader preparation", &S.prepare, k_prepare, N(k_prepare))) ini("shader_prepare", k_prepare[S.prepare]);
    tag(1, S.prepare != S0.prepare);
    if (combo("Shader loading", &S.load, k_load, N(k_load))) ini("shader_load", k_load[S.load]);
    tag(1, S.load != S0.load);
    {   const GfxOptions *go = gfx_options();      /* (2026-11-02) what auto chose, and why: the memory a 16 GB PC lacks */
        if (go->shader_load_auto) ImGui::TextDisabled("auto: this PC has %d GB of RAM, so %s. loading uses ~4 GB less memory (16 GB PCs).", go->ram_gb, go->shader_load == 1 ? "loading" : "start");
        else ImGui::TextDisabled("auto (recommended) = loading with 16 GB of RAM or less (~4 GB less memory), start with more");
    }
    {   /* (2026-12-07, owner: "low_memory should be a toggle, OFF by default, and turning it on must show two warnings") */
        static int ask;                             /* 1 first warning open, 2 second */
        bool lm = S.lowmem != 0;
        if (ImGui::Checkbox("Low memory mode (8 GB PCs)", &lm)) {
            if (lm && gfx_options()->low_mem_auto) { S.lowmem = 1; ini("low_memory", "auto"); printf("menu: low memory mode turned on (auto: under 12 GB of RAM)\n"); fflush(stdout); }
            else if (lm) ask = 1;                   /* 12 GB or more: on only after both warnings */
            else { S.lowmem = 0; ini("low_memory", "off"); printf("menu: low memory mode turned off\n"); fflush(stdout); }
        }
        tag(1, S.lowmem != S0.lowmem);
        if (gfx_options()->low_mem_auto) help("This PC has under 12 GB of RAM, so it is on by itself (recommended): about 3 GB less memory, small hitches the first time an effect shows up.");
        else help("Off = normal (recommended with 12 GB of RAM or more). On = for PCs with 8 GB of RAM: about 3 GB less memory, but small hitches the first time an effect shows up.");
        if (ask == 1 && !ImGui::IsPopupOpen("LOW MEMORY MODE (1/2)##lm")) ImGui::OpenPopup("LOW MEMORY MODE (1/2)##lm");
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("LOW MEMORY MODE (1/2)##lm", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.2f, 1), "WARNING 1 of 2: this mode is ONLY for PCs with 8 GB of RAM.");
            ImGui::Spacing();
            ImGui::TextUnformatted("It uses about 3 GB less memory, but:\n"
                                   "  - the game can hitch (a short freeze) the first time an effect or a stage shows up,\n"
                                   "  - in a fight online that hitch can also be felt by your opponent.\n"
                                   "With 16 GB of RAM or more you do NOT need it: leave it off.");
            ImGui::Spacing();
            if (ImGui::Button("No, leave it off")) { ask = 0; ImGui::CloseCurrentPopup(); }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if (ImGui::Button("Continue")) { ask = 2; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
        if (ask == 2 && !ImGui::IsPopupOpen("LOW MEMORY MODE (2/2)##lm")) ImGui::OpenPopup("LOW MEMORY MODE (2/2)##lm");
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("LOW MEMORY MODE (2/2)##lm", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.2f, 1), "WARNING 2 of 2: are you sure you want to turn on the low memory mode?");
            ImGui::Spacing();
            ImGui::TextUnformatted("It starts at the next start of the game (close it and open it again).\n"
                                   "To turn it off later: F1 > Graphics > untick \"Low memory mode\".");
            ImGui::Spacing();
            if (ImGui::Button("No, leave it off##2")) { ask = 0; ImGui::CloseCurrentPopup(); }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if (ImGui::Button("Yes, turn it on")) {
                S.lowmem = 1; ini("low_memory", "on"); ask = 0; ImGui::CloseCurrentPopup();
                printf("menu: low memory mode turned on after the two warnings\n"); fflush(stdout);
            }
            ImGui::EndPopup();
        }
    }
    if (combo("Console mode", &S.console, k_console, N(k_console))) ini("console_mode", k_console[S.console]);
    tag(1, S.console != S0.console);
    bool ov = S.overlay != 0;
    if (ImGui::Checkbox("Frame time overlay", &ov)) apply_overlay(ov);
    tag(0, 0);
    ImGui::TextDisabled("in the picture (top left), in the window title and as a 'frame-time:' log line every second");
    bool so = S.stats != 0;
    if (ImGui::Checkbox("Stats overlay (F2)", &so)) apply_stats(so);
    tag(0, 0);
    ImGui::TextDisabled("top right: fps, frame time, online state, ping, input delay, rollback, run-ahead");
}
static void sec_audio(void) {
    int cur = nnaudio_volume();
    int v = S.volume < 0 ? (cur >= 0 ? cur : 100) : S.volume;
    const bool dis_1 = cur < 0;
    if (dis_1) ImGui::BeginDisabled();
    if (ImGui::SliderInt("Volume", &v, 0, 100, "%d %%")) { S.volume = v; nnaudio_set_volume(v); }
    if (ImGui::IsItemDeactivatedAfterEdit()) { char t[8]; snprintf(t, sizeof t, "%d", S.volume); ini("volume", t); }
    if (dis_1) ImGui::EndDisabled();
    tag(0, 0);
    if (cur < 0) help("No sound device in this copy (test copies, SSBU_AUDIO_MUTE): the volume is saved for the copies a person plays.");
    if (ImGui::Button("Volume: auto (100 %)")) { S.volume = -1; nnaudio_set_volume(100); ini("volume", "auto"); }
    ImGui::Separator();
    help("Music and sound effects apart: the game's own Options > Sound (it mixes them itself; the PC gets the finished mix, and this volume scales all of it).");
}
/* ------------------------------------------------------------------ the Controls page: remapping of the keyboard and of every
 * controller (nnpad_sdl.c writes controllers.ini; all of it is used at once). The game's own actions next to each control are
 * the game's DEFAULT controls (its Options > Controls can change them per player name). */
static const char *const k_target_label[24] = {"A", "B", "X", "Y", "L-stick click", "R-stick click", "L", "R", "ZL", "ZR", "+ (Plus)", "- (Minus)",
    "D-pad left", "D-pad up", "D-pad right", "D-pad down", "Left stick left", "Left stick up", "Left stick right", "Left stick down",
    "Right stick left", "Right stick up", "Right stick right", "Right stick down"};
static const char *const k_action[24] = {"attack", "special", "jump", "jump", "-", "-", "grab", "grab", "shield", "shield", "pause", "pause",
    "taunt", "taunt", "taunt", "taunt", "move", "move / jump", "move", "move / crouch", "smash attack", "smash attack", "smash attack", "smash attack"};
static const char *const k_display_order_note = "Order: the Switch Pro Controller's buttons, then the d-pad, then the two sticks.";
static int g_ctl_dev = -1;          /* -1 = the keyboard, else the index of a controller (nnpad_list) */
static int g_ctl_scope = 1;         /* 1 = every controller of this kind, 0 = this controller only */
static int g_pcap = -1;             /* a controller target waiting for "press the button / stick direction" */
static ULONGLONG g_cap_t0;          /* when the waiting (keyboard or controller) began */
#define CAPTURE_MS 6000
static NnPadDev g_devs[16];
static int g_ndev;
static ULONGLONG g_devs_at;
static void capture_cancel(const char *why) {
    if (g_capture >= 0 || g_pcap >= 0) { printf("menu: rebinding of %s cancelled (%s)\n", nnpad_target_name(g_capture >= 0 ? g_capture : g_pcap), why); fflush(stdout); }
    g_capture = -1;
    if (g_pcap >= 0) nnpad_capture_end();
    g_pcap = -1;
}
static int capturing(void) { return g_capture >= 0 || g_pcap >= 0; }
static const NnPadDev *ctl_dev(void) { for (int i = 0; i < g_ndev; i++) if (g_devs[i].index == g_ctl_dev) return &g_devs[i]; return NULL; }
/* once per frame (render thread): the controller capture and the time-outs */
static void capture_tick(uint64_t down) {
    if (!capturing()) return;
    ULONGLONG now = GetTickCount64();
    if (now - g_cap_t0 > CAPTURE_MS) { capture_cancel("time-out"); return; }
    if (g_capture >= 0 && (down & BIT(B_B))) { capture_cancel("B on a controller"); return; }      /* a keyboard key is wanted: B of a pad cancels */
    if (g_pcap >= 0) {
        char src[32];
        int r = nnpad_capture_poll(src, sizeof src);
        if (r == 1) {
            nnpad_target_set(g_ctl_dev, g_ctl_scope, g_pcap, src);
            printf("menu: %s of controller %d bound to %s (%s)\n", nnpad_target_name(g_pcap), g_ctl_dev, src, g_ctl_scope ? "its type profile" : "this controller only"); fflush(stdout);
            nnpad_capture_end(); g_pcap = -1;
        } else if (r == 2) capture_cancel("Home / Capture");
        else if (r < 0) capture_cancel("the controller is gone");
    }
}
static void test_area(int player) {
    int st[4];
    uint64_t b = player >= 0 ? nnhid_preview(player, st) : 0;
    if (player < 0) { ImGui::TextDisabled("Test: this device is not a player now."); return; }
    ImGui::Text("Test (player %d, what the game would get):", player + 1);
    static const char *const sh[16] = {"A", "B", "X", "Y", "LS", "RS", "L", "R", "ZL", "ZR", "+", "-", "<", "^", ">", "v"};
    for (int i = 0; i < 16; i++) {
        bool on = (b >> i & 1) != 0;
        if (i) ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4(0.95f, 0.55f, 0.15f, 1) : ImVec4(0.25f, 0.25f, 0.28f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? ImVec4(0.95f, 0.55f, 0.15f, 1) : ImVec4(0.25f, 0.25f, 0.28f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, on ? ImVec4(0.95f, 0.55f, 0.15f, 1) : ImVec4(0.25f, 0.25f, 0.28f, 1));
        ImGui::PushID(1000 + i);
        ImGui::SmallButton(sh[i]);
        ImGui::PopID();
        ImGui::PopStyleColor(3);
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    float r = ImGui::GetFontSize() * 1.6f;
    ImVec2 p = ImGui::GetCursorScreenPos();
    for (int s = 0; s < 2; s++) {
        ImVec2 c(p.x + r + s * (r * 2.6f), p.y + r);
        dl->AddCircle(c, r, IM_COL32(160, 160, 170, 255), 32, 1.5f);
        dl->AddCircleFilled(ImVec2(c.x + r * st[s * 2] / 32767.0f, c.y - r * st[s * 2 + 1] / 32767.0f), r * 0.18f, IM_COL32(240, 140, 40, 255));
    }
    ImGui::Dummy(ImVec2(r * 4.6f, r * 2.0f));
    ImGui::SameLine();
    ImGui::Text("left (%6d, %6d)\nright (%6d, %6d)", st[0], st[1], st[2], st[3]);
}
static void sec_controls(void) {
    if (GetTickCount64() - g_devs_at > 500) { g_devs_at = GetTickCount64(); g_ndev = nnpad_list(g_devs, 16); }
    const NnPadDev *dv = ctl_dev();
    if (g_ctl_dev >= 0 && !dv) { capture_cancel("the controller is gone"); g_ctl_dev = -1; }
    char cur[160];
    if (dv) snprintf(cur, sizeof cur, "%s (%s)%s", dv->name, nnpad_type_label(dv->type), dv->player >= 0 ? "" : " - no player");
    else snprintf(cur, sizeof cur, "Keyboard");
    const bool dis_2 = capturing();
    ImGui::TextColored(ImVec4(1, 0.85f, 0.3f, 1), "GameCube controller? Set up your buttons on the PRO CONTROLLER in the game (Options > Controls):");
    ImGui::TextColored(ImVec4(1, 0.85f, 0.3f, 1), "online every controller is read as a Pro Controller.");      /* (2026-11-04, gc_pro_notice) */
    {   /* (2026-11-03) every controller's vibration at once ([general] rumble of controllers.ini): off = nothing vibrates,
         * whatever the game's own (name tag) setting says */
        bool rumble = nnpad_rumble_on() != 0;
        if (ImGui::Checkbox("Vibration (rumble)", &rumble)) nnpad_rumble_set(rumble ? 1 : 0);
        ImGui::SameLine(); help("OFF: no controller vibrates, whatever the game's own setting (name tag controls) says. Used at once; kept in controllers.ini.");
    }
    if (dis_2) ImGui::BeginDisabled();
    if (ImGui::BeginCombo("Device", cur)) {
        if (ImGui::Selectable("Keyboard", g_ctl_dev < 0)) g_ctl_dev = -1;
        for (int i = 0; i < g_ndev; i++) {
            char l[200];
            if (g_devs[i].player >= 0) snprintf(l, sizeof l, "Player %d: %s (%s)##%d", g_devs[i].player + 1, g_devs[i].name, nnpad_type_label(g_devs[i].type), g_devs[i].index);
            else snprintf(l, sizeof l, "No player: %s (%s)##%d", g_devs[i].name, nnpad_type_label(g_devs[i].type), g_devs[i].index);
            if (ImGui::Selectable(l, g_ctl_dev == g_devs[i].index)) g_ctl_dev = g_devs[i].index;
        }
        ImGui::EndCombo();
    }
    if (dis_2) ImGui::EndDisabled();
    tag(0, 0);
    if (!g_ndev) { ImGui::SameLine(); ImGui::TextDisabled("(no controller connected)"); }
    dv = ctl_dev();
    static const char *const kp[] = {"auto", "nobody", "1", "2", "3", "4", "5", "6", "7", "8"};
    static const char *const pp[] = {"auto", "1", "2", "3", "4", "5", "6", "7", "8"};
    if (!dv) {
        int p = S.kb_player + 2;
        if (combo("Keyboard plays as player", &p, kp, N(kp))) { S.kb_player = p - 2; S0.kb_player = S.kb_player; nnpad_kb_player_set(S.kb_player); nnhid_kb_player_refresh(); }
        tag(0, 0);
        ImGui::SameLine(); ImGui::TextDisabled("now: %s", nnhid_kb_player() >= 0 ? kp[nnhid_kb_player() + 2] : "nobody");
    } else {
        int p = nnpad_player_cfg(dv->index) + 1;
        if (combo("Player", &p, pp, N(pp))) nnpad_player_assign(dv->index, p - 1);
        tag(0, 0);
        ImGui::SameLine(); ImGui::TextDisabled("now: %s", dv->player >= 0 ? pp[dv->player + 1] : "none");
        char every[64];
        snprintf(every, sizeof every, "Every %s controller", nnpad_type_label(dv->type));
        if (ImGui::RadioButton(every, g_ctl_scope == 1)) g_ctl_scope = 1;
        ImGui::SameLine();
        if (ImGui::RadioButton("This controller only", g_ctl_scope == 0)) g_ctl_scope = 0;
        ImGui::SameLine();
        ImGui::TextDisabled("changes are saved for: %s", g_ctl_scope ? "its kind (a profile used whenever one is connected)" : "this controller (its GUID)");
    }
    ImGui::TextDisabled("%s   %s", nnpad_config_path(), k_display_order_note);
    if (g_capture >= 0) ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "Press the KEY for %s ... %d s (Esc or B on a controller = cancel)", k_target_label[g_capture], (int)((CAPTURE_MS - (GetTickCount64() - g_cap_t0)) / 1000) + 1);
    if (g_pcap >= 0) ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "Press the BUTTON or push the STICK / TRIGGER for %s ... %d s (Esc or Home = cancel)", k_target_label[g_pcap], (int)((CAPTURE_MS - (GetTickCount64() - g_cap_t0)) / 1000) + 1);
    float tbl_h = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * (dv ? 7.4f : 4.6f);
    if (tbl_h < ImGui::GetFrameHeight() * 4) tbl_h = ImGui::GetFrameHeight() * 4;
    if (ImGui::BeginTable("map", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0, tbl_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Switch control", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("In the game (default)", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(dv ? "Bound to" : "Key", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < 24; i++) {
            char name[96];
            int from = 0;
            if (dv) from = nnpad_target_text(dv->index, i, name, sizeof name); else nnpad_vk_name(nnpad_kb_vk(i), name, sizeof name);
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(k_target_label[i]);
            ImGui::TableSetColumnIndex(1); ImGui::TextDisabled("%s", k_action[i]);
            ImGui::TableSetColumnIndex(2);
            if ((!dv && g_capture == i) || (dv && g_pcap == i)) ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "... waiting");
            else if (dv) { ImGui::TextUnformatted(name); ImGui::SameLine(); ImGui::TextDisabled(from == 2 ? "(this controller)" : from == 1 ? "(profile)" : "(default)"); }
            else ImGui::TextUnformatted(name);
            ImGui::TableSetColumnIndex(3);
            const bool dis_3 = capturing();
            if (dis_3) ImGui::BeginDisabled();
            if (ImGui::SmallButton("Change")) {
                g_cap_t0 = GetTickCount64();
                if (dv) { g_pcap = i; nnpad_capture_begin(dv->index); } else g_capture = i;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear")) { if (dv) nnpad_target_set(dv->index, g_ctl_scope, i, "none"); else nnpad_kb_bind(i, 0); }
            ImGui::SameLine();
            if (ImGui::SmallButton("Default")) { if (dv) nnpad_target_set(dv->index, g_ctl_scope, i, NULL); else nnpad_kb_bind(i, nnpad_kb_default(i)); }
            if (dis_3) ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    const bool dis_4 = capturing();
    if (dis_4) ImGui::BeginDisabled();
    if (dv) {
        char rl[96];
        snprintf(rl, sizeof rl, "Reset %s to the default", g_ctl_scope ? "the profile" : "this controller");
        if (ImGui::Button(rl)) nnpad_profile_reset(dv->index, g_ctl_scope);
        float tv[3];
        nnpad_tune_get(dv->index, tv);
        static const char *const tn[3] = {"Stick dead zone", "Stick outer zone (lower = more sensitive)", "Trigger threshold (ZL / ZR)"};
        static const float lo[3] = {0.0f, 0.5f, 0.05f}, hi[3] = {0.5f, 1.0f, 0.95f};
        static float edit[3];
        static int editing = -1;
        for (int k = 0; k < 3; k++) {
            float v = editing == k ? edit[k] : tv[k];
            if (ImGui::SliderFloat(tn[k], &v, lo[k], hi[k], "%.2f")) { edit[k] = v; editing = k; }
            if (ImGui::IsItemDeactivatedAfterEdit()) { nnpad_tune_set(dv->index, g_ctl_scope, k, v); editing = -1; }
        }
    } else {
        if (ImGui::Button("All keys back to the default")) for (int i = 0; i < 24; i++) nnpad_kb_bind(i, nnpad_kb_default(i));
    }
    if (dis_4) ImGui::EndDisabled();
    ImGui::Separator();
    test_area(dv ? dv->player : nnhid_kb_player());
}
/* ------------------------------------------------------------------ the Online page (net_relay.c / nnldn.c, docs/ONLINE.md)
 * The online code reads its graphics.ini keys once at the start (nnldn_register replaces the game's nn::ldn imports at boot
 * only when online play is on), so every control here is [restart]; "Restart the game now" starts this exe again with the
 * same command line and ends this copy (net_start of the new copy waits for the old one to be gone). */
#define ONLINE_DEFAULT_LOBBY "160.34.219.118:39500"      /* the project's public lobby server (host:port); a domain name can replace it */
static const char *const k_online_mode[] = {"off", "lan", "host", "join", "lobby"};
static const char *const k_online_name[] = {"Off", "Same network (LAN)", "Host a room (room code)", "Join with a code", "Lobby server (recommended)"};
static struct { int mode, last_mode; bool upnp, relay_only; int port2; char join[64], server[128]; } O, O0;
static void sec_online(void);
static int g_online_inited;
static volatile LONG g_osk_busy;
static char g_osk_text[64];
static volatile LONG g_osk_done;
static int ini_read(const char *key, char *out, int n) {       /* "key = value" of graphics.ini (the online code's own reading rule) */
    FILE *f = fopen(gfx_options()->path, "r");
    char ln[512];
    int found = 0;
    out[0] = 0;
    while (f && !found && fgets(ln, sizeof ln, f)) {
        char *s = ln;
        while (*s == ' ' || *s == '\t') s++;
        size_t kl = strlen(key);
        if (_strnicmp(s, key, kl) || (s[kl] != ' ' && s[kl] != '\t' && s[kl] != '=')) continue;
        s += kl;
        while (*s == ' ' || *s == '\t') s++;
        if (*s++ != '=') continue;
        while (*s == ' ' || *s == '\t') s++;
        char *e = s + strcspn(s, ";#\r\n");
        while (e > s && (e[-1] == ' ' || e[-1] == '\t')) e--;
        *e = 0;
        snprintf(out, (size_t)n, "%s", s);
        found = 1;
    }
    if (f) fclose(f);
    return found;
}
static int off_word(const char *v) { return !*v || !strcmp(v, "0") || !_stricmp(v, "off") || !_stricmp(v, "no") || !_stricmp(v, "false"); }
static int g_arena_alerts = -1;            /* (2026-12-01) graphics.ini arena_alerts (on by default): draw_online_alerts, F1 > Online */
static int arena_alerts_on(void) {
    if (g_arena_alerts < 0) { char v[16]; g_arena_alerts = !ini_read("arena_alerts", v, sizeof v) || !off_word(v); }
    return g_arena_alerts;
}
static void online_init(void) {
    char v[128];
    memset(&O, 0, sizeof O);
    O.upnp = 1;
    if (ini_read("online_mode", v, sizeof v)) {
        if (off_word(v)) O.mode = 0;
        else if (!_stricmp(v, "lan")) O.mode = 1;
        else if (!_strnicmp(v, "host", 4)) O.mode = 2;
        else if (!_strnicmp(v, "join", 4)) { O.mode = 3; if (v[4] == ':') snprintf(O.join, sizeof O.join, "%s", v + 5); }
        else if (!_stricmp(v, "1") || !_stricmp(v, "on") || !_stricmp(v, "auto")) O.mode = ini_read("online_server", v, sizeof v) && !off_word(v) ? 4 : 1;
        else O.mode = 4;
    } else if (!ini_read("online_server", v, sizeof v) || !off_word(v)) O.mode = 4;   /* nothing in the file: ON with the public lobby (2026-10-20) */
    if (!O.join[0]) ini_read("online_join", O.join, sizeof O.join);
    if (!ini_read("online_server", O.server, sizeof O.server) || off_word(O.server)) snprintf(O.server, sizeof O.server, "%s", ONLINE_DEFAULT_LOBBY);
    if (ini_read("online_upnp", v, sizeof v)) O.upnp = !off_word(v);
    if (ini_read("online_direct", v, sizeof v)) O.relay_only = off_word(v);
    if (ini_read("online_port2", v, sizeof v) && atoi(v) > 0 && atoi(v) < 65536) O.port2 = atoi(v);      /* net_relay.c: the forwarded second port */
    /* what this run started with: the online code's own answer (SSBU_ONLINE wins over the file) */
    O.last_mode = O.mode;
    O0 = O;
    O0.mode = !net_online() ? 0 : net_mode() == NET_MODE_LAN ? 1 : net_mode() == NET_MODE_HOST ? 2 : net_mode() == NET_MODE_JOIN ? 3 : 4;
    g_online_inited = 1;
}
static void online_save(void) {
    ini("online_mode", k_online_mode[O.mode]);
    if (O.mode == 3) ini("online_join", O.join[0] ? O.join : "");
    if (O.mode == 4) ini("online_server", O.server[0] ? O.server : "off");
    ini("online_upnp", O.upnp ? "on" : "off");
    ini("online_direct", O.relay_only ? "off" : "on");
    if (O.port2 != O0.port2 || O.port2) { char pv[16]; snprintf(pv, sizeof pv, "%d", O.port2); ini("online_port2", pv); }      /* (0: any port, as without the key) */
    printf("menu: online settings written: online_mode = %s%s%s (used at the next start)\n", k_online_mode[O.mode], O.mode == 3 ? ", online_join = " : O.mode == 4 ? ", online_server = " : "",
           O.mode == 3 ? O.join : O.mode == 4 ? O.server : "");
    fflush(stdout);
}
#ifdef _WIN32
static DWORD WINAPI osk_code_thread(LPVOID) {             /* the on-screen keyboard for the room code (it blocks: not on the render thread) */
    wchar_t init[64], out[64] = L"";
    MultiByteToWideChar(CP_UTF8, 0, O.join, -1, init, 64);
    int r = osk_run(L"Room code", L"The code the host's game shows (like 1A2B3-C4D5E)", init, 32, 0, 0, out);
    if (r == 1) WideCharToMultiByte(CP_UTF8, 0, out, -1, g_osk_text, sizeof g_osk_text, NULL, NULL);
    InterlockedExchange(&g_osk_done, r == 1 ? 1 : 2);
    InterlockedExchange(&g_osk_busy, 0);
    return 0;
}
static char g_osk_name[64];
static volatile LONG g_osk_name_done;
static DWORD WINAPI osk_name_thread(LPVOID arg) {          /* the on-screen keyboard for the player's name */
    wchar_t init[64], out[64] = L"";
    MultiByteToWideChar(CP_UTF8, 0, (const char *)arg, -1, init, 64);
    int r = osk_run(L"Your name", L"The name other players see", init, 32, 0, 0, out);
    if (r == 1) WideCharToMultiByte(CP_UTF8, 0, out, -1, g_osk_name, sizeof g_osk_name, NULL, NULL);
    InterlockedExchange(&g_osk_name_done, r == 1 ? 1 : 2);
    InterlockedExchange(&g_osk_busy, 0);
    return 0;
}
static DWORD WINAPI restart_thread(LPVOID) { Sleep(100); exit(0); return 0; }      /* the exit handlers (UPnP, lobby) run */
static void restart_game(void) {
    /* (2026-11-29, owner: a player in North Carolina "se desconecto del handshake y ya despues no agarraba el rollback") two
     * clicks on "Restart the game now" within the 100 ms before this copy ends started TWO copies (his log: "menu: restarting
     * the game" twice); both joined the lobby and the arena, and when the extra one left, the arena lost its fighter: the next
     * handshake found no opponent and the match fell back to the game's own netcode. One restart per copy. */
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) return;
    wchar_t dir[MAX_PATH], pid[16];
    GetCurrentDirectoryW(MAX_PATH, dir);
    swprintf(pid, 16, L"%lu", GetCurrentProcessId());
    SetEnvironmentVariableW(L"SSBU_RESTART_WAIT_PID", pid);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    HANDLE h[3] = {GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE), GetStdHandle(STD_ERROR_HANDLE)};
    for (int i = 0; i < 3; i++) if (h[i] && h[i] != INVALID_HANDLE_VALUE) SetHandleInformation(h[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = h[0]; si.hStdOutput = h[1]; si.hStdError = h[2];
    if (getenv("SSBU_ONLINE_MENU_FROM_INI")) {           /* (2026-11-02) the arenas' variables came from graphics.ini: the next copy reads it again */
        const char *prev = getenv("SSBU_ONLINE_MENU_PREV_ONLINE");
        char was[256]; snprintf(was, sizeof was, "%s", prev ? prev : "-");
        SetEnvironmentVariableW(L"SSBU_ONLINE_MENU", NULL); SetEnvironmentVariableW(L"SSBU_ONLINE_MENU_SERVER", NULL);
        SetEnvironmentVariableW(L"SSBU_ONLINE_MENU_FROM_INI", NULL); SetEnvironmentVariableW(L"SSBU_ONLINE_MENU_PREV_ONLINE", NULL);
        if (strcmp(was, "-")) SetEnvironmentVariableA("SSBU_ONLINE", was); else SetEnvironmentVariableW(L"SSBU_ONLINE", NULL);
    }
    wchar_t *cmd = _wcsdup(GetCommandLineW());
    printf("menu: restarting the game: %ls\n", cmd);
    fflush(stdout);
    if (CreateProcessW(NULL, cmd, NULL, NULL, TRUE, 0, NULL, dir, &si, &pi)) {
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        CreateThread(NULL, 0, restart_thread, NULL, 0, NULL);
        CreateThread(NULL, 0, [](LPVOID) -> DWORD { Sleep(5000); ExitProcess(0); return 0; }, NULL, 0, NULL);      /* if an exit handler hangs */
    } else { printf("menu: the restart FAILED (error %lu): start the game again by hand\n", GetLastError()); fflush(stdout); }
    free(cmd);
}
static int g_ra_build = -1;               /* the run-ahead pieces are there: a loaded game DLL with the r1_m1 marks (r1_state.c mark_bind) */
static int ra_build(void) {
    if (g_ra_build < 0) {
        HMODULE mods[512];
        DWORD need = 0;
        g_ra_build = 0;
        if (K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need))
            for (DWORD i = 0; i < need / sizeof(HMODULE) && i < 512; i++) if (mods[i] != GetModuleHandleA(NULL) && GetProcAddress(mods[i], "r1_m1")) g_ra_build = 1;      /* (the exe has its own r1_m1: not a sign) */
    }
    return g_ra_build;
}
#else
static DWORD WINAPI osk_code_thread(LPVOID) {             /* the room code: the in-game keyboard, else the desktop's prompt */
    wchar_t init[64], win[64] = L"";
    char out[256] = "";
    int r = -1;
    if (menu_osk_ready()) {
        MultiByteToWideChar(CP_UTF8, 0, O.join, -1, init, 64);
        r = osk_run(L"Room code", L"The code the host's game shows (like 1A2B3-C4D5E)", init, 32, 0, 0, win);
        if (r == 1) { WideCharToMultiByte(CP_UTF8, 0, win, -1, out, sizeof out, NULL, NULL); utf8_cut(out, 32); snprintf(g_osk_text, sizeof g_osk_text, "%s", out); }
    }
    if (r < 0) {
        r = text_prompt("Room code (SSBU native)", "The code the host's game shows (like 1A2B3-C4D5E)", O.join, out, sizeof out);
        if (r == 1) { utf8_cut(out, 32); snprintf(g_osk_text, sizeof g_osk_text, "%s", out); }
    }
    InterlockedExchange(&g_osk_done, r == 1 ? 1 : 2);
    InterlockedExchange(&g_osk_busy, 0);
    return 0;
}
static char g_osk_name[64];
static volatile LONG g_osk_name_done;
static DWORD WINAPI osk_name_thread(LPVOID arg) {          /* the player's name: the in-game keyboard, else the desktop's prompt */
    wchar_t init[64], win[64] = L"";
    char out[256] = "";
    int r = -1;
    if (menu_osk_ready()) {
        MultiByteToWideChar(CP_UTF8, 0, (const char *)arg, -1, init, 64);
        r = osk_run(L"Your name", L"The name other players see", init, 32, 0, 0, win);
        if (r == 1) { WideCharToMultiByte(CP_UTF8, 0, win, -1, out, sizeof out, NULL, NULL); utf8_cut(out, 32); snprintf(g_osk_name, sizeof g_osk_name, "%s", out); }
    }
    if (r < 0) {
        r = text_prompt("Your name (SSBU native)", "The name other players see", (const char *)arg, out, sizeof out);
        if (r == 1) { utf8_cut(out, 32); snprintf(g_osk_name, sizeof g_osk_name, "%s", out); }
    }
    InterlockedExchange(&g_osk_name_done, r == 1 ? 1 : 2);
    InterlockedExchange(&g_osk_busy, 0);
    return 0;
}
/* (2026-10-21, a Linux tester: Exit game / Restart -> SIGSEGV, then the process stayed and grew until the OOM killer) exit()
 * ran the exit handlers while the game's threads still ran: a thread jumped into what they had freed. Here (Linux / macOS:
 * no UPnP or lobby handlers to run) the end is report_and_exit: the reports, the log flushed, then _exit, as the window's X does. */
extern "C" void report_and_exit(int code);                 /* hostrt.c */
static DWORD WINAPI restart_thread(LPVOID) { Sleep(100); report_and_exit(0); return 0; }
static void restart_game(void) {                           /* this exe again, same arguments, environment and standard handles */
    static volatile LONG once = 0;                          /* (2026-11-29) one restart per copy: see the Windows restart_game */
    if (InterlockedExchange(&once, 1)) return;
    char pid[16], exe[MAX_PATH], path[MAX_PATH];
    snprintf(pid, sizeof pid, "%d", (int)getpid());
    setenv("SSBU_RESTART_WAIT_PID", pid, 1);
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    plat_path(exe, path, sizeof path);
    printf("menu: restarting the game: %s\n", path);
    fflush(stdout);
    pid_t child;
    int e = posix_spawn(&child, path, NULL, NULL, __argv, environ);
    if (!e) {
        CreateThread(NULL, 0, restart_thread, NULL, 0, NULL);
        CreateThread(NULL, 0, [](LPVOID) -> DWORD { Sleep(5000); _exit(0); return 0; }, NULL, 0, NULL);      /* if an exit handler hangs */
    } else { printf("menu: the restart FAILED (error %d): start the game again by hand\n", e); fflush(stdout); }
}
static int g_ra_build = -1;               /* the run-ahead pieces are there: a loaded game library with the r1_m1 marks (r1_state.c mark_bind) */
static int ra_has_mark(const char *name) { /* (the exe has its own r1_m1: not a sign; it is never asked) */
    void *h = name && name[0] ? dlopen(name, RTLD_LAZY | RTLD_NOLOAD) : NULL;
    int r = h && dlsym(h, "r1_m1") != NULL;
    if (h) dlclose(h);
    return r;
}
#ifndef __APPLE__
static int ra_phdr(struct dl_phdr_info *i, size_t n, void *arg) { (void)n; (void)arg; return ra_has_mark(i->dlpi_name); }
#endif
static int ra_build(void) {
    if (g_ra_build < 0) {
#ifdef __APPLE__
        g_ra_build = 0;
        for (uint32_t i = 1; i < _dyld_image_count() && !g_ra_build; i++) g_ra_build = ra_has_mark(_dyld_get_image_name(i));      /* image 0: the exe */
#else
        g_ra_build = dl_iterate_phdr(ra_phdr, NULL) != 0;      /* the exe's own entry has no name */
#endif
    }
    return g_ra_build;
}
#endif
static bool onoff(const char *id, bool on, bool enabled) {     /* a big ON / OFF switch; true when clicked */
    char l[64];
    snprintf(l, sizeof l, "%s##%s", on ? "ON" : "OFF", id);
    const bool dis_5 = !enabled;
    if (dis_5) ImGui::BeginDisabled();
    ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4(0.20f, 0.60f, 0.25f, 1) : ImVec4(0.35f, 0.35f, 0.38f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? ImVec4(0.25f, 0.70f, 0.30f, 1) : ImVec4(0.45f, 0.45f, 0.48f, 1));
    bool c = ImGui::Button(l, ImVec2(ImGui::GetFontSize() * 4.0f, 0));
    ImGui::PopStyleColor(2);
    if (dis_5) ImGui::EndDisabled();
    return c && enabled;
}
static int online_differs(void);
static void sec_experimental(void) {
    if (!g_online_inited) online_init();
    help("Features still being tested. Each is saved to config\\graphics.ini and used from the next start.");
    ImGui::Separator();
    /* (1) run-ahead (r1_state.c: graphics.ini runahead = on | off; SSBU_RUNAHEAD wins) */
    if (onoff("ra", S.runahead != 0, ra_build() || S.runahead)) { S.runahead = !S.runahead; ini("runahead", k_onoff[S.runahead]); }
    ImGui::SameLine(); ImGui::Text("Run-ahead");
    tag(1, S.runahead != S0.runahead);
    ImGui::SameLine();
    if (ra_build()) ImGui::TextDisabled("one frame less input delay in fights; costs a second pass of each frame on the CPU");
    else ImGui::TextDisabled("not ready yet: it is being moved onto the normal build (like rollback)");
    ImGui::Separator();
    /* (2) your name: the console user's nickname (nnfs.c) and the name the lobby shows (net_relay.c); graphics.ini player_name */
    static char pname[33], pname0[33];
    static int pname_read;
    if (!pname_read) { pname_read = 1; ini_read("player_name", pname, sizeof pname); memcpy(pname0, pname, sizeof pname); }
    if (InterlockedExchange(&g_osk_name_done, 0) == 1) { snprintf(pname, sizeof pname, "%s", g_osk_name); ini("player_name", pname); }
    ImGui::SetNextItemWidth(260);
    ImGui::InputTextWithHint("Your name", "the name other players see", pname, sizeof pname);
    if (ImGui::IsItemDeactivatedAfterEdit()) ini("player_name", pname);
    tag(1, strcmp(pname, pname0) != 0);
    ImGui::SameLine();
    const bool dis_6 = g_osk_busy;
    if (dis_6) ImGui::BeginDisabled();
#ifdef _WIN32
    if (ImGui::Button("Type with the controller##name")) { InterlockedExchange(&g_osk_busy, 1); CreateThread(NULL, 0, osk_name_thread, pname, 0, NULL); }
#else
    if (ImGui::Button("Type with the controller##name")) { InterlockedExchange(&g_osk_busy, 1); CreateThread(NULL, 0, osk_name_thread, pname, 0, NULL); }
#endif
    if (dis_6) ImGui::EndDisabled();
#ifdef _WIN32
    if (!pname[0]) ImGui::TextDisabled("Empty: the Windows user name is used.");
#else
    if (!pname[0]) ImGui::TextDisabled("Empty: your login name is used.");
#endif
    ImGui::Separator();
    /* (3) online play (net_relay.c / nnldn.c) */
    bool on = O.mode != 0;
    if (onoff("net", on, true)) { O.mode = on ? 0 : (O.last_mode ? O.last_mode : 4); online_save(); }
    ImGui::SameLine(); ImGui::Text("Online play");
    tag(1, (O.mode != 0) != (O0.mode != 0));
    ImGui::SameLine(); ImGui::TextDisabled("play with others through the game's Local Wireless menu");
#ifdef __APPLE__
    if (O.mode) ImGui::TextColored(ImVec4(1, 0.6f, 0.3f, 1), "Online play is not in the macOS build yet: these settings are kept for when it is.");
#endif
    if (O.mode) {
        /* (4) rollback netcode over the online connection: Play SSBU.bat (scripts/run.py) starts the normal exe with
         * SSBU_RB_NET=net when graphics.ini has rollback = on (R4: no second build any more, runtime/rb_learned.c) */
        static int rb_have = -1, rb_on = -1, rb_on0;
        if (rb_have < 0) {
            char v[16];
#if defined(_WIN32) || defined(__linux__)
            rb_have = 1;
#else
            rb_have = 0;
#endif
            /* (2026-11-28, owner: off must not stay for ever) Play SSBU.bat (run.py ini_rollback_back_on) takes rollback = off
             * for ONE start and writes on again at once: the file says on during that run. The switch shows THIS run's
             * state (SSBU_RB_NET) so it never reads "on" while the run plays without rollback (a player pressing it again
             * and again, the loop the owner warned of). Off = the next start only. */
            int file_on = !ini_read("rollback", v, sizeof v) || !off_word(v);       /* (2026-11-04) missing = on, as run.py */
            rb_on = rb_have ? getenv("SSBU_RB_NET") != NULL : file_on;
            rb_on0 = rb_on;
        }
        if (onoff("rb", rb_on != 0, rb_have || rb_on)) { rb_on = !rb_on; ini("rollback", rb_on ? "on" : "off"); }
        ImGui::SameLine(); ImGui::Text("Rollback netcode");
        tag(1, rb_on != rb_on0);
        ImGui::SameLine();
        if (rb_have) ImGui::TextDisabled("smooth online fights at high ping; both players need it on");
        else ImGui::TextDisabled("not in this build yet");
        if (getenv("SSBU_RB_NET"))      /* (2026-12-01) no internal names: what the player has in this game */
            ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), gfx_rb_delay_only() ? "Rollback is ON in this game, in Low memory mode: your side does not roll back."
                                                                                  : "Rollback is ON in this game.");
        else if (rb_have) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1), "Rollback is OFF in this run: arena fights use the game's own netcode. It is on again at the next start.");
        if (rb_have && !rb_on && rb_on0) ImGui::TextDisabled("Off for the next start only; the start after it has rollback again.");
        /* (2026-11-07, owner: "a button: rollback delay only", friends with 16 GB PCs; short text for quick readers)
         * graphics.ini rollback_delay_only, read at the start (gfx_options.c; rollback_controller.c makes no ring).
         * (2026-12-01, owner: an ON / OFF switch named "delay only" read as "rollback off" when it was OFF) two mode buttons,
         * the chosen one lit: Full rollback (rollback_delay_only = off) / Low memory (= on). */
        if (rb_on) {
            static int donly = -1, donly0;
            if (donly < 0) { donly = gfx_rb_delay_only(); donly0 = donly; }
            ImGui::Text("Rollback mode:"); ImGui::SameLine();
            for (int k = 0; k < 2; k++) {
                bool lit = (donly != 0) == (k == 1);
                ImGui::PushStyleColor(ImGuiCol_Button, lit ? ImVec4(0.20f, 0.60f, 0.25f, 1) : ImVec4(0.30f, 0.30f, 0.33f, 1));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lit ? ImVec4(0.25f, 0.70f, 0.30f, 1) : ImVec4(0.42f, 0.42f, 0.45f, 1));
                if (ImGui::Button(k == 0 ? "Full rollback##rbmode" : "Low memory: no rollback##rbmode") && !lit) {
                    donly = k; ini("rollback_delay_only", donly ? "on" : "off");
                    printf("menu: rollback mode: %s (at the next start)\n", donly ? "low memory (no rollback on this side)" : "full rollback"); fflush(stdout);
                }
                ImGui::PopStyleColor(2);
                if (k == 0) ImGui::SameLine();
            }
            ImGui::SameLine(); tag(1, donly != donly0);
            if (!donly) help("Normal. A late input is corrected by rolling the game back a few frames. Uses ~3 GB more memory.\n"
                             "Lots of stutter, or a PC with 16 GB of RAM? Choose Low memory.");
            else help("Your side does NOT roll back: input delay goes automatic (from the ping) and the game uses ~3 GB less memory. "
                      "The other player keeps rollback. For PCs with 16 GB of RAM or lots of stutter. Choose Full rollback to go back.");
        }
        sec_online();
    }
    /* (2026-11-02) the game's own Online menu (Battle Arenas) on the project's server: graphics.ini online_menu, read at
     * the start (gfx_options.c gfx_online_menu_env). [restart] */
    static int om = -1, om0;
    if (om < 0) { om = gfx_online_menu(); om0 = om; }
    ImGui::Separator();
    if (onoff("omenu", om != 0, true)) { om = !om; ini("online_menu", om ? "on" : "off"); printf("menu: Battle Arenas (the game's Online menu): %s (at the next start)\n", om ? "on" : "off"); fflush(stdout); }
    ImGui::SameLine(); ImGui::Text("Battle Arenas (the game's Online menu)");
    tag(1, om != om0);
    help("ON: the game's own Online > Battle Arenas work, on the project's server: make an arena (it gets a 5-character code), "
         "your friends find it by its code or in the list. 1-on-1 fights use rollback; the others in the arena watch them. "
         "While it is ON the Local Wireless rooms are not available: turn it OFF to play in them again. ON by default. Used when the game starts again.");
    if (getenv("SSBU_ONLINE_MENU")) {                   /* (2026-11-02) the server's state, asked in the background (online_menu.inc) */
        int players = 0, ms = 0, na = 0, mem[32], most[32]; char codes[32][6];
        int st = online_menu_status(&players, &ms, &na, codes, mem, most, 32);
        ImGui::Indent();
        ImGui::TextDisabled("Server"); ImGui::SameLine(); ImGui::Text("%s", online_menu_server()); ImGui::SameLine();
        if (st == 1) ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), "online (%d ms)", ms);
        else if (st == 2) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1), "not answering");
        else ImGui::TextDisabled("asking...");
        /* (2026-11-21) SALAS (online_menu.inc, tools/net/nex_server.py): a room with several stations; a station is a
         * Battle Arena, so several pairs fight at the same time. Applied at once (no restart). */
        char sala[6] = ""; int sala_st = 0, sala_mem = 0;
        int sala_state = st == 1 ? online_menu_sala(sala, &sala_st, &sala_mem) : -1;
        if (sala_state >= 0 && sala_state != 4) {
            static char typed[6];
            ImGui::Separator();
            ImGui::Text("Sala (a room with several stations)");
            if (sala_state == 1) {
                ImGui::SetWindowFontScale(1.8f);
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1), "%s", sala);
                ImGui::SetWindowFontScale(1.0f);
                ImGui::SameLine();
                if (ImGui::Button("Copy##sala")) { ImGui::SetClipboardText(sala); printf("menu: sala code copied\n"); fflush(stdout); }
                ImGui::SameLine();
                if (ImGui::Button("Leave the sala")) { online_menu_sala_set(2, ""); printf("menu: sala %s left\n", sala); fflush(stdout); }
                OmStation rows[32]; char rs[6]; int nr = 0;
                int rst = online_menu_stations(rs, rows, 32, &nr);
                if (rst == 1 && !strcmp(rs, sala)) {
                    if (nr == 0) ImGui::TextDisabled("No station open yet: make one in the game (Online > Battle Arenas > Create Arena).");
                    else if (ImGui::BeginTable("stations", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
                        ImGui::TableSetupColumn("Station", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                        ImGui::TableSetupColumn("Players", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                        ImGui::TableSetupColumn("Who (by seat)", ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableHeadersRow();
                        for (int i = 0; i < nr; i++) {
                            char who[160] = ""; size_t wl = 0;
                            for (int j = 0; j < rows[i].n && wl < sizeof who - 16; j++) wl += (size_t)snprintf(who + wl, sizeof who - wl, "%s%s", j ? ", " : "", rows[i].name[j][0] ? rows[i].name[j] : "?");
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0); ImGui::Text("%d", rows[i].number);
                            ImGui::TableSetColumnIndex(1); if (rows[i].most) ImGui::Text("%d / %d", rows[i].members, rows[i].most); else ImGui::Text("%d", rows[i].members);
                            ImGui::TableSetColumnIndex(2); if (rows[i].members == 1) ImGui::Text("%s (waits for a rival)", who); else ImGui::Text("%s", who);
                        }
                        ImGui::EndTable();
                    }
                } else if (rst == 0) ImGui::TextDisabled("asking for the stations...");
                help("In the game, Online > Battle Arenas lists this sala's stations only: enter one to fight or to watch (its queue is the "
                     "game's own). Create Arena opens a new station. Every station shows the sala's code as its Arena ID: a friend who types it "
                     "is sent to a station where someone waits for a rival. If a station's host leaves, that station closes; the sala stays.");
            } else {
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
                ImGui::InputTextWithHint("##salacode", "CODE", typed, sizeof typed, ImGuiInputTextFlags_CharsUppercase);
                ImGui::SameLine();
                if (ImGui::Button("Enter the sala") && strlen(typed) == 5) { online_menu_sala_set(1, typed); printf("menu: sala %s asked for\n", typed); fflush(stdout); }
                ImGui::SameLine();
                if (ImGui::Button("Make a sala")) { online_menu_sala_set(3, ""); printf("menu: a new sala asked for\n"); fflush(stdout); }
                if (sala_state == 3) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1), "No sala with that code.");
                if (sala_state == 5) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1), "The server cannot make more salas now.");
                help("A sala groups several Battle Arenas (its stations) under one code, so several pairs fight at the same time. "
                     "Make one and give its code to your friends, or type a friend's code. Without a sala the arenas are as always.");
            }
            ImGui::Separator();
        }
        if (st == 1 && sala_state != 1) {
            ImGui::TextDisabled("Players online"); ImGui::SameLine(); ImGui::Text("%d", players);
            ImGui::SameLine(); ImGui::TextDisabled("   Arenas open"); ImGui::SameLine(); ImGui::Text("%d", na);
            if (na > 0 && ImGui::BeginTable("arenas", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
                ImGui::TableSetupColumn("Arena code", ImGuiTableColumnFlags_WidthFixed, 140.0f);
                ImGui::TableSetupColumn("Players", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                ImGui::TableHeadersRow();
                for (int i = 0; i < na && i < 32; i++) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0); ImGui::Text("%s", codes[i][0] ? codes[i] : "(making)");
                    ImGui::TableSetColumnIndex(1); if (most[i]) ImGui::Text("%d / %d", mem[i], most[i]); else ImGui::Text("%d", mem[i]);
                }
                ImGui::EndTable();
            } else if (na == 0) ImGui::TextDisabled("No arena open yet: make one in the game (Online > Battle Arenas > Create Arena).");
        } else if (st == 2) ImGui::TextDisabled("Check your internet; if it stays like this the server may be down (tell the organizer).");
        ImGui::Unindent();
        ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), "Battle Arenas are on in this run. In the game: Online > Battle Arenas.");
    }
    if (online_differs() || S.runahead != S0.runahead || strcmp(pname, pname0) || om != om0) {
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "Saved. These changes are used when the game starts again.");
        if (ImGui::Button("Restart the game now")) restart_game();
        ImGui::SameLine(); ImGui::TextDisabled("(progress not saved by the game is lost)");
    }
}
/* (2026-12-01) F1 > Online: this player's rank as the lobby last said it (the 'R''K' block), its progress, the last game's
 * outcome, and how ranks work, step by step (the players must manage alone) */
static float rank_floor(int code) {
    return code >= NET_RANK_GRAN_MAESTRO ? 2100.0f : code >= NET_RANK_MAESTRO ? 1950.0f : 1050.0f + (code - NET_RANK_FIRST) * 50.0f;
}
/* (2026-12-04) the account code: logs in on the lobby's web pages (/live: streams; /tournaments). In F1 > Online (the rooms
 * tab, where the guides send the players) and under the rank in Experimental > Online play. */
static void sec_account_code(void) {
    static char code[128], said[96];
    static bool show;
    if (!code[0]) net_account_code(code, sizeof code);
    if (code[0] && ImGui::TreeNode("Account code (log in on the web page: /live)##acc")) {
        help("Paste it on the web page (https://160-34-219-118.sslip.io:8443/live, \"Stream your games\") to set up your stream. "
             "The page never sends it: it only signs a proof with it. Whoever has it is you: never post it or give it to anyone.");
        if (show) ImGui::TextUnformatted(code); else ImGui::TextDisabled("SSBU-********-********-...  (hidden)");
        if (ImGui::SmallButton(show ? "Hide##acc" : "Show##acc")) show = !show;
        ImGui::SameLine();
        if (ImGui::SmallButton("Copy##acc")) { ImGui::SetClipboardText(code); snprintf(said, sizeof said, "Copied: paste it on the web page."); printf("menu: account code copied\n"); fflush(stdout); }
        if (said[0]) { ImGui::SameLine(); ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), "%s", said); }
        ImGui::TreePop();
    }
}
static void sec_rank(void) {
    NetLadder ld; net_ladder_get(&ld);
    if (ld.state == NET_LADDER_UNRANKED) { ImGui::TextDisabled("Rank: not ranked (%s)", ld.text); return; }
    if (ld.state != NET_LADDER_RANKED) return;
    char nm[32], nm2[32], line[256];
    int code = ld.rank ? ld.rank : NET_RANK_PLACEMENT;
    emblem_item(code, ImGui::GetTextLineHeight() * 3.4f);
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::PushStyleColor(ImGuiCol_Text, rank_color(code));
    ImGui::SetWindowFontScale(1.35f);
    ImGui::TextUnformatted(code >= NET_RANK_FIRST ? rank_name(code, nm, sizeof nm) : "Placement");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    ImGui::Text("%s  -  rating %d  -  #%d  -  %d won, %d lost", ld.text, ld.rating, ld.place, ld.wins, ld.losses);
    if (code == NET_RANK_PLACEMENT) {
        int need = ld.placement > 0 ? ld.placement : 10;
        ImGui::ProgressBar(ld.placed / (float)need, ImVec2(ImGui::GetFontSize() * 14, 0), "");
        ImGui::SameLine(); ImGui::Text("Placement: %d of %d games. Your rank shows after the last one.", ld.placed < need ? ld.placed : need, need);
    } else if (ld.beaten_need > 0) {
        int more = ld.beaten_need - ld.beaten;
        ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "Your rating is worth %s: win against %d more different player%s this season to show it.",
                           rank_name(ld.rating_rank, nm2, sizeof nm2), more, more == 1 ? "" : "s");
    } else if (code >= NET_RANK_FIRST && code < NET_RANK_GRAN_MAESTRO) {
        float lo = rank_floor(code), hi = rank_floor(code + 1), f = (ld.rating - lo) / (hi - lo);
        ImGui::ProgressBar(f < 0 ? 0 : f > 1 ? 1 : f, ImVec2(ImGui::GetFontSize() * 14, 0), "");
        ImGui::SameLine(); ImGui::Text("Next: %s at %d", rank_name(code + 1, nm2, sizeof nm2), (int)hi);
    }
    if (ld.game_seq) {
        char why[256];
        snprintf(line, sizeof line, "Last game against %s: %+d", ld.game_opp[0] ? ld.game_opp : "?", ld.game_delta);
        ImGui::TextColored(ld.game_delta > 0 ? ImVec4(0.45f, 0.9f, 0.45f, 1) : ld.game_delta < 0 ? ImVec4(1, 0.45f, 0.45f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1), "%s", line);
        if (rank_why(ld, why, sizeof why)[0]) { ImGui::SameLine(); ImGui::TextDisabled("%s", why); }
    }
    ImGui::EndGroup();
    if (ImGui::TreeNode("How ranks work")) {
        help("1. Every online 1-on-1 game counts: Battle Arenas, Smash online, the ladder and tournaments. Just play; nothing to turn on.");
        help("2. Your rank belongs to this PC: a new name or a reinstalled game keeps it.");
        help("3. The first 10 games are placement. Then your rank shows: Hierro, Bronce, Plata, Oro, Platino, Diamante (each III, II, I), "
             "Maestro (1950), Gran Maestro (2100). The #1 of the season (Diamante or more) is Leyenda.");
        help("4. Winning raises your rating, losing lowers it; beating a stronger player gives more. You drop a division only a little "
             "under its line, not after one bad game.");
        help("5. Fair play: after 10 games in a row against the same person in a day each game is worth a little less; "
             "two players on the same network do not count; leaving a game halfway counts as a loss; a game won too fast without "
             "losing a stock waits for review; above Oro you need wins against 3 different people (5 for Diamante, 8 for Maestro, 10 for Gran Maestro).");
        help("6. Your emblem shows next to your name in the fight and in the arena's table.");
        char host[256];
        snprintf(host, sizeof host, "%s", O.server);
        char *colon = strrchr(host, ':'); if (colon) *colon = 0;
        if (!strcmp(host, "160.34.219.118")) snprintf(line, sizeof line, "https://160-34-219-118.sslip.io:8443/ladder");   /* (2026-12-05: https) */
        else snprintf(line, sizeof line, "http://%s:8080/ladder", host);
        ImGui::Text("The full table: %s", line);
        ImGui::SameLine();
        if (ImGui::SmallButton("Copy##rankweb")) { ImGui::SetClipboardText(line); printf("menu: ranking page link copied\n"); fflush(stdout); }
        ImGui::TreePop();
    }
}
static void sec_online(void) {
    if (InterlockedExchange(&g_osk_done, 0) == 1) { snprintf(O.join, sizeof O.join, "%s", g_osk_text); online_save(); }
    NetStats ns;
    net_stats_get(&ns);
    static const char *const st[] = {"Offline", "Connecting...", "Connected", "Disconnected"};
    ImVec4 col = ns.state == NET_CONNECTED ? ImVec4(0.45f, 0.9f, 0.45f, 1) : ns.state == NET_CONNECTING ? ImVec4(1, 0.8f, 0.2f, 1) : ns.state == NET_DISCONNECTED ? ImVec4(1, 0.4f, 0.4f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1);
    ImGui::Text("Now:"); ImGui::SameLine();
    if (ns.state == NET_CONNECTED) ImGui::TextColored(col, "%s - %s, %d player%s%s", st[2], k_online_name[O0.mode], ns.players, ns.players == 1 ? "" : "s", "");
    else ImGui::TextColored(col, "%s%s%s", ns.state >= 0 && ns.state <= 3 ? st[ns.state] : "?", O0.mode ? " - " : "", O0.mode ? k_online_name[O0.mode] : "");
    if (ns.state == NET_CONNECTED && ns.ping_ms >= 0) { ImGui::SameLine(); ImGui::Text("  ping %d ms", ns.ping_ms); }
    sec_rank();
    sec_account_code();
    if (menu_online_mode_closed()) {      /* (2026-12-06) the Online mode is closed: rivals are found in the Ranked Room */
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.29f, 1), "Find a rival");
        help("The game's Online mode (Battle Arenas) is closed: everybody plays in the Ranked Room. Main menu > Ranked Room (the green button at the bottom left).");
        ImGui::Separator();
    } else
    {   /* (2026-12-01) who waits for a rival now: the Battle Arenas where a host is alone (the lobby's "OA" block) */
        NetOpenArenas oa; net_open_arenas_get(&oa);
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.29f, 1), "Find a rival");
        ImGui::SameLine(); ImGui::TextDisabled(oa.known ? "%d waiting in an arena, %d arena%s being played" : "(the server's list appears when you are online)",
                                               oa.waiting, oa.playing, oa.playing == 1 ? "" : "s");
        for (int k = 0; k < oa.n; k++) {
            char rn[32];
            emblem_item(oa.a[k].rank >= NET_RANK_FIRST ? oa.a[k].rank : NET_RANK_PLACEMENT, ImGui::GetTextLineHeight() * 1.15f);
            ImGui::SameLine();
            ImGui::Text("%s", oa.a[k].name);
            ImGui::SameLine(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(rank_color(oa.a[k].rank >= NET_RANK_FIRST ? oa.a[k].rank : NET_RANK_PLACEMENT)), "%s",
                                                  oa.a[k].rank >= NET_RANK_FIRST ? rank_name(oa.a[k].rank, rn, sizeof rn) : "no rank yet");
            ImGui::SameLine(); ImGui::TextDisabled("waiting %d:%02d   Arena ID %s", oa.a[k].waited_s / 60, oa.a[k].waited_s % 60, oa.a[k].code[0] ? oa.a[k].code : "-");
        }
        help("To play with whoever waits longest: Online > Battle Arenas > search by Arena ID > RIVAL. Nobody waiting? Create an arena: "
             "everyone online sees a message with your name and rank.");
        bool al = arena_alerts_on() != 0;
        if (ImGui::Checkbox("Tell me when someone opens an arena##arenaalerts", &al)) {
            g_arena_alerts = al ? 1 : 0; ini("arena_alerts", al ? "on" : "off");
            printf("menu: open arena alerts %s\n", al ? "on" : "off"); fflush(stdout);
        }
        ImGui::Separator();
    }
    ImGui::Indent();
    ImGui::SetWindowFontScale(1.2f);
    int changed = 0;
    static const int order[4] = {4, 1, 2, 3};      /* the lobby first: it needs nothing from the router */
    for (int k = 0; k < 4; k++) { int i = order[k]; if (ImGui::RadioButton(k_online_name[i], O.mode == i)) { O.mode = O.last_mode = i; changed = 1; } }
    ImGui::SetWindowFontScale(1.0f);
    tag(1, O.mode != O0.mode);
    if (O.mode == 1) help("Every player on the same home network chooses Same network. One game hosts the room list by itself; nothing to type.");
    if (O.mode == 2) {
        const char *code = O0.mode == 2 ? net_room_code() : "";
        if (code && code[0]) {
            ImGui::Text("ROOM CODE (give it to the other player):");
            ImGui::SetWindowFontScale(2.6f);
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1), "%s", code);
            ImGui::SetWindowFontScale(1.0f);
            ImGui::SameLine();
            if (ImGui::Button("Copy")) { ImGui::SetClipboardText(code); printf("menu: room code copied\n"); fflush(stdout); }
            if (net_lan_code()[0] && strcmp(net_lan_code(), code)) ImGui::TextDisabled("On the same network: %s", net_lan_code());
            if (net_upnp_result()[0]) ImGui::TextDisabled("%s", net_upnp_result());
        } else help(O0.mode == 2 ? "The room code appears here in a few seconds (it needs the public address: STUN / UPnP)."
                                 : "The room code appears here after the restart.");
        if (ImGui::Checkbox("Open the router's port by itself (UPnP)", &O.upnp)) changed = 1;
        tag(1, O.upnp != O0.upnp);
    }
    if (O.mode == 3) {
        ImGui::InputTextWithHint("Room code", "1A2B3-C4D5E", O.join, sizeof O.join, ImGuiInputTextFlags_CharsUppercase);
        if (ImGui::IsItemDeactivatedAfterEdit()) changed = 1;
        tag(1, strcmp(O.join, O0.join) != 0);
        ImGui::SameLine();
        const bool dis_7 = g_osk_busy;
        if (dis_7) ImGui::BeginDisabled();
#ifdef _WIN32
        if (ImGui::Button("Type with the controller")) { InterlockedExchange(&g_osk_busy, 1); CreateThread(NULL, 0, osk_code_thread, NULL, 0, NULL); }
#else
        if (ImGui::Button("Type with the controller")) { InterlockedExchange(&g_osk_busy, 1); CreateThread(NULL, 0, osk_code_thread, NULL, 0, NULL); }
#endif
        if (dis_7) ImGui::EndDisabled();
        if (O0.mode == 3 && net_room_code()[0]) ImGui::TextDisabled("Your own code (only if the host's router blocks you; the host sets it as online_peer): %s", net_room_code());
    }
    if (O.mode == 4) {
        ImGui::InputTextWithHint("Lobby server", "host:port", O.server, sizeof O.server);
        if (ImGui::IsItemDeactivatedAfterEdit()) changed = 1;
        tag(1, strcmp(O.server, O0.server) != 0);
        if (strcmp(O.server, ONLINE_DEFAULT_LOBBY) && ImGui::SmallButton("Use the public lobby")) { snprintf(O.server, sizeof O.server, "%s", ONLINE_DEFAULT_LOBBY); changed = 1; }
        help("Everyone using the same lobby sees each other's rooms. Your own lobby: tools/net/ssbu_lobby.py.");
        if (ImGui::Checkbox("Relay only (everything through the lobby, no direct connection)", &O.relay_only)) changed = 1;
        tag(1, O.relay_only != O0.relay_only);
        /* online_port2 (net_relay.c g_rbf_fixed): for a router that changes ports and has no UPnP (or Linux) */
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
        ImGui::InputInt("Forwarded UDP port (0 = none)", &O.port2, 0, 0);
        if (ImGui::IsItemDeactivatedAfterEdit()) { if (O.port2 < 0 || O.port2 > 65535) O.port2 = 0; changed = 1; }
        tag(1, O.port2 != O0.port2);
        help("Only if matches keep going through the lobby (high delay) with most rivals: forward this UDP port to this PC in your router "
             "(and open it in the firewall), then type it here. Leave 0 otherwise.");
    }
    if (changed) online_save();
    help("Then, in the game: Smash > Local Wireless (the game's own menu): one player Create Room, the others Rooms List.");
    if (getenv("SSBU_ONLINE")) ImGui::TextColored(ImVec4(1, 0.6f, 0.3f, 1), "SSBU_ONLINE=%s is set for this run: it wins over these settings.", getenv("SSBU_ONLINE"));
    ImGui::Unindent();
}
static int online_differs(void) {
    return O.mode != O0.mode || (O.mode == 3 && strcmp(O.join, O0.join)) || (O.mode == 4 && (strcmp(O.server, O0.server) || O.relay_only != O0.relay_only || O.port2 != O0.port2)) || (O.mode == 2 && O.upnp != O0.upnp);
}


/* Gameplay: the input delay of online fights (graphics.ini input_delay; net_session.c reads it at each match's handshake, both
 * games take the larger of the two players' values) and every fighter and stage unlocked (unlock_all, unlock_all.c; read at start) */
extern "C" int rbn_delay(void);
extern "C" int rbn_on(void);
extern "C" void gfx_fight_sound_chosen(void); extern "C" int gfx_fight_sound_was_auto_off(void);
static void sec_gameplay(void) {
    /* (2026-11-05, owner) Auto at every start (graphics.ini is not read or written for it); a player may pick a number for
     * this session only: the match uses the larger of the two players' numbers, an Auto side counts as the delay the host
     * measures from the ping (net_session.c hs_auto_delay) */
    static int dl = -1;
    if (dl < 0) dl = gfx_input_delay();
    ImGui::Text("Input delay of online fights (frames)");
    { int d = rbn_delay(); if (d > 0) { ImGui::SameLine(); ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), "(this match: %d frame%s)", d, d == 1 ? "" : "s"); } }
    ImGui::SetWindowFontScale(1.2f);
    for (int d = 0; d <= 7; d++) {
        char l[16];
        if (d) snprintf(l, sizeof l, "%d##dl%d", d, d); else snprintf(l, sizeof l, "Auto##dl0");
        if (d) ImGui::SameLine();
        if (ImGui::RadioButton(l, dl == d)) {
            dl = d; gfx_set_input_delay(d);
            if (d) printf("menu: input delay of online fights: %d (this session only)\n", d); else printf("menu: input delay of online fights: auto (this session only)\n");
            fflush(stdout);
        }
    }
    ImGui::SetWindowFontScale(1.0f);
    help("Auto (recommended, and what the game starts with every time): chosen once at the start of every match from the usual "
         "ping (a spike does not change it): 1 frame up to 23 ms of ping, 2 up to 56 ms, 3 up to 90 ms, 4 up to 123 ms, 5 up to "
         "156 ms, 6 up to 190 ms, 7 above; an input that comes late is fixed by a rollback. A number: lower responds quicker but fighters jump more with a slow connection; higher is smoother "
         "but slower to respond. The match uses the larger of the two players' choices (Auto counts as the measured one). "
         "Kept only until you close the game; used from your next match.");
    if (getenv("SSBU_RB_NET_DELAY")) ImGui::TextColored(ImVec4(1, 0.6f, 0.3f, 1), "This run was started with input delay %s (SSBU_RB_NET_DELAY, a test): it wins over this setting. Start the game with \"Play SSBU.bat\" to use it.", getenv("SSBU_RB_NET_DELAY"));
    ImGui::Separator();
    int fs = gfx_fight_sound();                   /* (2026-11-05: read every frame: the game may turn it off by itself) */
    if (onoff("fsnd", fs != 0, true)) {
        fs = !fs; gfx_set_fight_sound(fs); gfx_fight_sound_chosen(); ini("fight_sound", k_onoff[fs]);
        printf("menu: sound in online fights: %s (from the next match)\n", k_onoff[fs]); fflush(stdout);
    }
    ImGui::SameLine(); ImGui::Text("Sound in online fights (music and effects)");
    if (gfx_fight_sound_was_auto_off()) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1), "Turned OFF by the game for this session: your PC was at its limit in a fight. Press the button to turn it on again.");
    if (fs && rbn_on() && !gfx_rb_delay_only()) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1), "Rollback matches: sound on is experimental; it can desync a match. The fallback then leaves the match (player 1 walks off) instead of closing the game. Turn this OFF for reliable online play.");
    help("ON (the default): you hear the music and the sound effects in online rollback fights. OFF: the fights are silent "
         "(the audio threads are held; the reliable choice for rollback). ON keeps the audio thread running beside the ring "
         "and can desync a match; the fallback then leaves the match (player 1 walks off) instead of closing the game. "
         "Only your game: the other player can choose differently. "
         "Used from your next match. Music and effects volume apart: the game's own Options > Sound.");
    ImGui::Separator();
    if (onoff("unlock", S.unlock != 0, true)) { S.unlock = !S.unlock; ini("unlock_all", k_onoff[S.unlock]); printf("menu: unlock all fighters and stages: %s (at the next start)\n", k_onoff[S.unlock]); fflush(stdout); }
    ImGui::SameLine(); ImGui::Text("Unlock all fighters and stages");
    tag(1, S.unlock != S0.unlock);
    help("ON: every fighter of the base game and every stage can be picked at once, and no \"Challenger approaching\" fights. "
         "Your save is not changed: turn it OFF again and the game is as before. Downloadable (DLC) fighters appear when their files are installed (Add-on content). "
         "Spirits, music and other rewards stay as in the game.");
    if (getenv("SSBU_UNLOCK_ALL")) ImGui::TextColored(ImVec4(1, 0.6f, 0.3f, 1), "SSBU_UNLOCK_ALL=%s is set for this run: it wins over this setting.", getenv("SSBU_UNLOCK_ALL"));
    if (S.unlock != S0.unlock) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "Saved. Restart the game to apply it.");
        if (ImGui::Button("Restart the game now##unlock")) restart_game();
        ImGui::SameLine(); ImGui::TextDisabled("(progress not saved by the game is lost)");
    }
}

static void sec_dlc(void) {
    const int *own = NULL;
    int n = nnaoc_owned(&own);
    if (!g_dlc_loaded) dlc_load();
    if (n >= 0) ImGui::Text("The game was told of %d owned add-on content(s).", n); else ImGui::Text("The game has not asked for its add-on contents yet.");
    ImGui::TextDisabled("%s  (tools_audit\\dlc_list.py writes it from your own DLC dumps)", g_dlc_path);
    int entries = 0;
    for (int i = 0; i < g_dlc_n; i++) entries += g_dlc[i].entry;
    if (!entries) help("No entry in the list: no add-on content is owned (DLC fighters, stages and costumes stay locked).");
    ImGui::BeginChild("dlc", ImVec2(0, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 1.5f), ImGuiChildFlags_None);
    for (int i = 0; i < g_dlc_n; i++) {
        DlcLine *d = &g_dlc[i];
        if (!d->entry) continue;
        const char *c = strchr(d->text, '#');
        if (c == d->text) c = strchr(c + 1, '#');
        char label[200];
        snprintf(label, sizeof label, "0x%03x  %s##%d", d->index, c ? c + 1 : "", i);
        bool on = d->on != 0;
        if (ImGui::Checkbox(label, &on)) { d->on = on; g_dlc_dirty = 1; }
    }
    ImGui::EndChild();
    const bool dis_8 = !g_dlc_dirty;
    if (dis_8) ImGui::BeginDisabled();
    if (ImGui::Button("Save the list")) dlc_save();
    if (dis_8) ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Read it again")) dlc_load();
    tag(1, g_dlc_dirty);
}
static void sec_lang(void) {
    if (combo("Language", &S.lang, k_lang_name, N(k_lang_name))) ini("language", k_lang[S.lang]);
    tag(1, S.lang != S0.lang);
    help("The language the game is told (nn::oe::GetDesiredLanguage). SSBU_LANGUAGE=<code> wins over this setting.");
}
/* ------------------------------------------------------------------ the Log page: the file stdout goes to, read back */
#define LOG_MAX 5000
static char *g_log[LOG_MAX];
static int g_log_head, g_log_n, g_log_state, g_log_auto = 1;      /* state: 0 not tried, 1 reading, -1 stdout is not a file */
static HANDLE g_log_h = INVALID_HANDLE_VALUE;
#ifndef _WIN32
static int g_log_fd = -1;
#endif
static char g_log_path[MAX_PATH + 8], g_log_part[1024], g_export_msg[MAX_PATH + 64];
static int g_log_partn;
static ImGuiTextFilter g_log_filter;
static void log_add(const char *s, int n) {
    char *l = (char *)malloc((size_t)n + 1);
    if (!l) return;
    memcpy(l, s, (size_t)n); l[n] = 0;
    int at = (g_log_head + g_log_n) % LOG_MAX;
    if (g_log_n == LOG_MAX) { free(g_log[g_log_head]); g_log_head = (g_log_head + 1) % LOG_MAX; at = (g_log_head + LOG_MAX - 1) % LOG_MAX; } else g_log_n++;
    g_log[at] = l;
}
static const char *log_line(int i) { return g_log[(g_log_head + i) % LOG_MAX]; }
static void log_poll(void) {
#ifdef _WIN32
    if (g_log_state == 0) {
        HANDLE so = GetStdHandle(STD_OUTPUT_HANDLE);
        g_log_state = -1;
        if (so && so != INVALID_HANDLE_VALUE && GetFileType(so) == FILE_TYPE_DISK && GetFinalPathNameByHandleA(so, g_log_path, MAX_PATH, FILE_NAME_NORMALIZED)) {
            g_log_h = CreateFileA(g_log_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
            if (g_log_h != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER sz, at;
                GetFileSizeEx(g_log_h, &sz);
                at.QuadPart = sz.QuadPart > (2 << 20) ? sz.QuadPart - (2 << 20) : 0;      /* the last 2 MB at most */
                SetFilePointerEx(g_log_h, at, NULL, FILE_BEGIN);
                g_log_state = 1;
                if (at.QuadPart) g_log_partn = -1;                                      /* the first (cut) line is dropped */
            }
        }
    }
#else
    if (g_log_state == 0) {                          /* stdout is a regular file (play.sh, the test runners): its name, opened again to read */
        struct stat st;
        g_log_state = -1;
        int named = 0;
        if (fstat(1, &st) == 0 && S_ISREG(st.st_mode)) {
#ifdef __APPLE__
            char p[MAXPATHLEN];
            if (fcntl(1, F_GETPATH, p) != -1) { snprintf(g_log_path, sizeof g_log_path, "%s", p); named = 1; }
#else
            ssize_t k = readlink("/proc/self/fd/1", g_log_path, MAX_PATH - 1);
            if (k > 0) { g_log_path[k] = 0; named = 1; }
#endif
        }
        if (named && (g_log_fd = open(g_log_path, O_RDONLY | O_CLOEXEC)) >= 0) {
            off_t sz = lseek(g_log_fd, 0, SEEK_END), at = sz > (2 << 20) ? sz - (2 << 20) : 0;      /* the last 2 MB at most */
            lseek(g_log_fd, at, SEEK_SET);
            g_log_state = 1;
            if (at) g_log_partn = -1;                                                  /* the first (cut) line is dropped */
        }
    }
#endif
    if (g_log_state != 1) return;
    fflush(stdout);
    static char buf[256 * 1024];
#ifdef _WIN32
    DWORD got = 0;
    for (int k = 0; k < 4 && ReadFile(g_log_h, buf, sizeof buf, &got, NULL) && got; k++) {
#else
    ssize_t rd;
    DWORD got = 0;
    for (int k = 0; k < 4 && (rd = read(g_log_fd, buf, sizeof buf)) > 0 && (got = (DWORD)rd) != 0; k++) {
#endif
        for (DWORD i = 0; i < got; i++) {
            char ch = buf[i];
            if (ch == '\n') { if (g_log_partn >= 0) { while (g_log_partn && g_log_part[g_log_partn - 1] == '\r') g_log_partn--; log_add(g_log_part, g_log_partn); } g_log_partn = 0; }
            else if (g_log_partn >= 0 && g_log_partn < (int)sizeof g_log_part - 1) g_log_part[g_log_partn++] = ch;
        }
    }
}
static int log_export(char *out, int n) {             /* logs\ssbu_log_<date>_<time>.txt beside the exe; 1 = written */
    char dir[MAX_PATH];
    GetModuleFileNameA(NULL, dir, MAX_PATH);
    char *s = strrchr(dir, '\\');
    if (s) *s = 0;
    strncat(dir, "\\logs", sizeof dir - strlen(dir) - 1);
    CreateDirectoryA(dir, NULL);
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(out, (size_t)n, "%s\\ssbu_log_%04d%02d%02d_%02d%02d%02d.txt", dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    FILE *f = fopen(out, "wb");
    if (!f) return 0;
    for (int i = 0; i < g_log_n; i++) { fputs(log_line(i), f); fputs("\r\n", f); }
    int ok = !fclose(f);
#ifndef _WIN32
    { char t[MAX_PATH + 64]; plat_path(out, t, sizeof t); snprintf(out, (size_t)n, "%s", t); }      /* shown with '/' */
#endif
    printf("menu: log exported: %s (%d lines)\n", out, g_log_n);
    fflush(stdout);
    return ok;
}
#ifndef _WIN32
static DWORD WINAPI reap_thread(LPVOID arg) { int st; waitpid((pid_t)(intptr_t)arg, &st, 0); return 0; }
static void open_folder(const char *dir) {            /* xdg-open (open on a Mac), not waited for */
#ifdef __APPLE__
    const char *prog = "open";
#else
    const char *prog = "xdg-open";
#endif
    char *argv[3] = {(char *)prog, (char *)dir, NULL};
    pid_t pid;
    if (posix_spawnp(&pid, prog, NULL, NULL, argv, environ) == 0) CreateThread(NULL, 0, reap_thread, (LPVOID)(intptr_t)pid, 0, NULL);
    else { printf("menu: %s could not be started: open %s by hand\n", prog, dir); fflush(stdout); }
}
#endif
static void sec_log(void) {
    log_poll();
    if (g_log_state != 1) { help("The output of this run does not go to a file (started from a console without '> file'): nothing to show. gioca.bat writes it to logs_gioco\\gioca.log."); return; }
    g_log_filter.Draw("Filter (a,b = either; -x = without)", ImGui::GetFontSize() * 16);
    ImGui::SameLine();
    bool au = g_log_auto != 0;
    if (ImGui::Checkbox("Auto-scroll", &au)) g_log_auto = au;
    ImGui::SameLine();
    if (ImGui::Button("Export log")) {
        char path[MAX_PATH + 64];
        if (log_export(path, sizeof path)) {
            snprintf(g_export_msg, sizeof g_export_msg, "written: %s", path);
#ifdef _WIN32
            char *s = strrchr(path, '\\');
            if (s) *s = 0;
            ShellExecuteA(NULL, "open", path, NULL, NULL, SW_SHOWNORMAL);      /* the folder, in Explorer: this button only */
#else
            char *s = strrchr(path, '/');
            if (s) *s = 0;
            open_folder(path);                                             /* the folder, in the file manager: this button only */
#endif
        } else snprintf(g_export_msg, sizeof g_export_msg, "could NOT be written: %s", path);
    }
    ImGui::TextDisabled("%s - %d lines kept (the last %d)%s%s", g_log_path + (strncmp(g_log_path, "\\\\?\\", 4) ? 0 : 4), g_log_n, LOG_MAX, g_export_msg[0] ? " - " : "", g_export_msg);
    ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    static ImVector<int> idx;
    idx.resize(0);
    for (int i = 0; i < g_log_n; i++) if (!g_log_filter.IsActive() || g_log_filter.PassFilter(log_line(i))) idx.push_back(i);
    ImGuiListClipper clip;
    clip.Begin(idx.Size);
    while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) ImGui::TextUnformatted(log_line(idx[i]));
    clip.End();
    if (g_log_auto) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
}

/* ------------------------------------------------------------------ the score over an online fight (2026-11-07)
 * The lobby (1.8) counts each player's wins of the session; during an online rollback fight the wins of the fighter on the
 * left of the game's own HUD (player 1) show at the top left, where the game draws PAUSE, and the other fighter's at the
 * top right: dark slanted bars like the game's PAUSE one. Nothing during a fight without the lobby's count. */
static float g_score_h;                              /* (render thread) the bars' bottom edge this frame, 0 = none (the stats go below) */
static int score_get(NetLadder *ld) {                /* 1 / 2: this game's player while the score is shown, 0 = no score now */
    int slot = rbg_score_slot();
    if (slot < 0 || slot > 1) return 0;
    net_ladder_get(ld);
    return ld->score_on ? slot + 1 : 0;
}
static void draw_score(void) {
    NetLadder ld;
    int me = score_get(&ld);
    g_score_h = 0;
    if (!me) return;
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    float W = io.DisplaySize.x, H = io.DisplaySize.y;
    float y0 = H * 0.035f, h = H * 0.072f, w = H * 0.19f, slant = h * 0.5f;
    int li = me == 1 ? 0 : 1, ri = 1 - li;               /* [0] this player, [1] the opponent: player 1 is on the left */
    ImFont *f = g_font_score ? g_font_score : ImGui::GetFont(), *nf = ImGui::GetFont();
    float size = h * 0.9f, nsize = h * 0.36f, pad = h * 0.3f, gap = h * 0.28f;
    const ImU32 bg = IM_COL32(34, 34, 34, 225), fg = IM_COL32(205, 205, 205, 255), nfg = IM_COL32(170, 170, 170, 255);
    for (int side = 0; side < 2; side++) {               /* left: from the edge, its right side slanted (as PAUSE); right: the mirror image */
        int k = side == 0 ? li : ri;
        char t[16], nm[40];
        snprintf(t, sizeof t, "%d", ld.score_w[k] < 0 ? 0 : ld.score_w[k]);
        snprintf(nm, sizeof nm, "%.24s", ld.score_name[k]);
        ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0.0f, t), ns = nm[0] ? nf->CalcTextSizeA(nsize, FLT_MAX, 0.0f, nm) : ImVec2(0, 0);
        int rank = ld.score_rank[k];                     /* (2026-12-01) the fighter's rank: its emblem between the number and the name */
        float es = h * 0.78f, ew = rank > NET_RANK_NONE ? es * 0.85f + gap * 0.6f : 0.0f;
        float bw = pad + ts.x + (nm[0] ? gap + ns.x : 0) + ew + pad + slant;
        if (bw < w) bw = w;
        float x0 = side == 0 ? 0 : W - bw;
        if (side == 0) dl->AddQuadFilled(ImVec2(0, y0), ImVec2(bw, y0), ImVec2(bw - slant, y0 + h), ImVec2(0, y0 + h), bg);
        else dl->AddQuadFilled(ImVec2(W - bw, y0), ImVec2(W, y0), ImVec2(W, y0 + h), ImVec2(W - bw + slant, y0 + h), bg);
        /* the number toward the screen's edge, then the emblem, the name toward the middle */
        float cx = side == 0 ? x0 + pad : x0 + bw - pad - ts.x;
        dl->AddText(f, size, ImVec2(cx, y0 + (h - ts.y) * 0.5f), fg, t);
        float ex = side == 0 ? cx + ts.x + gap : cx - gap - es * 0.85f;
        if (rank > NET_RANK_NONE) draw_emblem(dl, ImVec2(ex + es * 0.425f, y0 + h * 0.5f), es, rank);
        if (nm[0]) {
            float nx = side == 0 ? ex + ew : ex - (ew ? gap * 0.6f : 0) - ns.x;
            if (!ew) nx = side == 0 ? cx + ts.x + gap : cx - gap - ns.x;
            dl->AddText(nf, nsize, ImVec2(nx, y0 + (h - ns.y) * 0.5f), nfg, nm);
        }
    }
    int left = ld.score_w[li], right = ld.score_w[ri];
    g_score_h = y0 + h;
    static int said;
    if (!said) { said = 1; printf("menu: score drawn over the online fight: %d (left) - %d (right), this game is player %d\n", left, right, me); fflush(stdout); }
}

/* ------------------------------------------------------------------ the rank after each game (2026-12-01)
 * When the lobby settles a game (RESULT_ACK 'G''M': NetLadder.game_seq goes up) a box shows for RANK_TOAST_S at the top
 * centre: the emblem, "Oro II -> Oro I", the rating change, and why when the game did not count fully. A new rank (up)
 * gets a bigger emblem that pulses and "RANK UP!"; down says so plainly. Not while the settings menu is open. */
#define RANK_TOAST_S 7.0
/* (2026-12-09, owner: "que quiten 40 pts esos casos y que salga un warning grande al jugador que se le quitaron y dandole la
 * razon del porque se le quitaron para que no pregunte que paso despues") a ranked game this player lost by leaving it
 * (net_left_notice_get): a big red box in the middle for LEFT_WARN_S of shown time (never during a fight: it waits), in
 * Spanish with an English line; after LEFT_WARN_SEEN_S shown the lobby is told (it stops sending it). Takes no input. */
#define LEFT_WARN_S 20.0
#define LEFT_WARN_SEEN_S 6.0
static void draw_left_warning(void) {
    static NetLeftNotice cur;
    static double shown, last;
    static int told;
    double now = ImGui::GetTime(), dt = now - last;
    last = now;
    if (!cur.gid) {
        NetLeftNotice n;
        if (!net_left_notice_get(&n) || dm_fight_on()) return;
        cur = n; shown = 0; told = 0;
        printf("menu: warning shown: game %u lost by leaving (kind %d, %+d, against %s)\n", cur.gid, cur.kind, cur.delta, cur.opp);
        fflush(stdout);
        dt = 0;
    }
    if (dm_fight_on()) return;                           /* (a fight started: it waits, the time does not run) */
    if (dt > 0 && dt < 1.0) shown += dt;
    if (!told && shown >= LEFT_WARN_SEEN_S) { told = 1; net_left_notice_seen(cur.gid); }
    if (shown >= LEFT_WARN_S) { if (!told) net_left_notice_seen(cur.gid); memset(&cur, 0, sizeof cur); return; }
    static const char *const es[] = {
        "Te saliste de la partida.",
        "Te saliste desde la pausa estando en tu \xc3\xba" "ltima vida.",
        "Tu juego o tu internet se desconect\xc3\xb3 estando en tu \xc3\xba" "ltima vida.",
        "Cerraste el juego al perder, antes de que se mandara el resultado.",
        "Te saliste de la partida (desconexi\xc3\xb3n) a mitad de la pelea." };
    static const char *const en[] = {
        "You left the game.",
        "You quit from the pause on your last stock.",
        "Your game or internet dropped on your last stock.",
        "You closed the game after losing, before the result was sent.",
        "You left the match (disconnected) in the middle of the fight." };
    int k = cur.kind >= 0 && cur.kind <= 4 ? cur.kind : 0;
    long long ago = (long long)time(NULL) - cur.at;
    char when[48];
    if (cur.at <= 0 || ago < 0) when[0] = 0;
    else if (ago < 120) snprintf(when, sizeof when, " (hace un momento)");
    else if (ago < 3600 * 2) snprintf(when, sizeof when, " (hace %lld min)", ago / 60);
    else if (ago < 86400 * 2) snprintf(when, sizeof when, " (hace %lld horas)", ago / 3600);
    else snprintf(when, sizeof when, " (hace %lld d\xc3\xad" "as)", ago / 86400);
    char l1[96], l2[256], l3[384], l4[256], l5[96];
    snprintf(l1, sizeof l1, "PENALIZACI\xc3\x93N: %d PUNTOS", cur.delta);
    snprintf(l2, sizeof l2, "Partida de ranking contra %s%s:\n%s", cur.opp[0] ? cur.opp : "tu rival", when, es[k]);
    snprintf(l3, sizeof l3, "Salirse o desconectarse de una partida de ranking cuenta como derrota y quita al menos 40 puntos.\n"
             "Tu rating ahora: %d. Si fue un error de conexi\xc3\xb3n, avisa al admin.", cur.rating);
    snprintf(l4, sizeof l4, "Penalty: %d points. %s Leaving a ranked game is a loss of at least 40 points.", cur.delta, en[k]);
    snprintf(l5, sizeof l5, "Este aviso se cierra solo en %d s", (int)(LEFT_WARN_S - shown + 0.99));
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *f = ImGui::GetFont();
    float W = io.DisplaySize.x, H = io.DisplaySize.y, base = ImGui::GetFontSize();
    float fs1 = base * 2.2f, fs2 = base * 1.25f, fs3 = base * 1.05f, fs4 = base * 0.9f, wrap = W * 0.56f;
    const char *txt[5] = {l1, l2, l3, l4, l5};
    float fs[5] = {fs1, fs2, fs3, fs4, fs4};
    ImVec2 sz[5];
    float tw = 0, th = 0, pad = H * 0.03f, gap = H * 0.018f;
    for (int i = 0; i < 5; i++) { sz[i] = f->CalcTextSizeA(fs[i], FLT_MAX, wrap, txt[i]); if (sz[i].x > tw) tw = sz[i].x; th += sz[i].y + (i ? gap : 0); }
    float bw = tw + pad * 2, bh = th + pad * 2, x0 = (W - bw) * 0.5f, y0 = (H - bh) * 0.5f;
    float pulse = 0.75f + 0.25f * sinf((float)now * 5.0f);
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 110));
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + bw, y0 + bh), IM_COL32(40, 6, 6, 245), H * 0.012f);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + bw, y0 + bh), IM_COL32(235, 40, 40, (int)(255 * pulse)), H * 0.012f, 0, H * 0.006f);
    ImU32 col[5] = {IM_COL32(255, 80, 70, 255), IM_COL32(255, 255, 255, 255), IM_COL32(255, 215, 120, 255), IM_COL32(200, 200, 200, 255), IM_COL32(160, 160, 160, 255)};
    float y = y0 + pad;
    for (int i = 0; i < 5; i++) {
        float x = i == 0 || i == 4 ? x0 + (bw - sz[i].x) * 0.5f : x0 + pad;
        dl->AddText(f, fs[i], ImVec2(x, y), col[i], txt[i], NULL, wrap);
        y += sz[i].y + gap;
    }
}
static void draw_rank_toast(void) {
    static int seen_seq = -1;
    static double shown_at = -100.0;
    static NetLadder g;                                  /* the game shown */
    NetLadder ld; net_ladder_get(&ld);
    double now = ImGui::GetTime();
    if (seen_seq < 0) seen_seq = ld.game_seq;           /* (what came before this run's first frame is not shown) */
    if (ld.game_seq != seen_seq) {
        seen_seq = ld.game_seq; g = ld; shown_at = now;
        char a[32], b[32];
        printf("menu: rank after the game against %s: %s -> %s, %+d (why %d)\n", g.game_opp, rank_name(g.game_rank_before, a, sizeof a),
               rank_name(g.game_rank, b, sizeof b), g.game_delta, g.game_why);
        fflush(stdout);
    }
    double t = now - shown_at;
    if (t < 0 || t > RANK_TOAST_S || g_open) return;
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    float H = io.DisplaySize.y, W = io.DisplaySize.x;
    float alpha = t < 0.25 ? (float)(t / 0.25) : t > RANK_TOAST_S - 0.6 ? (float)((RANK_TOAST_S - t) / 0.6) : 1.0f;
    int before = g.game_rank_before, after = g.game_rank;
    int up = after >= NET_RANK_FIRST && after > before && before != NET_RANK_NONE, down = after >= NET_RANK_FIRST && before >= NET_RANK_FIRST && after < before;
    int placed_now = before == NET_RANK_PLACEMENT && after >= NET_RANK_FIRST;
    char a[32], b[32], l1[96], l2[96], why[256];
    if (placed_now) snprintf(l1, sizeof l1, "Placement done: %s!", rank_name(after, b, sizeof b));
    else if (up) snprintf(l1, sizeof l1, "RANK UP!  %s -> %s", rank_name(before, a, sizeof a), rank_name(after, b, sizeof b));
    else if (down) snprintf(l1, sizeof l1, "%s -> %s", rank_name(before, a, sizeof a), rank_name(after, b, sizeof b));
    else if (after == NET_RANK_PLACEMENT) snprintf(l1, sizeof l1, "Placement game against %s", g.game_opp[0] ? g.game_opp : "?");
    else snprintf(l1, sizeof l1, "%s", after >= NET_RANK_FIRST ? rank_name(after, b, sizeof b) : "Ranked game");
    if (g.game_why == NET_WHY_COUNTED || g.game_why == NET_WHY_REDUCED || g.game_why == NET_WHY_PLACEMENT_OPP || g.game_why == NET_WHY_PAIR_CAP || g.game_why == NET_WHY_OPP_LEFT || g.game_why == NET_WHY_YOU_LEFT)
        snprintf(l2, sizeof l2, "Rating %+d", g.game_delta);
    else l2[0] = 0;
    rank_why(g, why, sizeof why);
    ImFont *f = ImGui::GetFont();
    float fs = ImGui::GetFontSize() * ((up || placed_now) ? 1.6f : 1.3f), fs2 = ImGui::GetFontSize() * 1.1f, fs3 = ImGui::GetFontSize() * 0.95f;
    float es = H * ((up || placed_now) ? 0.11f : 0.075f);
    if (up || placed_now) es *= 1.0f + 0.08f * sinf((float)t * 6.0f) * (t < 3.0 ? 1.0f : 0.0f);      /* (a pulse for the first seconds) */
    ImVec2 s1 = f->CalcTextSizeA(fs, FLT_MAX, 0, l1), s2 = l2[0] ? f->CalcTextSizeA(fs2, FLT_MAX, 0, l2) : ImVec2(0, 0);
    ImVec2 s3 = why[0] ? f->CalcTextSizeA(fs3, W * 0.5f, W * 0.5f, why) : ImVec2(0, 0);
    float tw = s1.x > s2.x ? s1.x : s2.x; if (s3.x > tw) tw = s3.x;
    float pad = H * 0.018f, bw = pad * 3 + es * 0.85f + tw, bh = pad * 2 + (es > s1.y + s2.y + s3.y ? es : s1.y + s2.y + s3.y + pad * 0.6f);
    float x0 = (W - bw) * 0.5f, y0 = H * 0.12f;
    ImU32 rim = rank_color(after >= NET_RANK_FIRST ? after : NET_RANK_PLACEMENT);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + bw, y0 + bh), IM_COL32(20, 20, 20, (int)(225 * alpha)), H * 0.012f);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + bw, y0 + bh), (rim & 0x00FFFFFF) | ((ImU32)(255 * alpha) << 24), H * 0.012f, 0, (up || placed_now) ? 3.0f : 1.5f);
    draw_emblem(dl, ImVec2(x0 + pad + es * 0.425f, y0 + bh * 0.5f), es, after > NET_RANK_NONE ? after : NET_RANK_PLACEMENT, alpha);
    float tx = x0 + pad * 2 + es * 0.85f, ty = y0 + (bh - (s1.y + s2.y + s3.y)) * 0.5f;
    ImU32 c1 = up || placed_now ? IM_COL32(0xff, 0xd5, 0x4a, (int)(255 * alpha)) : down ? IM_COL32(0xff, 0x8a, 0x7a, (int)(255 * alpha)) : IM_COL32(235, 235, 235, (int)(255 * alpha));
    dl->AddText(f, fs, ImVec2(tx, ty), c1, l1);
    ty += s1.y;
    if (l2[0]) {
        ImU32 c2 = g.game_delta > 0 ? IM_COL32(0x6e, 0xe0, 0x7a, (int)(255 * alpha)) : g.game_delta < 0 ? IM_COL32(0xff, 0x70, 0x70, (int)(255 * alpha)) : IM_COL32(180, 180, 180, (int)(255 * alpha));
        dl->AddText(f, fs2, ImVec2(tx, ty), c2, l2);
        ty += s2.y;
    }
    if (why[0]) dl->AddText(f, fs3, ImVec2(tx, ty), IM_COL32(190, 190, 190, (int)(255 * alpha)), why, NULL, W * 0.5f);
}

/* ------------------------------------------------------------------ (2026-12-01) finding a rival without a group chat
 * The lobby says which Battle Arenas have a host waiting alone (PONG's "OA" block, net_relay.c net_open_arenas_get). When a
 * new one opens and this player is not in an arena nor in a fight: a box under the top with the host's emblem, name and
 * rank, and how to get there (Online > Battle Arenas > Arena ID RIVAL: nex_server.py sends whoever types it to the arena
 * waiting longest). At most one box every ARENA_ALERT_GAP s; graphics.ini arena_alerts = off (F1 > Online) stops them.
 * And the rollback state is said out loud: once when the player is online, and at the start of every Battle Arena fight,
 * when this game plays WITHOUT rollback (rollback off for this start) or in Low memory mode (no rollback on its side). */
extern "C" int dm_fight_on(void);          /* debug_mode.c: the game's own ready-go */
extern "C" int dm_melee_mode(void);        /* debug_mode.c: 0x14 = a Battle Arena's match */
#define ARENA_ALERT_S 9.0
#define ARENA_ALERT_GAP 120.0
static const char *rollback_off_text(int at_fight) {     /* NULL: full rollback in this game */
    if (!getenv("SSBU_RB_NET"))
        return at_fight ? "This fight has NO rollback (the game's own netcode: more lag).\nIt is on again at the next start of the game."
                        : "Online fights in this game have NO rollback (the game's own netcode: more lag).\nIt is on again at the next start, or turn it on in F1 > Online.";
    if (gfx_rb_delay_only())
        return at_fight ? "Low memory mode: your side does NOT roll back in this fight (delay-based).\nF1 > Online > Rollback mode > Full rollback changes it."
                        : "Low memory mode: your side does NOT roll back in online fights (delay-based).\nF1 > Online > Rollback mode > Full rollback changes it.";
    return NULL;
}
static void draw_online_alerts(void) {
    static double shown_at = -1000.0, said_online_at = -1.0;
    static NetOpenArena shown;
    static unsigned seen[16]; static int nseen;
    static int fight_was;
    NetOpenArenas oa; net_open_arenas_get(&oa);
    double now = ImGui::GetTime();
    /* the rollback state: once online (with the game's Online menu on), and at every Battle Arena fight's start */
    if (oa.known && said_online_at < 0 && getenv("SSBU_ONLINE_MENU")) {
        said_online_at = now;
        const char *t = rollback_off_text(0);
        if (t) { menu_popup(getenv("SSBU_RB_NET") ? "Rollback: Low memory mode" : "Rollback is OFF", t); printf("menu: rollback warning (online): %s\n", t); fflush(stdout); }
    }
    int fight = dm_fight_on() && dm_melee_mode() == 0x14;
    if (fight && !fight_was) {
        const char *t = rollback_off_text(1);
        if (t) { menu_popup(getenv("SSBU_RB_NET") ? "Rollback: Low memory mode" : "Rollback is OFF", t); printf("menu: rollback warning (Battle Arena fight): %s\n", t); fflush(stdout); }
    }
    fight_was = fight;
    /* a new arena where a host waits alone */
    if (oa.known && oa.n > 0 && arena_alerts_on() && !menu_online_mode_closed() && !oa.in_arena && !fight && !g_open && now - shown_at > ARENA_ALERT_GAP) {      /* (2026-12-06: no arena alerts while the Online mode is closed) */
        const NetOpenArena *a = &oa.a[0];
        int old = 0;
        for (int k = 0; k < nseen; k++) if (seen[k] == a->gid) old = 1;
        if (!old) {
            seen[nseen < 16 ? nseen++ : (int)(a->gid % 16)] = a->gid;
            if (now > 20.0) {                               /* (an arena already open when the game started is not news) */
                shown = *a; shown_at = now;
                printf("menu: open arena alert: %s waits in arena %u (%s), %d waiting, %d being played\n", a->name, a->gid, a->code, oa.waiting, oa.playing); fflush(stdout);
            }
        }
    }
    double t = now - shown_at;
    if (t < 0 || t > ARENA_ALERT_S || g_open) return;
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    float H = io.DisplaySize.y, W = io.DisplaySize.x;
    float alpha = t < 0.25 ? (float)(t / 0.25) : t > ARENA_ALERT_S - 0.6 ? (float)((ARENA_ALERT_S - t) / 0.6) : 1.0f;
    char l1[96], l2[96], l3[96], rn[32];
    snprintf(l1, sizeof l1, "%s is looking for a rival", shown.name[0] ? shown.name : "A player");
    int w = shown.waited_s + (int)t;
    if (shown.rank >= NET_RANK_FIRST) snprintf(l2, sizeof l2, "%s  -  waiting %d:%02d", rank_name(shown.rank, rn, sizeof rn), w / 60, w % 60);
    else snprintf(l2, sizeof l2, "Waiting %d:%02d", w / 60, w % 60);
    snprintf(l3, sizeof l3, "Online > Battle Arenas > Arena ID:  RIVAL");
    ImFont *f = ImGui::GetFont();
    float fs = ImGui::GetFontSize() * 1.3f, fs2 = ImGui::GetFontSize() * 1.0f, fs3 = ImGui::GetFontSize() * 1.1f;
    float es = H * 0.075f;
    ImVec2 s1 = f->CalcTextSizeA(fs, FLT_MAX, 0, l1), s2 = f->CalcTextSizeA(fs2, FLT_MAX, 0, l2), s3 = f->CalcTextSizeA(fs3, FLT_MAX, 0, l3);
    float tw = s1.x > s2.x ? s1.x : s2.x; if (s3.x > tw) tw = s3.x;
    float pad = H * 0.018f, th = s1.y + s2.y + s3.y + pad * 0.4f, bw = pad * 3 + es * 0.85f + tw, bh = pad * 2 + (es > th ? es : th);
    float x0 = (W - bw) * 0.5f, y0 = H * 0.2f;
    ImU32 rim = rank_color(shown.rank >= NET_RANK_FIRST ? shown.rank : NET_RANK_PLACEMENT);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + bw, y0 + bh), IM_COL32(20, 20, 20, (int)(230 * alpha)), H * 0.012f);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + bw, y0 + bh), (rim & 0x00FFFFFF) | ((ImU32)(255 * alpha) << 24), H * 0.012f, 0, 2.0f);
    draw_emblem(dl, ImVec2(x0 + pad + es * 0.425f, y0 + bh * 0.5f), es, shown.rank >= NET_RANK_FIRST ? shown.rank : NET_RANK_PLACEMENT, alpha);
    float tx = x0 + pad * 2 + es * 0.85f, ty = y0 + (bh - th) * 0.5f;
    dl->AddText(f, fs, ImVec2(tx, ty), IM_COL32(245, 245, 245, (int)(255 * alpha)), l1); ty += s1.y;
    dl->AddText(f, fs2, ImVec2(tx, ty), (rim & 0x00FFFFFF) | ((ImU32)(255 * alpha) << 24), l2); ty += s2.y + pad * 0.4f;
    dl->AddText(f, fs3, ImVec2(tx, ty), IM_COL32(0xff, 0xd5, 0x4a, (int)(255 * alpha)), l3);
}

/* ------------------------------------------------------------------ the stats overlay (F2), top right */
static float g_stats_bottom; static int g_stats_frame = -10;      /* (render thread) its bottom edge and the frame it was drawn in */
static void draw_stats(void) {
    float sum = 0;
    int n = 0;
    for (int i = 0; i < 120; i++) if (g_ft[i] > 0) { sum += g_ft[i]; n++; }
    float avg = n ? sum / (float)n : 0;
    NetStats ns;
    memset(&ns, 0, sizeof ns);
    net_stats_get(&ns);
    static int ra_cfg = -1;
    if (ra_cfg < 0) { const char *e = getenv("SSBU_RUNAHEAD"); ra_cfg = e ? (e[0] && e[0] != '0') : gfx_runahead(); }
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 8, (g_open ? ImGui::GetFrameHeight() + 8 : 8) + (g_score_h > 0 ? g_score_h : 0.0f)), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##stats", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    ImGui::Text("%.0f fps  %.2f ms", avg > 0 ? 1000.0f / avg : 0.0f, avg);
    static const char *const st[] = {"Offline", "Connecting...", "Online - connected", "Disconnected"};
    ImVec4 col = ns.state == NET_CONNECTED ? ImVec4(0.45f, 0.9f, 0.45f, 1) : ns.state == NET_CONNECTING ? ImVec4(1, 0.8f, 0.2f, 1) : ns.state == NET_DISCONNECTED ? ImVec4(1, 0.4f, 0.4f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1);
    if (ns.state == NET_CONNECTED) ImGui::TextColored(col, "%s (%d players)", st[2], ns.players);
    else ImGui::TextColored(col, "%s", ns.state >= 0 && ns.state <= 3 ? st[ns.state] : "?");
    if (ns.state == NET_CONNECTED || ns.state == NET_CONNECTING) {
        if (ns.ping_ms >= 0) ImGui::Text("ping %d ms  delay %d f", ns.ping_ms, ns.delay); else ImGui::Text("ping -  delay %d f", ns.delay);
        ImGui::Text("rollback %d / %d f", ns.rollback_last, ns.rollback_max);
    }
    ImGui::Text("run-ahead %s", !ra_cfg ? "off" : r1_ra_phase() ? "on (running)" : "on");
    g_stats_bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y; g_stats_frame = ImGui::GetFrameCount();      /* (2026-11-23) the arena's ranking goes below it */
    ImGui::End();
}

/* ------------------------------------------------------------------ O2: Find an opponent (net_relay.c net_match_*)
 * Returns the matched host's address while this game is matched to join (its row in the table below says so). */
static uint32_t sec_match(void) __attribute__((unused));
static uint32_t sec_match(void) {
    NetMatch m;
    net_match_get(&m);
    const ImVec4 green(0.45f, 0.9f, 0.45f, 1), amber(1, 0.8f, 0.2f, 1);
    ImGui::Separator();
    ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "Find an opponent");
    if (m.state == MM_OFFLINE) { ImGui::TextDisabled("Not connected to the lobby yet."); return 0; }
    if (m.players >= 0) {
        ImGui::Text("Online now: %d player%s with your version and mods", m.players, m.players == 1 ? "" : "s");
        if (m.code_players >= 0 && m.code_players != m.players) { ImGui::SameLine(); ImGui::TextDisabled("(%d in this lobby, any version)", m.code_players); }
        if (m.searching >= 0) ImGui::Text("Searching for an opponent: %d", m.searching);
        else ImGui::TextDisabled("Searching for an opponent: not known (an older lobby server)");
    }
    float bw = ImGui::GetFontSize() * 11;
    if (m.kind == 2 && (m.state == MM_ASKING || m.state == MM_SEARCHING || m.state == MM_MATCHED || m.state == MM_TOGETHER)) {   /* (R3 net3) rb_net.c's search */
        if (m.state == MM_ASKING || m.state == MM_SEARCHING) ImGui::TextColored(amber, "Rollback match (Smash versus): finding an opponent... %d s", m.waited_s);
        else ImGui::TextColored(green, "Rollback match (Smash versus) with %s", m.peer_name);
        help("Started by a Smash (versus) match with rollback on and no room code; the box over the game shows each step (Esc or B held stops waiting).");
        return 0;
    }
    switch (m.state) {
    case MM_ASKING:
    case MM_SEARCHING:
        ImGui::TextColored(amber, "Searching%s... %d s", m.state == MM_ASKING ? " (asking the lobby)" : "", m.waited_s);
        help("You can keep playing: a box at the top of the picture says when an opponent is found.");
        if (ImGui::Button("Cancel##mm", ImVec2(bw, 0))) net_match_cancel();
        break;
    case MM_MATCHED:
        if (m.role == MM_ROLE_HOST) {
            ImGui::TextColored(green, "Matched with %s: you host.", m.peer_name);
            help("Create a room: Local Wireless > Create Room (an open room of yours counts). Accept their request when \"wants to join!\" appears.");
        } else {
            ImGui::TextColored(green, "Matched with %s: they host.", m.peer_name);
            if (m.room_open) help("Their room is open: Local Wireless > Rooms List, their room is first. Join it.");
            else help("Waiting for their room: open Local Wireless > Rooms List, their room will be first as soon as it exists.");
        }
        ImGui::TextDisabled("Matched %d s ago.", m.waited_s);
        if (ImGui::Button("Cancel the match##mm", ImVec2(bw, 0))) net_match_cancel();
        break;
    default:
        if (m.state == MM_TOGETHER) ImGui::TextColored(green, "In a room with %s.", m.peer_name);
        else if (m.state == MM_TIMEOUT) ImGui::TextColored(amber, "No opponent found in time: nobody with your version and mods was searching.");
        else if (m.state == MM_PEER_LEFT) ImGui::TextColored(amber, "%s cancelled the match or left.", m.peer_name);
        else if (m.state == MM_EXPIRED) ImGui::TextColored(amber, "The match with %s expired: you did not meet in a room in time.", m.peer_name);
        else if (m.state == MM_OLD_LOBBY) ImGui::TextColored(amber, "This lobby server is an older version: it cannot find opponents. Create a room or join one.");
        if (ImGui::Button(m.state == MM_IDLE ? "Find an opponent##mm" : "Search again##mm", ImVec2(bw, 0))) net_match_find();
        help("The lobby pairs you with another player of the same version and mods who is searching too, and says who hosts the room.");
        break;
    }
    return m.state == MM_MATCHED && m.role == MM_ROLE_JOIN ? m.peer : 0;
}

/* ------------------------------------------------------------------ Arena (lobby 1.6, net_relay.c net_arena_*)
 * A queue at the lobby: the first two play a 1-on-1 rollback match (Smash versus), the winner stays, the others wait. */
/* (2026-11-21, lobby 1.9) THE HALL: several pairs playing at the same time (net_stats.h NetHall). F1 > Arena shows it
 * first: enter or make one; inside: the stations (sit / stand), the players (challenge), a challenge to answer. 1 = the
 * player is in a hall (the room queue below is not shown then). */
static const char *hall_state_text(int st) { return st == NET_HP_PLAYING ? "playing" : st == NET_HP_MATCHED ? "about to play" : st == NET_HP_SEATED ? "waits for a rival" : "free"; }
static int sec_hall(void) {
    NetHall h;
    net_hall_get(&h);
    const ImVec4 green(0.45f, 0.9f, 0.45f, 1), amber(1, 0.8f, 0.2f, 1), gold(1.0f, 0.75f, 0.25f, 1), head(1.0f, 0.55f, 0.35f, 1.0f);
    float bw = ImGui::GetFontSize() * 9;
    ImGui::TextColored(head, "Hall (several matches at the same time)");
    if (!(h.known && h.status == NET_HALL_IN)) {
        static char typed[6];
        if (h.asked && !h.known) { ImGui::TextDisabled("Asking the lobby..."); help("No answer after a few seconds: the lobby is an older version without halls."); }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
        ImGui::InputTextWithHint("##hallcode", "CODE", typed, sizeof typed, ImGuiInputTextFlags_CharsUppercase);
        ImGui::SameLine();
        if (ImGui::Button("Enter the hall") && strlen(typed) == 5) { net_hall_op(NET_HALL_ENTER, 0, typed); printf("menu: hall %s asked for\n", typed); fflush(stdout); }
        ImGui::SameLine();
        if (ImGui::Button("Join the Ranked Room")) { net_hall_op(NET_HALL_MAKE, 0, ""); printf("menu: the Ranked Room asked for\n"); fflush(stdout); }
        help("A hall is a room where everyone plays at once: sit at a station and a rival sits in front of you, or challenge a player. "
             "Matches are Smash (versus) with rollback, 1-on-1. Make one and give its code to your friends, or type a friend's code.");
        ImGui::Separator();
        return 0;
    }
    ImGui::SetWindowFontScale(1.8f);
    ImGui::TextColored(gold, "%s", h.code);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::SameLine();
    if (ImGui::Button("Copy##hall")) { ImGui::SetClipboardText(h.code); printf("menu: hall code copied\n"); fflush(stdout); }
    ImGui::SameLine();
    {   static int sure;                                /* (2026-12-05, owner) asked first: nobody leaves by mistake */
        if (!sure) { if (ImGui::Button("Leave the Ranked Room")) sure = 1; }
        else {
            ImGui::TextColored(gold, "Are you sure you want to leave?");
            ImGui::SameLine();
            if (ImGui::Button("Yes, leave")) { sure = 0; hall_leave_all(h.code); }
            ImGui::SameLine();
            if (ImGui::Button("No, stay")) sure = 0;
        }
    }
    /* this player */
    if (h.state == NET_HP_PLAYING) ImGui::TextColored(green, "Station %d: playing against %s", h.station, h.opp_name);
    else if (h.state == NET_HP_MATCHED) { ImGui::TextColored(amber, "Station %d: your rival is %s", h.station, h.opp_name);
        help("In the game: Smash, choose your fighter and start. The match begins when both of you have. After it you both stay seated: start again for a rematch, or stand up."); }
    else if (h.state == NET_HP_SEATED) { ImGui::TextColored(amber, "Station %d: waiting for a rival to sit down", h.station);
        help("You may already go to Smash, choose your fighter and start: the match begins by itself when a rival sits down."); }
    else ImGui::TextDisabled("You are at no station: sit at one, or challenge a free player.");
    if (h.state != NET_HP_FREE) { if (ImGui::Button("Stand up", ImVec2(bw, 0))) { net_hall_op(NET_HALL_STAND, 0, ""); printf("menu: hall: stood up\n"); fflush(stdout); } }
    else if (ImGui::Button("Sit at a station", ImVec2(bw * 1.4f, 0))) { net_hall_op(NET_HALL_SIT, 0, ""); printf("menu: hall: sit (any station)\n"); fflush(stdout); }
    /* a challenge to answer, a challenge sent */
    if (h.from) {
        ImGui::Separator();
        ImGui::TextColored(gold, "%s challenges you!", h.from_name);
        ImGui::SameLine();
        if (ImGui::Button("Accept", ImVec2(bw, 0))) { net_hall_op(NET_HALL_ACCEPT, h.from, ""); printf("menu: hall: challenge of %s accepted\n", h.from_name); fflush(stdout); }
        ImGui::SameLine();
        if (ImGui::Button("Decline", ImVec2(bw, 0))) { net_hall_op(NET_HALL_DECLINE, h.from, ""); printf("menu: hall: challenge of %s declined\n", h.from_name); fflush(stdout); }
    }
    if (h.to) {
        ImGui::Text("You challenged %s: waiting for the answer (30 s).", net_hall_name(&h, h.to));
        ImGui::SameLine();
        if (ImGui::SmallButton("Take it back")) net_hall_op(NET_HALL_CANCEL, 0, "");
    }
    int can = h.state == NET_HP_FREE || h.state == NET_HP_SEATED;      /* this player may sit elsewhere or challenge */
    ImGui::Separator();
    ImGui::TextDisabled("Stations");
    if (h.nstations == 0) ImGui::TextDisabled("  None yet: sit at a station to open the first one.");
    else if (ImGui::BeginTable("hstations", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 40.0f);
        ImGui::TableSetupColumn("Players and score", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < h.nstations; i++) {
            const NetHallStation *s = &h.stations[i];
            ImGui::TableNextRow(); ImGui::PushID(i);
            ImGui::TableSetColumnIndex(0); ImGui::Text("%d", s->number);
            ImGui::TableSetColumnIndex(1);
            if (s->p2) ImGui::Text("%s  %d - %d  %s", net_hall_name(&h, s->p1), s->w1, s->w2, net_hall_name(&h, s->p2));
            else ImGui::Text("%s", net_hall_name(&h, s->p1));
            ImGui::TableSetColumnIndex(2);
            if (s->playing) ImGui::TextColored(green, "playing"); else if (s->p2) ImGui::TextColored(amber, "about to play"); else ImGui::TextColored(amber, "waits for a rival");
            ImGui::TableSetColumnIndex(3);
            if (!s->p2 && s->p1 != h.me && can && ImGui::SmallButton("Sit here")) { net_hall_op(NET_HALL_SIT, (uint32_t)s->number, ""); printf("menu: hall: sit at station %d\n", s->number); fflush(stdout); }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Players (%d)", h.total);
    if (ImGui::BeginTable("hmembers", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 190.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        for (int i = 0; i < h.nmembers; i++) {
            const NetHallMember *m = &h.members[i];
            ImGui::TableNextRow(); ImGui::PushID(100 + i);
            ImGui::TableSetColumnIndex(0); if (m->ip == h.me) ImGui::TextColored(gold, "%s (you)", m->name); else ImGui::Text("%s", m->name);
            ImGui::TableSetColumnIndex(1);
            if (m->station) ImGui::Text("station %d, %s", m->station, hall_state_text(m->state)); else ImGui::TextDisabled("free");
            ImGui::TableSetColumnIndex(2);
            int free_ = m->state == NET_HP_FREE || m->state == NET_HP_SEATED;
            if (m->ip != h.me && can && free_ && h.to != m->ip && ImGui::SmallButton(h.from == m->ip ? "Accept" : "Challenge")) {
                net_hall_op(h.from == m->ip ? NET_HALL_ACCEPT : NET_HALL_CHALLENGE, m->ip, ""); printf("menu: hall: %s %s\n", h.from == m->ip ? "accepted" : "challenged", m->name); fflush(stdout); }
            else if (h.to == m->ip) ImGui::TextDisabled("challenged");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    help("Two players at a station play each other, again and again, until one stands up; the score is theirs at that station. "
         "A player alone at a station waits for whoever sits there. Watching another station's match is not possible yet.");
    return 1;
}
/* ---------------------------------------------------------------- (2026-11-21) THE HALL'S OWN SCREEN
 * (owner: "that menu is ugly": the hall is not driven from F1) A full screen of its own over the game, driven with the
 * controller, laid out as the custom rooms of fighting games: on the left the numbered stations, each with its two seats
 * and "VS" between them; on the right the players with what each one is doing; under them a box with what this player
 * should do next, or the challenge it has to answer; at the bottom the buttons. It opens by itself when the player enters
 * a hall and when someone challenges it (never during an online fight), and with the Capture / Share button, F3, or - held
 * for 1 s. While it is shown the game gets no pad input (menu_input_blocked), as with F1.
 *   up / down: move; left / right: stations <-> players; A: sit at the station / challenge the player (or accept its
 *   challenge); Y: stand up; X: take the challenge back; -: twice, leave the hall; B: close.
 *   A challenge waiting: A accepts, B declines. */
static int g_hs_col, g_hs_row[2];
static ULONGLONG g_hs_leave_t;
static int g_hs_ask_leave;
static void hall_leave_all(const char *code) {          /* (2026-12-05, owner: "leaving the Custom Room clears everything and goes to the main menu") */
    net_hall_op(NET_HALL_LEAVE, 0, "");
    if (rbn_hs_waiting()) { rbn_hs_stop(); printf("menu: hall: the wait for a rival stopped (the game leaves that match)%c", 10); }
    match_start_home();
    printf("menu: hall %s left (confirmed)%c", code, 10); fflush(stdout);
}                             /* (2026-12-05, owner) "are you sure you want to leave the Custom Room?" shown */
/* the fighters one can choose in the hall's screen: internal name (ui_chara_<name>), shown name. Not here: the Mii
 * fighters and Random (how the match's set-up takes them is not known) and the Pokemon Trainer's three alone. The last
 * ones are add-on fighters: only with that content installed. (2026-12-05) Pyra and Mythra are two entries; (2026-12-09) ui_chara_flame_first
 * and ui_chara_light_first, read off the records of the game's own select screen (fighter kinds 90 / 91). The eflame_first /
 * elight_first of 12-05 are no ui_chara_db entry: the record got fighter kind 0, Mario (Porky's Mythra, 2026-12-09). Before that:
 * and ui_chara_elight_first: "element" is only the select screen's panel, no fighter of ui_chara_db (the match got Mario). */
static const struct { const char *id, *name; } k_hall_fighters[] = {
    {"mario", "Mario"}, {"donkey", "Donkey Kong"}, {"link", "Link"}, {"samus", "Samus"}, {"samusd", "Dark Samus"}, {"yoshi", "Yoshi"}, {"kirby", "Kirby"}, {"fox", "Fox"},
    {"pikachu", "Pikachu"}, {"luigi", "Luigi"}, {"ness", "Ness"}, {"captain", "Captain Falcon"}, {"purin", "Jigglypuff"}, {"peach", "Peach"}, {"daisy", "Daisy"}, {"koopa", "Bowser"},
    {"ice_climber", "Ice Climbers"}, {"sheik", "Sheik"}, {"zelda", "Zelda"}, {"mariod", "Dr. Mario"}, {"pichu", "Pichu"}, {"falco", "Falco"}, {"marth", "Marth"}, {"lucina", "Lucina"},
    {"younglink", "Young Link"}, {"ganon", "Ganondorf"}, {"mewtwo", "Mewtwo"}, {"roy", "Roy"}, {"chrom", "Chrom"}, {"gamewatch", "Mr. Game & Watch"}, {"metaknight", "Meta Knight"}, {"pit", "Pit"},
    {"pitb", "Dark Pit"}, {"szerosuit", "Zero Suit Samus"}, {"wario", "Wario"}, {"snake", "Snake"}, {"ike", "Ike"}, {"ptrainer", "Pokemon Trainer"}, {"diddy", "Diddy Kong"}, {"lucas", "Lucas"},
    {"sonic", "Sonic"}, {"dedede", "King Dedede"}, {"pikmin", "Olimar"}, {"lucario", "Lucario"}, {"robot", "R.O.B."}, {"toonlink", "Toon Link"}, {"wolf", "Wolf"}, {"murabito", "Villager"},
    {"rockman", "Mega Man"}, {"wiifit", "Wii Fit Trainer"}, {"rosetta", "Rosalina & Luma"}, {"littlemac", "Little Mac"}, {"gekkouga", "Greninja"}, {"palutena", "Palutena"}, {"pacman", "Pac-Man"}, {"reflet", "Robin"},
    {"shulk", "Shulk"}, {"koopajr", "Bowser Jr."}, {"duckhunt", "Duck Hunt"}, {"ryu", "Ryu"}, {"ken", "Ken"}, {"cloud", "Cloud"}, {"kamui", "Corrin"}, {"bayonetta", "Bayonetta"},
    {"inkling", "Inkling"}, {"ridley", "Ridley"}, {"simon", "Simon"}, {"richter", "Richter"}, {"krool", "King K. Rool"}, {"shizue", "Isabelle"}, {"gaogaen", "Incineroar"},
    {"packun", "Piranha Plant *"}, {"jack", "Joker *"}, {"brave", "Hero *"}, {"buddy", "Banjo & Kazooie *"}, {"dolly", "Terry *"}, {"master", "Byleth *"}, {"tantan", "Min Min *"},
    {"pickel", "Steve *"}, {"edge", "Sephiroth *"}, {"flame_first", "Pyra *"}, {"light_first", "Mythra *"}, {"demon", "Kazuya *"}, {"trail", "Sora *"}};
enum { HALL_FIGHTERS = (int)(sizeof k_hall_fighters / sizeof k_hall_fighters[0]), HALL_PICK_COLS = 12 };
static const char *hs_fighter_of_crc(uint32_t crc) {   /* (lobby 2.8) a station player's fighter (CRC-32 of "ui_chara_<id>") -> its id, "" unknown */
    static uint32_t crcs[HALL_FIGHTERS]; static int done;
    if (!crc) return "";
    if (!done) {
        for (int i = 0; i < HALL_FIGHTERS; i++) {
            char nm[48]; snprintf(nm, sizeof nm, "ui_chara_%s", k_hall_fighters[i].id);
            uint32_t c = 0xffffffffu; for (const char *q = nm; *q; q++) { c ^= (uint8_t)*q; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1))); }
            crcs[i] = ~c;
        }
        done = 1;
    }
    for (int i = 0; i < HALL_FIGHTERS; i++) if (crcs[i] == crc) return k_hall_fighters[i].id;
    if (crc == 0xe9e44d4cu || crc == 0x035cd1c6u) return "flame_first";      /* ("element", "eflame_first": an older game's Pyra / Mythra) */
    if (crc == 0xfd89a292u) return "light_first";       /* ("elight_first") */
    {   static uint32_t pz; if (!pz) { const char *q = "ui_chara_pzenigame"; uint32_t c = 0xffffffffu; for (; *q; q++) { c ^= (uint8_t)*q; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1))); } pz = ~c; }
        if (crc == pz) return "ptrainer"; }              /* (2026-12-06) Pokemon Trainer is sent as the trainer who starts with Squirtle (net_hall_pick_set) */
    return "";
}
static int g_hs_pick_open, g_hs_pick_at;                /* the fighter list is shown; the entry under the cursor */
/* (2026-12-04, owner) the stage, chosen here too: the legal ones only (normal form, hazards off). The two players' picks
 * go to the handshake, which draws one of them (net_session.c hs_stage_rule). */
static const struct { const char *id, *name; } k_hall_stages[] = {
    {"battle_field", "Battlefield"}, {"end", "Final Destination"}, {"animal_village", "Smashville"},
    {"battle_field_s", "Small Battlefield"}, {"poke_stadium2", "Pokemon Stadium 2"}, {"poke_kalos", "Kalos Pokemon League"},
    {"animal_city", "Town and City"}, {"trail_castle", "Hollow Bastion"}, {"random", "Random (any of these, each match)"},
};
#define HALL_STAGES ((int)(sizeof k_hall_stages / sizeof k_hall_stages[0]))
#define HALL_STAGE_COLS 3
static int g_hs_stage_open, g_hs_stage_at;              /* the stage list is shown; the entry under the cursor */
static int g_hs_ask_watch;
static void hs_toast(const char *text, ImU32 col);
static int g_hs_ask_join;                               /* (2026-12-08, lobby 3.0) a full station: get in its line to play, or only watch? (its number) */
static int g_hs_ask_unqueue;                            /* (2026-12-04, owner) "are you sure you want to get out of the line?" shown (the station's number) */                              /* (2026-12-04, owner) getting in line at a station whose match is on: watch it now or the next one? (its number) */
/* (2026-12-04, owner) the controls: the save's name-tag profiles, chosen per fighter and remembered (hall_controls.txt in
 * the saves folder: "<fighter>=<profile name>"). Row 0 = the game's default controls. */
extern "C" int hall_profiles(int idx[], char names[][32], int max);
static int g_hs_ctl_open, g_hs_ctl_at, g_hs_ctl_n, g_hs_ctl_idx[64];
static char g_hs_ctl_names[64][32];
static int g_hs_ctl_then_stage;                         /* (the first time: the stage list after this one) */
static void hall_ctl_path(char *out, size_t n) { const char *u = getenv("SSBU_USERDATA"); snprintf(out, n, "%s%shall_controls.txt", u ? u : ".", u ? "/" : ""); }
static int hall_ctl_saved(const char *fighter, char *name, size_t n) {      /* the profile name remembered for this fighter (1 found) */
    char p[600], line[160]; hall_ctl_path(p, sizeof p);
    FILE *f = fopen(p, "r"); if (!f) return 0;
    size_t fl = strlen(fighter); int found = 0;
    while (fgets(line, sizeof line, f)) if (!strncmp(line, fighter, fl) && line[fl] == '=') { snprintf(name, n, "%s", line + fl + 1); name[strcspn(name, "\r\n")] = 0; found = 1; }
    fclose(f); return found;
}
static void hall_ctl_save(const char *fighter, const char *name) {      /* fighter=name, the other lines kept */
    char p[600], line[160], keep[8192] = ""; size_t k = 0, fl = strlen(fighter); hall_ctl_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (f) { while (fgets(line, sizeof line, f)) if (!(strncmp(line, fighter, fl) == 0 && line[fl] == '=') && k + strlen(line) < sizeof keep - 1) { strcpy(keep + k, line); k += strlen(line); } fclose(f); }
    f = fopen(p, "w"); if (!f) return;
    fputs(keep, f); fprintf(f, "%s=%s\n", fighter, name); fclose(f);
}
static void hall_ctl_load(void) { g_hs_ctl_n = hall_profiles(g_hs_ctl_idx, g_hs_ctl_names, 64); }
static void hall_ctl_for_fighter(const char *fighter) {     /* the fighter's remembered controls: 1 = set (no list needed) */
    char nm[64];
    hall_ctl_load();
    if (hall_ctl_saved(fighter, nm, sizeof nm)) {
        if (!nm[0]) { net_hall_ctl_set(-1, ""); return; }
        for (int i = 0; i < g_hs_ctl_n; i++) if (!strcmp(g_hs_ctl_names[i], nm)) { net_hall_ctl_set(g_hs_ctl_idx[i], nm); return; }
    }
    g_hs_ctl_open = 1; g_hs_ctl_at = 0;                 /* (none remembered, or that profile is gone: the list) */
    for (int i = 0; i < g_hs_ctl_n; i++) if (g_hs_ctl_idx[i] == net_hall_ctl()) g_hs_ctl_at = i + 1;
}
static void hall_ctl_list(void) {
    hall_ctl_load();
    g_hs_ctl_open = 1; g_hs_ctl_at = 0;
    for (int i = 0; i < g_hs_ctl_n; i++) if (g_hs_ctl_idx[i] == net_hall_ctl()) g_hs_ctl_at = i + 1;
}
static const char *hall_stage_name(void) {
    const char *id = net_hall_stage();
    for (int i = 0; id[0] && i < HALL_STAGES; i++) if (!strcmp(k_hall_stages[i].id, id)) return k_hall_stages[i].name;
    return "";
}
static void hall_stage_list(void) {                      /* opens the stage list at the stage chosen now */
    const char *id = net_hall_stage();
    g_hs_stage_open = 1; g_hs_stage_at = 0;
    for (int i = 0; id[0] && i < HALL_STAGES; i++) if (!strcmp(k_hall_stages[i].id, id)) g_hs_stage_at = i;
}
static const char *hall_pick_name(void) {
    const char *id = net_hall_pick();
    for (int i = 0; id[0] && i < HALL_FIGHTERS; i++) if (!strcmp(k_hall_fighters[i].id, id)) return k_hall_fighters[i].name;
    return "";
}
static int hall_slot_count(const NetHall *h) {
    int top = 0;
    for (int i = 0; i < h->nstations; i++) if (h->stations[i].number > top) top = h->stations[i].number;
    (void)top;
    return NET_HALL_STATIONS;                           /* (2026-12-05, owner: "I don't see the other stations") every station of the room, 30 */
}
static const NetHallStation *hall_slot(const NetHall *h, int number) {
    for (int i = 0; i < h->nstations; i++) if (h->stations[i].number == number) return &h->stations[i];
    return NULL;
}
/* (2026-12-08, owner, lobby 3.0: "at most 4 per station, a notice when the line is full, and spectators who only watch")
 * the players of a station's line who wait to play / who only watch */
static void hall_line_counts(const NetHallStation *st, int *play, int *watch) {
    *play = *watch = 0;
    if (!st) return;
    for (int k = 0; k < st->nq; k++) { if (st->wmask >> k & 1) (*watch)++; else (*play)++; }
    if (st->wn_known) *watch = st->nwatch;               /* (lobby 3.1) all of them: the list holds only the first 6 */
}
static int hall_me_in_line(const NetHall *h, const NetHallStation *st) {      /* this player is in st's line (to play or watching; lobby 3.1: maybe past its list) */
    if (!st) return 0;
    for (int k = 0; k < st->nq; k++) if (st->q[k] == h->me) return 1;
    return h->sp_known && h->sp_station == st->number && h->sp_seat >= 2 && h->sp_seat != 255;
}
static int hall_watch_most(const NetHallStation *st) { return st && st->wn_known ? NET_HALL_WATCH_MANY : NET_HALL_WATCH_MOST; }
static int hall_watcher(const NetHall *h, uint32_t ip) {      /* 1: ip only watches its station */
    if (ip == h->me && h->sp_known && h->sp_seat >= 2 + 6 && h->sp_seat != 255) return 1;      /* (lobby 3.1) past the list: only watchers are there */
    for (int i = 0; i < h->nstations; i++) for (int k = 0; k < h->stations[i].nq; k++)
        if (h->stations[i].q[k] == ip) return h->stations[i].wmask >> k & 1;
    return 0;
}
static int hall_line_place(const NetHall *h) {           /* this player's place in its line to play (1 first; 0 none / watching) */
    const NetHallStation *st = hall_slot(h, h->sp_station);
    if (!st) return h->sp_seat >= 2 && h->sp_seat != 255 ? h->sp_seat - 1 : 0;
    for (int k = 0, n = 0; k < st->nq; k++) { if (st->wmask >> k & 1) continue; n++; if (st->q[k] == h->me) return n; }
    return 0;
}
static void hall_screen_show(int on, const char *why) {
    if (on == (g_hall_open != 0)) return;
    InterlockedExchange(&g_hall_open, on ? 1 : 0);
    InterlockedExchange(&g_guard, 1);                    /* (closing: nothing reaches the game until every button is up) */
    if (!on) g_closed_at = g_frame;
    printf("menu: hall screen %s (%s)\n", on ? "opened" : "closed", why); fflush(stdout);
}
/* ---------------------------------------------------------------- (2026-12-04) THE CUSTOM ROOM PAGE
 * (owner: "the Spirits button becomes Custom Room: create or join, then the hall's screen") match_start.c turns the
 * main menu's Spirits button into this page (menu_custom_room_open). In a hall already: the hall's screen. Else two
 * choices with the controller: Create a room (a hall; the lobby gives its 5-letter code) or Join a room (the code typed on
 * the on-screen keyboard). Once inside, the hall's screen opens by itself ("entered a hall"). B closes. */
static volatile LONG g_room_req, g_room_code_done, g_room_code_busy;
static float hs_w(ImFont *f, float size, const char *t);
static void hs_button(ImDrawList *dl, ImFont *f, float size, float *x, float y, const char *key, const char *what);
static int g_room_row, g_room_list, g_room_list_row;    /* the choice; (2026-12-04) the list of open rooms is shown, its row */
static ULONGLONG g_room_look_t;                         /* when the list was last asked for */
static char g_room_code[8];
static ULONGLONG g_room_asked_t;                        /* when Create / Join was sent (the lobby's answer is waited for) */
/* (2026-12-09, owner: "haz mas intuitivo para los jugadores llegar a la ranked room porque esta como escondido ... alguien
 * nuevo puede que no la encuentre") three ways in besides the main menu's "Ranked Room" button:
 *   - a WELCOME page (this page, before joining) the first time the main menu shows in a session, until this PC has been
 *     in the Ranked Room once (config\ranked_room_joined.txt is written then): A enters, B "not now" (till the next start);
 *   - a card at the top left of the main menu (draw_rr_hint) while not in the Ranked Room: Y held for 1 s enters;
 *   - the game's Online button (its Online mode is closed) opens this page instead of only a message.
 * SSBU_RR_WELCOME=0: no welcome page; SSBU_RR_HINT=0: no card and no Y shortcut. */
static int g_room_welcome;                              /* the page shows the welcome (nothing asked from the lobby yet) */
static int rr_env_off(const char *name) { const char *e = getenv(name); return e && e[0] == '0'; }
static const char *rr_flag_path(void) {
    static char path[MAX_PATH + 64];
    if (!path[0]) { char exe[MAX_PATH], tmp[MAX_PATH + 48]; GetModuleFileNameA(NULL, exe, MAX_PATH); char *sl = strrchr(exe, '\\'); if (sl) *sl = 0; snprintf(tmp, sizeof tmp, "%s\\..\\config\\ranked_room_joined.txt", exe); if (!_fullpath(path, tmp, MAX_PATH)) snprintf(path, sizeof path, "%s", tmp); }
    return path;
}
static int g_rr_joined = -1;                            /* this PC has been in the Ranked Room (-1: not read yet) */
static int rr_joined_before(void) {
    if (g_rr_joined < 0) { FILE *f = fopen(rr_flag_path(), "r"); g_rr_joined = f != NULL; if (f) fclose(f); }
    return g_rr_joined;
}
static void rr_mark_joined(void) {
    if (rr_joined_before()) return;
    g_rr_joined = 1;
    FILE *f = fopen(rr_flag_path(), "w");
    if (f) { fputs("This PC has been in the Ranked Room: the welcome page is not shown any more.\n", f); fclose(f); }
    printf("menu: first time in the Ranked Room on this PC: the welcome page is done (%s%s)\n", rr_flag_path(), f ? "" : ": NOT written"); fflush(stdout);
}
extern "C" int menu_custom_room_open(void) {            /* any thread: 1 = the page (or the hall's screen) opens; 0 = no menu */
    if (g_enabled <= 0) return 0;
    InterlockedIncrement(&g_room_req);
    return 1;
}
static DWORD WINAPI room_code_thread(LPVOID) {
    wchar_t out[16] = L"";
    int r = osk_run(L"Room code", L"The 5-letter code of your friend's room", L"", 5, 5, 0, out);
    if (r == 1) { char a[16]; WideCharToMultiByte(CP_UTF8, 0, out, -1, a, sizeof a, NULL, NULL); snprintf(g_room_code, sizeof g_room_code, "%s", a); }
    InterlockedExchange(&g_room_code_done, r == 1 ? 1 : 2);
    InterlockedExchange(&g_room_code_busy, 0);
    return 0;
}
static void room_page_show(int on, const char *why) {
    if (on == (g_room_open != 0)) return;
    InterlockedExchange(&g_room_open, on ? 1 : 0);
    InterlockedExchange(&g_guard, 1);                    /* (closing: nothing reaches the game until every button is up) */
    if (!on) g_closed_at = g_frame;
    printf("menu: custom room page %s (%s)\n", on ? "opened" : "closed", why); fflush(stdout);
}
static void hall_screen_show(int on, const char *why);
static volatile LONG g_hall_open_ask;                   /* (2026-12-04) the hall's screen asked open by another thread (a spectator's desync) */
static volatile LONG g_t_open_ask;                      /* (2026-12-05) the Tournament screen asked open by another thread */
extern "C" void menu_tourney_open_now(void) { InterlockedExchange(&g_t_open_ask, 1); }
extern "C" void menu_hall_screen_open_now(void) { InterlockedExchange(&g_hall_open_ask, 1); net_hall_op(NET_HALL_BACK, 0, ""); }      /* (a watch left early: back too, lobby 2.3) */
static ULONGLONG g_rr_y_t0;                             /* (2026-12-09) Y held on the main menu since (0: not held) */
static int rr_hint_on(const NetHall *h) {               /* the main menu's Ranked Room card (and its Y shortcut) is up */
    if (rr_env_off("SSBU_RR_HINT") || g_enabled <= 0) return 0;
    if (h->known && h->status == NET_HALL_IN) return 0;
    if (g_open || g_hall_open || g_room_open || g_t_open || g_rs_open || osk_active() || popup_on()) return 0;
    return match_start_on_main_menu() && !dm_fight_on() && !net_tourney_in_match() && net_online() > 0;
}
static void room_page_tick(const NetHall *h, uint64_t b, uint64_t down) {
    int in = h->known && h->status == NET_HALL_IN;
    if (InterlockedExchange(&g_hall_open_ask, 0) && in) hall_screen_show(1, "a spectator's view differed from the fight: back to the hall");
    if (InterlockedExchange(&g_room_req, 0) > 0) {
        int ver_rr_blocked(void);                           /* (2026-12-06, owner: "el rank room no deberia de poder abrirse si no esta el juego en la ultima actualizacion") */
        if (!in && ver_rr_blocked()) return;
        if (in) hall_screen_show(1, "the Ranked Room button");
        else if (!g_open) {
            g_room_welcome = 0;
            if (!gfx_hall()) { gfx_set_hall(1); printf("menu: custom room: halls turned on for this session\n"); fflush(stdout); }
            g_room_row = 0; g_room_list = 0; g_room_asked_t = 0; room_page_show(1, "the Ranked Room button"); down = 0;
            /* (2026-12-05, owner: "one Custom Room for everyone, always open: Join Custom Room puts you in it at once") lobby 2.4
             * puts every "make" in that room; the page only shows "Joining..." (A tries again, B back) */
            net_hall_op(NET_HALL_MAKE, 0, ""); g_room_asked_t = GetTickCount64(); printf("menu: custom room: joining the Ranked Room%c", 10); fflush(stdout);
        }
    }
    if (in) rr_mark_joined();
    {   /* (2026-12-09) the welcome page: once a session, on the main menu, until this PC has been in the Ranked Room */
        static int welcomed; static ULONGLONG menu_since;
        int ok = !welcomed && !in && !g_open && !g_room_open && !g_hall_open && !g_t_open && !g_rs_open && !osk_active() && !popup_on()
              && match_start_on_main_menu() && !dm_fight_on() && net_online() > 0 && !rr_env_off("SSBU_RR_WELCOME") && !rr_joined_before();
        ULONGLONG now = GetTickCount64();
        if (!ok) menu_since = 0;
        else if (!menu_since) menu_since = now;
        else if (now - menu_since >= 1500) {             /* (the main menu has been up 1.5 s: not in the middle of its own animation) */
            welcomed = 1; g_room_welcome = 1; g_room_row = 0; g_room_list = 0; g_room_asked_t = 0;
            room_page_show(1, "the welcome (first time on this PC)"); down = 0;
        }
    }
    {   /* (2026-12-09) Y alone held for 1 s on the main menu: the Ranked Room (the card at the top left says so) */
        static int y_done;
        if (rr_hint_on(h) && (b & 0xffff) == BIT(B_Y)) {
            ULONGLONG now = GetTickCount64();
            if (!g_rr_y_t0) g_rr_y_t0 = now;
            else if (!y_done && now - g_rr_y_t0 >= 1000) { y_done = 1; g_rr_y_t0 = 0; printf("menu: Y held for 1 s on the main menu: the Ranked Room%c", 10); fflush(stdout); menu_custom_room_open(); }
        } else { g_rr_y_t0 = 0; if (!(b & BIT(B_Y))) y_done = 0; }
    }
    if (!g_room_open) return;
    if (in) { g_room_welcome = 0; room_page_show(0, "entered a room"); return; }   /* (the hall's screen opens by itself: "entered a hall") */
    if (g_open) { g_room_welcome = 0; room_page_show(0, "F1 opened"); return; }
    if (g_room_welcome) {
        if (down & BIT(B_A)) {
            int ver_rr_blocked(void);
            g_room_welcome = 0;
            if (ver_rr_blocked()) { room_page_show(0, "the welcome: this game program is old"); return; }
            if (!gfx_hall()) { gfx_set_hall(1); printf("menu: custom room: halls turned on for this session\n"); fflush(stdout); }
            net_hall_op(NET_HALL_MAKE, 0, ""); g_room_asked_t = GetTickCount64(); printf("menu: the welcome: A, joining the Ranked Room%c", 10); fflush(stdout);
        } else if (down & BIT(B_B)) { g_room_welcome = 0; room_page_show(0, "the welcome: not now"); }
        return;
    }
    LONG done = InterlockedExchange(&g_room_code_done, 0);
    if (done == 1 && strlen(g_room_code) == 5) {
        net_hall_op(NET_HALL_ENTER, 0, g_room_code); g_room_asked_t = GetTickCount64();
        printf("menu: custom room: joining room %s\n", g_room_code); fflush(stdout);
    }
    if (g_room_code_busy) return;
    if (g_room_list) {                                   /* (every room is public) the open rooms, then "Type a code" */
        ULONGLONG now = GetTickCount64();
        if (!g_room_look_t || now - g_room_look_t > 3000) { net_hall_op(NET_HALL_LOOK, 0, ""); g_room_look_t = now; }
        NetHallList l; net_hall_list(&l);
        int rows = l.n + 1;
        if (down & BIT(B_UP)) g_room_list_row = (g_room_list_row + rows - 1) % rows;
        if (down & BIT(B_DOWN)) g_room_list_row = (g_room_list_row + 1) % rows;
        if (g_room_list_row >= rows) g_room_list_row = rows - 1;
        if (down & BIT(B_A)) {
            if (g_room_list_row < l.n) {
                net_hall_op(NET_HALL_ENTER, 0, l.halls[g_room_list_row].code); g_room_asked_t = now;
                printf("menu: custom room: joining room %s (%s's) from the list\n", l.halls[g_room_list_row].code, l.halls[g_room_list_row].owner); fflush(stdout);
            } else { InterlockedExchange(&g_room_code_busy, 1); g_room_code[0] = 0; CloseHandle(CreateThread(NULL, 0, room_code_thread, NULL, 0, NULL)); }
        }
        if (down & BIT(B_B)) { g_room_list = 0; g_room_asked_t = 0; }
        return;
    }
    if (down & BIT(B_A)) { net_hall_op(NET_HALL_MAKE, 0, ""); g_room_asked_t = GetTickCount64(); printf("menu: custom room: joining the Ranked Room again%c", 10); fflush(stdout); }
    if (0) {
        if (g_room_row == 0) { net_hall_op(NET_HALL_MAKE, 0, ""); g_room_asked_t = GetTickCount64(); printf("menu: custom room: a new room asked for\n"); fflush(stdout); }
        else { g_room_list = 1; g_room_list_row = 0; g_room_look_t = 0; g_room_asked_t = 0; printf("menu: custom room: the list of open rooms\n"); fflush(stdout); }
    }
    if (down & BIT(B_B)) room_page_show(0, "B");
}
static void draw_room_page(void) {
    if (!g_room_open) return;
    NetHall h; net_hall_get(&h);
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *f = ImGui::GetFont();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const ImU32 white = IM_COL32(245, 245, 250, 255), dim = IM_COL32(160, 165, 185, 255), amber = IM_COL32(255, 205, 60, 255),
                panel = IM_COL32(30, 28, 62, 240), edge = IM_COL32(110, 96, 200, 255), sel_fill = IM_COL32(120, 70, 215, 255);
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(8, 7, 20, 232));
    for (int i = -6; i < 30; i++) dl->AddLine(ImVec2(W * 0.05f * i, H), ImVec2(W * 0.05f * i + H * 0.55f, 0), IM_COL32(120, 90, 220, 14), H * 0.012f);
    float ts = H * 0.07f;
    const char *title = "RANKED ROOM";
    dl->AddText(f, ts, ImVec2((W - hs_w(f, ts, title)) * 0.5f, H * 0.09f), IM_COL32(210, 160, 255, 255), title);
    const char *sub = "Play online with rollback: everyone plays in one room. Sit at a station or get in line.";
    dl->AddText(f, H * 0.028f, ImVec2((W - hs_w(f, H * 0.028f, sub)) * 0.5f, H * 0.19f), white, sub);
    const float bw = W * 0.5f, bh = H * 0.15f, bx = (W - bw) * 0.5f;
    if (g_room_welcome) {                                /* (2026-12-09) the first time on this PC: what the Ranked Room is, A enters */
        ImFont *g = g_font_game ? g_font_game : f;
        float pw = W * 0.62f, px = (W - pw) * 0.5f, py = H * 0.27f, ph = H * 0.47f, pulse = 0.5f + 0.5f * sinf((float)ImGui::GetTime() * 4.0f);
        dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + ph), panel, H * 0.02f);
        dl->AddRect(ImVec2(px, py), ImVec2(px + pw, py + ph), edge, H * 0.02f, 0, H * 0.004f);
        float y = py + H * 0.03f, fs = H * 0.042f;
        const char *hi = "¡BIENVENIDO! AQUÍ SE JUEGA EN LÍNEA";
        dl->AddText(g, fs, ImVec2((W - hs_w(g, fs, hi)) * 0.5f, y), IM_COL32(120, 240, 150, 255), hi);
        y += fs * 1.6f;
        static const char *const lines[] = {
            "Peleas por ranking contra jugadores de toda Latinoamérica (con rollback).",
            "Torneos, repeticiones y ver peleas en vivo: todo está adentro.",
            "Para volver después: el botón \"Ranked Room\" del menú principal,",
            "o mantén presionado Y un segundo en el menú principal." };
        float ls = H * 0.03f;
        for (int i = 0; i < 4; i++) {
            if (i < 2) dl->AddCircleFilled(ImVec2(px + pw * 0.06f, y + ls * 0.55f), ls * 0.18f, amber);
            dl->AddText(g, ls, ImVec2(px + pw * 0.09f, y), i < 2 ? white : dim, lines[i]);
            y += ls * (i == 1 ? 2.0f : 1.45f);
        }
        const char *en = "Welcome! Online play is here: ranked fights, tournaments, replays. A: enter now.";
        dl->AddText(g, H * 0.022f, ImVec2((W - hs_w(g, H * 0.022f, en)) * 0.5f, py + ph - H * 0.05f), dim, en);
        {   /* the big A button */
            const char *go = "ENTRAR AHORA";
            float gs = H * 0.04f, gw = hs_w(g, gs, go) + H * 0.12f, gh = H * 0.085f, gx = (W - gw) * 0.5f, gy = py + ph + H * 0.04f;
            float grow = H * 0.006f * pulse;
            dl->AddRectFilled(ImVec2(gx - grow, gy - grow), ImVec2(gx + gw + grow, gy + gh + grow), IM_COL32(30, 170, 80, 255), gh * 0.5f);
            dl->AddRect(ImVec2(gx - grow, gy - grow), ImVec2(gx + gw + grow, gy + gh + grow), white, gh * 0.5f, 0, H * 0.004f);
            float x = gx + H * 0.03f; hs_button(dl, g, gs * 0.8f, &x, gy + gh * 0.5f, "A", go);
        }
        float x = px, by = H * 0.93f, bs = H * 0.03f;
        hs_button(dl, f, bs, &x, by, "A", "Entrar / Enter");
        hs_button(dl, f, bs, &x, by, "B", "Ahora no / Not now");
        return;
    }
    if (g_room_list) {
        NetHallList l; net_hall_list(&l);
        char t[160];
        const float lw = W * 0.62f, lx = (W - lw) * 0.5f, rh = H * 0.07f, top = H * 0.27f;
        int rows = l.n + 1, first = g_room_list_row >= 6 ? g_room_list_row - 5 : 0;
        dl->AddText(f, H * 0.034f, ImVec2(lx, top - H * 0.05f), IM_COL32(255, 191, 64, 255), "Open rooms");
        for (int v = 0; v < 7 && first + v < rows; v++) {
            int i = first + v, sel = g_room_list_row == i;
            float y = top + v * (rh + H * 0.01f);
            dl->AddRectFilled(ImVec2(lx, y), ImVec2(lx + lw, y + rh), sel ? sel_fill : panel);
            dl->AddRect(ImVec2(lx, y), ImVec2(lx + lw, y + rh), sel ? white : edge, 0.0f, 0, sel ? H * 0.004f : H * 0.002f);
            float fs = H * 0.03f, ty = y + (rh - fs) * 0.5f;
            if (i < l.n) {
                const NetHallListEntry *e = &l.halls[i];
                snprintf(t, sizeof t, "%s's room", e->owner[0] ? e->owner : "Someone");
                dl->AddText(f, fs, ImVec2(lx + lw * 0.03f, ty), white, t);
                if (!e->playing) snprintf(t, sizeof t, "%s    %d / 100 players", e->code, e->members);
                else snprintf(t, sizeof t, "%s    %d / 100 players    %d playing", e->code, e->members, e->playing);
                dl->AddText(f, H * 0.024f, ImVec2(lx + lw * 0.97f - hs_w(f, H * 0.024f, t), y + (rh - H * 0.024f) * 0.5f), sel ? white : dim, t);
            } else dl->AddText(f, fs, ImVec2(lx + lw * 0.03f, ty), white, "Type a room code...");
        }
        const char *st = "";
        if (g_room_code_busy) st = "Type the code on the keyboard...";
        else if (net_online() <= 0) st = "Online play is off: turn it on in F1 > Online.";
        else if (g_room_asked_t && GetTickCount64() - g_room_asked_t < 8000) st = "Joining...";
        else if (g_room_asked_t) st = "Could not join: the room is gone or full. Choose another one.";
        else if (!l.known) st = "Asking the lobby for the open rooms...";
        else if (!l.n) st = "No open rooms right now: go back and create one.";
        if (st[0]) dl->AddText(f, H * 0.028f, ImVec2((W - hs_w(f, H * 0.028f, st)) * 0.5f, H * 0.84f), amber, st);
        float x = lx, by = H * 0.93f, bs = H * 0.03f;
        hs_button(dl, f, bs, &x, by, "A", "Join");
        hs_button(dl, f, bs, &x, by, "B", "Back");
        return;
    }
    {   /* (2026-12-05, lobby 2.4) one Custom Room for everyone: this page only shows the joining (A again, B back) */
        float y = H * 0.33f;
        dl->AddRectFilled(ImVec2(bx, y), ImVec2(bx + bw, y + bh), sel_fill);
        dl->AddRect(ImVec2(bx, y), ImVec2(bx + bw, y + bh), white, 0.0f, 0, H * 0.005f);
        dl->AddText(f, H * 0.045f, ImVec2(bx + bw * 0.06f, y + bh * 0.16f), white, "Joining the Ranked Room");
        dl->AddText(f, H * 0.026f, ImVec2(bx + bw * 0.06f, y + bh * 0.6f), white, "One room for everyone, up to 100 players.");
    }
    const char *st = "";
    if (g_room_code_busy) st = "Type the code on the keyboard...";
    else if (g_room_asked_t) {
        ULONGLONG el = GetTickCount64() - g_room_asked_t;
        if (net_online() <= 0) st = "Online play is off: turn it on in F1 > Online, then press A.";
        else if (el < 8000) st = "Joining...";
        else st = h.known && h.status == NET_HALL_FULL ? "The Ranked Room is full (100 players): press A to try again." : h.known ? "Could not join: press A to try again." : "No answer from the lobby: check F1 > Online, then press A.";
    }
    if (st[0]) dl->AddText(f, H * 0.03f, ImVec2((W - hs_w(f, H * 0.03f, st)) * 0.5f, H * 0.72f), amber, st);
    float x = bx, by = H * 0.9f, bs = H * 0.03f;
    hs_button(dl, f, bs, &x, by, "A", "Try again");
    hs_button(dl, f, bs, &x, by, "B", "Back");
}
/* (2026-12-08, lobby 3.4) the Ranked Room's chat: the quick messages (right stick) and the on-screen keyboard (T, or the
 * first row of the quick messages); the lobby keeps the lines, filters bad words and lets one message out every 2 s */
static const char *const k_chat_quick[] = {"GG", "\xC2\xA1" "Buena pelea!", "\xC2\xBF" "Otra?", "\xC2\xBF" "Alguien quiere jugar?", "Ya vuelvo",
                                           "Tengo lag", "jajaja", "Me voy, " "\xC2\xA1" "gracias por las peleas!"};
#define CHAT_QUICK ((int)(sizeof k_chat_quick / sizeof k_chat_quick[0]))
#define B_RS_ANY (BIT(B_RS_LEFT) | BIT(B_RS_UP) | BIT(B_RS_RIGHT) | BIT(B_RS_DOWN))
static int g_chat_panel, g_chat_row;                    /* the quick messages are open; the row under the cursor (0: write a message) */
static int g_chat_scroll;                               /* (2026-12-09) the chat's rows hidden under the bottom (0: the newest shown) */
static DWORD WINAPI chat_osk_thread(LPVOID) {             /* the on-screen keyboard blocks: not on the render thread */
    wchar_t out[NET_CHAT_MOST + 8] = L"";
    int r = osk_run(L"Message to the Ranked Room", L"Write your message. Enter (or +): send.   Esc (or - / Z): cancel.", L"", NET_CHAT_MOST, 1, 0, out);
    if (r == 1) {
        char u[512] = "";
        WideCharToMultiByte(CP_UTF8, 0, out, -1, u, sizeof u, NULL, NULL);
        net_hall_chat_say(u);
        printf("menu: hall screen: chat message sent (%d bytes)\n", (int)strlen(u)); fflush(stdout);
    } else if (r < 0) InterlockedExchange(&g_chat_fail, 1);
    InterlockedExchange(&g_chat_osk, 0);
    return 0;
}
static void chat_type_start(void) {
    if (osk_active() || InterlockedCompareExchange(&g_chat_osk, 1, 0)) return;
    HANDLE t = CreateThread(NULL, 0, chat_osk_thread, NULL, 0, NULL);
    if (t) CloseHandle(t); else InterlockedExchange(&g_chat_osk, 0);
    printf("menu: hall screen: writing a chat message%c", 10); fflush(stdout);
}
static void hall_screen_tick(uint64_t b, uint64_t down) {
    NetHall h; net_hall_get(&h);
    room_page_tick(&h, b, down);
    if (g_room_open) return;
    if (g_rs_open || rpl_play_active()) { if (g_hall_open) hall_screen_show(0, "the replays"); return; }      /* (2026-12-05) the Replays screen / a replay: the Ranked Room's screen waits */
    int in = h.known && h.status == NET_HALL_IN, fight = rbg_score_slot() >= 0;
    static int was_in; static uint32_t from_seen; static ULONGLONG minus_t0; static int minus_done;
    int toggle = 0;
    for (LONG t = InterlockedExchange(&g_hall_req, 0); t > 0; t--) toggle ^= 1;
    static int was_wait, was_pilot;
    int wait = in && rbn_hs_waiting(), pilot = in ? nnhid_pilot_on() : 0;
    if (!g_open && !g_hall_open && in && !fight) {
        if (!was_in) hall_screen_show(1, "entered a hall");
        else if (h.from && h.from != from_seen) hall_screen_show(1, "a challenge came");
        else if (wait && !was_wait) hall_screen_show(1, "the game waits for this player's match");
        else if (pilot == 2 && was_pilot != 2) hall_screen_show(1, "the game gets ready by itself");
        else if (was_pilot && !pilot) hall_screen_show(1, "the results are over");      /* (2026-12-05) back to the main menu after a match: the hall's screen over it */
        if (b == BIT(B_MINUS) || b == BIT(B_ZR)) {        /* - (or a GameCube's Z) alone, held for 1 s */
            ULONGLONG now = GetTickCount64();
            if (!minus_t0) minus_t0 = now;
            else if (!minus_done && now - minus_t0 >= 1000) { minus_done = 1; hall_screen_show(1, "- held for 1 s"); down = 0; }
        } else { minus_t0 = 0; minus_done = 0; }
    }
    was_in = in; from_seen = in ? h.from : 0; was_wait = wait; was_pilot = pilot;
    if (toggle) { if (g_hall_open) hall_screen_show(0, "asked"); else if (in && !g_open && !fight) { hall_screen_show(1, "asked"); down = 0; } else if (!in) InterlockedIncrement(&g_tt_toggle); }      /* (2026-12-05: not in the Ranked Room: F3 is the Tournament screen's) */
    if (g_hall_open && (!in || g_open || fight)) hall_screen_show(0, !in ? "not in a hall any more" : fight ? "an online fight began" : "F1 opened");
    if (g_hall_open && in && h.state == NET_HP_MATCHED && h.ready_me == 1 && h.ready_opp == 1 && (!h.sp_known || h.sp_both)) hall_screen_show(0, "both players ready: off to the match");      /* (2026-12-04, owner) */
    {   /* (2026-12-05, a friend's test: "the controller did not work and the room screen did not go away") the screen took the
         * pads while the match loaded (it closed only at the match start, after the countdown): it closes once this game's
         * handshake has agreed and the match is loading */
        static int was_wait_hs;
        if (g_hall_open && in && was_wait_hs && !wait && h.state == NET_HP_PLAYING) hall_screen_show(0, "the match is loading");
        was_wait_hs = wait;
    }
    {   static uint32_t closed_for;                     /* (lobby 2.2) in a station's line: its match starts: off to watch it (once per match) */
        if (g_hall_open && in && h.state == NET_HP_QUEUED && h.sp_watch && closed_for != h.sp_gid) { closed_for = h.sp_gid; hall_screen_show(0, "the station's match starts: off to watch it"); } }
    LONG chat_req = InterlockedExchange(&g_chat_type_req, 0);      /* (2026-12-08) T: write a message */
    if (InterlockedExchange(&g_ct_send, 0)) {           /* (2026-12-09) the line typed in the chat box: Enter */
        char u[512]; ct_text(u, sizeof u);
        if (u[0] && g_hall_open && in) { net_hall_chat_say(u); printf("menu: hall screen: chat message sent (%d bytes, typed in the chat box)\n", (int)strlen(u)); fflush(stdout); }
    }
    if (!g_hall_open) { g_hs_pick_open = 0; g_hs_stage_open = 0; g_hs_ctl_open = 0; g_hs_ask_watch = 0; g_hs_ask_unqueue = 0; g_hs_ask_leave = 0; g_hs_ask_join = 0; g_chat_panel = 0; g_chat_scroll = 0; ct_stop("the room's screen closed"); return; }
    if (InterlockedExchange(&g_chat_fail, 0)) hs_toast("Typing is not possible here: use the quick messages (right stick)", IM_COL32(255, 120, 90, 255));
    if (g_ct_on) {                                       /* typing: the controller's B cancels; nothing else until it ends */
        if (h.from) ct_stop("a challenge came");
        else { if (down & BIT(B_B)) ct_stop("B"); return; }
    }
    if (g_chat_panel) {                                  /* (2026-12-08) the quick messages: their own keys */
        if (h.from) g_chat_panel = 0;
        else {
            const int rows_ = 1 + CHAT_QUICK;
            if (down & BIT(B_UP)) g_chat_row = (g_chat_row + rows_ - 1) % rows_;
            if (down & BIT(B_DOWN)) g_chat_row = (g_chat_row + 1) % rows_;
            if (down & BIT(B_A)) {
                g_chat_panel = 0;
                if (g_chat_row == 0) { if (g_menu_kb) ct_start(); else chat_type_start(); }      /* (the keyboard: in the chat box) */
                else { net_hall_chat_say(k_chat_quick[g_chat_row - 1]); printf("menu: hall screen: quick message %d sent\n", g_chat_row); fflush(stdout); }
            } else if (down & (BIT(B_B) | B_RS_ANY)) g_chat_panel = 0;
            return;
        }
    }
    int can = h.state == NET_HP_FREE || h.state == NET_HP_SEATED;
    if (g_hs_ask_unqueue && !h.from) {                   /* (2026-12-04) the line: A = yes, out of it; B = stay */
        if (h.state != NET_HP_QUEUED) g_hs_ask_unqueue = 0;
        else if (down & BIT(B_A)) { net_hall_op(NET_HALL_UNQUEUE, 0, ""); printf("menu: hall screen: out of the line of station %d (confirmed)\n", g_hs_ask_unqueue); fflush(stdout); g_hs_ask_unqueue = 0; }
        else if (down & (BIT(B_B) | BIT(B_Y))) g_hs_ask_unqueue = 0;
        return;
    }
    if (g_hs_ask_leave && !h.from) {                     /* (2026-12-05, owner: "a warning people accept, so nobody leaves by mistake") A = leave, B = stay */
        if (down & BIT(B_A)) { g_hs_ask_leave = 0; hall_leave_all(h.code); }
        else if (down & (BIT(B_B) | BIT(B_MINUS) | BIT(B_ZR))) g_hs_ask_leave = 0;
        return;
    }
    if (g_hs_ask_watch && !h.from) {                     /* (2026-12-04) the question: A watch the match on now, X the next one, B neither */
        int n_ = g_hs_ask_watch;
        if (down & BIT(B_A)) { net_hall_op(NET_HALL_QUEUE, (uint32_t)n_, ""); net_hall_watch_now(); g_hs_ask_watch = 0; printf("menu: hall screen: in line at station %d, watching the match on now\n", n_); fflush(stdout); }
        else if (down & BIT(B_X)) { net_hall_op(NET_HALL_QUEUE, (uint32_t)n_, ""); g_hs_ask_watch = 0; printf("menu: hall screen: in line at station %d, watching the next match\n", n_); fflush(stdout); }
        else if (down & BIT(B_B)) g_hs_ask_watch = 0;
        return;
    }
    if (g_hs_ask_join && !h.from) {                      /* (lobby 3.0) A = in line to play, X = only watch, B = neither */
        int n_ = g_hs_ask_join, nl = 0, nw = 0;
        const NetHallStation *js = hall_slot(&h, n_);
        hall_line_counts(js, &nl, &nw);
        if (!js || !js->p2 || (h.state != NET_HP_FREE && h.state != NET_HP_SEATED && h.state != NET_HP_QUEUED)) g_hs_ask_join = 0;      /* (the station changed: a seat is free, or it is gone) */
        else if (down & BIT(B_A)) {
            if (nl < NET_HALL_LINE_MOST) { net_hall_op(NET_HALL_QUEUE, (uint32_t)n_, ""); if (js->playing) net_hall_watch_now(); g_hs_ask_join = 0; printf("menu: hall screen: in line at station %d (to play)%s\n", n_, js->playing ? ", joining the match on (x4 from its start)" : ""); fflush(stdout); }
            else { hs_toast("The line is full: press X to watch, or choose another station", IM_COL32(255, 120, 90, 255)); printf("menu: hall screen: station %d's line is full\n", n_); fflush(stdout); }
        } else if (down & BIT(B_X)) {
            if (nw < hall_watch_most(js)) { net_hall_op(NET_HALL_QUEUE, (uint32_t)n_ | NET_HALL_AS_WATCHER | NET_HALL_MANY_WATCHERS, ""); if (js->playing && !hall_me_in_line(&h, js)) net_hall_watch_now(); g_hs_ask_join = 0; printf("menu: hall screen: watching station %d%s\n", n_, js->playing ? ", joining the match on (x4 from its start)" : ""); fflush(stdout); }
            else { hs_toast("No room to watch this station: choose another one", IM_COL32(255, 120, 90, 255)); printf("menu: hall screen: station %d has no room to watch\n", n_); fflush(stdout); }
        } else if (down & (BIT(B_B) | BIT(B_Y))) g_hs_ask_join = 0;
        return;
    }
    if (g_hs_ctl_open && !h.from) {                      /* the controls list: its own keys (row 0: the default controls) */
        int rows_ = g_hs_ctl_n + 1;
        if (down & BIT(B_UP)) g_hs_ctl_at = (g_hs_ctl_at + rows_ - 1) % rows_;
        if (down & BIT(B_DOWN)) g_hs_ctl_at = (g_hs_ctl_at + 1) % rows_;
        if (down & BIT(B_A)) {
            const char *fighter = net_hall_pick();
            if (g_hs_ctl_at == 0) { net_hall_ctl_set(-1, ""); if (fighter[0]) hall_ctl_save(fighter, ""); }
            else { net_hall_ctl_set(g_hs_ctl_idx[g_hs_ctl_at - 1], g_hs_ctl_names[g_hs_ctl_at - 1]); if (fighter[0]) hall_ctl_save(fighter, g_hs_ctl_names[g_hs_ctl_at - 1]); }
            printf("menu: hall screen: controls %s for %s\n", g_hs_ctl_at ? g_hs_ctl_names[g_hs_ctl_at - 1] : "(default)", fighter); fflush(stdout);
            g_hs_ctl_open = 0;
            if (g_hs_ctl_then_stage) { g_hs_ctl_then_stage = 0; if (!net_hall_stage()[0]) hall_stage_list(); }
        }
        else if (down & (BIT(B_B) | BIT(B_L))) { g_hs_ctl_open = 0; if (g_hs_ctl_then_stage) { g_hs_ctl_then_stage = 0; if (!net_hall_stage()[0]) hall_stage_list(); } }
        return;
    }
    if (g_hs_stage_open && !h.from) {                    /* the stage list: its own keys */
        if (down & BIT(B_LEFT)) g_hs_stage_at = (g_hs_stage_at + HALL_STAGES - 1) % HALL_STAGES;      /* (2026-12-04) a grid of 3 */
        if (down & BIT(B_RIGHT)) g_hs_stage_at = (g_hs_stage_at + 1) % HALL_STAGES;
        if (down & BIT(B_UP)) g_hs_stage_at = (g_hs_stage_at + HALL_STAGES - HALL_STAGE_COLS) % HALL_STAGES;
        if (down & BIT(B_DOWN)) g_hs_stage_at = (g_hs_stage_at + HALL_STAGE_COLS) % HALL_STAGES;
        if (down & BIT(B_A)) { net_hall_stage_set(k_hall_stages[g_hs_stage_at].id); printf("menu: hall screen: stage %s\n", k_hall_stages[g_hs_stage_at].id); fflush(stdout); g_hs_stage_open = 0; }
        else if (down & (BIT(B_B) | BIT(B_R))) g_hs_stage_open = 0;
        return;
    }
    if (g_hs_pick_open && !h.from) {                     /* the fighter list: its own keys */
        int rows_ = (HALL_FIGHTERS + HALL_PICK_COLS - 1) / HALL_PICK_COLS, r = g_hs_pick_at / HALL_PICK_COLS, c = g_hs_pick_at % HALL_PICK_COLS;
        if (down & BIT(B_LEFT)) c = (c + HALL_PICK_COLS - 1) % HALL_PICK_COLS;
        if (down & BIT(B_RIGHT)) c = (c + 1) % HALL_PICK_COLS;
        if (down & BIT(B_UP)) r = (r + rows_ - 1) % rows_;
        if (down & BIT(B_DOWN)) r = (r + 1) % rows_;
        g_hs_pick_at = r * HALL_PICK_COLS + c;
        if (g_hs_pick_at >= HALL_FIGHTERS) g_hs_pick_at = HALL_FIGHTERS - 1;
        if (down & (BIT(B_L) | BIT(B_R))) {             /* (2026-12-05, owner) L / R: the fighter's colour */
            int pc = net_pick_colour(); if (pc < 0) pc = 0;
            net_pick_colour_set((pc + ((down & BIT(B_R)) ? 1 : 7)) & 7); printf("menu: hall screen: colour %d\n", net_pick_colour() + 1); fflush(stdout);
        }
        if (down & BIT(B_A)) { net_hall_pick_set(k_hall_fighters[g_hs_pick_at].id); printf("menu: hall screen: fighter %s\n", k_hall_fighters[g_hs_pick_at].id); fflush(stdout); g_hs_pick_open = 0;
                               hall_ctl_for_fighter(k_hall_fighters[g_hs_pick_at].id);      /* (its remembered controls, else the list) */
                               if (g_hs_ctl_open) g_hs_ctl_then_stage = 1; else if (!net_hall_stage()[0]) hall_stage_list(); }      /* (the first time: the stage next) */
        else if (down & (BIT(B_B) | BIT(B_X))) g_hs_pick_open = 0;
        return;
    }
    if (!h.from && chat_req) { ct_start(); return; }      /* (2026-12-09: in the chat box itself) */      /* (2026-12-08) the chat: T writes, the right stick opens the quick messages */
    if (!h.from && (down & (BIT(B_RS_UP) | BIT(B_RS_DOWN)))) { g_chat_scroll += (down & BIT(B_RS_UP)) ? 3 : -3; if (g_chat_scroll < 0) g_chat_scroll = 0; return; }      /* (2026-12-09, owner: "the chat cannot be scrolled") up: older lines */
    if (!h.from && (down & (BIT(B_RS_LEFT) | BIT(B_RS_RIGHT)))) { g_chat_panel = 1; g_chat_row = 1; return; }
    if (h.from) {                                        /* a challenge to answer: nothing else until it is */
        if (down & BIT(B_A)) { net_hall_op(NET_HALL_ACCEPT, h.from, ""); printf("menu: hall screen: challenge of %s accepted\n", h.from_name); fflush(stdout); }
        else if (down & BIT(B_B)) { net_hall_op(NET_HALL_DECLINE, h.from, ""); printf("menu: hall screen: challenge of %s declined\n", h.from_name); fflush(stdout); }
        return;
    }
    if (!net_hall_pick()[0] && (down & (BIT(B_A) | BIT(B_PLUS)))) { g_hs_pick_open = 1; printf("menu: hall screen: no fighter chosen yet: the list first%c", 10); fflush(stdout); return; }      /* (2026-11-22) the game's own character select is not seen any more: the fighter is chosen here, before anything else */
    if (!net_hall_stage()[0] && (down & (BIT(B_A) | BIT(B_PLUS)))) { hall_stage_list(); printf("menu: hall screen: no stage chosen yet: the list first%c", 10); fflush(stdout); return; }
    if (h.state == NET_HP_MATCHED && !net_hall_ready()) {      /* (2026-11-22) after a match: the rematch, or up from the station */
        if (down & BIT(B_A)) { net_hall_ready_set(1); printf("menu: hall screen: rematch against %s\n", h.opp_name); fflush(stdout); down &= ~BIT(B_A); }
    }
    if ((down & BIT(B_PLUS)) && h.ready_me >= 0) {      /* (2026-12-04, lobby 2.1) + = ready / not ready: the match starts when both players of the station are */
        if (h.state == NET_HP_SEATED || h.state == NET_HP_MATCHED) {
            if (h.ready_me != 1) net_hall_ready_set(1);      /* (2026-12-05) + is the rematch's word too (net_relay.c hall_word) */
            net_hall_op(h.ready_me == 1 ? NET_HALL_NOT_READY : NET_HALL_READY, 0, "");
            printf("menu: hall screen: %s\n", h.ready_me == 1 ? "not ready" : "ready"); fflush(stdout);
        }
    } else if ((down & BIT(B_PLUS)) && !rbn_hs_waiting() && !pilot && h.state != NET_HP_PLAYING) { net_hall_get_ready(); printf("menu: hall screen: get ready asked\n"); fflush(stdout); }
    int rows[2] = {hall_slot_count(&h), h.nmembers};
    if (down & (BIT(B_LEFT) | BIT(B_RIGHT))) g_hs_col = !g_hs_col;
    if (!rows[g_hs_col]) g_hs_col = 0;
    if (down & BIT(B_UP)) g_hs_row[g_hs_col] = (g_hs_row[g_hs_col] + rows[g_hs_col] - 1) % rows[g_hs_col];
    if (down & BIT(B_DOWN)) g_hs_row[g_hs_col] = (g_hs_row[g_hs_col] + 1) % rows[g_hs_col];
    for (int c = 0; c < 2; c++) if (g_hs_row[c] >= rows[c]) g_hs_row[c] = rows[c] ? rows[c] - 1 : 0;
    if (down & BIT(B_A)) {
        if (g_hs_col == 0) {
            int number = g_hs_row[0] + 1;
            const NetHallStation *st = hall_slot(&h, number);
            int mine = st && (st->p1 == h.me || st->p2 == h.me);
            int inline_ = hall_me_in_line(&h, st);
            if (!mine && can && !(st && st->p2)) { net_hall_op(NET_HALL_SIT, (uint32_t)number, ""); printf("menu: hall screen: sit at station %d\n", number); fflush(stdout); }
            else if (!mine && st && st->p2 && inline_ && st->wa_known && hall_watcher(&h, h.me)) g_hs_ask_join = number;      /* (lobby 3.0) a watcher: to the line to play, or stop (Y) */
            else if (!mine && st && st->p2 && inline_) g_hs_ask_unqueue = number;      /* (asked first) */
            else if (!mine && st && st->p2 && h.sp_known && st->wa_known) g_hs_ask_join = number;      /* (lobby 3.0) the question: play or only watch (a full line says so there) */
            else if (!mine && st && st->p2 && h.sp_known && st->nq < 6 && st->playing && getenv("SSBU_HALL_LATE_WATCH") && getenv("SSBU_HALL_LATE_WATCH")[0] == '1') g_hs_ask_watch = number;      /* (a match on: the question; OFF for now, owner 2026-12-04: the late view desynced) */
            else if (!mine && st && st->p2 && h.sp_known && st->nq < 6) { net_hall_op(NET_HALL_QUEUE, (uint32_t)number, ""); printf("menu: hall screen: in line at station %d\n", number); fflush(stdout); }
        } else if (g_hs_row[1] < h.nmembers) {
            const NetHallMember *m = &h.members[g_hs_row[1]];
            int free_ = m->state == NET_HP_FREE || m->state == NET_HP_SEATED;
            if (m->ip != h.me && h.to == m->ip) net_hall_op(NET_HALL_CANCEL, 0, "");      /* (A again on the challenged player: taken back) */
            else if (m->ip != h.me && can && free_) { net_hall_op(NET_HALL_CHALLENGE, m->ip, ""); printf("menu: hall screen: %s challenged\n", m->name); fflush(stdout); }
        }
    }
    if ((down & BIT(B_Y)) && h.state == NET_HP_FREE) { hall_screen_show(0, "the Replays screen"); rs_show(1, "Y in the Ranked Room"); return; }      /* (2026-12-05, owner: a Replays button in the Ranked Room) */
    if ((down & BIT(B_Y)) && h.state == NET_HP_QUEUED) g_hs_ask_unqueue = h.sp_station ? h.sp_station : 1;      /* (asked first) */
    else if ((down & BIT(B_Y)) && h.state != NET_HP_FREE) { net_hall_op(NET_HALL_STAND, 0, ""); printf("menu: hall screen: stood up\n"); fflush(stdout); }
    if (down & BIT(B_R)) hall_stage_list();              /* the stage list, at the stage chosen now */
    if (down & BIT(B_L)) hall_ctl_list();                /* the controls list */
    if (down & BIT(B_X)) {                               /* the fighter list, at the fighter chosen now */
        const char *id = net_hall_pick();
        g_hs_pick_open = 1;
        for (int i = 0; id[0] && i < HALL_FIGHTERS; i++) if (!strcmp(k_hall_fighters[i].id, id)) g_hs_pick_at = i;
    }
    if (down & (BIT(B_MINUS) | BIT(B_ZR))) g_hs_ask_leave = 1;      /* (2026-12-04, owner: a GameCube controller has no -: its Z (= ZR) too; 2026-12-05: asked first) */
    if (down & BIT(B_B)) {                               /* (2026-12-05, owner: "B takes you out of the battle and makes you free") */
        if (h.state == NET_HP_FREE) g_hs_ask_leave = 1;  /* (free already: B asks to leave the room) */
        else if (h.state != NET_HP_QUEUED && h.ready_me == 1) {      /* (2026-12-05, owner: "B by one who is about to play cancels the start") ready: B takes the + back, the match does not start (for both) */
            net_hall_op(NET_HALL_NOT_READY, 0, "");
            printf("menu: hall screen: B: the start cancelled (not ready)%c", 10); fflush(stdout);
        } else {                                         /* (the game keeps waiting in the hall: no CPU match, no main menu) */
            net_hall_op(h.state == NET_HP_QUEUED ? NET_HALL_UNQUEUE : NET_HALL_STAND, 0, "");
            printf("menu: hall screen: B: %s, free now%c", h.state == NET_HP_QUEUED ? "out of the line" : "stood up", 10); fflush(stdout);
        }
    }
}
static float hs_w(ImFont *f, float size, const char *t) { return f->CalcTextSizeA(size, FLT_MAX, 0.0f, t).x; }
static void hs_fit(char *out, size_t n, ImFont *f, float size, float width, const char *t) {      /* the text, cut with ".." to fit the width */
    snprintf(out, n, "%s", t);
    size_t len = strlen(out);
    while (len > 1 && hs_w(f, size, out) > width) {
        len--;
        while (len > 1 && ((unsigned char)out[len] & 0xc0) == 0x80) len--;      /* (between UTF-8 characters) */
        snprintf(out + len, n - len, "..");
    }
}
/* (2026-12-08) a hint's button as the keyboard's key when the keyboard was used last ("A" -> "Z", "L/R" -> "Q/E"); the
 * directions (Up, Left/Right ...) stay: they are the arrows */
static const char *hs_kb_label(const char *key) {
    static char out[40];
    static const struct { const char *pad; int bit; } k_map[] = {
        {"A", B_A}, {"B", B_B}, {"X", B_X}, {"Y", B_Y}, {"L", B_L}, {"R", B_R}, {"ZL", B_ZL}, {"ZR", B_ZR}, {"+", B_PLUS}, {"-", B_MINUS}};
    if (!g_menu_kb || !key) return key;
    out[0] = 0;
    for (const char *p = key; *p; ) {                         /* each part of "L/R" */
        const char *slash = strchr(p, '/');
        size_t n = slash ? (size_t)(slash - p) : strlen(p);
        char part[8];
        if (n == 0 || n >= sizeof part) return key;
        memcpy(part, p, n); part[n] = 0;
        p += n + (slash ? 1 : 0);
        const char *name = NULL;
        for (size_t i = 0; i < sizeof k_map / sizeof k_map[0]; i++) if (!strcmp(part, k_map[i].pad)) { name = nnhid_kb_key_name(k_map[i].bit); if (!name) return key; }
        if (!name) return key;                                /* not a button (a direction): as it is */
        if (strlen(out) + strlen(name) + 2 >= sizeof out) return key;
        if (out[0]) strcat(out, "/");
        strcat(out, name);
    }
    return out[0] ? out : key;
}
static void hs_button(ImDrawList *dl, ImFont *f, float size, float *x, float y, const char *key, const char *what) {
    key = hs_kb_label(key);
    float r = size * 0.74f, kw = hs_w(f, size * 0.9f, key);
    float bw = kw + r > 2 * r ? kw + r : 2 * r;
    dl->AddRectFilled(ImVec2(*x + size * 0.08f, y - r + size * 0.1f), ImVec2(*x + bw + size * 0.08f, y + r + size * 0.1f), IM_COL32(0, 0, 0, 120), r);
    dl->AddRectFilled(ImVec2(*x, y - r), ImVec2(*x + bw, y + r), IM_COL32(245, 245, 250, 255), r);
    dl->AddRect(ImVec2(*x, y - r), ImVec2(*x + bw, y + r), IM_COL32(150, 155, 175, 255), r, 0, size * 0.06f);
    dl->AddText(f, size * 0.9f, ImVec2(*x + (bw - kw) * 0.5f, y - size * 0.47f), IM_COL32(20, 20, 30, 255), key);
    *x += bw + size * 0.4f;
    dl->AddText(f, size, ImVec2(*x + size * 0.05f, y - size * 0.47f), IM_COL32(0, 0, 0, 150), what);
    dl->AddText(f, size, ImVec2(*x, y - size * 0.52f), IM_COL32(235, 238, 248, 255), what);
    *x += hs_w(f, size, what) + size * 1.6f;
}
/* (2026-12-04, owner: "animations, so it is user friendly: when someone pressed start, while it loads...") the hall
 * screen's moving parts: a spinner, a pill that pops in, a pulse, and short banners at the top for what just happened */
static float hs_pulse(float speed) { return 0.5f + 0.5f * sinf((float)ImGui::GetTime() * speed); }
static ImU32 hs_alpha(ImU32 c, float a) { if (a < 0) a = 0; if (a > 1) a = 1; return (c & 0x00ffffffu) | ((ImU32)(((c >> 24) & 255) * a) << 24); }
static void hs_spinner(ImDrawList *dl, ImVec2 c, float r, ImU32 col) {
    float t = (float)ImGui::GetTime() * 8.0f;
    for (int i = 0; i < 8; i++) {
        float a = i * 6.2831853f / 8, k = fmodf(t - i + 64.0f, 8.0f) / 8.0f;
        dl->AddCircleFilled(ImVec2(c.x + cosf(a) * r, c.y + sinf(a) * r), r * 0.22f, hs_alpha(col, 1.0f - k * 0.85f));
    }
}
static float hs_pill(ImDrawList *dl, ImFont *f, float size, float x, float y, const char *text, ImU32 fill, ImU32 ink, float pop) {      /* centred on x; pop 0..1 grows it in */
    float s = size * (pop < 1 ? 0.6f + 0.4f * pop + 0.15f * sinf(pop * 3.14159f) : 1.0f);
    float w = hs_w(f, s, text) + s * 1.2f, hgt = s * 1.35f;
    dl->AddRectFilled(ImVec2(x - w * 0.5f, y - hgt * 0.5f), ImVec2(x + w * 0.5f, y + hgt * 0.5f), fill, hgt * 0.5f);
    dl->AddText(f, s, ImVec2(x - hs_w(f, s, text) * 0.5f, y - s * 0.5f), ink, text);
    return w;
}
static char g_hs_toast[96]; static ImU32 g_hs_toast_col; static double g_hs_toast_t = -100;
static void hs_toast(const char *text, ImU32 col) { snprintf(g_hs_toast, sizeof g_hs_toast, "%s", text); g_hs_toast_col = col; g_hs_toast_t = ImGui::GetTime(); }
static void hs_toast_draw(ImDrawList *dl, ImFont *f, float W, float H) {
    double age = ImGui::GetTime() - g_hs_toast_t;
    if (age < 0 || age > 3.0) return;
    float in = (float)(age < 0.25 ? age / 0.25 : 1.0), out = (float)(age > 2.5 ? (3.0 - age) / 0.5 : 1.0), a = in < out ? in : out;
    float s = H * 0.034f, w = hs_w(f, s, g_hs_toast) + s * 2.0f, y = H * 0.012f - (1 - in) * H * 0.06f;
    ImVec2 p0((W - w) * 0.5f, y), p1((W + w) * 0.5f, y + s * 1.8f);
    dl->AddRectFilled(p0, p1, hs_alpha(IM_COL32(16, 14, 36, 245), a), s * 0.5f);
    dl->AddRect(p0, p1, hs_alpha(g_hs_toast_col, a), s * 0.5f, 0, H * 0.004f);
    dl->AddText(f, s, ImVec2(p0.x + s, y + s * 0.4f), hs_alpha(g_hs_toast_col, a), g_hs_toast);
}
static void hs_events(const NetHall *h) {               /* banners for what changed since the last frame */
    static int was_known, st0, rm0, ro0, both0, q0, seat0; static uint32_t opp0; static double last;
    if (ImGui::GetTime() - last > 0.5) was_known = 0;    /* (the screen was closed: no banners for what changed meanwhile) */
    last = ImGui::GetTime();
    int both = h->ready_me == 1 && h->ready_opp == 1 && h->state == NET_HP_MATCHED;
    if (was_known) {
        char t[96];
        if (h->state == NET_HP_MATCHED && h->opp && (st0 != NET_HP_MATCHED || opp0 != h->opp)) { snprintf(t, sizeof t, "Your rival: %s!", h->opp_name); hs_toast(t, IM_COL32(255, 191, 64, 255)); }
        else if (both && !both0) hs_toast("Both ready: the match is starting!", IM_COL32(96, 220, 120, 255));
        else if (h->ready_opp == 1 && ro0 != 1 && h->state == NET_HP_MATCHED) { snprintf(t, sizeof t, "%s is READY!", h->opp_name); hs_toast(t, IM_COL32(96, 220, 120, 255)); }
        else if (h->ready_me == 1 && rm0 != 1) hs_toast("You are READY!", IM_COL32(96, 220, 120, 255));
        else if (h->state == NET_HP_QUEUED && st0 != NET_HP_QUEUED && st0 == NET_HP_PLAYING) hs_toast("To the back of the line: you watch the next match", IM_COL32(70, 170, 255, 255));
        else if (h->state == NET_HP_QUEUED && st0 != NET_HP_QUEUED) hs_toast(hall_watcher(h, h->me) ? "You are watching!" : "You are in line!", IM_COL32(70, 170, 255, 255));
        else if (h->state == NET_HP_QUEUED && !hall_watcher(h, h->me) && h->sp_seat >= 2 && seat0 > h->sp_seat && seat0 != 255) { snprintf(t, sizeof t, "You moved up: place %d in line", hall_line_place(h)); hs_toast(t, IM_COL32(70, 170, 255, 255)); }
        else if ((h->state == NET_HP_SEATED || h->state == NET_HP_MATCHED) && st0 == NET_HP_QUEUED) hs_toast("Your turn: you fight next!", IM_COL32(255, 191, 64, 255));
        else if (h->state == NET_HP_SEATED && st0 == NET_HP_FREE) hs_toast("Seated: waiting for a rival", IM_COL32(70, 170, 255, 255));
        else {
            int left_ = 0; for (int i = 0; i < h->nstations; i++) if (h->stations[i].number == h->station) left_ = h->stations[i].left;
            static int had; if (left_ > 0 && !had && h->ready_me == 0) hs_toast("Everyone is back: press + to start!", IM_COL32(255, 191, 64, 255));
            had = left_ > 0;
        }
    }
    was_known = 1; st0 = h->state; rm0 = h->ready_me; ro0 = h->ready_opp; both0 = both; opp0 = h->opp; seat0 = h->sp_seat; (void)q0;
}
/* (2026-12-04, owner: "make it look like Nintendo's") the Smash look: slanted panels (parallelograms: the top edge pushed
 * right by k), gradients, the fighters' portraits and the stages' pictures from the game's own files (hall_art.c), the
 * game's menu font (game_font_try). Only drawing: the hall's logic is in hall_screen_tick. */
static void hs_quad(ImDrawList *dl, const ImVec2 q[4], ImU32 c_top, ImU32 c_bot) {      /* q: top-left, top-right, bottom-right, bottom-left */
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    dl->PrimReserve(6, 4);
    ImDrawIdx i0 = (ImDrawIdx)dl->_VtxCurrentIdx;
    dl->PrimWriteIdx(i0); dl->PrimWriteIdx((ImDrawIdx)(i0 + 1)); dl->PrimWriteIdx((ImDrawIdx)(i0 + 2));
    dl->PrimWriteIdx(i0); dl->PrimWriteIdx((ImDrawIdx)(i0 + 2)); dl->PrimWriteIdx((ImDrawIdx)(i0 + 3));
    dl->PrimWriteVtx(q[0], uv, c_top); dl->PrimWriteVtx(q[1], uv, c_top); dl->PrimWriteVtx(q[2], uv, c_bot); dl->PrimWriteVtx(q[3], uv, c_bot);
}
static void hs_slant_q(ImVec2 q[4], ImVec2 a, ImVec2 b, float k) {
    q[0] = ImVec2(a.x + k, a.y); q[1] = ImVec2(b.x, a.y); q[2] = ImVec2(b.x - k, b.y); q[3] = ImVec2(a.x, b.y);
}
static void hs_slant(ImDrawList *dl, ImVec2 a, ImVec2 b, float k, ImU32 c_top, ImU32 c_bot) { ImVec2 q[4]; hs_slant_q(q, a, b, k); hs_quad(dl, q, c_top, c_bot); }
static void hs_slant_edge(ImDrawList *dl, ImVec2 a, ImVec2 b, float k, ImU32 col, float th) { ImVec2 q[4]; hs_slant_q(q, a, b, k); dl->AddPolyline(q, 4, col, ImDrawFlags_Closed, th); }
/* a picture in the parallelogram a..b (k as above), cropped to fill it (keeps its proportions; cut at the sides, or at the
 * bottom: faces are at the top). Returns 0 when the picture is not loaded yet. */
static int hs_slant_image(ImDrawList *dl, int kind, const char *id, ImVec2 a, ImVec2 b, float k, ImU32 tint, float zoom = 1.0f) {
    int iw = 0, ih = 0, tex = hall_art(kind, id, &iw, &ih);
    if (!tex || iw <= 0 || ih <= 0) return 0;
    float bw = b.x - a.x, bh = b.y - a.y, ia = (float)iw / ih, ba = bw / bh, u0 = 0, u1 = 1, v0 = 0, v1 = 1;
    if (ia > ba) { float uw = ba / ia; u0 = (1 - uw) * 0.5f; u1 = u0 + uw; } else { float vh = ia / ba; v0 = 0; v1 = vh; }
    if (zoom > 1.0f) { float cu = (u0 + u1) * 0.5f, hu = (u1 - u0) * 0.5f / zoom, hv = (v1 - v0) / zoom; u0 = cu - hu; u1 = cu + hu; v1 = v0 + hv; }
    ImVec2 q[4]; hs_slant_q(q, a, b, k);
    ImVec2 uv[4];
    for (int i = 0; i < 4; i++) uv[i] = ImVec2(u0 + (q[i].x - a.x) / bw * (u1 - u0), v0 + (q[i].y - a.y) / bh * (v1 - v0));
    dl->AddImageQuad((ImTextureID)(intptr_t)tex, q[0], q[1], q[2], q[3], uv[0], uv[1], uv[2], uv[3], tint);
    return 1;
}
/* (2026-12-08, owner: "put this logo in the Ranked Rooms where it is seen, in the tournament and in the tournament's
 * announcement") the owner's logo (media/sotosmash_logo.rgba beside the exe): its top-left corner at p, h tall; returns its
 * width (0: not there, or not loaded yet). SSBU_LOGO=0: never. */
static float hs_logo(ImDrawList *dl, ImVec2 p, float h, float alpha) {
    static int off = -1;
    if (off < 0) { const char *e = getenv("SSBU_LOGO"); off = e && e[0] == '0'; }
    int iw = 0, ih = 0, tex = off ? 0 : hall_art(ART_OURS, "sotosmash_logo", &iw, &ih);
    if (!tex || iw <= 0 || ih <= 0) return 0;
    float w = h * iw / ih;
    dl->AddImage((ImTextureID)(intptr_t)tex, p, ImVec2(p.x + w, p.y + h), ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, (int)(255 * (alpha < 0 ? 0 : alpha > 1 ? 1 : alpha))));
    return w;
}
static float hs_logo_w(float h) {                       /* the logo's width at that height (its picture's proportions) */
    int iw = 0, ih = 0; return hall_art(ART_OURS, "sotosmash_logo", &iw, &ih) && ih > 0 ? h * iw / ih : 0;
}
static void hs_text(ImDrawList *dl, ImFont *f, float size, ImVec2 p, ImU32 col, const char *t, float shadow = 0.06f) {     /* with a soft drop shadow */
    if (shadow > 0) dl->AddText(f, size, ImVec2(p.x + size * shadow, p.y + size * shadow), IM_COL32(0, 0, 0, (int)(((col >> 24) & 255) * 0.7f)), t);
    dl->AddText(f, size, p, col, t);
}
static void hs_text_outline(ImDrawList *dl, ImFont *f, float size, ImVec2 p, ImU32 col, ImU32 ring, const char *t) {      /* Smash's thick-rimmed titles */
    float o = size * 0.045f;
    for (int i = 0; i < 8; i++) { float a = i * 0.7853982f; dl->AddText(f, size, ImVec2(p.x + cosf(a) * o, p.y + sinf(a) * o), ring, t); }
    dl->AddText(f, size, ImVec2(p.x + o * 1.6f, p.y + o * 1.6f), IM_COL32(0, 0, 0, 140), t);
    for (int i = 0; i < 8; i++) { float a = i * 0.7853982f; dl->AddText(f, size, ImVec2(p.x + cosf(a) * o, p.y + sinf(a) * o), ring, t); }
    dl->AddText(f, size, p, col, t);
}
static ImU32 hs_mix(ImU32 a, ImU32 b, float k) {
    int r = (int)(((a >> 0) & 255) * (1 - k) + ((b >> 0) & 255) * k), g = (int)(((a >> 8) & 255) * (1 - k) + ((b >> 8) & 255) * k);
    int bl = (int)(((a >> 16) & 255) * (1 - k) + ((b >> 16) & 255) * k), al = (int)(((a >> 24) & 255) * (1 - k) + ((b >> 24) & 255) * k);
    return IM_COL32(r, g, bl, al);
}
/* the moving background of the hall's pages: deep blue to black, slow diagonal light beams, a faint grid of dots */
static void hs_background(ImDrawList *dl, float W, float H) {
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, H), IM_COL32(22, 28, 78, 246), IM_COL32(12, 14, 44, 246), IM_COL32(3, 3, 10, 250), IM_COL32(8, 10, 30, 250));
    float t = (float)ImGui::GetTime();
    for (int i = 0; i < 5; i++) {
        float x = fmodf(t * W * 0.012f + i * W * 0.37f, W * 1.9f) - W * 0.45f, w = W * (0.05f + 0.03f * (i % 3));
        hs_slant(dl, ImVec2(x, 0), ImVec2(x + w + H * 0.7f, H), H * 0.7f, IM_COL32(90, 130, 255, 0), IM_COL32(90, 130, 255, 16));
    }
    float step = H * 0.045f, r = H * 0.0018f;
    for (float y = step * 0.5f; y < H; y += step)
        for (float x = step * 0.5f + fmodf(t * H * 0.004f, step); x < W; x += step) dl->AddCircleFilled(ImVec2(x, y), r, IM_COL32(140, 160, 255, 18), 4);
}

static void draw_hall_screen(void) {
    if (!g_hall_open) return;
    if (g_chat_osk && osk_active()) return;              /* (2026-12-09) the on-screen keyboard is drawn under it: it shows alone */
    NetHall h; net_hall_get(&h);
    if (!(h.known && h.status == NET_HALL_IN)) return;
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *f = g_font_game ? g_font_game : ImGui::GetFont(), *F = g_font_game_big ? g_font_game_big : f;      /* (2026-12-04) the game's font */
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const ImU32 white = IM_COL32(245, 245, 250, 255), dim = IM_COL32(160, 165, 185, 255), gold = IM_COL32(255, 191, 64, 255), green = IM_COL32(96, 220, 120, 255),
                panel = IM_COL32(30, 28, 62, 240), seat = IM_COL32(52, 46, 110, 255), seat_on = IM_COL32(18, 18, 28, 255), edge = IM_COL32(110, 96, 200, 255),
                sel_fill = IM_COL32(120, 70, 215, 255), amber = IM_COL32(255, 205, 60, 255);
    static const ImU32 accent[4] = {IM_COL32(240, 80, 80, 255), IM_COL32(240, 80, 80, 255), IM_COL32(70, 170, 255, 255), IM_COL32(150, 150, 165, 255)};
    hs_background(dl, W, H);
    hs_events(&h);
    char t[160], cut[160];
    /* the header: a dark band, the red title tab (Smash's), the room's code and counts on the right */
    {   const float hy0 = H * 0.022f, hy1 = H * 0.118f, k = (hy1 - hy0) * 0.45f;
        dl->AddRectFilledMultiColor(ImVec2(0, hy0), ImVec2(W, hy1), IM_COL32(0, 0, 0, 170), IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 170));
        hs_slant(dl, ImVec2(-k, hy0), ImVec2(W * 0.40f, hy1), k, IM_COL32(236, 54, 62, 255), IM_COL32(150, 16, 30, 255));
        hs_slant(dl, ImVec2(W * 0.40f - k * 0.2f, hy0), ImVec2(W * 0.415f, hy1), k, IM_COL32(255, 200, 70, 255), IM_COL32(230, 140, 20, 255));
        dl->AddLine(ImVec2(0, hy1), ImVec2(W, hy1), IM_COL32(255, 255, 255, 40), H * 0.002f);
        float ts = H * 0.062f;
        hs_text_outline(dl, F, ts, ImVec2(W * 0.035f, (hy0 + hy1 - ts) * 0.5f), white, IM_COL32(110, 0, 10, 255), "RANKED ROOM");
        int fights = 0; for (int i = 0; i < h.nstations; i++) fights += h.stations[i].playing != 0;
        float cs = H * 0.03f, cx = W * 0.965f;
        snprintf(t, sizeof t, "%s", h.code);
        float cw_ = hs_w(F, cs * 1.25f, t) + cs * 1.2f;
        ImVec2 c0(cx - cw_, (hy0 + hy1) * 0.5f - cs * 0.95f), c1(cx, (hy0 + hy1) * 0.5f + cs * 0.95f);
        hs_slant(dl, c0, c1, cs * 0.5f, IM_COL32(250, 250, 255, 255), IM_COL32(205, 210, 230, 255));
        dl->AddText(F, cs * 1.25f, ImVec2(c0.x + cs * 0.6f, (hy0 + hy1) * 0.5f - cs * 0.66f), IM_COL32(20, 22, 40, 255), t);
        const char *lab = "ROOM ID";
        hs_text(dl, f, cs * 0.8f, ImVec2(c0.x - hs_w(f, cs * 0.8f, lab) - cs * 0.6f, (hy0 + hy1) * 0.5f - cs * 0.4f), IM_COL32(255, 200, 70, 255), lab);
        float lw = hs_logo(dl, ImVec2(W * 0.43f, hy0 - (hy1 - hy0) * 0.12f), (hy1 - hy0) * 1.24f, 1.0f);      /* (2026-12-08) the owner's logo */
        float ps_ = H * 0.022f;
        if (lw > 0) {
            float px_ = W * 0.43f + lw + W * 0.015f;
            snprintf(t, sizeof t, "Players  %d / 100", h.total);
            hs_text(dl, f, ps_, ImVec2(px_, (hy0 + hy1) * 0.5f - ps_ * 1.1f), IM_COL32(215, 220, 240, 255), t);
            snprintf(t, sizeof t, "Matches now  %d", fights);
            hs_text(dl, f, ps_, ImVec2(px_, (hy0 + hy1) * 0.5f + ps_ * 0.1f), IM_COL32(215, 220, 240, 255), t);
        } else {
            snprintf(t, sizeof t, "Players  %d / 100     Matches now  %d", h.total, fights);
            hs_text(dl, f, ps_, ImVec2(W * 0.445f, (hy0 + hy1) * 0.5f - ps_ * 0.5f), IM_COL32(215, 220, 240, 255), t);
        }
    }
    /* ---- the stations */
    const float x0 = W * 0.065f, cw = W * 0.42f, top = H * 0.155f, rh = H * 0.185f;
    int nslots = hall_slot_count(&h), first = 0;
    if (g_hs_row[0] >= 4) first = g_hs_row[0] - 3;
    if (first > nslots - 4) first = nslots - 4;
    {   int busy = 0; for (int i = 0; i < h.nstations; i++) if (h.stations[i].p1 || h.stations[i].p2) busy++;
        snprintf(t, sizeof t, "Stations %d - %d of %d  (%d in use)   Up / Down: more", first + 1, first + 4 > nslots ? nslots : first + 4, nslots, busy);
        float ss_ = H * 0.02f; dl->AddText(f, ss_, ImVec2(x0 + cw - hs_w(f, ss_, t), top - H * 0.03f), IM_COL32(200, 205, 225, 230), t); }
    for (int v = 0; v < 4 && first + v < nslots; v++) {
        int number = first + v + 1;
        const NetHallStation *st = hall_slot(&h, number);
        float y = top + rh * v;
        int sel = g_hs_col == 0 && g_hs_row[0] == number - 1 && !h.from, mine = st && (st->p1 == h.me || st->p2 == h.me);
        ImU32 ac = !st ? accent[3] : st->playing ? accent[0] : st->p2 ? accent[1] : accent[2];
        snprintf(t, sizeof t, "%d", number);
        hs_text_outline(dl, F, H * 0.042f, ImVec2(x0 - H * 0.004f, y - H * 0.006f), white, hs_mix(ac, IM_COL32(0, 0, 0, 255), 0.35f), t);
        int both_r = st && st->p2 && !st->playing && st->fl_known && (st->fl[0] & 1) && (st->fl[1] & 1);
        int loading = st && !st->playing && st->fl_known && ((st->fl[0] & 2) || (st->fl[1] & 2));
        const char *label = !st ? "Open" : st->playing ? "In battle" : both_r || loading ? "Starting" : st->p2 ? "About to play" : "Waiting for a rival";
        float lx = x0 + H * 0.045f;
        if (st && st->playing) {                         /* (a red dot that breathes) */
            dl->AddCircleFilled(ImVec2(lx + H * 0.009f, y + H * 0.022f), H * 0.008f * (0.75f + 0.35f * hs_pulse(5)), hs_alpha(accent[0], 0.5f + 0.5f * hs_pulse(5)));
            lx += H * 0.026f;
        } else if (both_r || loading) { hs_spinner(dl, ImVec2(lx + H * 0.009f, y + H * 0.022f), H * 0.009f, green); lx += H * 0.026f; }
        if (both_r || loading) { char lb[32]; int d = (int)(ImGui::GetTime() * 3) % 4; snprintf(lb, sizeof lb, "Starting%.*s", d, "..."); dl->AddText(f, H * 0.026f, ImVec2(lx, y + H * 0.008f), green, lb); }
        else dl->AddText(f, H * 0.026f, ImVec2(lx, y + H * 0.008f), ac, label);
        if (st && st->p2) {
            if (st->nq) {                                 /* (lobby 2.2) its line: the next names, this player in gold */
                int n_ = 0, shown = 0, nl = 0, nw = 0; char q[160]; q[0] = 0; int me_in = hall_me_in_line(&h, st);
                hall_line_counts(st, &nl, &nw);
                for (int k = 0; k < st->nq; k++) { if (st->q[k] == h.me) me_in = k + 1; if (st->wmask >> k & 1) continue;      /* (lobby 3.0: the watchers only counted) */
                    if (shown++ < 3) n_ += snprintf(q + n_, sizeof q - n_, "%s%.10s%s", n_ ? ", " : "", net_hall_name(&h, st->q[k]), st->fl_known && (st->qf[k] & 4) ? " (returning)" : st->fl_known && (st->qf[k] & 2) && !st->playing ? " (here)" : ""); }
                if (nl > 3) n_ += snprintf(q + n_, sizeof q - n_, " +%d", nl - 3);
                if (st->wa_known && nl >= NET_HALL_LINE_MOST) n_ += snprintf(q + n_, sizeof q - n_, " (full)");
                if (nw) snprintf(q + n_, sizeof q - n_, "%s%d watching", nl ? "  -  " : "", nw);
                snprintf(t, sizeof t, nl ? "Line: %s" : "%s", q);
                hs_fit(cut, sizeof cut, f, H * 0.022f, cw * 0.62f, t); dl->AddText(f, H * 0.022f, ImVec2(x0 + cw - hs_w(f, H * 0.022f, cut), y + H * 0.012f), me_in ? gold : dim, cut);
            }                                             /* (2026-12-05) the score: under the VS, also with a line */
        }
        ImVec2 b0(x0, y + H * 0.045f), b1(x0 + cw, y + H * 0.165f);
        const float kk = (b1.y - b0.y) * 0.22f;          /* the cards' slant */
        hs_slant(dl, ImVec2(b0.x + H * 0.006f, b0.y + H * 0.006f), ImVec2(b1.x + H * 0.006f, b1.y + H * 0.006f), kk, IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 160));
        hs_slant(dl, b0, b1, kk, sel ? IM_COL32(58, 52, 120, 250) : IM_COL32(30, 32, 66, 245), sel ? IM_COL32(34, 30, 84, 250) : IM_COL32(14, 15, 34, 245));
        hs_slant_edge(dl, b0, b1, kk, sel ? hs_alpha(white, 0.75f + 0.25f * hs_pulse(6)) : mine ? gold : IM_COL32(90, 100, 170, 200), sel ? H * 0.005f : H * 0.0025f);
        if (st && st->left > 0 && !st->playing) {        /* (lobby 2.3) + within 60 s: a bar that shrinks, red at the end */
            float k_ = st->left / 60.0f; if (k_ > 1) k_ = 1;
            ImU32 bc = st->left <= 10 ? hs_alpha(accent[0], 0.6f + 0.4f * hs_pulse(8)) : amber;
            dl->AddRectFilled(ImVec2(b0.x, b1.y + H * 0.004f), ImVec2(b0.x + (b1.x - b0.x) * k_, b1.y + H * 0.011f), bc);
            char cd[48]; snprintf(cd, sizeof cd, "Press +  %d s", st->left);
            dl->AddText(f, H * 0.02f, ImVec2(b1.x - hs_w(f, H * 0.02f, cd), b1.y + H * 0.013f), bc, cd);
        }
        if (both_r || loading) { float g = hs_pulse(4); dl->AddRect(ImVec2(b0.x - H * 0.006f, b0.y - H * 0.006f), ImVec2(b1.x + H * 0.006f, b1.y + H * 0.006f), hs_alpha(green, 0.25f + 0.55f * g), 0.0f, 0, H * 0.004f); }
        else if (st && st->playing) dl->AddRect(ImVec2(b0.x - H * 0.004f, b0.y - H * 0.004f), ImVec2(b1.x + H * 0.004f, b1.y + H * 0.004f), hs_alpha(accent[0], 0.2f + 0.3f * hs_pulse(3)), 0.0f, 0, H * 0.003f);
        dl->AddRectFilled(ImVec2(x0 - H * 0.008f, b0.y), ImVec2(x0 - H * 0.003f, b1.y), ac);
        float sw = cw * 0.40f, sh = (b1.y - b0.y) * 0.66f, sy = b0.y + ((b1.y - b0.y) - sh) * 0.5f, pad = cw * 0.045f;
        for (int k = 0; k < 2; k++) {
            uint32_t who = st ? (k ? st->p2 : st->p1) : 0;
            float sx = k ? b1.x - pad - sw : b0.x + pad;
            {   /* (2026-12-04) the seat: P1 red / P2 blue, the fighter's portrait when known (this player's own pick), dark at the
                 * bottom for the name; dim while not ready, bright when ready */
                const ImU32 ct = k ? IM_COL32(40, 120, 245, 255) : IM_COL32(235, 50, 60, 255), cb = k ? IM_COL32(12, 40, 120, 255) : IM_COL32(110, 12, 24, 255);
                ImVec2 a_(sx, sy), b_(sx + sw, sy + sh); float ks = sh * 0.22f;
                int rdy_ = st && st->fl_known && (st->fl[k] & 1);
                if (who) hs_slant(dl, a_, b_, ks, ct, cb);
                else hs_slant(dl, a_, b_, ks, hs_mix(ct, IM_COL32(20, 20, 40, 255), 0.72f), hs_mix(cb, IM_COL32(10, 10, 20, 255), 0.6f));
                const char *pick_ = who && who == h.me ? net_hall_pick() : who && st ? hs_fighter_of_crc(st->ch[k]) : "";      /* (lobby 2.8: the others' too) */
                int pic_ = pick_[0] && hs_slant_image(dl, ART_WIDE, pick_, a_, b_, ks, IM_COL32(255, 255, 255, rdy_ || (st && st->playing) ? 255 : 200));
                if (who && !pic_) {                      /* no portrait: the player's initial, big, faint (Smash's "?" tile) */
                    char ini[4] = {(char)toupper((unsigned char)net_hall_name(&h, who)[0]), 0};
                    if (!ini[0] || (unsigned char)ini[0] < 32) ini[0] = '?';
                    float is_ = sh * 1.05f;
                    dl->AddText(F, is_, ImVec2(sx + sw * 0.62f - hs_w(F, is_, ini) * 0.5f, sy + (sh - is_) * 0.42f), IM_COL32(255, 255, 255, 40), ini);
                }
                ImVec2 g0(a_.x, sy + sh * 0.40f);
                ImVec2 q_[4]; hs_slant_q(q_, a_, b_, ks);
                ImVec2 qq[4] = {ImVec2(q_[3].x + (q_[0].x - q_[3].x) * 0.60f, g0.y), ImVec2(q_[2].x + (q_[1].x - q_[2].x) * 0.60f, g0.y), q_[2], q_[3]};
                hs_quad(dl, qq, IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 215));
                hs_slant_edge(dl, a_, b_, ks, who == h.me && who ? gold : rdy_ ? hs_alpha(green, 0.6f + 0.4f * hs_pulse(5)) : IM_COL32(255, 255, 255, who ? 120 : 50), who == h.me && who ? H * 0.0035f : H * 0.002f);
                float ts_ = sh * 0.22f;
                hs_text(dl, F, ts_, ImVec2(sx + ks + sh * 0.05f, sy + sh * 0.03f), IM_COL32(255, 255, 255, who ? 235 : 110), k ? "P2" : "P1");
            }
            float fs = H * 0.028f;
            if (who) {
                int fl_ = st->fl_known ? st->fl[k] : 0;
                if (!st->fl_known && who == h.me && h.ready_me == 1) fl_ |= 1;
                if (!st->fl_known && who == h.opp && h.ready_opp == 1) fl_ |= 1;
                int show = !st->playing && (fl_ & 7);
                float ny = show ? sy + sh * 0.55f - fs * 0.5f : sy + sh * 0.68f - fs * 0.5f;
                hs_fit(cut, sizeof cut, f, fs, sw * 0.86f, net_hall_name(&h, who)); hs_text(dl, f, fs, ImVec2(sx + (sw - hs_w(f, fs, cut)) * 0.5f, ny), who == h.me ? gold : white, cut);
                static double ready_at[16][2]; int si = st->number & 15;
                if (fl_ & 1) { if (ready_at[si][k] == 0) ready_at[si][k] = ImGui::GetTime(); } else ready_at[si][k] = 0;
                if (show) {
                    float py = sy + sh * 0.82f, ps = H * 0.019f;
                    if (fl_ & 4) {                       /* (lobby 2.3) its game is not back from the last match yet (results, a slower PC) */
                        float pw = hs_pill(dl, f, ps, sx + sw * 0.5f + ps * 0.7f, py, "RETURNING", IM_COL32(150, 105, 20, 255), white, 1);
                        hs_spinner(dl, ImVec2(sx + sw * 0.5f - pw * 0.5f - ps * 0.2f, py), ps * 0.45f, amber);
                    } else if (fl_ & 2) {                /* its game is at the match's start (loading / waiting for the other) */
                        float pw = hs_pill(dl, f, ps, sx + sw * 0.5f + ps * 0.7f, py, "LOADING", IM_COL32(40, 90, 160, 255), white, 1);
                        hs_spinner(dl, ImVec2(sx + sw * 0.5f - pw * 0.5f - ps * 0.2f, py), ps * 0.45f, white);
                    } else {
                        float pop = (float)((ImGui::GetTime() - ready_at[si][k]) / 0.3); if (pop > 1) pop = 1;
                        hs_pill(dl, f, ps, sx + sw * 0.5f, py, "READY!", hs_alpha(green, 0.85f + 0.15f * hs_pulse(5)), IM_COL32(10, 30, 14, 255), pop);
                    }
                } else if (!st->playing && st->p2 && st->fl_known) {      /* not ready yet: a quiet hint */
                    float ps = H * 0.017f; const char *e = who == h.me ? "press + when ready" : "choosing...";
                    dl->AddText(f, ps, ImVec2(sx + (sw - hs_w(f, ps, e)) * 0.5f, sy + sh * 0.86f - ps * 0.5f), hs_alpha(dim, 0.6f + 0.4f * hs_pulse(2.5f)), e);
                }
            }
            else { const char *e = st ? "Looking for a fight!" : "Free seat"; fs = H * 0.023f; dl->AddText(f, fs, ImVec2(sx + (sw - hs_w(f, fs, e)) * 0.5f, sy + sh * 0.62f - fs * 0.5f), hs_alpha(IM_COL32(225, 220, 255, 255), st ? 0.55f + 0.45f * hs_pulse(3) : 0.6f), e); }
        }
        float vs = H * 0.058f * (st && st->playing ? 0.94f + 0.1f * hs_pulse(5) : 1.0f);      /* the big VS, Smash's: white, a red or a purple rim */
        hs_text_outline(dl, F, vs, ImVec2(x0 + (cw - hs_w(F, vs, "VS")) * 0.5f, b0.y + ((b1.y - b0.y) - vs) * 0.5f), st && st->p2 ? IM_COL32(255, 245, 200, 255) : IM_COL32(200, 200, 230, 200),
                        st && st->playing ? IM_COL32(200, 20, 30, 255) : IM_COL32(70, 50, 160, 255), "VS");
        if (st && st->p2) {                              /* (2026-12-05, owner: "cuando una estacion tiene mas de 2 personas no se mira el score")
                                                          * the station's score on a dark plate under the VS: its line's names took its
                                                          * place above the card */
            float ss = H * 0.026f; snprintf(t, sizeof t, "%d - %d", st->w1, st->w2);
            float tw = hs_w(F, ss, t), cx = x0 + cw * 0.5f, cy = b0.y + (b1.y - b0.y) * 0.86f;
            ImVec2 p0(cx - tw * 0.5f - ss * 0.45f, cy - ss * 0.62f), p1(cx + tw * 0.5f + ss * 0.45f, cy + ss * 0.62f);
            dl->AddRectFilled(p0, p1, IM_COL32(8, 8, 20, 235), ss * 0.3f);
            dl->AddRect(p0, p1, st->playing ? hs_alpha(accent[0], 0.8f) : IM_COL32(255, 205, 60, 200), ss * 0.3f, 0, H * 0.0022f);
            dl->AddText(F, ss, ImVec2(cx - tw * 0.5f, cy - ss * 0.5f), IM_COL32(255, 245, 200, 255), t);
        }
    }
    if (nslots > 4) { snprintf(t, sizeof t, "%d - %d of %d", first + 1, first + 4, nslots); dl->AddText(f, H * 0.02f, ImVec2(x0, top + rh * 4 - H * 0.004f), dim, t); }
    if (nslots > 4) {   /* (2026-12-09, owner: "a scrollbar on the stations too, we do not know where we are") as the players' list's:
                         * it shows which part of the stations is in view; drag it, click its track, or the wheel over the stations
                         * (the cursor follows, so the view stays where it is put) */
        const int smax = nslots - 4;
        const float tx = x0 + cw + H * 0.012f, tw = H * 0.009f, th = rh * 4 - H * 0.03f;
        ImVec2 mp = io.MousePos;
        if (io.MouseWheel != 0.0f && mp.x >= x0 && mp.x <= tx + tw * 2.0f && mp.y >= top && mp.y <= top + th) {
            int nf = first - (io.MouseWheel > 0 ? 1 : -1); if (nf < 0) nf = 0; if (nf > smax) nf = smax;
            g_hs_row[0] = nf == 0 ? 0 : nf + 3; g_hs_col = 0;      /* (the view follows the cursor: at its bottom row, or the top) */
        }
        dl->AddRectFilled(ImVec2(tx, top), ImVec2(tx + tw, top + th), IM_COL32(20, 20, 44, 220), tw * 0.5f);
        float kh = th * 4.0f / (float)nslots; if (kh < H * 0.03f) kh = H * 0.03f;
        float ky = top + (th - kh) * (smax ? (float)first / (float)smax : 0.0f);
        int over = mp.x >= tx - tw && mp.x <= tx + tw * 2.0f && mp.y >= top && mp.y <= top + th;
        static int sdrag;
        if (over && io.MouseClicked[0]) sdrag = 1;
        if (!io.MouseDown[0]) sdrag = 0;
        if (sdrag && th > kh) {
            float r = (mp.y - top - kh * 0.5f) / (th - kh); if (r < 0) r = 0; if (r > 1) r = 1;
            int nf = (int)(r * (float)smax + 0.5f);
            if (nf != first) { g_hs_row[0] = nf == 0 ? 0 : nf + 3; g_hs_col = 0; }      /* (the view follows the cursor: row r >= 4 shows r - 3 .. r) */
        }
        dl->AddRectFilled(ImVec2(tx, ky), ImVec2(tx + tw, ky + kh), sdrag || over ? white : IM_COL32(150, 140, 230, 255), tw * 0.5f);
    }
    /* ---- the players (2026-12-05, owner: "every connected player, with their medal and rating, and a scrollbar"; lobby 2.5) */
    const int MV = 5;                                    /* rows shown at a time (2026-12-08: 7 before the chat took the room under the list) */
    const float x1 = W * 0.515f, mh = H * 0.052f, mgap = H * 0.007f, ly0 = top + H * 0.045f;
    {   /* (2026-12-09, owner: "añadir el link de la ladder en el ranked room para que la gente sepa como va, que sea visible")
         * a gold pill over the players' list, under the header; a click opens it in the browser */
        static const char *url = "https://sotosmashclub.com/ladder";
        const char *lab = "RANKING EN VIVO:", *addr = "sotosmashclub.com/ladder";
        const float ls = H * 0.022f, pw = hs_w(f, ls, lab) + hs_w(f, ls, addr) + ls * 2.2f;
        ImVec2 a_(x1 + cw - pw, H * 0.124f), b_(x1 + cw, H * 0.124f + ls * 1.35f);
        ImVec2 mp_ = io.MousePos;
        int hov = !h.from && mp_.x >= a_.x && mp_.x <= b_.x && mp_.y >= a_.y && mp_.y <= b_.y;
        hs_slant(dl, a_, b_, ls * 0.35f, hov ? IM_COL32(255, 215, 100, 255) : IM_COL32(255, 191, 64, 255), hov ? IM_COL32(240, 160, 40, 255) : IM_COL32(210, 130, 20, 255));
        float tx_ = a_.x + ls * 0.8f, ty_ = a_.y + ls * 0.17f;
        dl->AddText(f, ls, ImVec2(tx_, ty_), IM_COL32(60, 20, 0, 255), lab);
        tx_ += hs_w(f, ls, lab) + ls * 0.5f;
        dl->AddText(f, ls, ImVec2(tx_, ty_), IM_COL32(20, 12, 40, 255), addr);
        dl->AddLine(ImVec2(tx_, ty_ + ls * 1.02f), ImVec2(tx_ + hs_w(f, ls, addr), ty_ + ls * 1.02f), IM_COL32(20, 12, 40, 255), H * 0.0015f);
        if (hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (io.MouseClicked[0]) {
#ifdef _WIN32
                ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#else
                SDL_OpenURL(url);
#endif
            }
        }
    }
    snprintf(t, sizeof t, "Players in the room: %d / 100", h.total > h.nmembers ? h.total : h.nmembers);
    dl->AddText(f, H * 0.024f, ImVec2(x1 + cw - hs_w(f, H * 0.024f, t), top + H * 0.008f), dim, t);
    static int mtop, last_sel = -1;
    const int mmax = h.nmembers > MV ? h.nmembers - MV : 0;
    if (g_hs_row[1] != last_sel) {                       /* (the cursor moved: it stays in view) */
        last_sel = g_hs_row[1];
        if (g_hs_row[1] < mtop) mtop = g_hs_row[1];
        if (g_hs_row[1] >= mtop + MV) mtop = g_hs_row[1] - MV + 1;
    }
    {   const float lh = (mh + mgap) * MV;               /* (the mouse wheel over the list scrolls it) */
        ImVec2 mp = io.MousePos;
        if (io.MouseWheel != 0.0f && mp.x >= x1 && mp.x <= x1 + cw + H * 0.03f && mp.y >= ly0 && mp.y <= ly0 + lh) mtop -= (int)(io.MouseWheel * 2.0f);
    }
    if (mtop > mmax) mtop = mmax;
    if (mtop < 0) mtop = 0;
    for (int v = 0; v < MV && mtop + v < h.nmembers; v++) {
        const NetHallMember *m = &h.members[mtop + v];
        float y = ly0 + (mh + mgap) * v;
        int sel = g_hs_col == 1 && g_hs_row[1] == mtop + v && !h.from;
        ImVec2 b0(x1, y), b1(x1 + cw, y + mh);
        ImU32 tab = m->state == NET_HP_PLAYING || m->state == NET_HP_MATCHED ? accent[0] : m->state == NET_HP_SEATED || m->state == NET_HP_QUEUED ? accent[2] : green;
        const float km = mh * 0.3f;
        hs_slant(dl, b0, b1, km, sel ? IM_COL32(64, 56, 130, 250) : IM_COL32(32, 34, 70, 240), sel ? IM_COL32(40, 34, 96, 250) : IM_COL32(16, 17, 38, 240));
        hs_slant(dl, b0, ImVec2(b0.x + mh * 0.62f, b1.y), km, tab, hs_mix(tab, IM_COL32(0, 0, 0, 255), 0.45f));
        hs_slant_edge(dl, b0, b1, km, sel ? white : m->ip == h.me ? hs_alpha(gold, 0.8f) : IM_COL32(90, 100, 170, 160), sel ? H * 0.004f : H * 0.0018f);
        {   char ini[4] = {(char)toupper((unsigned char)m->name[0]), 0}; if (!ini[0] || (unsigned char)ini[0] < 32) ini[0] = '?';
            float is_ = mh * 0.62f; hs_text(dl, F, is_, ImVec2(b0.x + mh * 0.34f - hs_w(F, is_, ini) * 0.5f + km * 0.2f, y + (mh - is_) * 0.5f), white, ini); }
        float fs = H * 0.026f;
        snprintf(t, sizeof t, "%s%s", m->name, m->ip == h.me ? " (you)" : "");
        hs_fit(cut, sizeof cut, f, fs, cw * 0.34f, t);
        hs_text(dl, f, fs, ImVec2(x1 + mh * 0.62f + cw * 0.03f, y + (mh - fs) * 0.5f), m->ip == h.me ? gold : white, cut);
        {   /* the medal and the rating */
            float es = mh * 0.92f, ex = x1 + cw * 0.475f;
            int rk = m->rank > NET_RANK_NONE ? m->rank : NET_RANK_NONE;
            if (rk > NET_RANK_NONE) draw_emblem(dl, ImVec2(ex + es * 0.5f, y + mh * 0.5f), es, rk);
            float rs = H * 0.024f;
            if (rk >= NET_RANK_FIRST && m->rating > 0) snprintf(t, sizeof t, "%d", m->rating);
            else if (rk == NET_RANK_PLACEMENT) snprintf(t, sizeof t, "Placement");
            else snprintf(t, sizeof t, "-");
            hs_text(dl, f, rs, ImVec2(ex + es * 1.05f, y + (mh - rs) * 0.5f), rk > NET_RANK_NONE ? rank_color(rk) : dim, t);
        }
        ImU32 sc = dim;
        if (m->ip == h.to) { snprintf(t, sizeof t, "Challenged..."); sc = amber; }
        else if (m->state == NET_HP_PLAYING) { snprintf(t, sizeof t, "%d  In battle", m->station); sc = accent[0]; }
        else if (m->state == NET_HP_MATCHED) { snprintf(t, sizeof t, "%d  About to play", m->station); sc = accent[0]; }
        else if (m->state == NET_HP_SEATED) { snprintf(t, sizeof t, "%d  Waiting", m->station); sc = accent[2]; }
        else if (m->state == NET_HP_QUEUED) { snprintf(t, sizeof t, hall_watcher(&h, m->ip) ? "%d  Watching" : "%d  In line", m->station); sc = accent[2]; }
        else { snprintf(t, sizeof t, "Free"); sc = green; }
        float ss = H * 0.022f;
        dl->AddText(f, ss, ImVec2(x1 + cw * 0.97f - hs_w(f, ss, t), y + (mh - ss) * 0.5f), sc, t);
    }
    if (h.nmembers > MV) {                               /* the scrollbar: drag it, click its track, or the wheel */
        const float tx = x1 + cw + H * 0.012f, tw = H * 0.009f, th = (mh + mgap) * MV - mgap;
        dl->AddRectFilled(ImVec2(tx, ly0), ImVec2(tx + tw, ly0 + th), IM_COL32(20, 20, 44, 220), tw * 0.5f);
        float kh = th * (float)MV / (float)h.nmembers; if (kh < H * 0.03f) kh = H * 0.03f;
        float ky = ly0 + (th - kh) * (mmax ? (float)mtop / (float)mmax : 0.0f);
        ImVec2 mp = io.MousePos;
        int over = mp.x >= tx - tw && mp.x <= tx + tw * 2.0f && mp.y >= ly0 && mp.y <= ly0 + th;
        static int drag;
        if (over && io.MouseClicked[0]) drag = 1;
        if (!io.MouseDown[0]) drag = 0;
        if (drag && th > kh) { float r = (mp.y - ly0 - kh * 0.5f) / (th - kh); if (r < 0) r = 0; if (r > 1) r = 1; mtop = (int)(r * (float)mmax + 0.5f); }
        dl->AddRectFilled(ImVec2(tx, ky), ImVec2(tx + tw, ky + kh), drag || over ? white : IM_COL32(150, 140, 230, 255), tw * 0.5f);
        snprintf(t, sizeof t, "%d - %d of %d   Up / Down: more", mtop + 1, mtop + MV > h.nmembers ? h.nmembers : mtop + MV, h.nmembers);
        dl->AddText(f, H * 0.02f, ImVec2(x1, ly0 + (mh + mgap) * MV), dim, t);
    }
    /* ---- the box: a challenge to answer, or what to do next (2026-12-08: in 3 short lines), and under it the chat */
    ImVec2 i0(x1, H * 0.535f), i1(x1 + cw, H * 0.895f);
    const float ki = H * 0.03f, sep_y = i0.y + H * 0.118f;
    float tr = i0.x + cw * 0.96f;                        /* the info lines end here (before the pictures) */
    {   hs_slant(dl, ImVec2(i0.x + H * 0.006f, i0.y + H * 0.006f), ImVec2(i1.x + H * 0.006f, i1.y + H * 0.006f), ki, IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 160));
        hs_slant(dl, i0, i1, ki, h.from ? IM_COL32(110, 76, 14, 248) : IM_COL32(30, 32, 66, 245), h.from ? IM_COL32(60, 40, 6, 248) : IM_COL32(12, 13, 30, 245));
        hs_slant(dl, i0, ImVec2(i1.x, i0.y + H * 0.008f), H * 0.002f, h.from ? gold : IM_COL32(236, 54, 62, 255), h.from ? gold : IM_COL32(236, 54, 62, 255));
        hs_slant_edge(dl, i0, i1, ki, h.from ? hs_alpha(gold, 0.7f + 0.3f * hs_pulse(5)) : IM_COL32(90, 100, 170, 200), h.from ? H * 0.005f : H * 0.0025f);
        if (!h.from) {                                   /* (2026-12-04) the chosen fighter as a picture: small, at the info's right (2026-12-08: the stage by name only, for room) */
            const char *pk = net_hall_pick();
            float py0 = i0.y + H * 0.02f, py1 = sep_y - H * 0.012f, sq = py1 - py0, qx1 = i1.x - ki - H * 0.012f;
            if (pk[0] && hs_slant_image(dl, ART_SQUARE, pk, ImVec2(qx1 - sq, py0), ImVec2(qx1, py1), 0, IM_COL32(255, 255, 255, 255))) {
                hs_slant_edge(dl, ImVec2(qx1 - sq, py0), ImVec2(qx1, py1), 0, IM_COL32(255, 200, 70, 160), H * 0.0018f); tr = qx1 - sq - H * 0.012f; }
        }
        dl->AddLine(ImVec2(i0.x + ki, sep_y), ImVec2(i1.x - ki, sep_y), IM_COL32(110, 120, 190, 150), H * 0.0018f);
    }
    float ix = i0.x + cw * 0.04f, iy = i0.y + H * 0.016f, ls = H * 0.026f, ss = H * 0.02f, tw_ = tr - ix;
    if (h.from) {
        snprintf(t, sizeof t, "%s challenges you!", h.from_name); hs_fit(cut, sizeof cut, f, ls * 1.15f, cw * 0.92f, t);
        dl->AddText(f, ls * 1.15f, ImVec2(ix, iy), gold, cut);
        float bx = ix; hs_button(dl, f, ss * 1.2f, &bx, iy + H * 0.068f, "A", "Accept"); hs_button(dl, f, ss * 1.2f, &bx, iy + H * 0.068f, "B", "Decline");
    } else {
        const char *l1, *l2 = "", *l3 = "";
        char a[160];
        if (h.state == NET_HP_PLAYING) { snprintf(a, sizeof a, "Station %d: playing against %s.", h.station, h.opp_name); l1 = a; }
        else if (h.state == NET_HP_MATCHED) { snprintf(a, sizeof a, "Station %d: your rival is %s.", h.station, h.opp_name); l1 = a;
            l2 = "Press + when you are ready."; l3 = "The match begins when both of you are."; }
        else if (h.state == NET_HP_SEATED) { snprintf(a, sizeof a, "Station %d: waiting for a rival to sit down.", h.station); l1 = a;
            l2 = "Press + to be ready: the match begins by itself"; l3 = "when a rival sits here and is ready too."; }
        else if (h.state == NET_HP_QUEUED) {            /* (lobby 2.2) in a station's line */
            int wt_ = hall_watcher(&h, h.me), pl_ = hall_line_place(&h);
            if (wt_) snprintf(a, sizeof a, "Watching station %d.", h.sp_station);
            else if (pl_) snprintf(a, sizeof a, "In line at station %d: place %d.", h.sp_station, pl_); else snprintf(a, sizeof a, "In line at station %d.", h.sp_station);
            l1 = a; l2 = "You watch its matches. The winner stays, the loser goes to"; l3 = "the back of the line, and the first in line plays.  Y: leave the line.";
            if (wt_) { l2 = "You watch its matches; you are not in line to play."; l3 = "A on it: get in line to play (if there is room).  Y: stop watching."; }
            if (h.sp_playing && !h.sp_watch) { l2 = wt_ ? "A match is on: it started before you came," : "A match is on: it started before you got in line,"; l3 = wt_ ? "so you watch the next one.  Y: stop watching." : "so you watch the next one.  Y: leave the line."; } }
        else { l1 = "You are at no station."; l2 = "A on a station: sit (if a seat is free) or get in its line,"; l3 = "or choose a free player and press A to challenge."; }
        if (h.to) { snprintf(a, sizeof a, "You challenged %s: waiting for the answer...", net_hall_name(&h, h.to)); l1 = a; l2 = "A on that player again takes it back."; l3 = ""; }
        int pilot = nnhid_pilot_on(), ready = rbn_hs_waiting();
        if (h.state == NET_HP_MATCHED && ready) { l2 = "Your match starts when both games are ready."; l3 = ""; }
        static char wb[160];
        {   const NetHallStation *ws = NULL; int sn_ = h.sp_known ? h.sp_station : h.station;      /* (lobby 2.3) the ones not back yet */
            for (int i = 0; i < h.nstations; i++) if (h.stations[i].number == sn_) ws = &h.stations[i];
            if (ws && ws->fl_known && !ws->playing) {
                int n_ = 0, cnt = 0; wb[0] = 0;
                uint32_t who[8]; int fl8[8], nw = 0;
                who[nw] = ws->p1; fl8[nw++] = ws->fl[0]; who[nw] = ws->p2; fl8[nw++] = ws->fl[1];
                for (int k = 0; k < ws->nq && nw < 8; k++) { who[nw] = ws->q[k]; fl8[nw++] = ws->qf[k]; }
                for (int k = 0; k < nw; k++) if (who[k] && (fl8[k] & 4)) { cnt++; if (n_ < 120) n_ += snprintf(wb + n_, sizeof wb - n_, "%s%.12s", n_ ? ", " : "Waiting for everyone to come back: ", who[k] == h.me ? "you" : net_hall_name(&h, who[k])); }
                if (cnt && h.state != NET_HP_PLAYING) { l2 = wb; l3 = "The next match starts when all are back."; }
            }
        }
        if (h.state == NET_HP_MATCHED && !net_hall_ready()) { snprintf(a, sizeof a, "Rematch against %s?", h.opp_name); l1 = a; l2 = "A: rematch.   Y: stand up."; l3 = pilot ? "(the game is getting ready meanwhile)" : ""; }
        else if (pilot) { l2 = "The game is getting ready by itself..."; l3 = "Your matches then start from this screen."; }
        else if (h.ready_me >= 0 && !ready && (h.state == NET_HP_SEATED || h.state == NET_HP_MATCHED)) {      /* (lobby 2.1) ready, both */
            static char r2[160];
            if (h.ready_me == 1 && h.state == NET_HP_MATCHED) { snprintf(r2, sizeof r2, "You are ready. Waiting for %s to press +...", h.opp_name); l2 = r2; l3 = "+ again: not ready."; }
            else if (h.ready_me == 1) { l2 = "You are ready. Waiting for a rival to sit here..."; l3 = "+ again: not ready."; }
            else if (h.ready_opp == 1 && h.state == NET_HP_MATCHED) { snprintf(r2, sizeof r2, "%s is ready: press + to start the match.", h.opp_name); l2 = r2; l3 = ""; }
            else { l2 = "Press + when you are ready (at the game's main menu):"; l3 = "the match starts when both of you are."; }
        }
        else if (h.state == NET_HP_QUEUED) { }          /* (2.2: the line's own lines above) */
        else if (!ready && h.state != NET_HP_PLAYING) {      /* the game is not waiting for a hall match */
            l2 = "Press + at the game's main menu: the game gets ready by itself.";
            l3 = "(or by hand: B, then Smash > any fighter > start)"; }
        {   const NetHallStation *ms = NULL; for (int i = 0; i < h.nstations; i++) if (h.stations[i].number == h.station) ms = &h.stations[i];
            static char cd2[160];
            if (ms && ms->left > 0 && h.ready_me == 0 && (h.state == NET_HP_SEATED || h.state == NET_HP_MATCHED)) {
                snprintf(cd2, sizeof cd2, "Press + to start: %d s left, or you go", ms->left); l2 = cd2; l3 = "to the back of the line and the next one plays.";
            } else if (ms && ms->left > 0 && h.ready_me == 1) {
                snprintf(cd2, sizeof cd2, "You are ready. %s has %d s to press +.", h.opp_name, ms->left); l2 = cd2; l3 = "If not, the next one in line plays you.";
            }
        }

        {   int waiting_ = ready || pilot || (h.ready_me == 1 && h.state != NET_HP_PLAYING) || (h.state == NET_HP_QUEUED);
            float lx_ = ix;
            if (waiting_) { hs_spinner(dl, ImVec2(ix + ls * 0.45f, iy + ls * 0.5f), ls * 0.36f, gold); lx_ += ls * 1.15f; }
            hs_fit(cut, sizeof cut, f, ls, tw_ - (lx_ - ix), l1); dl->AddText(f, ls, ImVec2(lx_, iy), h.state == NET_HP_FREE ? white : gold, cut); }
        hs_fit(cut, sizeof cut, f, ss, tw_, l2); dl->AddText(f, ss, ImVec2(ix, iy + H * 0.034f), white, cut);
        hs_fit(cut, sizeof cut, f, ss, tw_, l3); dl->AddText(f, ss, ImVec2(ix, iy + H * 0.056f), white, cut);
        {   /* (2026-12-08) the fighter, stage and controls in one line (their keys: X, R, L) */
            const char *pn = hall_pick_name(), *sn = hall_stage_name(), *cn = net_hall_ctl_name();
            char fl[200];
            snprintf(fl, sizeof fl, "%s  -  %s  -  Controls: %s", pn[0] ? pn : "No fighter (X)", sn[0] ? sn : "No stage (R)", net_hall_ctl() >= 0 ? cn : "default (L)");
            float fs_ = H * 0.019f; hs_fit(cut, sizeof cut, f, fs_, tw_, fl);
            dl->AddText(f, fs_, ImVec2(ix, iy + H * 0.08f), pn[0] && sn[0] ? gold : dim, cut);
        }
    }
    {   /* ---- (2026-12-08, lobby 3.4) the chat: the newest lines at the bottom, a long one wrapped under its name */
        static NetChatLine cl[NET_CHAT_KEEP];
        int n = net_hall_chat_get(cl, NET_CHAT_KEEP);
        const float cs = H * 0.0205f, step = H * 0.0258f, cwid = i1.x - ki - H * 0.012f - ix, scale = cs / f->FontSize;
        const float hint_y = i1.y - H * 0.033f, top_ = sep_y + H * 0.01f;
        int maxl = (int)((hint_y - top_) / step);
        if (maxl > 24) maxl = 24;
        struct ChatRow { const char *b, *e; const char *name; float indent; ImU32 col, ncol; };
        static ChatRow rows_[NET_CHAT_KEEP * 8]; int nr = 0;     /* (2026-12-09) every line's rows, newest first: the scroll picks maxl of them */
        const int rmax = NET_CHAT_KEEP * 8;
        const char *me_ = net_hall_name(&h, h.me);
        static char names_[NET_CHAT_KEEP][40];
        for (int i = n - 1; i >= 0 && nr < rmax; i--) {
            const NetChatLine *L = &cl[i];
            ImU32 col = L->kind == 2 ? amber : L->kind == 1 ? green : white;
            ImU32 ncol = me_ && me_[0] && !strcmp(L->name, me_) ? gold : IM_COL32(120, 200, 255, 255);
            float ind = 0;
            if (L->name[0]) { snprintf(names_[i], sizeof names_[i], "%s:", L->name); ind = hs_w(f, cs, names_[i]) + cs * 0.4f; }
            if (ind > cwid * 0.4f) ind = cwid * 0.4f;
            const char *segs[8][2]; int ns = 0;
            const char *p_ = L->text, *end = L->text + strlen(L->text);
            while (p_ < end && ns < 8) {
                const char *w_ = f->CalcWordWrapPositionA(scale, p_, end, cwid - ind);
                if (w_ <= p_) { w_ = p_ + 1; while (w_ < end && ((unsigned char)*w_ & 0xc0) == 0x80) w_++; }      /* (at least one character) */
                segs[ns][0] = p_; segs[ns][1] = w_; ns++;
                p_ = w_; while (p_ < end && *p_ == ' ') p_++;
            }
            if (!ns) { segs[0][0] = segs[0][1] = end; ns = 1; }
            for (int k = ns - 1; k >= 0 && nr < rmax; k--) {
                ChatRow r_ = {segs[k][0], segs[k][1], k == 0 && L->name[0] ? names_[i] : NULL, ind, col, ncol};
                rows_[nr++] = r_;
            }
        }
        {   /* (2026-12-09, owner: "the chat cannot be scrolled") the mouse wheel over the chat, Page Up / Page Down, the right
             * stick up / down (hall_screen_input): older lines; the newest come back at 0 */
            if (io.MouseWheel != 0.0f && io.MousePos.x >= ix && io.MousePos.x <= ix + cwid + H * 0.03f && io.MousePos.y >= top_ && io.MousePos.y <= hint_y + H * 0.03f)
                g_chat_scroll += io.MouseWheel > 0 ? 3 : -3;
            if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) g_chat_scroll += maxl - 1;
            if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) g_chat_scroll -= maxl - 1;
            int most = nr - maxl; if (most < 0) most = 0;
            if (g_chat_scroll > most) g_chat_scroll = most;
            if (g_chat_scroll < 0) g_chat_scroll = 0;
        }
        const int skip = g_chat_scroll;
        for (int k = 0; k < maxl && skip + k < nr; k++) {
            const ChatRow *r_ = &rows_[skip + k];
            float y_ = hint_y - step * (float)(k + 1);
            if (r_->name) dl->AddText(f, cs, ImVec2(ix, y_), r_->ncol, r_->name);
            dl->AddText(f, cs, ImVec2(ix + r_->indent, y_), r_->col, r_->b, r_->e);
        }
        if (!n) { const char *e_ = "No messages yet. Say hello!"; dl->AddText(f, cs, ImVec2(ix + (cwid - hs_w(f, cs, e_)) * 0.5f, (top_ + hint_y) * 0.5f - cs), dim, e_); }
        if (nr > maxl) {   /* (2026-12-09, owner: "put a scrollbar on it") the chat's scrollbar: the top is the oldest line kept;
                            * drag it or click its track */
            const int most = nr - maxl;
            const float tx = ix + cwid + H * 0.004f, tw = H * 0.008f, ty = top_, th = hint_y - top_;
            dl->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + tw, ty + th), IM_COL32(20, 20, 44, 220), tw * 0.5f);
            float kh = th * (float)maxl / (float)nr; if (kh < H * 0.025f) kh = H * 0.025f;
            float ky = ty + (th - kh) * ((float)(most - skip) / (float)most);
            ImVec2 mp = io.MousePos;
            int over = mp.x >= tx - tw && mp.x <= tx + tw * 2.0f && mp.y >= ty && mp.y <= ty + th;
            static int cdrag;
            if (over && io.MouseClicked[0]) cdrag = 1;
            if (!io.MouseDown[0]) cdrag = 0;
            if (cdrag && th > kh) { float r = (mp.y - ty - kh * 0.5f) / (th - kh); if (r < 0) r = 0; if (r > 1) r = 1; g_chat_scroll = most - (int)(r * (float)most + 0.5f); }
            dl->AddRectFilled(ImVec2(tx, ky), ImVec2(tx + tw, ky + kh), cdrag || over ? white : IM_COL32(150, 140, 230, 255), tw * 0.5f);
        }
        if (g_ct_on) {                                   /* (2026-12-09) the line being typed, with its cursor */
            char typed[512]; ct_text(typed, sizeof typed);
            const float bs_ = H * 0.0205f, by0 = hint_y + H * 0.002f, by1 = by0 + H * 0.028f, bx1 = ix + cwid;
            dl->AddRectFilled(ImVec2(ix - H * 0.004f, by0), ImVec2(bx1, by1), IM_COL32(10, 12, 30, 245), H * 0.006f);
            dl->AddRect(ImVec2(ix - H * 0.004f, by0), ImVec2(bx1, by1), gold, H * 0.006f, 0, H * 0.0022f);
            const char *keys = "Enter: send   Esc: cancel";
            float kw_ = hs_w(f, H * 0.015f, keys), room = cwid - kw_ - H * 0.02f;
            dl->AddText(f, H * 0.015f, ImVec2(bx1 - kw_ - H * 0.006f, by0 + (by1 - by0 - H * 0.015f) * 0.5f), dim, keys);
            const char *show = typed;                    /* the end of a long line stays in view */
            while (*show && hs_w(f, bs_, show) > room - bs_) { show++; while ((*show & 0xc0) == 0x80) show++; }
            float tx = ix + H * 0.004f, ty = by0 + (by1 - by0 - bs_) * 0.5f;
            if (!typed[0]) dl->AddText(f, bs_, ImVec2(tx + bs_ * 0.5f, ty), IM_COL32(120, 125, 150, 255), "Write your message...");
            dl->AddText(f, bs_, ImVec2(tx, ty), white, show);
            if (fmod(ImGui::GetTime(), 1.0) < 0.6) { float cx = tx + hs_w(f, bs_, show) + H * 0.002f; dl->AddLine(ImVec2(cx, ty), ImVec2(cx, ty + bs_), gold, H * 0.0025f); }
        } else {
            const char *hint = skip > 0 ? "Chat (scrolled up):  Right stick down / mouse wheel / Page Down  back to the newest"
                                            : "Chat:  T  write     Right stick left/right  quick messages     up/down (or mouse wheel)  scroll";
            hs_fit(cut, sizeof cut, f, H * 0.018f, cwid, hint);
            dl->AddText(f, H * 0.018f, ImVec2(ix, hint_y + H * 0.006f), IM_COL32(150, 160, 200, 230), cut);
        }
    }
    if (g_chat_panel && !h.from) {                       /* ---- (2026-12-08) the quick messages, over the players' list */
        const int rows_ = 1 + CHAT_QUICK;
        const float rh_ = H * 0.031f, pw = cw, ph = rh_ * rows_ + H * 0.075f;
        ImVec2 p0(x1, i0.y - ph - H * 0.01f), p1(x1 + pw, i0.y - H * 0.01f);
        hs_slant(dl, ImVec2(p0.x + H * 0.006f, p0.y + H * 0.006f), ImVec2(p1.x + H * 0.006f, p1.y + H * 0.006f), H * 0.025f, IM_COL32(0, 0, 0, 140), IM_COL32(0, 0, 0, 170));
        hs_slant(dl, p0, p1, H * 0.025f, IM_COL32(36, 40, 92, 252), IM_COL32(14, 15, 38, 252));
        hs_slant_edge(dl, p0, p1, H * 0.025f, IM_COL32(255, 255, 255, 160), H * 0.003f);
        dl->AddText(F, H * 0.03f, ImVec2(p0.x + H * 0.03f, p0.y + H * 0.012f), white, "QUICK MESSAGES");
        for (int r = 0; r < rows_; r++) {
            float y_ = p0.y + H * 0.055f + rh_ * r;
            int on = r == g_chat_row;
            if (on) dl->AddRectFilled(ImVec2(p0.x + H * 0.025f, y_ - H * 0.002f), ImVec2(p1.x - H * 0.025f, y_ + rh_ - H * 0.004f), sel_fill, H * 0.006f);
            const char *txt = r == 0 ? (g_menu_kb ? "Write a message..." : "Write a message... (on-screen keyboard)") : k_chat_quick[r - 1];
            dl->AddText(f, H * 0.022f, ImVec2(p0.x + H * 0.04f, y_ + (rh_ - H * 0.022f) * 0.35f), on ? white : r == 0 ? amber : IM_COL32(210, 215, 235, 255), txt);
        }
        float bx = p0.x + H * 0.03f, by = p1.y - H * 0.012f, bs = H * 0.02f;
        hs_button(dl, f, bs, &bx, by, "A", "Send"); hs_button(dl, f, bs, &bx, by, "B", "Close");
    }
    if (g_hs_pick_open && !h.from) {                     /* ---- the fighter grid, over everything (2026-12-04: portraits, like the character select) */
        hs_background(dl, W, H);
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 60));
        ImVec2 p0(W * 0.03f, H * 0.03f), p1(W * 0.97f, H * 0.95f);
        const char *cur = net_hall_pick();
        {   /* the top: the title, and the fighter under the cursor big (its banner) with its name */
            const float hy0 = p0.y, hy1 = p0.y + H * 0.15f, k = H * 0.05f;
            hs_slant(dl, ImVec2(p0.x - k, hy0 + H * 0.02f), ImVec2(W * 0.42f, hy0 + H * 0.095f), k * 0.6f, IM_COL32(236, 54, 62, 255), IM_COL32(150, 16, 30, 255));
            hs_text_outline(dl, F, H * 0.05f, ImVec2(p0.x + W * 0.01f, hy0 + H * 0.032f), white, IM_COL32(110, 0, 10, 255), "CHOOSE YOUR FIGHTER");
            const char *hid = k_hall_fighters[g_hs_pick_at].id, *hn = k_hall_fighters[g_hs_pick_at].name;
            ImVec2 a_(W * 0.50f, hy0), b_(p1.x, hy1);
            hs_slant(dl, a_, b_, k, IM_COL32(30, 34, 80, 250), IM_COL32(10, 12, 30, 250));
            hs_slant_image(dl, ART_WIDE, hid, ImVec2(a_.x + (b_.x - a_.x) * 0.42f, a_.y), b_, k * 0.58f, IM_COL32(255, 255, 255, 255));
            ImVec2 qd[4]; hs_slant_q(qd, a_, b_, k);
            ImVec2 qq[4] = {qd[0], ImVec2(qd[0].x + (b_.x - a_.x) * 0.62f, a_.y), ImVec2(qd[3].x + (b_.x - a_.x) * 0.62f, b_.y), qd[3]};
            dl->PushClipRect(a_, b_, true);
            hs_quad(dl, qq, IM_COL32(10, 12, 30, 250), IM_COL32(10, 12, 30, 250));
            ImVec2 qg[4] = {qq[1], ImVec2(qq[1].x + (b_.x - a_.x) * 0.12f, a_.y), ImVec2(qq[2].x + (b_.x - a_.x) * 0.12f, b_.y), qq[2]};
            {   const ImVec2 uv = ImGui::GetFontTexUvWhitePixel(); ImU32 c0 = IM_COL32(10, 12, 30, 250), c1 = IM_COL32(10, 12, 30, 0);
                dl->PrimReserve(6, 4); ImDrawIdx i0 = (ImDrawIdx)dl->_VtxCurrentIdx;
                dl->PrimWriteIdx(i0); dl->PrimWriteIdx((ImDrawIdx)(i0 + 1)); dl->PrimWriteIdx((ImDrawIdx)(i0 + 2)); dl->PrimWriteIdx(i0); dl->PrimWriteIdx((ImDrawIdx)(i0 + 2)); dl->PrimWriteIdx((ImDrawIdx)(i0 + 3));
                dl->PrimWriteVtx(qg[0], uv, c0); dl->PrimWriteVtx(qg[1], uv, c1); dl->PrimWriteVtx(qg[2], uv, c1); dl->PrimWriteVtx(qg[3], uv, c0); }
            dl->PopClipRect();
            hs_slant_edge(dl, a_, b_, k, IM_COL32(255, 255, 255, 150), H * 0.0025f);
            char nm[64]; snprintf(nm, sizeof nm, "%s", hn); { size_t L = strlen(nm); if (L > 2 && nm[L - 1] == '*') nm[L - 2] = 0; }
            for (char *c = nm; *c; c++) *c = (char)toupper((unsigned char)*c);
            float ns = H * 0.048f; hs_fit(cut, sizeof cut, F, ns, (b_.x - a_.x) * 0.5f, nm);
            hs_text_outline(dl, F, ns, ImVec2(a_.x + k * 1.1f, (hy0 + hy1) * 0.5f - ns * 0.62f), white, IM_COL32(30, 30, 60, 255), cut);
            {   char cl[48]; snprintf(cl, sizeof cl, "COLOUR %d / 8   (L / R)", (net_pick_colour() < 0 ? 0 : net_pick_colour()) + 1);      /* (2026-12-05) */
                hs_text(dl, f, H * 0.022f, ImVec2(a_.x + k * 0.9f, (hy0 + hy1) * 0.5f + ns * 1.25f), IM_COL32(140, 220, 255, 255), cl); }
            if (!strcmp(cur, hid)) hs_text(dl, f, H * 0.022f, ImVec2(a_.x + k * 0.9f, (hy0 + hy1) * 0.5f + ns * 0.45f), gold, "YOUR FIGHTER");
            else if (hn[strlen(hn) - 1] == '*') hs_text(dl, f, H * 0.02f, ImVec2(a_.x + k * 0.9f, (hy0 + hy1) * 0.5f + ns * 0.45f), dim, "add-on fighter: only with that content");
        }
        int rows_ = (HALL_FIGHTERS + HALL_PICK_COLS - 1) / HALL_PICK_COLS;
        float gx = p0.x, gy = p0.y + H * 0.175f, gw = (p1.x - p0.x) / HALL_PICK_COLS, gh = (p1.y - gy - H * 0.05f) / rows_;
        const float kt = gh * 0.16f;
        for (int i = 0; i < HALL_FIGHTERS; i++) {
            float cx = gx + gw * (i % HALL_PICK_COLS), cy = gy + gh * (i / HALL_PICK_COLS);
            int on = i == g_hs_pick_at, chosen = !strcmp(cur, k_hall_fighters[i].id);
            float g_ = on ? gw * 0.035f * (0.6f + 0.4f * hs_pulse(6)) : 0.0f;
            ImVec2 c0(cx + gw * 0.03f - g_, cy + gh * 0.04f - g_), c1(cx + gw * 0.97f + g_, cy + gh * 0.96f + g_);
            hs_slant(dl, c0, c1, kt, on ? IM_COL32(255, 210, 90, 255) : IM_COL32(58, 64, 120, 255), on ? IM_COL32(220, 120, 30, 255) : IM_COL32(22, 24, 56, 255));
            if (!hs_slant_image(dl, ART_SQUARE, k_hall_fighters[i].id, ImVec2(c0.x, c0.y), ImVec2(c1.x, c1.y - (c1.y - c0.y) * 0.2f), kt * 0.8f, IM_COL32(255, 255, 255, 255), 1.0f))
                hs_spinner(dl, ImVec2((c0.x + c1.x) * 0.5f, (c0.y + c1.y) * 0.4f), gh * 0.12f, IM_COL32(255, 255, 255, 120));
            ImVec2 n0(c0.x, c1.y - (c1.y - c0.y) * 0.24f);
            hs_slant(dl, n0, c1, kt * 0.24f, IM_COL32(8, 8, 16, 235), IM_COL32(0, 0, 0, 245));
            hs_slant_edge(dl, c0, c1, kt, on ? white : chosen ? gold : IM_COL32(255, 255, 255, 60), on ? H * 0.004f : chosen ? H * 0.003f : H * 0.0015f);
            float fs = (c1.y - n0.y) * 0.72f;
            char nm[48]; snprintf(nm, sizeof nm, "%s", k_hall_fighters[i].name); { size_t L = strlen(nm); if (L > 2 && nm[L - 1] == '*') nm[L - 2] = 0; }
            for (char *c = nm; *c; c++) *c = (char)toupper((unsigned char)*c);
            hs_fit(cut, sizeof cut, f, fs, (c1.x - c0.x) * 0.92f, nm);
            dl->AddText(f, fs, ImVec2((c0.x + c1.x - hs_w(f, fs, cut)) * 0.5f, n0.y + (c1.y - n0.y - fs) * 0.5f), chosen ? gold : white, cut);
        }
        float bx = p0.x, by = p1.y + H * 0.012f, bs = H * 0.024f;
        hs_button(dl, f, bs, &bx, by, "A", "Choose"); hs_button(dl, f, bs, &bx, by, "L/R", "Colour"); hs_button(dl, f, bs, &bx, by, "B", "Back");
    }
    if (g_hs_ask_leave && !h.from) {                     /* ---- leave the Custom Room? over everything (2026-12-05) */
        ImVec2 p0(W * 0.25f, H * 0.36f), p1(W * 0.75f, H * 0.62f);
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 150));
        hs_slant(dl, p0, p1, H * 0.035f, IM_COL32(70, 20, 28, 252), IM_COL32(30, 8, 12, 252));
        hs_slant(dl, p0, ImVec2(p1.x, p0.y + H * 0.008f), H * 0.001f, accent[0], accent[0]);
        hs_slant_edge(dl, p0, p1, H * 0.035f, hs_alpha(accent[0], 0.7f + 0.3f * hs_pulse(4)), H * 0.005f);
        const char *q = "Are you sure you want to leave the Ranked Room?";
        float qs = H * 0.032f; hs_fit(cut, sizeof cut, f, qs, (p1.x - p0.x) * 0.9f, q);
        hs_text(dl, f, qs, ImVec2((W - hs_w(f, qs, cut)) * 0.5f, p0.y + H * 0.035f), gold, cut);
        const char *t2 = h.state == NET_HP_QUEUED ? "You lose your place in line, and your station." : h.state != NET_HP_FREE ? "You leave your station too." : "You can come back with the room's code.";
        float ts2 = H * 0.024f; dl->AddText(f, ts2, ImVec2((W - hs_w(f, ts2, t2)) * 0.5f, p0.y + H * 0.095f), white, t2);
        float bx2 = W * 0.36f, by2 = p1.y - H * 0.055f; hs_button(dl, f, H * 0.026f, &bx2, by2, "A", "Yes, leave"); hs_button(dl, f, H * 0.026f, &bx2, by2, "B", "No, stay");
    }
    if (g_hs_ask_unqueue && !h.from) {                   /* ---- leave the line? over everything */
        ImVec2 p0(W * 0.25f, H * 0.36f), p1(W * 0.75f, H * 0.62f);
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 150));
        hs_slant(dl, p0, p1, H * 0.035f, IM_COL32(70, 20, 28, 252), IM_COL32(30, 8, 12, 252));
        hs_slant(dl, p0, ImVec2(p1.x, p0.y + H * 0.008f), H * 0.001f, accent[0], accent[0]);
        hs_slant_edge(dl, p0, p1, H * 0.035f, hs_alpha(accent[0], 0.7f + 0.3f * hs_pulse(4)), H * 0.005f);
        int wt_ = hall_watcher(&h, h.me);
        const char *q = wt_ ? "Stop watching this station?" : "Are you sure you want to get out of the line?";
        float qs = H * 0.032f; hs_fit(cut, sizeof cut, f, qs, (p1.x - p0.x) * 0.92f, q);
        dl->AddText(f, qs, ImVec2((W - hs_w(f, qs, cut)) * 0.5f, p0.y + H * 0.035f), gold, cut);
        int place = hall_line_place(&h);
        char t2[96]; if (wt_) snprintf(t2, sizeof t2, "You can come back to watch, or get in line to play, any time."); else if (place) snprintf(t2, sizeof t2, "You are number %d in line at station %d: you lose your place.", place, g_hs_ask_unqueue); else snprintf(t2, sizeof t2, "You lose your place in line.");
        float ts2 = H * 0.024f; dl->AddText(f, ts2, ImVec2((W - hs_w(f, ts2, t2)) * 0.5f, p0.y + H * 0.095f), white, t2);
        float bx2 = W * 0.36f, by2 = p1.y - H * 0.055f; hs_button(dl, f, H * 0.026f, &bx2, by2, "A", wt_ ? "Yes, stop" : "Yes, get out"); hs_button(dl, f, H * 0.026f, &bx2, by2, "B", wt_ ? "No, keep watching" : "No, stay in line");
    }
    if (g_hs_ask_watch && !h.from) {                     /* ---- the question, over everything */
        ImVec2 p0(W * 0.22f, H * 0.32f), p1(W * 0.78f, H * 0.66f);
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 150));
        hs_slant(dl, p0, p1, H * 0.035f, IM_COL32(28, 30, 72, 252), IM_COL32(10, 10, 28, 252));
        hs_slant_edge(dl, p0, p1, H * 0.035f, white, H * 0.004f);
        char tt[96]; snprintf(tt, sizeof tt, "Station %d: a match is on", g_hs_ask_watch);
        float x_ = p0.x + W * 0.025f, y_ = p0.y + H * 0.02f;
        dl->AddText(f, H * 0.036f, ImVec2(x_, y_), gold, tt);
        dl->AddText(f, H * 0.026f, ImVec2(x_, y_ + H * 0.07f), white, "A:  watch it now (from its start, sped up until");
        dl->AddText(f, H * 0.026f, ImVec2(x_, y_ + H * 0.105f), white, "      it catches up with the fight)");
        dl->AddText(f, H * 0.026f, ImVec2(x_, y_ + H * 0.15f), white, "X:  wait and watch the next match");
        dl->AddText(f, H * 0.026f, ImVec2(x_, y_ + H * 0.195f), dim, "B:  back (not in line)");
        dl->AddText(f, H * 0.021f, ImVec2(x_, y_ + H * 0.25f), dim, "Either way you are in line: the winner stays, the loser goes to the back.");
    }
    if (g_hs_ask_join && !h.from) {                      /* ---- (lobby 3.0) play or only watch, over everything */
        const NetHallStation *js = hall_slot(&h, g_hs_ask_join); int nl = 0, nw = 0; hall_line_counts(js, &nl, &nw);
        int me_w = hall_watcher(&h, h.me);
        ImVec2 p0(W * 0.22f, H * 0.32f), p1(W * 0.78f, H * 0.68f);
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 150));
        hs_slant(dl, p0, p1, H * 0.035f, IM_COL32(28, 30, 72, 252), IM_COL32(10, 10, 28, 252));
        hs_slant_edge(dl, p0, p1, H * 0.035f, white, H * 0.004f);
        char tt[96], la[128], lx[128];
        snprintf(tt, sizeof tt, "Station %d: both fighting seats taken", g_hs_ask_join);      /* (2026-12-08, owner: "it says full and only two are playing": the line may still have room) */
        int line_full = nl >= NET_HALL_LINE_MOST, watch_full = nw >= hall_watch_most(js) && !me_w;
        if (line_full) snprintf(la, sizeof la, "A:  line FULL (%d of %d waiting to play)", nl, NET_HALL_LINE_MOST);
        else snprintf(la, sizeof la, "A:  get in line to play (%d of %d waiting)", nl, NET_HALL_LINE_MOST);
        if (me_w) snprintf(lx, sizeof lx, "X:  keep watching (you are)");
        else if (watch_full) snprintf(lx, sizeof lx, "X:  watching FULL (%d of %d)", nw, hall_watch_most(js));
        else if (js && js->wn_known) snprintf(lx, sizeof lx, "X:  only watch its matches (%d watching)", nw);      /* (lobby 3.1: no small limit) */
        else snprintf(lx, sizeof lx, "X:  only watch its matches (%d of %d watching)", nw, NET_HALL_WATCH_MOST);
        float x_ = p0.x + W * 0.025f, y_ = p0.y + H * 0.02f;
        ImU32 red_ = IM_COL32(255, 120, 90, 255);
        dl->AddText(f, H * 0.036f, ImVec2(x_, y_), gold, tt);
        dl->AddText(f, H * 0.026f, ImVec2(x_, y_ + H * 0.07f), line_full ? red_ : white, la);
        dl->AddText(f, H * 0.026f, ImVec2(x_, y_ + H * 0.115f), watch_full ? red_ : white, lx);
        dl->AddText(f, H * 0.026f, ImVec2(x_, y_ + H * 0.16f), dim, "B:  back");
        const char *foot = line_full && watch_full ? "Nothing free here: choose another station." :
                           line_full ? "The line to play is full: watch, or choose another station." :
                           "In line you play when your turn comes; watching, you never play here.";
        dl->AddText(f, H * 0.021f, ImVec2(x_, y_ + H * 0.215f), line_full ? red_ : dim, foot);
        dl->AddText(f, H * 0.021f, ImVec2(x_, y_ + H * 0.25f), dim, js && js->wn_known ? "A station holds 4 players: 2 fighting and 2 in line. Anyone can watch." :
                                                                          "A station holds 4 players: 2 fighting and 2 in line, plus 4 watching.");
    }
    if (g_hs_ctl_open && !h.from) {                      /* ---- the controls list, over everything */
        ImVec2 p0(W * 0.3f, H * 0.14f), p1(W * 0.7f, H * 0.91f);
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 150));
        hs_slant(dl, p0, p1, H * 0.03f, IM_COL32(28, 30, 72, 252), IM_COL32(10, 10, 28, 252));
        hs_slant_edge(dl, p0, p1, H * 0.03f, white, H * 0.004f);
        char tt[96]; const char *pn = hall_pick_name();
        snprintf(tt, sizeof tt, "Controls for %s", pn[0] ? pn : "your fighter");
        dl->AddText(f, H * 0.034f, ImVec2(p0.x + W * 0.02f, p0.y + H * 0.012f), gold, tt);
        dl->AddText(f, H * 0.02f, ImVec2(p0.x + W * 0.02f, p1.y - H * 0.062f), dim, "Your name tags (their controls). Remembered for this");
        dl->AddText(f, H * 0.02f, ImVec2(p0.x + W * 0.02f, p1.y - H * 0.036f), dim, "fighter.   A: choose   B: back");
        int rows_ = g_hs_ctl_n + 1, vis = 12, first = g_hs_ctl_at >= vis ? g_hs_ctl_at - vis + 1 : 0;
        float gy = p0.y + H * 0.065f, gh = (p1.y - gy - H * 0.075f) / vis, gx = p0.x + W * 0.02f, gw = p1.x - p0.x - W * 0.04f;
        for (int v = 0; v < vis && first + v < rows_; v++) {
            int i = first + v; float cy = gy + gh * v;
            int on = i == g_hs_ctl_at, chosen = i == 0 ? net_hall_ctl() < 0 : g_hs_ctl_idx[i - 1] == net_hall_ctl();
            ImVec2 c0(gx, cy + 2), c1(gx + gw, cy + gh - 2);
            dl->AddRectFilled(c0, c1, on ? sel_fill : panel);
            if (on || chosen) dl->AddRect(c0, c1, on ? white : gold, 0.0f, 0, H * 0.003f);
            float fs = gh * 0.55f; if (fs > H * 0.03f) fs = H * 0.03f;
            dl->AddText(f, fs, ImVec2(gx + gw * 0.05f, cy + (gh - fs) * 0.5f), chosen ? gold : white, i == 0 ? "Default controls (no name tag)" : g_hs_ctl_names[i - 1]);
        }
    }
    if (g_hs_stage_open && !h.from) {                    /* ---- the stage grid, over everything (2026-12-04: the stages' pictures) */
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 150));
        ImVec2 p0(W * 0.12f, H * 0.08f), p1(W * 0.88f, H * 0.92f);
        hs_slant(dl, p0, p1, H * 0.04f, IM_COL32(26, 30, 72, 250), IM_COL32(8, 9, 24, 250));
        hs_slant_edge(dl, p0, p1, H * 0.04f, IM_COL32(255, 255, 255, 140), H * 0.003f);
        hs_slant(dl, ImVec2(p0.x + H * 0.02f, p0.y + H * 0.02f), ImVec2(p0.x + W * 0.33f, p0.y + H * 0.085f), H * 0.03f, IM_COL32(236, 54, 62, 255), IM_COL32(150, 16, 30, 255));
        hs_text_outline(dl, F, H * 0.045f, ImVec2(p0.x + W * 0.03f, p0.y + H * 0.03f), white, IM_COL32(110, 0, 10, 255), "CHOOSE YOUR STAGE");
        dl->AddText(f, H * 0.02f, ImVec2(p0.x + W * 0.36f, p0.y + H * 0.035f), dim, "Legal stages, hazards off. You and your rival may");
        dl->AddText(f, H * 0.02f, ImVec2(p0.x + W * 0.36f, p0.y + H * 0.06f), dim, "choose different ones: each match takes one of the two.");
        const char *cur = net_hall_stage();
        int rows_ = (HALL_STAGES + HALL_STAGE_COLS - 1) / HALL_STAGE_COLS;
        float gx = p0.x + W * 0.03f, gy = p0.y + H * 0.11f, gw = (p1.x - p0.x - W * 0.06f) / HALL_STAGE_COLS, gh = (p1.y - gy - H * 0.07f) / rows_;
        for (int i = 0; i < HALL_STAGES; i++) {
            float cx = gx + gw * (i % HALL_STAGE_COLS), cy = gy + gh * (i / HALL_STAGE_COLS);
            int on = i == g_hs_stage_at, chosen = !strcmp(cur, k_hall_stages[i].id);
            float g_ = on ? gw * 0.015f * (0.6f + 0.4f * hs_pulse(6)) : 0.0f, kt = gh * 0.12f;
            ImVec2 c0(cx + gw * 0.03f - g_, cy + gh * 0.04f - g_), c1(cx + gw * 0.97f + g_, cy + gh * 0.96f + g_);
            hs_slant(dl, c0, c1, kt, IM_COL32(50, 56, 110, 255), IM_COL32(18, 20, 46, 255));
            if (!strcmp(k_hall_stages[i].id, "random")) {
                float qs = (c1.y - c0.y) * 0.6f;
                hs_text_outline(dl, F, qs, ImVec2((c0.x + c1.x - hs_w(F, qs, "?")) * 0.5f, c0.y + (c1.y - c0.y) * 0.05f), white, IM_COL32(70, 50, 160, 255), "?");
            } else if (!hs_slant_image(dl, ART_STAGE, k_hall_stages[i].id, c0, c1, kt, IM_COL32(255, 255, 255, on ? 255 : 215)))
                hs_spinner(dl, ImVec2((c0.x + c1.x) * 0.5f, (c0.y + c1.y) * 0.45f), gh * 0.1f, IM_COL32(255, 255, 255, 120));
            ImVec2 n0(c0.x, c1.y - (c1.y - c0.y) * 0.22f);
            hs_slant(dl, n0, c1, kt * 0.22f, IM_COL32(0, 0, 0, 170), IM_COL32(0, 0, 0, 230));
            hs_slant_edge(dl, c0, c1, kt, on ? white : chosen ? gold : IM_COL32(255, 255, 255, 60), on ? H * 0.005f : chosen ? H * 0.0035f : H * 0.0015f);
            float fs = (c1.y - n0.y) * 0.62f;
            const char *nm = !strcmp(k_hall_stages[i].id, "random") ? "Random" : k_hall_stages[i].name;
            hs_fit(cut, sizeof cut, f, fs, (c1.x - c0.x) * 0.9f, nm);
            hs_text(dl, f, fs, ImVec2((c0.x + c1.x - hs_w(f, fs, cut)) * 0.5f, n0.y + (c1.y - n0.y - fs) * 0.5f), chosen ? gold : white, cut);
        }
        float bx = p0.x + W * 0.03f, by = p1.y - H * 0.035f, bs = H * 0.024f;
        hs_button(dl, f, bs, &bx, by, "A", "Choose"); hs_button(dl, f, bs, &bx, by, "B", "Back");
        dl->AddText(f, H * 0.02f, ImVec2(bx, by - H * 0.01f), dim, "Random: any of these, each match.");
    }
    hs_toast_draw(dl, f, W, H);
    {   static double opened, last; double now_ = ImGui::GetTime(); if (now_ - last > 0.5) opened = now_; last = now_;      /* (a short fade in when the screen opens) */
        double age = ImGui::GetTime() - opened; if (age < 0.25) dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(8, 7, 20, (int)(255 * (1 - age / 0.25)))); }
    /* ---- the buttons: on a dark bar at the bottom */
    if (!g_hs_pick_open && !g_hs_stage_open) dl->AddRectFilledMultiColor(ImVec2(0, H * 0.918f), ImVec2(W, H), IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 200), IM_COL32(0, 0, 0, 200));
    float bx = x0, by = H * 0.955f, bs = H * 0.026f;
    if (g_hs_pick_open || g_hs_stage_open) by = -H;    /* (the grids show their own keys) */
    if (h.from) { hs_button(dl, f, bs, &bx, by, "A", "Accept"); hs_button(dl, f, bs, &bx, by, "B", "Decline"); }
    else {
        int rematch = h.state == NET_HP_MATCHED && !net_hall_ready();
        const char *aw = "Sit";
        if (g_hs_col == 0) { const NetHallStation *cs = hall_slot(&h, g_hs_row[0] + 1); if (cs && cs->p2 && cs->p1 != h.me && cs->p2 != h.me) { aw = cs->wa_known ? "Line / Watch" : "Get in line"; for (int k = 0; k < cs->nq; k++) if (cs->q[k] == h.me) aw = cs->wmask >> k & 1 ? "Line to play" : "Leave the line";
                                         if (hall_me_in_line(&h, cs) && hall_watcher(&h, h.me)) aw = "Line to play"; } }
        hs_button(dl, f, bs, &bx, by, "A", rematch ? "Rematch" : g_hs_col == 0 ? aw : "Challenge");
        if (h.ready_me >= 0) { if (h.state == NET_HP_SEATED || h.state == NET_HP_MATCHED) hs_button(dl, f, bs, &bx, by, "+", h.ready_me == 1 ? "Not ready" : "Ready"); }
        else if (!rbn_hs_waiting() && !nnhid_pilot_on() && h.state != NET_HP_PLAYING) hs_button(dl, f, bs, &bx, by, "+", "Get ready");
        int wt_ = h.state == NET_HP_QUEUED && hall_watcher(&h, h.me);
        hs_button(dl, f, bs, &bx, by, "B", h.state == NET_HP_FREE ? "Leave the room" : wt_ ? "Stop watching" : h.state == NET_HP_QUEUED ? "Leave the line" : h.ready_me == 1 ? "Cancel the start" : "Stand up");
        if (h.state == NET_HP_QUEUED) hs_button(dl, f, bs, &bx, by, "Y", wt_ ? "Stop watching" : "Leave the line"); else if (h.state != NET_HP_FREE) hs_button(dl, f, bs, &bx, by, "Y", "Stand up");
        else hs_button(dl, f, bs, &bx, by, "Y", "Replays");      /* (2026-12-05) */
        hs_button(dl, f, bs, &bx, by, "X", "Fighter");
        hs_button(dl, f, bs, &bx, by, "R", "Stage");
        hs_button(dl, f, bs, &bx, by, "L", "Controls");
    }
}
/* the hall over the game while F1 is closed and no online fight is shown: who is where, and a challenge waiting */
static int hall_hud_on(void) {
    NetHall h; net_hall_get(&h);
    return h.known && h.status == NET_HALL_IN && rbg_score_slot() < 0;
}
static void draw_hall(void) {
    NetHall h; net_hall_get(&h);
    if (g_open || g_hall_open || !(h.known && h.status == NET_HALL_IN) || rbg_score_slot() >= 0) return;
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, io.DisplaySize.y * 0.14f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.72f);
    if (ImGui::Begin("##hallhud", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) {
        const ImVec4 green(0.45f, 0.9f, 0.45f, 1), amber(1, 0.8f, 0.2f, 1), gold(1.0f, 0.75f, 0.25f, 1);
        ImGui::TextColored(gold, "Hall %s", h.code); ImGui::SameLine(); ImGui::TextDisabled("  %d player%s", h.total, h.total == 1 ? "" : "s");
        for (int i = 0; i < h.nstations; i++) {
            const NetHallStation *s = &h.stations[i];
            int mine = s->p1 == h.me || s->p2 == h.me;
            char line[120];
            if (s->p2) snprintf(line, sizeof line, "%d  %.14s %d - %d %.14s", s->number, net_hall_name(&h, s->p1), s->w1, s->w2, net_hall_name(&h, s->p2));
            else snprintf(line, sizeof line, "%d  %.14s (waits for a rival)", s->number, net_hall_name(&h, s->p1));
            if (s->nq) { size_t l_ = strlen(line); snprintf(line + l_, sizeof line - l_, "  (line: %d)", s->nq); }
            if (mine) ImGui::TextColored(gold, "%s", line); else if (s->playing) ImGui::TextColored(green, "%s", line); else ImGui::Text("%s", line);
        }
        int free_n = 0; char names[160] = ""; size_t nl = 0;
        for (int i = 0; i < h.nmembers; i++) if (!h.members[i].station) { free_n++; if (nl < sizeof names - 20) nl += (size_t)snprintf(names + nl, sizeof names - nl, "%s%.14s", nl ? ", " : "", h.members[i].name); }
        if (free_n) ImGui::TextDisabled("Free: %s", names);
        if (h.from) ImGui::TextColored(amber, "%s challenges you: Capture / F3", h.from_name);
        else if (h.state == NET_HP_MATCHED) ImGui::TextColored(amber, "Your rival: %s. Smash > start", h.opp_name);
        else ImGui::TextDisabled("Capture / F3 / hold -: the hall");
    }
    ImGui::End();
}
/* (2026-11-22) the Battle Arena's table over the game while no fight is on: every player of the room, most wins first */
static int room_score_on(void) {
    NetRoomScore t; net_room_score_get(&t);
    return t.n > 0 && t.age_ms < 7000 && !g_open && !g_hall_open && rbg_score_slot() < 0 && !hall_hud_on() && !dm_fight_on();
}
static void draw_room_score(void) {
    if (!room_score_on()) return;
    NetRoomScore t; net_room_score_get(&t);
    ImGuiIO &io = ImGui::GetIO();
    float ry = io.DisplaySize.y * 0.14f;
    if (ImGui::GetFrameCount() - g_stats_frame <= 1 && g_stats_bottom + 8.0f > ry) ry = g_stats_bottom + 8.0f;      /* (2026-11-23, owner: it lay over the ping / rollback box) below the stats */
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, ry), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.72f);
    if (ImGui::Begin("##roomscore", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) {
        const ImVec4 gold(1.0f, 0.75f, 0.25f, 1);
        ImGui::TextColored(gold, "Arena ranking");
        { static unsigned said; if (said != t.gid) { said = t.gid; printf("menu: the ranking of arena %u drawn over the game: %d players, first %.20s %d-%d%c", t.gid, t.n, t.row[0].name, t.row[0].w, t.row[0].l, 10); fflush(stdout); } }
        if (ImGui::BeginTable("##roomscoret", 6, ImGuiTableFlags_SizingFixedFit)) {
            /* (2026-12-01, owner: each one's rank beside the arena's score) the rank in its colour and the rating */
            ImGui::TableSetupColumn("#"); ImGui::TableSetupColumn("Player"); ImGui::TableSetupColumn("Rank"); ImGui::TableSetupColumn("Rating");
            ImGui::TableSetupColumn("Won"); ImGui::TableSetupColumn("Lost");
            ImGui::TableHeadersRow();
            int place = 0;
            for (int i = 0; i < t.n; i++) {
                if (i == 0 || t.row[i].w != t.row[i - 1].w || t.row[i].l != t.row[i - 1].l) place = i + 1;      /* the same numbers: the same place */
                ImGui::TableNextRow();
                ImVec4 c = t.row[i].me ? gold : ImGui::GetStyleColorVec4(ImGuiCol_Text);
                ImGui::TableNextColumn(); ImGui::TextColored(c, "%d", place);
                ImGui::TableNextColumn();
                if (t.row[i].rank > NET_RANK_NONE) { emblem_item(t.row[i].rank, ImGui::GetTextLineHeight() * 1.15f); ImGui::SameLine(); }   /* (2026-12-01) the rank */
                ImGui::TextColored(c, "%.20s", t.row[i].name);
                ImGui::TableNextColumn();
                {   char rn[32]; int rk = t.row[i].rank;
                    if (rk >= NET_RANK_FIRST) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(rank_color(rk)), "%s", rank_name(rk, rn, sizeof rn));
                    else if (rk == NET_RANK_PLACEMENT) ImGui::TextDisabled("Placement");
                    else ImGui::TextDisabled("-"); }
                ImGui::TableNextColumn();
                if (t.row[i].rating > 0) ImGui::TextColored(c, "%d", t.row[i].rating); else ImGui::TextDisabled("-");
                ImGui::TableNextColumn(); ImGui::TextColored(c, "%d", t.row[i].w);
                ImGui::TableNextColumn(); ImGui::TextColored(c, "%d", t.row[i].l);
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}
static void sec_arena(void) {
    NetArena a;
    net_arena_get(&a);
    const ImVec4 green(0.45f, 0.9f, 0.45f, 1), amber(1, 0.8f, 0.2f, 1), gold(1.0f, 0.75f, 0.25f, 1);
    NetStats ns;
    net_stats_get(&ns);
    {   static int hall_on = -1;                         /* (2026-11-21) hall = on | off, OFF by default: everything of the halls is behind it */
        int now_on = gfx_hall();
        if (hall_on < 0) hall_on = now_on;
        if (onoff("hall", now_on != 0, getenv("SSBU_HALL") == NULL)) { now_on = !now_on; gfx_set_hall(now_on); ini("hall", now_on ? "on" : "off"); printf("menu: halls %s\n", now_on ? "on" : "off"); fflush(stdout); }
        ImGui::SameLine(); ImGui::Text("Halls (beta): a room where several pairs play at the same time");
        if (!now_on) { help("OFF: nothing changes. ON: this game can make or enter a hall (below) and gets the hall's own screen."); ImGui::Separator(); }
    }
    if (gfx_hall() && ns.state == NET_CONNECTED && sec_hall()) return;      /* (in a hall: the room queue below is not for it) */
    if (ns.state != NET_CONNECTED) { help("Not connected to a lobby. Online play: F1 > Online (the arena needs a lobby: a lobby server or Same network)."); return; }
    if (!a.known && !a.making) { ImGui::TextDisabled("Asking the lobby..."); help("No answer after a few seconds: the lobby is an older version without rooms. Everyone: close the game and open Play SSBU.bat (it updates by itself)."); return; }
    float bw = ImGui::GetFontSize() * 12;
    const ImVec4 head(1.0f, 0.55f, 0.35f, 1.0f);
    /* (room, 2026-10-30) the steps, always on top: the players must manage alone (owner) */
    ImGui::TextColored(head, "How it works (take turns, the winner stays)");
    ImGui::TextWrapped("1. One player presses Create a room below (the one with the best internet: their PC carries everyone's connection).");
    ImGui::TextWrapped("2. Everyone else presses Join the queue.");
    ImGui::TextWrapped("3. Close F1 (press F1), go to Smash, choose your fighter and press start.");
    ImGui::TextWrapped("4. Wait on that screen: your match starts by itself when it is your turn.");
    ImGui::TextWrapped("5. Win: you stay and play the next one. Lose: you go to the back. Either way, press start again at the character select.");
    ImGui::TextWrapped("6. To stop playing: Leave the queue. Only the host can close the room or remove someone.");
    ImGui::Separator();
    if (a.making && !a.has_room) {
        ImGui::SetWindowFontScale(1.3f); ImGui::TextColored(amber, "Making your room..."); ImGui::SetWindowFontScale(1.0f);
        help("A few seconds: your PC becomes the connection of everyone in the room, and the other players' games move to it.");
        return;
    }
    if (!a.has_room) {
        ImGui::SetWindowFontScale(1.3f); ImGui::Text("No room is open."); ImGui::SetWindowFontScale(1.0f);
        if (ImGui::Button("Create a room##arena", ImVec2(bw, 0))) net_arena_create();
        help("You become its host: your PC carries everyone's connection, the room has your name, and you can close it or remove a player. Only one room at a time.");
        return;
    }
    ImGui::SetWindowFontScale(1.3f);
    ImGui::TextColored(head, "%s's room", a.is_host ? "Your" : a.host);
    switch (a.in ? a.status : NET_ARENA_OUT) {
    case NET_ARENA_WAITING: ImGui::TextColored(amber, a.place == 1 ? "YOU ARE NEXT." : "In the queue: place %d of %d.", a.place, a.room_players); break;
    case NET_ARENA_TURN: ImGui::TextColored(green, "YOUR TURN against %s!", a.opponent); break;
    case NET_ARENA_PLAYING: ImGui::TextColored(green, "Playing against %s.", a.opponent); break;
    default: ImGui::Text("You are not in the queue."); break;
    }
    ImGui::SetWindowFontScale(1.0f);
    if (a.in && a.status == NET_ARENA_TURN) help("Close F1, go to Smash, choose your fighter and press start (within 2 minutes): the match starts by itself.");
    else if (a.in && a.status == NET_ARENA_WAITING) help("Close F1, go to Smash, choose your fighter and press start, then wait on that screen: your match starts by itself when your turn comes.");
    if (a.in && a.streak) ImGui::TextColored(gold, "%d win%s in a row", a.streak, a.streak == 1 ? "" : "s");
    if (!a.in) { if (ImGui::Button("Join the queue##arena", ImVec2(bw, 0))) net_arena_join(1); }
    else if (ImGui::Button("Leave the queue##arena", ImVec2(bw, 0))) net_arena_join(0);
    if (a.is_host) { ImGui::SameLine(); if (ImGui::Button("Close the room##arena", ImVec2(bw, 0))) net_arena_close(); }
    ImGui::Separator();
    ImGui::TextColored(head, "Match");
    if (a.has_match) {
        ImGui::Text("%s", a.match[0].name);
        if (a.match[0].streak) { ImGui::SameLine(); ImGui::TextColored(gold, "(%d)", a.match[0].streak); }
        ImGui::SameLine(); ImGui::TextDisabled("vs"); ImGui::SameLine(); ImGui::Text("%s", a.match[1].name);
        if (a.match[1].streak) { ImGui::SameLine(); ImGui::TextColored(gold, "(%d)", a.match[1].streak); }
        ImGui::SameLine(); ImGui::TextDisabled(a.match_state == NET_ARENA_PLAYING ? "  playing" : "  starting");
        if (a.is_host) for (int k = 0; k < 2; k++) {
            ImGui::PushID(100 + k);
            if (ImGui::SmallButton("Remove")) net_arena_kick(a.match[k].name);
            ImGui::SameLine(); ImGui::TextDisabled("%s", a.match[k].name);
            ImGui::PopID();
        }
    } else ImGui::TextDisabled("No match yet: two players in the queue are needed.");
    ImGui::Separator();
    ImGui::TextColored(head, "Queue (%d)", a.nqueue);
    for (int i = 0; i < a.nqueue; i++) {
        ImGui::Text("%2d. %s", i + 1, a.queue[i].name);
        if (a.queue[i].streak) { ImGui::SameLine(); ImGui::TextColored(gold, "(%d)", a.queue[i].streak); }
        if (a.is_host) { ImGui::SameLine(); ImGui::PushID(i); if (ImGui::SmallButton("Remove")) net_arena_kick(a.queue[i].name); ImGui::PopID(); }
    }
    if (!a.nqueue) ImGui::TextDisabled("Nobody waiting.");
    ImGui::Separator();
    char rule[200];
    if (a.streak_limit) snprintf(rule, sizeof rule, "The winner stays and plays the next in the queue; after %d wins in a row the winner goes to the back of the queue too. The loser goes to the back.", a.streak_limit);
    else snprintf(rule, sizeof rule, "The winner stays and plays the next in the queue (no limit); the loser goes to the back.");
    help(rule);
}

/* ------------------------------------------------------------------ O1: Online rooms (net_relay.c net_rooms_get) */
static void sec_rooms(void) {
    static NetRoom rooms[32];
    static int sel = -1;
    static char pop_title[96], pop_text[512];
    int state = 0, n = net_rooms_get(rooms, 32, &state);
    {   char c[128]; if (net_account_code(c, sizeof c)) { sec_account_code(); ImGui::Separator(); } }
    if (!state) {
        help("Online play is off: Experimental > Online play.");
        return;
    }
    {   const char *b = net_build_id(), *plus = strchr(b, '+'), *end = plus ? plus : b + strlen(b), *d = end;
        while (d > b && d[-1] != '-') d--;
        ImGui::Text("This game: version"); ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), "%.*s", (int)(end - d), d); }
    ImGui::SameLine(); ImGui::Text("  mods:"); ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f); ImGui::TextUnformatted(net_mods_text()); ImGui::PopTextWrapPos();
    uint32_t match_host = net_match_host();      /* (owner 2026-10-22: no matchmaking from F1; the game's own Online menu will do it) */
    ImGui::Separator();
    help("Every room of your lobby, any version or mod set. Join a room from the game: Local Wireless > Rooms List. "
         "Rooms of another version or mod set are listed there too, but joining one is refused and says why. Select a row for details.");
    ImGui::Separator();
    if (state == 1 && !n) { ImGui::TextDisabled("Asking the lobby..."); return; }
    if (state == 2) { ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "The lobby does not list rooms of other versions (an older lobby server): only the game's own list works."); return; }
    if (!n) { ImGui::TextDisabled("No room is open in this lobby right now. Create one: Local Wireless > Create Room."); return; }
    if (ImGui::BeginTable("rooms", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Host", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Version", ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableSetupColumn("Mods", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Players", ImGuiTableColumnFlags_WidthStretch, 0.5f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 1.1f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < n; i++) {
            const NetRoom &r = rooms[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char id[64];
            snprintf(id, sizeof id, "%s##room%u", r.name[0] ? r.name : "?", r.host);
            if (ImGui::Selectable(id, sel == i, ImGuiSelectableFlags_SpanAllColumns)) {
                sel = i;
                if (r.mine) { snprintf(pop_title, sizeof pop_title, "Your room"); snprintf(pop_text, sizeof pop_text, "This is the room you host."); }
                else if (r.joinable) { snprintf(pop_title, sizeof pop_title, "%s's room", r.name); snprintf(pop_text, sizeof pop_text, "Same version and mods as yours: join it from the game, Local Wireless > Rooms List."); }
                else { snprintf(pop_title, sizeof pop_title, "Cannot join %s's room", r.name); snprintf(pop_text, sizeof pop_text, "%s", r.why); }
                ImGui::OpenPopup("##roomwhy");
            }
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.version[0] ? r.version : "?");
            ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0.0f); ImGui::TextUnformatted(r.mods[0] ? r.mods : "none"); ImGui::PopTextWrapPos();
            ImGui::TableNextColumn(); ImGui::Text("%d / %d", r.players, r.most);
            ImGui::TableNextColumn();
            if (r.mine) ImGui::TextDisabled("yours");
            else if (match_host && r.host == match_host) ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), "YOUR MATCH: join it");
            else if (r.joinable) ImGui::TextColored(r.open ? ImVec4(0.45f, 0.9f, 0.45f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1), "%s", r.open ? "can join" : "full / closed");
            else {
                const char *nl = strchr(r.why, '\n'), *colon = strchr(r.why, ':');
                int len = (int)((colon && (!nl || colon < nl)) ? colon - r.why : nl ? nl - r.why : (ptrdiff_t)strlen(r.why));
                ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%.*s", len, r.why);
            }
        }
        ImGui::EndTable();
    }
    if (ImGui::BeginPopupModal("##roomwhy", NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "%s", pop_title);
        ImGui::Separator();
        ImGui::TextUnformatted(pop_text);
        if (ImGui::Button("OK", ImVec2(ImGui::GetFontSize() * 6, 0))) ImGui::CloseCurrentPopup();
        ImGui::SetItemDefaultFocus();
        ImGui::EndPopup();
    }
}

#ifdef _WIN32
static void about_update_ui(void);                         /* (below: Check for updates) */
#endif
#ifdef __linux__
/* (2026-11-08, owner: "pon ese dropdown en linux tambien": a friend on Linux had no way to choose staging) F1 > About >
 * Version to follow on Linux: play.sh (scripts/run.py) passes GitHub's branches (SSBU_BRANCHES, from git ls-remote) and the
 * clone's own (SSBU_UPDATE_BRANCH); a choice is written to <repo>/update_channel.txt and the next ./play.sh switches the
 * clone to it and builds the game program again (run.py linux_update). Choosing the branch it is on again cancels. */
#include <ctype.h>
static int linux_branch_ok(const char *b) {
    if (!b || !*b || strlen(b) >= 128 || strstr(b, "..") || b[0] == '/' || b[0] == '-') return 0;
    for (const char *q = b; *q; q++) if (!isalnum((unsigned char)*q) && !strchr("._/-", *q)) return 0;
    return 1;
}
static void about_update_ui_linux(void) {
    const char *dir = getenv("SSBU_UPDATE_DIR"), *cur = getenv("SSBU_UPDATE_BRANCH"), *list = getenv("SSBU_BRANCHES");
    const char *now = cur && *cur ? cur : "main";
    static char chosen[128];
    ImGui::Separator();
    if (!dir || !*dir) { ImGui::TextDisabled("Updates: open the game with ./play.sh to choose a version."); return; }
    if (!chosen[0]) snprintf(chosen, sizeof chosen, "%s", now);
    char pick[128] = "";
    ImGui::SetNextItemWidth(320);
    if (ImGui::BeginCombo("Version to follow##branch", !strcmp(chosen, "main") ? "main (normal)" : chosen)) {
        if (ImGui::Selectable("main (normal)", !strcmp(chosen, "main"))) snprintf(pick, sizeof pick, "main");
        for (const char *q = list ? list : ""; *q; ) {
            while (*q == ' ') q++;
            const char *e = strchr(q, ' '); size_t n = e ? (size_t)(e - q) : strlen(q);
            char b[128]; if (n && n < sizeof b) { memcpy(b, q, n); b[n] = 0;
                if (strcmp(b, "main") && linux_branch_ok(b) && ImGui::Selectable(b, !strcmp(chosen, b))) snprintf(pick, sizeof pick, "%s", b); }
            q += n;
        }
        ImGui::EndCombo();
    }
    if (pick[0] && linux_branch_ok(pick)) {
        char p[1024]; snprintf(p, sizeof p, "%s/update_channel.txt", dir);
        snprintf(chosen, sizeof chosen, "%s", pick);
        if (!strcmp(pick, now)) remove(p);
        else { FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%s\n", pick); fclose(f); } }
        printf("menu: version to follow: %s (on %s now; %s)\n", pick, now, strcmp(pick, now) ? "switched at the next ./play.sh" : "nothing to switch"); fflush(stdout);
    }
    if (strcmp(chosen, now)) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1), "Close the game and open ./play.sh again: it switches to \"%s\" and builds it (a few minutes).", chosen);
    else help(strcmp(now, "main") ? "You are on a TEST version. To go back: choose \"main (normal)\", close the game, open ./play.sh again."
                                  : "main = the normal version. To test another: choose it, close the game, open ./play.sh again.");
}
#endif
static void sec_about(void) {
#ifdef _WIN32
    ImGui::Text("SSBU native: Super Smash Bros. Ultimate, statically recompiled for Windows");
#elif defined(__APPLE__)
    ImGui::Text("SSBU native: Super Smash Bros. Ultimate, statically recompiled for macOS");
#else
    ImGui::Text("SSBU native: Super Smash Bros. Ultimate, statically recompiled for Linux");
#endif
    ImGui::Text("Version %s (runtime built %s %s)", ssbu_version(), __DATE__, __TIME__);
    ImGui::Text("Renderer: Vulkan on %s", nvn_vk_device_name());
    ImGui::Text("Settings menu: Dear ImGui %s (MIT licence, Omar Cornut and contributors)", ImGui::GetVersion());
    ImGui::Text("graphics.ini: %s", gfx_options()->path);
    ImGui::Text("controllers.ini: %s", nnpad_config_path());
#ifdef _WIN32
    about_update_ui();
#endif
#ifdef __linux__
    about_update_ui_linux();
#endif
    ImGui::Separator();
    help("No game content is part of this program: it runs the game files you dumped from your own console.");
}

static void draw_overlay(void) {
    float sum = 0;
    int n = 0;
    for (int i = 0; i < 120; i++) if (g_ft[i] > 0) { sum += g_ft[i]; n++; }
    float avg = n ? sum / (float)n : 0;
    ImGui::SetNextWindowPos(ImVec2(8, g_open ? ImGui::GetFrameHeight() + 8 : 8), ImGuiCond_Always);      /* below the menu bar while the menu is open */
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##frametime", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    ImGui::Text("%.2f ms  %.0f fps", avg, avg > 0 ? 1000.0f / avg : 0.0f);
    ImGui::PlotLines("##ft", g_ft, 120, g_ft_pos, NULL, 0.0f, 33.4f, ImVec2(ImGui::GetFontSize() * 9, ImGui::GetFontSize() * 2.5f));
    ImGui::End();
}

static void exit_game(void) {                              /* F1 -> Exit game: the exit handlers run, then a hard end if one hangs */
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return;
    printf("menu: exit game\n");
    fflush(stdout);
    CreateThread(NULL, 0, restart_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, [](LPVOID) -> DWORD { Sleep(4000); fflush(stdout); _Exit(0); return 0; }, NULL, 0, NULL);
}

/* (2026-11-04, owner) online fights read every controller as a Pro Controller (nnhid.c npad_style), a GameCube one too, so
 * a GameCube player's buttons must be set up on the game's PRO CONTROLLER controls. Said once per run, 20 s after the start
 * or when a GameCube controller first shows up later: the short note at the bottom (menu_toast: no input, gone after 10 s;
 * the owner: "it must not get in the way"). SSBU_GC_PRO_NOTE=0: never. */
static const char k_gc_pro_note[] = "GameCube controller: set up your buttons on the PRO CONTROLLER (Options > Controls).\n"
                                    "Online every controller is read as a Pro Controller.\n"
                                    "Control de GameCube: configura tus botones en el PRO CONTROLLER.";
static void gc_pro_notice(void) {
    static int done = -1; static ULONGLONG t0, next;
    if (done < 0) { const char *e = getenv("SSBU_GC_PRO_NOTE"); done = e && e[0] == '0'; }
    if (done) return;
    ULONGLONG t = GetTickCount64();
    if (!t0) t0 = t;
    if (t - t0 < 20000 || t < next) return;
    next = t + 1000;
    if (g_open || popup_on() || toast_on()) return;
    for (int p = 0; p < 8; p++) if (nnpad_is_gc(p)) {
        menu_toast(k_gc_pro_note, 10000); done = 1;
        printf("menu: note: a GameCube controller (player %d): its buttons are set up on the Pro Controller (online every controller is one)\n", p + 1); fflush(stdout);
        break;
    }
}

#include "tourney_screen.inc"                  /* (2026-12-05) the Tournament screen (every platform) */
#include "ad_banner.inc"                       /* (2026-12-08) the main menu's banners (every platform) */
/* (2026-12-09, owner: the Ranked Room is hard to find for someone new) a card at the top left of the main menu while not in
 * the Ranked Room: "JUGAR EN LÍNEA", Y held 1 s enters (it fills while held). Takes no input itself (room_page_tick reads Y). */
static int rr_card_on(void) { NetHall h; net_hall_get(&h); return rr_hint_on(&h); }
static void draw_rr_hint(void) {
    if (!rr_card_on()) return;
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *f = g_font_game ? g_font_game : ImGui::GetFont();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    (void)W;
    const float t1 = H * 0.034f, t2 = H * 0.022f, pad = H * 0.016f;
    const char *l1 = "JUGAR EN LÍNEA", *l2 = "Ranked Room: ranking, torneos", *hold = "mantén: entrar";
    float kw = hs_w(f, t2 * 0.9f, hs_kb_label("Y")) + t2 * 0.74f;
    float w1 = hs_w(f, t1, l1), w2 = hs_w(f, t2, l2), w3 = kw + t2 * 0.4f + hs_w(f, t2, hold);
    float cw = (w1 > w2 ? w1 : w2); if (w3 > cw) cw = w3; cw += pad * 2;
    float ch = pad * 2 + t1 + t2 * 1.35f + t2 * 1.9f;
    float x0 = H * 0.025f, y0 = H * 0.03f, pulse = 0.5f + 0.5f * sinf((float)ImGui::GetTime() * 3.0f);
    ImVec2 a(x0, y0), z(x0 + cw, y0 + ch);
    dl->AddRectFilled(ImVec2(a.x + H * 0.005f, a.y + H * 0.007f), ImVec2(z.x + H * 0.005f, z.y + H * 0.007f), IM_COL32(0, 0, 0, 110), H * 0.014f);
    dl->AddRectFilledMultiColor(a, z, IM_COL32(30, 150, 75, 238), IM_COL32(30, 150, 75, 238), IM_COL32(6, 60, 30, 238), IM_COL32(6, 60, 30, 238));
    float held = g_rr_y_t0 ? (float)(GetTickCount64() - g_rr_y_t0) / 1000.0f : 0.0f;
    if (held > 0) dl->AddRectFilled(a, ImVec2(a.x + cw * (held > 1 ? 1 : held), z.y), IM_COL32(140, 255, 170, 90));
    dl->AddRect(a, z, IM_COL32(140, 255, 170, (int)(150 + 105 * pulse)), H * 0.014f, 0, H * 0.003f + H * 0.002f * pulse);
    float y = y0 + pad;
    dl->AddText(f, t1, ImVec2(x0 + pad + H * 0.002f, y + H * 0.002f), IM_COL32(0, 0, 0, 150), l1);
    dl->AddText(f, t1, ImVec2(x0 + pad, y), IM_COL32(255, 255, 255, 255), l1);
    y += t1 * 1.15f;
    dl->AddText(f, t2, ImVec2(x0 + pad, y), IM_COL32(200, 255, 210, 255), l2);
    y += t2 * 1.35f + t2 * 0.95f;
    float x = x0 + pad;
    hs_button(dl, f, t2, &x, y, "Y", hold);
}
#include "replay_screen.inc"                   /* (2026-12-05) the Replays screen and the bar of a replay playing (every platform) */
#ifdef _WIN32
/* (fork, 2026-11-01) a newer version found while playing: "Play SSBU.bat" (run.py update_watch) asks GitHub every 10 minutes
 * and writes SSBU_UPDATE_FLAG (the new commit's first 7 characters). Here: a message (again every 20 minutes) and, at the top
 * of F1, "Update and restart": the launcher (SSBU_UPDATE_CMD) starts in a new window, waits for this game to close
 * (SSBU_UPDATE_WAIT_PID), installs the update (auto_update) and opens the game again. Nothing without the variables (a git
 * checkout, auto_update = off, a test run). */
static char g_upd[16];
static void update_check(void) {                           /* render thread, every frame: the file is read every 10 s */
    static int on = -1; static ULONGLONG next_read, next_say;
    if (on < 0) on = getenv("SSBU_UPDATE_FLAG") && getenv("SSBU_UPDATE_CMD");
    if (!on) return;
    ULONGLONG t = GetTickCount64();
    if (!g_upd[0] && t >= next_read) {
        next_read = t + 10000;
        FILE *f = fopen(getenv("SSBU_UPDATE_FLAG"), "r");
        if (f) {
            char b[16] = "";
            if (fgets(b, sizeof b, f)) b[strcspn(b, "\r\n")] = 0;
            fclose(f);
            snprintf(g_upd, sizeof g_upd, "%s", b[0] ? b : "new");
            printf("menu: a new version of the game is ready (%s): F1 > Update and restart\n", g_upd); fflush(stdout);
        }
    }
    if (g_upd[0] && t >= next_say) {
        next_say = t + 20 * 60000;
        menu_popup("New version", "A new version of the game is ready.\nPress F1 (or Home on the controller) and choose \"Update and restart\".\n"
                   "The game closes, installs it (about a minute) and opens again by itself.");
    }
}
/* (2026-11-05, owner: "si alguien dice que no también tiene que tener un mensaje en el juego") run.py could not allow the game
 * in the Windows Firewall (the administrator prompt refused, or a block rule left): SSBU_FIREWALL = blocked / missing. Said at
 * the top 25 s after the start, and at the bottom in each online match that still goes through the server 10 s after its
 * start (the other player cannot reach this PC directly: higher ping). SSBU_FIREWALL unset: never. */
static const char k_fw_text[] =
    "Windows Firewall is blocking the game: other players cannot reach you directly, so matches go through the server (higher ping).\n"
    "Fix: close the game, open it with \"Play SSBU.bat\" and press YES when Windows asks for permission.\n"
    "El Firewall de Windows bloquea el juego: tus partidas van por el servidor (mas ping). Cierra el juego, abrelo con\n"
    "\"Play SSBU.bat\" y presiona SI cuando Windows pida permiso.";
#ifdef _WIN32
extern "C" int rbn_started(void);
extern "C" int net_rb_direct(void);
#endif
static void firewall_notice(void) {
    static int state = -1; static ULONGLONG t0, next, match_t0; static int start_done, match_said;
    if (state < 0) { const char *e = getenv("SSBU_FIREWALL"); state = e && (!strcmp(e, "blocked") || !strcmp(e, "missing")); }
    if (!state) return;
    ULONGLONG t = GetTickCount64();
    if (!t0) t0 = t;
    if (t < next) return;
    next = t + 1000;
    if (!start_done && t - t0 >= 25000 && !g_open && !popup_on()) {
        start_done = 1;
        menu_popup("Windows Firewall", k_fw_text);
        printf("menu: note: the Windows Firewall does not allow the game (%s): told on screen\n", getenv("SSBU_FIREWALL")); fflush(stdout);
    }
#ifdef _WIN32
    if (!rbn_started()) { match_t0 = 0; match_said = 0; return; }
    if (!match_t0) match_t0 = t;
    if (!match_said && t - match_t0 >= 10000 && !net_rb_direct() && !toast_on()) {
        match_said = 1;
        menu_toast("Firewall blocks the game: match via server (more ping). Next start press YES.\n"
                   "El Firewall bloquea el juego: partida por el servidor. Al abrir presiona SI.", 12000);
        printf("menu: note: this match goes through the server and the Windows Firewall does not allow the game: told on screen\n"); fflush(stdout);
    }
#endif
}
static void update_and_restart(void);
/* (2026-11-02) F1 > About > "Check for updates": GitHub's newest commit of the project (the repository "Play SSBU.bat"
 * updates from) asked NOW, on a thread of its own (winhttp.dll loaded when pressed: no new link library), and compared with
 * this copy's (SSBU_UPDATE_HAVE, run.py: the installed commit, or the git checkout's HEAD). A newer one is written to
 * SSBU_UPDATE_FLAG, so "Update and restart" appears at once (update_check). */
typedef void *(WINAPI *WhOpen)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
typedef void *(WINAPI *WhConnect)(void *, LPCWSTR, WORD, DWORD);
typedef void *(WINAPI *WhOpenRequest)(void *, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR *, DWORD);
typedef BOOL (WINAPI *WhSend)(void *, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);
typedef BOOL (WINAPI *WhReceive)(void *, LPVOID);
typedef BOOL (WINAPI *WhRead)(void *, LPVOID, DWORD, LPDWORD);
typedef BOOL (WINAPI *WhClose)(void *);
static volatile LONG g_chk_state;                          /* 0 never, 1 asking, 2 the newest, 3 a newer one, 4 could not ask */
static char g_chk_latest[16];
static char g_chk_rt[8], g_chk_rt_have[8];                 /* (2026-11-03) the published game program's commit, this exe's */
static volatile LONG g_chk_exe_old;                         /* 1: this game program is not the published one */
/* GET https://<host><path> into buf (at most cap - 1 bytes, NUL-ended); the bytes read */
static DWORD wh_get(HMODULE w, const wchar_t *host, const wchar_t *path, const wchar_t *hdr, char *buf, DWORD cap) {
    WhOpen open_ = (WhOpen)GetProcAddress(w, "WinHttpOpen"); WhConnect conn = (WhConnect)GetProcAddress(w, "WinHttpConnect");
    WhOpenRequest req = (WhOpenRequest)GetProcAddress(w, "WinHttpOpenRequest"); WhSend send_ = (WhSend)GetProcAddress(w, "WinHttpSendRequest");
    WhReceive recv_ = (WhReceive)GetProcAddress(w, "WinHttpReceiveResponse"); WhRead read_ = (WhRead)GetProcAddress(w, "WinHttpReadData");
    WhClose close_ = (WhClose)GetProcAddress(w, "WinHttpCloseHandle");
    DWORD got = 0;
    if (!(open_ && conn && req && send_ && recv_ && read_ && close_) || cap < 2) return 0;
    void *s = open_(L"ssbu-recomp", 0 /* default proxy */, NULL, NULL, 0);
    void *c = s ? conn(s, host, 443, 0) : NULL;
    void *r = c ? req(c, L"GET", path, NULL, NULL, NULL, 0x00800000 /* WINHTTP_FLAG_SECURE */) : NULL;
    if (r && send_(r, hdr, hdr ? (DWORD)-1 : 0, NULL, 0, 0, 0) && recv_(r, NULL)) {
        DWORD n = 0;
        while (got < cap - 1 && read_(r, buf + got, cap - 1 - got, &n) && n) got += n;
    }
    if (r) close_(r);
    if (c) close_(c);
    if (s) close_(s);
    buf[got] = 0;
    return got;
}
/* (2026-11-03) the update channel: the branch this copy follows (run.py SSBU_UPDATE_BRANCH: main, or staging when
 * <repo>\update_channel.txt says so: test versions for the friends who help test). The check asks GitHub for that branch. */
static char g_chk_branch[128] = "main";
static const char *upd_branch(void) { const char *b = getenv("SSBU_UPDATE_BRANCH"); return b && *b ? b : "main"; }
static int upd_repo_is_git(void) {
    const char *d = getenv("SSBU_UPDATE_DIR"); char p[MAX_PATH];
    if (!d || !*d) return 0;
    snprintf(p, sizeof p, "%s\\.git", d);
    return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}
/* (2026-11-05, owner: "check for updates in staging deberia de ser un dropdown con las diferentes ramas") any branch of the
 * repository can be followed: update_channel.txt holds its name (update.py channel_branch accepts any valid branch name);
 * main deletes the file. A name with characters a branch cannot have is refused. */
static int upd_branch_ok(const char *b) {
    if (!b || !*b || strlen(b) >= sizeof g_chk_branch || strstr(b, "..") || b[0] == '/' || b[0] == '-') return 0;
    for (const char *q = b; *q; q++) if (!isalnum((unsigned char)*q) && !strchr("._/-", *q)) return 0;
    return 1;
}
static void upd_set_channel(const char *branch) {        /* written for run.py / update.py (the next start and Update and restart) */
    if (!upd_branch_ok(branch)) branch = "main";
    int test = strcmp(branch, "main") != 0;
    const char *d = getenv("SSBU_UPDATE_DIR"); char p[MAX_PATH];
    if (d && *d) {
        snprintf(p, sizeof p, "%s\\update_channel.txt", d);
        if (test) { FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%s\n", branch); fclose(f); } } else DeleteFileA(p);
    }
    _putenv_s("SSBU_UPDATE_BRANCH", branch);
    printf("menu: update channel: %s%s (%s)\n", branch, test ? " (TEST versions)" : " (normal)", d && *d ? d : "no folder known"); fflush(stdout);
}
/* (2026-11-05) the repository's branches, asked from GitHub on a thread when F1 > About first shows the list (or Refresh) */
#define UPD_NB 48
static char g_br[UPD_NB][128]; static volatile LONG g_br_n, g_br_state;   /* state: 0 never, 1 asking, 2 done, 3 failed */
static DWORD WINAPI branches_thread(LPVOID unused) {
    (void)unused;
    static char js[96 * 1024];
    HMODULE w = LoadLibraryW(L"winhttp.dll");
    DWORD n = w ? wh_get(w, L"api.github.com", L"/repos/Rsoto95/latam-smash-club/branches?per_page=100", L"Accept: application/vnd.github+json\r\n", js, sizeof js) : 0;
    int k = 0;
    if (n) {
        const char *q = js;
        while (k < UPD_NB && (q = strstr(q, "\"name\"")) != NULL) {
            q += 6; while (*q == ' ' || *q == ':') q++;
            if (*q != '"') continue;
            q++; const char *e = strchr(q, '"'); if (!e) break;
            char b[128]; size_t len = (size_t)(e - q); if (len >= sizeof b) { q = e; continue; }
            memcpy(b, q, len); b[len] = 0; q = e + 1;
            if (upd_branch_ok(b)) snprintf(g_br[k++], sizeof g_br[0], "%s", b);
        }
    }
    InterlockedExchange(&g_br_n, k);
    printf("menu: branches on GitHub: %d%s\n", k, n ? "" : " (GitHub could not be asked)"); fflush(stdout);
    InterlockedExchange(&g_br_state, k ? 2 : 3);
    return 0;
}
static void upd_ask_branches(void) {
    InterlockedExchange(&g_br_state, 1);
    HANDLE t = CreateThread(NULL, 0, branches_thread, NULL, 0, NULL); if (t) CloseHandle(t); else InterlockedExchange(&g_br_state, 3);
}
static DWORD WINAPI update_ask_thread(LPVOID unused) {
    (void)unused;
    char got[64] = ""; DWORD n = 0;
    HMODULE w = LoadLibraryW(L"winhttp.dll");
    wchar_t path[300], ipath[300];
    swprintf(path, 300, L"/repos/Rsoto95/latam-smash-club/commits/%hs", g_chk_branch);
    swprintf(ipath, 300, L"/Rsoto95/latam-smash-club/%hs/scripts/install.py", g_chk_branch);
    if (w) n = wh_get(w, L"api.github.com", path, L"Accept: application/vnd.github.sha\r\n", got, sizeof got);
    /* (2026-11-03) the game program too: the release the newest install.py names (runtime-<commit>) against this exe's version
     * ("<date>.<time>-<commit>"). A friend's code was the newest while the program was the old one, and this said "latest". */
    InterlockedExchange(&g_chk_exe_old, 0);
    {   static char inst[96 * 1024];
        const char *v = ssbu_version(), *dash = v ? strrchr(v, '-') : NULL;
        snprintf(g_chk_rt_have, sizeof g_chk_rt_have, "%.7s", dash ? dash + 1 : "");
        DWORD k = w ? wh_get(w, L"raw.githubusercontent.com", ipath, NULL, inst, sizeof inst) : 0;
        const char *m = k ? strstr(inst, "/releases/download/runtime-") : NULL;
        g_chk_rt[0] = 0;
        if (m) {
            m += strlen("/releases/download/runtime-");
            int hex = 1; for (int i = 0; i < 7 && hex; i++) hex = isxdigit((unsigned char)m[i]);
            if (hex) snprintf(g_chk_rt, sizeof g_chk_rt, "%.7s", m);
        }
        if (g_chk_rt[0] && g_chk_rt_have[0] && _strnicmp(g_chk_rt, g_chk_rt_have, 7)) InterlockedExchange(&g_chk_exe_old, 1);
        if (g_chk_rt[0]) {                                  /* (2026-11-05) the Online button's gate: only from an answer GitHub gave */
            void ver_result(int old); ver_result(g_chk_exe_old != 0);
        }
    }
    int ok = n >= 40; for (int i = 0; i < 40 && ok; i++) ok = isxdigit((unsigned char)got[i]);
    if (!ok) { printf("menu: check for updates: GitHub could not be asked\n"); fflush(stdout); InterlockedExchange(&g_chk_state, 4); return 0; }
    snprintf(g_chk_latest, sizeof g_chk_latest, "%.7s", got);
    const char *have = getenv("SSBU_UPDATE_HAVE");
    int newer = (have && *have && _strnicmp(have, got, 7) != 0) || g_chk_exe_old;
    printf("menu: check for updates (branch %s): GitHub has %s, this copy %s; game program published %s, this one %s: %s\n", g_chk_branch, g_chk_latest, have && *have ? have : "(not known)",
           g_chk_rt[0] ? g_chk_rt : "?", g_chk_rt_have, newer ? "a NEWER version" : have && *have ? "the newest" : "?"); fflush(stdout);
    if (newer && getenv("SSBU_UPDATE_FLAG")) { FILE *f = fopen(getenv("SSBU_UPDATE_FLAG"), "w"); if (f) { fputs(g_chk_latest, f); fclose(f); } snprintf(g_upd, sizeof g_upd, "%s", g_chk_latest); }
    InterlockedExchange(&g_chk_state, newer ? 3 : 2);
    return 0;
}
/* (2026-11-05, owner) the Online button only with the newest game program of the branch this copy follows (the check above,
 * at the start and again at every online login). GitHub not reachable: never blocked. SSBU_VERSION_CHECK=0: no gate. */
static volatile LONG g_ver_old, g_ver_asked, g_ver_again, g_ver_block, g_ver_logins;   /* block: the gate in use, changed only at a login (never in the middle of an arena) */
static ULONGLONG g_ver_told;
void ver_result(int old) {
    if (!g_ver_logins) InterlockedExchange(&g_ver_block, old);     /* (before the first login: the start's answer is the gate) */
    if (InterlockedExchange(&g_ver_old, old) != old || old) { printf("menu: version check: this game program is %s (%s here, %s published on %s)\n", old ? "OLD: the Online button is blocked until it is updated" : "the newest", g_chk_rt_have, g_chk_rt, g_chk_branch); fflush(stdout); }
}
static int ver_gate_off(void) { static int off = -1; if (off < 0) { const char *e = getenv("SSBU_VERSION_CHECK"); off = e && e[0] == '0'; } return off; }
/* (2026-12-06, owner) the Ranked Room opens only with the newest game program of this copy's branch (the same check;
 * GitHub not reachable or not answered yet: open). SSBU_VERSION_CHECK=0: no gate. */
int ver_rr_blocked(void) {
    if (ver_gate_off() || !g_ver_old) return 0;
    popup_for("UPDATE THE GAME TO ENTER THE RANKED ROOM", getenv("SSBU_UPDATE_CMD")
        ? "Your version of the game is old: the Ranked Room opens only with the newest one.\n"
          "Press F1 (or Home on the controller) > About > \"Update and restart\".\n"
          "The game closes, installs the new version (about a minute) and opens again by itself."
        : "Your version of the game is old: the Ranked Room opens only with the newest one.\n"
          "Close the game and open it again with \"Play SSBU.bat\": it updates by itself at the start.\n"
          "(Linux / macOS: run the installer of the guide again.)", 15000);
    printf("menu: Ranked Room button: blocked, this game program is old (%s here, %s published)\n", g_chk_rt_have, g_chk_rt); fflush(stdout);
    return 1;
}
extern "C" int menu_online_blocked(void) {
    if (online_mode_closed_tell()) return 1;
    if (ver_gate_off() || !g_ver_block) return 0;
    ULONGLONG t = GetTickCount64();
    if (t - g_ver_told > 15000) {
        g_ver_told = t;
        popup_for("UPDATE THE GAME TO PLAY ONLINE", getenv("SSBU_UPDATE_CMD")
            ? "Your version of the game is old: Online is closed until you update it.\n"
              "Press F1 (or Home on the controller) > About > \"Update and restart\".\n"
              "The game closes, installs the new version (about a minute) and opens again by itself."
            : "Your version of the game is old: Online is closed until you update it.\n"
              "Close the game and open it again with \"Play SSBU.bat\": it updates by itself at the start.\n"
              "(Linux / macOS: run the installer of the guide again.)", 15000);
        printf("menu: Online button: blocked, this game program is old (%s here, %s published)\n", g_chk_rt_have, g_chk_rt); fflush(stdout);
    }
    return 1;
}
extern "C" void menu_online_entered(void) {           /* an online login: the newest answer becomes the gate, and GitHub is asked again */
    InterlockedIncrement(&g_ver_logins); InterlockedExchange(&g_ver_block, g_ver_old); InterlockedExchange(&g_ver_again, 1);
}
static void upd_start_check(const char *branch);
static void ver_tick(void) {                             /* render thread, every frame */
    if (ver_gate_off()) return;
    if (!g_ver_asked) { g_ver_asked = 1; upd_start_check(upd_branch()); return; }
    if (g_ver_again && g_chk_state != 1) { InterlockedExchange(&g_ver_again, 0); upd_start_check(upd_branch()); }
}
static void upd_start_check(const char *branch) {
    snprintf(g_chk_branch, sizeof g_chk_branch, "%s", branch);
    InterlockedExchange(&g_chk_state, 1);
    HANDLE t = CreateThread(NULL, 0, update_ask_thread, NULL, 0, NULL); if (t) CloseHandle(t); else InterlockedExchange(&g_chk_state, 4);
}
static char g_stg_want[128];                           /* (2026-11-05) the test branch chosen in the list, asked about in the warning */
static void about_update_ui(void) {
    ImGui::Separator();
    LONG st = g_chk_state;
    const char *cur = upd_branch();
    int test = strcmp(cur, "main") != 0, git = upd_repo_is_git();
    if (git) ImGui::TextDisabled("Updates: this copy is a git checkout (branch %s): the version chosen below is switched to with git at \"Update and restart\".", cur);
    else if (test) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1), "Updates: TEST branch \"%s\" (test versions: they may break; thanks for testing).", cur);
    else ImGui::TextDisabled("Updates: normal (main).");
    if (st == 1) ImGui::BeginDisabled();
    if (ImGui::Button(st == 1 ? "Checking..." : "Check for updates")) upd_start_check(cur);
    if (st == 1) ImGui::EndDisabled();
    {   /* (2026-11-05, owner) a list of the repository's branches instead of one "staging" button: a change being tried is put
         * on a branch of its own, and the friends who test it choose it here (main = the normal version). (2026-11-05, owner:
         * "cuando yo abro Play ssbu no veo la opcion de elegir ramas") a git checkout has the list too: run.py dev_update
         * switches it (git checkout) to the branch update_channel.txt names at "Update and restart". */
        if (g_br_state == 0) upd_ask_branches();
        ImGui::SetNextItemWidth(320);
        if (ImGui::BeginCombo("Version to follow##branch", test ? cur : "main (normal)")) {
            if (ImGui::Selectable("main (normal)", !test) && test) { upd_set_channel("main"); upd_start_check("main"); }
            LONG nb = g_br_n;
            for (int i = 0; i < nb; i++) {
                if (!strcmp(g_br[i], "main")) continue;
                if (ImGui::Selectable(g_br[i], !strcmp(g_br[i], cur)) && strcmp(g_br[i], cur)) snprintf(g_stg_want, sizeof g_stg_want, "%s", g_br[i]);
            }
            if (g_br_state == 1) ImGui::TextDisabled("asking GitHub for the branches...");
            else if (g_br_state == 3) ImGui::TextDisabled("GitHub could not be asked");
            ImGui::EndCombo();
        }
        if (g_stg_want[0] && !ImGui::IsPopupOpen("TEST VERSION##branch")) ImGui::OpenPopup("TEST VERSION##branch");
        ImGui::SameLine();
        if (g_br_state == 1) ImGui::BeginDisabled();
        if (ImGui::Button("Refresh list")) upd_ask_branches();
        if (g_br_state == 1) ImGui::EndDisabled();
    }
    /* (2026-11-04) the move to a test version is asked first: the button was easy to press by friends who do not want to test */
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("TEST VERSION##branch", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.2f, 1), "WARNING: you are about to follow the TEST branch \"%s\".", g_stg_want);
        ImGui::Spacing();
        ImGui::TextUnformatted("A test branch gets changes BEFORE they are checked. It can:\n"
                               "  - crash or freeze the game,\n"
                               "  - play badly online (slow, desyncs) or not work at all,\n"
                               "  - change several times a day.\n"
                               "Players on the normal version may not be able to play with you.\n\n"
                               "If you just want to play, choose \"No, keep my version\".\n"
                               "To come back later: F1 > About > Version to follow > \"main (normal)\".");
        ImGui::Spacing();
        if (ImGui::Button("No, keep my version")) { g_stg_want[0] = 0; ImGui::CloseCurrentPopup(); }
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button("Yes, I want to test it")) {
            char b[128]; snprintf(b, sizeof b, "%s", g_stg_want);
            upd_set_channel(b); upd_start_check(b);
            printf("menu: test branch %s chosen after the warning\n", b); fflush(stdout);
            g_stg_want[0] = 0; ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!test) ImGui::TextDisabled("Test branches = changes being tried, before everyone gets them: they can crash. Only if you want to test; it asks first.");
    if (test) ImGui::TextDisabled("After choosing a version: \"Update and restart\" below installs it.");
    const char *have = getenv("SSBU_UPDATE_HAVE");
    if (st == 2 && have && *have) ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1), "You have the latest version (%s).", g_chk_latest);
    else if (st == 2) ImGui::TextDisabled("The newest on GitHub is %s; this copy's is not known: start the game with \"Play SSBU.bat\".", g_chk_latest);
    else if (st == 3 && getenv("SSBU_UPDATE_CMD")) {
        if (g_chk_exe_old) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1), "A new game program is out (%s; this one is %s).", g_chk_rt, g_chk_rt_have);
        else ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1), "A new version is ready (%s).", g_chk_latest);
        ImGui::SameLine();
        if (ImGui::Button("Update and restart##about")) ImGui::OpenPopup("Update the game?##about");
        if (ImGui::BeginPopupModal("Update the game?##about", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("The game closes, installs the new version (about a minute) and opens again by itself.");
            if (ImGui::Button("Yes, update now")) { update_and_restart(); ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Not now")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    else if (st == 3) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1), "A new version is on GitHub (%s): close the game and open it with \"Play SSBU.bat\".", g_chk_latest);
    else if (st == 4) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1), "GitHub could not be asked: check your internet and try again.");
    else ImGui::TextDisabled("Asks GitHub now whether a newer version of the game is out.");
}
static void update_and_restart(void) {
    wchar_t pid[16], *cmd = _wcsdup(_wgetenv(L"SSBU_UPDATE_CMD") ? _wgetenv(L"SSBU_UPDATE_CMD") : L"");
    const wchar_t *dir = _wgetenv(L"SSBU_UPDATE_DIR");
    swprintf(pid, 16, L"%lu", GetCurrentProcessId());
    SetEnvironmentVariableW(L"SSBU_UPDATE_WAIT_PID", pid);  /* (the new launcher waits for this game to close) */
    STARTUPINFOW si; PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    printf("menu: update and restart: %ls\n", cmd); fflush(stdout);
    if (cmd[0] && CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, dir, &si, &pi)) {
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        exit_game();
    } else { printf("menu: update and restart FAILED (error %lu): close the game and open Play SSBU.bat\n", GetLastError()); fflush(stdout); }
    free(cmd);
}
static void update_banner(void) {                          /* the top of every F1 section */
    if (!g_upd[0]) return;
    ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f), "A new version of the game is ready.");
    ImGui::SameLine();
    if (ImGui::Button("Update and restart")) ImGui::OpenPopup("Update the game?");
    if (ImGui::BeginPopupModal("Update the game?", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("The game closes now. A window installs the new version (about a minute: do not close it),\n"
                    "then the game opens again by itself. Finish your match first: it is not saved.");
        if (ImGui::Button("Yes, update now")) { update_and_restart(); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Not now") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::Separator();
}
#else
static void ver_tick(void) {}
int ver_rr_blocked(void) { return 0; }
extern "C" int menu_online_blocked(void) { return online_mode_closed_tell(); }
extern "C" void menu_online_entered(void) {}
static void update_check(void) {}
static void update_banner(void) {}
static void firewall_notice(void) {}      /* run.py asks the Windows Firewall only (SSBU_FIREWALL) */
#endif
static void draw_menu(int cw, int ch) {
    if (ImGui::BeginMainMenuBar()) {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.2f, 1.0f), "SSBU native");
        for (int i = 0; i < SEC_N; i++) if (ImGui::MenuItem(k_sections[i], NULL, g_section == i)) g_section = i;
        ImGui::TextDisabled("   F1 / Home: close   L / R: section");
        ImGui::EndMainMenuBar();
    }
    ImGuiIO &io = ImGui::GetIO();
    ImVec2 size(io.DisplaySize.x * 0.62f, io.DisplaySize.y * 0.78f);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.53f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    char title[64];
    snprintf(title, sizeof title, "%s###settings", k_sections[g_section]);
    if (g_section_req >= 0) ImGui::SetNextWindowFocus();
    ImGui::Begin(title, NULL, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
    g_section_req = -1;
    update_banner();
    ImGui::BeginChild("body", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * (restart_pending() ? 2.2f : 1.2f)), ImGuiChildFlags_NavFlattened);
    ImGui::PushItemWidth(ImGui::GetFontSize() * 14);
    switch (g_section) {
    case SEC_DISPLAY: sec_display(cw, ch); break;
    case SEC_GRAPHICS: sec_graphics(); break;
    case SEC_AUDIO: sec_audio(); break;
    case SEC_CONTROLS: sec_controls(); break;
    case SEC_GAMEPLAY: sec_gameplay(); break;
    case SEC_EXPERIMENTAL: sec_experimental(); break;
    case SEC_ROOMS: sec_rooms(); break;
    case SEC_ARENA: sec_arena(); break;
    case SEC_DLC: sec_dlc(); break;
    case SEC_LANG: sec_lang(); break;
    case SEC_LOG: sec_log(); break;
    default: sec_about(); break;
    }
    ImGui::PopItemWidth();
    ImGui::EndChild();
    if (restart_pending()) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "Saved. The settings marked [restart: changed] take effect at the next start.");
    if (ImGui::Button("Close")) menu_request_toggle();
    ImGui::SameLine();
    if (ImGui::Button("Exit game")) ImGui::OpenPopup("Exit the game?");
    ImGui::SameLine();
    ImGui::TextDisabled("Settings are saved at once (config\\graphics.ini)");
    if (ImGui::BeginPopupModal("Exit the game?", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Are you sure? Progress not saved by the game is lost.");
        if (ImGui::Button("Yes, exit")) { exit_game(); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("No") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::End();
}

static void set_open(int on) {
    if (on == (g_open != 0)) return;
    if (on) {
        InterlockedExchange(&g_open, 1);
        InterlockedExchange(&g_guard, 1);
        g_section_req = g_section;
        capture_cancel("menu opened");
        g_dlc_loaded = 0;
        printf("menu: opened at presented frame %lld\n", g_frame);
    } else {
        InterlockedExchange(&g_open, 0);
        g_closed_at = g_frame;
        capture_cancel("menu closed");
        printf("menu: closed at presented frame %lld\n", g_frame);
    }
    fflush(stdout);
}

/* while the menu is open and the game shows nothing new (a loading wait), the last frame is shown again with the menu over it */
static DWORD WINAPI redraw_thread(LPVOID) {
    long long seen = -1;
    ULONGLONG at = 0;
    for (;;) {
        Sleep(50);
        /* (2026-12-06, owner: "cuando le pongo pause se queda trabado") a paused replay presents nothing new either: without
         * this the bar's keys (read in menu_frame, at a present) were never read again, + could not end the pause */
        if ((!g_open && !(rpl_play_active() == 2 && rpl_play_paused())) || osk_active()) { seen = -1; continue; }
        long long p = nvn_front_presents();
        ULONGLONG now = GetTickCount64();
        if (p != seen) { seen = p; at = now; continue; }
        if (now - at > 100) nvn_front_osk_redraw();
    }
}

/* ------------------------------------------------------------------ SSBU_MENU_TEST */
static long long g_test_at = -2;
static int g_test_step, g_test_kb_old;
static char g_shot_path[MAX_PATH];
static int g_shot_req;
static void test_shot(const char *what) {
    const char *dir = getenv("SSBU_SHOT_DIR");
    snprintf(g_shot_path, sizeof g_shot_path, "%s%smenu_test_%s.bmp", dir ? dir : "", dir ? "/" : "", what);
    g_shot_req = 1;
}
static void test_tick(void) {
    if (g_test_at == -2) { const char *e = getenv("SSBU_MENU_TEST"); g_test_at = e && e[0] ? atoll(e) : -1; }
    if (g_test_at < 0 || g_frame < g_test_at) return;
    long long t = g_frame - g_test_at;
    static long long step_at;
    switch (g_test_step) {
    case 0: set_open(1); printf("menu: test: opened; input to the game blocked = %d\n", menu_input_blocked()); g_test_step = 1; step_at = t; break;
    case 1: if (t - step_at < 5) break;
        g_section = SEC_GRAPHICS; g_section_req = g_section; printf("menu: test: section Graphics\n");
        {   int was = S.overlay;
            apply_overlay(!was);
            FILE *f = fopen(gfx_options()->path, "rb");
            char ln[256], got[256] = "(not found)";
            while (f && fgets(ln, sizeof ln, f)) if (!strncmp(ln, "frame_time_overlay", 18)) { ln[strcspn(ln, "\r\n")] = 0; snprintf(got, sizeof got, "%s", ln); }
            if (f) fclose(f);
            printf("menu: test: frame_time_overlay changed to %s; the file now says \"%s\"; live value %d\n", k_onoff[S.overlay], got, gfx_options()->overlay); }
        g_test_step = 2; step_at = t; break;
    case 2: if (t - step_at >= 10) { test_shot("graphics"); g_test_step = 3; } break;
    case 4: g_section = SEC_LOG; g_section_req = g_section; printf("menu: test: section Log\n"); g_test_step = 5; step_at = t; break;
    case 5: if (t - step_at >= 10) {
            char path[MAX_PATH + 64];
            printf("menu: test: log page: %d lines read from %s; export %s\n", g_log_n, g_log_state == 1 ? g_log_path : "(stdout is not a file)", log_export(path, sizeof path) ? path : "FAILED");
            test_shot("log"); g_test_step = 6; } break;
    case 7: apply_stats(1); set_open(0); printf("menu: test: stats overlay on, menu closed\n"); g_test_step = 8; step_at = t; break;
    case 8: if (t - step_at >= 10) { test_shot("stats"); g_test_step = 9; } break;
    case 10: apply_stats(0); apply_overlay(!S.overlay); printf("menu: test: stats overlay and frame time overlay back as they were\n"); g_test_step = 11; break;
    case 11: if (!g_guard) { printf("menu: test: closed; input to the game blocked = %d (released) at frame %lld\n", menu_input_blocked(), g_frame); g_test_step = 12; } break;
    /* the Controls page: a key rebound through the same code as the page (capture + window key message), and the game's
     * own read of the keyboard player's pad before and after (nnhid_test_key holds the key P whatever the focus) */
    case 12: g_test_kb_old = nnpad_kb_vk(0); nnhid_test_key('P'); g_test_step = 13; step_at = t;
        printf("menu: test: controls: key P held for the keyboard's player %d (A is bound to key 0x%02x now)\n", nnhid_kb_player() + 1, g_test_kb_old); break;
    case 13: if (t - step_at >= 15) {
            uint64_t seen; long polls = nnhid_test_result(&seen); nnhid_test_key(0);
            printf("menu: test: controls: BEFORE: %ld polls of player %d with key P held: the game read buttons 0x%llx (A %s)\n", polls, nnhid_kb_player() + 1, (unsigned long long)seen, seen & 1 ? "PRESSED" : "not pressed");
            set_open(1); g_section = SEC_CONTROLS; g_section_req = g_section; g_ctl_dev = -1; g_test_step = 14; step_at = t; } break;
    case 14: if (t - step_at >= 10) { test_shot("controls"); g_test_step = 15; } break;
    case 16: g_cap_t0 = GetTickCount64(); g_capture = 0;                          /* the Change button of row A */
        q_push(EV_KEY, 'P', 1); q_push(EV_KEY, 'P', 0);                          /* what the window thread queues for a press of P */
        printf("menu: test: controls: Change on A, then the key P (window messages)\n"); g_test_step = 17; step_at = t; break;
    case 17: if (t - step_at >= 3) {
            char nm[16], got[128] = "(not found)", ln[256];
            int in_kb = 0;
            nnpad_vk_name(nnpad_kb_vk(0), nm, sizeof nm);
            FILE *f = fopen(nnpad_config_path(), "rb");
            while (f && fgets(ln, sizeof ln, f)) { if (ln[0] == '[') in_kb = !_strnicmp(ln, "[keyboard]", 10); else if (in_kb && !strncmp(ln, "A = ", 4)) { ln[strcspn(ln, "\r\n")] = 0; snprintf(got, sizeof got, "%s", ln); } }
            if (f) fclose(f);
            printf("menu: test: controls: A is now bound to %s; %s [keyboard] says \"%s\"\n", nm, nnpad_config_path(), got);
            set_open(0); g_test_step = 18; } break;
    case 18: if (!g_guard) { nnhid_test_key('P'); g_test_step = 19; step_at = t; } break;
    case 19: if (t - step_at >= 15) {
            uint64_t seen; long polls = nnhid_test_result(&seen); nnhid_test_key(0);
            printf("menu: test: controls: AFTER: %ld polls of player %d with key P held: the game read buttons 0x%llx (A %s)\n", polls, nnhid_kb_player() + 1, (unsigned long long)seen, seen & 1 ? "PRESSED" : "not pressed");
            nnpad_kb_bind(0, g_test_kb_old);
            printf("menu: test: controls: A bound back to its old key 0x%02x\n", g_test_kb_old);
            set_open(1); g_section = SEC_EXPERIMENTAL; g_section_req = g_section; g_test_step = 20; step_at = t; } break;
    case 20: if (t - step_at >= 10) {
            NetStats ns; net_stats_get(&ns);
            printf("menu: test: online page: saved mode %s, this run %s, state %d\n", k_online_mode[O.mode], k_online_mode[O0.mode], ns.state);
            test_shot("online"); g_test_step = 21; } break;
    case 22: set_open(0); printf("menu: test: over\n"); g_test_step = 23; break;
    }
    fflush(stdout);
}
/* TEST SWITCH SSBU_MENU_ROOMS_TEST=popup (O1, default off): 1 s after the first online popup is drawn, a picture of it
 * (SSBU_SHOT_DIR/menu_test_popup.bmp); then F1 opens on Online rooms, 3 s later its rooms go to the log ("menu: rooms
 * test:") with a picture (menu_test_rooms.bmp), and the menu closes. */
static void rooms_test_tick(void) {
    static int on = -1, step;
    static ULONGLONG t0;
    if (on < 0) { const char *e = getenv("SSBU_MENU_ROOMS_TEST"); on = e && !_stricmp(e, "popup"); }
    if (!on || step >= 5) return;
    ULONGLONG t = GetTickCount64();
    if (step == 0 && g_popup_drawn) { t0 = t; step = 1; }
    else if (step == 1 && t - t0 >= 1000) { test_shot("popup"); printf("menu: rooms test: picture of the popup\n"); step = 2; t0 = t; }
    else if (step == 2 && t - t0 >= 1500) { set_open(1); g_section = SEC_ROOMS; g_section_req = g_section; printf("menu: rooms test: Online rooms opened\n"); step = 3; t0 = t; }
    else if (step == 3 && t - t0 >= 3000) {
        NetRoom r[32];
        int st = 0, n = net_rooms_get(r, 32, &st);
        printf("menu: rooms test: state %d, this game %s, mods %s, %d room(s)\n", st, net_build_id(), net_mods_text(), n);
        for (int i = 0; i < n; i++)
            printf("menu: rooms test: room %d: host %s, version %s, mods [%s], players %d/%d, %s%s%s\n", i, r[i].name, r[i].version, r[i].mods,
                   r[i].players, r[i].most, r[i].mine ? "yours" : r[i].joinable ? "can join" : "CANNOT JOIN: ", r[i].mine || r[i].joinable ? "" : r[i].why, "");
        test_shot("rooms"); step = 4; t0 = t;
    } else if (step == 4 && t - t0 >= 1500) { set_open(0); printf("menu: rooms test: over\n"); step = 5; }
    fflush(stdout);
}
extern "C" int menu_shot_wanted(char *path, int n) {
    if (!g_shot_req) return 0;
    g_shot_req = 0;
    snprintf(path, (size_t)n, "%s", g_shot_path);
    return 1;
}
extern "C" void menu_shot_done(const char *path, int w, int h, int ok) {
    printf("menu: test: picture %s %dx%d %s; draw data of that frame: %d vertices, %d indices, %d commands\n", path, w, h, ok ? "written" : "NOT written", g_vtx.Size, g_idx.Size, g_cmd.Size);
    fflush(stdout);
    if (g_test_step == 3 || g_test_step == 6 || g_test_step == 9 || g_test_step == 15 || g_test_step == 21) g_test_step++;
}

#ifndef _WIN32
/* The on-screen keyboard, drawn over the game's 16:9 rectangle with the same 1920x1080 layout as the Windows GDI one
 * (osk.c render): the state comes from osk_view; the keys, the text field and the game's text-check messages are ImGui
 * draw-list primitives, so there is no font rasterizer of our own and no system dialog. */
enum { OSK_F_SHIFT, OSK_F_SYM, OSK_F_SPACE, OSK_F_DEL, OSK_F_OK, OSK_F_N };
static const int k_osk_span[OSK_F_N] = {2, 2, 4, 2, 1};

static void osk_wtext(char *out, size_t n, const wchar_t *s) {
    if (!n) return;
    if (!s) { out[0] = 0; return; }
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out, (int)n, NULL, NULL);
}
static void osk_text(ImDrawList *dl, ImFont *f, float size, ImU32 col, float x, float y, float w, float h, const wchar_t *s, int align) {
    char b[4096];
    osk_wtext(b, sizeof b, s ? s : L"");
    ImVec2 sz = f->CalcTextSizeA(size, FLT_MAX, 0.0f, b);
    float tx = align == 1 ? x + (w - sz.x) * 0.5f : align == 2 ? x + w - sz.x : x;
    float ty = y + (h - sz.y) * 0.5f;
    dl->AddText(f, size, ImVec2(tx, ty), col, b);
}
static void osk_draw_ui(int width, int height) {
    OskView v;
    if (!osk_view(&v)) return;
    int d4[4];
    display_fit(16, 9, width, height, d4);
    if (d4[2] <= 0 || d4[3] <= 0) return;
    const float S = (float)d4[3] / 1080.0f;
    auto X = [&](float x) { return (float)d4[0] + x * S; };
    auto Y = [&](float y) { return (float)d4[1] + y * S; };
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *of = g_font_osk ? g_font_osk : ImGui::GetFont();
    const ImU32 bg = IM_COL32(40, 40, 46, 255), panel = IM_COL32(28, 28, 32, 255), keyc = IM_COL32(70, 70, 80, 255),
                keyf = IM_COL32(0, 190, 220, 255), white = IM_COL32(240, 240, 245, 255), grey = IM_COL32(160, 160, 170, 255),
                field = IM_COL32(250, 250, 252, 255), dark = IM_COL32(20, 20, 24, 255);
    dl->AddRectFilled(ImVec2(X(0), Y(0)), ImVec2(X(1920), Y(1080)), bg);
    if (v.is_message) {                                  /* the game's text check: A = OK / Yes, B = No */
        float px = X(260), py = Y(260), pw = 1400 * S, ph = 560 * S, fs = 52 * S;
        dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + ph), panel, 30 * S);
        dl->AddRect(ImVec2(px, py), ImVec2(px + pw, py + ph), keyf, 30 * S, 0, 4 * S);
        char mb[4096];
        osk_wtext(mb, sizeof mb, v.message);
        float wrap = pw - 80 * S;
        ImVec2 sz = of->CalcTextSizeA(fs, FLT_MAX, wrap, mb);
        float tx = px + (pw - sz.x) * 0.5f;
        if (tx < px + 40 * S) tx = px + 40 * S;
        float ty = py + (ph - sz.y) * 0.5f - 25 * S;
        dl->AddText(of, fs, ImVec2(tx, ty), white, mb, NULL, px + pw - 40 * S - tx);
        osk_text(dl, of, 34 * S, grey, px, py + ph - 80 * S, pw, 50 * S, v.question ? L"A Yes      B No" : L"A OK", 1);
        return;
    }
    /* header and text field */
    dl->PushClipRect(ImVec2(X(160), Y(70)), ImVec2(X(160) + 1600 * S, Y(70) + 80 * S), true);
    osk_text(dl, of, 56 * S, white, X(160), Y(70), 1600 * S, 80 * S, v.header[0] ? v.header : L"Enter text", 0);
    dl->PopClipRect();
    float fx = X(160), fy = Y(170), fw = 1600 * S, fh = 110 * S;
    dl->AddRectFilled(ImVec2(fx, fy), ImVec2(fx + fw, fy + fh), field, 24 * S);
    dl->AddRect(ImVec2(fx, fy), ImVec2(fx + fw, fy + fh), keyf, 24 * S, 0, 4 * S);
    wchar_t shown[OSK_TEXT_MAX + 2];
    for (int i = 0; i < v.len; i++) shown[i] = v.password ? L'*' : v.text[i];
    shown[v.len] = 0;
    float tfs = 60 * S;
    if (!v.len && v.guide[0]) osk_text(dl, of, tfs, grey, X(190), fy, fw - 30 * S, fh, v.guide, 0);
    else {
        int start = 0;
        wchar_t pre[OSK_TEXT_MAX + 2];
        char tmp[4096];
        for (;;) {                                     /* scroll so that the cursor stays inside the field */
            int n = v.cur - start;
            if (n < 0) n = 0;
            memcpy(pre, shown + start, (size_t)n * sizeof(wchar_t)); pre[n] = 0;
            osk_wtext(tmp, sizeof tmp, pre);
            if (of->CalcTextSizeA(tfs, FLT_MAX, 0.0f, tmp).x <= fw - 30 * S || start >= v.cur) break;
            start++;
        }
        dl->PushClipRect(ImVec2(fx + 10 * S, fy), ImVec2(fx + fw - 10 * S, fy + fh), true);
        osk_text(dl, of, tfs, dark, X(190), fy, fw - 30 * S, fh, shown + start, 0);
        int n = v.cur - start;
        if (n < 0) n = 0;
        memcpy(pre, shown + start, (size_t)n * sizeof(wchar_t)); pre[n] = 0;
        osk_wtext(tmp, sizeof tmp, pre);
        float cx = of->CalcTextSizeA(tfs, FLT_MAX, 0.0f, tmp).x;
        dl->AddRectFilled(ImVec2(X(190) + cx + 1 * S, Y(195)), ImVec2(X(190) + cx + 5 * S, Y(255)), IM_COL32(0, 150, 200, 255));
        dl->PopClipRect();
    }
    char count[64];
    snprintf(count, sizeof count, "%d / %d", v.len, v.max_len);
    wchar_t wcount[64];
    MultiByteToWideChar(CP_UTF8, 0, count, -1, wcount, 64);
    osk_text(dl, of, 34 * S, grey, X(1400), Y(290), 360 * S, 40 * S, wcount, 2);
    if (v.note[0]) osk_text(dl, of, 34 * S, IM_COL32(255, 120, 110, 255), X(160), Y(290), 1220 * S, 40 * S, v.note, 0);
    /* the keys */
    const int kw = (1920 - 320) / OSK_COLS, kh = 120, gap = 10;
    dl->AddRectFilled(ImVec2(X(0), Y(350)), ImVec2(X(1920), Y(1080)), panel);
    for (int r = 0; r < OSK_ROWS; r++)
        for (int c = 0; c < OSK_COLS; c++) {
            int on = v.row == r && v.col == c;
            float x = X(160 + c * kw), y = Y(380 + r * (kh + gap));
            dl->AddRectFilled(ImVec2(x + gap * 0.5f * S, y), ImVec2(x + (kw - gap * 0.5f) * S, y + kh * S), on ? keyf : keyc, 18 * S);
            dl->AddRect(ImVec2(x + gap * 0.5f * S, y), ImVec2(x + (kw - gap * 0.5f) * S, y + kh * S), on ? white : keyc, 18 * S, 0, (on ? 4 : 1) * S);
            wchar_t ch[2] = {v.keys[r][c], 0};
            osk_text(dl, of, 52 * S, on ? dark : white, x, y, kw * S, kh * S, ch, 1);
        }
    static const wchar_t *const fname[OSK_F_N] = {L"Shift", L"#+=", L"Space", L"Del", L"OK"};
    float xd = 160, yd = 380 + OSK_ROWS * (120 + 10);
    for (int f = 0; f < OSK_F_N; f++) {
        int on = v.row == OSK_ROWS && v.col == f;
        int lit = (f == OSK_F_SHIFT && (v.page == 1 || v.shift_once)) || (f == OSK_F_SYM && v.page == 2);
        float w = k_osk_span[f] * kw, x = X(xd), y = Y(yd);
        ImU32 c = on ? keyf : f == OSK_F_OK ? IM_COL32(0, 140, 170, 255) : lit ? IM_COL32(110, 110, 125, 255) : keyc;
        dl->AddRectFilled(ImVec2(x + 5 * S, y), ImVec2(x + (w - 5) * S, y + 120 * S), c, 18 * S);
        dl->AddRect(ImVec2(x + 5 * S, y), ImVec2(x + (w - 5) * S, y + 120 * S), on ? white : c, 18 * S, 0, (on ? 4 : 1) * S);
        osk_text(dl, of, 52 * S, on ? dark : white, x, y, w * S, 120 * S, f == OSK_F_SYM && v.page == 2 ? L"abc" : fname[f], 1);
        xd += w;
    }
    osk_text(dl, of, 34 * S, grey, X(160), Y(1020), 1600 * S, 50 * S,
             L"A type   B delete   Y space   X symbols   L / R cursor   ZL shift   + OK   - / Z cancel", 1);
}
extern "C" int menu_osk_ready(void) { return 1; }
#endif

/* ------------------------------------------------------------------ once per presented frame (render thread) */
/* (2026-12-05, Suko: frames of 80-270 ms in the present job's "blit recorded" part, CPU idle, in whole refreshes of his
 * 120 Hz monitor) menu_frame timed in parts: the stamps of the last call; nvn_vk_draw.c prints them with a slow present */
static LARGE_INTEGER g_mf_t[48];
static const char *g_mf_l[48];
static int g_mf_n;
#define MFS(l) do { if (g_mf_n < 48) { QueryPerformanceCounter(&g_mf_t[g_mf_n]); g_mf_l[g_mf_n++] = (l); } } while (0)
extern "C" int menu_frame_parts(char *buf, int n, double min_ms) {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    double k = 1000.0 / (double)f.QuadPart;
    int o = 0;
    if (n > 0) buf[0] = 0;
    for (int i = 1; i < g_mf_n && o < n - 1; i++) {
        double ms = (double)(g_mf_t[i].QuadPart - g_mf_t[i - 1].QuadPart) * k;
        if (ms >= min_ms) o += snprintf(buf + o, (size_t)(n - o), " %s %.1f", g_mf_l[i], ms);
    }
    if (o >= n) o = n - 1;
    return g_mf_n > 1 ? (int)((double)(g_mf_t[g_mf_n - 1].QuadPart - g_mf_t[0].QuadPart) * k) : 0;
}

extern "C" int menu_frame(int width, int height, MenuDraw *out) {
    g_mf_n = 0; MFS("start");
#ifdef _WIN32
    if (!menu_enabled() || width <= 0 || height <= 0) return 0;
#else
    if ((!menu_enabled() && !osk_active()) || width <= 0 || height <= 0) return 0;      /* the keyboard draws without the menu */
#endif
    long long fr = nvn_front_presents();
    int fresh = fr != g_frame;
    g_frame = fr;
    {   LARGE_INTEGER now; QueryPerformanceCounter(&now);
        if (!g_qpf.QuadPart) QueryPerformanceFrequency(&g_qpf);
        if (fresh && g_last_t.QuadPart) { g_ft[g_ft_pos] = (float)((double)(now.QuadPart - g_last_t.QuadPart) * 1000.0 / (double)g_qpf.QuadPart); g_ft_pos = (g_ft_pos + 1) % 120; }
        if (fresh) g_last_t = now; }
    if (!g_sections_inited) { settings_init(width, height); g_sections_inited = 1; CreateThread(NULL, 0, redraw_thread, NULL, 0, NULL); }
    test_tick();
    rooms_test_tick();
    MFS("test_ticks");
    /* (2026-12-08, owner) the keyboard steers the Ranked Room, Tournament and Replays screens too (its own keys); not the
     * settings menu (F1), which reads the keyboard itself, nor the on-screen keyboard */
    uint64_t kb = !g_open && !osk_active() && !g_ct_on ? nnhid_menu_kb_buttons() : 0;
    uint64_t b = nnhid_menu_buttons() | kb, down = b & ~g_pad_prev;
    if (down & 0xffff) g_menu_kb = (down & kb & 0xffff) != 0;
    {   static int osk_was; int osk_now = osk_active();      /* (2026-12-08) the Enter that sent a chat message was not "+ ready" */
        if (osk_was && !osk_now) down = 0;
        if (InterlockedExchange(&g_ct_end, 0)) down = 0;      /* (2026-12-09) the same for the chat box's Enter / Esc */
        osk_was = osk_now; }
    MFS("buttons");
    g_pad_prev = b;
    if (!osk_active()) {
        {   /* U2: - and + held together for 1 s open the menu too: a controller whose Home / Guide button is taken (the Steam
             * button of a Steam Deck) or that has none. The game sees the two buttons until the menu opens (+ may pause a match). */
            static ULONGLONG combo_t0;
            static int combo_done;
            const uint64_t combo = BIT(B_MINUS) | BIT(B_PLUS);
            if ((b & combo) == combo && !g_open && !combo_done) {
                ULONGLONG now = GetTickCount64();
                if (!combo_t0) combo_t0 = now;
                else if (now - combo_t0 >= 1000) { combo_done = 1; menu_request_toggle(); printf("menu: - and + held for 1 s\n"); fflush(stdout); }
            } else if ((b & combo) != combo) { combo_t0 = 0; combo_done = 0; }
        }
        if (g_open && capturing()) { if (g_pcap < 0 && (down & (BIT(B_HOME) | BIT(B_CAPTURE)))) capture_cancel("Home / Capture"); }      /* Home cancels a rebinding instead of closing */
        else {
            /* (2026-11-21) in a hall the Capture / Share button is the hall's screen (Home stays the menu) */
            if ((down & BIT(B_CAPTURE)) && !g_open && hall_hud_on()) { InterlockedIncrement(&g_hall_req); down &= ~BIT(B_CAPTURE); }
            else if ((down & BIT(B_CAPTURE)) && !g_open && (g_t_open || tt_in(&g_ts))) { InterlockedIncrement(&g_tt_toggle); down &= ~BIT(B_CAPTURE); }      /* (2026-12-05) in a tournament: its screen */
            else if (down & (BIT(B_HOME) | BIT(B_CAPTURE))) menu_request_toggle();      /* nnhid_menu_buttons bits 16 / 17: never seen by the game */
            if (g_open && (down & BIT(B_PLUS))) menu_request_toggle();
        }
    }
    if (g_open) capture_tick(down);
    for (LONG t = InterlockedExchange(&g_toggle_req, 0); t > 0; t--) set_open(!g_open);
    MFS("open_close");
    int rs_took = !osk_active() && replay_screen_tick(b, down);      /* (2026-12-05) the Replays screen / a replay's bar */
    MFS("replay_tick");
    if (!osk_active() && !rs_took) hall_screen_tick(b, down);
    MFS("hall_tick");
    if (!osk_active()) tourney_screen_tick(b, down);
    MFS("tourney_tick");
    if (!g_open && !g_hall_open && !g_t_open && !g_rs_open && g_guard && b == 0 && g_frame - g_closed_at >= 6) InterlockedExchange(&g_guard, 0);      /* closed and every pad button released */
    for (LONG t = InterlockedExchange(&g_stats_req, 0); t > 0; t--) apply_stats(!S.stats);
    update_check(); MFS("update_check");
    ver_tick(); MFS("ver_tick");
    gc_pro_notice(); MFS("gc_pro_notice");
    firewall_notice(); MFS("firewall_notice");
#ifndef _WIN32
    if (!g_open) InterlockedExchange(&g_text_want, 0);      /* the window thread turns SDL's text input off (g_ct_on keeps it on) */
#endif
    NetLadder score_ld;
#ifdef _WIN32
    /* (2026-12-06, Chino) the full-screen pages draw by themselves: the Tournament screen was skipped here (a black screen) for
     * a player in no Ranked Room, whose hall HUD did not keep the frame on */
    if (!g_open && !S.overlay && !S.stats && !g_notice_on && !popup_on() && !toast_on() && !score_get(&score_ld) && !hall_hud_on() && !room_score_on() && !g_rs_open && !g_t_open && !g_hall_open && !g_room_open && rpl_play_active() != 2 && !ads_on() && !rr_card_on()) { Ev drop[8]; while (q_take(drop, 8) == 8) continue; return 0; }
#else
    if (!g_open && !osk_active() && !S.overlay && !S.stats && !g_notice_on && !popup_on() && !toast_on() && !score_get(&score_ld) && !hall_hud_on() && !room_score_on() && !g_rs_open && !g_t_open && !g_hall_open && !g_room_open && rpl_play_active() != 2 && !ads_on() && !rr_card_on()) { Ev drop[8]; while (q_take(drop, 8) == 8) continue; return 0; }
#endif
    if (!g_im_ready) im_init(height);
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)width, (float)height);
    io.FontGlobalScale = g_base_h > 0 ? (float)height / g_base_h : 1.0f;
    {   static LARGE_INTEGER prev; LARGE_INTEGER now; QueryPerformanceCounter(&now);
        float dt = prev.QuadPart ? (float)((double)(now.QuadPart - prev.QuadPart) / (double)g_qpf.QuadPart) : 1.0f / 60.0f;
        io.DeltaTime = dt > 0.0f && dt < 1.0f ? dt : 1.0f / 60.0f; prev = now; }
    Ev ev[256];
    int n = q_take(ev, 256);
    for (int i = 0; i < n && g_open; i++) {
        Ev &e = ev[i];
        if (e.type == EV_KEY && g_capture >= 0 && e.b) {                      /* a new keyboard binding */
            if (e.a != VK_ESCAPE) { nnpad_kb_bind(g_capture, e.a); char nm[16]; nnpad_vk_name(e.a, nm, sizeof nm); printf("menu: keyboard %s bound to %s\n", nnpad_target_name(g_capture), nm); fflush(stdout); g_capture = -1; }
            else capture_cancel("Esc");
            continue;
        }
        if (e.type == EV_KEY && g_pcap >= 0) { if (e.b && e.a == VK_ESCAPE) capture_cancel("Esc"); continue; }      /* the keyboard does not drive the menu meanwhile */
        switch (e.type) {
        case EV_MOVE: io.AddMousePosEvent((float)e.a, (float)e.b); break;
        case EV_BTN: io.AddMouseButtonEvent(e.a, e.b != 0); break;
        case EV_WHEEL: io.AddMouseWheelEvent(0.0f, (float)e.a / (float)WHEEL_DELTA); break;
#ifdef _WIN32
        case EV_CHAR: io.AddInputCharacterUTF16((ImWchar16)e.a); break;
#else
        case EV_CHAR: io.AddInputCharacter((unsigned int)e.a); break;      /* a code point (SDL's text is UTF-8) */
#endif
        case EV_KEY:
            if (e.a == VK_ESCAPE && e.b && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(NULL, ImGuiPopupFlags_AnyPopupId)) { menu_request_toggle(); break; }
            if (e.a == VK_CONTROL) io.AddKeyEvent(ImGuiMod_Ctrl, e.b != 0);
            if (e.a == VK_SHIFT) io.AddKeyEvent(ImGuiMod_Shift, e.b != 0);
            if (e.a == VK_MENU) io.AddKeyEvent(ImGuiMod_Alt, e.b != 0);
            if (vk_key(e.a) != ImGuiKey_None) io.AddKeyEvent(vk_key(e.a), e.b != 0);
            break;
        }
    }
    pad_feed(io, g_open && !capturing() && !osk_active() ? b : 0);
    if (g_open && !capturing() && (down & BIT(B_L))) { g_section = (g_section + SEC_N - 1) % SEC_N; g_section_req = g_section; }
    if (g_open && !capturing() && (down & BIT(B_R))) { g_section = (g_section + 1) % SEC_N; g_section_req = g_section; }
    io.MouseDrawCursor = false;
    MFS("input");
    game_font_try();                                    /* (2026-12-04) the game's menu font, once it is loaded (between frames) */
    MFS("game_font");
    ImGui::NewFrame(); MFS("new_frame");
    if (S.overlay) draw_overlay();
    MFS("overlay");
    draw_score(); MFS("score");
    draw_hall(); MFS("hall_hud");
    draw_room_score(); MFS("room_score");
    draw_rank_toast(); MFS("rank_toast");
    draw_online_alerts(); MFS("alerts");
    draw_ads(); MFS("ads");
    draw_rr_hint(); MFS("rr_hint");
    draw_hall_screen(); MFS("hall_screen");
    draw_tourney_screen(); MFS("tourney_screen");
    draw_room_page(); MFS("room_page");
    draw_replay_screen(); MFS("replay_screen");
    if (S.stats) draw_stats();
    MFS("stats");
    draw_left_warning(); MFS("left_warning");            /* (2026-12-09) over the screens above */
    if (g_notice_on && !g_hall_open && !g_t_open && !g_rs_open) {                   /* R3: the online match's message, in the middle (the hall's screen says it itself) */
        char text[512];
        AcquireSRWLockShared(&g_notice_lock); snprintf(text, sizeof text, "%s", g_notice); ReleaseSRWLockShared(&g_notice_lock);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowBgAlpha(0.8f);
        ImGui::Begin("##notice", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "Online match");
        ImGui::Separator();
        ImGui::TextUnformatted(text);
        ImGui::End();
        if (!InterlockedExchange(&g_notice_drawn, 1)) { printf("menu: online notice drawn (presented frame %lld): %s\n", g_frame, text); fflush(stdout); }
    }
    if (popup_on()) {                                    /* O1: "Cannot join this room" and why, at the top, taking no input */
        char title[96], text[512];
        AcquireSRWLockShared(&g_popup_lock); snprintf(title, sizeof title, "%s", g_popup_title); snprintf(text, sizeof text, "%s", g_popup_text); ReleaseSRWLockShared(&g_popup_lock);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.06f + (g_open ? ImGui::GetFrameHeight() : 0.0f)), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::SetNextWindowBgAlpha(0.88f);
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.45f, 0.3f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ImGui::GetFontSize() * 1.2f, ImGui::GetFontSize() * 0.8f));
        ImGui::Begin("##popup", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "%s", title);
        ImGui::Separator();
        ImGui::TextUnformatted(text);
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        if (!InterlockedExchange(&g_popup_drawn, 1)) { printf("menu: online popup drawn (presented frame %lld): %s: %s\n", g_frame, title, text); fflush(stdout); }
    }
    if (toast_on()) {                                    /* the short note (menu_toast), bottom centre */
        char text[256];
        AcquireSRWLockShared(&g_toast_lock); snprintf(text, sizeof text, "%s", g_toast); ReleaseSRWLockShared(&g_toast_lock);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.94f), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowBgAlpha(0.75f);
        ImGui::Begin("##toast", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
        ImGui::TextUnformatted(text);
        ImGui::End();
    }
    MFS("notices");
    if (g_open && !osk_active()) draw_menu(width, height);
#ifndef _WIN32
    if (osk_active()) osk_draw_ui(width, height);          /* over the menu and the notices, while the game waits for text */
#endif
    MFS("settings_menu");
    ImGui::Render(); MFS("render");
#ifndef _WIN32
    InterlockedExchange(&g_text_want, g_open && io.WantTextInput ? 1 : 0);      /* a text box is active: SDL's text input on (window thread) */
#endif
    ImDrawData *dd = ImGui::GetDrawData();
    g_vtx.resize(0); g_idx.resize(0); g_cmd.resize(0);
    for (int i = 0; i < dd->CmdListsCount; i++) {
        const ImDrawList *dl = dd->CmdLists[i];
        uint32_t vbase = (uint32_t)g_vtx.Size, ibase = (uint32_t)g_idx.Size;
        for (int k = 0; k < dl->VtxBuffer.Size; k++) g_vtx.push_back(dl->VtxBuffer[k]);
        for (int k = 0; k < dl->IdxBuffer.Size; k++) g_idx.push_back(dl->IdxBuffer[k]);
        for (int k = 0; k < dl->CmdBuffer.Size; k++) {
            const ImDrawCmd &c = dl->CmdBuffer[k];
            if (c.UserCallback || !c.ElemCount) continue;
            MenuCmd m;
            m.clip[0] = c.ClipRect.x - dd->DisplayPos.x; m.clip[1] = c.ClipRect.y - dd->DisplayPos.y;
            m.clip[2] = c.ClipRect.z - dd->DisplayPos.x; m.clip[3] = c.ClipRect.w - dd->DisplayPos.y;
            m.idx_off = ibase + c.IdxOffset; m.vtx_off = vbase + c.VtxOffset; m.count = c.ElemCount;
            m.tex = (uint32_t)c.GetTexID(); if (!m.tex) m.tex = 1;
            g_cmd.push_back(m);
        }
    }
    MFS("lists");
    if (!g_cmd.Size) return 0;
    out->vtx = g_vtx.Data; out->idx = g_idx.Data; out->cmd = g_cmd.Data;
    out->nvtx = g_vtx.Size; out->nidx = g_idx.Size; out->ncmd = g_cmd.Size;
    out->disp_w = dd->DisplaySize.x; out->disp_h = dd->DisplaySize.y;
    return 1;
}
