/* bntx.h - one picture of a UI texture file (.bntx) decoded to RGBA8, for the hall screen (2026-12-04). The BRTI header
 * gives format, size, block height and the data offset; tex_decode.c undoes the block layout and the block compression.
 * Formats: RGBA8 / BC1 / BC3 / BC4 / BC5 / BC7 (UNORM and SRGB: the values are kept as stored). Contains no game content. */
#ifndef BNTX_H
#define BNTX_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 1 = *rgba (malloc'd, w * h * 4 bytes, row 0 at the top) ; 0 = not a BNTX / format not handled */
int bntx_decode(const uint8_t *d, size_t n, uint8_t **rgba, int *w, int *h);
/* box-filter shrink to fit in max_w x max_h (keeps the aspect); returns the same pointer when it already fits */
uint8_t *rgba_shrink(uint8_t *rgba, int *w, int *h, int max_w, int max_h);
#ifdef __cplusplus
}
#endif
#endif
