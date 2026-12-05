/* menu_text.c - two main-menu button names changed in memory (owner, 2026-12-04):
 *     mnu_top_spirits     "Spirits" -> "Custom Room"   (the button opens the Custom Room page: match_start.c)
 *     mnu_pallet_spirits  "Collection" -> "Ranked Match"   (the ZR side panel's item; it opens SpiritsOrganization..., which
 *                         match_start.c turns into the Custom Room page for now)
 *     mnu_pallet_local    "Local Wireless" -> "Tournament"   (2026-12-05: the side panel's next item; LocalSequenceScene, which
 *                         match_start.c turns into the Tournament screen)
 * in every language's copy of ui/message/msg_menu.msbt, at the moment the game has decompressed it. Nothing on disk is
 * changed and the loose-file layer is not used (that would change the online build id). SSBU_MENU_TEXT=0: off.
 *
 * Hook point: the per-file decompress 0x71039a4040 (zstd stream step; returns 0 when the file is complete), as the
 * loose-file layer's stage 1 (loose_files.c, where the tables below are described): called from the resource service's
 * inflate thread 0x71035444c0, whose x19 (the service) and x27 (the index in the batch) are still intact at the entry.
 * file info index = [service + 0x230] + x27; file info (arc + 0x90, 16 bytes) +0 path index, +4 indice index; path row
 * (arc + 0x60, 0x20 bytes) +0 hash40 | index << 40; the file's buffer = [[fsinfo + 0x10] + 0x18 * indice index].
 * The hook layers chain (hook_host.c), so it sits fine beside the loose-file layer's own hook on the same function.
 *
 * The file keeps its size: the new texts are longer, so the bytes they need are taken from the longest texts of the
 * Spirits mode (labels "mnu_spirits_*", a mode the menu no longer opens: its button is the Custom Room's), which become
 * empty; TXT2's offsets are rebuilt and its size stays. Contains no game content. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "hostrt.h"

int hook_install(uint64_t addr, void (*repl)(Ctx *, void *), void *user, ImportFn *orig);    /* fighter_sdk\hook_host.c */
const char *hook_error(void);

#define MT_MASK40 0xffffffffffULL
static ImportFn g_mt_orig;
static uint64_t g_mt_hash;
static long g_mt_done;
static int g_mt_trace;                                  /* SSBU_MENU_TEXT_TRACE=1: one line per decompressed file (research) */

static const struct { const char *label, *text; } k_mt_new[] = {
    {"mnu_top_spirits", "Ranked Room"},      /* (2026-12-05, owner: the Custom Room is called Ranked Room) */
    {"mnu_pallet_spirits", "Ranked Match"},      /* (the ZR side panel's "Collection" / "Colección" item; owner 2026-12-04: not the Vault tile) */
    {"mnu_pallet_local", "Tournament"},      /* (2026-12-05, owner: the side panel's "Local Wireless" / "Juego local", below Ranked Match, opens the Tournament screen: match_start.c) */
};
#define MT_N ((int)(sizeof k_mt_new / sizeof k_mt_new[0]))

static uint64_t mt_hash40(const char *s) {
    uint32_t crc = 0xffffffffu; size_t n = strlen(s);
    for (size_t i = 0; i < n; i++) { crc ^= (uint8_t)s[i]; for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1))); }
    return ((uint64_t)n << 32) | (uint32_t)~crc;
}
static uint32_t mt_r32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void mt_w32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static uint64_t mt_r64a(uint64_t a) { uint64_t v; memcpy(&v, (void *)(uintptr_t)a, 8); return v; }

/* the msbt in buf (size n, little endian): the two texts replaced; 1 = done */
static int mt_patch(uint8_t *buf, size_t n, char *why, size_t wn) {
    if (n < 0x30 || memcmp(buf, "MsgStdBn", 8) || buf[8] != 0xff || buf[9] != 0xfe) { snprintf(why, wn, "not a little-endian msbt"); return 0; }
    unsigned nsec = (unsigned)(buf[0xe] | buf[0xf] << 8);
    size_t o = 0x20, lbl = 0, lbl_n = 0, txt = 0, txt_n = 0;
    for (unsigned s = 0; s < nsec && o + 0x10 <= n; s++) {
        uint32_t size = mt_r32(buf + o + 4);
        if (o + 0x10 + size > n) break;
        if (!memcmp(buf + o, "LBL1", 4)) { lbl = o + 0x10; lbl_n = size; }
        if (!memcmp(buf + o, "TXT2", 4)) { txt = o + 0x10; txt_n = size; }
        o = (o + 0x10 + size + 15) & ~(size_t)15;
    }
    if (!lbl || !txt) { snprintf(why, wn, "no LBL1 / TXT2"); return 0; }
    uint32_t nt = mt_r32(buf + txt);
    if (nt == 0 || nt > 20000 || 4 + 4ull * nt > txt_n) { snprintf(why, wn, "TXT2 count %u", nt); return 0; }
    /* every text's label: which ones to change, which ones may give their bytes */
    int want[MT_N]; for (int k = 0; k < MT_N; k++) want[k] = -1;
    uint8_t *donor = (uint8_t *)calloc(nt, 1);
    if (!donor) return 0;
    uint32_t groups = mt_r32(buf + lbl);
    for (uint32_t g = 0; g < groups && 4 + 8ull * g + 8 <= lbl_n; g++) {
        uint32_t cnt = mt_r32(buf + lbl + 4 + 8 * g), off = mt_r32(buf + lbl + 8 + 8 * g);
        size_t p = lbl + off;
        for (uint32_t k = 0; k < cnt && p < lbl + lbl_n; k++) {
            unsigned l = buf[p];
            if (p + 1 + l + 4 > lbl + lbl_n) break;
            uint32_t idx = mt_r32(buf + p + 1 + l);
            if (idx < nt) {
                for (int q = 0; q < MT_N; q++) if (strlen(k_mt_new[q].label) == l && !memcmp(buf + p + 1, k_mt_new[q].label, l)) want[q] = (int)idx;
                if (l > 12 && !memcmp(buf + p + 1, "mnu_spirits_", 12)) donor[idx] = 1;
                {   const char *dm = getenv("SSBU_MENU_TEXT_DUMP");      /* (research) the labels holding this text, with their texts */
                    char lb[80]; snprintf(lb, sizeof lb, "%.*s", (int)l, (const char *)(buf + p + 1));
                    if (dm && *dm && strstr(lb, dm)) {
                        uint32_t to = mt_r32(buf + txt + 4 + 4 * idx); char tx[80]; int m = 0;
                        for (size_t z = txt + to; z + 1 < txt + txt_n && m < 78; z += 2) { unsigned ch = buf[z] | buf[z + 1] << 8; if (!ch) break; tx[m++] = ch < 128 && ch >= 32 ? (char)ch : '?'; }
                        tx[m] = 0; printf("menu text dump: %s = \"%s\"%c", lb, tx, 10); } }
            }
            p += 1 + l + 4;
        }
    }
    for (int q = 0; q < MT_N; q++) if (want[q] < 0) { snprintf(why, wn, "label %s not found", k_mt_new[q].label); free(donor); return 0; }
    /* the texts' spans (the last one runs to the section's end) */
    uint32_t *off = (uint32_t *)malloc(4ull * (nt + 1)), *len = (uint32_t *)malloc(4ull * nt);
    if (!off || !len) { free(donor); free(off); free(len); return 0; }
    for (uint32_t i = 0; i < nt; i++) off[i] = mt_r32(buf + txt + 4 + 4 * i);
    off[nt] = (uint32_t)txt_n;
    for (uint32_t i = 0; i < nt; i++) {
        if (off[i] > off[i + 1] || off[i + 1] > txt_n) { snprintf(why, wn, "TXT2 offsets out of order at %u", i); free(donor); free(off); free(len); return 0; }
        len[i] = off[i + 1] - off[i];
    }
    long need = 0;
    for (int q = 0; q < MT_N; q++) { need += 2 * ((long)strlen(k_mt_new[q].text) + 1) - (long)len[want[q]]; donor[want[q]] = 0; }
    /* give: the longest donor texts become empty (one null character) until enough is free */
    long freed = 0; int given = 0;
    while (freed < need) {
        uint32_t best = nt;
        for (uint32_t i = 0; i < nt; i++) if (donor[i] && len[i] > 2 && (best == nt || len[i] > len[best])) best = i;
        if (best == nt) { snprintf(why, wn, "no room: %ld bytes needed, %ld found", need, freed); free(donor); free(off); free(len); return 0; }
        freed += (long)len[best] - 2; donor[best] = 2; given++;
    }
    /* rebuild TXT2's texts in a copy, then write it back with the new offsets; the slack stays at the end */
    uint8_t *out = (uint8_t *)calloc(txt_n, 1);
    if (!out) { free(donor); free(off); free(len); return 0; }
    size_t w = 4 + 4ull * nt;
    memcpy(out, buf + txt, 4);
    for (uint32_t i = 0; i < nt; i++) {
        mt_w32(out + 4 + 4 * i, (uint32_t)w);
        int q_ = -1; for (int q = 0; q < MT_N; q++) if (want[q] == (int)i) q_ = q;
        if (q_ >= 0) {
            for (const char *s = k_mt_new[q_].text; *s; s++) { out[w++] = (uint8_t)*s; out[w++] = 0; }
            out[w++] = 0; out[w++] = 0;
        } else if (donor[i] == 2) { out[w++] = 0; out[w++] = 0; }
        else { memcpy(out + w, buf + txt + off[i], len[i]); w += len[i]; }
    }
    if (w > txt_n) { snprintf(why, wn, "rebuilt TXT2 too long (%zu > %zu)", w, txt_n); free(out); free(donor); free(off); free(len); return 0; }
    memcpy(buf + txt, out, txt_n);
    snprintf(why, wn, "%ld bytes taken from %d Spirits-mode texts", need, given);
    free(out); free(donor); free(off); free(len);
    return 1;
}

static void mt_inflate(Ctx *c, void *user) {
    (void)user;
    uint64_t lr = c->x[30], service = c->x[19], index = c->x[27];
    g_mt_orig(c);
    if (c->x[0] != 0 || lr < GA(0x71035444c0ull) || lr >= GA(0x71035456d8ull) || !service) return;
    uint64_t fsinfo = mt_r64a(service + 0xd0);
    if (!fsinfo) return;
    uint64_t pi = mt_r64a(fsinfo + 0x78);
    if (!pi) return;
    uint64_t arc = mt_r64a(pi);
    if (!arc || !mt_r64a(arc + 0x90) || !mt_r64a(arc + 0x60)) return;
    uint32_t info = (uint32_t)mt_r64a(service + 0x230) + (uint32_t)index;
    uint64_t fi = mt_r64a(arc + 0x90) + 16ull * info;
    uint32_t path_index, indice; memcpy(&path_index, (void *)(uintptr_t)fi, 4); memcpy(&indice, (void *)(uintptr_t)(fi + 4), 4);
    uint64_t ph = mt_r64a(mt_r64a(arc + 0x60) + 0x20ull * path_index) & MT_MASK40;
    if (g_mt_trace) { printf("menu text trace: file %#012llx decompressed (file info 0x%x)\n", (unsigned long long)ph, info); fflush(stdout); }      /* (research: which files a menu step loads) */
    if (ph != g_mt_hash) return;
    uint64_t buf = mt_r64a(mt_r64a(fsinfo + 0x10) + 0x18ull * indice);
    if (!buf) return;
    /* the file's size: the msbt header's own (+0x12), checked against what it says of its sections */
    uint32_t size; memcpy(&size, (void *)(uintptr_t)(buf + 0x12), 4);
    char why[160];
    int ok = size >= 0x30 && size < (8u << 20) && mt_patch((uint8_t *)(uintptr_t)buf, size, why, sizeof why);
    long n = ++g_mt_done;
    if (n <= 4 || !ok) {
        printf("menu text: ui/message/msg_menu.msbt (%u bytes) %s: %s\n", size, ok ? "mnu_top_spirits -> \"Ranked Room\", mnu_pallet_spirits -> \"Ranked Match\", mnu_pallet_local -> \"Tournament\"" : "NOT changed", ok ? why : (size < 0x30 || size >= (8u << 20) ? "odd size" : why));
        fflush(stdout);
    }
}

void menu_text_init(void) {
    const char *e = getenv("SSBU_MENU_TEXT");
    if (e && e[0] == '0') { printf("menu text: off (SSBU_MENU_TEXT=0)\n"); return; }
    g_mt_hash = mt_hash40("ui/message/msg_menu.msbt");
    {   const char *t = getenv("SSBU_MENU_TEXT_TRACE"); g_mt_trace = t && t[0] == '1'; }
    int ok = hook_install(GA(0x71039a4040ull), mt_inflate, NULL, &g_mt_orig);
    printf("menu text: hook on the per-file decompress: %s\n", ok ? "installed (main menu: Custom Room, Ranked Match)" : hook_error());
    fflush(stdout);
}
