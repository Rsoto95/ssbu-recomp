/* hall_art.c - see hall_art.h. One loader thread; a small table of pictures keyed by (kind, id); each gets its texture id
 * when asked, is read + decoded + shrunk on the thread, waits for the renderer (hall_art_take), then is ready.
 * Contains no game content. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "arc_read.h"
#include "bntx.h"
#include "hall_art.h"

#define ART_MAX 400
enum { A_NONE, A_QUEUED, A_DECODED, A_TAKEN, A_MISSING };
typedef struct {
    char id[24]; int kind, tex, w, h;
    volatile LONG state;
    unsigned char *rgba;
} Art;
static Art g_art[ART_MAX];
static int g_nart, g_next_tex = 2, g_off = -1;
static CRITICAL_SECTION g_lock;
static HANDLE g_wake;
static volatile LONG g_init, g_init_first, g_loaded, g_missing;
static ULONGLONG g_t0;

static const char *fighter_file(const char *id) {      /* the hall's id -> the name of its pictures */
    if (!strcmp(id, "element")) return "flame_first";   /* Pyra / Mythra: Pyra's pictures */
    return id;
}
static const char *stage_file(const char *id) {
    if (!strcmp(id, "battle_field")) return "battlefield";
    if (!strcmp(id, "battle_field_s")) return "battlefields";
    return id;
}
static int art_load(Art *a) {
    char p[160];
    if (a->kind == ART_OURS) {                          /* (2026-12-08) <exe folder>/<id>.rgba */
        char path[MAX_PATH + 64]; DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
        while (n && path[n - 1] != '\\' && path[n - 1] != '/') n--;
        if (!n) return 0;
        snprintf(path + n, sizeof path - n, "%s.rgba", a->id);
        FILE *f = fopen(path, "rb");
        if (!f) return 0;
        unsigned char hd[12]; uint32_t w = 0, h = 0; unsigned char *px = NULL;
        if (fread(hd, 1, 12, f) == 12 && !memcmp(hd, "RGBA", 4)) {
            memcpy(&w, hd + 4, 4); memcpy(&h, hd + 8, 4);
            if (w && h && w <= 4096 && h <= 4096 && (px = (unsigned char *)malloc((size_t)w * h * 4)) && fread(px, 1, (size_t)w * h * 4, f) != (size_t)w * h * 4) { free(px); px = NULL; }
        }
        fclose(f);
        if (!px) return 0;
        a->rgba = px; a->w = (int)w; a->h = (int)h;
        return 1;
    }
    static const char *const dirs[2] = {"replace", "replace_patch"};
    uint8_t *d = NULL; size_t n = 0;
    char alt[32] = "";                                  /* (2026-12-09) Pyra / Mythra: the pictures may carry the "e" the ui_chara names do not */
    if (a->kind != ART_STAGE && (!strcmp(fighter_file(a->id), "flame_first") || !strcmp(fighter_file(a->id), "light_first"))) snprintf(alt, sizeof alt, "e%s", fighter_file(a->id));
    for (int k = 0; k < 4 && !d; k++) {
        const char *fid = k < 2 ? fighter_file(a->id) : alt;
        if (k >= 2 && !alt[0]) break;
        if (a->kind == ART_STAGE) snprintf(p, sizeof p, "ui/%s/stage/stage_2/stage_2_%s.bntx", dirs[k & 1], stage_file(a->id));
        else { int c = a->kind == ART_WIDE ? 6 : 4; snprintf(p, sizeof p, "ui/%s/chara/chara_%d/chara_%d_%s_00.bntx", dirs[k & 1], c, c, fid); }
        if (!arc_read(p, &d, &n)) d = NULL;
    }
    if (!d) return 0;
    uint8_t *px = NULL; int w = 0, h = 0;
    int ok = bntx_decode(d, n, &px, &w, &h);
    free(d);
    if (!ok) return 0;
    if (a->kind == ART_WIDE || a->kind == ART_STAGE) px = rgba_shrink(px, &w, &h, 384, 192);
    else px = rgba_shrink(px, &w, &h, 162, 162);
    a->rgba = px; a->w = w; a->h = h;
    return 1;
}
static DWORD WINAPI art_thread(void *arg) {
    (void)arg;
    for (;;) {
        Art *job = NULL;
        EnterCriticalSection(&g_lock);
        for (int i = 0; i < g_nart && !job; i++) if (g_art[i].state == A_QUEUED) job = &g_art[i];
        LeaveCriticalSection(&g_lock);
        if (!job) { WaitForSingleObject(g_wake, 2000); continue; }
        if (art_load(job)) { InterlockedExchange(&job->state, A_DECODED); InterlockedIncrement(&g_loaded); }
        else { InterlockedExchange(&job->state, A_MISSING); InterlockedIncrement(&g_missing); printf("hall art: no picture for %s (%s)\n", job->id, job->kind == ART_STAGE ? "stage" : "fighter"); }
        int queued = 0;
        EnterCriticalSection(&g_lock);
        for (int i = 0; i < g_nart; i++) if (g_art[i].state == A_QUEUED) queued++;
        LeaveCriticalSection(&g_lock);
        if (!queued) { printf("hall art: %ld pictures loaded, %ld missing (%llu ms)\n", (long)g_loaded, (long)g_missing, (unsigned long long)(GetTickCount64() - g_t0)); fflush(stdout); }
    }
    return 0;
}
static int art_on(void) {
    if (g_off < 0) { const char *e = getenv("SSBU_HALL_ART"); g_off = e && e[0] == '0'; }
    if (g_off) return 0;
    if (InterlockedIncrement(&g_init_first) == 1) {
        InitializeCriticalSection(&g_lock);
        g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
        g_t0 = GetTickCount64();
        HANDLE t = CreateThread(NULL, 1u << 20, art_thread, NULL, 0, NULL);
        if (t) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); }
        InterlockedExchange(&g_init, 2);
    }
    while (g_init != 2) Sleep(0);
    return 1;
}
static Art *art_find(int kind, const char *id, int add) {   /* (lock held) */
    for (int i = 0; i < g_nart; i++) if (g_art[i].kind == kind && !strcmp(g_art[i].id, id)) return &g_art[i];
    if (!add || g_nart >= ART_MAX || g_next_tex >= 512 || strlen(id) >= sizeof g_art[0].id) return NULL;
    Art *a = &g_art[g_nart++];
    memset(a, 0, sizeof *a);
    snprintf(a->id, sizeof a->id, "%s", id); a->kind = kind; a->tex = g_next_tex++;
    a->state = A_QUEUED;
    SetEvent(g_wake);
    return a;
}
int hall_art(int kind, const char *id, int *w, int *h) {
    if (!id || !id[0] || !strcmp(id, "random") || !art_on()) return 0;
    EnterCriticalSection(&g_lock);
    Art *a = art_find(kind, id, 1);
    int tex = a && a->state == A_TAKEN ? a->tex : 0;
    if (tex) { if (w) *w = a->w; if (h) *h = a->h; }
    LeaveCriticalSection(&g_lock);
    return tex;
}
void hall_art_prefetch(int kind, const char *const *ids, int n) {
    if (!art_on()) return;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < n; i++) if (ids[i] && ids[i][0] && strcmp(ids[i], "random")) art_find(kind, ids[i], 1);
    LeaveCriticalSection(&g_lock);
}
int hall_art_take(int *tex, unsigned char **rgba, int *w, int *h) {
    if (g_init != 2) return 0;
    int got = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_nart && !got; i++) if (g_art[i].state == A_DECODED) {
        Art *a = &g_art[i];
        *tex = a->tex; *rgba = a->rgba; *w = a->w; *h = a->h;
        a->rgba = NULL; a->state = A_TAKEN; got = 1;
    }
    LeaveCriticalSection(&g_lock);
    return got;
}
