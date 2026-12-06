/* bntx.c - see bntx.h. Header offsets as fighter_sdk/tools/brawl/bntx.py: "BRTI" block, +0x16 mip count (u16), +0x1C
 * format, access, width, height, depth, array count, block height log2 (7 x 32 bit), +0x50 data size, alignment, +0x70
 * pointer to the mip offsets table (u64 each, from the file's start). Contains no game content. */
#include <stdlib.h>
#include <string.h>
#include "tex_decode.h"
#include "bntx.h"

static uint32_t b32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t b64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static int bntx_nvn(uint32_t f) {           /* BNTX format (type << 8 | kind) -> the NVN format tex_decode knows */
    uint32_t ty = f >> 8, srgb = (f & 0xff) == 6;
    switch (ty) {
    case 0x0b: return srgb ? TEX_FMT_RGBA8_SRGB : TEX_FMT_RGBA8;
    case 0x1a: return srgb ? TEX_FMT_RGBA_DXT1_SRGB : TEX_FMT_RGBA_DXT1;
    case 0x1b: return srgb ? TEX_FMT_RGBA_DXT3_SRGB : TEX_FMT_RGBA_DXT3;
    case 0x1c: return srgb ? TEX_FMT_RGBA_DXT5_SRGB : TEX_FMT_RGBA_DXT5;
    case 0x1d: return TEX_FMT_RGTC1_UNORM;
    case 0x1e: return TEX_FMT_RGTC2_UNORM;
    case 0x20: return srgb ? TEX_FMT_BPTC_UNORM_SRGB : TEX_FMT_BPTC_UNORM;
    default: return 0;
    }
}
int bntx_decode(const uint8_t *d, size_t n, uint8_t **rgba, int *w, int *h) {
    *rgba = NULL; *w = *h = 0;
    if (n < 0x200 || memcmp(d, "BNTX", 4)) return 0;
    size_t b = 0;
    for (size_t i = 4; i + 0x90 <= n; i++) if (!memcmp(d + i, "BRTI", 4)) { b = i; break; }
    if (!b) return 0;
    uint32_t fmt = b32(d + b + 0x1C);
    int tw = (int)b32(d + b + 0x24), th = (int)b32(d + b + 0x28), bh_log2 = (int)b32(d + b + 0x34);
    uint64_t mip_ptr = b64(d + b + 0x70);
    if (tw <= 0 || th <= 0 || tw > 4096 || th > 4096 || mip_ptr + 8 > n) return 0;
    uint64_t off = b64(d + mip_ptr);
    int nf = bntx_nvn(fmt);
    if (!nf) return 0;
    TexLayout L;
    if (tex_layout(&L, TEX_TARGET_2D, nf, tw, th, 1, 1, 0, 0, bh_log2) != 0) return 0;
    if (off + L.lvl_size[0] > n) return 0;
    uint8_t *lin = malloc(L.lvl_linear_size[0]), *out = malloc((size_t)tw * th * 4);
    if (!lin || !out) { free(lin); free(out); return 0; }
    tex_deswizzle_level(&L, 0, d + off, lin);
    const TexFormat *f = tex_format(nf);
    int ok;
    if (f && f->bpb == 4 && L.bw == 1) { memcpy(out, lin, (size_t)tw * th * 4); ok = 1; }
    else ok = tex_decode_rgba8(nf, lin, tw, th, out) == 0;
    free(lin);
    if (!ok) { free(out); return 0; }
    *rgba = out; *w = tw; *h = th;
    return 1;
}
uint8_t *rgba_shrink(uint8_t *rgba, int *w, int *h, int max_w, int max_h) {
    int sw = *w, sh = *h;
    if (sw <= max_w && sh <= max_h) return rgba;
    double s = (double)max_w / sw < (double)max_h / sh ? (double)max_w / sw : (double)max_h / sh;
    int dw = (int)(sw * s + 0.5), dh = (int)(sh * s + 0.5);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    uint8_t *o = malloc((size_t)dw * dh * 4);
    if (!o) return rgba;
    for (int y = 0; y < dh; y++) {
        int y0 = (int)((double)y * sh / dh), y1 = (int)((double)(y + 1) * sh / dh); if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; x++) {
            int x0 = (int)((double)x * sw / dw), x1 = (int)((double)(x + 1) * sw / dw); if (x1 <= x0) x1 = x0 + 1;
            /* premultiplied average, so transparent edges don't darken */
            double acc[4] = {0, 0, 0, 0}; int cnt = 0;
            for (int yy = y0; yy < y1 && yy < sh; yy++) for (int xx = x0; xx < x1 && xx < sw; xx++) {
                const uint8_t *p = rgba + ((size_t)yy * sw + xx) * 4; double a = p[3] / 255.0;
                acc[0] += p[0] * a; acc[1] += p[1] * a; acc[2] += p[2] * a; acc[3] += p[3]; cnt++;
            }
            uint8_t *q = o + ((size_t)y * dw + x) * 4;
            double am = cnt ? acc[3] / cnt : 0, an = am / 255.0;
            for (int k = 0; k < 3; k++) { double v = cnt && an > 0 ? acc[k] / cnt / an : 0; q[k] = (uint8_t)(v > 255 ? 255 : v); }
            q[3] = (uint8_t)(am > 255 ? 255 : am);
        }
    }
    free(rgba);
    *w = dw; *h = dh;
    return o;
}
