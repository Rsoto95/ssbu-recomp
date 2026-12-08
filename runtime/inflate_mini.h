/* (2026-12-01) A small raw-deflate decoder (RFC 1951: stored, fixed and dynamic Huffman blocks), after the method of
 * zlib's contrib/puff. menu.cpp inflates the rank emblems with it (rank_badges.h, tools/make_rank_badges.py); the runtime
 * links no zlib of its own. Header only, static functions. */
#ifndef INFLATE_MINI_H
#define INFLATE_MINI_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct { const uint8_t *in; size_t n, pos; uint32_t bitbuf; int bitcnt; uint8_t *out; size_t cap, len; int err; } InfState;
typedef struct { short count[16]; short sym[288]; } InfHuff;

static int inf_bits(InfState *s, int need) {
    uint32_t v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->pos >= s->n) { s->err = 1; return 0; }
        v |= (uint32_t)s->in[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return (int)(v & ((1u << need) - 1));
}
static int inf_decode(InfState *s, const InfHuff *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= inf_bits(s, 1);
        int count = h->count[len];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    s->err = 1;
    return -1;
}
/* 0 = a complete code or an incomplete one that is allowed (a single distance code), < 0 = over-subscribed */
static int inf_build(InfHuff *h, const short *len, int n) {
    short offs[16];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int l = 1; l < 16; l++) { left <<= 1; left -= h->count[l]; if (left < 0) return left; }
    offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = (short)(offs[l] + h->count[l]);
    for (int i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (short)i;
    return left;
}
static int inf_codes(InfState *s, const InfHuff *lc, const InfHuff *dc) {
    static const short lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073,
                                    4097, 6145, 8193, 12289, 16385, 24577};
    static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        int sym = inf_decode(s, lc);
        if (s->err || sym < 0) return -1;
        if (sym < 256) {
            if (s->len >= s->cap) return -1;
            s->out[s->len++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            size_t len = (size_t)lbase[sym] + (size_t)inf_bits(s, lext[sym]);
            int d = inf_decode(s, dc);
            if (s->err || d < 0 || d >= 30) return -1;
            size_t dist = (size_t)dbase[d] + (size_t)inf_bits(s, dext[d]);
            if (s->err || dist > s->len || s->len + len > s->cap) return -1;
            for (size_t i = 0; i < len; i++, s->len++) s->out[s->len] = s->out[s->len - dist];
        }
    }
}
/* inflates the raw deflate stream in[0..n) into out[0..cap). Returns the bytes written, or -1 (damaged, or longer than cap). */
static long inflate_mini(const void *in, size_t n, void *out, size_t cap) {
    static InfHuff lc, dc;      /* (big for a stack; one caller, once: menu.cpp's first frame) */
    InfState s;
    memset(&s, 0, sizeof s);
    s.in = (const uint8_t *)in; s.n = n; s.out = (uint8_t *)out; s.cap = cap;
    int last;
    do {
        last = inf_bits(&s, 1);
        int type = inf_bits(&s, 2);
        if (s.err) return -1;
        if (type == 0) {                                     /* stored */
            s.bitbuf = 0; s.bitcnt = 0;
            if (s.pos + 4 > s.n) return -1;
            unsigned len = s.in[s.pos] | (unsigned)s.in[s.pos + 1] << 8, nlen = s.in[s.pos + 2] | (unsigned)s.in[s.pos + 3] << 8;
            s.pos += 4;
            if ((len ^ 0xffffu) != nlen || s.pos + len > s.n || s.len + len > s.cap) return -1;
            memcpy(s.out + s.len, s.in + s.pos, len);
            s.pos += len; s.len += len;
        } else if (type == 1) {                              /* fixed codes */
            short l[288];
            int i = 0;
            for (; i < 144; i++) l[i] = 8;
            for (; i < 256; i++) l[i] = 9;
            for (; i < 280; i++) l[i] = 7;
            for (; i < 288; i++) l[i] = 8;
            inf_build(&lc, l, 288);
            for (i = 0; i < 30; i++) l[i] = 5;
            inf_build(&dc, l, 30);
            if (inf_codes(&s, &lc, &dc)) return -1;
        } else if (type == 2) {                              /* dynamic codes */
            static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            short l[320];
            int nlen = inf_bits(&s, 5) + 257, ndist = inf_bits(&s, 5) + 1, ncode = inf_bits(&s, 4) + 4;
            if (s.err || nlen > 286 || ndist > 30) return -1;
            int i = 0;
            for (; i < ncode; i++) l[order[i]] = (short)inf_bits(&s, 3);
            for (; i < 19; i++) l[order[i]] = 0;
            if (s.err || inf_build(&lc, l, 19) != 0) return -1;
            for (i = 0; i < nlen + ndist;) {
                int sym = inf_decode(&s, &lc);
                if (s.err || sym < 0) return -1;
                if (sym < 16) { l[i++] = (short)sym; continue; }
                short v = 0;
                int rep;
                if (sym == 16) { if (i == 0) return -1; v = l[i - 1]; rep = 3 + inf_bits(&s, 2); }
                else if (sym == 17) rep = 3 + inf_bits(&s, 3);
                else rep = 11 + inf_bits(&s, 7);
                if (s.err || i + rep > nlen + ndist) return -1;
                while (rep--) l[i++] = v;
            }
            if (l[256] == 0) return -1;
            int e = inf_build(&lc, l, nlen);
            if (e < 0 || (e > 0 && nlen - lc.count[0] != 1)) return -1;
            e = inf_build(&dc, l + nlen, ndist);
            if (e < 0 || (e > 0 && ndist - dc.count[0] != 1)) return -1;
            if (inf_codes(&s, &lc, &dc)) return -1;
        } else {
            return -1;
        }
    } while (!last);
    return (long)s.len;
}
#endif
