/* SPDX-License-Identifier: GPL-3.0-only */
/* Zf port of YCX81/z8-extended V71.7 cube parser, tetrahedral interpolator,
 * and 4 MiB tagged cache for both NV16 (4:2:2 still) and NV12 (4:2:0 LiveView).
 * Algorithmic reference: commit 80f3a63bf7f56cbee4738c138c46f388f0c49529.
 */
#ifndef Z8_LUT_HOST_H
#define Z8_LUT_HOST_H

#include <stddef.h>
#include <stdint.h>

#define Z8_GRID_MAX 33u
#define Z8_CACHE_WORDS (1u << 20) /* 1,048,576 words = 4 MiB */
#define Z8_CACHE_BYTES (Z8_CACHE_WORDS * 4u)

typedef struct {
    uint32_t grid, count, flags;
    int32_t low[3], high[3];
    uint16_t axis[3][256];
    uint16_t rgb[Z8_GRID_MAX * Z8_GRID_MAX * Z8_GRID_MAX][3];
} Z8Cube;

typedef struct {
    int r, g, b;
} Z8Chroma;

void z8_cube_init(Z8Cube *cube);
/* Pure-integer .cube text line parser (zero FP/SIMD). Returns 1 on valid line, 0 on error. */
int z8_cube_line(Z8Cube *cube, char *line);
int z8_cube_finish(Z8Cube *cube);
void z8_cube_rgb(const Z8Cube *cube, uint8_t r, uint8_t g, uint8_t b, uint8_t out[3]);
Z8Chroma z8_cube_chroma(unsigned cb, unsigned cr);
uint32_t z8_cube_sample(const Z8Cube *cube, unsigned luma, Z8Chroma offset);
uint32_t z8_cube_sample_strength(const Z8Cube *cube, unsigned luma, unsigned cb, unsigned cr,
                                 uint32_t strength_pct);
void z8_cache_warm(const Z8Cube *cube, uint32_t *cache, uint32_t first, uint32_t end);

/* NV16 (4:2:2) single-row kernel (still JPEG path; inputs/outputs may alias). */
uint32_t z8_cache_row(const Z8Cube *cube, uint32_t *cache,
                      const uint8_t *sy, const uint8_t *sc,
                      uint8_t *dy, uint8_t *dc, uint32_t width);
uint32_t z8_cache_row_strength(const Z8Cube *cube, uint32_t *cache,
                               const uint8_t *sy, const uint8_t *sc,
                               uint8_t *dy, uint8_t *dc, uint32_t width,
                               uint32_t strength_pct);

/* NV12 (4:2:0) two-row kernel (LiveView LCD/EVF path; sy0/sy1 share one UV row sc). */
uint32_t z8_cache_row_nv12(const Z8Cube *cube, uint32_t *cache,
                           const uint8_t *sy0, const uint8_t *sy1, const uint8_t *sc,
                           uint8_t *dy0, uint8_t *dy1, uint8_t *dc, uint32_t width);
uint32_t z8_cache_row_nv12_strength(const Z8Cube *cube, uint32_t *cache,
                                    const uint8_t *sy0, const uint8_t *sy1, const uint8_t *sc,
                                    uint8_t *dy0, uint8_t *dy1, uint8_t *dc, uint32_t width,
                                    uint32_t strength_pct);

#endif
