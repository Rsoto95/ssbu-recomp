/* arc_read.c - see arc_read.h. The table layout is the one of tools/nro/arc_extract.py (itself from reference/smash-arc
 * src/filesystem.rs and src/lookups.rs): header (7 u64: magic, stream / file / shared section offsets, file-system table
 * offset, search table offset), the file-system table (u32 0x10, decompressed size, compressed size, section size, then a
 * zstd frame), and in it: counts at 0, the stream block at 0x100, then buckets, hash -> path index, file paths (0x20),
 * file info indices (8), directory hashes (8), directories (0x34), folder offsets (0x1c), child hashes (8), file infos
 * (16), info-to-data (12), file datas (16). The zstd frames are decoded by the game's lifted ZSTD_decompressStream
 * 0x71039a4040 with a decoder state made here (as nvn_vk_store.c: host malloc / free as its allocator). Contains no game
 * content. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "hostrt.h"
#include "arc_read.h"

#define AR_ZSTD_DECOMPRESS GA(0x71039a4040ULL)
#define AR_ZSTD_FREE GA(0x71039a3e70ULL)
#define AR_DCTX_SIZE 0x271f0u

static CRITICAL_SECTION g_ar_lock;
static volatile LONG g_ar_lock_init, g_ar_lock_first;
static int g_ar_state;                          /* 0 not opened yet, 1 ready, -1 failed */
static HANDLE g_ar_file;
static uint8_t *g_ar_t;                         /* the decompressed file-system table */
static size_t g_ar_tn;
static uint64_t g_ar_file_off;
static uint32_t g_ar_n_bucket;
static size_t g_ar_o_bucket, g_ar_o_hash2path, g_ar_o_path, g_ar_o_info_index, g_ar_o_folder_off, g_ar_o_info, g_ar_o_i2d, g_ar_o_data;
static Ctx *g_ar_ctx;
static uint8_t *g_ar_stack;
static uint64_t g_ar_fn_alloc, g_ar_fn_free;

static void ar_h_alloc(Ctx *c) { c->x[0] = (uint64_t)(uintptr_t)malloc(c->x[1] ? (size_t)c->x[1] : 1); }
static void ar_h_free(Ctx *c) { if (c->x[1]) free((void *)(uintptr_t)c->x[1]); }

static uint64_t ar_hash40(const char *s) {
    uint32_t crc = 0xffffffffu; size_t n = 0;
    for (; s[n]; n++) {
        unsigned char ch = (unsigned char)s[n]; if (ch >= 'A' && ch <= 'Z') ch = (unsigned char)(ch - 'A' + 'a');
        crc ^= ch;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ((uint64_t)n << 32) | (uint64_t)(crc ^ 0xffffffffu);
}
static uint32_t u32at(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t u64at(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static int ar_read_at(uint64_t off, void *dst, uint32_t n) {
    OVERLAPPED ov; memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0;
    return ReadFile(g_ar_file, dst, n, &got, &ov) && got == n;
}
/* one whole zstd frame -> exactly `outn` bytes; 1 = done */
static int ar_unzstd(const uint8_t *src, size_t srcn, uint8_t *dst, size_t outn) {
    uint8_t *d = calloc(1, AR_DCTX_SIZE);
    if (!d) return 0;
    uint64_t a = (uint64_t)(uintptr_t)d;
    wr64(a + 28960, g_ar_fn_alloc);
    wr64(a + 28968, g_ar_fn_free);
    wr64(a + 28976, 0);
    wr64(a + 29064, 0x8000001ULL);              /* the largest window the game's own creator allows */
    uint64_t in[3] = {(uint64_t)(uintptr_t)src, srcn, 0}, out[3] = {(uint64_t)(uintptr_t)dst, outn, 0}, ret = 1;
    int ok = 1, spins = 0;
    while (ret != 0) {
        uint64_t before_in = in[2], before_out = out[2];
        g_ar_ctx->x[0] = a; g_ar_ctx->x[1] = (uint64_t)(uintptr_t)out; g_ar_ctx->x[2] = (uint64_t)(uintptr_t)in;
        call_guest(g_ar_ctx, AR_ZSTD_DECOMPRESS);
        ret = g_ar_ctx->x[0];
        if (ret >= 0xffffffffffffff89ULL) { ok = 0; break; }
        if (in[2] == before_in && out[2] == before_out && ++spins > 4) { ok = 0; break; }
        if (out[2] >= outn && ret != 0 && in[2] >= in[1]) break;
    }
    g_ar_ctx->x[0] = a; call_guest(g_ar_ctx, AR_ZSTD_FREE);
    return ok && out[2] == outn;
}
static int ar_open(void) {
    char arc[420];
    const char *rom = getenv("SSBU_ROMFS");
    snprintf(arc, sizeof arc, "%s\\data.arc", rom && rom[0] ? rom : "..\\romfs");
    g_ar_file = CreateFileA(arc, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_ar_file == INVALID_HANDLE_VALUE) { printf("arc_read: %s cannot be opened\n", arc); return 0; }
    g_ar_ctx = calloc(1, sizeof *g_ar_ctx);
    g_ar_stack = _aligned_malloc(4u << 20, 16);
    if (!g_ar_ctx || !g_ar_stack) return 0;
    g_ar_ctx->x[31] = (uint64_t)(uintptr_t)(g_ar_stack + (4u << 20) - 256);
    g_ar_fn_alloc = hostfn_address("arc_read_zstd_alloc", ar_h_alloc);
    g_ar_fn_free = hostfn_address("arc_read_zstd_free", ar_h_free);
    uint8_t hdr[0x38], fsh[16];
    if (!ar_read_at(0, hdr, sizeof hdr) || u64at(hdr) != 0xABCDEF9876543210ULL) { printf("arc_read: %s is not a data.arc\n", arc); return 0; }
    g_ar_file_off = u64at(hdr + 16);
    uint64_t fs_off = u64at(hdr + 32);
    if (!ar_read_at(fs_off, fsh, sizeof fsh) || u32at(fsh) != 0x10) { printf("arc_read: unexpected file table header\n"); return 0; }
    uint32_t decomp = u32at(fsh + 4), comp = u32at(fsh + 8);
    uint8_t *cz = malloc(comp);
    g_ar_t = malloc(decomp); g_ar_tn = decomp;
    if (!cz || !g_ar_t || !ar_read_at(fs_off + 16, cz, comp) || !ar_unzstd(cz, comp, g_ar_t, decomp)) { printf("arc_read: the file table cannot be read\n"); free(cz); return 0; }
    free(cz);
    const uint8_t *t = g_ar_t;
    /* counts: 14 u32, 2 u8, u16, 7 u32 (arc_extract.py H) */
    uint32_t n_path = u32at(t + 4), n_info_index = u32at(t + 8), n_folder = u32at(t + 12), n_folder_off1 = u32at(t + 16);
    uint32_t n_hash_folder = u32at(t + 20), n_info = u32at(t + 24), n_sub_index = u32at(t + 28), n_data = u32at(t + 32);
    uint32_t n_folder_off2 = u32at(t + 36), n_data2 = u32at(t + 40);
    /* '<14I2BH7I': 14 u32 (0..55), 2 u8 (56, 57), u16 (58), then 7 u32 at 60: version, extra_folder, extra_count,
     * unk0, unk1, extra_count2, extra_sub_count */
    uint32_t extra_folder = u32at(t + 64), extra_count = u32at(t + 68), extra_count2 = u32at(t + 80), extra_sub_count = u32at(t + 84);
    size_t p = 0x100;
    uint32_t qd = u32at(t + p), sh = u32at(t + p + 4), sfi = u32at(t + p + 8), soe = u32at(t + p + 12); p += 16;
    p += (size_t)qd * 12 + (size_t)sh * 8 + (size_t)sh * 12 + (size_t)sfi * 4 + (size_t)soe * 16;
    uint32_t n_hash_group = u32at(t + p); g_ar_n_bucket = u32at(t + p + 4); p += 8;
    g_ar_o_bucket = p; p += (size_t)g_ar_n_bucket * 8;
    g_ar_o_hash2path = p; p += (size_t)n_hash_group * 8;
    g_ar_o_path = p; p += (size_t)n_path * 32;
    g_ar_o_info_index = p; p += (size_t)n_info_index * 8;
    p += (size_t)n_folder * 8;                  /* directory hashes */
    p += (size_t)n_folder * 52;                 /* directories */
    g_ar_o_folder_off = p; p += (size_t)(n_folder_off1 + n_folder_off2 + extra_folder) * 28;
    p += (size_t)n_hash_folder * 8;             /* child hashes */
    g_ar_o_info = p; p += (size_t)(n_info + n_data2 + extra_count) * 16;
    g_ar_o_i2d = p; p += (size_t)(n_sub_index + n_data2 + extra_count2) * 12;
    g_ar_o_data = p; p += (size_t)(n_data + n_data2 + extra_sub_count) * 16;
    if (p > g_ar_tn || !g_ar_n_bucket) { printf("arc_read: file table layout not understood (%zu > %zu)\n", p, g_ar_tn); return 0; }
    printf("arc_read: %s open (%u file paths)\n", arc, n_path);
    return 1;
}
static long long ar_path_index(uint64_t h) {
    const uint8_t *t = g_ar_t;
    const uint8_t *b = t + g_ar_o_bucket + (h % g_ar_n_bucket) * 8;
    uint32_t start = u32at(b), count = u32at(b + 4), lo = 0, hi = count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint64_t q = u64at(t + g_ar_o_hash2path + ((size_t)start + mid) * 8), hh = q & 0xffffffffffULL;
        if (hh == h) return (long long)(q >> 40);
        if (hh < h) lo = mid + 1; else hi = mid;
    }
    return -1;
}
static int ar_ready(void) {
    if (InterlockedIncrement(&g_ar_lock_first) == 1) { InitializeCriticalSection(&g_ar_lock); InterlockedExchange(&g_ar_lock_init, 2); }
    while (g_ar_lock_init != 2) Sleep(0);
    EnterCriticalSection(&g_ar_lock);
    if (g_ar_state == 0) g_ar_state = ar_open() ? 1 : -1;
    if (g_ar_state != 1) { LeaveCriticalSection(&g_ar_lock); return 0; }
    return 1;                                   /* (lock held) */
}
int arc_has(const char *path) {
    if (!ar_ready()) return 0;
    int r = ar_path_index(ar_hash40(path)) >= 0;
    LeaveCriticalSection(&g_ar_lock);
    return r;
}
int arc_read(const char *path, uint8_t **out, size_t *n) {
    *out = NULL; *n = 0;
    if (!ar_ready()) return 0;
    int ok = 0;
    const uint8_t *t = g_ar_t;
    long long pi = ar_path_index(ar_hash40(path));
    if (pi >= 0) {
        uint64_t prow = u64at(t + g_ar_o_path + (size_t)pi * 32);
        uint32_t pidx = (uint32_t)(prow >> 40);
        uint32_t info_idx = u32at(t + g_ar_o_info_index + (size_t)pidx * 8 + 4);
        const uint8_t *fi = t + g_ar_o_info + (size_t)info_idx * 16;
        uint32_t i2d_i = u32at(fi + 8), iflags = u32at(fi + 12);  /* (+0 path index, +4 indice index, +8 info-to-data, +12 flags) */
        if ((iflags >> 15) & 3) i2d_i += 1;     /* regional / localized: one row per region; 1 = US English (0, Japanese, is empty
                                                 * for some, e.g. Smashville's stage picture) */
        const uint8_t *i2d = t + g_ar_o_i2d + (size_t)i2d_i * 12;
        uint32_t fo_i = u32at(i2d), fd_i = u32at(i2d + 4);
        uint64_t folder_offset = u64at(t + g_ar_o_folder_off + (size_t)fo_i * 28);
        const uint8_t *fd = t + g_ar_o_data + (size_t)fd_i * 16;
        uint32_t off_in = u32at(fd), comp = u32at(fd + 4), decomp = u32at(fd + 8), fl = u32at(fd + 12);
        uint64_t off = g_ar_file_off + folder_offset + ((uint64_t)off_in << 2);
        uint8_t *raw = malloc(comp ? comp : 1), *dst = malloc(decomp ? decomp : 1);
        if (raw && dst && ar_read_at(off, raw, comp)) {
            if (!(fl & 1)) { if (comp == decomp) { memcpy(dst, raw, decomp); ok = 1; } }
            else if (fl & 2) ok = ar_unzstd(raw, comp, dst, decomp);
        }
        free(raw);
        if (ok) { *out = dst; *n = decomp; } else free(dst);
    }
    LeaveCriticalSection(&g_ar_lock);
    return ok;
}
