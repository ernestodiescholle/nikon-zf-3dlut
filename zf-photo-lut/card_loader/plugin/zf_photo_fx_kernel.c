/* SPDX-License-Identifier: GPL-3.0-only */
/* Pure-RO AArch64 NEON + L1D-Hot Streaming Mist & Film Grain DSP Kernel (Nikon Zf C3.01).
 * Exact port of Wayne-u/z52-fxcore features/photo/photo_fx/photo_fx_kernel.c.
 * ZERO writable .data/.bss; MUST ONLY be called through zf_photo_fx_apply_tramp! */
#include "zf_photo_fx.h"
#include "zf_plugin_state.h"

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#if defined(__GNUC__) && !defined(__clang__)
#define FX_COLD __attribute__((optimize("Os")))
#else
#define FX_COLD
#endif

static inline uint64_t fx_kernel_cntvct(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
}

#define FX_JPEG_MAX_W         8192u
#define FX_CELL_SHIFT         5u
#define FX_CELL_SIZE          (1u << FX_CELL_SHIFT)
#define FX_MAX_GRID_W         (FX_JPEG_MAX_W >> FX_CELL_SHIFT)
#define FX_BLACK_MIST_THRESH  176u
#define FX_HDF_THRESH         156u

static inline uint8_t fx_clamp_u8(int32_t v)
{
    if (v < 0) return 0u;
    if (v > 255) return 255u;
    return (uint8_t)v;
}

static void fx_vblur_row(const uint16_t *r_prev, const uint16_t *r_cur,
                         const uint16_t *r_next, uint32_t gw, uint16_t *dst)
{
    uint32_t bx = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    for (; bx + 8u <= gw; bx += 8u) {
        uint16x8_t p = vld1q_u16(r_prev + bx);
        uint16x8_t c = vld1q_u16(r_cur + bx);
        uint16x8_t n = vld1q_u16(r_next + bx);
        uint32x4_t lo = vmlal_n_u16(vaddl_u16(vget_low_u16(p), vget_low_u16(n)),
                                    vget_low_u16(c), 2u);
        uint32x4_t hi = vmlal_high_n_u16(vaddl_high_u16(p, n), c, 2u);
        vst1q_u16(dst + bx, vcombine_u16(vrshrn_n_u32(lo, 2), vrshrn_n_u32(hi, 2)));
    }
#endif
    for (; bx < gw; ++bx) {
        uint32_t v = (uint32_t)r_prev[bx] + ((uint32_t)r_cur[bx] << 1) + (uint32_t)r_next[bx] + 2u;
        dst[bx] = (uint16_t)(v >> 2);
    }
}

static void fx_vblur_row_u8(const uint16_t *r_prev, const uint16_t *r_cur,
                            const uint16_t *r_next, uint32_t gw, uint8_t *dst)
{
    uint32_t bx = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    for (; bx + 8u <= gw; bx += 8u) {
        uint16x8_t p = vld1q_u16(r_prev + bx);
        uint16x8_t c = vld1q_u16(r_cur + bx);
        uint16x8_t n = vld1q_u16(r_next + bx);
        uint32x4_t lo = vmlal_n_u16(vaddl_u16(vget_low_u16(p), vget_low_u16(n)),
                                    vget_low_u16(c), 2u);
        uint32x4_t hi = vmlal_high_n_u16(vaddl_high_u16(p, n), c, 2u);
        uint16x8_t q  = vcombine_u16(vrshrn_n_u32(lo, 10), vrshrn_n_u32(hi, 10));
        vst1_u8(dst + bx, vqmovn_u16(q));
    }
#endif
    for (; bx < gw; ++bx) {
        uint32_t v = ((uint32_t)r_prev[bx] + ((uint32_t)r_cur[bx] << 1) +
                      (uint32_t)r_next[bx] + 512u) >> 10;
        dst[bx] = (uint8_t)((v > 255u) ? 255u : v);
    }
}

static const int8_t k_fx_grain_tile[528] = {
     -80,   96,  103,  -55,  -66,  -34,   23,    7,  -63,  119,   -6, -114,  124, -107,  103, -125,
      88,  -13,  -92,   97,  103,  112,  111,  -12,  -51,  125,  -93,  -41,  -45,   50,   89,   92,
       5,  -63,   42,   68,  -95,  -55,   52,  102,   17,   88,    5, -115, -115,  125, -101,  -64,
      -4,  -80,  -93,  124,  -59, -126,  -73,  -32,  114,  -76,  -78,   82,  -86, -126,  -45,  -65,
    -112,  -62,   98,   71,  -72,   80,  125, -113,   27,   75,   63,   90,  -12, -101, -119,   62,
     -22,   74,  -67,   37,   94,   98,  -92,   91,  -55,  -55,  -80,  123,  107,    3,  -81,  -83,
    -120, -105,  -55, -108,   36, -112,    7, -116,  -33,  110,   16,   -1,  -77,  -49,   19,  -88,
       5,   47,    1,   32,   -4,   18,   87,  114,  117,   36,  -68,  -56,  -24,  -69,  -28,   57,
    -123,  117, -118,   99,  -91,   14,    2,  111,  121,  -35,  -88,  -50,    8,   -5,    8, -126,
      39,  123,   59,  116,  112,   -2,   36,  -99,   38,   87,  127,  -83, -104,   76, -125,  -17,
    -115,   57,  -76,   24,   76,  -15,   56,   -7,   22,   57, -117,  114,  -12,  114,  -72,    4,
    -125,  -20,   61,  102,  -67,  -63,  -18,   12,   31,    6,   42,  -17,  103,  106,  -30,   66,
     121,  -74,   60,  105,  115,  -41, -124,   83,  -58,   79,    0,   -9,   19,  104,    8,  -86,
     -89,  -64,  -47,   -8,  -84,  -75,    0,   89,  -15,  111, -112,  -94,   50,  -81,  -43,  -69,
     125,  -58,   33, -124,    7,  108,  -20,  -38,   92,   45, -100,  -79,   86,    1,    9,   58,
      98,  114,  -67,  -47,   28,   75,    1,  -69,  -31,  -19,   90,   -6,   18,  -24,  -85,  -89,
      22,    4,  -69,   37,  -54,  -23,  107,   12,   -2,  113,  -87,   65,   80,   84,  -42,   99,
     -65,  -17,  -24,  -36,   45,   70,   68,    9,  -53,   50,  -32,    1, -118,  -43,  107, -123,
      47,   12,  -50,  -24,  101,  -18,  125,  112,  -87,  -23,   92,   24, -101,    1,  -97,   36,
     -84,  -73,   85,   62,   66,   57,   53,   47,   22,   30,   79, -121,  -20,   51,  -91,  -22,
     125,   -3,  -72, -118,   71,  121,   65,  -60,  -45,  -40,  112,   26,   15,  -40,   -1,  -41,
      49,  -79,    3,   59, -124,   26,  -20, -125,  -55,   33, -120,   13,  -37,   58,   32,  -68,
    -124,   40, -119,  -24,   64,  -33, -127, -117,  -91,   50,  -22,   57, -111,  -71,  -87,  115,
      23, -115,   96,  -38,  -58,   20, -102,  -62,   19,  121,   64,   26,   80,   10,  104,   78,
     -28,   79,  125,  -24, -107,  -98,  -11,  -38, -105,  -32,  -87,   42,  124,  118,   -9,   39,
      16,  -17, -112,  -80,   46,  -45, -124,   64,  -31,    1,  -87,  123,   30,  -81,  -20,  -84,
       0,  109,   41,  -49, -122,   82,   54,  -99,   74,  112,  -18,  -60,   51, -101,  -64,  -78,
     -29,  110,   14,  -94,  -14,  120,  -24,   64,  -70,   28,   54,   59,   80,  -94,  100,   97,
      31, -121,   39,    8,   82,  -73,   76,    1,  -57,  111,   14,  -91,   24,   66,  -90,   -9,
     -94, -100,   96,   65,  -67,  117,   61,  -89,  -87,  106,  110,   86,  -41,  -78,  -20,   -2,
      58,   10,  -50,   75,  -93,   28, -121,   -1,    0,  -24,  -21,  -87,   38,  -36,   27,   91,
      67,  -35,   96,  107,   54,  -98,   59,    9,  -74,  -77,   -6,  107,  -10,   18,   57,    8,
     -80,   96,  103,  -55,  -66,  -34,   23,    7,  -63,  119,   -6, -114,  124, -107,  103, -125,
};

static inline uint32_t fx_row_hash_off(uint32_t y, uint32_t seed)
{
    uint32_t h = (y * 0x165667b1u) ^ seed;
    h ^= h >> 15;
    h *= 0x85ebca6bu;
    return (h >> 16) & 511u;
}

/* Boundary-safe D-cache invalidate matching z52-fxcore fw_be_dcache_inv_nodsb:
 * dc civac only on unaligned partial edge lines, fast dc ivac on full interior 64B lines. */
static inline void fx_dcache_inv_nodsb(const void *addr, uint32_t len)
{
    const uintptr_t mask = ~(uintptr_t)63u;
    uintptr_t raw_start = (uintptr_t)addr;
    uintptr_t raw_end = raw_start + len;
    uintptr_t p = raw_start & mask;
    uintptr_t full_end;
    if (!addr || len == 0u || raw_end < raw_start) return;
    if (p < raw_start) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    full_end = raw_end & mask;
    while (p < full_end) {
        __asm__ volatile("dc ivac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    if (p < raw_end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    }
}

static inline void fx_dcache_clean_inv_nodsb(const void *addr, uint32_t len)
{
    uintptr_t p = ((uintptr_t)addr) & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
}

static inline void fx_dcache_clean_nodsb(const void *addr, uint32_t len)
{
    uintptr_t p = ((uintptr_t)addr) & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
}

static __attribute__((noinline)) void fx_apply_lv_copy_plane_neon(
    const uint8_t *src, uint32_t src_stride,
    uint8_t *dst, uint32_t dst_stride,
    uint32_t w, uint32_t rows, int clean_dst)
{
    uint32_t y;
    for (y = 0u; y < rows; ++y) {
        const uint8_t *sr = src + (uint64_t)y * src_stride;
        uint8_t *dr = dst + (uint64_t)y * dst_stride;
        uint32_t x = 0u;
        if (y + 1u < rows) {
            __builtin_prefetch(sr + src_stride, 0, 0);
        }
#if defined(__aarch64__) && defined(__ARM_NEON)
        for (; x + 64u <= w; x += 64u) {
            uint8x16x4_t v = vld1q_u8_x4(sr + x);
            vst1q_u8_x4(dr + x, v);
        }
        for (; x + 16u <= w; x += 16u) {
            vst1q_u8(dr + x, vld1q_u8(sr + x));
        }
#endif
        for (; x < w; ++x) {
            dr[x] = sr[x];
        }
        if (clean_dst) {
            fx_dcache_clean_nodsb(dr, w);
        }
    }
}

static inline void fx_dsb_sy(void)
{
    __asm__ volatile("dsb sy" ::: "memory");
}

static void fx_build_band_row_fast(const uint8_t *y_buf, uint32_t w, uint32_t h,
                                   uint32_t stride, uint32_t by, uint32_t gw,
                                   uint32_t cell_shift, int is_black_mist, uint16_t *out_row)
{
    uint32_t cell_size = 1u << cell_shift;
    uint32_t y0 = by << cell_shift;
    uint32_t y1 = y0 + cell_size;
    uint32_t bx = 0u;
    if (y1 > h) y1 = h;

#if defined(__aarch64__) && defined(__ARM_NEON)
    if (y1 - y0 == cell_size && cell_shift == 3u) {
        const uint8_t *r0 = y_buf + (uint64_t)(y0 + 0u) * (uint64_t)stride;
        const uint8_t *r2 = y_buf + (uint64_t)(y0 + 2u) * (uint64_t)stride;
        const uint8_t *r4 = y_buf + (uint64_t)(y0 + 4u) * (uint64_t)stride;
        const uint8_t *r6 = y_buf + (uint64_t)(y0 + 6u) * (uint64_t)stride;
        const uint8x16_t v_thr = vdupq_n_u8(FX_BLACK_MIST_THRESH);

        for (; (bx + 2u) <= gw && ((bx + 2u) << 3) <= w; bx += 2u) {
            uint32_t x0 = bx << 3;
            uint8x16_t v0 = vld1q_u8(r0 + x0);
            uint8x16_t v2 = vld1q_u8(r2 + x0);
            uint8x16_t v4 = vld1q_u8(r4 + x0);
            uint8x16_t v6 = vld1q_u8(r6 + x0);
            if (is_black_mist) {
                uint8x16_t d0 = vqsubq_u8(v0, v_thr);
                uint8x16_t d2 = vqsubq_u8(v2, v_thr);
                uint8x16_t d4 = vqsubq_u8(v4, v_thr);
                uint8x16_t d6 = vqsubq_u8(v6, v_thr);
                v0 = vqaddq_u8(vqaddq_u8(d0, d0), d0);
                v2 = vqaddq_u8(vqaddq_u8(d2, d2), d2);
                v4 = vqaddq_u8(vqaddq_u8(d4, d4), d4);
                v6 = vqaddq_u8(vqaddq_u8(d6, d6), d6);
            }
            uint16x8_t s = vpadalq_u8(vpaddlq_u8(v0), v2);
            s = vpadalq_u8(s, v4);
            s = vpadalq_u8(s, v6);
            uint16x4_t sums = vpadd_u16(vget_low_u16(s), vget_high_u16(s));
            sums = vshl_n_u16(vpadd_u16(sums, sums), 3);
            out_row[bx]      = vget_lane_u16(sums, 0);
            out_row[bx + 1u] = vget_lane_u16(sums, 1);
        }
    } else if (y1 - y0 == cell_size && (cell_shift == 4u || cell_shift == 5u)) {
        /* Row-major 64B cache-line sequential streaming: yy outer, bx inner (yy += 8 on 24MP shift=5). */
        const uint8x16_t v_thr = vdupq_n_u8(FX_BLACK_MIST_THRESH);
        const uint16x8_t v_max = vdupq_n_u16(65280u);
        uint32_t full_gw = w >> cell_shift;
        uint32_t y_step  = (cell_shift == 5u) ? 8u : 4u;
        uint32_t i, yy;
        if (full_gw > gw) full_gw = gw;
        for (i = 0u; i < full_gw; ++i) out_row[i] = 0u;
        for (yy = y0; yy < y1; yy += y_step) {
            const uint8_t *row = y_buf + (uint64_t)yy * (uint64_t)stride;
            if (cell_shift == 5u) {
                for (bx = 0u; bx + 2u <= full_gw; bx += 2u) {
                    const uint8_t *p = row + (bx << 5);
                    uint8x16_t v0 = vld1q_u8(p);
                    uint8x16_t v1 = vld1q_u8(p + 16u);
                    uint8x16_t v2 = vld1q_u8(p + 32u);
                    uint8x16_t v3 = vld1q_u8(p + 48u);
                    if (is_black_mist) {
                        uint8x16_t d0 = vqsubq_u8(v0, v_thr);
                        uint8x16_t d1 = vqsubq_u8(v1, v_thr);
                        uint8x16_t d2 = vqsubq_u8(v2, v_thr);
                        uint8x16_t d3 = vqsubq_u8(v3, v_thr);
                        v0 = vqaddq_u8(vqaddq_u8(d0, d0), d0);
                        v1 = vqaddq_u8(vqaddq_u8(d1, d1), d1);
                        v2 = vqaddq_u8(vqaddq_u8(d2, d2), d2);
                        v3 = vqaddq_u8(vqaddq_u8(d3, d3), d3);
                    }
                    out_row[bx]      = (uint16_t)(out_row[bx]      + vaddlvq_u8(v0) + vaddlvq_u8(v1));
                    out_row[bx + 1u] = (uint16_t)(out_row[bx + 1u] + vaddlvq_u8(v2) + vaddlvq_u8(v3));
                }
                if (bx < full_gw) {
                    const uint8_t *p = row + (bx << 5);
                    uint8x16_t v0 = vld1q_u8(p);
                    uint8x16_t v1 = vld1q_u8(p + 16u);
                    if (is_black_mist) {
                        uint8x16_t d0 = vqsubq_u8(v0, v_thr);
                        uint8x16_t d1 = vqsubq_u8(v1, v_thr);
                        v0 = vqaddq_u8(vqaddq_u8(d0, d0), d0);
                        v1 = vqaddq_u8(vqaddq_u8(d1, d1), d1);
                    }
                    out_row[bx] = (uint16_t)(out_row[bx] + vaddlvq_u8(v0) + vaddlvq_u8(v1));
                }
            } else {
                for (bx = 0u; bx + 4u <= full_gw; bx += 4u) {
                    const uint8_t *p = row + (bx << 4);
                    uint8x16_t v0 = vld1q_u8(p);
                    uint8x16_t v1 = vld1q_u8(p + 16u);
                    uint8x16_t v2 = vld1q_u8(p + 32u);
                    uint8x16_t v3 = vld1q_u8(p + 48u);
                    if (is_black_mist) {
                        uint8x16_t d0 = vqsubq_u8(v0, v_thr);
                        uint8x16_t d1 = vqsubq_u8(v1, v_thr);
                        uint8x16_t d2 = vqsubq_u8(v2, v_thr);
                        uint8x16_t d3 = vqsubq_u8(v3, v_thr);
                        v0 = vqaddq_u8(vqaddq_u8(d0, d0), d0);
                        v1 = vqaddq_u8(vqaddq_u8(d1, d1), d1);
                        v2 = vqaddq_u8(vqaddq_u8(d2, d2), d2);
                        v3 = vqaddq_u8(vqaddq_u8(d3, d3), d3);
                    }
                    out_row[bx]      = (uint16_t)(out_row[bx]      + vaddlvq_u8(v0));
                    out_row[bx + 1u] = (uint16_t)(out_row[bx + 1u] + vaddlvq_u8(v1));
                    out_row[bx + 2u] = (uint16_t)(out_row[bx + 2u] + vaddlvq_u8(v2));
                    out_row[bx + 3u] = (uint16_t)(out_row[bx + 3u] + vaddlvq_u8(v3));
                }
                for (; bx < full_gw; ++bx) {
                    uint8x16_t v0 = vld1q_u8(row + (bx << 4));
                    if (is_black_mist) {
                        uint8x16_t d0 = vqsubq_u8(v0, v_thr);
                        v0 = vqaddq_u8(vqaddq_u8(d0, d0), d0);
                    }
                    out_row[bx] = (uint16_t)(out_row[bx] + vaddlvq_u8(v0));
                }
            }
        }
        i = 0u;
        if (cell_shift == 5u) {
            for (; i + 8u <= full_gw; i += 8u) {
                uint16x8_t s = vshlq_n_u16(vld1q_u16(out_row + i), 1);
                vst1q_u16(out_row + i, vminq_u16(s, v_max));
            }
            for (; i < full_gw; ++i) {
                uint32_t avg_q8 = (uint32_t)out_row[i] << 1;
                out_row[i] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        } else {
            for (; i + 8u <= full_gw; i += 8u) {
                uint16x8_t s = vshlq_n_u16(vld1q_u16(out_row + i), 2);
                vst1q_u16(out_row + i, vminq_u16(s, v_max));
            }
            for (; i < full_gw; ++i) {
                uint32_t avg_q8 = (uint32_t)out_row[i] << 2;
                out_row[i] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        }
        bx = full_gw;
    }
#endif

    for (; bx < gw; ++bx) {
        uint32_t x0 = bx << cell_shift;
        uint32_t x1 = x0 + cell_size;
        uint32_t sum = 0u, cnt = 0u;
        uint32_t y_step = (cell_shift == 5u) ? 8u : ((cell_shift == 3u) ? 2u : 4u);
        uint32_t yy, xx;
        if (x1 > w) x1 = w;
        for (yy = y0; yy < y1; yy += y_step) {
            const uint8_t *row = y_buf + (uint64_t)yy * (uint64_t)stride;
            for (xx = x0; xx < x1; ++xx) {
                uint32_t p = (uint32_t)row[xx];
                if (is_black_mist) {
                    if (p > FX_BLACK_MIST_THRESH) {
                        uint32_t hi = (p - FX_BLACK_MIST_THRESH) * 3u;
                        sum += (hi > 255u) ? 255u : hi;
                    }
                } else {
                    sum += p;
                }
                cnt++;
            }
        }
        if (cnt == 0u) cnt = 1u;
        {
            uint32_t avg_q8 = (sum << 8) / cnt;
            out_row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
        }
    }

    if (gw > 1u) {
        uint32_t pass;
        for (pass = 0u; pass < 2u; ++pass) {
            uint32_t prev = (uint32_t)out_row[0];
            uint32_t i = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
            {
                uint16x8_t left = vdupq_n_u16((uint16_t)prev);
                for (; i + 8u < gw; i += 8u) {
                    uint16x8_t cur   = vld1q_u16(out_row + i);
                    uint16x8_t right = vld1q_u16(out_row + i + 1u);
                    uint16x8_t sides = vhaddq_u16(vextq_u16(left, cur, 7), right);
                    vst1q_u16(out_row + i, vrhaddq_u16(sides, cur));
                    left = cur;
                }
                prev = vgetq_lane_u16(left, 7);
            }
#endif
            for (; i < gw; ++i) {
                uint32_t cur = (uint32_t)out_row[i];
                uint32_t nxt = (i + 1u < gw) ? (uint32_t)out_row[i + 1u] : cur;
                out_row[i] = (uint16_t)((prev + (cur << 1) + nxt + 2u) >> 2);
                prev = cur;
            }
        }
    }
}

static inline void fx_stage_grain_tile_l1(int8_t *dst_528)
{
    uint32_t i;
#if defined(__aarch64__) && defined(__ARM_NEON)
    for (i = 0u; i < 528u; i += 16u) {
        vst1q_s8(dst_528 + i, vld1q_s8(k_fx_grain_tile + i));
    }
#else
    for (i = 0u; i < 528u; ++i) {
        dst_528[i] = k_fx_grain_tile[i];
    }
#endif
}

#if defined(__aarch64__) && defined(__ARM_NEON)
static inline uint8x16_t fx_grain16_neon(
    const int8_t *tile, uint8x16_t p, uint32_t x, uint32_t fine_off, uint32_t clump_off,
    int is_hp5, uint8x8_t v_amp)
{
    uint8x16_t inv_p = vmvnq_u8(p);
    uint16x8_t e_lo  = vmull_u8(vget_low_u8(p), vget_low_u8(inv_p));
    uint16x8_t e_hi  = vmull_high_u8(p, inv_p);
    uint8x16_t env   = vuzp2q_u8(vreinterpretq_u8_u16(e_lo), vreinterpretq_u8_u16(e_hi));

    /* tile has 512+16 = 528 B wrap tail, so vld1q_s8 at <=511 is always safe & eliminates ins! */
    int8x16_t fine   = vld1q_s8(tile + ((x + fine_off) & 511u));
    int8x16_t c16    = vld1q_s8(tile + (((x >> 1) + clump_off) & 511u));
    int8x16_t clump  = vzip1q_s8(c16, c16);
    int8x16_t n      = is_hp5
        ? vrhaddq_s8(clump, vrhaddq_s8(clump, fine))
        : vrhaddq_s8(fine, clump);

    int16x8_t sc_lo  = vreinterpretq_s16_u16(vshrq_n_u16(vmull_u8(vget_low_u8(env), v_amp), 4));
    int16x8_t sc_hi  = vreinterpretq_s16_u16(vshrq_n_u16(vmull_u8(vget_high_u8(env), v_amp), 4));
    int16x8_t d_lo   = vshrq_n_s16(vmulq_s16(vmovl_s8(vget_low_s8(n)), sc_lo), 9);
    int16x8_t d_hi   = vshrq_n_s16(vmulq_s16(vmovl_high_s8(n), sc_hi), 9);

    int16x8_t sum_lo = vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(p))), d_lo);
    int16x8_t sum_hi = vaddq_s16(vreinterpretq_s16_u16(vmovl_high_u8(p)), d_hi);
    return vqmovun_high_s16(vqmovun_s16(sum_lo), sum_hi);
}

/* Pre-multiplied Black Mist (single multiply!) + unsigned vmlal_u8 / vhaddq_u8 White Mist. */
static inline uint8x16_t fx_lv_mist16_neon(
    uint8x16_t p, const uint8_t *anchors, uint8x8_t wx, uint8x8_t iwx,
    int black, uint8x8_t alpha, uint8x8_t keep, int is_half_white)
{
    uint8x8_t l = vdup_n_u8(anchors[0]);
    uint8x8_t m = vdup_n_u8(anchors[1]);
    uint8x8_t r = vdup_n_u8(anchors[2]);
    uint16x8_t lo = vmlal_u8(vmull_u8(l, iwx), m, wx);
    uint16x8_t hi = vmlal_u8(vmull_u8(m, iwx), r, wx);
    uint8x16_t bloom = vrshrn_high_n_u16(vrshrn_n_u16(lo, 3), hi, 3);
    if (black) {
        uint8x16_t inv = vmvnq_u8(p);
        lo = vmull_u8(vget_low_u8(inv), vget_low_u8(bloom));
        hi = vmull_high_u8(inv, bloom);
        return vqaddq_u8(p, vuzp2q_u8(vreinterpretq_u8_u16(lo), vreinterpretq_u8_u16(hi)));
    }
    if (is_half_white) return vhaddq_u8(p, bloom);
    lo = vmlal_u8(vmull_u8(vget_low_u8(p), keep), vget_low_u8(bloom), alpha);
    hi = vmlal_u8(vmull_u8(vget_high_u8(p), keep), vget_high_u8(bloom), alpha);
    return vcombine_u8(vrshrn_n_u16(lo, 8), vrshrn_n_u16(hi, 8));
}

static inline void fx_mist_span8_neon(
    uint8_t *dst, uint8_t b0_u8, uint8_t b1_u8,
    uint8x8_t v_wx8, uint8x8_t v_iwx8,
    int is_black_mist, uint8x8_t v_alpha_u8, uint8x8_t v_keep_u8, int is_half_white)
{
    uint8x8_t b0, b1, bloom, p, out;
    if (is_black_mist && (b0_u8 | b1_u8) == 0u) return;
    b0 = vdup_n_u8(b0_u8);
    b1 = vdup_n_u8(b1_u8);
    bloom = vrshrn_n_u16(vmlal_u8(vmull_u8(b0, v_iwx8), b1, v_wx8), 3);
    p = vld1_u8(dst);
    if (is_black_mist) {
        uint8x8_t add = vshrn_n_u16(vmull_u8(vmvn_u8(p), bloom), 8);
        out = vqadd_u8(p, add);
    } else if (is_half_white) {
        out = vhadd_u8(p, bloom);
    } else {
        out = vrshrn_n_u16(vmlal_u8(vmull_u8(p, v_keep_u8), bloom, v_alpha_u8), 8);
    }
    vst1_u8(dst, out);
}

static inline void fx_mist_span16_neon(
    uint8_t *dst, uint8_t b0_u8, uint8_t b1_u8,
    uint8x8_t v_wx_lo, uint8x8_t v_iwx_lo, uint8x8_t v_wx_hi, uint8x8_t v_iwx_hi,
    int is_black_mist, uint8x8_t v_alpha_u8, uint8x8_t v_keep_u8, int is_half_white)
{
    uint8x8_t b0, b1, bl_lo, bl_hi, p_lo, p_hi;
    uint8x16_t p16, out;
    if (is_black_mist && (b0_u8 | b1_u8) == 0u) return;
    b0 = vdup_n_u8(b0_u8);
    b1 = vdup_n_u8(b1_u8);
    bl_lo = vrshrn_n_u16(vmlal_u8(vmull_u8(b0, v_iwx_lo), b1, v_wx_lo), 4);
    bl_hi = vrshrn_n_u16(vmlal_u8(vmull_u8(b0, v_iwx_hi), b1, v_wx_hi), 4);
    p16 = vld1q_u8(dst);
    p_lo = vget_low_u8(p16);
    p_hi = vget_high_u8(p16);
    if (is_black_mist) {
        uint8x8_t a_lo = vshrn_n_u16(vmull_u8(vmvn_u8(p_lo), bl_lo), 8);
        uint8x8_t a_hi = vshrn_n_u16(vmull_u8(vmvn_u8(p_hi), bl_hi), 8);
        out = vcombine_u8(vqadd_u8(p_lo, a_lo), vqadd_u8(p_hi, a_hi));
    } else if (is_half_white) {
        out = vhaddq_u8(p16, vcombine_u8(bl_lo, bl_hi));
    } else {
        uint16x8_t lo = vmlal_u8(vmull_u8(p_lo, v_keep_u8), bl_lo, v_alpha_u8);
        uint16x8_t hi = vmlal_u8(vmull_u8(p_hi, v_keep_u8), bl_hi, v_alpha_u8);
        out = vcombine_u8(vrshrn_n_u16(lo, 8), vrshrn_n_u16(hi, 8));
    }
    vst1q_u8(dst, out);
}
#endif

static __attribute__((noinline)) void fx_apply_grain_only_fast(
    uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t stride,
    int is_hp5, int32_t grain_amp, uint32_t seed, int skip_inv,
    ZfHdfScratch *sc)
{
    /* Stage 528B grain LUT into L1D-cached WBWA scratch ONCE (ZERO large stack allocation
     * on 4 KiB DISPVDSR RTOS stack, and eliminates 153,600 Non-Cacheable .rodata AXI reads/frame!) */
    int8_t *tile_l1;
#if defined(__aarch64__) && defined(__ARM_NEON)
    const uint8x8_t v_amp = vdup_n_u8((uint8_t)grain_amp);
#endif
    uint32_t y;
    if (!sc) return;
    tile_l1 = sc->tile_l1;
    fx_stage_grain_tile_l1(tile_l1);

    if (!skip_inv) {
        /* Single bulk D-cache invalidate + ONE dsb sy (reduces 481 SMP barriers/frame to 2!) */
        for (y = 0u; y < h; ++y) {
            fx_dcache_inv_nodsb(y_buf + (uint64_t)y * (uint64_t)stride, w);
        }
        fx_dsb_sy();
    }

    for (y = 0u; y < h; y += 2u) {
        uint32_t rows = (y + 1u < h) ? 2u : 1u, ri, clump_off;
        uint8_t *r0 = y_buf + (uint64_t)y * (uint64_t)stride;
        clump_off = fx_row_hash_off(y >> 1, seed ^ 0xa5a55a5au);
        for (ri = 0u; ri < rows; ++ri) {
            uint8_t *row = r0 + (uint64_t)ri * (uint64_t)stride;
            uint32_t fine_off = fx_row_hash_off(y + ri, seed);
            uint32_t x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
            for (; x + 32u <= w; x += 32u) {
                uint8x16_t p0 = vld1q_u8(row + x);
                uint8x16_t p1 = vld1q_u8(row + x + 16u);
                vst1q_u8(row + x,       fx_grain16_neon(tile_l1, p0, x,       fine_off, clump_off, is_hp5, v_amp));
                vst1q_u8(row + x + 16u, fx_grain16_neon(tile_l1, p1, x + 16u, fine_off, clump_off, is_hp5, v_amp));
            }
            for (; x + 16u <= w; x += 16u) {
                uint8x16_t p = vld1q_u8(row + x);
                vst1q_u8(row + x, fx_grain16_neon(tile_l1, p, x, fine_off, clump_off, is_hp5, v_amp));
            }
#endif
            for (; x < w; ++x) {
                int32_t p = (int32_t)row[x];
                int32_t env = (p * (255 - p)) >> 8;
                int32_t fine = (int32_t)tile_l1[(x + fine_off) & 511u];
                int32_t clump = (int32_t)tile_l1[((x >> 1) + clump_off) & 511u];
                int32_t n = is_hp5 ? ((clump * 3 + fine + 2) >> 2) : ((clump + fine + 1) >> 1);
                int32_t sc = (env * grain_amp) >> 4;
                row[x] = fx_clamp_u8(p + ((n * sc) >> 9));
            }
            fx_dcache_clean_inv_nodsb(row, w);
        }
    }
    fx_dsb_sy();
}

static __attribute__((noinline)) void fx_apply_mist_fast(
    uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t stride,
    uint32_t cell_shift, int is_black_mist, int32_t mist_alpha,
    int skip_inv, ZfHdfScratch *sc)
{
    uint32_t cell_size = 1u << cell_shift;
    uint32_t cell_mask = cell_size - 1u;
    uint32_t v_shift   = cell_shift + 8u;
    uint32_t v_round   = 1u << (v_shift - 1u);
    uint32_t gw = (w + cell_size - 1u) >> cell_shift;
    uint32_t gh = (h + cell_size - 1u) >> cell_shift;
    int do_inv        = ((skip_inv & 1) == 0);
    int do_clean      = ((skip_inv & 2) == 0);
    int upfront_clean = ((skip_inv & 4) != 0);
    int is_half_white = (!is_black_mist && mist_alpha == 128) ? 1 : 0;
    uint32_t keep_u32 = (uint32_t)(256 - mist_alpha);
    uint16_t (*hrow)[FX_MAX_GRID_W];
    uint16_t (*vrow)[FX_MAX_GRID_W];
    uint8_t  *row_bloom;
    uint32_t by, bx;

    if (!sc || gw == 0u || gw > FX_MAX_GRID_W || gh == 0u ||
        (uint64_t)gw * (uint64_t)gh > (uint64_t)FX_HDF_CORE_U16S) return;
    hrow      = (uint16_t (*)[FX_MAX_GRID_W])(void *)sc->core;
    vrow      = (uint16_t (*)[FX_MAX_GRID_W])(void *)(sc->core + 3u * FX_MAX_GRID_W);
    row_bloom = (uint8_t *)(void *)(sc->core + 5u * FX_MAX_GRID_W);

    /* Opt 5: Single upfront bulk D-cache invalidate + ONE dsb sy (eliminates 86..126 barriers!) */
    if (do_inv) {
        uint32_t yy;
        for (yy = 0u; yy < h; ++yy) {
            fx_dcache_inv_nodsb(y_buf + (uint64_t)yy * (uint64_t)stride, w);
        }
        fx_dsb_sy();
    }

    fx_build_band_row_fast(y_buf, w, h, stride, 0u, gw, cell_shift, is_black_mist, hrow[0]);
    if (gh > 1u) {
        fx_build_band_row_fast(y_buf, w, h, stride, 1u, gw, cell_shift, is_black_mist, hrow[1]);
    } else {
        for (bx = 0u; bx < gw; ++bx) hrow[1][bx] = hrow[0][bx];
    }
    fx_vblur_row(hrow[0], hrow[0], hrow[1], gw, vrow[0]);

#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint8_t k_wx8[8]    = { 0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u};
    static const uint8_t k_iwx8[8]   = { 8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u};
    static const uint8_t k_wx_lo[8]  = { 0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u};
    static const uint8_t k_iwx_lo[8] = {16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u};
    static const uint8_t k_wx_hi[8]  = { 8u,  9u, 10u, 11u, 12u, 13u, 14u, 15u};
    static const uint8_t k_iwx_hi[8] = { 8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u};
    const uint8x8_t v_wx8      = vld1_u8(k_wx8);
    const uint8x8_t v_iwx8     = vld1_u8(k_iwx8);
    const uint8x8_t v_wx_lo    = vld1_u8(k_wx_lo);
    const uint8x8_t v_iwx_lo   = vld1_u8(k_iwx_lo);
    const uint8x8_t v_wx_hi    = vld1_u8(k_wx_hi);
    const uint8x8_t v_iwx_hi   = vld1_u8(k_iwx_hi);
    const uint8x8_t v_alpha_u8 = vdup_n_u8((uint8_t)mist_alpha);
    const uint8x8_t v_keep_u8  = vdup_n_u8((uint8_t)keep_u32);
#endif

    for (by = 0u; by < gh; ++by) {
        uint32_t cur_slot  = by % 3u;
        uint32_t next_slot = (by + 1u) % 3u;
        uint32_t n2_slot   = (by + 2u) % 3u;
        const uint16_t *vr0, *vr1;
        uint32_t y0, y1, y;

        if (by + 2u < gh) {
            fx_build_band_row_fast(y_buf, w, h, stride, by + 2u, gw, cell_shift, is_black_mist, hrow[n2_slot]);
            fx_vblur_row(hrow[cur_slot], hrow[next_slot], hrow[n2_slot], gw, vrow[(by + 1u) & 1u]);
        } else if (by + 1u < gh) {
            fx_vblur_row(hrow[cur_slot], hrow[next_slot], hrow[next_slot], gw, vrow[(by + 1u) & 1u]);
        } else {
            for (bx = 0u; bx < gw; ++bx) vrow[(by + 1u) & 1u][bx] = vrow[by & 1u][bx];
        }

        vr0 = vrow[by & 1u];
        vr1 = vrow[(by + 1u) & 1u];
        y0  = by << cell_shift;
        y1  = y0 + cell_size;
        if (y1 > h) y1 = h;

        for (y = y0; y < y1; ++y) {
            uint8_t *row = y_buf + (uint64_t)y * (uint64_t)stride;
            uint32_t wy = y - y0, iwy = cell_size - wy, col = 0u, x = 0u;
            uint8_t row_nz = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
            uint8x8_t v_or = vdup_n_u8(0u);
            if (cell_shift == 3u) {
                for (; col + 8u <= gw; col += 8u) {
                    uint16x8_t a = vld1q_u16(vr0 + col), b = vld1q_u16(vr1 + col);
                    uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(a), (uint16_t)iwy), vget_low_u16(b), (uint16_t)wy);
                    uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(a, (uint16_t)iwy), b, (uint16_t)wy);
                    uint8x8_t v8  = vmovn_u16(vrshrn_high_n_u32(vrshrn_n_u32(lo, 11), hi, 11));
                    if (is_black_mist) {
                        v8   = vrshrn_n_u16(vmull_u8(v8, v_alpha_u8), 8);
                        v_or = vorr_u8(v_or, v8);
                    }
                    vst1_u8(row_bloom + col, v8);
                }
            } else if (cell_shift == 4u) {
                for (; col + 8u <= gw; col += 8u) {
                    uint16x8_t a = vld1q_u16(vr0 + col), b = vld1q_u16(vr1 + col);
                    uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(a), (uint16_t)iwy), vget_low_u16(b), (uint16_t)wy);
                    uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(a, (uint16_t)iwy), b, (uint16_t)wy);
                    uint8x8_t v8  = vmovn_u16(vrshrn_high_n_u32(vrshrn_n_u32(lo, 12), hi, 12));
                    if (is_black_mist) {
                        v8   = vrshrn_n_u16(vmull_u8(v8, v_alpha_u8), 8);
                        v_or = vorr_u8(v_or, v8);
                    }
                    vst1_u8(row_bloom + col, v8);
                }
            } else if (cell_shift == 5u) {
                for (; col + 8u <= gw; col += 8u) {
                    uint16x8_t a = vld1q_u16(vr0 + col), b = vld1q_u16(vr1 + col);
                    uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(a), (uint16_t)iwy), vget_low_u16(b), (uint16_t)wy);
                    uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(a, (uint16_t)iwy), b, (uint16_t)wy);
                    uint8x8_t v8  = vmovn_u16(vrshrn_high_n_u32(vrshrn_n_u32(lo, 13), hi, 13));
                    if (is_black_mist) {
                        v8   = vrshrn_n_u16(vmull_u8(v8, v_alpha_u8), 8);
                        v_or = vorr_u8(v_or, v8);
                    }
                    vst1_u8(row_bloom + col, v8);
                }
            }
            if (is_black_mist) row_nz = vmaxv_u8(v_or);
#endif
            for (bx = col; bx < gw; ++bx) {
                uint32_t v = ((uint32_t)vr0[bx] * iwy + (uint32_t)vr1[bx] * wy + v_round) >> v_shift;
                if (v > 255u) v = 255u;
                if (is_black_mist) v = (v * (uint32_t)mist_alpha + 128u) >> 8;
                row_bloom[bx] = (uint8_t)v;
                row_nz |= (uint8_t)v;
            }
            row_bloom[gw] = row_bloom[gw - 1u];

            /* Opt 1: Zero-read/zero-write fast-skip for zero-halo Black Mist rows! */
            if (is_black_mist && row_nz == 0u) {
                if (do_clean && !upfront_clean) fx_dcache_clean_inv_nodsb(row, w);
                continue;
            }

#if defined(__aarch64__) && defined(__ARM_NEON)
            if (cell_shift == 3u) {
                for (; x + 16u <= w; x += 16u) {
                    const uint8_t *anc = row_bloom + (x >> 3);
                    if (is_black_mist && (anc[0] | anc[1] | anc[2]) == 0u) continue;
                    vst1q_u8(row + x, fx_lv_mist16_neon(vld1q_u8(row + x), anc,
                                                        v_wx8, v_iwx8, is_black_mist,
                                                        v_alpha_u8, v_keep_u8, is_half_white));
                }
                if (x + 8u <= w) {
                    uint32_t bx0 = x >> 3;
                    fx_mist_span8_neon(row + x, row_bloom[bx0], row_bloom[bx0 + 1u],
                                       v_wx8, v_iwx8, is_black_mist, v_alpha_u8, v_keep_u8, is_half_white);
                    x += 8u;
                }
            } else if (cell_shift == 4u) {
                for (bx = 0u; x + 16u <= w; x += 16u, ++bx) {
                    if (is_black_mist && (row_bloom[bx] | row_bloom[bx + 1u]) == 0u) continue;
                    fx_mist_span16_neon(row + x, row_bloom[bx], row_bloom[bx + 1u],
                                        v_wx_lo, v_iwx_lo, v_wx_hi, v_iwx_hi,
                                        is_black_mist, v_alpha_u8, v_keep_u8, is_half_white);
                }
            } else if (cell_shift == 5u) {
                for (bx = 0u; x + 32u <= w; x += 32u, ++bx) {
                    uint8_t b0 = row_bloom[bx], b1 = row_bloom[bx + 1u];
                    uint8_t bm;
                    if (is_black_mist && (b0 | b1) == 0u) continue;
                    bm = (uint8_t)(((uint32_t)b0 + (uint32_t)b1 + 1u) >> 1);
                    fx_mist_span16_neon(row + x, b0, bm,
                                        v_wx_lo, v_iwx_lo, v_wx_hi, v_iwx_hi,
                                        is_black_mist, v_alpha_u8, v_keep_u8, is_half_white);
                    fx_mist_span16_neon(row + x + 16u, bm, b1,
                                        v_wx_lo, v_iwx_lo, v_wx_hi, v_iwx_hi,
                                        is_black_mist, v_alpha_u8, v_keep_u8, is_half_white);
                }
            }
#endif
            for (; x < w; ++x) {
                uint32_t bx0 = x >> cell_shift, wx = x & cell_mask, iwx = cell_size - wx;
                uint32_t bloom = ((uint32_t)row_bloom[bx0] * iwx +
                                  (uint32_t)row_bloom[bx0 + 1u] * wx + (cell_size >> 1)) >> cell_shift;
                int32_t p = (int32_t)row[x];
                if (is_black_mist) {
                    if (bloom) row[x] = fx_clamp_u8(p + (((255 - p) * (int32_t)bloom) >> 8));
                } else {
                    row[x] = fx_clamp_u8((int32_t)(((uint32_t)p * keep_u32 + bloom * (uint32_t)mist_alpha + 128u) >> 8));
                }
            }
            if (do_clean) fx_dcache_clean_inv_nodsb(row, w);
        }
    }
    if (do_clean) fx_dsb_sy();
}

#if defined(__aarch64__) && defined(__ARM_NEON)
/* Soft quadratic highlight energy above Y=156, saturating smoothly at Y=220 -> 255.
 * Exact integer match to: d = max(0, p - 156), e = min(255, (d * d) >> 4). */
static inline __attribute__((always_inline)) uint8x16_t fx_hdf_energy16_neon(
    uint8x16_t p, uint8x16_t v_thr)
{
    uint8x16_t d = vqsubq_u8(p, v_thr);
    uint16x8_t d2_lo = vmull_u8(vget_low_u8(d), vget_low_u8(d));
    uint16x8_t d2_hi = vmull_high_u8(d, d);
    return vcombine_u8(vqshrn_n_u16(d2_lo, 4), vqshrn_n_u16(d2_hi, 4));
}

static inline __attribute__((always_inline)) uint8x16_t fx_hdf_lv16_q4_neon(
    uint8x16_t p, const uint16_t *q4_anchors,
    uint16x8_t v_wx8_16, uint16x8_t v_iwx8_16, uint8x8_t v_alpha_u8)
{
    uint16x8_t b0 = vdupq_n_u16(q4_anchors[0]);
    uint16x8_t b1 = vdupq_n_u16(q4_anchors[1]);
    uint16x8_t b2 = vdupq_n_u16(q4_anchors[2]);
    uint16x8_t lo16 = vmlaq_u16(vmulq_u16(b0, v_iwx8_16), b1, v_wx8_16);
    uint16x8_t hi16 = vmlaq_u16(vmulq_u16(b1, v_iwx8_16), b2, v_wx8_16);
    uint8x16_t bloom = vcombine_u8(vrshrn_n_u16(lo16, 7), vrshrn_n_u16(hi16, 7));
    uint8x16_t inv = vmvnq_u8(p);
    uint8x16_t t = vcombine_u8(
        vrshrn_n_u16(vmull_u8(vget_low_u8(inv), vget_low_u8(bloom)), 8),
        vrshrn_n_u16(vmull_high_u8(inv, bloom), 8));
    uint8x16_t add = vcombine_u8(
        vrshrn_n_u16(vmull_u8(vget_low_u8(t), v_alpha_u8), 8),
        vrshrn_n_u16(vmull_u8(vget_high_u8(t), v_alpha_u8), 8));
    return vqaddq_u8(p, add);
}

static inline __attribute__((always_inline)) void fx_hdf_span8_q4_neon(
    const int8_t *tile, uint8_t *dst, uint32_t x, uint16_t b0_q4, uint16_t b1_q4,
    uint16x8_t v_wx8_16, uint16x8_t v_iwx8_16, uint8x8_t v_alpha_u8,
    int use_grain, int is_hp5, uint8x8_t v_amp,
    uint32_t fine_off, uint32_t clump_off)
{
    uint16x8_t bl16 = vmlaq_u16(vmulq_u16(vdupq_n_u16(b0_q4), v_iwx8_16),
                                vdupq_n_u16(b1_q4), v_wx8_16);
    uint8x8_t bloom = vrshrn_n_u16(bl16, 7);
    uint8x8_t p = vld1_u8(dst);
    uint8x8_t t = vrshrn_n_u16(vmull_u8(vmvn_u8(p), bloom), 8);
    uint8x8_t add = vrshrn_n_u16(vmull_u8(t, v_alpha_u8), 8);
    uint8x8_t cy = vqadd_u8(p, add);
    if (use_grain) {
        int16x8_t out16 = vreinterpretq_s16_u16(vmovl_u8(cy));
        uint8x8_t env = vshrn_n_u16(vmull_u8(cy, vmvn_u8(cy)), 8);
        int8x8_t fine = vld1_s8(tile + ((x + fine_off) & 511u));
        int8x8_t c8 = vld1_s8(tile + (((x >> 1) + clump_off) & 511u));
        int8x8_t clump = vzip1_s8(c8, c8);
        int8x8_t n = is_hp5 ? vrhadd_s8(clump, vrhadd_s8(clump, fine)) : vrhadd_s8(fine, clump);
        int16x8_t sc = vreinterpretq_s16_u16(vshrq_n_u16(vmull_u8(env, v_amp), 4));
        out16 = vaddq_s16(out16, vshrq_n_s16(vmulq_s16(vmovl_s8(n), sc), 9));
        cy = vqmovun_s16(out16);
    }
    vst1_u8(dst, cy);
}

static inline __attribute__((always_inline)) void fx_hdf_span16_q4_neon(
    const int8_t *tile, uint8_t *dst, uint32_t x, uint16_t b0_q4, uint16_t b1_q4,
    uint16x8_t v_wx_lo16, uint16x8_t v_iwx_lo16,
    uint16x8_t v_wx_hi16, uint16x8_t v_iwx_hi16,
    uint8x8_t v_alpha_u8,
    int use_grain, int is_hp5, uint8x8_t v_amp,
    uint32_t fine_off, uint32_t clump_off)
{
    uint16x8_t b0 = vdupq_n_u16(b0_q4);
    uint16x8_t b1 = vdupq_n_u16(b1_q4);
    uint16x8_t bl_lo16 = vmlaq_u16(vmulq_u16(b0, v_iwx_lo16), b1, v_wx_lo16);
    uint16x8_t bl_hi16 = vmlaq_u16(vmulq_u16(b0, v_iwx_hi16), b1, v_wx_hi16);
    uint8x8_t bl_lo = vrshrn_n_u16(bl_lo16, 8);
    uint8x8_t bl_hi = vrshrn_n_u16(bl_hi16, 8);
    uint8x16_t p16 = vld1q_u8(dst);
    uint8x8_t p_lo = vget_low_u8(p16);
    uint8x8_t p_hi = vget_high_u8(p16);
    uint8x8_t t_lo = vrshrn_n_u16(vmull_u8(vmvn_u8(p_lo), bl_lo), 8);
    uint8x8_t t_hi = vrshrn_n_u16(vmull_u8(vmvn_u8(p_hi), bl_hi), 8);
    uint8x8_t a_lo = vrshrn_n_u16(vmull_u8(t_lo, v_alpha_u8), 8);
    uint8x8_t a_hi = vrshrn_n_u16(vmull_u8(t_hi, v_alpha_u8), 8);
    uint8x8_t cy_lo = vqadd_u8(p_lo, a_lo);
    uint8x8_t cy_hi = vqadd_u8(p_hi, a_hi);
    uint8x16_t out = vcombine_u8(cy_lo, cy_hi);
    if (use_grain) {
        out = fx_grain16_neon(tile, out, x, fine_off, clump_off, is_hp5, v_amp);
    }
    vst1q_u8(dst, out);
}
#endif

/* Pass 1: Extract full-frame Ricoh-style pure-Y highlight energy grid into core_out[gh * gw] (Q8: 0..65280). */
static __attribute__((noinline)) void fx_build_hdf_energy_grid(
    const uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t stride,
    uint32_t gw, uint32_t gh, uint32_t cell_shift, uint16_t *core_out)
{
    uint32_t cell_size = 1u << cell_shift;
    uint32_t y_step = (cell_shift == 3u) ? 2u : 4u;
    uint32_t by;

    for (by = 0u; by < gh; ++by) {
        uint32_t y0 = by << cell_shift;
        uint32_t y1 = y0 + cell_size;
        uint16_t *out_row = core_out + by * gw;
        uint32_t bx = 0u;
        if (y1 > h) y1 = h;

#if defined(__aarch64__) && defined(__ARM_NEON)
        if (y1 - y0 == cell_size && cell_shift == 3u) {
            const uint8_t *r0 = y_buf + (uint64_t)(y0 + 0u) * (uint64_t)stride;
            const uint8_t *r2 = y_buf + (uint64_t)(y0 + 2u) * (uint64_t)stride;
            const uint8_t *r4 = y_buf + (uint64_t)(y0 + 4u) * (uint64_t)stride;
            const uint8_t *r6 = y_buf + (uint64_t)(y0 + 6u) * (uint64_t)stride;
            const uint8x16_t v_thr = vdupq_n_u8(FX_HDF_THRESH);

            for (; (bx + 2u) <= gw && ((bx + 2u) << 3) <= w; bx += 2u) {
                uint32_t x0 = bx << 3;
                uint8x16_t e0 = fx_hdf_energy16_neon(vld1q_u8(r0 + x0), v_thr);
                uint8x16_t e2 = fx_hdf_energy16_neon(vld1q_u8(r2 + x0), v_thr);
                uint8x16_t e4 = fx_hdf_energy16_neon(vld1q_u8(r4 + x0), v_thr);
                uint8x16_t e6 = fx_hdf_energy16_neon(vld1q_u8(r6 + x0), v_thr);
                uint16x8_t s = vpadalq_u8(vpaddlq_u8(e0), e2);
                s = vpadalq_u8(s, e4);
                s = vpadalq_u8(s, e6);
                uint16x4_t sums = vpadd_u16(vget_low_u16(s), vget_high_u16(s));
                sums = vshl_n_u16(vpadd_u16(sums, sums), 3);
                out_row[bx]      = vget_lane_u16(sums, 0);
                out_row[bx + 1u] = vget_lane_u16(sums, 1);
            }
        } else if (y1 - y0 == cell_size && (cell_shift == 4u || cell_shift == 5u)) {
            const uint8x16_t v_thr = vdupq_n_u8(FX_HDF_THRESH);
            uint32_t q8_shift = (cell_shift == 4u) ? 2u : 0u;
            for (; bx < gw && ((bx + 1u) << cell_shift) <= w; ++bx) {
                uint32_t x0 = bx << cell_shift, yy;
                uint32x4_t acc32 = vdupq_n_u32(0u);
                for (yy = y0; yy < y1; yy += 4u) {
                    const uint8_t *row = y_buf + (uint64_t)yy * (uint64_t)stride + x0;
                    uint8x16_t e0 = fx_hdf_energy16_neon(vld1q_u8(row), v_thr);
                    uint16x8_t s16 = vpaddlq_u8(e0);
                    if (cell_shift == 5u) {
                        uint8x16_t e1 = fx_hdf_energy16_neon(vld1q_u8(row + 16u), v_thr);
                        s16 = vpadalq_u8(s16, e1);
                    }
                    acc32 = vpadalq_u16(acc32, s16);
                }
                uint64x2_t s64 = vpaddlq_u32(acc32);
                uint32_t sum = (uint32_t)(vgetq_lane_u64(s64, 0) + vgetq_lane_u64(s64, 1));
                uint32_t avg_q8 = sum << q8_shift;
                out_row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        }
#endif

        for (; bx < gw; ++bx) {
            uint32_t x0 = bx << cell_shift;
            uint32_t x1 = x0 + cell_size;
            uint32_t sum = 0u, cnt = 0u, yy, xx;
            if (x1 > w) x1 = w;
            for (yy = y0; yy < y1; yy += y_step) {
                const uint8_t *row = y_buf + (uint64_t)yy * (uint64_t)stride;
                for (xx = x0; xx < x1; ++xx) {
                    uint32_t p = (uint32_t)row[xx];
                    if (p > FX_HDF_THRESH) {
                        uint32_t d = p - FX_HDF_THRESH;
                        uint32_t e = (d * d) >> 4;
                        sum += (e > 255u) ? 255u : e;
                    }
                    cnt++;
                }
            }
            if (cnt == 0u) cnt = 1u;
            {
                uint32_t avg_q8 = (sum << 8) / cnt;
                out_row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        }
    }
}

/* 257-entry soft-knee LUT: round(65280 * (i * 2048) / (i * 2048 + 65280)) for i=0..256.
 * Eliminates 100% of 64-bit udiv instructions in fx_apply_hdf_iir_and_blend (max err = 15/65280 = 0.023%). */
static const uint16_t k_hdf_softknee_lut[257] = {
        0u,  1986u,  3854u,  5615u,  7279u,  8852u, 10341u, 11755u,
    13097u, 14374u, 15589u, 16748u, 17854u, 18911u, 19922u, 20890u,
    21817u, 22706u, 23560u, 24380u, 25168u, 25927u, 26657u, 27361u,
    28040u, 28695u, 29327u, 29937u, 30528u, 31098u, 31651u, 32186u,
    32704u, 33206u, 33693u, 34165u, 34624u, 35069u, 35501u, 35921u,
    36330u, 36727u, 37114u, 37490u, 37856u, 38213u, 38560u, 38899u,
    39229u, 39551u, 39866u, 40172u, 40472u, 40764u, 41049u, 41328u,
    41601u, 41867u, 42128u, 42383u, 42632u, 42876u, 43114u, 43348u,
    43577u, 43801u, 44020u, 44235u, 44446u, 44652u, 44855u, 45054u,
    45248u, 45439u, 45627u, 45811u, 45991u, 46168u, 46342u, 46513u,
    46681u, 46845u, 47007u, 47166u, 47323u, 47476u, 47627u, 47776u,
    47922u, 48066u, 48207u, 48346u, 48482u, 48617u, 48749u, 48880u,
    49008u, 49134u, 49258u, 49381u, 49501u, 49620u, 49737u, 49852u,
    49966u, 50078u, 50188u, 50297u, 50404u, 50509u, 50614u, 50716u,
    50817u, 50917u, 51016u, 51113u, 51209u, 51303u, 51396u, 51488u,
    51579u, 51669u, 51757u, 51845u, 51931u, 52016u, 52100u, 52183u,
    52265u, 52346u, 52426u, 52505u, 52583u, 52660u, 52736u, 52811u,
    52885u, 52958u, 53031u, 53103u, 53174u, 53244u, 53313u, 53381u,
    53449u, 53516u, 53582u, 53647u, 53712u, 53776u, 53839u, 53902u,
    53964u, 54025u, 54085u, 54145u, 54205u, 54263u, 54321u, 54379u,
    54435u, 54492u, 54547u, 54602u, 54657u, 54711u, 54764u, 54817u,
    54869u, 54921u, 54973u, 55023u, 55074u, 55124u, 55173u, 55222u,
    55270u, 55318u, 55366u, 55413u, 55459u, 55505u, 55551u, 55596u,
    55641u, 55686u, 55730u, 55773u, 55816u, 55859u, 55902u, 55944u,
    55986u, 56027u, 56068u, 56108u, 56149u, 56189u, 56228u, 56267u,
    56306u, 56345u, 56383u, 56421u, 56458u, 56496u, 56533u, 56569u,
    56605u, 56641u, 56677u, 56713u, 56748u, 56783u, 56817u, 56851u,
    56885u, 56919u, 56953u, 56986u, 57019u, 57051u, 57084u, 57116u,
    57148u, 57180u, 57211u, 57242u, 57273u, 57304u, 57334u, 57364u,
    57394u, 57424u, 57454u, 57483u, 57512u, 57541u, 57570u, 57598u,
    57626u, 57655u, 57682u, 57710u, 57737u, 57765u, 57792u, 57819u,
    57845u, 57872u, 57898u, 57924u, 57950u, 57976u, 58001u, 58027u,
    58052u,
};

static inline uint32_t fx_hdf_softknee_q8(const uint16_t lut[257], uint32_t raw)
{
    uint32_t idx = raw >> 11;
    if (idx >= 256u) {
        return 58052u;
    }
    {
        uint32_t frac = raw & 2047u;
        uint32_t v0 = (uint32_t)lut[idx];
        uint32_t v1 = (uint32_t)lut[idx + 1u];
        return v0 + (((v1 - v0) * frac + 1024u) >> 11);
    }
}

/* Symmetric 2D forward+backward exponential IIR pass on Q8 grid (pole = a256 / 256).
 * Both horizontal (4-row parallel 4x4 block-transposed NEON) and vertical (8-lane NEON) sweeps
 * are bit-for-bit identical to exact integer rounding (acc * a256 + x * b256 + 128) >> 8. */
static __attribute__((noinline)) void fx_build_hdf_iir2d_pass(
    uint16_t *grid, uint32_t gw, uint32_t gh, uint32_t a256)
{
    uint32_t b256 = 256u - a256;
    uint32_t y = 0u, x;

    if (gw > 1u) {
#if defined(__aarch64__) && defined(__ARM_NEON)
        for (; y + 4u <= gh; y += 4u) {
            uint16_t *r0 = grid + y * gw;
            uint16_t *r1 = r0 + gw;
            uint16_t *r2 = r1 + gw;
            uint16_t *r3 = r2 + gw;
            uint32x4_t acc = { r0[0], r1[0], r2[0], r3[0] };
            uint32_t rem;

            x = 1u;
            for (; x + 4u <= gw; x += 4u) {
                uint16x4_t v0 = vld1_u16(r0 + x);
                uint16x4_t v1 = vld1_u16(r1 + x);
                uint16x4_t v2 = vld1_u16(r2 + x);
                uint16x4_t v3 = vld1_u16(r3 + x);
                uint16x4x2_t t01 = vtrn_u16(v0, v1);
                uint16x4x2_t t23 = vtrn_u16(v2, v3);
                uint32x2x2_t c02 = vtrn_u32(vreinterpret_u32_u16(t01.val[0]), vreinterpret_u32_u16(t23.val[0]));
                uint32x2x2_t c13 = vtrn_u32(vreinterpret_u32_u16(t01.val[1]), vreinterpret_u32_u16(t23.val[1]));
                uint16x4_t o0, o1, o2, o3;

                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), vreinterpret_u16_u32(c02.val[0]), (uint16_t)b256), 8);
                o0  = vmovn_u32(acc);
                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), vreinterpret_u16_u32(c13.val[0]), (uint16_t)b256), 8);
                o1  = vmovn_u32(acc);
                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), vreinterpret_u16_u32(c02.val[1]), (uint16_t)b256), 8);
                o2  = vmovn_u32(acc);
                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), vreinterpret_u16_u32(c13.val[1]), (uint16_t)b256), 8);
                o3  = vmovn_u32(acc);

                t01 = vtrn_u16(o0, o1);
                t23 = vtrn_u16(o2, o3);
                c02 = vtrn_u32(vreinterpret_u32_u16(t01.val[0]), vreinterpret_u32_u16(t23.val[0]));
                c13 = vtrn_u32(vreinterpret_u32_u16(t01.val[1]), vreinterpret_u32_u16(t23.val[1]));
                vst1_u16(r0 + x, vreinterpret_u16_u32(c02.val[0]));
                vst1_u16(r1 + x, vreinterpret_u16_u32(c13.val[0]));
                vst1_u16(r2 + x, vreinterpret_u16_u32(c02.val[1]));
                vst1_u16(r3 + x, vreinterpret_u16_u32(c13.val[1]));
            }
            for (; x < gw; ++x) {
                uint16x4_t cx = { r0[x], r1[x], r2[x], r3[x] };
                uint16x4_t ox;
                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), cx, (uint16_t)b256), 8);
                ox  = vmovn_u32(acc);
                r0[x] = vget_lane_u16(ox, 0);
                r1[x] = vget_lane_u16(ox, 1);
                r2[x] = vget_lane_u16(ox, 2);
                r3[x] = vget_lane_u16(ox, 3);
            }

            /* Backward sweep */
            acc = (uint32x4_t){ r0[gw - 1u], r1[gw - 1u], r2[gw - 1u], r3[gw - 1u] };
            rem = gw - 1u;
            while ((rem & 3u) != 0u) {
                uint32_t xi = rem - 1u;
                uint16x4_t cx = { r0[xi], r1[xi], r2[xi], r3[xi] };
                uint16x4_t ox;
                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), cx, (uint16_t)b256), 8);
                ox  = vmovn_u32(acc);
                r0[xi] = vget_lane_u16(ox, 0);
                r1[xi] = vget_lane_u16(ox, 1);
                r2[xi] = vget_lane_u16(ox, 2);
                r3[xi] = vget_lane_u16(ox, 3);
                rem = xi;
            }
            while (rem >= 4u) {
                uint32_t xb = rem - 4u;
                uint16x4_t v0 = vld1_u16(r0 + xb);
                uint16x4_t v1 = vld1_u16(r1 + xb);
                uint16x4_t v2 = vld1_u16(r2 + xb);
                uint16x4_t v3 = vld1_u16(r3 + xb);
                uint16x4x2_t t01 = vtrn_u16(v0, v1);
                uint16x4x2_t t23 = vtrn_u16(v2, v3);
                uint32x2x2_t c02 = vtrn_u32(vreinterpret_u32_u16(t01.val[0]), vreinterpret_u32_u16(t23.val[0]));
                uint32x2x2_t c13 = vtrn_u32(vreinterpret_u32_u16(t01.val[1]), vreinterpret_u32_u16(t23.val[1]));
                uint16x4_t o0, o1, o2, o3;

                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), vreinterpret_u16_u32(c13.val[1]), (uint16_t)b256), 8);
                o3  = vmovn_u32(acc);
                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), vreinterpret_u16_u32(c02.val[1]), (uint16_t)b256), 8);
                o2  = vmovn_u32(acc);
                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), vreinterpret_u16_u32(c13.val[0]), (uint16_t)b256), 8);
                o1  = vmovn_u32(acc);
                acc = vrshrq_n_u32(vmlal_n_u16(vmulq_n_u32(acc, a256), vreinterpret_u16_u32(c02.val[0]), (uint16_t)b256), 8);
                o0  = vmovn_u32(acc);

                t01 = vtrn_u16(o0, o1);
                t23 = vtrn_u16(o2, o3);
                c02 = vtrn_u32(vreinterpret_u32_u16(t01.val[0]), vreinterpret_u32_u16(t23.val[0]));
                c13 = vtrn_u32(vreinterpret_u32_u16(t01.val[1]), vreinterpret_u32_u16(t23.val[1]));
                vst1_u16(r0 + xb, vreinterpret_u16_u32(c02.val[0]));
                vst1_u16(r1 + xb, vreinterpret_u16_u32(c13.val[0]));
                vst1_u16(r2 + xb, vreinterpret_u16_u32(c02.val[1]));
                vst1_u16(r3 + xb, vreinterpret_u16_u32(c13.val[1]));
                rem = xb;
            }
        }
#endif
        for (; y < gh; ++y) {
            uint16_t *row = grid + y * gw;
            uint32_t acc = (uint32_t)row[0];
            for (x = 1u; x < gw; ++x) {
                acc = (acc * a256 + (uint32_t)row[x] * b256 + 128u) >> 8;
                row[x] = (uint16_t)acc;
            }
            acc = (uint32_t)row[gw - 1u];
            for (x = gw - 1u; x > 0u; --x) {
                acc = (acc * a256 + (uint32_t)row[x - 1u] * b256 + 128u) >> 8;
                row[x - 1u] = (uint16_t)acc;
            }
        }
    }

    if (gh > 1u) {
        for (y = 1u; y < gh; ++y) {
            const uint16_t *prev = grid + (y - 1u) * gw;
            uint16_t *cur = grid + y * gw;
            x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
            for (; x + 8u <= gw; x += 8u) {
                uint16x8_t pv = vld1q_u16(prev + x);
                uint16x8_t cv = vld1q_u16(cur + x);
                uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(pv), (uint16_t)a256),
                                            vget_low_u16(cv), (uint16_t)b256);
                uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(pv, (uint16_t)a256),
                                                 cv, (uint16_t)b256);
                vst1q_u16(cur + x, vrshrn_high_n_u32(vrshrn_n_u32(lo, 8), hi, 8));
            }
#endif
            for (; x < gw; ++x) {
                cur[x] = (uint16_t)(((uint32_t)prev[x] * a256 + (uint32_t)cur[x] * b256 + 128u) >> 8);
            }
        }
        for (y = gh - 1u; y > 0u; --y) {
            const uint16_t *next = grid + y * gw;
            uint16_t *cur = grid + (y - 1u) * gw;
            x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
            for (; x + 8u <= gw; x += 8u) {
                uint16x8_t nv = vld1q_u16(next + x);
                uint16x8_t cv = vld1q_u16(cur + x);
                uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(nv), (uint16_t)a256),
                                            vget_low_u16(cv), (uint16_t)b256);
                uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(nv, (uint16_t)a256),
                                                 cv, (uint16_t)b256);
                vst1q_u16(cur + x, vrshrn_high_n_u32(vrshrn_n_u32(lo, 8), hi, 8));
            }
#endif
            for (; x < gw; ++x) {
                cur[x] = (uint16_t)(((uint32_t)next[x] * a256 + (uint32_t)cur[x] * b256 + 128u) >> 8);
            }
        }
    }
}

/* Resolution-invariant Q8 IIR poles [hdf_tier: 0=LO, 1=MD, 2=HI][gw_tier: 0..4][0=core, 1=wide] */
static const uint8_t k_hdf_poles[3][5][2] = {
    { {112u, 192u}, { 76u, 167u}, { 55u, 150u}, { 29u, 120u}, { 16u,  17u} }, /* HDF LO */
    { {128u, 208u}, { 92u, 188u}, { 71u, 174u}, { 41u, 148u}, { 16u,  36u} }, /* HDF MD */
    { {144u, 222u}, {109u, 207u}, { 88u, 197u}, { 57u, 176u}, { 16u,  67u} }, /* HDF HI */
};

/* Shared L1D-resident dual-scale IIR + 2x2 downsample + 9:3:3:1 center-aligned upsample + soft-knee LUT.
 * Uses caller-provided 257-entry WBWA scratch buffer (sc->row_bloom_q4, unused until Pass 2) for 0 stack arrays! */
static __attribute__((noinline)) void fx_run_hdf_dual_iir_l1(
    uint16_t *core, uint16_t *wide, uint16_t *sk_l1, uint32_t gw, uint32_t gh,
    uint32_t hdf_tier, int32_t k_core, int32_t k_wide)
{
    uint32_t wgw = (gw + 1u) >> 1;
    uint32_t wgh = (gh + 1u) >> 1;
    uint32_t gw_tier, a_core256, a_wide256;
    uint32_t i, ky, kx, by, bx;

    if (hdf_tier > 2u) hdf_tier = 2u;
    gw_tier = (gw >= 160u) ? 0u :
              ((gw >= 112u) ? 1u :
               ((gw >= 88u) ? 2u :
                ((gw >= 56u) ? 3u : 4u)));
    a_core256 = (uint32_t)k_hdf_poles[hdf_tier][gw_tier][0];
    a_wide256 = (uint32_t)k_hdf_poles[hdf_tier][gw_tier][1];

    for (i = 0u; i < 257u; ++i) {
        sk_l1[i] = k_hdf_softknee_lut[i];
    }

    /* Core IIR pass 1 (also acts as AA prefilter for 2x2 wide downsample) */
    fx_build_hdf_iir2d_pass(core, gw, gh, a_core256);

    /* Downsample 2x2 into wide[wgh * wgw] */
    for (ky = 0u; ky < wgh; ++ky) {
        uint32_t by0 = ky << 1;
        uint32_t by1 = (by0 + 1u < gh) ? (by0 + 1u) : (gh - 1u);
        const uint16_t *r0 = core + by0 * gw;
        const uint16_t *r1 = core + by1 * gw;
        uint16_t *wd = wide + ky * wgw;
        kx = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
        for (; kx + 8u <= wgw && ((kx + 8u) << 1) <= gw; kx += 8u) {
            uint16x8x2_t top = vld2q_u16(r0 + (kx << 1));
            uint16x8x2_t bot = vld2q_u16(r1 + (kx << 1));
            uint32x4_t s_lo  = vaddq_u32(vaddl_u16(vget_low_u16(top.val[0]), vget_low_u16(top.val[1])),
                                         vaddl_u16(vget_low_u16(bot.val[0]), vget_low_u16(bot.val[1])));
            uint32x4_t s_hi  = vaddq_u32(vaddl_high_u16(top.val[0], top.val[1]),
                                         vaddl_high_u16(bot.val[0], bot.val[1]));
            vst1q_u16(wd + kx, vrshrn_high_n_u32(vrshrn_n_u32(s_lo, 2), s_hi, 2));
        }
#endif
        for (; kx < wgw; ++kx) {
            uint32_t bx0 = kx << 1;
            uint32_t bx1 = (bx0 + 1u < gw) ? (bx0 + 1u) : (gw - 1u);
            uint32_t s4 = (uint32_t)r0[bx0] + (uint32_t)r0[bx1] +
                          (uint32_t)r1[bx0] + (uint32_t)r1[bx1];
            wd[kx] = (uint16_t)((s4 + 2u) >> 2);
        }
    }

    /* Core IIR pass 2 -> C2 smooth isotropic bell */
    fx_build_hdf_iir2d_pass(core, gw, gh, a_core256);

    /* 2-pass wide IIR -> C2 smooth isotropic heavy-tailed veil */
    fx_build_hdf_iir2d_pass(wide, wgw, wgh, a_wide256);
    fx_build_hdf_iir2d_pass(wide, wgw, wgh, a_wide256);

    /* Exact center-aligned 2x bilinear upsample (9:3:3:1 / 16) + soft-knee LUT (ZERO divisions) */
    for (by = 0u; by < gh; ++by) {
        uint32_t k_y = by >> 1;
        uint32_t k_yo = ((by & 1u) == 0u)
            ? ((k_y > 0u) ? (k_y - 1u) : 0u)
            : ((k_y + 1u < wgh) ? (k_y + 1u) : (wgh - 1u));
        uint16_t *c_row = core + by * gw;
        const uint16_t *w_r0 = wide + k_y * wgw;
        const uint16_t *w_r1 = wide + k_yo * wgw;
        for (bx = 0u; bx < gw; ++bx) {
            uint32_t k_x = bx >> 1;
            uint32_t k_xo = ((bx & 1u) == 0u)
                ? ((k_x > 0u) ? (k_x - 1u) : 0u)
                : ((k_x + 1u < wgw) ? (k_x + 1u) : (wgw - 1u));
            uint32_t w_val = ((uint32_t)w_r0[k_x] * 9u + (uint32_t)w_r0[k_xo] * 3u +
                              (uint32_t)w_r1[k_x] * 3u + (uint32_t)w_r1[k_xo] + 8u) >> 4;
            uint32_t raw = ((uint32_t)c_row[bx] * (uint32_t)k_core +
                            w_val * (uint32_t)k_wide + 128u) >> 8;
            uint32_t fused = fx_hdf_softknee_q8(sk_l1, raw);
            c_row[bx] = (uint16_t)((fused > 65280u) ? 65280u : fused);
        }
    }
}

static __attribute__((noinline)) void fx_apply_hdf_iir_and_blend(
    uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t stride,
    uint32_t cell_shift, uint32_t hdf_tier,
    int32_t k_core, int32_t k_wide, int32_t hdf_alpha,
    int use_grain, int is_hp5, int32_t grain_amp, uint32_t seed,
    ZfHdfScratch *sc, int skip_pass1, int skip_pass2_inv)
{
    uint32_t cell_size = 1u << cell_shift;
    uint32_t cell_mask = cell_size - 1u;
    uint32_t half      = cell_size >> 1;
    uint32_t y_step    = (cell_shift == 3u) ? 2u : 4u;
    uint32_t v_shift   = cell_shift + 4u;
    uint32_t v_round   = 1u << (v_shift - 1u);
    uint32_t gw  = (w + cell_size - 1u) >> cell_shift;
    uint32_t gh  = (h + cell_size - 1u) >> cell_shift;
    uint32_t wgw = (gw + 1u) >> 1;
    uint32_t wgh = (gh + 1u) >> 1;
    uint16_t *core;
    uint16_t *wide;
    uint16_t *row_q4;
    int8_t   *tile_l1;
    uint32_t y, bx;

    if (!sc || gw == 0u || gw > FX_HDF_MAX_GW || gh == 0u || gh > FX_HDF_MAX_GH ||
        wgw == 0u || wgw > FX_HDF_MAX_WGW || wgh == 0u || wgh > FX_HDF_MAX_WGH ||
        (uint64_t)gw * (uint64_t)gh > (uint64_t)FX_HDF_CORE_U16S) {
        return;
    }

    core    = sc->core;
    wide    = sc->wide;
    row_q4  = sc->row_bloom_q4;
    tile_l1 = sc->tile_l1;
    if (use_grain) fx_stage_grain_tile_l1(tile_l1);

    if (!skip_pass1) {
        if ((skip_pass2_inv & 4) == 0) {
            for (y = 0u; y < h; y += y_step) {
                fx_dcache_inv_nodsb(y_buf + (uint64_t)y * (uint64_t)stride, w);
            }
            fx_dsb_sy();
        }
        fx_build_hdf_energy_grid(y_buf, w, h, stride, gw, gh, cell_shift, core);
    }

    fx_run_hdf_dual_iir_l1(core, wide, row_q4, gw, gh, hdf_tier, k_core, k_wide);

    if ((skip_pass2_inv & 1) == 0) {
        /* Single bulk invalidation of unsampled rows + ONE dsb sy (eliminates 170+ SMP barriers!) */
        for (y = 0u; y < h; ++y) {
            if ((y & (y_step - 1u)) != 0u) {
                fx_dcache_inv_nodsb(y_buf + (uint64_t)y * (uint64_t)stride, w);
            }
        }
        fx_dsb_sy();
    }

#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint16_t k_wx8_16[8]    = { 0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u};
    static const uint16_t k_iwx8_16[8]   = { 8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u};
    static const uint16_t k_wx_lo16[8]   = { 0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u};
    static const uint16_t k_iwx_lo16[8]  = {16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u};
    static const uint16_t k_wx_hi16[8]   = { 8u,  9u, 10u, 11u, 12u, 13u, 14u, 15u};
    static const uint16_t k_iwx_hi16[8]  = { 8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u};
    const uint16x8_t v_wx8_16   = vld1q_u16(k_wx8_16);
    const uint16x8_t v_iwx8_16  = vld1q_u16(k_iwx8_16);
    const uint16x8_t v_wx_lo16  = vld1q_u16(k_wx_lo16);
    const uint16x8_t v_iwx_lo16 = vld1q_u16(k_iwx_lo16);
    const uint16x8_t v_wx_hi16  = vld1q_u16(k_wx_hi16);
    const uint16x8_t v_iwx_hi16 = vld1q_u16(k_iwx_hi16);
    const uint16x8_t v_max_q4   = vdupq_n_u16(4080u);
    const uint8x8_t  v_alpha_u8 = vdup_n_u8((uint8_t)hdf_alpha);
    const uint8x8_t  v_amp      = vdup_n_u8((uint8_t)grain_amp);
#endif

    /* Pass 2: Exact 0.0 px center-aligned Q4 bilinear screen-blend + optional grain */
    for (y = 0u; y < h; ++y) {
        uint8_t *row = y_buf + (uint64_t)y * (uint64_t)stride;
        uint32_t by0, by1, wy, iwy;
        const uint16_t *c0, *c1;
        uint32_t fine_off, clump_off;
        uint32_t row_nz = 0u;
        uint32_t x = 0u;
        uint32_t x_end0 = (w < half) ? w : half;

        if (y < half) {
            by0 = 0u; by1 = 0u; wy = 0u; iwy = cell_size;
        } else {
            uint32_t yp = y - half;
            by0 = yp >> cell_shift;
            if (by0 >= gh - 1u) {
                by0 = gh - 1u; by1 = gh - 1u; wy = 0u; iwy = cell_size;
            } else {
                by1 = by0 + 1u;
                wy  = yp & cell_mask;
                iwy = cell_size - wy;
            }
        }
        c0 = core + by0 * gw;
        c1 = core + by1 * gw;
        bx = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
        {
            uint16x8_t v_or = vdupq_n_u16(0u);
            if (cell_shift == 4u) {
                for (; bx + 8u <= gw; bx += 8u) {
                    uint16x8_t a = vld1q_u16(c0 + bx), b = vld1q_u16(c1 + bx);
                    uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(a), (uint16_t)iwy),
                                                vget_low_u16(b), (uint16_t)wy);
                    uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(a, (uint16_t)iwy),
                                                     b, (uint16_t)wy);
                    uint16x8_t q4c = vminq_u16(vrshrn_high_n_u32(vrshrn_n_u32(lo, 8), hi, 8), v_max_q4);
                    v_or = vorrq_u16(v_or, q4c);
                    vst1q_u16(row_q4 + bx, q4c);
                }
            } else if (cell_shift == 3u) {
                for (; bx + 8u <= gw; bx += 8u) {
                    uint16x8_t a = vld1q_u16(c0 + bx), b = vld1q_u16(c1 + bx);
                    uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(a), (uint16_t)iwy),
                                                vget_low_u16(b), (uint16_t)wy);
                    uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(a, (uint16_t)iwy),
                                                     b, (uint16_t)wy);
                    uint16x8_t q4c = vminq_u16(vrshrn_high_n_u32(vrshrn_n_u32(lo, 7), hi, 7), v_max_q4);
                    v_or = vorrq_u16(v_or, q4c);
                    vst1q_u16(row_q4 + bx, q4c);
                }
            } else if (cell_shift == 5u) {
                for (; bx + 8u <= gw; bx += 8u) {
                    uint16x8_t a = vld1q_u16(c0 + bx), b = vld1q_u16(c1 + bx);
                    uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(a), (uint16_t)iwy),
                                                vget_low_u16(b), (uint16_t)wy);
                    uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(a, (uint16_t)iwy),
                                                     b, (uint16_t)wy);
                    uint16x8_t q4c = vminq_u16(vrshrn_high_n_u32(vrshrn_n_u32(lo, 9), hi, 9), v_max_q4);
                    v_or = vorrq_u16(v_or, q4c);
                    vst1q_u16(row_q4 + bx, q4c);
                }
            }
            row_nz = (uint32_t)vmaxvq_u16(v_or);
        }
#endif
        for (; bx < gw; ++bx) {
            uint32_t v = ((uint32_t)c0[bx] * iwy + (uint32_t)c1[bx] * wy + v_round) >> v_shift;
            row_q4[bx] = (uint16_t)((v > 4080u) ? 4080u : v);
            row_nz |= (uint32_t)row_q4[bx];
        }
        row_q4[gw] = row_q4[gw - 1u];

        /* P-04: Bit-exact whole-row zero-halo skip (row_q4[bx] <= 7 -> vrshrn/round == 0 for every px!) */
        if (row_nz < 8u && !use_grain) {
            if ((skip_pass2_inv & 10) == 0) fx_dcache_clean_inv_nodsb(row, w);
            continue;
        }
        if (y + 1u < h) {
            __builtin_prefetch(row + stride, 1, 0);
        }

        fine_off  = use_grain ? fx_row_hash_off(y, seed) : 0u;
        clump_off = use_grain ? fx_row_hash_off(y >> 1, seed ^ 0xa5a55a5au) : 0u;

        /* Prologue [0 .. min(half, w) - 1]: clamp to cell 0 center */
        {
            int32_t bl0 = (int32_t)(((uint32_t)row_q4[0] + 8u) >> 4);
            if (bl0 != 0 || use_grain) {
                for (; x < x_end0; ++x) {
                    int32_t p = (int32_t)row[x];
                    int32_t t = ((255 - p) * bl0 + 128) >> 8;
                    int32_t add = (t * hdf_alpha + 128) >> 8;
                    int32_t out_y = p + add;
                    if (use_grain) {
                        int32_t cy = (out_y < 0) ? 0 : ((out_y > 255) ? 255 : out_y);
                        int32_t env = (cy * (255 - cy)) >> 8;
                        int32_t fine = (int32_t)tile_l1[(x + fine_off) & 511u];
                        int32_t clump = (int32_t)tile_l1[((x >> 1) + clump_off) & 511u];
                        int32_t n = is_hp5 ? ((clump * 3 + fine + 2) >> 2) : ((clump + fine + 1) >> 1);
                        int32_t sc_g = (env * grain_amp) >> 4;
                        out_y += (n * sc_g) >> 9;
                    }
                    row[x] = fx_clamp_u8(out_y);
                }
            } else {
                x = x_end0;
            }
        }

#if defined(__aarch64__) && defined(__ARM_NEON)
        if (x == half) {
            bx = 0u;
            if (cell_shift == 3u) {
                while (x + 16u <= w && bx + 2u < gw) {
                    if (((row_q4[bx] | row_q4[bx + 1u] | row_q4[bx + 2u]) >= 8u) || use_grain) {
                        uint8x16_t p = fx_hdf_lv16_q4_neon(vld1q_u8(row + x), row_q4 + bx,
                                                           v_wx8_16, v_iwx8_16, v_alpha_u8);
                        if (use_grain) p = fx_grain16_neon(tile_l1, p, x, fine_off, clump_off, is_hp5, v_amp);
                        vst1q_u8(row + x, p);
                    }
                    x += 16u;
                    bx += 2u;
                }
                if (x + 8u <= w && bx + 1u < gw) {
                    if (((row_q4[bx] | row_q4[bx + 1u]) >= 8u) || use_grain) {
                        fx_hdf_span8_q4_neon(tile_l1, row + x, x, row_q4[bx], row_q4[bx + 1u],
                                             v_wx8_16, v_iwx8_16, v_alpha_u8,
                                             use_grain, is_hp5, v_amp, fine_off, clump_off);
                    }
                    x += 8u;
                }
            } else if (cell_shift == 4u) {
                while (x + 16u <= w && bx + 1u < gw) {
                    uint16_t b0 = row_q4[bx], b1 = row_q4[bx + 1u];
                    if ((b0 | b1) >= 8u || use_grain) {
                        fx_hdf_span16_q4_neon(tile_l1, row + x, x, b0, b1,
                                              v_wx_lo16, v_iwx_lo16, v_wx_hi16, v_iwx_hi16,
                                              v_alpha_u8, use_grain, is_hp5, v_amp, fine_off, clump_off);
                    }
                    x += 16u;
                    ++bx;
                }
            } else if (cell_shift == 5u) {
                while (x + 32u <= w && bx + 1u < gw) {
                    uint16_t b0 = row_q4[bx];
                    uint16_t b1 = row_q4[bx + 1u];
                    if ((b0 | b1) >= 8u || use_grain) {
                        uint16_t bm = (uint16_t)(((uint32_t)b0 + (uint32_t)b1 + 1u) >> 1);
                        fx_hdf_span16_q4_neon(tile_l1, row + x, x, b0, bm,
                                              v_wx_lo16, v_iwx_lo16, v_wx_hi16, v_iwx_hi16,
                                              v_alpha_u8, use_grain, is_hp5, v_amp, fine_off, clump_off);
                        fx_hdf_span16_q4_neon(tile_l1, row + x + 16u, x + 16u, bm, b1,
                                              v_wx_lo16, v_iwx_lo16, v_wx_hi16, v_iwx_hi16,
                                              v_alpha_u8, use_grain, is_hp5, v_amp, fine_off, clump_off);
                    }
                    x += 32u;
                    ++bx;
                }
            }
        }
#endif

        /* Epilogue tail (exact centered X lookup) */
        for (; x < w; ++x) {
            uint32_t xp = x - half;
            uint32_t bx0 = xp >> cell_shift;
            int32_t bl;
            if (bx0 >= gw - 1u) {
                bl = (int32_t)(((uint32_t)row_q4[gw - 1u] + 8u) >> 4);
            } else {
                uint32_t wx = xp & cell_mask, iwx = cell_size - wx;
                uint32_t q4v = ((uint32_t)row_q4[bx0] * iwx +
                                (uint32_t)row_q4[bx0 + 1u] * wx +
                                (cell_size << 3)) >> (cell_shift + 4u);
                bl = (int32_t)((q4v > 255u) ? 255u : q4v);
            }
            if (bl == 0 && !use_grain) continue;
            {
                int32_t p = (int32_t)row[x];
                int32_t t = ((255 - p) * bl + 128) >> 8;
                int32_t add = (t * hdf_alpha + 128) >> 8;
                int32_t out_y = p + add;
                if (use_grain) {
                    int32_t cy = (out_y < 0) ? 0 : ((out_y > 255) ? 255 : out_y);
                    int32_t env = (cy * (255 - cy)) >> 8;
                    int32_t fine = (int32_t)tile_l1[(x + fine_off) & 511u];
                    int32_t clump = (int32_t)tile_l1[((x >> 1) + clump_off) & 511u];
                    int32_t n = is_hp5 ? ((clump * 3 + fine + 2) >> 2) : ((clump + fine + 1) >> 1);
                    int32_t sc_g = (env * grain_amp) >> 4;
                    out_y += (n * sc_g) >> 9;
                }
                row[x] = fx_clamp_u8(out_y);
            }
        }
        if ((skip_pass2_inv & 2) == 0) fx_dcache_clean_inv_nodsb(row, w);
    }
    if ((skip_pass2_inv & 2) == 0) fx_dsb_sy();
}

static inline uint8_t fx_lv3d_add_sat_u8(uint8_t y, int8_t dy)
{
    int32_t v = (int32_t)y + (int32_t)dy;
    if (v < 0) return 0u;
    if (v > 255) return 255u;
    return (uint8_t)v;
}

static inline uint32_t fx_hdf_energy_scalar(uint8_t p)
{
    if (p <= FX_HDF_THRESH) return 0u;
    {
        uint32_t d = (uint32_t)p - FX_HDF_THRESH;
        uint32_t e = (d * d) >> 4;
        return (e > 255u) ? 255u : e;
    }
}

/* Pre-build L1D-resident 17^3 Q4 axis lookup tables (3 KiB in sc->wide[9216..10751]):
 *   ax_y[v] = (y0 * 289) << 8 | fy
 *   ax_u[v] = (u0 *  17) << 8 | fu
 *   ax_v[v] = (v0 *   1) << 8 | fv
 * Since fy + fu + fv <= 48 < 256, ((ay + au + av) >> 8) == (y0 * 17 + u0) * 17 + v0 bit-for-bit,
 * eliminating 27 ALU instructions from every single tetrahedral interpolation! */
static __attribute__((noinline)) void fx_lv3d_init_axis_l1(uint32_t *ax)
{
    uint32_t *ax_u = ax + 256u;
    uint32_t *ax_v = ax + 512u;
    uint32_t v;
    for (v = 0u; v < 256u; ++v) {
        uint32_t q4  = (v * 257u + 64u) >> 8u;
        uint32_t m   = q4 >> 8u;
        uint32_t idx = (q4 >> 4u) - m;
        uint32_t f   = (q4 & 15u) + (m << 4u);
        ax[v]   = ((idx * 289u) << 8u) | f;
        ax_u[v] = ((idx * 17u)  << 8u) | f;
        ax_v[v] = (idx          << 8u) | f;
    }
}

/* Force-inlined branchless-clamp pure-integer Q4 SWAR tetrahedral interpolation over full-range [0..255]
 * 17^3 { (uint8_t)(dy + 128), cb', cr', 0 } table using L1D pre-baked axis tables.
 * Returns packed (dy_u8 | (cb << 8) | (cr << 16)) in a single scalar register. */
static inline __attribute__((always_inline)) uint32_t fx_lv3d_eval_tetra_packed(
    const uint8_t table[ZF_LV3D_ENTRIES][4],
    const uint32_t *ax,
    uint32_t y_avg, uint32_t cb, uint32_t cr)
{
    uint32_t ay = ax[y_avg], au = ax[256u + cb], av = ax[512u + cr];
    const uint32_t SY = 289u, SU = 17u, SV = 1u;
    const uint32_t *t32 = (const uint32_t *)(const void *)table;
    uint32_t base = (ay + au + av) >> 8u;
    uint32_t p0, p1, pa, pb, w0, wa, wb, w1, ac, b, dy_u8;

    uint32_t f0 = ay & 0xffu, s0 = SY;
    uint32_t f1 = au & 0xffu, s1 = SU;
    uint32_t f2 = av & 0xffu, s2 = SV;
    uint32_t swap, tf, ts;

    p0 = t32[base];
    p1 = t32[base + SY + SU + SV];

    /* Branchless 3-comparator sorting network (f0 >= f1 >= f2) */
    swap = (f0 < f1);
    tf = swap ? f1 : f0; f1 = swap ? f0 : f1; f0 = tf;
    ts = swap ? s1 : s0; s1 = swap ? s0 : s1; s0 = ts;

    swap = (f1 < f2);
    tf = swap ? f2 : f1; f2 = swap ? f1 : f2; f1 = tf;
    ts = swap ? s2 : s1; s2 = swap ? s1 : s2; s1 = ts;

    swap = (f0 < f1);
    tf = swap ? f1 : f0; f1 = swap ? f0 : f1; f0 = tf;
    ts = swap ? s1 : s0; s1 = swap ? s0 : s1; s0 = ts;

    pa = t32[base + s0];
    pb = t32[base + s0 + s1];
    w0 = 16u - f0; wa = f0 - f1; wb = f1 - f2; w1 = f2;
    ac = (p0 & 0x00FF00FFu) * w0 + (pa & 0x00FF00FFu) * wa +
         (pb & 0x00FF00FFu) * wb + (p1 & 0x00FF00FFu) * w1 + 0x00080008u;
    b  = ((p0 >> 8u) & 0xFFu) * w0 + ((pa >> 8u) & 0xFFu) * wa +
         ((pb >> 8u) & 0xFFu) * wb + ((p1 >> 8u) & 0xFFu) * w1 + 8u;
    dy_u8 = (ac >> 4u) & 0xFFu;
    if (dy_u8 == 0u) dy_u8 = 1u;
    return dy_u8 | (((b >> 4u) & 0xFFu) << 8u) | (((ac >> 20u) & 0xFFu) << 16u);
}

/* V8.8.2: 4x4 Bayer matrix (0..15) + precomputed LE row constants for D2 dither
 * (zero prologue loops & minimal GPR pressure). Matches FX_HDF_DITH2(r, x) for x = 0..3:
 * k_hdf_bayer4[(r + 2) & 3][(x + 1) & 3] * 16 + 8. */
static const uint8_t k_hdf_bayer4[4][4] = {
    { 0u,  8u,  2u, 10u},
    {12u,  4u, 14u,  6u},
    { 3u, 11u,  1u,  9u},
    {15u,  7u, 13u,  5u},
};
static const uint32_t k_hdf_bayer_d2[4] = {
    0x389818b8u, /* r=0 -> row 2 col+1: 184,  24, 152,  56 */
    0xf858d878u, /* r=1 -> row 3 col+1: 120, 216,  88, 248 */
    0x08a82888u, /* r=2 -> row 0 col+1: 136,  40, 168,   8 */
    0xc868e848u, /* r=3 -> row 1 col+1:  72, 232, 104, 200 */
};
#define FX_HDF_DITH2(r, x) ((uint32_t)k_hdf_bayer4[((r) + 2u) & 3u][((x) + 1u) & 3u] * 16u + 8u)

#if defined(__aarch64__) && defined(__ARM_NEON)
/* Aligned 16-pixel centered Q4 HDF screen-blend directly in NEON registers using left/right-padded
 * alpha-premultiplied q4_pad[0..gw+1]. Eliminates per-pixel alpha multiply & register pressure! */
static inline __attribute__((always_inline)) uint8x16_t fx_hdf_reg16_q4_neon(
    uint8x16_t p16, const uint16_t *q4_pad_bx,
    uint16x8_t v_wx_hi16, uint16x8_t v_iwx_hi16,
    uint16x8_t v_wx_lo16, uint16x8_t v_iwx_lo16)
{
    uint16x8_t bL = vdupq_n_u16(q4_pad_bx[0]);
    uint16x8_t bM = vdupq_n_u16(q4_pad_bx[1]);
    uint16x8_t bR = vdupq_n_u16(q4_pad_bx[2]);
    uint16x8_t bl_lo16 = vmlaq_u16(vmulq_u16(bL, v_iwx_hi16), bM, v_wx_hi16);
    uint16x8_t bl_hi16 = vmlaq_u16(vmulq_u16(bM, v_iwx_lo16), bR, v_wx_lo16);
    uint8x8_t bl_lo = vrshrn_n_u16(bl_lo16, 8);
    uint8x8_t bl_hi = vrshrn_n_u16(bl_hi16, 8);
    uint8x8_t p_lo = vget_low_u8(p16);
    uint8x8_t p_hi = vget_high_u8(p16);
    uint8x8_t a_lo = vrshrn_n_u16(vmull_u8(vmvn_u8(p_lo), bl_lo), 8);
    uint8x8_t a_hi = vrshrn_n_u16(vmull_u8(vmvn_u8(p_hi), bl_hi), 8);
    return vcombine_u8(vqadd_u8(p_lo, a_lo), vqadd_u8(p_hi, a_hi));
}
#endif

static inline int fx_lv3d_build_dy1d_64(const uint8_t *y1d, int8_t dy64[64])
{
    uint32_t i;
    for (i = 0u; i < 64u; ++i) {
        uint32_t b = i << 2;
        int32_t s = ((int32_t)y1d[b]      - (int32_t)b)
                  + ((int32_t)y1d[b + 1u] - (int32_t)(b + 1u))
                  + ((int32_t)y1d[b + 2u] - (int32_t)(b + 2u))
                  + ((int32_t)y1d[b + 3u] - (int32_t)(b + 3u));
        int32_t d = (s >= 0) ? ((s + 2) >> 2) : -(((-s) + 2) >> 2);
        if (d < -120 || d > 120) return 0;
        dy64[i] = (int8_t)d;
    }
    return 1;
}

static __attribute__((noinline)) void fx_lv3d_y_pair_l1(
    const uint8_t *s_yr0, uint8_t *d_yr0, uint32_t ystride, uint32_t w,
    const uint8_t *y1d, const int8_t *dy64, const int8_t *dy_buf)
{
    const uint8_t *s_yr1 = s_yr0 + ystride;
    uint8_t *d_yr1 = d_yr0 + ystride;
    uint32_t x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    if (dy64) {
        const int8x16x4_t t64 = vld1q_s8_x4(dy64);
        for (; x + 16u <= w; x += 16u) {
            uint8x16_t a   = vld1q_u8(s_yr0 + x);
            uint8x16_t b   = vld1q_u8(s_yr1 + x);
            int8x16_t  da  = vqtbl4q_s8(t64, vshrq_n_u8(a, 2));
            int8x16_t  db  = vqtbl4q_s8(t64, vshrq_n_u8(b, 2));
            int8x8_t   d8  = vld1_s8(dy_buf + (x >> 1));
            int8x16_t  d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
            uint8x16_t ra  = vsqaddq_u8(vsqaddq_u8(a, da), d16);
            uint8x16_t rb  = vsqaddq_u8(vsqaddq_u8(b, db), d16);
            vst1q_u8(d_yr0 + x, ra);
            vst1q_u8(d_yr1 + x, rb);
        }
    }
#else
    if (dy64) {
        for (; x + 16u <= w; x += 16u) {
            uint32_t k;
            for (k = 0u; k < 16u; ++k) {
                uint32_t ox = x + k;
                int8_t d = dy_buf[ox >> 1];
                uint8_t a0 = s_yr0[ox], a1 = s_yr1[ox];
                d_yr0[ox] = fx_lv3d_add_sat_u8(fx_lv3d_add_sat_u8(a0, dy64[a0 >> 2]), d);
                d_yr1[ox] = fx_lv3d_add_sat_u8(fx_lv3d_add_sat_u8(a1, dy64[a1 >> 2]), d);
            }
        }
    }
#endif
    for (; x + 1u < w; x += 2u) {
        int8_t d = dy_buf[x >> 1];
        d_yr0[x]      = fx_lv3d_add_sat_u8(y1d[s_yr0[x]], d);
        d_yr0[x + 1u] = fx_lv3d_add_sat_u8(y1d[s_yr0[x + 1u]], d);
        d_yr1[x]      = fx_lv3d_add_sat_u8(y1d[s_yr1[x]], d);
        d_yr1[x + 1u] = fx_lv3d_add_sat_u8(y1d[s_yr1[x + 1u]], d);
    }
    if (x < w) {
        int8_t d = (x > 0u) ? dy_buf[(x - 1u) >> 1] : 0;
        d_yr0[x] = fx_lv3d_add_sat_u8(y1d[s_yr0[x]], d);
        d_yr1[x] = fx_lv3d_add_sat_u8(y1d[s_yr1[x]], d);
    }
}

static __attribute__((noinline)) void fx_lv3d_y_row_l1(
    const uint8_t *s_yr, uint8_t *d_yr, uint32_t w,
    const uint8_t *y1d, const int8_t *dy_buf)
{
    uint32_t x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t c64  = vdupq_n_u8(64u);

    for (; x + 16u <= w; x += 16u) {
        uint8x16_t a  = vld1q_u8(s_yr + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b1, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b2, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b3, a);

        int8x8_t  d8  = vld1_s8(dy_buf + (x >> 1));
        int8x16_t d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
        ra = vsqaddq_u8(ra, d16);

        vst1q_u8(d_yr + x, ra);
    }
#endif
    for (; x + 1u < w; x += 2u) {
        int8_t d = dy_buf[x >> 1];
        d_yr[x]      = fx_lv3d_add_sat_u8(y1d[s_yr[x]], d);
        d_yr[x + 1u] = fx_lv3d_add_sat_u8(y1d[s_yr[x + 1u]], d);
    }
    if (x < w) {
        int8_t d = (x > 0u) ? dy_buf[(x - 1u) >> 1] : 0;
        d_yr[x] = fx_lv3d_add_sat_u8(y1d[s_yr[x]], d);
    }
}

/* Deterministic uniform 8x2 C0-linear (3:1, 2:2, 1:3, 0:4) 17^3 tetrahedral evaluator for
 * fused LV3D + HDF: cuts 3D gathers by 2.0x across ALL scenes while keeping full 1x1 y1d[Y] + HDF
 * (PSNR_Y = 55.3 dB, 0 lossy threshold plateaus, 0 temporal shot-noise shimmer, 0 GPR spills!). */
static __attribute__((noinline)) void fx_lv3d_chroma_row_8x2(
    const uint8_t *yr, const uint8_t *uvr_in, uint8_t *uvr_out, uint32_t w,
    const uint8_t table[ZF_LV3D_ENTRIES][4],
    const uint32_t *ax,
    int8_t *dy_buf)
{
    uint32_t y0, cb0, cr0, prev_key, prev_p, x, ax0;

    if (w < 2u) return;
    y0       = ((uint32_t)yr[0] + (uint32_t)yr[1] + 1u) >> 1u;
    cb0      = uvr_in[0];
    cr0      = uvr_in[1];
    prev_key = y0 | (cb0 << 8u) | (cr0 << 16u);
    prev_p   = fx_lv3d_eval_tetra_packed(table, ax, y0, cb0, cr0);

    dy_buf[0] = (int8_t)((int32_t)(prev_p & 0xffu) - 128);
    if (uvr_out) {
        uvr_out[0] = (uint8_t)((prev_p >> 8u) & 0xffu);
        uvr_out[1] = (uint8_t)((prev_p >> 16u) & 0xffu);
    }

    for (x = 8u; x + 1u < w; x += 8u) {
        uint32_t y_in  = ((uint32_t)yr[x] + (uint32_t)yr[x + 1u] + 1u) >> 1u;
        uint32_t cb_in = uvr_in[x];
        uint32_t cr_in = uvr_in[x + 1u];
        uint32_t key   = y_in | (cb_in << 8u) | (cr_in << 16u);
        uint32_t pc    = prev_p;
        int8_t *dy_dst = dy_buf + (x >> 1u);

        if (key != prev_key) {
            pc = fx_lv3d_eval_tetra_packed(table, ax, y_in, cb_in, cr_in);
            prev_key = key;
        }
        {
            int32_t p_dy  = (int32_t)(prev_p & 0xffu) - 128;
            uint32_t p_cb = (prev_p >> 8u) & 0xffu;
            uint32_t p_cr = (prev_p >> 16u) & 0xffu;
            int32_t c_dy  = (int32_t)(pc & 0xffu) - 128;
            uint32_t c_cb = (pc >> 8u) & 0xffu;
            uint32_t c_cr = (pc >> 16u) & 0xffu;

            dy_dst[-3] = (int8_t)((3 * p_dy + c_dy + 2) >> 2);
            dy_dst[-2] = (int8_t)((p_dy + c_dy + 1) >> 1);
            dy_dst[-1] = (int8_t)((p_dy + 3 * c_dy + 2) >> 2);
            dy_dst[0]  = (int8_t)c_dy;
            if (uvr_out) {
                uint8_t *uv_dst = uvr_out + x;
                uv_dst[-6] = (uint8_t)((3u * p_cb + c_cb + 2u) >> 2u);
                uv_dst[-5] = (uint8_t)((3u * p_cr + c_cr + 2u) >> 2u);
                uv_dst[-4] = (uint8_t)((p_cb + c_cb + 1u) >> 1u);
                uv_dst[-3] = (uint8_t)((p_cr + c_cr + 1u) >> 1u);
                uv_dst[-2] = (uint8_t)((p_cb + 3u * c_cb + 2u) >> 2u);
                uv_dst[-1] = (uint8_t)((p_cr + 3u * c_cr + 2u) >> 2u);
                uv_dst[0]  = (uint8_t)c_cb;
                uv_dst[1]  = (uint8_t)c_cr;
            }
        }
        prev_p = pc;
    }

    ax0 = x - 8u;
    if (ax0 + 3u < w) {
        uint32_t ax1   = (w - 2u) & ~1u;
        uint32_t y_in  = ((uint32_t)yr[ax1] + (uint32_t)yr[ax1 + 1u] + 1u) >> 1u;
        uint32_t cb_in = uvr_in[ax1];
        uint32_t cr_in = uvr_in[ax1 + 1u];
        uint32_t key   = y_in | (cb_in << 8u) | (cr_in << 16u);
        uint32_t pc    = (key != prev_key) ? fx_lv3d_eval_tetra_packed(table, ax, y_in, cb_in, cr_in) : prev_p;
        uint32_t span  = ax1 - ax0;
        int32_t prev_dy  = (int32_t)(prev_p & 0xffu) - 128;
        uint32_t prev_cb = (prev_p >> 8u) & 0xffu;
        uint32_t prev_cr = (prev_p >> 16u) & 0xffu;
        int32_t cur_dy   = (int32_t)(pc & 0xffu) - 128;
        uint32_t cur_cb  = (pc >> 8u) & 0xffu;
        uint32_t cur_cr  = (pc >> 16u) & 0xffu;

        if (span == 6u) {
            dy_buf[(ax0 >> 1u) + 1u] = (int8_t)((2 * prev_dy + cur_dy + 1) / 3);
            dy_buf[(ax0 >> 1u) + 2u] = (int8_t)((prev_dy + 2 * cur_dy + 1) / 3);
            if (uvr_out) {
                uvr_out[ax0 + 2u] = (uint8_t)((2u * prev_cb + cur_cb + 1u) / 3u);
                uvr_out[ax0 + 3u] = (uint8_t)((2u * prev_cr + cur_cr + 1u) / 3u);
                uvr_out[ax0 + 4u] = (uint8_t)((prev_cb + 2u * cur_cb + 1u) / 3u);
                uvr_out[ax0 + 5u] = (uint8_t)((prev_cr + 2u * cur_cr + 1u) / 3u);
            }
        } else if (span == 4u) {
            dy_buf[(ax0 >> 1u) + 1u] = (int8_t)((prev_dy + cur_dy + 1) >> 1);
            if (uvr_out) {
                uvr_out[ax0 + 2u] = (uint8_t)((prev_cb + cur_cb + 1u) >> 1u);
                uvr_out[ax0 + 3u] = (uint8_t)((prev_cr + cur_cr + 1u) >> 1u);
            }
        }
        dy_buf[ax1 >> 1u] = (int8_t)cur_dy;
        if (uvr_out) {
            uvr_out[ax1]      = (uint8_t)cur_cb;
            uvr_out[ax1 + 1u] = (uint8_t)cur_cr;
        }
    }
}

/* Vertical 8x4 NV12 midpoint interpolator: computes intermediate UV row & dy row
 * via exact rounding halve-add (vrhaddq_u8 / vrhaddq_s8) with zero Q-reg spills. */
static __attribute__((noinline)) void fx_lv3d_interp_uv_dy_l1(
    const uint8_t *uv0, const uint8_t *uv2, uint8_t *uv1,
    const int8_t *dy0, const int8_t *dy2, int8_t *dy1, uint32_t w)
{
    uint32_t x = 0u, n_dy = (w + 1u) >> 1, i = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    for (; x + 32u <= w; x += 32u) {
        uint8x16_t a0 = vld1q_u8(uv0 + x);
        uint8x16_t b0 = vld1q_u8(uv2 + x);
        uint8x16_t a1 = vld1q_u8(uv0 + x + 16u);
        uint8x16_t b1 = vld1q_u8(uv2 + x + 16u);
        vst1q_u8(uv1 + x,       vrhaddq_u8(a0, b0));
        vst1q_u8(uv1 + x + 16u, vrhaddq_u8(a1, b1));
    }
    for (; x + 16u <= w; x += 16u) {
        uint8x16_t a0 = vld1q_u8(uv0 + x);
        uint8x16_t b0 = vld1q_u8(uv2 + x);
        vst1q_u8(uv1 + x, vrhaddq_u8(a0, b0));
    }
#endif
    for (; x < w; ++x) {
        uv1[x] = (uint8_t)(((uint32_t)uv0[x] + (uint32_t)uv2[x] + 1u) >> 1);
    }
#if defined(__aarch64__) && defined(__ARM_NEON)
    for (; i + 32u <= n_dy; i += 32u) {
        int8x16_t a0 = vld1q_s8(dy0 + i);
        int8x16_t b0 = vld1q_s8(dy2 + i);
        int8x16_t a1 = vld1q_s8(dy0 + i + 16u);
        int8x16_t b1 = vld1q_s8(dy2 + i + 16u);
        vst1q_s8(dy1 + i,       vrhaddq_s8(a0, b0));
        vst1q_s8(dy1 + i + 16u, vrhaddq_s8(a1, b1));
    }
    for (; i + 16u <= n_dy; i += 16u) {
        int8x16_t a0 = vld1q_s8(dy0 + i);
        int8x16_t b0 = vld1q_s8(dy2 + i);
        vst1q_s8(dy1 + i, vrhaddq_s8(a0, b0));
    }
#endif
    for (; i < n_dy; ++i) {
        dy1[i] = (int8_t)(((int32_t)dy0[i] + (int32_t)dy2[i] + 1) >> 1);
    }
}

static inline int fx_lv3d_can_dc_zva_64(void)
{
    uint64_t dczid;
    __asm__ volatile("mrs %0, dczid_el0" : "=r"(dczid));
    return (((dczid & 0x10ull) == 0ull) && ((dczid & 0xfull) == 4ull)) ? 1 : 0;
}

static __attribute__((noinline)) void fx_lv3d_init_axis33_l1(uint32_t *ax)
{
    uint32_t *ax_u = ax + 256u;
    uint32_t *ax_v = ax + 512u;
    uint32_t v;
    for (v = 0u; v < 256u; ++v) {
        uint32_t q4  = (v * 512u + 127u) / 255u;
        uint32_t m   = q4 >> 9u;
        uint32_t idx = (q4 >> 4u) - m;
        uint32_t f   = (q4 & 15u) + (m << 4u);
        ax[v]   = ((idx * 1089u) << 8u) | f;
        ax_u[v] = ((idx * 33u)   << 8u) | f;
        ax_v[v] = (idx           << 8u) | f;
    }
}

static inline __attribute__((always_inline)) uint32_t fx_lv3d_eval_tetra_grid_packed(
    const uint8_t (*table)[4],
    const uint32_t *ax,
    uint32_t sy, uint32_t su,
    uint32_t y_avg, uint32_t cb, uint32_t cr)
{
    uint32_t ay = ax[y_avg], au = ax[256u + cb], av = ax[512u + cr];
    const uint32_t *t32 = (const uint32_t *)(const void *)table;
    uint32_t base = (ay + au + av) >> 8u;
    uint32_t p0, p1, pa, pb, w0, wa, wb, w1, ac, b, dy_u8;
    uint32_t f0 = ay & 0xffu, s0 = sy;
    uint32_t f1 = au & 0xffu, s1 = su;
    uint32_t f2 = av & 0xffu, s2 = 1u;
    uint32_t swap, tf, ts;

    p0 = t32[base];
    p1 = t32[base + sy + su + 1u];

    swap = (f0 < f1);
    tf = swap ? f1 : f0; f1 = swap ? f0 : f1; f0 = tf;
    ts = swap ? s1 : s0; s1 = swap ? s0 : s1; s0 = ts;

    swap = (f1 < f2);
    tf = swap ? f2 : f1; f2 = swap ? f1 : f2; f1 = tf;
    ts = swap ? s2 : s1; s2 = swap ? s1 : s2; s1 = ts;

    swap = (f0 < f1);
    tf = swap ? f1 : f0; f1 = swap ? f0 : f1; f0 = tf;
    ts = swap ? s1 : s0; s1 = swap ? s0 : s1; s0 = ts;

    pa = t32[base + s0];
    pb = t32[base + s0 + s1];
    w0 = 16u - f0; wa = f0 - f1; wb = f1 - f2; w1 = f2;
    ac = (p0 & 0x00FF00FFu) * w0 + (pa & 0x00FF00FFu) * wa +
         (pb & 0x00FF00FFu) * wb + (p1 & 0x00FF00FFu) * w1 + 0x00080008u;
    b  = ((p0 >> 8u) & 0xFFu) * w0 + ((pa >> 8u) & 0xFFu) * wa +
         ((pb >> 8u) & 0xFFu) * wb + ((p1 >> 8u) & 0xFFu) * w1 + 8u;
    dy_u8 = (ac >> 4u) & 0xFFu;
    if (dy_u8 == 0u) dy_u8 = 1u;
    return dy_u8 | (((b >> 4u) & 0xFFu) << 8u) | (((ac >> 20u) & 0xFFu) << 16u);
}

static __attribute__((noinline)) void fx_lv3d_chroma_row_grid_8x2(
    const uint8_t *yr, const uint8_t *uvr_in, uint8_t *uvr_out, uint32_t w,
    const uint8_t (*table)[4], const uint32_t *ax, uint32_t sy, uint32_t su,
    int8_t *dy_buf)
{
    uint32_t y0, cb0, cr0, prev_key, prev_p, x, ax0;

    if (w < 2u) return;
    y0       = ((uint32_t)yr[0] + (uint32_t)yr[1] + 1u) >> 1u;
    cb0      = uvr_in[0];
    cr0      = uvr_in[1];
    prev_key = y0 | (cb0 << 8u) | (cr0 << 16u);
    prev_p   = fx_lv3d_eval_tetra_grid_packed(table, ax, sy, su, y0, cb0, cr0);

    dy_buf[0] = (int8_t)((int32_t)(prev_p & 0xffu) - 128);
    if (uvr_out) {
        uvr_out[0] = (uint8_t)((prev_p >> 8u) & 0xffu);
        uvr_out[1] = (uint8_t)((prev_p >> 16u) & 0xffu);
    }

    for (x = 8u; x + 1u < w; x += 8u) {
        uint32_t y_in  = ((uint32_t)yr[x] + (uint32_t)yr[x + 1u] + 1u) >> 1u;
        uint32_t cb_in = uvr_in[x];
        uint32_t cr_in = uvr_in[x + 1u];
        uint32_t key   = y_in | (cb_in << 8u) | (cr_in << 16u);
        uint32_t pc    = prev_p;
        int8_t *dy_dst = dy_buf + (x >> 1u);

        if (key != prev_key) {
            pc = fx_lv3d_eval_tetra_grid_packed(table, ax, sy, su, y_in, cb_in, cr_in);
            prev_key = key;
        }
        {
            int32_t p_dy  = (int32_t)(prev_p & 0xffu) - 128;
            uint32_t p_cb = (prev_p >> 8u) & 0xffu;
            uint32_t p_cr = (prev_p >> 16u) & 0xffu;
            int32_t c_dy  = (int32_t)(pc & 0xffu) - 128;
            uint32_t c_cb = (pc >> 8u) & 0xffu;
            uint32_t c_cr = (pc >> 16u) & 0xffu;

            dy_dst[-3] = (int8_t)((3 * p_dy + c_dy + 2) >> 2);
            dy_dst[-2] = (int8_t)((p_dy + c_dy + 1) >> 1);
            dy_dst[-1] = (int8_t)((p_dy + 3 * c_dy + 2) >> 2);
            dy_dst[0]  = (int8_t)c_dy;
            if (uvr_out) {
                uint8_t *uv_dst = uvr_out + x;
                uv_dst[-6] = (uint8_t)((3u * p_cb + c_cb + 2u) >> 2u);
                uv_dst[-5] = (uint8_t)((3u * p_cr + c_cr + 2u) >> 2u);
                uv_dst[-4] = (uint8_t)((p_cb + c_cb + 1u) >> 1u);
                uv_dst[-3] = (uint8_t)((p_cr + c_cr + 1u) >> 1u);
                uv_dst[-2] = (uint8_t)((p_cb + 3u * c_cb + 2u) >> 2u);
                uv_dst[-1] = (uint8_t)((p_cr + 3u * c_cr + 2u) >> 2u);
                uv_dst[0]  = (uint8_t)c_cb;
                uv_dst[1]  = (uint8_t)c_cr;
            }
        }
        prev_p = pc;
    }

    ax0 = x - 8u;
    if (ax0 + 3u < w) {
        uint32_t ax1   = (w - 2u) & ~1u;
        uint32_t y_in  = ((uint32_t)yr[ax1] + (uint32_t)yr[ax1 + 1u] + 1u) >> 1u;
        uint32_t cb_in = uvr_in[ax1];
        uint32_t cr_in = uvr_in[ax1 + 1u];
        uint32_t key   = y_in | (cb_in << 8u) | (cr_in << 16u);
        uint32_t pc    = (key != prev_key)
            ? fx_lv3d_eval_tetra_grid_packed(table, ax, sy, su, y_in, cb_in, cr_in)
            : prev_p;
        uint32_t span    = ax1 - ax0;
        int32_t prev_dy  = (int32_t)(prev_p & 0xffu) - 128;
        uint32_t prev_cb = (prev_p >> 8u) & 0xffu;
        uint32_t prev_cr = (prev_p >> 16u) & 0xffu;
        int32_t cur_dy   = (int32_t)(pc & 0xffu) - 128;
        uint32_t cur_cb  = (pc >> 8u) & 0xffu;
        uint32_t cur_cr  = (pc >> 16u) & 0xffu;

        if (span == 6u) {
            dy_buf[(ax0 >> 1u) + 1u] = (int8_t)((2 * prev_dy + cur_dy + 1) / 3);
            dy_buf[(ax0 >> 1u) + 2u] = (int8_t)((prev_dy + 2 * cur_dy + 1) / 3);
            if (uvr_out) {
                uvr_out[ax0 + 2u] = (uint8_t)((2u * prev_cb + cur_cb + 1u) / 3u);
                uvr_out[ax0 + 3u] = (uint8_t)((2u * prev_cr + cur_cr + 1u) / 3u);
                uvr_out[ax0 + 4u] = (uint8_t)((prev_cb + 2u * cur_cb + 1u) / 3u);
                uvr_out[ax0 + 5u] = (uint8_t)((prev_cr + 2u * cur_cr + 1u) / 3u);
            }
        } else if (span == 4u) {
            dy_buf[(ax0 >> 1u) + 1u] = (int8_t)((prev_dy + cur_dy + 1) >> 1);
            if (uvr_out) {
                uvr_out[ax0 + 2u] = (uint8_t)((prev_cb + cur_cb + 1u) >> 1u);
                uvr_out[ax0 + 3u] = (uint8_t)((prev_cr + cur_cr + 1u) >> 1u);
            }
        }
        dy_buf[ax1 >> 1u] = (int8_t)cur_dy;
        if (uvr_out) {
            uvr_out[ax1]      = (uint8_t)cur_cb;
            uvr_out[ax1 + 1u] = (uint8_t)cur_cr;
        }
    }
}

/* V8.6.0: Single-pass 3-row 8x4 vertical NEON chroma & dy interpolator with dc zva zero-alloc:
 * eliminates 18.4 MB wasted DRAM RFO pre-read on overwritten interior uv1/2/3 rows! */
static __attribute__((noinline)) void fx_lv3d_interp_uv3_dy3_l1(
    const uint8_t *uv0, const uint8_t *uv4,
    uint8_t *uv1, uint8_t *uv2, uint8_t *uv3,
    const int8_t *dy0, const int8_t *dy4,
    int8_t *dy1, int8_t *dy2, int8_t *dy3, uint32_t w, int use_zva)
{
    uint32_t x = 0u, n_dy = (w + 1u) >> 1, i = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    if (use_zva && (((uintptr_t)uv1 | (uintptr_t)uv2 | (uintptr_t)uv3) & 63u) == 0u) {
        for (; x + 64u <= w; x += 64u) {
            uint8_t *d1 = uv1 + x;
            uint8_t *d2 = uv2 + x;
            uint8_t *d3 = uv3 + x;
            __asm__ volatile("dc zva, %0" :: "r"(d1) : "memory");
            __asm__ volatile("dc zva, %0" :: "r"(d2) : "memory");
            __asm__ volatile("dc zva, %0" :: "r"(d3) : "memory");
            {
                uint8x16_t a0 = vld1q_u8(uv0 + x);
                uint8x16_t b0 = vld1q_u8(uv4 + x);
                uint8x16_t a1 = vld1q_u8(uv0 + x + 16u);
                uint8x16_t b1 = vld1q_u8(uv4 + x + 16u);
                uint8x16_t m0 = vrhaddq_u8(a0, b0);
                uint8x16_t m1 = vrhaddq_u8(a1, b1);
                vst1q_u8(d2,       m0);
                vst1q_u8(d2 + 16u, m1);
                vst1q_u8(d1,       vrhaddq_u8(a0, m0));
                vst1q_u8(d1 + 16u, vrhaddq_u8(a1, m1));
                vst1q_u8(d3,       vrhaddq_u8(m0, b0));
                vst1q_u8(d3 + 16u, vrhaddq_u8(m1, b1));
            }
            {
                uint8x16_t a0 = vld1q_u8(uv0 + x + 32u);
                uint8x16_t b0 = vld1q_u8(uv4 + x + 32u);
                uint8x16_t a1 = vld1q_u8(uv0 + x + 48u);
                uint8x16_t b1 = vld1q_u8(uv4 + x + 48u);
                uint8x16_t m0 = vrhaddq_u8(a0, b0);
                uint8x16_t m1 = vrhaddq_u8(a1, b1);
                vst1q_u8(d2 + 32u, m0);
                vst1q_u8(d2 + 48u, m1);
                vst1q_u8(d1 + 32u, vrhaddq_u8(a0, m0));
                vst1q_u8(d1 + 48u, vrhaddq_u8(a1, m1));
                vst1q_u8(d3 + 32u, vrhaddq_u8(m0, b0));
                vst1q_u8(d3 + 48u, vrhaddq_u8(m1, b1));
            }
        }
    }
    for (; x + 32u <= w; x += 32u) {
        uint8x16_t a0 = vld1q_u8(uv0 + x);
        uint8x16_t b0 = vld1q_u8(uv4 + x);
        uint8x16_t a1 = vld1q_u8(uv0 + x + 16u);
        uint8x16_t b1 = vld1q_u8(uv4 + x + 16u);
        uint8x16_t m0 = vrhaddq_u8(a0, b0);
        uint8x16_t m1 = vrhaddq_u8(a1, b1);
        vst1q_u8(uv2 + x,       m0);
        vst1q_u8(uv2 + x + 16u, m1);
        vst1q_u8(uv1 + x,       vrhaddq_u8(a0, m0));
        vst1q_u8(uv1 + x + 16u, vrhaddq_u8(a1, m1));
        vst1q_u8(uv3 + x,       vrhaddq_u8(m0, b0));
        vst1q_u8(uv3 + x + 16u, vrhaddq_u8(m1, b1));
    }
    for (; x + 16u <= w; x += 16u) {
        uint8x16_t a0 = vld1q_u8(uv0 + x);
        uint8x16_t b0 = vld1q_u8(uv4 + x);
        uint8x16_t m0 = vrhaddq_u8(a0, b0);
        vst1q_u8(uv2 + x, m0);
        vst1q_u8(uv1 + x, vrhaddq_u8(a0, m0));
        vst1q_u8(uv3 + x, vrhaddq_u8(m0, b0));
    }
#endif
    for (; x < w; ++x) {
        uint32_t a = uv0[x], b = uv4[x];
        uint32_t m = (a + b + 1u) >> 1;
        uv2[x] = (uint8_t)m;
        uv1[x] = (uint8_t)((a + m + 1u) >> 1);
        uv3[x] = (uint8_t)((m + b + 1u) >> 1);
    }
#if defined(__aarch64__) && defined(__ARM_NEON)
    for (; i + 16u <= n_dy; i += 16u) {
        int8x16_t a0 = vld1q_s8(dy0 + i);
        int8x16_t b0 = vld1q_s8(dy4 + i);
        int8x16_t m0 = vrhaddq_s8(a0, b0);
        vst1q_s8(dy2 + i, m0);
        vst1q_s8(dy1 + i, vrhaddq_s8(a0, m0));
        vst1q_s8(dy3 + i, vrhaddq_s8(m0, b0));
    }
#endif
    for (; i < n_dy; ++i) {
        int32_t a = dy0[i], b = dy4[i];
        int32_t m = (a + b + 1) >> 1;
        dy2[i] = (int8_t)m;
        dy1[i] = (int8_t)((a + m + 1) >> 1);
        dy3[i] = (int8_t)((m + b + 1) >> 1);
    }
}

static void fx_apply_lv_leak_pair_l1(
    uint8_t *yr0, uint8_t *yr1, uint8_t *uv_wr,
    uint32_t w, uint32_t h, uint32_t y_even,
    const ZfLvLeakCache *lk, uint8_t *scratch_384b);

static void fx_apply_lv_leak_single_l1(
    uint8_t *yr, uint8_t *uv_wr,
    uint32_t w, uint32_t h, uint32_t y,
    const ZfLvLeakCache *lk, uint8_t *scratch_384b);

static __attribute__((noinline)) void fx_lv3d_finish_pair(
    const ZfLvFrameParams *p, uint32_t y, int flush_y,
    const int8_t *dy64, const int8_t *dy_buf,
    const uint8_t *s_yr0, uint8_t *d_yr0, uint8_t *d_uvr,
    const ZfLvLeakCache *lk)
{
    uint32_t ystride = p->ystride;
    uint32_t w       = p->w;
    uint8_t *d_yr1   = d_yr0 + ystride;

    fx_lv3d_y_pair_l1(s_yr0, d_yr0, ystride, w, p->lv3d->y1d, dy64, dy_buf);
    if (lk && y + 1u >= lk->y_min && y < lk->y_max) {
        fx_apply_lv_leak_pair_l1(d_yr0, d_yr1, p->is_bw ? (uint8_t *)0 : d_uvr,
                                 w, p->h, y, lk, (uint8_t *)(void *)p->hdf_scratch->tile_l1);
    }
    if (flush_y) {
        if (p->src_y_crop) {
            fx_dcache_clean_nodsb(d_yr0, w);
            fx_dcache_clean_nodsb(d_yr1, w);
        } else {
            fx_dcache_clean_inv_nodsb(d_yr0, w);
            fx_dcache_clean_inv_nodsb(d_yr1, w);
        }
    }
    if (p->src_y_crop) fx_dcache_clean_nodsb(d_uvr, w);
    else               fx_dcache_clean_inv_nodsb(d_uvr, w);
}

static __attribute__((noinline)) void fx_lv3d_finish_single(
    const ZfLvFrameParams *p, uint32_t y, int flush_y,
    const int8_t *dy_buf, const uint8_t *s_yr, uint8_t *d_yr, uint8_t *d_uvr,
    const ZfLvLeakCache *lk)
{
    uint32_t w = p->w;

    fx_lv3d_y_row_l1(s_yr, d_yr, w, p->lv3d->y1d, dy_buf);
    if (lk && y >= lk->y_min && y < lk->y_max) {
        fx_apply_lv_leak_single_l1(d_yr, p->is_bw ? (uint8_t *)0 : d_uvr,
                                   w, p->h, y, lk, (uint8_t *)(void *)p->hdf_scratch->tile_l1);
    }
    if (flush_y) {
        if (p->src_y_crop) fx_dcache_clean_nodsb(d_yr, w);
        else               fx_dcache_clean_inv_nodsb(d_yr, w);
    }
    if (p->src_y_crop) fx_dcache_clean_nodsb(d_uvr, w);
    else               fx_dcache_clean_inv_nodsb(d_uvr, w);
}

static __attribute__((noinline)) void fx_lv3d_apply_frame(
    const ZfLvFrameParams *p, int flush_y, const ZfLvLeakCache *lk)
{
    const uint8_t *s_y  = p->src_y_crop  ? p->src_y_crop  : p->y_crop;
    const uint8_t *s_uv = p->src_uv_crop ? p->src_uv_crop : p->uv_crop;
    uint8_t *d_y  = p->y_crop;
    uint8_t *d_uv = p->uv_crop;
    uint32_t w       = p->w;
    uint32_t h       = p->h;
    uint32_t ystride  = p->ystride;
    uint32_t uvstride = p->uvstride;
    int is_nv12       = (int)p->is_nv12;
    const ZfLv3dLut *lv3d = p->lv3d;
    ZfHdfScratch *sc      = p->hdf_scratch;
    int8_t *dy_s0, *dy_s1, *dy_mid, *cur_dy_top;
    int8_t dy64_buf[64] __attribute__((aligned(16)));
    const int8_t *dy64;
    uint32_t *ax;
    uint32_t uv_rows = is_nv12 ? ((h + 1u) >> 1) : h;
    uint32_t y;
    int top_ready;

    if (!s_y || !s_uv || !d_y || !d_uv || !lv3d || !sc || w < 2u || w > 2048u || h < 2u) return;
    dy_s0  = (int8_t *)(void *)(sc->wide + 0u);     /* 1,024 B (w <= 2048 -> dy <= 1024 B) */
    dy_s1  = (int8_t *)(void *)(sc->wide + 512u);   /* 1,024 B */
    dy_mid = (int8_t *)(void *)(sc->wide + 1024u);  /* 1,024 B */
    ax     = (uint32_t *)(void *)(sc->wide + 9216u); /* 3,072 B, 64B-aligned */
    fx_lv3d_init_axis_l1(ax);
    dy64 = fx_lv3d_build_dy1d_64(lv3d->y1d, dy64_buf) ? dy64_buf : (const int8_t *)0;

    /* Single bulk D-cache invalidate of read-only source + ONE dsb sy (skip unread odd s_uv rows) */
    for (y = 0u; y < h; ++y) {
        fx_dcache_inv_nodsb(s_y + (uint64_t)y * ystride, w);
    }
    if ((is_nv12 && h < 6u) || (!is_nv12 && h < 3u)) {
        for (y = 0u; y < uv_rows; ++y) {
            fx_dcache_inv_nodsb(s_uv + (uint64_t)y * uvstride, w);
        }
    } else {
        for (y = 0u; y < uv_rows; y += 2u) {
            fx_dcache_inv_nodsb(s_uv + (uint64_t)y * uvstride, w);
        }
        if (uv_rows >= 2u) {
            fx_dcache_inv_nodsb(s_uv + (uint64_t)(uv_rows - 1u) * uvstride, w);
            fx_dcache_inv_nodsb(s_uv + (uint64_t)(uv_rows - 2u) * uvstride, w);
        }
    }
    fx_dsb_sy();

    y = 0u;
    top_ready = 0;
    cur_dy_top = dy_s0;

    if (is_nv12) {
        /* V8.7.2: Exact y1d[256] + 8x4 chroma reuse + dc cvac (proven faster on EXPEED 7!) */
        if (h >= 6u) {
            fx_lv3d_chroma_row_8x2(s_y, s_uv, d_uv, w, lv3d->table, ax, dy_s0);
            top_ready = 1;
            for (; y + 5u < h; y += 4u) {
                const uint8_t *s_yr0  = s_y + (uint64_t)y * ystride;
                const uint8_t *s_yr2  = s_yr0 + 2u * ystride;
                const uint8_t *s_yr4  = s_yr2 + 2u * ystride;
                const uint8_t *s_uvr2 = s_uv + (uint64_t)((y >> 1) + 2u) * uvstride;
                uint8_t *d_yr0  = d_y + (uint64_t)y * ystride;
                uint8_t *d_yr2  = d_yr0 + 2u * ystride;
                uint8_t *d_uvr0 = d_uv + (uint64_t)(y >> 1) * uvstride;
                uint8_t *d_uvr1 = d_uvr0 + uvstride;
                uint8_t *d_uvr2 = d_uvr1 + uvstride;
                int8_t *dst_dy  = (cur_dy_top == dy_s0) ? dy_s1 : dy_s0;

                if (y + 6u < h) {
                    __builtin_prefetch(s_yr4 + 2u * ystride, 0, 1);
                    __builtin_prefetch(s_uvr2 + uvstride, 0, 1);
                }
                fx_lv3d_chroma_row_8x2(s_yr4, s_uvr2, d_uvr2, w, lv3d->table, ax, dst_dy);
                /* Interpolate middle row BEFORE LV Leak mutates d_uvr0! */
                fx_lv3d_interp_uv_dy_l1(d_uvr0, d_uvr2, d_uvr1, cur_dy_top, dst_dy, dy_mid, w);
                fx_lv3d_finish_pair(p, y,      flush_y, dy64, cur_dy_top, s_yr0, d_yr0, d_uvr0, lk);
                fx_lv3d_finish_pair(p, y + 2u, flush_y, dy64, dy_mid,     s_yr2, d_yr2, d_uvr1, lk);
                cur_dy_top = dst_dy;
            }
        }
        for (; y + 1u < h; y += 2u) {
            const uint8_t *s_yr0 = s_y  + (uint64_t)y * ystride;
            const uint8_t *s_uvr = s_uv + (uint64_t)(y >> 1) * uvstride;
            uint8_t *d_yr0 = d_y  + (uint64_t)y * ystride;
            uint8_t *d_uvr = d_uv + (uint64_t)(y >> 1) * uvstride;
            const int8_t *cur_dy;

            if (top_ready) {
                cur_dy = cur_dy_top;
                top_ready = 0;
            } else {
                fx_lv3d_chroma_row_8x2(s_yr0, s_uvr, d_uvr, w, lv3d->table, ax, dy_s0);
                cur_dy = dy_s0;
            }
            fx_lv3d_finish_pair(p, y, flush_y, dy64, cur_dy, s_yr0, d_yr0, d_uvr, lk);
        }
        if ((h & 1u) != 0u) {
            uint32_t ly = h - 1u;
            const uint8_t *s_yr  = s_y  + (uint64_t)ly * ystride;
            const uint8_t *s_uvr = s_uv + (uint64_t)(ly >> 1) * uvstride;
            uint8_t *d_yr  = d_y  + (uint64_t)ly * ystride;
            uint8_t *d_uvr = d_uv + (uint64_t)(ly >> 1) * uvstride;
            const int8_t *cur_dy;

            if (top_ready) {
                cur_dy = cur_dy_top;
            } else {
                fx_lv3d_chroma_row_8x2(s_yr, s_uvr, d_uvr, w, lv3d->table, ax, dy_s0);
                cur_dy = dy_s0;
            }
            fx_lv3d_finish_single(p, ly, flush_y, cur_dy, s_yr, d_yr, d_uvr, lk);
        }
    } else {
        /* V8.7.2: EVF NV16 8x2-vertical chroma reuse + exact y1d[256] + dc cvac */
        if (h >= 3u) {
            fx_lv3d_chroma_row_8x2(s_y, s_uv, d_uv, w, lv3d->table, ax, dy_s0);
            top_ready = 1;
            for (; y + 2u < h; y += 2u) {
                const uint8_t *s_yr0  = s_y + (uint64_t)y * ystride;
                const uint8_t *s_yr1  = s_yr0 + ystride;
                const uint8_t *s_yr2  = s_yr1 + ystride;
                const uint8_t *s_uvr2 = s_uv + (uint64_t)(y + 2u) * uvstride;
                uint8_t *d_yr0  = d_y + (uint64_t)y * ystride;
                uint8_t *d_yr1  = d_yr0 + ystride;
                uint8_t *d_uvr0 = d_uv + (uint64_t)y * uvstride;
                uint8_t *d_uvr1 = d_uvr0 + uvstride;
                uint8_t *d_uvr2 = d_uvr1 + uvstride;
                int8_t *dst_dy  = (cur_dy_top == dy_s0) ? dy_s1 : dy_s0;

                if (y + 3u < h) {
                    __builtin_prefetch(s_yr2 + ystride, 0, 1);
                    __builtin_prefetch(s_uvr2 + uvstride, 0, 1);
                }
                fx_lv3d_chroma_row_8x2(s_yr2, s_uvr2, d_uvr2, w, lv3d->table, ax, dst_dy);
                /* Interpolate middle row BEFORE LV Leak mutates d_uvr0! */
                fx_lv3d_interp_uv_dy_l1(d_uvr0, d_uvr2, d_uvr1, cur_dy_top, dst_dy, dy_mid, w);
                fx_lv3d_finish_single(p, y,      flush_y, cur_dy_top, s_yr0, d_yr0, d_uvr0, lk);
                fx_lv3d_finish_single(p, y + 1u, flush_y, dy_mid,     s_yr1, d_yr1, d_uvr1, lk);
                cur_dy_top = dst_dy;
            }
        }
        for (; y < h; ++y) {
            const uint8_t *s_yr  = s_y  + (uint64_t)y * ystride;
            const uint8_t *s_uvr = s_uv + (uint64_t)y * uvstride;
            uint8_t *d_yr  = d_y  + (uint64_t)y * ystride;
            uint8_t *d_uvr = d_uv + (uint64_t)y * uvstride;
            const int8_t *cur_dy;

            if (top_ready) {
                cur_dy = cur_dy_top;
                top_ready = 0;
            } else {
                fx_lv3d_chroma_row_8x2(s_yr, s_uvr, d_uvr, w, lv3d->table, ax, dy_s0);
                cur_dy = dy_s0;
            }
            fx_lv3d_finish_single(p, y, flush_y, cur_dy, s_yr, d_yr, d_uvr, lk);
        }
    }
    fx_dsb_sy();
}

/* L1-resident 17^3 NEON Still 3D LUT fast-path (used during continuous bursts & sub-images). */
static __attribute__((noinline)) void fx_lv3d_y_pair_2dy_l1(
    uint8_t *yr0, uint8_t *yr1, uint32_t w,
    const uint8_t *y1d, const int8_t *dy0, const int8_t *dy1)
{
    uint32_t x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t c64  = vdupq_n_u8(64u);

    for (; x + 16u <= w; x += 16u) {
        uint8x16_t a  = vld1q_u8(yr0 + x);
        uint8x16_t b  = vld1q_u8(yr1 + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        uint8x16_t rb = vqtbl4q_u8(b0, b);
        a  = vsubq_u8(a, c64); b  = vsubq_u8(b, c64);
        ra = vqtbx4q_u8(ra, b1, a); rb = vqtbx4q_u8(rb, b1, b);
        a  = vsubq_u8(a, c64); b  = vsubq_u8(b, c64);
        ra = vqtbx4q_u8(ra, b2, a); rb = vqtbx4q_u8(rb, b2, b);
        a  = vsubq_u8(a, c64); b  = vsubq_u8(b, c64);
        ra = vqtbx4q_u8(ra, b3, a); rb = vqtbx4q_u8(rb, b3, b);

        int8x8_t  d0_8  = vld1_s8(dy0 + (x >> 1));
        int8x8_t  d1_8  = vld1_s8(dy1 + (x >> 1));
        int8x16_t d0_16 = vcombine_s8(vzip1_s8(d0_8, d0_8), vzip2_s8(d0_8, d0_8));
        int8x16_t d1_16 = vcombine_s8(vzip1_s8(d1_8, d1_8), vzip2_s8(d1_8, d1_8));
        ra = vsqaddq_u8(ra, d0_16);
        rb = vsqaddq_u8(rb, d1_16);

        vst1q_u8(yr0 + x, ra);
        vst1q_u8(yr1 + x, rb);
    }
#endif
    for (; x + 1u < w; x += 2u) {
        int8_t d0 = dy0[x >> 1];
        int8_t d1 = dy1[x >> 1];
        yr0[x]      = fx_lv3d_add_sat_u8(y1d[yr0[x]], d0);
        yr0[x + 1u] = fx_lv3d_add_sat_u8(y1d[yr0[x + 1u]], d0);
        yr1[x]      = fx_lv3d_add_sat_u8(y1d[yr1[x]], d1);
        yr1[x + 1u] = fx_lv3d_add_sat_u8(y1d[yr1[x + 1u]], d1);
    }
    if (x < w) {
        int8_t d0 = (x > 0u) ? dy0[(x - 1u) >> 1] : 0;
        int8_t d1 = (x > 0u) ? dy1[(x - 1u) >> 1] : 0;
        yr0[x] = fx_lv3d_add_sat_u8(y1d[yr0[x]], d0);
        yr1[x] = fx_lv3d_add_sat_u8(y1d[yr1[x]], d1);
    }
}

static __attribute__((noinline)) void fx_build_hdf_row_q4_padded(
    const uint16_t *core, uint32_t gw, uint32_t gh, uint32_t y, int32_t hdf_alpha, uint16_t *q4_pad)
{
    uint32_t by0, by1, wy, iwy, bx = 0u;
    const uint16_t *c0, *c1;
    uint16_t *dst = q4_pad + 1u;

    if (y < 8u) {
        by0 = 0u; by1 = 0u; wy = 0u; iwy = 16u;
    } else {
        uint32_t yp = y - 8u;
        by0 = yp >> 4;
        if (by0 >= gh - 1u) {
            by0 = gh - 1u; by1 = gh - 1u; wy = 0u; iwy = 16u;
        } else {
            by1 = by0 + 1u;
            wy  = yp & 15u;
            iwy = 16u - wy;
        }
    }
    c0 = core + by0 * gw;
    c1 = core + by1 * gw;
#if defined(__aarch64__) && defined(__ARM_NEON)
    {
        const uint16x8_t v_max_q4 = vdupq_n_u16(4080u);
        for (; bx + 8u <= gw; bx += 8u) {
            uint16x8_t a = vld1q_u16(c0 + bx), b = vld1q_u16(c1 + bx);
            uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(a), (uint16_t)iwy),
                                        vget_low_u16(b), (uint16_t)wy);
            uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(a, (uint16_t)iwy),
                                             b, (uint16_t)wy);
            uint16x8_t q4 = vminq_u16(vrshrn_high_n_u32(vrshrn_n_u32(lo, 8), hi, 8), v_max_q4);
            uint32x4_t alo = vmull_n_u16(vget_low_u16(q4), (uint16_t)hdf_alpha);
            uint32x4_t ahi = vmull_high_n_u16(q4, (uint16_t)hdf_alpha);
            vst1q_u16(dst + bx, vrshrn_high_n_u32(vrshrn_n_u32(alo, 8), ahi, 8));
        }
    }
#endif
    for (; bx < gw; ++bx) {
        uint32_t v = ((uint32_t)c0[bx] * iwy + (uint32_t)c1[bx] * wy + 128u) >> 8;
        if (v > 4080u) v = 4080u;
        dst[bx] = (uint16_t)((v * (uint32_t)hdf_alpha + 128u) >> 8);
    }
    q4_pad[0]       = dst[0];
    q4_pad[gw + 1u] = dst[gw - 1u];
}

static inline uint8_t fx_hdf_blend_scalar_px(
    uint8_t p_in, uint32_t x, uint32_t gw, const uint16_t *row_q4,
    int use_grain, int is_hp5, int32_t grain_amp, const int8_t *tile_l1,
    uint32_t fine_off, uint32_t clump_off)
{
    int32_t bl;
    if (x < 8u) {
        bl = (int32_t)(((uint32_t)row_q4[0] + 8u) >> 4);
    } else {
        uint32_t xp = x - 8u;
        uint32_t bx0 = xp >> 4;
        if (bx0 >= gw - 1u) {
            bl = (int32_t)(((uint32_t)row_q4[gw - 1u] + 8u) >> 4);
        } else {
            uint32_t wx = xp & 15u, iwx = 16u - wx;
            uint32_t q4v = ((uint32_t)row_q4[bx0] * iwx +
                            (uint32_t)row_q4[bx0 + 1u] * wx + 128u) >> 8;
            bl = (int32_t)((q4v > 255u) ? 255u : q4v);
        }
    }
    {
        int32_t p = (int32_t)p_in;
        int32_t add = ((255 - p) * bl + 128) >> 8;
        int32_t out_y = p + add;
        if (use_grain) {
            int32_t cy = (out_y < 0) ? 0 : ((out_y > 255) ? 255 : out_y);
            int32_t env = (cy * (255 - cy)) >> 8;
            int32_t fine = (int32_t)tile_l1[(x + fine_off) & 511u];
            int32_t clump = (int32_t)tile_l1[((x >> 1) + clump_off) & 511u];
            int32_t n = is_hp5 ? ((clump * 3 + fine + 2) >> 2) : ((clump + fine + 1) >> 1);
            int32_t sc_g = (env * grain_amp) >> 4;
            out_y += (n * sc_g) >> 9;
        }
        return fx_clamp_u8(out_y);
    }
}

/* Build alpha-prebaked 8-bit centered HDF row anchor table u8_pad[0..gw+1] at pair midpoint (y + 0.5)
 * for NV12 2-row fused evaluation (since even y and y+1 always share the exact same (by0, by1) pair!). */
static __attribute__((noinline)) void fx_build_hdf_row_u8_pair_padded(
    const uint16_t *core, uint32_t gw, uint32_t gh, uint32_t y_even, int32_t hdf_alpha, uint8_t *u8_pad)
{
    uint32_t by0, by1, wy32, iwy32, bx = 0u;
    const uint16_t *c0, *c1;
    uint8_t *dst = u8_pad + 1u;

    if (y_even < 8u) {
        by0 = 0u; by1 = 0u; wy32 = 0u; iwy32 = 32u;
    } else {
        uint32_t yp = y_even - 8u;
        by0 = yp >> 4;
        if (by0 >= gh - 1u) {
            by0 = gh - 1u; by1 = gh - 1u; wy32 = 0u; iwy32 = 32u;
        } else {
            by1   = by0 + 1u;
            wy32  = ((yp & 15u) << 1) + 1u;
            iwy32 = 32u - wy32;
        }
    }
    c0 = core + by0 * gw;
    c1 = core + by1 * gw;
#if defined(__aarch64__) && defined(__ARM_NEON)
    {
        const uint16x8_t v_max_q4 = vdupq_n_u16(4080u);
        for (; bx + 8u <= gw; bx += 8u) {
            uint16x8_t a  = vld1q_u16(c0 + bx), b = vld1q_u16(c1 + bx);
            uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(a), (uint16_t)iwy32),
                                        vget_low_u16(b), (uint16_t)wy32);
            uint32x4_t hi = vmlal_high_n_u16(vmull_high_n_u16(a, (uint16_t)iwy32),
                                             b, (uint16_t)wy32);
            uint16x8_t q4 = vminq_u16(vrshrn_high_n_u32(vrshrn_n_u32(lo, 9), hi, 9), v_max_q4);
            uint32x4_t alo = vmull_n_u16(vget_low_u16(q4), (uint16_t)hdf_alpha);
            uint32x4_t ahi = vmull_high_n_u16(q4, (uint16_t)hdf_alpha);
            uint16x8_t b16 = vrshrn_high_n_u32(vrshrn_n_u32(alo, 12), ahi, 12);
            vst1_u8(dst + bx, vqmovn_u16(b16));
        }
    }
#endif
    for (; bx < gw; ++bx) {
        uint32_t v = ((uint32_t)c0[bx] * iwy32 + (uint32_t)c1[bx] * wy32 + 256u) >> 9;
        uint32_t b8;
        if (v > 4080u) v = 4080u;
        b8 = (v * (uint32_t)hdf_alpha + 2048u) >> 12;
        dst[bx] = (uint8_t)((b8 > 255u) ? 255u : b8);
    }
    u8_pad[0]       = dst[0];
    u8_pad[gw + 1u] = dst[gw - 1u];
}

static inline uint8_t fx_hdf_blend_u8_scalar_px(uint8_t p_in, uint32_t x, uint32_t gw, const uint8_t *row_u8,
                                                uint32_t r)
{
    uint32_t m, bl;
    if (x < 8u) {
        m = (uint32_t)row_u8[0] << 4;
    } else {
        uint32_t xp  = x - 8u;
        uint32_t bx0 = xp >> 4;
        if (bx0 >= gw - 1u) {
            m = (uint32_t)row_u8[gw - 1u] << 4;
        } else {
            uint32_t wx = xp & 15u, iwx = 16u - wx;
            m = (uint32_t)row_u8[bx0] * iwx + (uint32_t)row_u8[bx0 + 1u] * wx;
        }
    }
    bl = (m + 8u) >> 4;
    if (bl == 0u) return p_in;
    return fx_clamp_u8((int32_t)p_in + (int32_t)(((uint32_t)(255 - (int32_t)p_in) * bl + FX_HDF_DITH2(r, x)) >> 8));
}

/* Tail helper extracted out of fx_lv3d_y_hdf_pair_l1 to keep AArch64 NEON register pressure low
 * and eliminate stack spills in the hot LiveView pair path. Packs (x, w) and (gw, y & 3) so all
 * arguments stay in x0..x7 (0 stack args, tail-call eligible). */
static __attribute__((noinline)) void fx_lv3d_y_hdf_pair_tail(
    const uint8_t *s_yr0, uint8_t *d_yr0, uint32_t ystride, uint32_t x_w,
    uint32_t gw_y, const uint8_t *y1d, const int8_t *dy_buf, const uint8_t *u8_pad)
{
    const uint8_t *s_yr1 = s_yr0 + ystride;
    uint8_t *d_yr1 = d_yr0 + ystride;
    uint32_t x  = x_w >> 16;
    uint32_t w  = x_w & 0xFFFFu;
    uint32_t gw = gw_y & 0xFFFFu;
    uint32_t y  = gw_y >> 16;
    for (; x + 1u < w; x += 2u) {
        int8_t d = dy_buf[x >> 1];
        d_yr0[x]      = fx_hdf_blend_u8_scalar_px(fx_lv3d_add_sat_u8(y1d[s_yr0[x]],      d), x,      gw, u8_pad + 1u, y);
        d_yr0[x + 1u] = fx_hdf_blend_u8_scalar_px(fx_lv3d_add_sat_u8(y1d[s_yr0[x + 1u]], d), x + 1u, gw, u8_pad + 1u, y);
        d_yr1[x]      = fx_hdf_blend_u8_scalar_px(fx_lv3d_add_sat_u8(y1d[s_yr1[x]],      d), x,      gw, u8_pad + 1u, y + 1u);
        d_yr1[x + 1u] = fx_hdf_blend_u8_scalar_px(fx_lv3d_add_sat_u8(y1d[s_yr1[x + 1u]], d), x + 1u, gw, u8_pad + 1u, y + 1u);
    }
    if (x < w) {
        int8_t d = (x > 0u) ? dy_buf[(x - 1u) >> 1] : 0;
        d_yr0[x] = fx_hdf_blend_u8_scalar_px(fx_lv3d_add_sat_u8(y1d[s_yr0[x]], d), x, gw, u8_pad + 1u, y);
        d_yr1[x] = fx_hdf_blend_u8_scalar_px(fx_lv3d_add_sat_u8(y1d[s_yr1[x]], d), x, gw, u8_pad + 1u, y + 1u);
    }
}

/* Fused 2-row NV12 pair kernel: processes yr0 & yr1 together, sharing y1d registers, dy_buf unpack,
 * 8-bit centered HDF bloom interpolation with V8.8.1 4x4 Bayer ordered dither, USQADD saturation.
 * gw_y packs (gw & 0xFFFFu) | ((y & 3u) << 16) so all 8 args fit in x0..x7 (0 stack args). */
static __attribute__((noinline)) void fx_lv3d_y_hdf_pair_l1(
    const uint8_t *s_yr0, uint8_t *d_yr0, uint32_t ystride, uint32_t w,
    uint32_t gw_y, const uint8_t *y1d, const int8_t *dy_buf, const uint8_t *u8_pad)
{
    const uint8_t *s_yr1 = s_yr0 + ystride;
    uint8_t *d_yr1 = d_yr0 + ystride;
    uint32_t y = gw_y >> 16;
    uint32_t x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint8_t k_wx_cent16[16]  = { 8u,  9u, 10u, 11u, 12u, 13u, 14u, 15u,
                                              0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u };
    static const uint8_t k_iwx_cent16[16] = { 8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u,
                                             16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u };
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t c64   = vdupq_n_u8(64u);
    const uint8x16_t v_wx  = vld1q_u8(k_wx_cent16);
    const uint8x16_t v_iwx = vld1q_u8(k_iwx_cent16);
    const uint32_t pat_d2a = k_hdf_bayer_d2[y & 3u];
    const uint32_t pat_d2b = k_hdf_bayer_d2[(y + 1u) & 3u];

    for (; x + 16u <= w; x += 16u) {
        uint8x16_t a  = vld1q_u8(s_yr0 + x);
        uint8x16_t b  = vld1q_u8(s_yr1 + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        uint8x16_t rb = vqtbl4q_u8(b0, b);
        const uint8_t *bp = u8_pad + (x >> 4);
        uint32_t u0 = bp[0], u1 = bp[1], u2 = bp[2];

        a  = vsubq_u8(a, c64); b  = vsubq_u8(b, c64);
        ra = vqtbx4q_u8(ra, b1, a); rb = vqtbx4q_u8(rb, b1, b);
        a  = vsubq_u8(a, c64); b  = vsubq_u8(b, c64);
        ra = vqtbx4q_u8(ra, b2, a); rb = vqtbx4q_u8(rb, b2, b);
        a  = vsubq_u8(a, c64); b  = vsubq_u8(b, c64);
        ra = vqtbx4q_u8(ra, b3, a); rb = vqtbx4q_u8(rb, b3, b);

        {
            int8x8_t  d8  = vld1_s8(dy_buf + (x >> 1));
            int8x16_t d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
            ra = vsqaddq_u8(ra, d16);
            rb = vsqaddq_u8(rb, d16);
        }

        if ((u0 | u1 | u2) != 0u) {
            /* Zero-cost barrier keeps 2 D2 Bayer row constants in GPRs instead of hoisting Q-vectors
             * across the 4-bank b0..b3 vqtbl4q/vqtbx4q sequence. */
            uint32_t pd2a = pat_d2a, pd2b = pat_d2b;
            __asm__ volatile("" : "+r"(pd2a), "+r"(pd2b));
            uint8x16_t bL16  = vcombine_u8(vdup_n_u8((uint8_t)u0), vdup_n_u8((uint8_t)u1));
            uint8x16_t bR16  = vcombine_u8(vdup_n_u8((uint8_t)u1), vdup_n_u8((uint8_t)u2));
            uint16x8_t m_lo  = vmlal_u8(vmull_u8(vget_low_u8(bL16), vget_low_u8(v_iwx)),
                                        vget_low_u8(bR16), vget_low_u8(v_wx));
            uint16x8_t m_hi  = vmlal_high_u8(vmull_high_u8(bL16, v_iwx), bR16, v_wx);
            uint8x16_t bl    = vcombine_u8(vrshrn_n_u16(m_lo, 4), vrshrn_n_u16(m_hi, 4));
            uint8x16_t ia    = vmvnq_u8(ra);
            uint8x16_t v_d2a = vreinterpretq_u8_u32(vdupq_n_u32(pd2a));
            ra = vqaddq_u8(ra, vshrn_high_n_u16(
                     vshrn_n_u16(vaddw_u8(vmull_u8(vget_low_u8(ia), vget_low_u8(bl)), vget_low_u8(v_d2a)), 8),
                     vaddw_high_u8(vmull_high_u8(ia, bl), v_d2a), 8));
            uint8x16_t ib    = vmvnq_u8(rb);
            uint8x16_t v_d2b = vreinterpretq_u8_u32(vdupq_n_u32(pd2b));
            rb = vqaddq_u8(rb, vshrn_high_n_u16(
                     vshrn_n_u16(vaddw_u8(vmull_u8(vget_low_u8(ib), vget_low_u8(bl)), vget_low_u8(v_d2b)), 8),
                     vaddw_high_u8(vmull_high_u8(ib, bl), v_d2b), 8));
        }

        vst1q_u8(d_yr0 + x, ra);
        vst1q_u8(d_yr1 + x, rb);
    }
#endif
    if (x < w) {
        fx_lv3d_y_hdf_pair_tail(s_yr0, d_yr0, ystride, (x << 16) | (w & 0xFFFFu),
                                gw_y, y1d, dy_buf, u8_pad);
    }
}

static inline uint8_t fx_hdf_blend_q4_dither_px(uint8_t p_in, uint32_t x, uint32_t gw,
                                                const uint16_t *row_q4, uint32_t r)
{
    uint32_t m, bl;
    if (x < 8u) {
        m = (uint32_t)row_q4[0] << 4;
    } else {
        uint32_t xp  = x - 8u;
        uint32_t bx0 = xp >> 4;
        if (bx0 >= gw - 1u) {
            m = (uint32_t)row_q4[gw - 1u] << 4;
        } else {
            uint32_t wx = xp & 15u, iwx = 16u - wx;
            m = (uint32_t)row_q4[bx0] * iwx + (uint32_t)row_q4[bx0 + 1u] * wx;
        }
    }
    bl = (m + 128u) >> 8;
    if (bl > 255u) bl = 255u;
    if (bl == 0u) return p_in;
    return fx_clamp_u8((int32_t)p_in + (int32_t)(((uint32_t)(255 - (int32_t)p_in) * bl + FX_HDF_DITH2(r, x)) >> 8));
}

/* Single-pass register-fused y1d[0..255] + dy_buf + centered Q4 HDF screen-blend (V8.8.1 Bayer dither) */
static __attribute__((noinline)) void fx_lv3d_y_hdf_row_l1(
    const uint8_t *s_yr, uint8_t *d_yr, uint32_t w, uint32_t gw,
    const uint8_t *y1d, const int8_t *dy_buf,
    const uint16_t *q4_pad, uint32_t yrow)
{
    uint32_t x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint16_t k_wx_lo16[8]  = { 0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u};
    static const uint16_t k_iwx_lo16[8] = {16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u};
    static const uint16_t k_wx_hi16[8]  = { 8u,  9u, 10u, 11u, 12u, 13u, 14u, 15u};
    static const uint16_t k_iwx_hi16[8] = { 8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u};
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t c64  = vdupq_n_u8(64u);
    const uint16x8_t v_wx_lo16  = vld1q_u16(k_wx_lo16);
    const uint16x8_t v_iwx_lo16 = vld1q_u16(k_iwx_lo16);
    const uint16x8_t v_wx_hi16  = vld1q_u16(k_wx_hi16);
    const uint16x8_t v_iwx_hi16 = vld1q_u16(k_iwx_hi16);
    const uint32_t pat_d2 = k_hdf_bayer_d2[yrow & 3u];

    for (; x + 16u <= w; x += 16u) {
        uint8x16_t a  = vld1q_u8(s_yr + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        const uint16_t *qp = q4_pad + (x >> 4);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b1, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b2, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b3, a);
        {
            int8x8_t  d8  = vld1_s8(dy_buf + (x >> 1));
            int8x16_t d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
            ra = vsqaddq_u8(ra, d16);
        }
        if ((qp[0] | qp[1] | qp[2]) != 0u) {
            uint32_t pd2 = pat_d2;
            __asm__ volatile("" : "+r"(pd2));
            uint16x8_t bL   = vdupq_n_u16(qp[0]);
            uint16x8_t bM   = vdupq_n_u16(qp[1]);
            uint16x8_t bR   = vdupq_n_u16(qp[2]);
            uint16x8_t m_lo = vmlaq_u16(vmulq_u16(bL, v_iwx_hi16), bM, v_wx_hi16);
            uint16x8_t m_hi = vmlaq_u16(vmulq_u16(bM, v_iwx_lo16), bR, v_wx_lo16);
            uint8x16_t bl   = vcombine_u8(vrshrn_n_u16(m_lo, 8), vrshrn_n_u16(m_hi, 8));
            uint8x16_t v_d2 = vreinterpretq_u8_u32(vdupq_n_u32(pd2));
            uint8x16_t ia   = vmvnq_u8(ra);
            ra = vqaddq_u8(ra, vshrn_high_n_u16(
                     vshrn_n_u16(vaddw_u8(vmull_u8(vget_low_u8(ia), vget_low_u8(bl)), vget_low_u8(v_d2)), 8),
                     vaddw_high_u8(vmull_high_u8(ia, bl), v_d2), 8));
        }
        vst1q_u8(d_yr + x, ra);
    }
#endif
    for (; x + 1u < w; x += 2u) {
        int8_t d = dy_buf[x >> 1];
        uint8_t y0 = fx_lv3d_add_sat_u8(y1d[s_yr[x]], d);
        uint8_t y1 = fx_lv3d_add_sat_u8(y1d[s_yr[x + 1u]], d);
        d_yr[x]      = fx_hdf_blend_q4_dither_px(y0, x,      gw, q4_pad + 1u, yrow);
        d_yr[x + 1u] = fx_hdf_blend_q4_dither_px(y1, x + 1u, gw, q4_pad + 1u, yrow);
    }
    if (x < w) {
        int8_t d = (x > 0u) ? dy_buf[(x - 1u) >> 1] : 0;
        uint8_t y0 = fx_lv3d_add_sat_u8(y1d[s_yr[x]], d);
        d_yr[x] = fx_hdf_blend_q4_dither_px(y0, x, gw, q4_pad + 1u, yrow);
    }
}

/* Leaf NEON Y-energy row accumulator for Step 1 of fx_lv3d_hdf_fused_frame:
 * keeps all 16 Q-regs (lv3d->y1d[0..255]) strictly inside leaf scope so fx_lv3d_hdf_fused_frame
 * never spills Q-registers across fx_lv3d_chroma_row_8x2 (~176 B smaller stack + zero stack spills!). */
static __attribute__((noinline)) void fx_lv3d_hdf_energy_row_l1(
    const uint8_t *yr, uint32_t w, const uint8_t *y1d,
    const int8_t *cur_dy, uint16_t *acc_row)
{
    uint32_t x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t c64  = vdupq_n_u8(64u);
    const uint8x16_t v_thr = vdupq_n_u8(FX_HDF_THRESH);

    for (; x + 16u <= w; x += 16u) {
        uint8x16_t a  = vld1q_u8(yr + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b1, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b2, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b3, a);
        {
            int8x8_t  d8  = vld1_s8(cur_dy + (x >> 1));
            int8x16_t d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
            ra = vsqaddq_u8(ra, d16);
        }
        acc_row[x >> 4] = (uint16_t)(acc_row[x >> 4] + vaddlvq_u8(fx_hdf_energy16_neon(ra, v_thr)));
    }
#endif
    for (; x + 1u < w; x += 2u) {
        int8_t d = cur_dy[x >> 1];
        uint8_t o0 = fx_lv3d_add_sat_u8(y1d[yr[x]], d);
        uint8_t o1 = fx_lv3d_add_sat_u8(y1d[yr[x + 1u]], d);
        acc_row[x >> 4] = (uint16_t)(acc_row[x >> 4] + fx_hdf_energy_scalar(o0) + fx_hdf_energy_scalar(o1));
    }
    if (x < w) {
        int8_t d = (x > 0u) ? cur_dy[(x - 1u) >> 1] : 0;
        uint8_t o0 = fx_lv3d_add_sat_u8(y1d[yr[x]], d);
        acc_row[x >> 4] = (uint16_t)(acc_row[x >> 4] + fx_hdf_energy_scalar(o0));
    }
}

static __attribute__((noinline)) void fx_lv3d_hdf_finish_pair(
    const ZfLvFrameParams *p, const uint16_t *core, uint32_t gw, uint32_t gh,
    uint32_t y, int32_t hdf_alpha, uint8_t *q4_u8, const int8_t *cur_dy,
    const uint8_t *s_yr0, uint8_t *d_yr0, uint8_t *d_uvr, const ZfLvLeakCache *lk)
{
    uint8_t *d_yr1 = d_yr0 + p->ystride;
    fx_build_hdf_row_u8_pair_padded(core, gw, gh, y, hdf_alpha, q4_u8);
    fx_lv3d_y_hdf_pair_l1(s_yr0, d_yr0, p->ystride, p->w,
                          (gw & 0xFFFFu) | ((y & 3u) << 16), p->lv3d->y1d, cur_dy, q4_u8);
    if (lk && y + 1u >= lk->y_min && y < lk->y_max) {
        fx_apply_lv_leak_pair_l1(d_yr0, d_yr1, p->is_bw ? (uint8_t *)0 : d_uvr,
                                 p->w, p->h, y, lk, (uint8_t *)(void *)p->hdf_scratch->tile_l1);
    }
    if (p->src_y_crop) {
        fx_dcache_clean_nodsb(d_yr0, p->w);
        fx_dcache_clean_nodsb(d_yr1, p->w);
        fx_dcache_clean_nodsb(d_uvr, p->w);
    } else {
        fx_dcache_clean_inv_nodsb(d_yr0, p->w);
        fx_dcache_clean_inv_nodsb(d_yr1, p->w);
        fx_dcache_clean_inv_nodsb(d_uvr, p->w);
    }
}

/* True Single-Pass Streaming Fused 17^3 8x4 (NV12) / 8x2 (NV16) NEON 3D LUT + 16x16 Dual-Scale IIR HDF
 * (LiveView never applies film grain, freeing 60fps headroom & shrinking .text!). */
static __attribute__((noinline)) void fx_lv3d_hdf_fused_frame(
    const ZfLvFrameParams *p, uint32_t hdf_tier,
    int32_t k_core, int32_t k_wide, int32_t hdf_alpha,
    const ZfLvLeakCache *lk)
{
    const uint8_t *s_y  = p->src_y_crop  ? p->src_y_crop  : p->y_crop;
    const uint8_t *s_uv = p->src_uv_crop ? p->src_uv_crop : p->uv_crop;
    uint8_t *d_y  = p->y_crop;
    uint8_t *d_uv = p->uv_crop;
    uint32_t w       = p->w;
    uint32_t h       = p->h;
    uint32_t ystride  = p->ystride;
    uint32_t uvstride = p->uvstride;
    int is_nv12       = (int)p->is_nv12;
    const ZfLv3dLut *lv3d = p->lv3d;
    ZfHdfScratch *sc      = p->hdf_scratch;
    uint32_t gw = (w + 15u) >> 4;
    uint32_t gh = (h + 15u) >> 4;
    uint32_t wgw = (gw + 1u) >> 1;
    uint32_t wgh = (gh + 1u) >> 1;
    uint32_t uv_rows = is_nv12 ? ((h + 1u) >> 1) : h;
    uint32_t dy_stride = (((w + 1u) >> 1) + 7u) & ~7u;
    uint32_t core_bytes_aligned = ((gw * gh * 2u) + 15u) & ~15u;
    uint32_t even_rows = (h + 7u) >> 3;
    int cache_even;
    uint16_t *core, *wide, *q4_pad0, *q4_pad1;
    uint32_t *ax;
    int8_t *dy_buf, *dy_even;
    uint32_t y, i;

    if (!s_y || !s_uv || !d_y || !d_uv || !lv3d || !sc || w < 2u || w > 2048u || h < 2u || h > 1536u ||
        gw == 0u || gw > 128u || gh == 0u || gh > 96u ||
        wgw == 0u || wgw > 64u || wgh == 0u || wgh > 48u ||
        (uint64_t)gw * (uint64_t)gh > (uint64_t)FX_HDF_CORE_U16S) {
        return;
    }

    /* LiveView wide uses at most 48*64 = 3,072 u16s, so sc->wide[8192..12287] (8 KiB) is 100% free! */
    core       = sc->core;
    wide       = sc->wide;
    q4_pad0    = sc->row_bloom_q4;
    dy_buf     = (int8_t *)(void *)(sc->wide + 8192u);
    q4_pad1    = sc->wide + 8704u;
    ax         = (uint32_t *)(void *)(sc->wide + 9216u);
    dy_even    = (int8_t *)(void *)((uint8_t *)(void *)core + core_bytes_aligned);
    (void)q4_pad1;
    cache_even = (((uint64_t)core_bytes_aligned +
                   (uint64_t)even_rows * (uint64_t)dy_stride <= (uint64_t)sizeof(sc->core))) ? 1 : 0;

    fx_lv3d_init_axis_l1(ax);

    for (y = 0u; y < h; ++y) {
        fx_dcache_inv_nodsb(s_y + (uint64_t)y * ystride, w);
    }
    for (y = 0u; y < uv_rows; ++y) {
        fx_dcache_inv_nodsb(s_uv + (uint64_t)y * uvstride, w);
    }
    fx_dsb_sy();

    /* Step 1: L2-resident 1/8-row pre-pass for 16x16 Q8 HDF energy grid (+ sampled UV & dy_even!) */
    for (i = 0u; i < gw * gh; ++i) {
        core[i] = 0u;
    }
    for (y = 0u; y < h; y += 8u) {
        const uint8_t *s_yr  = s_y  + (uint64_t)y * ystride;
        const uint8_t *s_uvr = s_uv + (uint64_t)(is_nv12 ? (y >> 1) : y) * uvstride;
        uint8_t *d_uvr       = d_uv + (uint64_t)(is_nv12 ? (y >> 1) : y) * uvstride;
        int8_t *cur_dy       = cache_even ? (dy_even + (uint64_t)(y >> 3) * dy_stride) : dy_buf;
        uint16_t *acc_row    = core + (y >> 4) * gw;

        fx_lv3d_chroma_row_8x2(s_yr, s_uvr, cache_even ? d_uvr : (uint8_t *)0,
                               w, lv3d->table, ax, cur_dy);
        fx_lv3d_hdf_energy_row_l1(s_yr, w, lv3d->y1d, cur_dy, acc_row);
    }

    /* Normalize 16x16 energy sums (32 px/cell -> << 3) to Q8 (0..65280) */
    {
        uint32_t full_gw = w >> 4;
        uint32_t full_gh = h >> 4;
        uint32_t by, bx;
        for (by = 0u; by < gh; ++by) {
            uint16_t *row = core + by * gw;
            if (by < full_gh) {
                for (bx = 0u; bx < full_gw; ++bx) {
                    uint32_t avg_q8 = (uint32_t)row[bx] << 3;
                    row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
                }
                for (; bx < gw; ++bx) {
                    uint32_t cnt = 2u * (w - (bx << 4));
                    uint32_t avg_q8 = ((uint32_t)row[bx] << 8) / (cnt ? cnt : 1u);
                    row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
                }
            } else {
                uint32_t y0 = by << 4;
                uint32_t row_cnt = (h - y0 + 7u) >> 3;
                if (row_cnt == 0u) row_cnt = 1u;
                for (bx = 0u; bx < gw; ++bx) {
                    uint32_t x0 = bx << 4;
                    uint32_t x1 = (x0 + 16u < w) ? (x0 + 16u) : w;
                    uint32_t cnt = row_cnt * (x1 - x0);
                    uint32_t avg_q8 = ((uint32_t)row[bx] << 8) / (cnt ? cnt : 1u);
                    row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
                }
            }
        }
    }

    /* Step 2: L1D-resident dual-scale IIR + soft-knee (uses q4_pad0 as sk_l1[257] before Step 3) */
    fx_run_hdf_dual_iir_l1(core, wide, q4_pad0, gw, gh, hdf_tier, k_core, k_wide);

    /* Step 3: Single main streaming pass (NV12 8x4 vertical chroma reuse + dy_even cache!) */
    if (is_nv12) {
        int8_t *dy_s0  = (int8_t *)(void *)(sc->wide + 10752u); /* wide[10752..12287] = 3,072 B free */
        int8_t *dy_s1  = dy_s0 + dy_stride;
        int8_t *dy_mid = dy_s1 + dy_stride;
        const int8_t *cur_dy_top = (const int8_t *)0;
        int top_ready = 0;

        y = 0u;
        if (h >= 6u) {
            if (cache_even) {
                cur_dy_top = dy_even;
            } else {
                fx_lv3d_chroma_row_8x2(s_y, s_uv, d_uv, w, lv3d->table, ax, dy_s0);
                cur_dy_top = dy_s0;
            }
            top_ready = 1;
            for (; y + 5u < h; y += 4u) {
                const uint8_t *s_yr0  = s_y + (uint64_t)y * ystride;
                const uint8_t *s_yr2  = s_yr0 + 2u * ystride;
                const uint8_t *s_yr4  = s_yr2 + 2u * ystride;
                const uint8_t *s_uvr2 = s_uv + (uint64_t)((y >> 1) + 2u) * uvstride;
                uint8_t *d_yr0  = d_y + (uint64_t)y * ystride;
                uint8_t *d_yr2  = d_yr0 + 2u * ystride;
                uint8_t *d_uvr0 = d_uv + (uint64_t)(y >> 1) * uvstride;
                uint8_t *d_uvr1 = d_uvr0 + uvstride;
                uint8_t *d_uvr2 = d_uvr1 + uvstride;
                const int8_t *cur_dy_bot;

                if (y + 6u < h) {
                    __builtin_prefetch(s_yr4 + ystride, 0, 1);
                    __builtin_prefetch(s_uvr2 + uvstride, 0, 1);
                }
                if (cache_even && ((y + 4u) & 7u) == 0u) {
                    cur_dy_bot = dy_even + (uint64_t)((y + 4u) >> 3) * dy_stride;
                } else {
                    int8_t *dst_dy = (cur_dy_top == dy_s0) ? dy_s1 : dy_s0;
                    fx_lv3d_chroma_row_8x2(s_yr4, s_uvr2, d_uvr2, w, lv3d->table, ax, dst_dy);
                    cur_dy_bot = dst_dy;
                }
                /* Interpolate middle row BEFORE LV Leak mutates d_uvr0! */
                fx_lv3d_interp_uv_dy_l1(d_uvr0, d_uvr2, d_uvr1, cur_dy_top, cur_dy_bot, dy_mid, w);
                fx_lv3d_hdf_finish_pair(p, core, gw, gh, y,      hdf_alpha, (uint8_t *)(void *)q4_pad0,
                                        cur_dy_top, s_yr0, d_yr0, d_uvr0, lk);
                fx_lv3d_hdf_finish_pair(p, core, gw, gh, y + 2u, hdf_alpha, (uint8_t *)(void *)q4_pad0,
                                        dy_mid, s_yr2, d_yr2, d_uvr1, lk);
                cur_dy_top = cur_dy_bot;
            }
        }
        for (; y + 1u < h; y += 2u) {
            const uint8_t *s_yr0 = s_y  + (uint64_t)y * ystride;
            const uint8_t *s_uvr = s_uv + (uint64_t)(y >> 1) * uvstride;
            uint8_t *d_yr0 = d_y  + (uint64_t)y * ystride;
            uint8_t *d_uvr = d_uv + (uint64_t)(y >> 1) * uvstride;
            const int8_t *cur_dy;

            if (top_ready) {
                cur_dy = cur_dy_top;
                top_ready = 0;
            } else if (cache_even && (y & 7u) == 0u) {
                cur_dy = dy_even + (uint64_t)(y >> 3) * dy_stride;
            } else {
                fx_lv3d_chroma_row_8x2(s_yr0, s_uvr, d_uvr, w, lv3d->table, ax, dy_buf);
                cur_dy = dy_buf;
            }
            fx_lv3d_hdf_finish_pair(p, core, gw, gh, y, hdf_alpha, (uint8_t *)(void *)q4_pad0,
                                    cur_dy, s_yr0, d_yr0, d_uvr, lk);
        }
        if ((h & 1u) != 0u) {
            uint32_t ly = h - 1u;
            const uint8_t *s_yr  = s_y  + (uint64_t)ly * ystride;
            const uint8_t *s_uvr = s_uv + (uint64_t)(ly >> 1) * uvstride;
            uint8_t *d_yr  = d_y  + (uint64_t)ly * ystride;
            uint8_t *d_uvr = d_uv + (uint64_t)(ly >> 1) * uvstride;
            const int8_t *cur_dy;

            if (top_ready) {
                cur_dy = cur_dy_top;
            } else if (cache_even && (ly & 7u) == 0u) {
                cur_dy = dy_even + (uint64_t)(ly >> 3) * dy_stride;
            } else {
                fx_lv3d_chroma_row_8x2(s_yr, s_uvr, d_uvr, w, lv3d->table, ax, dy_buf);
                cur_dy = dy_buf;
            }
            fx_build_hdf_row_q4_padded(core, gw, gh, ly, hdf_alpha, q4_pad0);
            fx_lv3d_y_hdf_row_l1(s_yr, d_yr, w, gw, lv3d->y1d, cur_dy, q4_pad0, ly);
            if (lk && ly >= lk->y_min && ly < lk->y_max) {
                fx_apply_lv_leak_single_l1(d_yr, p->is_bw ? (uint8_t *)0 : d_uvr,
                                           w, h, ly, lk, (uint8_t *)(void *)sc->tile_l1);
            }
            if (p->src_y_crop) {
                fx_dcache_clean_nodsb(d_yr, w);
                fx_dcache_clean_nodsb(d_uvr, w);
            } else {
                fx_dcache_clean_inv_nodsb(d_yr, w);
                fx_dcache_clean_inv_nodsb(d_uvr, w);
            }
        }
    } else {
        for (y = 0u; y < h; ++y) {
            const uint8_t *s_yr  = s_y  + (uint64_t)y * ystride;
            const uint8_t *s_uvr = s_uv + (uint64_t)y * uvstride;
            uint8_t *d_yr  = d_y  + (uint64_t)y * ystride;
            uint8_t *d_uvr = d_uv + (uint64_t)y * uvstride;
            const int8_t *cur_dy;

            if (y + 1u < h) {
                __builtin_prefetch(s_yr + ystride, 0, 1);
                __builtin_prefetch(s_uvr + uvstride, 0, 1);
            }
            if (cache_even && (y & 7u) == 0u) {
                cur_dy = dy_even + (uint64_t)(y >> 3) * dy_stride;
            } else {
                fx_lv3d_chroma_row_8x2(s_yr, s_uvr, d_uvr, w, lv3d->table, ax, dy_buf);
                cur_dy = dy_buf;
            }
            fx_build_hdf_row_q4_padded(core, gw, gh, y, hdf_alpha, q4_pad0);
            fx_lv3d_y_hdf_row_l1(s_yr, d_yr, w, gw, lv3d->y1d, cur_dy, q4_pad0, y);
            if (lk && y >= lk->y_min && y < lk->y_max) {
                fx_apply_lv_leak_single_l1(d_yr, p->is_bw ? (uint8_t *)0 : d_uvr,
                                           w, h, y, lk, (uint8_t *)(void *)sc->tile_l1);
            }
            if (p->src_y_crop) {
                fx_dcache_clean_nodsb(d_yr, w);
                fx_dcache_clean_nodsb(d_uvr, w);
            } else {
                fx_dcache_clean_inv_nodsb(d_yr, w);
                fx_dcache_clean_inv_nodsb(d_uvr, w);
            }
        }
    }
    fx_dsb_sy();
}

/* ---------------- True Single-Pass Streaming Fused 17^3 8x2 NEON 3D LUT + Mist ---------------- */

typedef struct {
    const uint8_t *y1d;
    const int8_t  *dy_buf;
    const uint8_t *row_bloom;
    uint32_t       cell_shift;
    int32_t        mist_alpha;
    int            is_black_mist;
} FxLv3dMistArgs;

static __attribute__((noinline)) void fx_lv3d_y_mist_s3_pair_l1(
    const uint8_t *s_yr0, uint8_t *d_yr0, uint32_t ystride, uint32_t w, const FxLv3dMistArgs *am)
{
    const uint8_t *s_yr1     = s_yr0 + ystride;
    uint8_t *d_yr1           = d_yr0 + ystride;
    const uint8_t *y1d       = am->y1d;
    const int8_t  *dy_buf    = am->dy_buf;
    const uint8_t *row_bloom = am->row_bloom;
    int32_t  mist_alpha      = am->mist_alpha;
    int      is_black_mist   = am->is_black_mist;
    int      is_half_white   = (!is_black_mist && mist_alpha == 128) ? 1 : 0;
    uint32_t keep_u32        = (uint32_t)(256 - mist_alpha);
    uint32_t x               = 0u;

#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint8_t k_wx8[8]  = { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u};
    static const uint8_t k_iwx8[8] = { 8u, 7u, 6u, 5u, 4u, 3u, 2u, 1u};
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t c64       = vdupq_n_u8(64u);
    const uint8x8_t v_wx8      = vld1_u8(k_wx8);
    const uint8x8_t v_iwx8     = vld1_u8(k_iwx8);
    const uint8x8_t v_alpha_u8 = vdup_n_u8((uint8_t)mist_alpha);
    const uint8x8_t v_keep_u8  = vdup_n_u8((uint8_t)keep_u32);

    for (; x + 16u <= w; x += 16u) {
        const uint8_t *anc = row_bloom + (x >> 3);
        uint8x16_t a  = vld1q_u8(s_yr0 + x);
        uint8x16_t b  = vld1q_u8(s_yr1 + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        uint8x16_t rb = vqtbl4q_u8(b0, b);
        a  = vsubq_u8(a, c64); b  = vsubq_u8(b, c64);
        ra = vqtbx4q_u8(ra, b1, a); rb = vqtbx4q_u8(rb, b1, b);
        a  = vsubq_u8(a, c64); b  = vsubq_u8(b, c64);
        ra = vqtbx4q_u8(ra, b2, a); rb = vqtbx4q_u8(rb, b2, b);
        a  = vsubq_u8(a, c64); b  = vsubq_u8(b, c64);
        ra = vqtbx4q_u8(ra, b3, a); rb = vqtbx4q_u8(rb, b3, b);
        {
            int8x8_t  d8  = vld1_s8(dy_buf + (x >> 1));
            int8x16_t d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
            ra = vsqaddq_u8(ra, d16);
            rb = vsqaddq_u8(rb, d16);
        }
        if (!(is_black_mist && (anc[0] | anc[1] | anc[2]) == 0u)) {
            uint8x8_t l = vdup_n_u8(anc[0]);
            uint8x8_t m = vdup_n_u8(anc[1]);
            uint8x8_t r = vdup_n_u8(anc[2]);
            uint16x8_t lo = vmlal_u8(vmull_u8(l, v_iwx8), m, v_wx8);
            uint16x8_t hi = vmlal_u8(vmull_u8(m, v_iwx8), r, v_wx8);
            uint8x16_t bloom = vrshrn_high_n_u16(vrshrn_n_u16(lo, 3), hi, 3);
            if (is_black_mist) {
                uint8x16_t inv0 = vmvnq_u8(ra), inv1 = vmvnq_u8(rb);
                uint16x8_t lo0 = vmull_u8(vget_low_u8(inv0), vget_low_u8(bloom));
                uint16x8_t hi0 = vmull_high_u8(inv0, bloom);
                uint16x8_t lo1 = vmull_u8(vget_low_u8(inv1), vget_low_u8(bloom));
                uint16x8_t hi1 = vmull_high_u8(inv1, bloom);
                ra = vqaddq_u8(ra, vuzp2q_u8(vreinterpretq_u8_u16(lo0), vreinterpretq_u8_u16(hi0)));
                rb = vqaddq_u8(rb, vuzp2q_u8(vreinterpretq_u8_u16(lo1), vreinterpretq_u8_u16(hi1)));
            } else if (is_half_white) {
                ra = vhaddq_u8(ra, bloom);
                rb = vhaddq_u8(rb, bloom);
            } else {
                uint16x8_t lo0 = vmlal_u8(vmull_u8(vget_low_u8(ra), v_keep_u8), vget_low_u8(bloom), v_alpha_u8);
                uint16x8_t hi0 = vmlal_u8(vmull_u8(vget_high_u8(ra), v_keep_u8), vget_high_u8(bloom), v_alpha_u8);
                uint16x8_t lo1 = vmlal_u8(vmull_u8(vget_low_u8(rb), v_keep_u8), vget_low_u8(bloom), v_alpha_u8);
                uint16x8_t hi1 = vmlal_u8(vmull_u8(vget_high_u8(rb), v_keep_u8), vget_high_u8(bloom), v_alpha_u8);
                ra = vcombine_u8(vrshrn_n_u16(lo0, 8), vrshrn_n_u16(hi0, 8));
                rb = vcombine_u8(vrshrn_n_u16(lo1, 8), vrshrn_n_u16(hi1, 8));
            }
        }
        vst1q_u8(d_yr0 + x, ra);
        vst1q_u8(d_yr1 + x, rb);
    }
#endif

    for (; x < w; ++x) {
        int8_t d = dy_buf[x >> 1];
        int32_t p0 = (int32_t)fx_lv3d_add_sat_u8(y1d[s_yr0[x]], d);
        int32_t p1 = (int32_t)fx_lv3d_add_sat_u8(y1d[s_yr1[x]], d);
        uint32_t bx0 = x >> 3, wx = x & 7u, iwx = 8u - wx;
        uint32_t bloom = ((uint32_t)row_bloom[bx0] * iwx +
                          (uint32_t)row_bloom[bx0 + 1u] * wx + 4u) >> 3;
        if (is_black_mist) {
            d_yr0[x] = fx_clamp_u8(bloom ? (p0 + (((255 - p0) * (int32_t)bloom) >> 8)) : p0);
            d_yr1[x] = fx_clamp_u8(bloom ? (p1 + (((255 - p1) * (int32_t)bloom) >> 8)) : p1);
        } else {
            d_yr0[x] = fx_clamp_u8((int32_t)(((uint32_t)p0 * keep_u32 + bloom * (uint32_t)mist_alpha + 128u) >> 8));
            d_yr1[x] = fx_clamp_u8((int32_t)(((uint32_t)p1 * keep_u32 + bloom * (uint32_t)mist_alpha + 128u) >> 8));
        }
    }
}

static __attribute__((noinline)) void fx_lv3d_y_mist_s3_row_l1(
    const uint8_t *s_yr, uint8_t *d_yr, uint32_t w, const FxLv3dMistArgs *am)
{
    const uint8_t *y1d       = am->y1d;
    const int8_t  *dy_buf    = am->dy_buf;
    const uint8_t *row_bloom = am->row_bloom;
    int32_t  mist_alpha      = am->mist_alpha;
    int      is_black_mist   = am->is_black_mist;
    int      is_half_white   = (!is_black_mist && mist_alpha == 128) ? 1 : 0;
    uint32_t keep_u32        = (uint32_t)(256 - mist_alpha);
    uint32_t x               = 0u;

#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint8_t k_wx8[8]  = { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u};
    static const uint8_t k_iwx8[8] = { 8u, 7u, 6u, 5u, 4u, 3u, 2u, 1u};
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t c64       = vdupq_n_u8(64u);
    const uint8x8_t v_wx8      = vld1_u8(k_wx8);
    const uint8x8_t v_iwx8     = vld1_u8(k_iwx8);
    const uint8x8_t v_alpha_u8 = vdup_n_u8((uint8_t)mist_alpha);
    const uint8x8_t v_keep_u8  = vdup_n_u8((uint8_t)keep_u32);

    for (; x + 16u <= w; x += 16u) {
        const uint8_t *anc = row_bloom + (x >> 3);
        uint8x16_t a  = vld1q_u8(s_yr + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b1, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b2, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b3, a);
        {
            int8x8_t  d8  = vld1_s8(dy_buf + (x >> 1));
            int8x16_t d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
            ra = vsqaddq_u8(ra, d16);
        }
        if (!(is_black_mist && (anc[0] | anc[1] | anc[2]) == 0u)) {
            __asm__ volatile("" : "+w"(ra));
            ra = fx_lv_mist16_neon(ra, anc, v_wx8, v_iwx8,
                                   is_black_mist, v_alpha_u8, v_keep_u8, is_half_white);
        }
        vst1q_u8(d_yr + x, ra);
    }
#endif

    for (; x < w; ++x) {
        int8_t d = dy_buf[x >> 1];
        int32_t p = (int32_t)fx_lv3d_add_sat_u8(y1d[s_yr[x]], d);
        uint32_t bx0 = x >> 3, wx = x & 7u, iwx = 8u - wx;
        uint32_t bloom = ((uint32_t)row_bloom[bx0] * iwx +
                          (uint32_t)row_bloom[bx0 + 1u] * wx + 4u) >> 3;
        d_yr[x] = is_black_mist
            ? fx_clamp_u8(bloom ? (p + (((255 - p) * (int32_t)bloom) >> 8)) : p)
            : fx_clamp_u8((int32_t)(((uint32_t)p * keep_u32 + bloom * (uint32_t)mist_alpha + 128u) >> 8));
    }
}

static __attribute__((noinline)) void fx_lv3d_y_mist_s4_pair_l1(
    const uint8_t *s_yr0, uint8_t *d_yr0, uint32_t ystride, uint32_t w,
    const uint8_t *rb0, const uint8_t *rb1, const FxLv3dMistArgs *am)
{
    const uint8_t *s_yr1   = s_yr0 + ystride;
    uint8_t *d_yr1         = d_yr0 + ystride;
    const uint8_t *y1d     = am->y1d;
    const int8_t  *dy_buf  = am->dy_buf;
    int32_t  mist_alpha    = am->mist_alpha;
    int      is_black_mist = am->is_black_mist;
    int      is_half_white = (!is_black_mist && mist_alpha == 128) ? 1 : 0;
    uint32_t keep_u32      = (uint32_t)(256 - mist_alpha);
    uint32_t x             = 0u;

#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint8_t k_wx16[16]  = { 0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u,
                                         8u,  9u, 10u, 11u, 12u, 13u, 14u, 15u};
    static const uint8_t k_iwx16[16] = {16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u,
                                         8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u};
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t v_wx16    = vld1q_u8(k_wx16);
    const uint8x16_t v_iwx16   = vld1q_u8(k_iwx16);
    const uint8x8_t v_alpha_u8 = vdup_n_u8((uint8_t)mist_alpha);
    const uint8x8_t v_keep_u8  = vdup_n_u8((uint8_t)keep_u32);

    for (; x + 16u <= w; x += 16u) {
        uint32_t bx = x >> 4;
        uint8_t a0 = rb0[bx], a1 = rb0[bx + 1u];
        uint8_t c0 = rb1[bx], c1 = rb1[bx + 1u];
        uint8x16_t a  = vld1q_u8(s_yr0 + x);
        uint8x16_t b  = vld1q_u8(s_yr1 + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        uint8x16_t rb = vqtbl4q_u8(b0, b);
        const uint8x16_t l_c64 = vdupq_n_u8(64u);
        a = vsubq_u8(a, l_c64); b = vsubq_u8(b, l_c64);
        __asm__ volatile("" : "+w"(a), "+w"(b));
        ra = vqtbx4q_u8(ra, b1, a); rb = vqtbx4q_u8(rb, b1, b);
        a = vsubq_u8(a, l_c64); b = vsubq_u8(b, l_c64);
        __asm__ volatile("" : "+w"(a), "+w"(b));
        ra = vqtbx4q_u8(ra, b2, a); rb = vqtbx4q_u8(rb, b2, b);
        a = vsubq_u8(a, l_c64); b = vsubq_u8(b, l_c64);
        ra = vqtbx4q_u8(ra, b3, a); rb = vqtbx4q_u8(rb, b3, b);
        {
            int8x8_t  d8  = vld1_s8(dy_buf + (x >> 1));
            int8x16_t d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
            ra = vsqaddq_u8(ra, d16);
            rb = vsqaddq_u8(rb, d16);
        }
        if (!(is_black_mist && (a0 | a1) == 0u)) {
            uint8x16_t bL = vdupq_n_u8(a0), bR = vdupq_n_u8(a1);
            uint16x8_t m_lo = vmlal_u8(vmull_u8(vget_low_u8(bL), vget_low_u8(v_iwx16)),
                                       vget_low_u8(bR), vget_low_u8(v_wx16));
            uint16x8_t m_hi = vmlal_high_u8(vmull_high_u8(bL, v_iwx16), bR, v_wx16);
            uint8x16_t bl   = vrshrn_high_n_u16(vrshrn_n_u16(m_lo, 4), m_hi, 4);
            if (is_black_mist) {
                uint8x16_t inv = vmvnq_u8(ra);
                uint16x8_t lo = vmull_u8(vget_low_u8(inv), vget_low_u8(bl));
                uint16x8_t hi = vmull_high_u8(inv, bl);
                ra = vqaddq_u8(ra, vuzp2q_u8(vreinterpretq_u8_u16(lo), vreinterpretq_u8_u16(hi)));
            } else if (is_half_white) {
                ra = vhaddq_u8(ra, bl);
            } else {
                uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(ra), v_keep_u8), vget_low_u8(bl), v_alpha_u8);
                uint16x8_t hi = vmlal_u8(vmull_u8(vget_high_u8(ra), v_keep_u8), vget_high_u8(bl), v_alpha_u8);
                ra = vcombine_u8(vrshrn_n_u16(lo, 8), vrshrn_n_u16(hi, 8));
            }
        }
        vst1q_u8(d_yr0 + x, ra);
        if (!(is_black_mist && (c0 | c1) == 0u)) {
            uint8x16_t bL = vdupq_n_u8(c0), bR = vdupq_n_u8(c1);
            uint16x8_t m_lo = vmlal_u8(vmull_u8(vget_low_u8(bL), vget_low_u8(v_iwx16)),
                                       vget_low_u8(bR), vget_low_u8(v_wx16));
            uint16x8_t m_hi = vmlal_high_u8(vmull_high_u8(bL, v_iwx16), bR, v_wx16);
            uint8x16_t bl   = vrshrn_high_n_u16(vrshrn_n_u16(m_lo, 4), m_hi, 4);
            if (is_black_mist) {
                uint8x16_t inv = vmvnq_u8(rb);
                uint16x8_t lo = vmull_u8(vget_low_u8(inv), vget_low_u8(bl));
                uint16x8_t hi = vmull_high_u8(inv, bl);
                rb = vqaddq_u8(rb, vuzp2q_u8(vreinterpretq_u8_u16(lo), vreinterpretq_u8_u16(hi)));
            } else if (is_half_white) {
                rb = vhaddq_u8(rb, bl);
            } else {
                uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(rb), v_keep_u8), vget_low_u8(bl), v_alpha_u8);
                uint16x8_t hi = vmlal_u8(vmull_u8(vget_high_u8(rb), v_keep_u8), vget_high_u8(bl), v_alpha_u8);
                rb = vcombine_u8(vrshrn_n_u16(lo, 8), vrshrn_n_u16(hi, 8));
            }
        }
        vst1q_u8(d_yr1 + x, rb);
    }
#endif

    for (; x < w; ++x) {
        int8_t d = dy_buf[x >> 1];
        int32_t p0 = (int32_t)fx_lv3d_add_sat_u8(y1d[s_yr0[x]], d);
        int32_t p1 = (int32_t)fx_lv3d_add_sat_u8(y1d[s_yr1[x]], d);
        uint32_t bx0 = x >> 4, wx = x & 15u, iwx = 16u - wx;
        uint32_t bl0 = ((uint32_t)rb0[bx0] * iwx + (uint32_t)rb0[bx0 + 1u] * wx + 8u) >> 4;
        uint32_t bl1 = ((uint32_t)rb1[bx0] * iwx + (uint32_t)rb1[bx0 + 1u] * wx + 8u) >> 4;
        if (is_black_mist) {
            d_yr0[x] = fx_clamp_u8(bl0 ? (p0 + (((255 - p0) * (int32_t)bl0) >> 8)) : p0);
            d_yr1[x] = fx_clamp_u8(bl1 ? (p1 + (((255 - p1) * (int32_t)bl1) >> 8)) : p1);
        } else {
            d_yr0[x] = fx_clamp_u8((int32_t)(((uint32_t)p0 * keep_u32 + bl0 * (uint32_t)mist_alpha + 128u) >> 8));
            d_yr1[x] = fx_clamp_u8((int32_t)(((uint32_t)p1 * keep_u32 + bl1 * (uint32_t)mist_alpha + 128u) >> 8));
        }
    }
}

static __attribute__((noinline)) void fx_lv3d_y_mist_s4_row_l1(
    const uint8_t *s_yr, uint8_t *d_yr, uint32_t w, const FxLv3dMistArgs *am)
{
    const uint8_t *y1d       = am->y1d;
    const int8_t  *dy_buf    = am->dy_buf;
    const uint8_t *row_bloom = am->row_bloom;
    int32_t  mist_alpha      = am->mist_alpha;
    int      is_black_mist   = am->is_black_mist;
    int      is_half_white   = (!is_black_mist && mist_alpha == 128) ? 1 : 0;
    uint32_t keep_u32        = (uint32_t)(256 - mist_alpha);
    uint32_t x               = 0u;

#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint8_t k_wx16[16]  = { 0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u,
                                         8u,  9u, 10u, 11u, 12u, 13u, 14u, 15u};
    static const uint8_t k_iwx16[16] = {16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u,
                                         8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u};
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t v_wx16    = vld1q_u8(k_wx16);
    const uint8x16_t v_iwx16   = vld1q_u8(k_iwx16);
    const uint8x8_t v_alpha_u8 = vdup_n_u8((uint8_t)mist_alpha);
    const uint8x8_t v_keep_u8  = vdup_n_u8((uint8_t)keep_u32);

    for (; x + 16u <= w; x += 16u) {
        uint32_t bx = x >> 4;
        uint8_t bL_u8 = row_bloom[bx], bR_u8 = row_bloom[bx + 1u];
        uint8x16_t a  = vld1q_u8(s_yr + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        const uint8x16_t l_c64 = vdupq_n_u8(64u);
        a = vsubq_u8(a, l_c64); __asm__ volatile("" : "+w"(a)); ra = vqtbx4q_u8(ra, b1, a);
        a = vsubq_u8(a, l_c64); __asm__ volatile("" : "+w"(a)); ra = vqtbx4q_u8(ra, b2, a);
        a = vsubq_u8(a, l_c64); ra = vqtbx4q_u8(ra, b3, a);
        {
            int8x8_t  d8  = vld1_s8(dy_buf + (x >> 1));
            int8x16_t d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
            ra = vsqaddq_u8(ra, d16);
        }
        if (!(is_black_mist && (bL_u8 | bR_u8) == 0u)) {
            uint8x16_t bL16 = vdupq_n_u8(bL_u8);
            uint8x16_t bR16 = vdupq_n_u8(bR_u8);
            uint16x8_t m_lo = vmlal_u8(vmull_u8(vget_low_u8(bL16), vget_low_u8(v_iwx16)),
                                       vget_low_u8(bR16), vget_low_u8(v_wx16));
            uint16x8_t m_hi = vmlal_high_u8(vmull_high_u8(bL16, v_iwx16), bR16, v_wx16);
            uint8x16_t bloom = vrshrn_high_n_u16(vrshrn_n_u16(m_lo, 4), m_hi, 4);
            if (is_black_mist) {
                uint8x16_t inv = vmvnq_u8(ra);
                uint16x8_t lo  = vmull_u8(vget_low_u8(inv), vget_low_u8(bloom));
                uint16x8_t hi  = vmull_high_u8(inv, bloom);
                ra = vqaddq_u8(ra, vuzp2q_u8(vreinterpretq_u8_u16(lo), vreinterpretq_u8_u16(hi)));
            } else if (is_half_white) {
                ra = vhaddq_u8(ra, bloom);
            } else {
                uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(ra), v_keep_u8), vget_low_u8(bloom), v_alpha_u8);
                uint16x8_t hi = vmlal_u8(vmull_u8(vget_high_u8(ra), v_keep_u8), vget_high_u8(bloom), v_alpha_u8);
                ra = vcombine_u8(vrshrn_n_u16(lo, 8), vrshrn_n_u16(hi, 8));
            }
        }
        vst1q_u8(d_yr + x, ra);
    }
#endif

    for (; x < w; ++x) {
        int8_t d = dy_buf[x >> 1];
        int32_t p = (int32_t)fx_lv3d_add_sat_u8(y1d[s_yr[x]], d);
        uint32_t bx0 = x >> 4, wx = x & 15u, iwx = 16u - wx;
        uint32_t bloom = ((uint32_t)row_bloom[bx0] * iwx +
                          (uint32_t)row_bloom[bx0 + 1u] * wx + 8u) >> 4;
        d_yr[x] = is_black_mist
            ? fx_clamp_u8(bloom ? (p + (((255 - p) * (int32_t)bloom) >> 8)) : p)
            : fx_clamp_u8((int32_t)(((uint32_t)p * keep_u32 + bloom * (uint32_t)mist_alpha + 128u) >> 8));
    }
}

typedef struct {
    const uint8_t   *src_y_crop;
    const uint8_t   *src_uv_crop;
    uint8_t         *dst_y_crop;
    uint8_t         *dst_uv_crop;
    const ZfLv3dLut *lv3d;
    const uint32_t  *ax;
    int8_t          *dy_even;
    int8_t          *dy_buf;
    uint32_t         w;
    uint32_t         h;
    uint32_t         ystride;
    uint32_t         uvstride;
    uint32_t         gw;
    uint32_t         cell_shift;
    uint32_t         dy_stride;
    int              is_nv12;
    int              is_black_mist;
    int              cache_even;
} FxMistBandCtx;

static __attribute__((noinline)) void fx_lv3d_mist_energy_row_l1(
    const uint8_t *yr, uint32_t w, const uint8_t *y1d,
    const int8_t *cur_dy, int is_black_mist, uint32_t cell_shift,
    uint16_t *out_row)
{
    uint32_t x = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
    const uint8x16x4_t b0 = vld1q_u8_x4(y1d +   0u);
    const uint8x16x4_t b1 = vld1q_u8_x4(y1d +  64u);
    const uint8x16x4_t b2 = vld1q_u8_x4(y1d + 128u);
    const uint8x16x4_t b3 = vld1q_u8_x4(y1d + 192u);
    const uint8x16_t c64   = vdupq_n_u8(64u);
    const uint8x16_t v_thr = vdupq_n_u8(FX_BLACK_MIST_THRESH);

    for (; x + 16u <= w; x += 16u) {
        uint8x16_t a  = vld1q_u8(yr + x);
        uint8x16_t ra = vqtbl4q_u8(b0, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b1, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b2, a);
        a  = vsubq_u8(a, c64); ra = vqtbx4q_u8(ra, b3, a);
        {
            int8x8_t  d8  = vld1_s8(cur_dy + (x >> 1));
            int8x16_t d16 = vcombine_s8(vzip1_s8(d8, d8), vzip2_s8(d8, d8));
            ra = vsqaddq_u8(ra, d16);
        }
        if (is_black_mist) {
            uint8x16_t d0 = vqsubq_u8(ra, v_thr);
            ra = vqaddq_u8(vqaddq_u8(d0, d0), d0);
        }
        if (cell_shift == 3u) {
            uint32_t cidx = x >> 3;
            out_row[cidx]      = (uint16_t)(out_row[cidx]      + vaddlv_u8(vget_low_u8(ra)));
            out_row[cidx + 1u] = (uint16_t)(out_row[cidx + 1u] + vaddlv_u8(vget_high_u8(ra)));
        } else {
            uint32_t cidx = x >> 4;
            out_row[cidx] = (uint16_t)(out_row[cidx] + vaddlvq_u8(ra));
        }
    }
#endif
    for (; x < w; ++x) {
        int8_t d = cur_dy[x >> 1];
        uint32_t p = (uint32_t)fx_lv3d_add_sat_u8(y1d[yr[x]], d);
        uint32_t val = p;
        if (is_black_mist) {
            if (p > FX_BLACK_MIST_THRESH) {
                uint32_t hi = (p - FX_BLACK_MIST_THRESH) * 3u;
                val = (hi > 255u) ? 255u : hi;
            } else {
                val = 0u;
            }
        }
        out_row[x >> cell_shift] = (uint16_t)(out_row[x >> cell_shift] + val);
    }
}

static __attribute__((noinline)) void fx_build_lv3d_mist_band_row(
    const FxMistBandCtx *mc, uint32_t by, uint16_t *out_row)
{
    uint32_t cell_shift    = mc->cell_shift;
    uint32_t cell_size     = 1u << cell_shift;
    uint32_t w             = mc->w;
    uint32_t gw            = mc->gw;
    uint32_t y0            = by << cell_shift;
    uint32_t y1            = y0 + cell_size;
    int      is_black_mist = mc->is_black_mist;
    const ZfLv3dLut *lv3d  = mc->lv3d;
    uint32_t yy, bx, row_cnt = 0u;
    if (y1 > mc->h) y1 = mc->h;
    for (bx = 0u; bx < gw; ++bx) out_row[bx] = 0u;

    /* Sample yy += 8u (100% aligned with dy_even y%8==0 cache -> 2x faster Step 1 & zero discarded gathers!) */
    for (yy = y0; yy < y1; yy += 8u) {
        const uint8_t *s_yr  = mc->src_y_crop  + (uint64_t)yy * mc->ystride;
        const uint8_t *s_uvr = mc->src_uv_crop + (uint64_t)(mc->is_nv12 ? (yy >> 1) : yy) * mc->uvstride;
        uint8_t *d_uvr       = mc->dst_uv_crop + (uint64_t)(mc->is_nv12 ? (yy >> 1) : yy) * mc->uvstride;
        int8_t *cur_dy       = (mc->cache_even && (yy & 7u) == 0u)
            ? (mc->dy_even + (uint64_t)(yy >> 3) * mc->dy_stride)
            : mc->dy_buf;
        row_cnt++;

        fx_lv3d_chroma_row_8x2(s_yr, s_uvr,
                               (mc->cache_even && (yy & 7u) == 0u) ? d_uvr : (uint8_t *)0,
                               w, lv3d->table, mc->ax, cur_dy);
        fx_lv3d_mist_energy_row_l1(s_yr, w, lv3d->y1d, cur_dy, is_black_mist, cell_shift, out_row);
    }

    if (row_cnt == 0u) row_cnt = 1u;
    {
        uint32_t full_gw = w >> cell_shift;
        if (cell_shift == 3u && row_cnt == 1u) {
            for (bx = 0u; bx < full_gw; ++bx) {
                uint32_t avg_q8 = (uint32_t)out_row[bx] << 5;
                out_row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        } else if (cell_shift == 4u && row_cnt == 2u) {
            for (bx = 0u; bx < full_gw; ++bx) {
                uint32_t avg_q8 = (uint32_t)out_row[bx] << 3;
                out_row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        } else {
            uint32_t cnt = row_cnt * cell_size;
            for (bx = 0u; bx < full_gw; ++bx) {
                uint32_t avg_q8 = ((uint32_t)out_row[bx] << 8) / cnt;
                out_row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        }
        for (bx = full_gw; bx < gw; ++bx) {
            uint32_t x0 = bx << cell_shift;
            uint32_t cnt = row_cnt * (w - x0);
            uint32_t avg_q8 = ((uint32_t)out_row[bx] << 8) / (cnt ? cnt : 1u);
            out_row[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
        }
    }

    if (gw > 1u) {
        uint32_t pass;
        for (pass = 0u; pass < 2u; ++pass) {
            uint32_t prev = (uint32_t)out_row[0];
            uint32_t i = 0u;
#if defined(__aarch64__) && defined(__ARM_NEON)
            uint16x8_t left = vdupq_n_u16((uint16_t)prev);
            for (; i + 8u < gw; i += 8u) {
                uint16x8_t cur   = vld1q_u16(out_row + i);
                uint16x8_t right = vld1q_u16(out_row + i + 1u);
                uint16x8_t sides = vhaddq_u16(vextq_u16(left, cur, 7), right);
                vst1q_u16(out_row + i, vrhaddq_u16(sides, cur));
                left = cur;
            }
            prev = vgetq_lane_u16(left, 7);
#endif
            for (; i < gw; ++i) {
                uint32_t cur = (uint32_t)out_row[i];
                uint32_t nxt = (i + 1u < gw) ? (uint32_t)out_row[i + 1u] : cur;
                out_row[i] = (uint16_t)((prev + (cur << 1) + nxt + 2u) >> 2);
                prev = cur;
            }
        }
    }
}

static __attribute__((noinline)) void fx_build_mist_row_u8(
    const uint8_t *vgrid, uint32_t gw, uint32_t gh,
    uint32_t y, uint32_t cell_shift, int is_black_mist, uint32_t mist_alpha,
    uint8_t *row_bloom)
{
    uint32_t cell_size = 1u << cell_shift;
    uint32_t by0 = y >> cell_shift;
    uint32_t by1, wy, iwy, col = 0u, bx;
    uint32_t v_shift = cell_shift;
    uint32_t v_round = 1u << (v_shift - 1u);
    const uint8_t *vr0, *vr1;

    if (by0 >= gh - 1u) {
        by0 = gh - 1u; by1 = gh - 1u; wy = 0u; iwy = cell_size;
    } else {
        by1 = by0 + 1u;
        wy  = y & (cell_size - 1u);
        iwy = cell_size - wy;
    }
    vr0 = vgrid + by0 * gw;
    vr1 = vgrid + by1 * gw;

#if defined(__aarch64__) && defined(__ARM_NEON)
    {
        const uint8x8_t v_wy       = vdup_n_u8((uint8_t)wy);
        const uint8x8_t v_iwy      = vdup_n_u8((uint8_t)iwy);
        const uint8x8_t v_alpha_u8 = vdup_n_u8((uint8_t)mist_alpha);
        if (cell_shift == 3u) {
            for (; col + 16u <= gw; col += 16u) {
                uint8x16_t a = vld1q_u8(vr0 + col), b = vld1q_u8(vr1 + col);
                uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(a), v_iwy), vget_low_u8(b), v_wy);
                uint16x8_t hi = vmlal_u8(vmull_u8(vget_high_u8(a), v_iwy), vget_high_u8(b), v_wy);
                uint8x16_t v  = vrshrn_high_n_u16(vrshrn_n_u16(lo, 3), hi, 3);
                if (is_black_mist) {
                    v = vcombine_u8(vrshrn_n_u16(vmull_u8(vget_low_u8(v), v_alpha_u8), 8),
                                    vrshrn_n_u16(vmull_u8(vget_high_u8(v), v_alpha_u8), 8));
                }
                vst1q_u8(row_bloom + col, v);
            }
        } else {
            for (; col + 16u <= gw; col += 16u) {
                uint8x16_t a = vld1q_u8(vr0 + col), b = vld1q_u8(vr1 + col);
                uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(a), v_iwy), vget_low_u8(b), v_wy);
                uint16x8_t hi = vmlal_u8(vmull_u8(vget_high_u8(a), v_iwy), vget_high_u8(b), v_wy);
                uint8x16_t v  = vrshrn_high_n_u16(vrshrn_n_u16(lo, 4), hi, 4);
                if (is_black_mist) {
                    v = vcombine_u8(vrshrn_n_u16(vmull_u8(vget_low_u8(v), v_alpha_u8), 8),
                                    vrshrn_n_u16(vmull_u8(vget_high_u8(v), v_alpha_u8), 8));
                }
                vst1q_u8(row_bloom + col, v);
            }
        }
    }
#endif
    for (bx = col; bx < gw; ++bx) {
        uint32_t v = ((uint32_t)vr0[bx] * iwy + (uint32_t)vr1[bx] * wy + v_round) >> v_shift;
        if (v > 255u) v = 255u;
        if (is_black_mist) v = (v * mist_alpha + 128u) >> 8;
        row_bloom[bx] = (uint8_t)v;
    }
    row_bloom[gw]      = row_bloom[gw - 1u];
    row_bloom[gw + 1u] = row_bloom[gw - 1u];
}

static __attribute__((noinline)) void fx_build_mist_row_u8_pair(
    const uint8_t *vgrid, uint32_t gw, uint32_t gh,
    uint32_t y_even, uint32_t cell_shift, int is_black_mist, uint32_t mist_alpha,
    uint8_t *row_bloom)
{
    uint32_t cell_size2 = 1u << (cell_shift + 1u);
    uint32_t by0 = y_even >> cell_shift;
    uint32_t by1, wy, iwy, col = 0u, bx;
    uint32_t v_shift = cell_shift + 1u;
    uint32_t v_round = 1u << (v_shift - 1u);
    const uint8_t *vr0, *vr1;

    if (by0 >= gh - 1u) {
        by0 = gh - 1u; by1 = gh - 1u; wy = 0u; iwy = cell_size2;
    } else {
        by1 = by0 + 1u;
        wy  = ((y_even & ((1u << cell_shift) - 1u)) << 1) + 1u;
        iwy = cell_size2 - wy;
    }
    vr0 = vgrid + by0 * gw;
    vr1 = vgrid + by1 * gw;

#if defined(__aarch64__) && defined(__ARM_NEON)
    if (cell_shift == 3u) {
        const uint8x8_t v_wy       = vdup_n_u8((uint8_t)wy);
        const uint8x8_t v_iwy      = vdup_n_u8((uint8_t)iwy);
        const uint8x8_t v_alpha_u8 = vdup_n_u8((uint8_t)mist_alpha);
        for (; col + 16u <= gw; col += 16u) {
            uint8x16_t a = vld1q_u8(vr0 + col), b = vld1q_u8(vr1 + col);
            uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(a), v_iwy), vget_low_u8(b), v_wy);
            uint16x8_t hi = vmlal_u8(vmull_u8(vget_high_u8(a), v_iwy), vget_high_u8(b), v_wy);
            uint8x16_t v  = vrshrn_high_n_u16(vrshrn_n_u16(lo, 4), hi, 4);
            if (is_black_mist) {
                v = vcombine_u8(vrshrn_n_u16(vmull_u8(vget_low_u8(v), v_alpha_u8), 8),
                                vrshrn_n_u16(vmull_u8(vget_high_u8(v), v_alpha_u8), 8));
            }
            vst1q_u8(row_bloom + col, v);
        }
    }
#endif
    for (bx = col; bx < gw; ++bx) {
        uint32_t v = ((uint32_t)vr0[bx] * iwy + (uint32_t)vr1[bx] * wy + v_round) >> v_shift;
        if (v > 255u) v = 255u;
        if (is_black_mist) v = (v * mist_alpha + 128u) >> 8;
        row_bloom[bx] = (uint8_t)v;
    }
    row_bloom[gw]      = row_bloom[gw - 1u];
    row_bloom[gw + 1u] = row_bloom[gw - 1u];
}

static __attribute__((noinline)) void fx_lv3d_mist_finish_pair(
    const ZfLvFrameParams *p, const FxMistBandCtx *mc, const uint8_t *vgrid, uint32_t gh,
    uint32_t y, int32_t mist_alpha, uint8_t *rb0, uint8_t *rb1,
    FxLv3dMistArgs *am, const int8_t *cur_dy,
    const uint8_t *s_yr0, uint8_t *d_yr0, uint8_t *d_uvr, const ZfLvLeakCache *lk)
{
    uint8_t *d_yr1 = d_yr0 + mc->ystride;
    am->dy_buf = cur_dy;
    if (mc->cell_shift == 3u) {
        fx_build_mist_row_u8_pair(vgrid, mc->gw, gh, y, 3u, mc->is_black_mist, (uint32_t)mist_alpha, rb0);
        am->row_bloom = rb0;
        fx_lv3d_y_mist_s3_pair_l1(s_yr0, d_yr0, mc->ystride, mc->w, am);
    } else {
        fx_build_mist_row_u8(vgrid, mc->gw, gh, y,      mc->cell_shift, mc->is_black_mist, (uint32_t)mist_alpha, rb0);
        fx_build_mist_row_u8(vgrid, mc->gw, gh, y + 1u, mc->cell_shift, mc->is_black_mist, (uint32_t)mist_alpha, rb1);
        fx_lv3d_y_mist_s4_pair_l1(s_yr0, d_yr0, mc->ystride, mc->w, rb0, rb1, am);
    }
    if (lk && y + 1u >= lk->y_min && y < lk->y_max) {
        fx_apply_lv_leak_pair_l1(d_yr0, d_yr1, p->is_bw ? (uint8_t *)0 : d_uvr,
                                 mc->w, mc->h, y, lk, (uint8_t *)(void *)p->hdf_scratch->tile_l1);
    }
    if (p->src_y_crop) {
        fx_dcache_clean_nodsb(d_yr0, mc->w);
        fx_dcache_clean_nodsb(d_yr1, mc->w);
        fx_dcache_clean_nodsb(d_uvr, mc->w);
    } else {
        fx_dcache_clean_inv_nodsb(d_yr0, mc->w);
        fx_dcache_clean_inv_nodsb(d_yr1, mc->w);
        fx_dcache_clean_inv_nodsb(d_uvr, mc->w);
    }
}

static __attribute__((noinline)) void fx_lv3d_mist_fused_frame(
    const ZfLvFrameParams *p, uint32_t cell_shift,
    int is_black_mist, int32_t mist_alpha,
    const ZfLvLeakCache *lk)
{
    const uint8_t *s_y  = p->src_y_crop  ? p->src_y_crop  : p->y_crop;
    const uint8_t *s_uv = p->src_uv_crop ? p->src_uv_crop : p->uv_crop;
    uint8_t *d_y  = p->y_crop;
    uint8_t *d_uv = p->uv_crop;
    uint32_t w = p->w, h = p->h;
    uint32_t cell_size = 1u << cell_shift;
    uint32_t gw = (w + cell_size - 1u) >> cell_shift;
    uint32_t gh = (h + cell_size - 1u) >> cell_shift;
    int is_nv12 = (int)p->is_nv12;
    uint32_t uv_rows = is_nv12 ? ((h + 1u) >> 1) : h;
    uint32_t dy_stride = (((w + 1u) >> 1) + 7u) & ~7u;
    uint32_t core_bytes_aligned = ((gw * gh) + 15u) & ~15u;
    uint32_t even_rows = (h + 7u) >> 3;
    ZfHdfScratch *sc = p->hdf_scratch;
    uint8_t *vgrid, *rb0, *rb1;
    uint16_t *hbase;
    FxLv3dMistArgs *am;
    FxMistBandCtx *mc;
    uint32_t by, y;

    if (!s_y || !s_uv || !d_y || !d_uv || !p->lv3d || !sc || w < 2u || w > 2048u || h < 2u || h > 1536u ||
        (cell_shift != 3u && cell_shift != 4u) || gw == 0u || gw > 256u || gh == 0u || gh > 192u ||
        (uint64_t)gw * (uint64_t)gh > (uint64_t)sizeof(sc->core)) {
        return;
    }

    /* Opt 2: Compact uint8_t vgrid + contiguous core+wide[0..9215] (96,256 B) enables
     * cache_even=1 on BOTH EVF 1280x960 (96,000 B) and LCD 1024x682 (55,040 B)! */
    vgrid = (uint8_t *)(void *)sc->core;
    rb0   = (uint8_t *)(void *)sc->row_bloom_q4;
    rb1   = rb0 + 260u;
    hbase = sc->wide + 9728u;
    am    = (FxLv3dMistArgs *)(void *)(sc->wide + 10496u);
    mc    = (FxMistBandCtx *)(void *)(sc->wide + 10560u);

    mc->src_y_crop    = s_y;
    mc->src_uv_crop   = s_uv;
    mc->dst_y_crop    = d_y;
    mc->dst_uv_crop   = d_uv;
    mc->lv3d          = p->lv3d;
    mc->ax            = (uint32_t *)(void *)(sc->wide + 10752u);
    mc->dy_buf        = (int8_t *)(void *)(sc->wide + 9216u);
    mc->dy_even       = (int8_t *)(void *)(vgrid + core_bytes_aligned);
    mc->w             = w;
    mc->h             = h;
    mc->ystride       = p->ystride;
    mc->uvstride      = p->uvstride;
    mc->gw            = gw;
    mc->cell_shift    = cell_shift;
    mc->dy_stride     = dy_stride;
    mc->is_nv12       = is_nv12;
    mc->is_black_mist = is_black_mist;
    mc->cache_even    = (((uint64_t)core_bytes_aligned +
                          (uint64_t)even_rows * (uint64_t)dy_stride) <=
                         ((uint64_t)sizeof(sc->core) + 9216ull * 2ull)) ? 1 : 0;

    am->y1d           = p->lv3d->y1d;
    am->cell_shift    = cell_shift;
    am->mist_alpha    = mist_alpha;
    am->is_black_mist = is_black_mist;

    fx_lv3d_init_axis_l1((uint32_t *)(void *)(sc->wide + 10752u));

    for (y = 0u; y < h; ++y) {
        fx_dcache_inv_nodsb(s_y + (uint64_t)y * p->ystride, w);
    }
    for (y = 0u; y < uv_rows; ++y) {
        fx_dcache_inv_nodsb(s_uv + (uint64_t)y * p->uvstride, w);
    }
    fx_dsb_sy();

    /* Step 1: L2-resident compact uint8_t Mist bloom grid pre-pass (+ caches dy_even on y%8==0!) */
    fx_build_lv3d_mist_band_row(mc, 0u, hbase);
    if (gh > 1u) {
        fx_build_lv3d_mist_band_row(mc, 1u, hbase + 256u);
    } else {
        uint32_t bx;
        for (bx = 0u; bx < gw; ++bx) hbase[256u + bx] = hbase[bx];
    }
    fx_vblur_row_u8(hbase, hbase, hbase + 256u, gw, vgrid);

    for (by = 0u; by + 1u < gh; ++by) {
        uint16_t *r_cur  = hbase + (by % 3u) * 256u;
        uint16_t *r_next = hbase + ((by + 1u) % 3u) * 256u;
        uint16_t *r_n2   = hbase + ((by + 2u) % 3u) * 256u;
        if (by + 2u < gh) {
            fx_build_lv3d_mist_band_row(mc, by + 2u, r_n2);
            fx_vblur_row_u8(r_cur, r_next, r_n2, gw, vgrid + (by + 1u) * gw);
        } else {
            fx_vblur_row_u8(r_cur, r_next, r_next, gw, vgrid + (by + 1u) * gw);
        }
    }

    /* Step 2: Single main streaming pass (NV12 8x4 vertical chroma reuse + dy_even cache!) */
    if (mc->is_nv12) {
        /* After Step 1 finishes vgrid, wide[9216..10495] (2,560 B) is 100% free (< am at 10496). */
        int use_8x4 = (mc->h >= 6u && mc->dy_stride <= 848u) ? 1 : 0;
        int8_t *dy_s0  = (int8_t *)(void *)(sc->wide + 9216u);
        int8_t *dy_s1  = dy_s0 + mc->dy_stride;
        int8_t *dy_mid = dy_s1 + mc->dy_stride;
        const int8_t *cur_dy_top = (const int8_t *)0;
        int top_ready = 0;

        y = 0u;
        if (use_8x4) {
            if (mc->cache_even) {
                cur_dy_top = mc->dy_even;
            } else {
                fx_lv3d_chroma_row_8x2(s_y, s_uv, d_uv,
                                       mc->w, mc->lv3d->table, mc->ax, dy_s0);
                cur_dy_top = dy_s0;
            }
            top_ready = 1;
            for (; y + 5u < mc->h; y += 4u) {
                const uint8_t *s_yr0  = s_y + (uint64_t)y * mc->ystride;
                const uint8_t *s_yr2  = s_yr0 + 2u * mc->ystride;
                const uint8_t *s_yr4  = s_yr2 + 2u * mc->ystride;
                const uint8_t *s_uvr2 = s_uv + (uint64_t)((y >> 1) + 2u) * mc->uvstride;
                uint8_t *d_yr0  = d_y + (uint64_t)y * mc->ystride;
                uint8_t *d_yr2  = d_yr0 + 2u * mc->ystride;
                uint8_t *d_uvr0 = d_uv + (uint64_t)(y >> 1) * mc->uvstride;
                uint8_t *d_uvr1 = d_uvr0 + mc->uvstride;
                uint8_t *d_uvr2 = d_uvr1 + mc->uvstride;
                const int8_t *cur_dy_bot;

                if (y + 6u < mc->h) {
                    __builtin_prefetch(s_yr4 + mc->ystride, 0, 1);
                    __builtin_prefetch(s_uvr2 + mc->uvstride, 0, 1);
                }
                if (mc->cache_even && ((y + 4u) & 7u) == 0u) {
                    cur_dy_bot = mc->dy_even + (uint64_t)((y + 4u) >> 3) * mc->dy_stride;
                } else {
                    int8_t *dst_dy = (cur_dy_top == dy_s0) ? dy_s1 : dy_s0;
                    fx_lv3d_chroma_row_8x2(s_yr4, s_uvr2, d_uvr2, mc->w, mc->lv3d->table, mc->ax, dst_dy);
                    cur_dy_bot = dst_dy;
                }
                /* Interpolate middle row BEFORE LV Leak mutates d_uvr0! */
                fx_lv3d_interp_uv_dy_l1(d_uvr0, d_uvr2, d_uvr1, cur_dy_top, cur_dy_bot, dy_mid, mc->w);
                fx_lv3d_mist_finish_pair(p, mc, vgrid, gh, y,      mist_alpha, rb0, rb1, am,
                                         cur_dy_top, s_yr0, d_yr0, d_uvr0, lk);
                fx_lv3d_mist_finish_pair(p, mc, vgrid, gh, y + 2u, mist_alpha, rb0, rb1, am,
                                         dy_mid, s_yr2, d_yr2, d_uvr1, lk);
                cur_dy_top = cur_dy_bot;
            }
        }
        for (; y + 1u < mc->h; y += 2u) {
            const uint8_t *s_yr0 = s_y  + (uint64_t)y * mc->ystride;
            const uint8_t *s_uvr = s_uv + (uint64_t)(y >> 1) * mc->uvstride;
            uint8_t *d_yr0 = d_y  + (uint64_t)y * mc->ystride;
            uint8_t *d_uvr = d_uv + (uint64_t)(y >> 1) * mc->uvstride;
            const int8_t *cur_dy;

            if (top_ready) {
                cur_dy = cur_dy_top;
                top_ready = 0;
            } else if (mc->cache_even && (y & 7u) == 0u) {
                cur_dy = mc->dy_even + (uint64_t)(y >> 3) * mc->dy_stride;
            } else {
                fx_lv3d_chroma_row_8x2(s_yr0, s_uvr, d_uvr, mc->w, mc->lv3d->table, mc->ax, mc->dy_buf);
                cur_dy = mc->dy_buf;
            }
            fx_lv3d_mist_finish_pair(p, mc, vgrid, gh, y, mist_alpha, rb0, rb1, am,
                                     cur_dy, s_yr0, d_yr0, d_uvr, lk);
        }
        if ((mc->h & 1u) != 0u) {
            uint32_t ly = mc->h - 1u;
            const uint8_t *s_yr  = s_y  + (uint64_t)ly * mc->ystride;
            const uint8_t *s_uvr = s_uv + (uint64_t)(ly >> 1) * mc->uvstride;
            uint8_t *d_yr  = d_y  + (uint64_t)ly * mc->ystride;
            uint8_t *d_uvr = d_uv + (uint64_t)(ly >> 1) * mc->uvstride;
            const int8_t *cur_dy;

            if (top_ready) {
                cur_dy = cur_dy_top;
            } else if (mc->cache_even && (ly & 7u) == 0u) {
                cur_dy = mc->dy_even + (uint64_t)(ly >> 3) * mc->dy_stride;
            } else {
                fx_lv3d_chroma_row_8x2(s_yr, s_uvr, d_uvr, mc->w, mc->lv3d->table, mc->ax, mc->dy_buf);
                cur_dy = mc->dy_buf;
            }
            fx_build_mist_row_u8(vgrid, mc->gw, gh, ly, mc->cell_shift, is_black_mist, (uint32_t)mist_alpha, rb0);
            am->dy_buf    = cur_dy;
            am->row_bloom = rb0;
            if (mc->cell_shift == 3u) fx_lv3d_y_mist_s3_row_l1(s_yr, d_yr, mc->w, am);
            else                      fx_lv3d_y_mist_s4_row_l1(s_yr, d_yr, mc->w, am);
            if (lk && ly >= lk->y_min && ly < lk->y_max) {
                fx_apply_lv_leak_single_l1(d_yr, p->is_bw ? (uint8_t *)0 : d_uvr,
                                           mc->w, mc->h, ly, lk, (uint8_t *)(void *)sc->tile_l1);
            }
            if (p->src_y_crop) {
                fx_dcache_clean_nodsb(d_yr, mc->w);
                fx_dcache_clean_nodsb(d_uvr, mc->w);
            } else {
                fx_dcache_clean_inv_nodsb(d_yr, mc->w);
                fx_dcache_clean_inv_nodsb(d_uvr, mc->w);
            }
        }
    } else {
        for (y = 0u; y < mc->h; ++y) {
            const uint8_t *s_yr  = s_y  + (uint64_t)y * mc->ystride;
            const uint8_t *s_uvr = s_uv + (uint64_t)y * mc->uvstride;
            uint8_t *d_yr  = d_y  + (uint64_t)y * mc->ystride;
            uint8_t *d_uvr = d_uv + (uint64_t)y * mc->uvstride;
            const int8_t *cur_dy;

            if (y + 1u < mc->h) {
                __builtin_prefetch(s_yr + mc->ystride, 0, 1);
                __builtin_prefetch(s_uvr + mc->uvstride, 0, 1);
            }
            if (mc->cache_even && (y & 7u) == 0u) {
                cur_dy = mc->dy_even + (uint64_t)(y >> 3) * mc->dy_stride;
            } else {
                fx_lv3d_chroma_row_8x2(s_yr, s_uvr, d_uvr, mc->w, mc->lv3d->table, mc->ax, mc->dy_buf);
                cur_dy = mc->dy_buf;
            }
            fx_build_mist_row_u8(vgrid, mc->gw, gh, y, mc->cell_shift, is_black_mist, (uint32_t)mist_alpha, rb0);
            am->dy_buf    = cur_dy;
            am->row_bloom = rb0;
            if (mc->cell_shift == 3u) fx_lv3d_y_mist_s3_row_l1(s_yr, d_yr, mc->w, am);
            else                      fx_lv3d_y_mist_s4_row_l1(s_yr, d_yr, mc->w, am);
            if (lk && y >= lk->y_min && y < lk->y_max) {
                fx_apply_lv_leak_single_l1(d_yr, p->is_bw ? (uint8_t *)0 : d_uvr,
                                           mc->w, mc->h, y, lk, (uint8_t *)(void *)sc->tile_l1);
            }
            if (p->src_y_crop) {
                fx_dcache_clean_nodsb(d_yr, mc->w);
                fx_dcache_clean_nodsb(d_uvr, mc->w);
            } else {
                fx_dcache_clean_inv_nodsb(d_yr, mc->w);
                fx_dcache_clean_inv_nodsb(d_uvr, mc->w);
            }
        }
    }
    fx_dsb_sy();
}

static FX_COLD void fx_decode_modes(uint32_t modes_shift, int *use_mist, int *is_black_mist,
                            int *use_hdf, uint32_t *hdf_tier, int32_t *mist_alpha,
                            int32_t *k_core, int32_t *k_wide,
                            int *use_grain, int *is_hp5, int32_t *grain_amp)
{
    uint32_t mist_mode  = modes_shift & 0xffu;
    uint32_t grain_mode = (modes_shift >> 8) & 0xffu;
    *use_hdf       = ZF_PHOTO_FX_MIST_IS_HDF(mist_mode) ? 1 : 0;
    *use_mist      = (mist_mode != ZF_PHOTO_FX_MIST_OFF && mist_mode <= ZF_PHOTO_FX_MIST_MAX) ? 1 : 0;
    *is_black_mist = (mist_mode >= ZF_PHOTO_FX_MIST_BLACK_20) ? 1 : 0;
    *hdf_tier = 0u; *mist_alpha = 0; *k_core = 0; *k_wide = 0;
    switch (mist_mode) {
    case ZF_PHOTO_FX_MIST_WHITE_20: *mist_alpha = 51;  break;
    case ZF_PHOTO_FX_MIST_WHITE_35: *mist_alpha = 90;  break;
    case ZF_PHOTO_FX_MIST_WHITE_50: *mist_alpha = 128; break;
    case ZF_PHOTO_FX_MIST_BLACK_20: *mist_alpha = 90;  break;
    case ZF_PHOTO_FX_MIST_BLACK_35: *mist_alpha = 155; break;
    case ZF_PHOTO_FX_MIST_BLACK_50: *mist_alpha = 220; break;
    case ZF_PHOTO_FX_MIST_HDF_LO:   *hdf_tier = 0u; *k_core = 260; *k_wide = 420;  *mist_alpha = 212; break;
    case ZF_PHOTO_FX_MIST_HDF_MD:   *hdf_tier = 1u; *k_core = 440; *k_wide = 820;  *mist_alpha = 232; break;
    case ZF_PHOTO_FX_MIST_HDF_HI:   *hdf_tier = 2u; *k_core = 680; *k_wide = 1440; *mist_alpha = 246; break;
    default: break;
    }
    *use_grain = (grain_mode != ZF_PHOTO_FX_GRAIN_OFF && grain_mode <= ZF_PHOTO_FX_GRAIN_MAX) ? 1 : 0;
    *is_hp5    = (grain_mode >= ZF_PHOTO_FX_GRAIN_HP5_LO) ? 1 : 0;
    *grain_amp = 0;
    switch (grain_mode) {
    case ZF_PHOTO_FX_GRAIN_FUJI_LO: *grain_amp = 10; break;
    case ZF_PHOTO_FX_GRAIN_FUJI_MD: *grain_amp = 18; break;
    case ZF_PHOTO_FX_GRAIN_FUJI_HI: *grain_amp = 28; break;
    case ZF_PHOTO_FX_GRAIN_HP5_LO:  *grain_amp = 14; break;
    case ZF_PHOTO_FX_GRAIN_HP5_MD:  *grain_amp = 24; break;
    case ZF_PHOTO_FX_GRAIN_HP5_HI:  *grain_amp = 38; break;
    default: break;
    }
}

void zf_photo_fx_apply_y_plane_shift(
    uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t stride,
    uint32_t modes_shift, uint32_t seed, ZfHdfScratch *hdf_scratch)
{
    uint32_t cell_shift = (modes_shift >> 16) & 0xffu;
    int use_mist, is_black_mist, use_hdf, use_grain, is_hp5;
    uint32_t hdf_tier;
    int32_t mist_alpha, k_core, k_wide, grain_amp;

    if (!y_buf || !hdf_scratch || w == 0u || h == 0u || stride < w) return;
    fx_decode_modes(modes_shift, &use_mist, &is_black_mist, &use_hdf, &hdf_tier,
                    &mist_alpha, &k_core, &k_wide, &use_grain, &is_hp5, &grain_amp);
    if (!use_mist && !use_grain) return;
    if (use_hdf) {
        fx_apply_hdf_iir_and_blend(y_buf, w, h, stride, cell_shift, hdf_tier,
                                   k_core, k_wide, mist_alpha,
                                   use_grain, is_hp5, grain_amp, seed, hdf_scratch, 0, 0);
    } else if (!use_mist) {
        fx_apply_grain_only_fast(y_buf, w, h, stride, is_hp5, grain_amp, seed, 0, hdf_scratch);
    } else if (use_grain) {
        fx_apply_mist_fast(y_buf, w, h, stride, cell_shift, is_black_mist, mist_alpha,
                           2, hdf_scratch);
        fx_apply_grain_only_fast(y_buf, w, h, stride, is_hp5, grain_amp, seed, 1, hdf_scratch);
    } else {
        fx_apply_mist_fast(y_buf, w, h, stride, cell_shift, is_black_mist, mist_alpha,
                           0, hdf_scratch);
    }
}

static void fx_build_lv_leak_cache(ZfLvLeakCache *lk, uint32_t leak_tier, uint32_t leak_seed,
                                   uint32_t is_bw, uint32_t w, uint32_t h, ZfHdfScratch *sc);
static void fx_apply_lv_cached_leak(const ZfLvFrameParams *p, const ZfLvLeakCache *lk,
                                    int inv_y, int inv_uv);

void zf_photo_fx_apply_lv_frame(const ZfLvFrameParams *p)
{
    int use_mist, is_black_mist, use_hdf, use_grain, is_hp5;
    int do_leak;
    const ZfLvLeakCache *lk_active = (const ZfLvLeakCache *)0;
    uint32_t hdf_tier, cell_shift;
    int32_t mist_alpha, k_core, k_wide, grain_amp;

    if (!p || !p->hdf_scratch || p->w == 0u || p->h == 0u) return;
    do_leak = (p->lv_leak != (ZfLvLeakCache *)0 &&
               p->leak_tier >= ZF_PHOTO_FX_LEAK_SOFT &&
               p->leak_tier <= ZF_PHOTO_FX_LEAK_RETRO &&
               p->leak_seed != 0u) ? 1 : 0;
    if (do_leak && p->w >= 16u && p->h >= 16u) {
        fx_build_lv_leak_cache(p->lv_leak, p->leak_tier, p->leak_seed, p->is_bw,
                               p->w, p->h, p->hdf_scratch);
        if (p->lv_leak->magic == ZF_LV_LEAK_MAGIC &&
            p->lv_leak->roi_x0 < p->lv_leak->roi_x1 &&
            p->lv_leak->y_min  < p->lv_leak->y_max) {
            lk_active = p->lv_leak;
        }
    }
    if (!p->y_crop || p->ystride < p->w) return;

    if (!p->lv3d) {
        const uint8_t *s_y  = p->src_y_crop  ? p->src_y_crop  : p->y_crop;
        const uint8_t *s_uv = p->src_uv_crop ? p->src_uv_crop : p->uv_crop;
        uint32_t uv_rows    = p->is_nv12 ? ((p->h + 1u) >> 1) : p->h;
        int staged          = (s_y != p->y_crop || (p->uv_crop && s_uv && s_uv != p->uv_crop)) ? 1 : 0;
        fx_decode_modes(p->modes_shift, &use_mist, &is_black_mist, &use_hdf, &hdf_tier,
                        &mist_alpha, &k_core, &k_wide, &use_grain, &is_hp5, &grain_amp);
        cell_shift = (p->modes_shift >> 16) & 0xffu;
        if (staged) {
            uint32_t y;
            for (y = 0u; y < p->h; ++y) {
                fx_dcache_inv_nodsb(s_y + (uint64_t)y * p->ystride, p->w);
            }
            if (p->uv_crop && s_uv) {
                for (y = 0u; y < uv_rows; ++y) {
                    fx_dcache_inv_nodsb(s_uv + (uint64_t)y * p->uvstride, p->w);
                }
            }
            fx_dsb_sy();
            fx_apply_lv_copy_plane_neon(s_y, p->ystride, p->y_crop, p->ystride,
                                        p->w, p->h, (!use_mist && !use_hdf) ? 1 : 0);
            if (p->uv_crop && s_uv) {
                fx_apply_lv_copy_plane_neon(s_uv, p->uvstride, p->uv_crop, p->uvstride,
                                            p->w, uv_rows, 1);
            }
            fx_dsb_sy();
        }
        if (use_hdf) {
            fx_apply_hdf_iir_and_blend(p->y_crop, p->w, p->h, p->ystride, cell_shift, hdf_tier,
                                       k_core, k_wide, mist_alpha,
                                       0, 0, 0, p->seed, p->hdf_scratch, 0, staged ? 5 : 0);
        } else if (use_mist) {
            fx_apply_mist_fast(p->y_crop, p->w, p->h, p->ystride, cell_shift, is_black_mist, mist_alpha,
                               staged ? 1 : 0, p->hdf_scratch);
        }
        if (lk_active) {
            fx_apply_lv_cached_leak(p, lk_active,
                                    (!staged && !use_mist && !use_hdf) ? 1 : 0,
                                    staged ? 0 : 1);
        }
        return;
    }
    fx_decode_modes(p->modes_shift, &use_mist, &is_black_mist, &use_hdf, &hdf_tier,
                    &mist_alpha, &k_core, &k_wide, &use_grain, &is_hp5, &grain_amp);
    cell_shift = (p->modes_shift >> 16) & 0xffu;

    if (use_hdf && cell_shift == 4u) {
        /* Case 1: True Single-Pass L1D-Fused 17^3 NEON 3D LUT + 16x16 Dual-Scale IIR HDF (+ LV Leak) */
        fx_lv3d_hdf_fused_frame(p, hdf_tier, k_core, k_wide, mist_alpha, lk_active);
    } else if (use_mist && !use_hdf && (cell_shift == 3u || cell_shift == 4u)) {
        /* Case 2: True Single-Pass L1D-Fused 17^3 NEON 3D LUT + Paired White/Black Mist (+ LV Leak) */
        fx_lv3d_mist_fused_frame(p, cell_shift, is_black_mist, mist_alpha, lk_active);
    } else if (use_mist) {
        /* Rare fallback geometry (e.g. cell_shift != 3/4): LUT3D flushes UV -> FX flushes Y */
        fx_lv3d_apply_frame(p, 0, (const ZfLvLeakCache *)0);
        if (use_hdf) {
            fx_apply_hdf_iir_and_blend(p->y_crop, p->w, p->h, p->ystride, cell_shift, hdf_tier,
                                       k_core, k_wide, mist_alpha,
                                       0, 0, 0, p->seed,
                                       p->hdf_scratch, 0, 5);
        } else {
            fx_apply_mist_fast(p->y_crop, p->w, p->h, p->ystride, cell_shift,
                               is_black_mist, mist_alpha, 1, p->hdf_scratch);
        }
        if (lk_active) {
            fx_apply_lv_cached_leak(p, lk_active, 0, 0);
        }
    } else {
        /* Case 3: Pure 17^3 NEON 3D LUT (+ inline L1D-Fused LV Leak) */
        fx_lv3d_apply_frame(p, 1, lk_active);
    }
}

/* ============================================================================
 * V8.4.0 Still JPEG Analog Film Pipeline (24MP & 1620x1080 Preview)
 *   Physical order:
 *     1. Mist / HDF (Y-plane, use_grain=0)
 *     2. Random Light Leak (ROI Screen-blend Y + warm chroma UV, NV16/NV12)
 *     3. Authentic Negative-Film Emulsion Grain (shadow coarse clumps + highlight micro-grain)
 *     4. Quartz-Back 7-Segment LED Date Stamp (2-pass halation glow + Y/UV composite)
 * ============================================================================ */

static inline uint32_t fx_apply_xorshift32(uint32_t *s)
{
    uint32_t x = *s;
    if (x == 0u) x = 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

/* ============================================================================
 * Stage 2 (V8.4.1): True 2D C^2 Cubic B-Spline Multi-Lobe Physical RGB Film Leak
 *   - Normalized padded 128x88 2D optical field (outside-gate continuous sources,
 *     multi-lobe rotated/curved smooth (1 - r^2)^3 domes + 3-pass Gaussian diffusion)
 *   - 2D Cubic B-Spline (C^2 continuous value, slope, and curvature -> 0 Mach bands,
 *     0 diamond creases, 0 edge cut-offs)
 *   - True physical RGB Screen film-emulsion exposure (dR, dG, dB >= 0 always; never
 *     darkens white walls!) + highlight shoulder protection + 12-bit sub-LSB dithering
 * ============================================================================ */

#define FX_LEAK_GW       128u
#define FX_LEAK_GH       88u
#define FX_LEAK_GNODES   (FX_LEAK_GW * FX_LEAK_GH) /* 11,264 */
#define FX_LEAK_MAX_W    8192u
#define FX_LEAK_MAX_ANC  ((FX_LEAK_MAX_W >> 3) + 2u) /* 1,026 8-pixel anchors (< 0.05 LSB vs per-px) */

typedef struct {
    int32_t uc;
    int32_t vc;
    int32_t irx;
    int32_t iry;
    int32_t cs;
    int32_t sn;
    int32_t am;
    int32_t as;
    int32_t w_amp;
    int32_t w_ph;
} ZfLeakLobe;

typedef struct {
    uint16_t   g_main[FX_LEAK_GNODES];
    uint16_t   g_sec[FX_LEAK_GNODES];
    uint16_t   g_tmp[FX_LEAK_GNODES];
    uint16_t   bspline[256][4];
    uint16_t   lut_mr[257];
    uint16_t   lut_mg[257];
    uint16_t   lut_mb[257];
    uint16_t   lut_sr[257];
    uint16_t   lut_sg[257];
    uint16_t   lut_sb[257];
    uint16_t   _pad_lut;
    uint16_t   row_m[FX_LEAK_GW];
    uint16_t   row_s[FX_LEAK_GW];
    uint16_t   anc_lr[FX_LEAK_MAX_ANC];
    uint16_t   anc_lg[FX_LEAK_MAX_ANC];
    uint16_t   anc_lb[FX_LEAK_MAX_ANC];
    uint16_t   anc0_ly[FX_LEAK_MAX_ANC];
    int16_t    anc0_cb[FX_LEAK_MAX_ANC];
    int16_t    anc0_cr[FX_LEAK_MAX_ANC];
    uint16_t   anc1_ly[FX_LEAK_MAX_ANC];
    int16_t    anc1_cb[FX_LEAK_MAX_ANC];
    int16_t    anc1_cr[FX_LEAK_MAX_ANC];
    uint8_t    a_idx[FX_LEAK_MAX_ANC];
    uint8_t    a_frc[FX_LEAK_MAX_ANC];
    ZfLeakLobe lobes[4];
} ZfLeakScratch;

_Static_assert(sizeof(ZfLeakScratch) <= sizeof(ZfHdfScratch),
               "ZfLeakScratch must fit inside ZfHdfScratch (103,488 B)");

static const int16_t k_leak_sin_q10[65] = {
       0,   25,   50,   75,  100,  125,  150,  175,
     200,  224,  249,  273,  297,  321,  345,  369,
     392,  415,  438,  460,  483,  505,  527,  548,
     569,  590,  610,  630,  650,  669,  688,  706,
     724,  742,  759,  775,  791,  807,  822,  837,
     851,  865,  878,  891,  903,  915,  926,  936,
     946,  955,  964,  972,  980,  987,  993,  999,
    1004, 1009, 1013, 1016, 1019, 1021, 1023, 1024, 1024
};

static inline int32_t fx_leak_sin_q10(int32_t idx)
{
    uint32_t q = (uint32_t)idx & 255u;
    if (q <= 64u)  return (int32_t)k_leak_sin_q10[q];
    if (q <= 128u) return (int32_t)k_leak_sin_q10[128u - q];
    if (q <= 192u) return -(int32_t)k_leak_sin_q10[q - 128u];
    return -(int32_t)k_leak_sin_q10[256u - q];
}

static inline uint32_t fx_leak_isqrt32(uint32_t n)
{
    uint32_t res = 0u;
    uint32_t bit = 1u << 30;
    while (bit > n) bit >>= 2;
    while (bit != 0u) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static inline int32_t fx_leak_rand_range(uint32_t *rng, int32_t lo, int32_t hi)
{
    uint32_t span = (uint32_t)(hi - lo + 1);
    return lo + (int32_t)(fx_apply_xorshift32(rng) % span);
}

static FX_COLD void fx_build_leak_add_lobe(ZfLeakLobe *dst, uint32_t *cnt,
                                   int32_t uc, int32_t vc, int32_t rx_q10, int32_t ry_q10,
                                   int32_t deg, int32_t am, int32_t as,
                                   int32_t w_amp, int32_t w_ph)
{
    uint32_t i = *cnt;
    int32_t aidx;
    if (i >= 4u) return;
    if (rx_q10 < 64) rx_q10 = 64;
    if (ry_q10 < 64) ry_q10 = 64;
    aidx = ((deg * 256) / 360) & 255;
    dst[i].uc    = uc;
    dst[i].vc    = vc;
    dst[i].irx   = (1024 * 1024) / rx_q10;
    dst[i].iry   = (1024 * 1024) / ry_q10;
    dst[i].sn    = fx_leak_sin_q10(aidx);
    dst[i].cs    = fx_leak_sin_q10(aidx + 64);
    dst[i].am    = am;
    dst[i].as    = as;
    dst[i].w_amp = w_amp;
    dst[i].w_ph  = w_ph;
    *cnt = i + 1u;
}

static FX_COLD void fx_build_leak_blur3_grid(uint16_t *grid, uint16_t *tmp)
{
    uint32_t pass, gy, gx;
    for (pass = 0u; pass < 3u; ++pass) {
        for (gy = 0u; gy < FX_LEAK_GH; ++gy) {
            uint32_t off = gy * FX_LEAK_GW;
            tmp[off] = (uint16_t)((3u * (uint32_t)grid[off] + (uint32_t)grid[off + 1u] + 2u) >> 2);
            for (gx = 1u; gx + 1u < FX_LEAK_GW; ++gx) {
                tmp[off + gx] = (uint16_t)(((uint32_t)grid[off + gx - 1u] +
                                            2u * (uint32_t)grid[off + gx] +
                                            (uint32_t)grid[off + gx + 1u] + 2u) >> 2);
            }
            tmp[off + FX_LEAK_GW - 1u] = (uint16_t)(((uint32_t)grid[off + FX_LEAK_GW - 2u] +
                                                     3u * (uint32_t)grid[off + FX_LEAK_GW - 1u] + 2u) >> 2);
        }
        for (gy = 0u; gy < FX_LEAK_GH; ++gy) {
            uint32_t y0 = ((gy > 0u) ? (gy - 1u) : 0u) * FX_LEAK_GW;
            uint32_t y1 = gy * FX_LEAK_GW;
            uint32_t y2 = ((gy + 1u < FX_LEAK_GH) ? (gy + 1u) : (FX_LEAK_GH - 1u)) * FX_LEAK_GW;
            for (gx = 0u; gx < FX_LEAK_GW; ++gx) {
                grid[y1 + gx] = (uint16_t)(((uint32_t)tmp[y0 + gx] +
                                            2u * (uint32_t)tmp[y1 + gx] +
                                            (uint32_t)tmp[y2 + gx] + 2u) >> 2);
            }
        }
    }
}

static FX_COLD void fx_build_leak_init_tables(ZfLeakScratch *ls, uint32_t w, uint32_t leak_mode, uint32_t pal)
{
    uint32_t f, i, x, wm1;
    uint32_t exp_step = 64899u; /* exp(-2.50 / 256) in Q16 */
    uint32_t peak_q12 = 3760u;
    uint32_t e_q16 = 65536u;

    for (f = 0u; f < 256u; ++f) {
        uint32_t u  = 256u - f;
        uint32_t u3 = u * u * u;
        uint32_t f3 = f * f * f;
        uint32_t w0 = (u3 + 3072u) / 6144u;
        uint32_t w3 = (f3 + 3072u) / 6144u;
        uint32_t w1 = (67108864u - 1536u * f * f + 3u * f3 + 3072u) / 6144u;
        uint32_t w2 = 16384u - w0 - w1 - w3;
        ls->bspline[f][0] = (uint16_t)w0;
        ls->bspline[f][1] = (uint16_t)w1;
        ls->bspline[f][2] = (uint16_t)w2;
        ls->bspline[f][3] = (uint16_t)w3;
    }

    if (leak_mode == ZF_PHOTO_FX_LEAK_RETRO) {
        if (pal == 1u || pal == 3u) { exp_step = 64912u; peak_q12 = 3720u; }
        else if (pal == 2u)         { exp_step = 64924u; peak_q12 = 3720u; }
    }

    for (i = 0u; i <= 256u; ++i) {
        uint32_t q16   = i << 8; /* x in Q16 [0..65536] */
        uint32_t sq    = fx_leak_isqrt32(q16) << 8; /* x^0.50 in Q16 */
        uint32_t qrt   = fx_leak_isqrt32(sq) << 8;  /* x^0.25 in Q16 */
        uint32_t x112  = (uint32_t)(((uint64_t)q16 * ((65536u + qrt) >> 1)) >> 16); /* ~x^1.12 */
        uint32_t x125  = (uint32_t)(((uint64_t)q16 * qrt) >> 16);                   /* x^1.25 */
        uint32_t x137  = (uint32_t)(((uint64_t)q16 * ((qrt + sq) >> 1)) >> 16);     /* ~x^1.37 */
        uint32_t x150  = (uint32_t)(((uint64_t)q16 * sq) >> 16);                    /* x^1.50 */
        uint32_t x200  = (uint32_t)(((uint64_t)q16 * q16) >> 16);                   /* x^2.00 */
        uint32_t x188  = (3u * x200 + x150) >> 2;                                   /* ~x^1.88 */
        uint32_t r_sh  = 65536u - e_q16;                                            /* 1 - exp(-k*x) in Q16 */
        uint32_t mr, mg, mb, sr, sg, sb;

        e_q16 = (uint32_t)(((uint64_t)e_q16 * exp_step + 32768u) >> 16);

        if (leak_mode == ZF_PHOTO_FX_LEAK_RETRO && pal == 1u) {
            /* Fujicolor Rose-Coral -> Warm Peach-Apricot */
            mr = (peak_q12 * r_sh) >> 16;
            mg = (uint32_t)(((uint64_t)peak_q12 * x137 * 179u) >> 24); /* 0.70 */
            mb = (uint32_t)(((uint64_t)peak_q12 * x188 *  87u) >> 24); /* 0.34 */
            sr = (uint32_t)(((uint64_t)peak_q12 * x112 * 108u) >> 24); /* 0.42 */
            sg = (uint32_t)(((uint64_t)peak_q12 * x150 *  36u) >> 24); /* 0.14 */
            sb = (uint32_t)(((uint64_t)peak_q12 * x137 *  61u) >> 24); /* 0.24 */
        } else if (leak_mode == ZF_PHOTO_FX_LEAK_RETRO && pal == 2u) {
            /* Warm Golden Sun-Kiss -> Honey Ivory */
            mr = (peak_q12 * r_sh) >> 16;
            mg = (uint32_t)(((uint64_t)peak_q12 * x125 * 210u) >> 24); /* 0.82 */
            mb = (uint32_t)(((uint64_t)peak_q12 * x188 *  87u) >> 24); /* 0.34 */
            sr = (uint32_t)(((uint64_t)peak_q12 * x112 *  97u) >> 24); /* 0.38 */
            sg = (uint32_t)(((uint64_t)peak_q12 * x150 *  61u) >> 24); /* 0.24 */
            sb = (uint32_t)(((uint64_t)peak_q12 * x188 *  20u) >> 24); /* 0.08 */
        } else if (leak_mode == ZF_PHOTO_FX_LEAK_RETRO && pal == 3u) {
            /* Lomo Front/Rear Split Emulsion (Amber-Coral plume + subtle pastel cyan-cream veil) */
            mr = (peak_q12 * r_sh) >> 16;
            mg = (uint32_t)(((uint64_t)peak_q12 * x137 * 192u) >> 24); /* 0.75 */
            mb = (uint32_t)(((uint64_t)peak_q12 * x200 *  72u) >> 24); /* 0.28 */
            sr = (uint32_t)(((uint64_t)peak_q12 * x150 *  26u) >> 24); /* 0.10 */
            sg = (uint32_t)(((uint64_t)peak_q12 * x125 *  77u) >> 24); /* 0.30 */
            sb = (uint32_t)(((uint64_t)peak_q12 * x112 *  92u) >> 24); /* 0.36 */
        } else {
            /* Classic Kodak Portra / Gold 35mm Rear Leak (Ruby-Amber veil -> Sunset Orange -> Creamy Gold) */
            mr = (peak_q12 * r_sh) >> 16;
            mg = (uint32_t)(((uint64_t)peak_q12 * x137 * 195u) >> 24); /* 0.76 */
            mb = (uint32_t)(((uint64_t)peak_q12 * x200 *  74u) >> 24); /* 0.29 */
            sr = (uint32_t)(((uint64_t)peak_q12 * x112 * 113u) >> 24); /* 0.44 */
            sg = (uint32_t)(((uint64_t)peak_q12 * x150 *  46u) >> 24); /* 0.18 */
            sb = (uint32_t)(((uint64_t)peak_q12 * x200 *  13u) >> 24); /* 0.05 */
        }

        ls->lut_mr[i] = (uint16_t)mr;
        ls->lut_mg[i] = (uint16_t)mg;
        ls->lut_mb[i] = (uint16_t)mb;
        ls->lut_sr[i] = (uint16_t)sr;
        ls->lut_sg[i] = (uint16_t)sg;
        ls->lut_sb[i] = (uint16_t)sb;
    }

    wm1 = (w > 1u) ? (w - 1u) : 1u;
    {
        uint32_t n_anc = ((w + 15u) >> 3) + 2u;
        if (n_anc > FX_LEAK_MAX_ANC) n_anc = FX_LEAK_MAX_ANC;
        for (x = 0u; x < n_anc; ++x) {
            uint32_t px = x << 3;
            uint32_t pos, ix;
            if (px > wm1) px = wm1;
            pos = (uint32_t)(((uint64_t)px * (uint64_t)((FX_LEAK_GW - 5u) * 256u)) / wm1) + 256u;
            ix  = pos >> 8;
            if (ix > FX_LEAK_GW - 4u) ix = FX_LEAK_GW - 4u;
            ls->a_idx[x] = (uint8_t)ix;
            ls->a_frc[x] = (uint8_t)(pos & 255u);
        }
    }
    /* P2-9 fix: zero B-spline halo apron buffers so out-of-ROI reads never see previous-shot residue! */
    for (x = 0u; x < FX_LEAK_GW; ++x) {
        ls->row_m[x] = 0u;
        ls->row_s[x] = 0u;
    }
}

#if defined(__aarch64__) && defined(__ARM_NEON)
static inline __attribute__((always_inline)) void fx_apply_leak_16px_ycbcr_neon(
    uint8_t *yr, uint8_t *uv_wr,
    uint16_t ly0, uint16_t ly1, uint16_t ly2,
    int16_t cb0, int16_t cb1, int16_t cb2,
    int16_t cr0, int16_t cr1, int16_t cr2,
    uint16x8_t v_iwx8, uint16x8_t v_wx8,
    int16x4_t v_iwx4, int16x4_t v_wx4,
    uint32_t x, uint32_t y)
{
    uint8x16_t y16   = vld1q_u8(yr);
    uint8x16_t inv_y = vmvnq_u8(y16);
    uint8x16_t sh8   = vmvnq_u8(vshrq_n_u8(y16, 2));
    uint8x16_t w16   = vrshrn_high_n_u16(vrshrn_n_u16(vmull_u8(vget_low_u8(inv_y), vget_low_u8(sh8)), 8),
                                         vmull_high_u8(inv_y, sh8), 8);
    uint16x8_t ly_lo = vrshrq_n_u16(vmlaq_n_u16(vmulq_n_u16(v_iwx8, ly0), v_wx8, ly1), 3);
    uint16x8_t ly_hi = vrshrq_n_u16(vmlaq_n_u16(vmulq_n_u16(v_iwx8, ly1), v_wx8, ly2), 3);
    uint16x8_t w_lo  = vmovl_u8(vget_low_u8(w16));
    uint16x8_t w_hi  = vmovl_high_u8(w16);
    uint16x8_t yh    = vdupq_n_u16((uint16_t)(y * 9277u));
    uint16x8_t c4095 = vdupq_n_u16(4095u);
    uint16x8_t xv0   = vaddq_u16(vdupq_n_u16((uint16_t)x), v_wx8);
    uint16x8_t xv1   = vaddq_u16(vdupq_n_u16((uint16_t)(x + 8u)), v_wx8);
    uint16x8_t h0    = vaddq_u16(vmulq_n_u16(xv0, 1973u), yh);
    uint16x8_t h1    = vaddq_u16(vmulq_n_u16(xv1, 1973u), yh);
    uint16x8_t d0    = vandq_u16(veorq_u16(h0, vshrq_n_u16(h0, 5)), c4095);
    uint16x8_t d1    = vandq_u16(veorq_u16(h1, vshrq_n_u16(h1, 5)), c4095);
    uint16x8_t dy_lo = vshrn_high_n_u32(
        vshrn_n_u32(vmlal_u16(vmovl_u16(vget_low_u16(d0)), vget_low_u16(w_lo), vget_low_u16(ly_lo)), 12),
        vmlal_high_u16(vmovl_high_u16(d0), w_lo, ly_lo), 12);
    uint16x8_t dy_hi = vshrn_high_n_u32(
        vshrn_n_u32(vmlal_u16(vmovl_u16(vget_low_u16(d1)), vget_low_u16(w_hi), vget_low_u16(ly_hi)), 12),
        vmlal_high_u16(vmovl_high_u16(d1), w_hi, ly_hi), 12);
    uint8x16_t dy16  = vcombine_u8(vqmovn_u16(dy_lo), vqmovn_u16(dy_hi));

    vst1q_u8(yr, vqaddq_u8(y16, dy16));

    if (uv_wr) {
        uint8x8_t   w8      = vrshrn_n_u16(vpaddlq_u8(w16), 1);
        int16x8_t   ws16    = vreinterpretq_s16_u16(vmovl_u8(w8));
        int16x8_t   scb_q7  = vcombine_s16(
            vmla_n_s16(vmul_n_s16(v_iwx4, cb0), v_wx4, cb1),
            vmla_n_s16(vmul_n_s16(v_iwx4, cb1), v_wx4, cb2));
        int16x8_t   scr_q7  = vcombine_s16(
            vmla_n_s16(vmul_n_s16(v_iwx4, cr0), v_wx4, cr1),
            vmla_n_s16(vmul_n_s16(v_iwx4, cr1), v_wx4, cr2));
        int8x8_t    dcb8    = vmovn_s16(vqrdmulhq_s16(ws16, scb_q7));
        int8x8_t    dcr8    = vmovn_s16(vqrdmulhq_s16(ws16, scr_q7));
        uint8x16_t  uv16    = vld1q_u8(uv_wr);
        uint8x8_t   cb8     = vsqadd_u8(vuzp1_u8(vget_low_u8(uv16), vget_high_u8(uv16)), dcb8);
        uint8x8_t   cr8     = vsqadd_u8(vuzp2_u8(vget_low_u8(uv16), vget_high_u8(uv16)), dcr8);
        uint8x8x2_t zp      = vzip_u8(cb8, cr8);
        vst1q_u8(uv_wr, vcombine_u8(zp.val[0], zp.val[1]));
    }
}
#endif

static inline __attribute__((always_inline)) void fx_leak_eval_anchor_lut(
    const ZfLeakScratch *ls, uint32_t ax, uint32_t tier_gain,
    uint16_t *out_lr, uint16_t *out_lg, uint16_t *out_lb)
{
    uint32_t ix = ls->a_idx[ax];
    uint32_t m0 = ls->row_m[ix], m1 = ls->row_m[ix + 1u], m2 = ls->row_m[ix + 2u], m3 = ls->row_m[ix + 3u];
    uint32_t s0 = ls->row_s[ix], s1 = ls->row_s[ix + 1u], s2 = ls->row_s[ix + 2u], s3 = ls->row_s[ix + 3u];
    const uint16_t *w4;
    uint32_t em, es, im0, fm, im1, is0, fs, is1, lr, lg, lb;

    if ((m0 | m1 | m2 | m3 | s0 | s1 | s2 | s3) == 0u) {
        *out_lr = 0u; *out_lg = 0u; *out_lb = 0u;
        return;
    }
    w4 = ls->bspline[ls->a_frc[ax]];
    em = (m0 * w4[0] + m1 * w4[1] + m2 * w4[2] + m3 * w4[3] + 8192u) >> 14;
    es = (s0 * w4[0] + s1 * w4[1] + s2 * w4[2] + s3 * w4[3] + 8192u) >> 14;
    if ((em | es) == 0u) {
        *out_lr = 0u; *out_lg = 0u; *out_lb = 0u;
        return;
    }
    em = (em * tier_gain) >> 8;
    es = (es * tier_gain) >> 8;
    if (em > 4096u) em = 4096u;
    if (es > 4096u) es = 4096u;

    im0 = em >> 4; fm = em & 15u; im1 = (im0 < 256u) ? (im0 + 1u) : 256u;
    is0 = es >> 4; fs = es & 15u; is1 = (is0 < 256u) ? (is0 + 1u) : 256u;

    lr = (((uint32_t)ls->lut_mr[im0] * (16u - fm) + (uint32_t)ls->lut_mr[im1] * fm) >> 4) +
         (((uint32_t)ls->lut_sr[is0] * (16u - fs) + (uint32_t)ls->lut_sr[is1] * fs) >> 4);
    lg = (((uint32_t)ls->lut_mg[im0] * (16u - fm) + (uint32_t)ls->lut_mg[im1] * fm) >> 4) +
         (((uint32_t)ls->lut_sg[is0] * (16u - fs) + (uint32_t)ls->lut_sg[is1] * fs) >> 4);
    lb = (((uint32_t)ls->lut_mb[im0] * (16u - fm) + (uint32_t)ls->lut_mb[im1] * fm) >> 4) +
         (((uint32_t)ls->lut_sb[is0] * (16u - fs) + (uint32_t)ls->lut_sb[is1] * fs) >> 4);

    *out_lr = (uint16_t)((lr > 4080u) ? 4080u : lr);
    *out_lg = (uint16_t)((lg > 4080u) ? 4080u : lg);
    *out_lb = (uint16_t)((lb > 4080u) ? 4080u : lb);
}

static __attribute__((noinline)) FX_COLD uint32_t fx_build_leak_eval_row_anchors(
    ZfLeakScratch *ls, uint32_t y_eval, uint32_t hm1,
    uint32_t gx_min, uint32_t gx_max, uint32_t a0, uint32_t a1,
    uint32_t tier_gain, uint32_t is_bw,
    uint16_t *out_ly, int16_t *out_cb, int16_t *out_cr)
{
    uint32_t posy = (uint32_t)(((uint64_t)y_eval * (uint64_t)((FX_LEAK_GH - 5u) * 256u)) / hm1) + 256u;
    uint32_t iy   = posy >> 8;
    const uint16_t *wy;
    const uint16_t *r0, *r1, *r2, *r3;
    const uint16_t *s0, *s1, *s2, *s3;
    uint32_t gx, ax, r_nz = 0u, anc_nz = 0u;

    if (iy > FX_LEAK_GH - 4u) iy = FX_LEAK_GH - 4u;
    wy = ls->bspline[posy & 255u];
    r0 = ls->g_main + iy * FX_LEAK_GW;       r1 = r0 + FX_LEAK_GW;
    r2 = r1 + FX_LEAK_GW;                    r3 = r2 + FX_LEAK_GW;
    s0 = ls->g_sec  + iy * FX_LEAK_GW;       s1 = s0 + FX_LEAK_GW;
    s2 = s1 + FX_LEAK_GW;                    s3 = s2 + FX_LEAK_GW;

    gx = gx_min;
#if defined(__aarch64__) && defined(__ARM_NEON)
    {
        uint16_t wy0 = wy[0], wy1 = wy[1], wy2 = wy[2], wy3 = wy[3];
        uint16x8_t v_nz = vdupq_n_u16(0u);
        for (; gx + 8u <= gx_max + 1u; gx += 8u) {
            uint16x8_t m0 = vld1q_u16(r0 + gx), m1 = vld1q_u16(r1 + gx);
            uint16x8_t m2 = vld1q_u16(r2 + gx), m3 = vld1q_u16(r3 + gx);
            uint16x8_t q0 = vld1q_u16(s0 + gx), q1 = vld1q_u16(s1 + gx);
            uint16x8_t q2 = vld1q_u16(s2 + gx), q3 = vld1q_u16(s3 + gx);
            uint32x4_t mlo = vmlal_n_u16(vmull_n_u16(vget_low_u16(m0), wy0), vget_low_u16(m1), wy1);
            uint32x4_t mhi = vmlal_high_n_u16(vmull_high_n_u16(m0, wy0), m1, wy1);
            uint32x4_t slo = vmlal_n_u16(vmull_n_u16(vget_low_u16(q0), wy0), vget_low_u16(q1), wy1);
            uint32x4_t shi = vmlal_high_n_u16(vmull_high_n_u16(q0, wy0), q1, wy1);
            uint16x8_t vm, vs;
            mlo = vmlal_n_u16(mlo, vget_low_u16(m2), wy2); mlo = vmlal_n_u16(mlo, vget_low_u16(m3), wy3);
            mhi = vmlal_high_n_u16(mhi, m2, wy2);          mhi = vmlal_high_n_u16(mhi, m3, wy3);
            slo = vmlal_n_u16(slo, vget_low_u16(q2), wy2); slo = vmlal_n_u16(slo, vget_low_u16(q3), wy3);
            shi = vmlal_high_n_u16(shi, q2, wy2);          shi = vmlal_high_n_u16(shi, q3, wy3);
            vm  = vrshrn_high_n_u32(vrshrn_n_u32(mlo, 14), mhi, 14);
            vs  = vrshrn_high_n_u32(vrshrn_n_u32(slo, 14), shi, 14);
            vst1q_u16(ls->row_m + gx, vm);
            vst1q_u16(ls->row_s + gx, vs);
            v_nz = vorrq_u16(v_nz, vorrq_u16(vm, vs));
        }
        r_nz |= (uint32_t)vmaxvq_u16(v_nz);
    }
#endif
    for (; gx <= gx_max; ++gx) {
        uint32_t vm = ((uint32_t)r0[gx] * wy[0] + (uint32_t)r1[gx] * wy[1] +
                       (uint32_t)r2[gx] * wy[2] + (uint32_t)r3[gx] * wy[3] + 8192u) >> 14;
        uint32_t vs = ((uint32_t)s0[gx] * wy[0] + (uint32_t)s1[gx] * wy[1] +
                       (uint32_t)s2[gx] * wy[2] + (uint32_t)s3[gx] * wy[3] + 8192u) >> 14;
        ls->row_m[gx] = (uint16_t)vm;
        ls->row_s[gx] = (uint16_t)vs;
        r_nz |= (vm | vs);
    }
    if (r_nz == 0u) {
        for (ax = a0; ax <= a1; ++ax) {
            out_ly[ax] = 0u;
            out_cb[ax] = 0;
            out_cr[ax] = 0;
        }
        return 0u;
    }

    for (ax = a0; ax <= a1; ++ax) {
        uint16_t lr, lg, lb, ly_q4;
        int16_t  cb_q4 = 0, cr_q4 = 0;
        fx_leak_eval_anchor_lut(ls, ax, tier_gain, &lr, &lg, &lb);
        if ((lr | lg | lb) == 0u) {
            out_ly[ax] = 0u;
            out_cb[ax] = 0;
            out_cr[ax] = 0;
        } else {
            ly_q4 = (uint16_t)((77u * (uint32_t)lr + 150u * (uint32_t)lg + 29u * (uint32_t)lb + 128u) >> 8);
            if (ly_q4 > 4080u) ly_q4 = 4080u;
            if (!is_bw) {
                cb_q4 = (int16_t)((-43 * (int32_t)lr - 85 * (int32_t)lg + 128 * (int32_t)lb + 128) >> 8);
                cr_q4 = (int16_t)((128 * (int32_t)lr - 107 * (int32_t)lg - 21 * (int32_t)lb + 128) >> 8);
            }
            out_ly[ax] = ly_q4;
            out_cb[ax] = cb_q4;
            out_cr[ax] = cr_q4;
            anc_nz |= ((uint32_t)ly_q4 | (uint32_t)(cb_q4 != 0) | (uint32_t)(cr_q4 != 0));
        }
    }
    return anc_nz;
}

static __attribute__((noinline)) void fx_apply_leak_interp_anchors_neon(
    uint16_t *dst_ly, int16_t *dst_cb, int16_t *dst_cr,
    const uint16_t *a0_ly, const int16_t *a0_cb, const int16_t *a0_cr,
    const uint16_t *a1_ly, const int16_t *a1_cb, const int16_t *a1_cr,
    uint32_t a0, uint32_t a1, uint32_t k, uint32_t step)
{
    uint32_t ax = a0;
    uint32_t w0 = step - k, w1 = k;
#if defined(__aarch64__) && defined(__ARM_NEON)
    if (step == 8u) {
        uint16_t uw0 = (uint16_t)w0, uw1 = (uint16_t)w1;
        int16_t  sw0 = (int16_t)w0,  sw1 = (int16_t)w1;
        for (; ax + 8u <= a1 + 1u; ax += 8u) {
            uint16x8_t ly0 = vld1q_u16(a0_ly + ax), ly1 = vld1q_u16(a1_ly + ax);
            int16x8_t  cb0 = vld1q_s16(a0_cb + ax), cb1 = vld1q_s16(a1_cb + ax);
            int16x8_t  cr0 = vld1q_s16(a0_cr + ax), cr1 = vld1q_s16(a1_cr + ax);
            vst1q_u16(dst_ly + ax, vrshrq_n_u16(vmlaq_n_u16(vmulq_n_u16(ly0, uw0), ly1, uw1), 3));
            vst1q_s16(dst_cb + ax, vrshrq_n_s16(vmlaq_n_s16(vmulq_n_s16(cb0, sw0), cb1, sw1), 3));
            vst1q_s16(dst_cr + ax, vrshrq_n_s16(vmlaq_n_s16(vmulq_n_s16(cr0, sw0), cr1, sw1), 3));
        }
    } else if (step == 4u) {
        uint16_t uw0 = (uint16_t)w0, uw1 = (uint16_t)w1;
        int16_t  sw0 = (int16_t)w0,  sw1 = (int16_t)w1;
        for (; ax + 8u <= a1 + 1u; ax += 8u) {
            uint16x8_t ly0 = vld1q_u16(a0_ly + ax), ly1 = vld1q_u16(a1_ly + ax);
            int16x8_t  cb0 = vld1q_s16(a0_cb + ax), cb1 = vld1q_s16(a1_cb + ax);
            int16x8_t  cr0 = vld1q_s16(a0_cr + ax), cr1 = vld1q_s16(a1_cr + ax);
            vst1q_u16(dst_ly + ax, vrshrq_n_u16(vmlaq_n_u16(vmulq_n_u16(ly0, uw0), ly1, uw1), 2));
            vst1q_s16(dst_cb + ax, vrshrq_n_s16(vmlaq_n_s16(vmulq_n_s16(cb0, sw0), cb1, sw1), 2));
            vst1q_s16(dst_cr + ax, vrshrq_n_s16(vmlaq_n_s16(vmulq_n_s16(cr0, sw0), cr1, sw1), 2));
        }
    }
#endif
    if (step == 8u) {
        for (; ax <= a1; ++ax) {
            dst_ly[ax] = (uint16_t)(((uint32_t)a0_ly[ax] * w0 + (uint32_t)a1_ly[ax] * w1 + 4u) >> 3);
            dst_cb[ax] = (int16_t)(((int32_t)a0_cb[ax] * (int32_t)w0 + (int32_t)a1_cb[ax] * (int32_t)w1 + 4) >> 3);
            dst_cr[ax] = (int16_t)(((int32_t)a0_cr[ax] * (int32_t)w0 + (int32_t)a1_cr[ax] * (int32_t)w1 + 4) >> 3);
        }
    } else if (step == 4u) {
        for (; ax <= a1; ++ax) {
            dst_ly[ax] = (uint16_t)(((uint32_t)a0_ly[ax] * w0 + (uint32_t)a1_ly[ax] * w1 + 2u) >> 2);
            dst_cb[ax] = (int16_t)(((int32_t)a0_cb[ax] * (int32_t)w0 + (int32_t)a1_cb[ax] * (int32_t)w1 + 2) >> 2);
            dst_cr[ax] = (int16_t)(((int32_t)a0_cr[ax] * (int32_t)w0 + (int32_t)a1_cr[ax] * (int32_t)w1 + 2) >> 2);
        }
    } else {
        uint32_t half = step >> 1;
        for (; ax <= a1; ++ax) {
            dst_ly[ax] = (uint16_t)(((uint32_t)a0_ly[ax] * w0 + (uint32_t)a1_ly[ax] * w1 + half) / step);
            dst_cb[ax] = (int16_t)(((int32_t)a0_cb[ax] * (int32_t)w0 + (int32_t)a1_cb[ax] * (int32_t)w1) / (int32_t)step);
            dst_cr[ax] = (int16_t)(((int32_t)a0_cr[ax] * (int32_t)w0 + (int32_t)a1_cr[ax] * (int32_t)w1) / (int32_t)step);
        }
    }
}

static __attribute__((noinline)) void fx_apply_leak_row_from_anchors(
    uint8_t *y_row, uint8_t *uv_wr_row,
    uint32_t rx0, uint32_t rx1, uint32_t y,
    const uint16_t *anc_ly, const int16_t *anc_cb, const int16_t *anc_cr)
{
    uint32_t x = rx0 & ~1u;

#if defined(__aarch64__) && defined(__ARM_NEON)
    if ((x & 7u) == 0u) {
        static const uint16_t k_iwx8[8] = { 8u, 7u, 6u, 5u, 4u, 3u, 2u, 1u };
        static const uint16_t k_wx8[8]  = { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u };
        static const int16_t  k_iwx4[4] = { 8, 6, 4, 2 };
        static const int16_t  k_wx4[4]  = { 0, 2, 4, 6 };
        const uint16x8_t v_iwx8 = vld1q_u16(k_iwx8);
        const uint16x8_t v_wx8  = vld1q_u16(k_wx8);
        const int16x4_t  v_iwx4 = vld1_s16(k_iwx4);
        const int16x4_t  v_wx4  = vld1_s16(k_wx4);
        for (; x + 16u <= rx1; x += 16u) {
            uint32_t ai = x >> 3;
            uint16_t ly0 = anc_ly[ai], ly1 = anc_ly[ai + 1u], ly2 = anc_ly[ai + 2u];
            int16_t  cb0 = anc_cb[ai], cb1 = anc_cb[ai + 1u], cb2 = anc_cb[ai + 2u];
            int16_t  cr0 = anc_cr[ai], cr1 = anc_cr[ai + 1u], cr2 = anc_cr[ai + 2u];
            if ((ly0 | ly1 | ly2) == 0u && (cb0 | cb1 | cb2 | cr0 | cr1 | cr2) == 0) continue;
            fx_apply_leak_16px_ycbcr_neon(y_row + x,
                                          uv_wr_row ? (uv_wr_row + x) : (uint8_t *)0,
                                          ly0, ly1, ly2, cb0, cb1, cb2, cr0, cr1, cr2,
                                          v_iwx8, v_wx8, v_iwx4, v_wx4, x, y);
        }
    }
#endif

    for (; x + 1u < rx1; x += 2u) {
        uint32_t ai0 = x >> 3, w0 = x & 7u, iw0 = 8u - w0;
        uint32_t ai1 = (x + 1u) >> 3, w1 = (x + 1u) & 7u, iw1 = 8u - w1;
        uint32_t ly_p0 = ((uint32_t)anc_ly[ai0] * iw0 + (uint32_t)anc_ly[ai0 + 1u] * w0 + 4u) >> 3;
        uint32_t ly_p1 = ((uint32_t)anc_ly[ai1] * iw1 + (uint32_t)anc_ly[ai1 + 1u] * w1 + 4u) >> 3;
        int32_t  cb_p  = ((int32_t)anc_cb[ai0]  * (int32_t)iw0 + (int32_t)anc_cb[ai0 + 1u] * (int32_t)w0 + 4) >> 3;
        int32_t  cr_p  = ((int32_t)anc_cr[ai0]  * (int32_t)iw0 + (int32_t)anc_cr[ai0 + 1u] * (int32_t)w0 + 4) >> 3;
        uint32_t y0, y1, wt0, wt1, h0, h1, d0, d1;

        if ((ly_p0 | ly_p1) == 0u && (cb_p | cr_p) == 0) continue;
        y0  = y_row[x];
        y1  = y_row[x + 1u];
        wt0 = ((255u - y0) * (255u - (y0 >> 2)) + 128u) >> 8;
        wt1 = ((255u - y1) * (255u - (y1 >> 2)) + 128u) >> 8;
        h0  = (uint16_t)(x * 1973u + y * 9277u);
        h1  = (uint16_t)((x + 1u) * 1973u + y * 9277u);
        d0  = (h0 ^ (h0 >> 5)) & 4095u;
        d1  = (h1 ^ (h1 >> 5)) & 4095u;
        y_row[x]      = fx_clamp_u8((int32_t)(y0 + ((wt0 * ly_p0 + d0) >> 12)));
        y_row[x + 1u] = fx_clamp_u8((int32_t)(y1 + ((wt1 * ly_p1 + d1) >> 12)));
        if (uv_wr_row) {
            int32_t wp = (int32_t)((wt0 + wt1 + 1u) >> 1);
            uv_wr_row[x]      = fx_clamp_u8((int32_t)uv_wr_row[x]      + ((wp * cb_p + 2048) >> 12));
            uv_wr_row[x + 1u] = fx_clamp_u8((int32_t)uv_wr_row[x + 1u] + ((wp * cr_p + 2048) >> 12));
        }
    }
}

static FX_COLD void fx_build_leak_archetype(uint32_t leak_tier, uint32_t leak_seed,
                                    ZfLeakLobe *lobes, uint32_t *out_nlobe,
                                    uint32_t *out_pal, uint32_t *out_tier_gain)
{
    uint32_t rng = leak_seed ^ 0x56383431u;
    uint32_t style, pal, tier_gain, nlobe = 0u;
    if (rng == 0u) rng = 0x517cc1b7u;
    (void)fx_apply_xorshift32(&rng);
    style = fx_apply_xorshift32(&rng) % 6u;
    pal   = fx_apply_xorshift32(&rng) % 4u;

    switch (leak_tier) {
    case ZF_PHOTO_FX_LEAK_SOFT:  tier_gain = 145u + (fx_apply_xorshift32(&rng) % 18u); break;
    case ZF_PHOTO_FX_LEAK_MED:   tier_gain = 198u + (fx_apply_xorshift32(&rng) % 22u); break;
    case ZF_PHOTO_FX_LEAK_HIGH:  tier_gain = 246u + (fx_apply_xorshift32(&rng) % 20u); break;
    case ZF_PHOTO_FX_LEAK_RETRO:
    default:                     tier_gain = 208u + (fx_apply_xorshift32(&rng) % 24u); break;
    }

    if (style <= 1u) {
        int32_t on_right = (style == 1u) ? 1 : 0;
        int32_t uc0  = on_right ? fx_leak_rand_range(&rng, 1008, 1085) : fx_leak_rand_range(&rng, -85, -8);
        int32_t vc0  = fx_leak_rand_range(&rng, 200, 820);
        int32_t rx0  = fx_leak_rand_range(&rng, 340, 510);
        int32_t ry0  = fx_leak_rand_range(&rng, 580, 960);
        int32_t deg0 = fx_leak_rand_range(&rng, -20, 20);
        int32_t dv   = fx_leak_rand_range(&rng, 180, 340) * ((fx_apply_xorshift32(&rng) & 1u) ? 1 : -1);
        int32_t vc1  = vc0 + dv;
        if (vc1 < -60) vc1 = -60; else if (vc1 > 1084) vc1 = 1084;
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, rx0, ry0, deg0, 3300, 900, 0, 0);
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, (rx0 * 165) / 100, (ry0 * 145) / 100, deg0, 1400, 1650, 0, 0);
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc1, (rx0 * 125) / 100, (ry0 * 82) / 100, -deg0 / 2, 1450, 1700, 0, 0);
    } else if (style == 2u) {
        int32_t on_right = (int32_t)(fx_apply_xorshift32(&rng) & 1u);
        int32_t uc0   = on_right ? fx_leak_rand_range(&rng, 965, 1035) : fx_leak_rand_range(&rng, -35, 58);
        int32_t vc0   = fx_leak_rand_range(&rng, 320, 700);
        int32_t rx0   = fx_leak_rand_range(&rng, 285, 415);
        int32_t ry0   = fx_leak_rand_range(&rng, 820, 1250);
        int32_t w_amp = fx_leak_rand_range(&rng, 36, 76) * (on_right ? -1 : 1);
        int32_t w_ph  = fx_leak_rand_range(&rng, 0, 255);
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, rx0, ry0, 0, 3050, 850, w_amp, w_ph);
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, (rx0 * 175) / 100, (ry0 * 130) / 100, 0, 1380, 1550, w_amp / 2, w_ph);
    } else if (style == 3u) {
        int32_t on_right = (int32_t)(fx_apply_xorshift32(&rng) & 1u);
        int32_t on_bot   = (int32_t)(fx_apply_xorshift32(&rng) & 1u);
        int32_t uc0 = on_right ? fx_leak_rand_range(&rng, 1000, 1075) : fx_leak_rand_range(&rng, -75, 24);
        int32_t vc0 = on_bot   ? fx_leak_rand_range(&rng, 1000, 1075) : fx_leak_rand_range(&rng, -75, 24);
        int32_t deg = fx_leak_rand_range(&rng, 32, 58);
        int32_t rx0 = fx_leak_rand_range(&rng, 480, 700);
        int32_t ry0 = fx_leak_rand_range(&rng, 340, 500);
        if (on_right ^ on_bot) deg = -deg;
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, rx0, ry0, deg, 3450, 950, 0, 0);
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, (rx0 * 155) / 100, (ry0 * 165) / 100, deg, 1480, 1680, 0, 0);
    } else if (style == 4u) {
        int32_t on_bot = (int32_t)(fx_apply_xorshift32(&rng) & 1u);
        int32_t uc0  = fx_leak_rand_range(&rng, 180, 840);
        int32_t vc0  = on_bot ? fx_leak_rand_range(&rng, 1005, 1080) : fx_leak_rand_range(&rng, -80, 20);
        int32_t rx0  = fx_leak_rand_range(&rng, 560, 880);
        int32_t ry0  = fx_leak_rand_range(&rng, 300, 440);
        int32_t deg0 = fx_leak_rand_range(&rng, -14, 14);
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, rx0, ry0, deg0, 3300, 900, 0, 0);
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, (rx0 * 145) / 100, (ry0 * 165) / 100, deg0, 1380, 1580, 0, 0);
    } else {
        int32_t on_right = (int32_t)(fx_apply_xorshift32(&rng) & 1u);
        int32_t uc0  = on_right ? fx_leak_rand_range(&rng, 1008, 1075) : fx_leak_rand_range(&rng, -75, -8);
        int32_t vc0  = fx_leak_rand_range(&rng, 220, 800);
        int32_t rx0  = fx_leak_rand_range(&rng, 330, 470);
        int32_t ry0  = fx_leak_rand_range(&rng, 560, 900);
        int32_t deg0 = fx_leak_rand_range(&rng, -16, 16);
        int32_t uc2  = on_right ? fx_leak_rand_range(&rng, -80, 0) : fx_leak_rand_range(&rng, 1024, 1104);
        int32_t vc2  = fx_leak_rand_range(&rng, 150, 870);
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, rx0, ry0, deg0, 3200, 850, 0, 0);
        fx_build_leak_add_lobe(lobes, &nlobe, uc0, vc0, (rx0 * 160) / 100, (ry0 * 145) / 100, deg0, 1320, 1520, 0, 0);
        fx_build_leak_add_lobe(lobes, &nlobe, uc2, vc2, fx_leak_rand_range(&rng, 270, 390),
                               fx_leak_rand_range(&rng, 480, 780), -deg0, 1500, 1350, 0, 0);
    }
    *out_nlobe     = nlobe;
    *out_pal       = pal;
    *out_tier_gain = tier_gain;
}

static inline void fx_leak_eval_lobes_at_uv(const ZfLeakLobe *lobes, uint32_t nlobe,
                                            int32_t u, int32_t v,
                                            uint16_t *out_em, uint16_t *out_es)
{
    uint32_t em = 0u, es = 0u, li;
    for (li = 0u; li < nlobe; ++li) {
        const ZfLeakLobe *lb = &lobes[li];
        int32_t uc_eff = lb->uc;
        int32_t du, dv, ru, rv;
        uint32_t aru, arv, nx, ny;
        if (lb->w_amp != 0) {
            int32_t sidx = (((v * 128) >> 10) + lb->w_ph) & 255;
            uc_eff += (lb->w_amp * fx_leak_sin_q10(sidx)) >> 10;
        }
        du  = u - uc_eff;
        dv  = v - lb->vc;
        ru  = (du * lb->cs + dv * lb->sn) >> 10;
        rv  = (-du * lb->sn + dv * lb->cs) >> 10;
        aru = (uint32_t)((ru < 0) ? -ru : ru);
        arv = (uint32_t)((rv < 0) ? -rv : rv);
        nx  = (aru * (uint32_t)lb->irx) >> 10;
        ny  = (arv * (uint32_t)lb->iry) >> 10;
        if (nx < 1024u && ny < 1024u) {
            uint32_t d2_q14 = (nx * nx + ny * ny) >> 6;
            if (d2_q14 < 16384u) {
                uint32_t t  = 16384u - d2_q14;
                uint32_t t2 = (t * t) >> 14;
                uint32_t wq = (t2 * t) >> 14;
                uint32_t dm = ((uint32_t)lb->am * wq) >> 14;
                uint32_t ds = ((uint32_t)lb->as * wq) >> 14;
                em += ((4096u - em) * dm) >> 12;
                es += ((4096u - es) * ds) >> 12;
            }
        }
    }
    *out_em = (uint16_t)((em > 4096u) ? 4096u : em);
    *out_es = (uint16_t)((es > 4096u) ? 4096u : es);
}

static void fx_build_lv_leak_update_roi(ZfLvLeakCache *lk, uint32_t w, uint32_t h)
{
    if (lk->gx_min > lk->gx_max || lk->gy_min > lk->gy_max || w < 16u || h < 16u) {
        lk->roi_x0 = 0u; lk->roi_x1 = 0u;
        lk->y_min  = 0u; lk->y_max  = 0u;
    } else {
        uint32_t rx0 = ((uint32_t)lk->gx_min * w) / (ZF_LV_LEAK_GW - 1u);
        uint32_t rx1 = (((uint32_t)lk->gx_max * w) + (ZF_LV_LEAK_GW - 2u)) / (ZF_LV_LEAK_GW - 1u);
        uint32_t ym0 = ((uint32_t)lk->gy_min * h) / (ZF_LV_LEAK_GH - 1u);
        uint32_t ym1 = (((uint32_t)lk->gy_max * h) + (ZF_LV_LEAK_GH - 2u)) / (ZF_LV_LEAK_GH - 1u);
        rx0 &= ~15u;
        rx1 = (rx1 + 15u) & ~15u;
        if (rx1 > w) rx1 = w;
        if (ym1 > h) ym1 = h;
        if (rx0 >= rx1 || ym0 >= ym1) {
            rx0 = 0u; rx1 = 0u; ym0 = 0u; ym1 = 0u;
        }
        lk->roi_x0 = (uint16_t)rx0;
        lk->roi_x1 = (uint16_t)rx1;
        lk->y_min  = (uint16_t)ym0;
        lk->y_max  = (uint16_t)ym1;
    }
    lk->cached_w = (uint16_t)w;
    lk->cached_h = (uint16_t)h;
}

/* Pre-bake 65x45 LiveView WYSIWYG light-leak cache ONCE per shutter press (~0.35 ms, 0.00 ms on
 * steady-state 60fps frames!), sharing 100% identical archetype lobes & spectral LUTs with 24MP Still! */
static __attribute__((noinline)) FX_COLD void fx_build_lv_leak_cache(
    ZfLvLeakCache *lk, uint32_t leak_tier, uint32_t leak_seed, uint32_t is_bw,
    uint32_t w, uint32_t h, ZfHdfScratch *sc)
{
    ZfLeakScratch *ls;
    uint32_t nlobe = 0u, pal = 0u, tier_gain = 0u;
    uint32_t gx, gy, gx_min = ZF_LV_LEAK_GW, gx_max = 0u, gy_min = ZF_LV_LEAK_GH, gy_max = 0u;

    if (!lk || !sc) return;
    if (lk->magic == ZF_LV_LEAK_MAGIC &&
        lk->baked_seed == leak_seed &&
        lk->baked_tier == leak_tier &&
        lk->baked_is_bw == is_bw) {
        if (lk->cached_w != (uint16_t)w || lk->cached_h != (uint16_t)h) {
            fx_build_lv_leak_update_roi(lk, w, h);
        }
        return;
    }

    ls = (ZfLeakScratch *)(void *)sc;
    fx_build_leak_archetype(leak_tier, leak_seed, ls->lobes, &nlobe, &pal, &tier_gain);
    fx_build_leak_init_tables(ls, 64u, leak_tier, pal);

    for (gy = 0u; gy < ZF_LV_LEAK_GH; ++gy) {
        int32_t v = ((int32_t)gy * 1024) / (int32_t)(ZF_LV_LEAK_GH - 1u);
        for (gx = 0u; gx < ZF_LV_LEAK_GW; ++gx) {
            int32_t u = ((int32_t)gx * 1024) / (int32_t)(ZF_LV_LEAK_GW - 1u);
            uint32_t idx = gy * ZF_LV_LEAK_GW + gx;
            fx_leak_eval_lobes_at_uv(ls->lobes, nlobe, u, v, &ls->g_main[idx], &ls->g_sec[idx]);
        }
    }

    /* 1-pass [1,2,1]/4 Gaussian diffusion on 65x45 matches physical variance of 3-pass on 128x88 */
    for (gy = 0u; gy < ZF_LV_LEAK_GH; ++gy) {
        uint32_t off = gy * ZF_LV_LEAK_GW;
        for (gx = 0u; gx < ZF_LV_LEAK_GW; ++gx) {
            uint32_t x0 = (gx > 0u) ? (gx - 1u) : 0u;
            uint32_t x2 = (gx + 1u < ZF_LV_LEAK_GW) ? (gx + 1u) : (ZF_LV_LEAK_GW - 1u);
            ls->g_tmp[off + gx] = (uint16_t)(((uint32_t)ls->g_main[off + x0] +
                                              2u * (uint32_t)ls->g_main[off + gx] +
                                              (uint32_t)ls->g_main[off + x2] + 2u) >> 2);
            ls->g_tmp[ZF_LV_LEAK_NODES + off + gx] = (uint16_t)(((uint32_t)ls->g_sec[off + x0] +
                                                                 2u * (uint32_t)ls->g_sec[off + gx] +
                                                                 (uint32_t)ls->g_sec[off + x2] + 2u) >> 2);
        }
    }
    for (gy = 0u; gy < ZF_LV_LEAK_GH; ++gy) {
        uint32_t y0 = ((gy > 0u) ? (gy - 1u) : 0u) * ZF_LV_LEAK_GW;
        uint32_t y1 = gy * ZF_LV_LEAK_GW;
        uint32_t y2 = ((gy + 1u < ZF_LV_LEAK_GH) ? (gy + 1u) : (ZF_LV_LEAK_GH - 1u)) * ZF_LV_LEAK_GW;
        uint8_t rnz = 0u;
        for (gx = 0u; gx < ZF_LV_LEAK_GW; ++gx) {
            uint32_t em = ((uint32_t)ls->g_tmp[y0 + gx] + 2u * (uint32_t)ls->g_tmp[y1 + gx] +
                           (uint32_t)ls->g_tmp[y2 + gx] + 2u) >> 2;
            uint32_t es = ((uint32_t)ls->g_tmp[ZF_LV_LEAK_NODES + y0 + gx] +
                           2u * (uint32_t)ls->g_tmp[ZF_LV_LEAK_NODES + y1 + gx] +
                           (uint32_t)ls->g_tmp[ZF_LV_LEAK_NODES + y2 + gx] + 2u) >> 2;
            uint32_t idx = y1 + gx;
            if ((em | es) == 0u) {
                lk->ly[idx]  = 0u;
                lk->scb[idx] = 0;
                lk->scr[idx] = 0;
            } else {
                uint32_t im0, fm, im1, is0, fs, is1, lr, lg, lb, ly8;
                int32_t scb, scr;
                em = (em * tier_gain) >> 8;
                es = (es * tier_gain) >> 8;
                if (em > 4096u) em = 4096u;
                if (es > 4096u) es = 4096u;
                im0 = em >> 4; fm = em & 15u; im1 = (im0 < 256u) ? (im0 + 1u) : 256u;
                is0 = es >> 4; fs = es & 15u; is1 = (is0 < 256u) ? (is0 + 1u) : 256u;
                lr = (((uint32_t)ls->lut_mr[im0] * (16u - fm) + (uint32_t)ls->lut_mr[im1] * fm) >> 4) +
                     (((uint32_t)ls->lut_sr[is0] * (16u - fs) + (uint32_t)ls->lut_sr[is1] * fs) >> 4);
                lg = (((uint32_t)ls->lut_mg[im0] * (16u - fm) + (uint32_t)ls->lut_mg[im1] * fm) >> 4) +
                     (((uint32_t)ls->lut_sg[is0] * (16u - fs) + (uint32_t)ls->lut_sg[is1] * fs) >> 4);
                lb = (((uint32_t)ls->lut_mb[im0] * (16u - fm) + (uint32_t)ls->lut_mb[im1] * fm) >> 4) +
                     (((uint32_t)ls->lut_sb[is0] * (16u - fs) + (uint32_t)ls->lut_sb[is1] * fs) >> 4);
                if (lr > 4080u) lr = 4080u;
                if (lg > 4080u) lg = 4080u;
                if (lb > 4080u) lb = 4080u;

                ly8 = (77u * lr + 150u * lg + 29u * lb + 2048u) >> 12;
                if (ly8 > 255u) ly8 = 255u;
                if (is_bw) {
                    scb = 0; scr = 0;
                } else {
                    scb = (-43 * (int32_t)lr -  85 * (int32_t)lg + 128 * (int32_t)lb + 2048) >> 12;
                    scr = (128 * (int32_t)lr - 107 * (int32_t)lg -  21 * (int32_t)lb + 2048) >> 12;
                    if (scb < -127) scb = -127; else if (scb > 127) scb = 127;
                    if (scr < -127) scr = -127; else if (scr > 127) scr = 127;
                }
                lk->ly[idx]  = (uint8_t)ly8;
                lk->scb[idx] = (int8_t)scb;
                lk->scr[idx] = (int8_t)scr;
                if (ly8 != 0u || scb != 0 || scr != 0) {
                    rnz = 1u;
                    if (gx < gx_min) gx_min = gx;
                    if (gx > gx_max) gx_max = gx;
                    if (gy < gy_min) gy_min = gy;
                    if (gy > gy_max) gy_max = gy;
                }
            }
        }
        lk->row_nz[gy] = rnz;
    }

    if (gx_min > gx_max || gy_min > gy_max) {
        lk->gx_min = 1u; lk->gx_max = 0u;
        lk->gy_min = 1u; lk->gy_max = 0u;
    } else {
        lk->gx_min = (uint16_t)((gx_min > 0u) ? (gx_min - 1u) : 0u);
        lk->gx_max = (uint16_t)((gx_max + 1u < ZF_LV_LEAK_GW) ? (gx_max + 1u) : (ZF_LV_LEAK_GW - 1u));
        lk->gy_min = (uint16_t)((gy_min > 0u) ? (gy_min - 1u) : 0u);
        lk->gy_max = (uint16_t)((gy_max + 1u < ZF_LV_LEAK_GH) ? (gy_max + 1u) : (ZF_LV_LEAK_GH - 1u));
    }
    lk->baked_seed  = leak_seed;
    lk->baked_tier  = leak_tier;
    lk->baked_is_bw = is_bw;
    fx_build_lv_leak_update_roi(lk, w, h);
    __asm__ volatile("dmb ishst" ::: "memory");
    lk->magic       = ZF_LV_LEAK_MAGIC;
    zf_photo_fx_state()->lv_leak_builds = zf_photo_fx_state()->lv_leak_builds + 1u;
}

static __attribute__((noinline)) void fx_apply_lv_leak_pair_1024(
    uint8_t *yr0, uint8_t *yr1, uint8_t *uv_wr, uint32_t rx0, uint32_t rx1,
    const uint8_t *row_ly, const int8_t *row_scb, const int8_t *row_scr)
{
    uint32_t x = rx0;
#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint8_t k_wx16[16]     = { 0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u,
                                            8u,  9u, 10u, 11u, 12u, 13u, 14u, 15u };
    static const uint8_t k_iwx16[16]    = {16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u,
                                            8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u };
    static const int16_t k_wx_uv16[8]   = { 0,  2,  4,  6,  8, 10, 12, 14 };
    static const int16_t k_iwx_uv16[8]  = {16, 14, 12, 10,  8,  6,  4,  2 };
    const uint8x16_t v_wx16   = vld1q_u8(k_wx16);
    const uint8x16_t v_iwx16  = vld1q_u8(k_iwx16);
    const int16x8_t  v_wx_uv  = vld1q_s16(k_wx_uv16);
    const int16x8_t  v_iwx_uv = vld1q_s16(k_iwx_uv16);

    for (; x + 16u <= rx1; x += 16u) {
        uint32_t gx  = x >> 4;
        uint32_t lyL = row_ly[gx], lyR = row_ly[gx + 1u];
        int32_t  cbL = row_scb[gx], cbR = row_scb[gx + 1u];
        int32_t  crL = row_scr[gx], crR = row_scr[gx + 1u];

        if ((lyL | lyR) == 0u && (cbL | cbR | crL | crR) == 0) continue;

        {
            uint8x16_t y16_0 = vld1q_u8(yr0 + x);
            uint8x16_t y16_1 = vld1q_u8(yr1 + x);
            uint8x16_t inv0  = vmvnq_u8(y16_0), sh0 = vmvnq_u8(vshrq_n_u8(y16_0, 2));
            uint8x16_t inv1  = vmvnq_u8(y16_1), sh1 = vmvnq_u8(vshrq_n_u8(y16_1, 2));
            uint8x16_t w16_0 = vrshrn_high_n_u16(vrshrn_n_u16(vmull_u8(vget_low_u8(inv0), vget_low_u8(sh0)), 8),
                                                 vmull_high_u8(inv0, sh0), 8);
            uint8x16_t w16_1 = vrshrn_high_n_u16(vrshrn_n_u16(vmull_u8(vget_low_u8(inv1), vget_low_u8(sh1)), 8),
                                                 vmull_high_u8(inv1, sh1), 8);
            uint8x16_t bL16  = vdupq_n_u8((uint8_t)lyL);
            uint8x16_t bR16  = vdupq_n_u8((uint8_t)lyR);
            uint16x8_t m_lo  = vmlal_u8(vmull_u8(vget_low_u8(bL16), vget_low_u8(v_iwx16)),
                                        vget_low_u8(bR16), vget_low_u8(v_wx16));
            uint16x8_t m_hi  = vmlal_high_u8(vmull_high_u8(bL16, v_iwx16), bR16, v_wx16);
            uint8x16_t ly16  = vrshrn_high_n_u16(vrshrn_n_u16(m_lo, 4), m_hi, 4);
            uint8x16_t dy0   = vrshrn_high_n_u16(vrshrn_n_u16(vmull_u8(vget_low_u8(w16_0), vget_low_u8(ly16)), 8),
                                                 vmull_high_u8(w16_0, ly16), 8);
            uint8x16_t dy1   = vrshrn_high_n_u16(vrshrn_n_u16(vmull_u8(vget_low_u8(w16_1), vget_low_u8(ly16)), 8),
                                                 vmull_high_u8(w16_1, ly16), 8);
            vst1q_u8(yr0 + x, vqaddq_u8(y16_0, dy0));
            vst1q_u8(yr1 + x, vqaddq_u8(y16_1, dy1));

            if (uv_wr) {
                uint8x8_t  w8    = vrshrn_n_u16(vhaddq_u16(vpaddlq_u8(w16_0), vpaddlq_u8(w16_1)), 1);
                int16x8_t  ws16  = vreinterpretq_s16_u16(vmovl_u8(w8));
                int16x8_t  scb16 = vrshrq_n_s16(vmlaq_n_s16(vmulq_n_s16(v_iwx_uv, (int16_t)cbL), v_wx_uv, (int16_t)cbR), 4);
                int16x8_t  scr16 = vrshrq_n_s16(vmlaq_n_s16(vmulq_n_s16(v_iwx_uv, (int16_t)crL), v_wx_uv, (int16_t)crR), 4);
                int8x8_t   dcb8  = vmovn_s16(vrshrq_n_s16(vmulq_s16(ws16, scb16), 8));
                int8x8_t   dcr8  = vmovn_s16(vrshrq_n_s16(vmulq_s16(ws16, scr16), 8));
                uint8x16_t uv16  = vld1q_u8(uv_wr + x);
                uint8x8_t  cb8   = vsqadd_u8(vuzp1_u8(vget_low_u8(uv16), vget_high_u8(uv16)), dcb8);
                uint8x8_t  cr8   = vsqadd_u8(vuzp2_u8(vget_low_u8(uv16), vget_high_u8(uv16)), dcr8);
                uint8x8x2_t zp   = vzip_u8(cb8, cr8);
                vst1q_u8(uv_wr + x, vcombine_u8(zp.val[0], zp.val[1]));
            }
        }
    }
#endif
    for (; x + 1u < rx1; x += 2u) {
        uint32_t gx = (x >> 4 < 63u) ? (x >> 4) : 63u;
        uint32_t wx = x & 15u, iwx = 16u - wx;
        uint32_t ly = ((uint32_t)row_ly[gx] * iwx + (uint32_t)row_ly[gx + 1u] * wx + 8u) >> 4;
        int32_t scb = ((int32_t)row_scb[gx] * (int32_t)iwx + (int32_t)row_scb[gx + 1u] * (int32_t)wx + 8) >> 4;
        int32_t scr = ((int32_t)row_scr[gx] * (int32_t)iwx + (int32_t)row_scr[gx + 1u] * (int32_t)wx + 8) >> 4;
        if (ly == 0u && scb == 0 && scr == 0) continue;
        {
            uint32_t y00 = yr0[x], y01 = yr0[x + 1u], y10 = yr1[x], y11 = yr1[x + 1u];
            uint32_t w00 = ((255u - y00) * (255u - (y00 >> 2)) + 128u) >> 8;
            uint32_t w01 = ((255u - y01) * (255u - (y01 >> 2)) + 128u) >> 8;
            uint32_t w10 = ((255u - y10) * (255u - (y10 >> 2)) + 128u) >> 8;
            uint32_t w11 = ((255u - y11) * (255u - (y11 >> 2)) + 128u) >> 8;
            yr0[x]      = fx_clamp_u8((int32_t)(y00 + ((w00 * ly + 128u) >> 8)));
            yr0[x + 1u] = fx_clamp_u8((int32_t)(y01 + ((w01 * ly + 128u) >> 8)));
            yr1[x]      = fx_clamp_u8((int32_t)(y10 + ((w10 * ly + 128u) >> 8)));
            yr1[x + 1u] = fx_clamp_u8((int32_t)(y11 + ((w11 * ly + 128u) >> 8)));
            if (uv_wr) {
                int32_t wp = (int32_t)((w00 + w01 + w10 + w11 + 2u) >> 2);
                uv_wr[x]      = fx_clamp_u8((int32_t)uv_wr[x]      + ((wp * scb + 128) >> 8));
                uv_wr[x + 1u] = fx_clamp_u8((int32_t)uv_wr[x + 1u] + ((wp * scr + 128) >> 8));
            }
        }
    }
}

static void fx_apply_lv_leak_row_1024(
    uint8_t *yr, uint8_t *uv_wr, uint32_t rx0, uint32_t rx1,
    const uint8_t *row_ly, const int8_t *row_scb, const int8_t *row_scr);

static inline void fx_apply_lv_leak_interp_row_l1(
    const ZfLvLeakCache *lk, uint32_t gy, uint32_t wy, uint32_t iwy,
    uint32_t gx0, uint32_t gx1,
    uint8_t *row_ly, int8_t *row_scb, int8_t *row_scr, uint32_t *out_rnz)
{
    const uint8_t *ly0 = lk->ly  + gy * ZF_LV_LEAK_GW, *ly1 = ly0 + ZF_LV_LEAK_GW;
    const int8_t  *cb0 = lk->scb + gy * ZF_LV_LEAK_GW, *cb1 = cb0 + ZF_LV_LEAK_GW;
    const int8_t  *cr0 = lk->scr + gy * ZF_LV_LEAK_GW, *cr1 = cr0 + ZF_LV_LEAK_GW;
    uint32_t gx = gx0, rnz = 0u, z;

    /* Zero full 65-node span so rounded non-1024 EVF ROIs never read uninitialized tile_l1 bytes */
#if defined(__aarch64__) && defined(__ARM_NEON)
    {
        uint8x16_t vz = vdupq_n_u8(0u);
        for (z = 0u; z < 80u; z += 16u) {
            vst1q_u8(row_ly + z, vz);
            vst1q_s8(row_scb + z, vreinterpretq_s8_u8(vz));
            vst1q_s8(row_scr + z, vreinterpretq_s8_u8(vz));
        }
    }
    {
        uint8x8_t v_iwy_u = vdup_n_u8((uint8_t)iwy);
        uint8x8_t v_wy_u  = vdup_n_u8((uint8_t)wy);
        int8x8_t  v_iwy_s = vdup_n_s8((int8_t)iwy);
        int8x8_t  v_wy_s  = vdup_n_s8((int8_t)wy);
        uint8x16_t v_acc  = vdupq_n_u8(0u);
        for (; gx + 16u <= gx1 + 1u; gx += 16u) {
            uint8x16_t a_ly = vld1q_u8(ly0 + gx), b_ly = vld1q_u8(ly1 + gx);
            int8x16_t  a_cb = vld1q_s8(cb0 + gx), b_cb = vld1q_s8(cb1 + gx);
            int8x16_t  a_cr = vld1q_s8(cr0 + gx), b_cr = vld1q_s8(cr1 + gx);
            uint16x8_t ly_lo = vmlal_u8(vmull_u8(vget_low_u8(a_ly), v_iwy_u), vget_low_u8(b_ly), v_wy_u);
            uint16x8_t ly_hi = vmlal_u8(vmull_u8(vget_high_u8(a_ly), v_iwy_u), vget_high_u8(b_ly), v_wy_u);
            int16x8_t  cb_lo = vmlal_s8(vmull_s8(vget_low_s8(a_cb), v_iwy_s), vget_low_s8(b_cb), v_wy_s);
            int16x8_t  cb_hi = vmlal_s8(vmull_s8(vget_high_s8(a_cb), v_iwy_s), vget_high_s8(b_cb), v_wy_s);
            int16x8_t  cr_lo = vmlal_s8(vmull_s8(vget_low_s8(a_cr), v_iwy_s), vget_low_s8(b_cr), v_wy_s);
            int16x8_t  cr_hi = vmlal_s8(vmull_s8(vget_high_s8(a_cr), v_iwy_s), vget_high_s8(b_cr), v_wy_s);
            uint8x16_t vly16 = vrshrn_high_n_u16(vrshrn_n_u16(ly_lo, 4), ly_hi, 4);
            int8x16_t  vcb16 = vrshrn_high_n_s16(vrshrn_n_s16(cb_lo, 4), cb_hi, 4);
            int8x16_t  vcr16 = vrshrn_high_n_s16(vrshrn_n_s16(cr_lo, 4), cr_hi, 4);
            vst1q_u8(row_ly  + gx, vly16);
            vst1q_s8(row_scb + gx, vcb16);
            vst1q_s8(row_scr + gx, vcr16);
            v_acc = vorrq_u8(v_acc, vorrq_u8(vly16, vorrq_u8(vreinterpretq_u8_s8(vcb16),
                                                             vreinterpretq_u8_s8(vcr16))));
        }
        rnz |= (uint32_t)vmaxvq_u8(v_acc);
    }
#else
    for (z = 0u; z < ZF_LV_LEAK_GW + 1u; ++z) {
        row_ly[z] = 0u; row_scb[z] = 0; row_scr[z] = 0;
    }
#endif
    for (; gx <= gx1; ++gx) {
        uint32_t vly = ((uint32_t)ly0[gx] * iwy + (uint32_t)ly1[gx] * wy + 8u) >> 4;
        int32_t  vcb = ((int32_t)cb0[gx] * (int32_t)iwy + (int32_t)cb1[gx] * (int32_t)wy + 8) >> 4;
        int32_t  vcr = ((int32_t)cr0[gx] * (int32_t)iwy + (int32_t)cr1[gx] * (int32_t)wy + 8) >> 4;
        row_ly[gx]  = (uint8_t)vly;
        row_scb[gx] = (int8_t)vcb;
        row_scr[gx] = (int8_t)vcr;
        rnz |= (vly | (uint32_t)(vcb != 0) | (uint32_t)(vcr != 0));
    }
    *out_rnz = rnz;
}

static __attribute__((noinline)) void fx_apply_lv_leak_pair_l1(
    uint8_t *yr0, uint8_t *yr1, uint8_t *uv_wr,
    uint32_t w, uint32_t h, uint32_t y_even,
    const ZfLvLeakCache *lk, uint8_t *scratch_384b)
{
    uint32_t posy = ((2u * y_even + 1u) * ((ZF_LV_LEAK_GH - 1u) << 3)) / (h - 1u);
    uint32_t gy   = posy >> 4;
    uint32_t wy   = posy & 15u, iwy = 16u - wy;
    uint32_t gx0  = lk->gx_min, gx1 = lk->gx_max, rnz = 0u;
    uint8_t *row_ly  = scratch_384b;
    int8_t  *row_scb = (int8_t *)(void *)(scratch_384b + 128u);
    int8_t  *row_scr = row_scb + 128u;

    if (gy >= ZF_LV_LEAK_GH - 1u) { gy = ZF_LV_LEAK_GH - 2u; wy = 16u; iwy = 0u; }
    if ((lk->row_nz[gy] | lk->row_nz[gy + 1u]) == 0u) return;

    fx_apply_lv_leak_interp_row_l1(lk, gy, wy, iwy, gx0, gx1, row_ly, row_scb, row_scr, &rnz);
    if (rnz == 0u) return;

    if (w == 1024u) {
        fx_apply_lv_leak_pair_1024(yr0, yr1, uv_wr, lk->roi_x0, lk->roi_x1, row_ly, row_scb, row_scr);
    } else {
        uint32_t wm1 = w - 1u;
        uint32_t x = (uint32_t)lk->roi_x0 & ~1u;
        for (; x + 1u < (uint32_t)lk->roi_x1; x += 2u) {
            uint32_t posx = (x * ((ZF_LV_LEAK_GW - 1u) << 4)) / wm1;
            uint32_t gxi  = posx >> 4;
            uint32_t wx   = posx & 15u, iwx = 16u - wx;
            uint32_t ly, y00, y01, y10, y11, w00, w01, w10, w11;
            int32_t scb, scr;
            if (gxi >= ZF_LV_LEAK_GW - 1u) { gxi = ZF_LV_LEAK_GW - 2u; wx = 16u; iwx = 0u; }
            ly  = ((uint32_t)row_ly[gxi]  * iwx + (uint32_t)row_ly[gxi + 1u]  * wx + 8u) >> 4;
            scb = ((int32_t)row_scb[gxi] * (int32_t)iwx + (int32_t)row_scb[gxi + 1u] * (int32_t)wx + 8) >> 4;
            scr = ((int32_t)row_scr[gxi] * (int32_t)iwx + (int32_t)row_scr[gxi + 1u] * (int32_t)wx + 8) >> 4;
            if (ly == 0u && scb == 0 && scr == 0) continue;
            y00 = yr0[x]; y01 = yr0[x + 1u]; y10 = yr1[x]; y11 = yr1[x + 1u];
            w00 = ((255u - y00) * (255u - (y00 >> 2)) + 128u) >> 8;
            w01 = ((255u - y01) * (255u - (y01 >> 2)) + 128u) >> 8;
            w10 = ((255u - y10) * (255u - (y10 >> 2)) + 128u) >> 8;
            w11 = ((255u - y11) * (255u - (y11 >> 2)) + 128u) >> 8;
            yr0[x]      = fx_clamp_u8((int32_t)(y00 + ((w00 * ly + 128u) >> 8)));
            yr0[x + 1u] = fx_clamp_u8((int32_t)(y01 + ((w01 * ly + 128u) >> 8)));
            yr1[x]      = fx_clamp_u8((int32_t)(y10 + ((w10 * ly + 128u) >> 8)));
            yr1[x + 1u] = fx_clamp_u8((int32_t)(y11 + ((w11 * ly + 128u) >> 8)));
            if (uv_wr) {
                int32_t wp = (int32_t)((w00 + w01 + w10 + w11 + 2u) >> 2);
                uv_wr[x]      = fx_clamp_u8((int32_t)uv_wr[x]      + ((wp * scb + 128) >> 8));
                uv_wr[x + 1u] = fx_clamp_u8((int32_t)uv_wr[x + 1u] + ((wp * scr + 128) >> 8));
            }
        }
    }
}

static __attribute__((noinline)) void fx_apply_lv_leak_single_l1(
    uint8_t *yr, uint8_t *uv_wr,
    uint32_t w, uint32_t h, uint32_t y,
    const ZfLvLeakCache *lk, uint8_t *scratch_384b)
{
    uint32_t posy = (y * ((ZF_LV_LEAK_GH - 1u) << 4)) / (h - 1u);
    uint32_t gy   = posy >> 4;
    uint32_t wy   = posy & 15u, iwy = 16u - wy;
    uint32_t gx0  = lk->gx_min, gx1 = lk->gx_max, rnz = 0u;
    uint8_t *row_ly  = scratch_384b;
    int8_t  *row_scb = (int8_t *)(void *)(scratch_384b + 128u);
    int8_t  *row_scr = row_scb + 128u;

    if (gy >= ZF_LV_LEAK_GH - 1u) { gy = ZF_LV_LEAK_GH - 2u; wy = 16u; iwy = 0u; }
    if ((lk->row_nz[gy] | lk->row_nz[gy + 1u]) == 0u) return;

    fx_apply_lv_leak_interp_row_l1(lk, gy, wy, iwy, gx0, gx1, row_ly, row_scb, row_scr, &rnz);
    if (rnz == 0u) return;

    if (w == 1024u) {
        fx_apply_lv_leak_row_1024(yr, uv_wr, lk->roi_x0, lk->roi_x1, row_ly, row_scb, row_scr);
    } else {
        uint32_t wm1 = w - 1u;
        uint32_t x = (uint32_t)lk->roi_x0 & ~1u;
        for (; x + 1u < (uint32_t)lk->roi_x1; x += 2u) {
            uint32_t posx = (x * ((ZF_LV_LEAK_GW - 1u) << 4)) / wm1;
            uint32_t gxi  = posx >> 4;
            uint32_t wx   = posx & 15u, iwx = 16u - wx;
            uint32_t ly, y0, y1, w0, w1;
            int32_t scb, scr;
            if (gxi >= ZF_LV_LEAK_GW - 1u) { gxi = ZF_LV_LEAK_GW - 2u; wx = 16u; iwx = 0u; }
            ly  = ((uint32_t)row_ly[gxi]  * iwx + (uint32_t)row_ly[gxi + 1u]  * wx + 8u) >> 4;
            scb = ((int32_t)row_scb[gxi] * (int32_t)iwx + (int32_t)row_scb[gxi + 1u] * (int32_t)wx + 8) >> 4;
            scr = ((int32_t)row_scr[gxi] * (int32_t)iwx + (int32_t)row_scr[gxi + 1u] * (int32_t)wx + 8) >> 4;
            if (ly == 0u && scb == 0 && scr == 0) continue;
            y0 = yr[x]; y1 = yr[x + 1u];
            w0 = ((255u - y0) * (255u - (y0 >> 2)) + 128u) >> 8;
            w1 = ((255u - y1) * (255u - (y1 >> 2)) + 128u) >> 8;
            yr[x]      = fx_clamp_u8((int32_t)(y0 + ((w0 * ly + 128u) >> 8)));
            yr[x + 1u] = fx_clamp_u8((int32_t)(y1 + ((w1 * ly + 128u) >> 8)));
            if (uv_wr) {
                int32_t wp = (int32_t)((w0 + w1 + 1u) >> 1);
                uv_wr[x]      = fx_clamp_u8((int32_t)uv_wr[x]      + ((wp * scb + 128) >> 8));
                uv_wr[x + 1u] = fx_clamp_u8((int32_t)uv_wr[x + 1u] + ((wp * scr + 128) >> 8));
            }
        }
    }
}

static __attribute__((noinline)) void fx_apply_lv_leak_row_1024(
    uint8_t *yr, uint8_t *uv_wr, uint32_t rx0, uint32_t rx1,
    const uint8_t *row_ly, const int8_t *row_scb, const int8_t *row_scr)
{
    uint32_t x = rx0;
#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint8_t k_wx16[16]     = { 0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u,
                                            8u,  9u, 10u, 11u, 12u, 13u, 14u, 15u };
    static const uint8_t k_iwx16[16]    = {16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u,
                                            8u,  7u,  6u,  5u,  4u,  3u,  2u,  1u };
    static const int16_t k_wx_uv16[8]   = { 0,  2,  4,  6,  8, 10, 12, 14 };
    static const int16_t k_iwx_uv16[8]  = {16, 14, 12, 10,  8,  6,  4,  2 };
    const uint8x16_t v_wx16   = vld1q_u8(k_wx16);
    const uint8x16_t v_iwx16  = vld1q_u8(k_iwx16);
    const int16x8_t  v_wx_uv  = vld1q_s16(k_wx_uv16);
    const int16x8_t  v_iwx_uv = vld1q_s16(k_iwx_uv16);

    for (; x + 16u <= rx1; x += 16u) {
        uint32_t gx  = x >> 4;
        uint32_t lyL = row_ly[gx], lyR = row_ly[gx + 1u];
        int32_t  cbL = row_scb[gx], cbR = row_scb[gx + 1u];
        int32_t  crL = row_scr[gx], crR = row_scr[gx + 1u];

        if ((lyL | lyR) == 0u && (cbL | cbR | crL | crR) == 0) continue;

        {
            uint8x16_t y16   = vld1q_u8(yr + x);
            uint8x16_t inv_y = vmvnq_u8(y16);
            uint8x16_t sh8   = vmvnq_u8(vshrq_n_u8(y16, 2));
            uint8x16_t w16   = vrshrn_high_n_u16(vrshrn_n_u16(vmull_u8(vget_low_u8(inv_y), vget_low_u8(sh8)), 8),
                                                 vmull_high_u8(inv_y, sh8), 8);
            uint8x16_t bL16  = vdupq_n_u8((uint8_t)lyL);
            uint8x16_t bR16  = vdupq_n_u8((uint8_t)lyR);
            uint16x8_t m_lo  = vmlal_u8(vmull_u8(vget_low_u8(bL16), vget_low_u8(v_iwx16)),
                                        vget_low_u8(bR16), vget_low_u8(v_wx16));
            uint16x8_t m_hi  = vmlal_high_u8(vmull_high_u8(bL16, v_iwx16), bR16, v_wx16);
            uint8x16_t ly16  = vrshrn_high_n_u16(vrshrn_n_u16(m_lo, 4), m_hi, 4);
            uint8x16_t dy16  = vrshrn_high_n_u16(vrshrn_n_u16(vmull_u8(vget_low_u8(w16), vget_low_u8(ly16)), 8),
                                                 vmull_high_u8(w16, ly16), 8);
            vst1q_u8(yr + x, vqaddq_u8(y16, dy16));

            if (uv_wr) {
                uint8x8_t  w8    = vrshrn_n_u16(vpaddlq_u8(w16), 1);
                int16x8_t  ws16  = vreinterpretq_s16_u16(vmovl_u8(w8));
                int16x8_t  scb16 = vrshrq_n_s16(vmlaq_n_s16(vmulq_n_s16(v_iwx_uv, (int16_t)cbL), v_wx_uv, (int16_t)cbR), 4);
                int16x8_t  scr16 = vrshrq_n_s16(vmlaq_n_s16(vmulq_n_s16(v_iwx_uv, (int16_t)crL), v_wx_uv, (int16_t)crR), 4);
                int8x8_t   dcb8  = vmovn_s16(vrshrq_n_s16(vmulq_s16(ws16, scb16), 8));
                int8x8_t   dcr8  = vmovn_s16(vrshrq_n_s16(vmulq_s16(ws16, scr16), 8));
                uint8x16_t uv16  = vld1q_u8(uv_wr + x);
                uint8x8_t  cb8   = vsqadd_u8(vuzp1_u8(vget_low_u8(uv16), vget_high_u8(uv16)), dcb8);
                uint8x8_t  cr8   = vsqadd_u8(vuzp2_u8(vget_low_u8(uv16), vget_high_u8(uv16)), dcr8);
                uint8x8x2_t zp   = vzip_u8(cb8, cr8);
                vst1q_u8(uv_wr + x, vcombine_u8(zp.val[0], zp.val[1]));
            }
        }
    }
#endif
    for (; x + 1u < rx1; x += 2u) {
        uint32_t gx = (x >> 4 < 63u) ? (x >> 4) : 63u;
        uint32_t wx = x & 15u, iwx = 16u - wx;
        uint32_t ly = ((uint32_t)row_ly[gx] * iwx + (uint32_t)row_ly[gx + 1u] * wx + 8u) >> 4;
        int32_t scb = ((int32_t)row_scb[gx] * (int32_t)iwx + (int32_t)row_scb[gx + 1u] * (int32_t)wx + 8) >> 4;
        int32_t scr = ((int32_t)row_scr[gx] * (int32_t)iwx + (int32_t)row_scr[gx + 1u] * (int32_t)wx + 8) >> 4;
        if (ly == 0u && scb == 0 && scr == 0) continue;
        {
            uint32_t y0 = yr[x], y1 = yr[x + 1u];
            uint32_t w0 = ((255u - y0) * (255u - (y0 >> 2)) + 128u) >> 8;
            uint32_t w1 = ((255u - y1) * (255u - (y1 >> 2)) + 128u) >> 8;
            yr[x]      = fx_clamp_u8((int32_t)(y0 + ((w0 * ly + 128u) >> 8)));
            yr[x + 1u] = fx_clamp_u8((int32_t)(y1 + ((w1 * ly + 128u) >> 8)));
            if (uv_wr) {
                int32_t wp = (int32_t)((w0 + w1 + 1u) >> 1);
                uv_wr[x]      = fx_clamp_u8((int32_t)uv_wr[x]      + ((wp * scb + 128) >> 8));
                uv_wr[x + 1u] = fx_clamp_u8((int32_t)uv_wr[x + 1u] + ((wp * scr + 128) >> 8));
            }
        }
    }
}

static __attribute__((noinline)) void fx_apply_lv_cached_leak(
    const ZfLvFrameParams *p, const ZfLvLeakCache *lk, int inv_y, int inv_uv)
{
    uint32_t w = p->w, h = p->h;
    uint32_t gx0, gx1, gy0, gy1, roi_x0, roi_x1, y_min, y_max, y, hm1, wm1;
    uint32_t last_inv_uv_y = 0xffffffffu;
    uint8_t *row_ly;
    int8_t  *row_scb, *row_scr;

    if (!lk || lk->magic != ZF_LV_LEAK_MAGIC || lk->gx_min > lk->gx_max || lk->gy_min > lk->gy_max || w < 16u || h < 16u) {
        return;
    }

    gx0 = lk->gx_min; gx1 = lk->gx_max;
    gy0 = lk->gy_min; gy1 = lk->gy_max;
    roi_x0 = (gx0 * w) / (ZF_LV_LEAK_GW - 1u);
    roi_x1 = ((gx1 * w) + (ZF_LV_LEAK_GW - 2u)) / (ZF_LV_LEAK_GW - 1u);
    y_min  = (gy0 * h) / (ZF_LV_LEAK_GH - 1u);
    y_max  = ((gy1 * h) + (ZF_LV_LEAK_GH - 2u)) / (ZF_LV_LEAK_GH - 1u);

    roi_x0 &= ~15u;
    roi_x1 = (roi_x1 + 15u) & ~15u;
    if (roi_x1 > w) roi_x1 = w;
    if (y_max  > h) y_max  = h;
    if (roi_x0 >= roi_x1 || y_min >= y_max) return;

    if (inv_y || (inv_uv && p->uv_crop && !p->is_bw)) {
        for (y = y_min; y < y_max; ++y) {
            if (inv_y) {
                fx_dcache_inv_nodsb(p->y_crop + (uint64_t)y * p->ystride + roi_x0, roi_x1 - roi_x0);
            }
            if (inv_uv && p->uv_crop && !p->is_bw) {
                uint32_t uv_y = p->is_nv12 ? (y >> 1) : y;
                if (uv_y != last_inv_uv_y) {
                    fx_dcache_inv_nodsb(p->uv_crop + (uint64_t)uv_y * p->uvstride + roi_x0, roi_x1 - roi_x0);
                    last_inv_uv_y = uv_y;
                }
            }
        }
        fx_dsb_sy();
    }

    row_ly  = (uint8_t *)(void *)p->hdf_scratch->row_bloom_q4;
    row_scb = (int8_t *)(void *)(row_ly + 128u);
    row_scr = row_scb + 128u;
    hm1     = h - 1u;
    wm1     = w - 1u;

    for (y = y_min; y < y_max; ++y) {
        uint32_t posy = (y * ((ZF_LV_LEAK_GH - 1u) << 4)) / hm1;
        uint32_t gy   = posy >> 4;
        uint32_t wy   = posy & 15u, iwy = 16u - wy;
        uint32_t rnz  = 0u;
        uint8_t *yr    = p->y_crop + (uint64_t)y * p->ystride;
        uint8_t *uv_wr = (uint8_t *)0;

        if (gy >= ZF_LV_LEAK_GH - 1u) { gy = ZF_LV_LEAK_GH - 2u; wy = 16u; iwy = 0u; }
        if ((lk->row_nz[gy] | lk->row_nz[gy + 1u]) == 0u) continue;

        fx_apply_lv_leak_interp_row_l1(lk, gy, wy, iwy, gx0, gx1, row_ly, row_scb, row_scr, &rnz);
        if (rnz == 0u) continue;

        if (!p->is_bw && p->uv_crop && (!p->is_nv12 || (y & 1u) == 0u)) {
            uint32_t uv_y = p->is_nv12 ? (y >> 1) : y;
            uv_wr = p->uv_crop + (uint64_t)uv_y * p->uvstride;
        }

        if (w == 1024u) {
            fx_apply_lv_leak_row_1024(yr, uv_wr, roi_x0, roi_x1, row_ly, row_scb, row_scr);
        } else {
            uint32_t x = roi_x0 & ~1u;
            for (; x + 1u < roi_x1; x += 2u) {
                uint32_t posx = (x * ((ZF_LV_LEAK_GW - 1u) << 4)) / wm1;
                uint32_t gxi  = posx >> 4;
                uint32_t wx   = posx & 15u, iwx = 16u - wx;
                uint32_t ly, y0, y1, w0, w1;
                int32_t scb, scr;
                if (gxi >= ZF_LV_LEAK_GW - 1u) { gxi = ZF_LV_LEAK_GW - 2u; wx = 16u; iwx = 0u; }
                ly  = ((uint32_t)row_ly[gxi]  * iwx + (uint32_t)row_ly[gxi + 1u]  * wx + 8u) >> 4;
                scb = ((int32_t)row_scb[gxi] * (int32_t)iwx + (int32_t)row_scb[gxi + 1u] * (int32_t)wx + 8) >> 4;
                scr = ((int32_t)row_scr[gxi] * (int32_t)iwx + (int32_t)row_scr[gxi + 1u] * (int32_t)wx + 8) >> 4;
                if (ly == 0u && scb == 0 && scr == 0) continue;
                y0 = yr[x]; y1 = yr[x + 1u];
                w0 = ((255u - y0) * (255u - (y0 >> 2)) + 128u) >> 8;
                w1 = ((255u - y1) * (255u - (y1 >> 2)) + 128u) >> 8;
                yr[x]      = fx_clamp_u8((int32_t)(y0 + ((w0 * ly + 128u) >> 8)));
                yr[x + 1u] = fx_clamp_u8((int32_t)(y1 + ((w1 * ly + 128u) >> 8)));
                if (uv_wr) {
                    int32_t wp = (int32_t)((w0 + w1 + 1u) >> 1);
                    uv_wr[x]      = fx_clamp_u8((int32_t)uv_wr[x]      + ((wp * scb + 128) >> 8));
                    uv_wr[x + 1u] = fx_clamp_u8((int32_t)uv_wr[x + 1u] + ((wp * scr + 128) >> 8));
                }
            }
        }
        fx_dcache_clean_inv_nodsb(yr + roi_x0, roi_x1 - roi_x0);
        if (uv_wr) fx_dcache_clean_inv_nodsb(uv_wr + roi_x0, roi_x1 - roi_x0);
    }
    fx_dsb_sy();
}

/* Find up to 2 tight 16px-aligned non-zero X segments for an 8-row leak band (100% bit-exact!).
 * Eliminates sweeping dead center pixels on dual-edge (style 5) and curved diagonal leaks. */
static uint32_t fx_leak_find_band_segs(
    const uint16_t *ly0, const int16_t *cb0, const int16_t *cr0,
    const uint16_t *ly1, const int16_t *cb1, const int16_t *cr1,
    uint32_t a0, uint32_t a1, uint32_t roi_x0, uint32_t roi_x1,
    uint32_t out_x0[2], uint32_t out_x1[2])
{
    uint32_t nseg = 0u, ai;
    for (ai = a0; ai <= a1; ++ai) {
        if ((ly0[ai] | ly1[ai]) == 0u &&
            (cb0[ai] | cb1[ai] | cr0[ai] | cr1[ai]) == 0) {
            continue;
        }
        {
            uint32_t px0 = (ai > 0u) ? ((ai - 1u) << 3) : 0u;
            uint32_t px1 = (ai + 2u) << 3;
            px0 &= ~15u;
            px1 = (px1 + 15u) & ~15u;
            if (px0 < roi_x0) px0 = roi_x0;
            if (px1 > roi_x1) px1 = roi_x1;
            if (px0 >= px1) continue;
            if (nseg == 0u) {
                out_x0[0] = px0;
                out_x1[0] = px1;
                nseg = 1u;
            } else if (px0 <= out_x1[nseg - 1u] + 256u) {
                if (px1 > out_x1[nseg - 1u]) out_x1[nseg - 1u] = px1;
            } else if (nseg < 2u) {
                out_x0[1] = px0;
                out_x1[1] = px1;
                nseg = 2u;
            } else {
                if (px1 > out_x1[1]) out_x1[1] = px1;
            }
        }
    }
    return nseg;
}

static __attribute__((noinline)) void fx_apply_still_light_leak(
    uint8_t *y_buf, uint8_t *uv_buf, uint32_t w, uint32_t h,
    uint32_t ystride, uint32_t uvstride, uint32_t yuv_fmt,
    uint32_t leak_mode, uint32_t leak_seed, uint32_t is_bw,
    int cache_flags, ZfHdfScratch *sc)
{
    int do_inv_y    = ((cache_flags & 1) == 0);
    int do_clean_y  = ((cache_flags & 2) == 0);
    int do_clean_uv = ((cache_flags & 4) == 0);
    int do_inv_uv   = ((cache_flags & 8) == 0);
    ZfLeakScratch *ls;
    uint32_t pal = 0u, tier_gain = 0u, nlobe = 0u;
    uint32_t gx, gy, y, hm1, a0, a1, step;
    uint32_t gx_min = FX_LEAK_GW, gx_max = 0u, gy_min = FX_LEAK_GH, gy_max = 0u;
    uint32_t roi_x0, roi_x1, y_min, y_max;
    uint16_t *p0_ly, *p1_ly, *tmp_ly;
    int16_t  *p0_cb, *p0_cr, *p1_cb, *p1_cr, *tmp_cb, *tmp_cr;
    uint32_t nz0, nz1;

    if (!y_buf || !sc || w < 16u || w > FX_LEAK_MAX_W || h < 16u || h > 6144u ||
        leak_mode == ZF_PHOTO_FX_LEAK_OFF || leak_mode > ZF_PHOTO_FX_LEAK_RETRO) {
        return;
    }

    ls = (ZfLeakScratch *)(void *)sc;
    fx_build_leak_archetype(leak_mode, leak_seed, ls->lobes, &nlobe, &pal, &tier_gain);

    /* Evaluate smooth (1 - r^2)^3 domes across padded 128x88 2D field */
    for (gy = 0u; gy < FX_LEAK_GH; ++gy) {
        int32_t v = ((int32_t)gy - 2) * 1024 / (int32_t)(FX_LEAK_GH - 5u);
        for (gx = 0u; gx < FX_LEAK_GW; ++gx) {
            int32_t u = ((int32_t)gx - 2) * 1024 / (int32_t)(FX_LEAK_GW - 5u);
            uint32_t idx = gy * FX_LEAK_GW + gx;
            fx_leak_eval_lobes_at_uv(ls->lobes, nlobe, u, v, &ls->g_main[idx], &ls->g_sec[idx]);
        }
    }

    /* 3-pass separable Gaussian diffusion guarantees band-limited C^2 smoothness */
    fx_build_leak_blur3_grid(ls->g_main, ls->g_tmp);
    fx_build_leak_blur3_grid(ls->g_sec,  ls->g_tmp);

    for (gy = 0u; gy < FX_LEAK_GH; ++gy) {
        for (gx = 0u; gx < FX_LEAK_GW; ++gx) {
            if ((ls->g_main[gy * FX_LEAK_GW + gx] | ls->g_sec[gy * FX_LEAK_GW + gx]) != 0u) {
                if (gx < gx_min) gx_min = gx;
                if (gx > gx_max) gx_max = gx;
                if (gy < gy_min) gy_min = gy;
                if (gy > gy_max) gy_max = gy;
            }
        }
    }
    if (gx_min > gx_max || gy_min > gy_max) return;

    fx_build_leak_init_tables(ls, w, leak_mode, pal);

    /* Expand active grid support by +-3 cells for 4-tap Cubic B-Spline zero-value/zero-slope boundary */
    gx_min = (gx_min > 3u) ? (gx_min - 3u) : 0u;
    gx_max = (gx_max + 3u < FX_LEAK_GW) ? (gx_max + 3u) : (FX_LEAK_GW - 1u);
    gy_min = (gy_min > 3u) ? (gy_min - 3u) : 0u;
    gy_max = (gy_max + 3u < FX_LEAK_GH) ? (gy_max + 3u) : (FX_LEAK_GH - 1u);

    roi_x0 = (gx_min <= 2u) ? 0u : (uint32_t)(((uint64_t)(gx_min - 2u) * (uint64_t)w) / (FX_LEAK_GW - 5u));
    roi_x1 = (gx_max >= FX_LEAK_GW - 3u) ? w : (uint32_t)(((uint64_t)(gx_max - 1u) * (uint64_t)w + (FX_LEAK_GW - 6u)) / (FX_LEAK_GW - 5u));
    y_min  = (gy_min <= 2u) ? 0u : (uint32_t)(((uint64_t)(gy_min - 2u) * (uint64_t)h) / (FX_LEAK_GH - 5u));
    y_max  = (gy_max >= FX_LEAK_GH - 3u) ? h : (uint32_t)(((uint64_t)(gy_max - 1u) * (uint64_t)h + (FX_LEAK_GH - 6u)) / (FX_LEAK_GH - 5u));

    roi_x0 &= ~15u;
    roi_x1 = (roi_x1 + 15u) & ~15u;
    if (roi_x1 > w) roi_x1 = w;
    if (y_max > h)  y_max  = h;
    if (roi_x0 >= roi_x1 || y_min >= y_max) return;

    /* Zero full 128-node row buffers so 4-tap cubic B-spline reads at rounded ROI boundaries
     * NEVER sample stale ZfHdfScratch garbage as a vertical stripe! */
    for (gx = 0u; gx < FX_LEAK_GW; ++gx) {
        ls->row_m[gx] = 0u;
        ls->row_s[gx] = 0u;
    }
    hm1    = (h > 1u) ? (h - 1u) : 1u;
    a0     = (roi_x0 & ~1u) >> 3;
    a1     = ((roi_x1 + 15u) >> 3) + 1u;
    {
        uint32_t max_anc = (w >> 3) + 1u;
        if (max_anc >= FX_LEAK_MAX_ANC) max_anc = FX_LEAK_MAX_ANC - 1u;
        if (a1 > max_anc) a1 = max_anc;
    }
    step   = (h >= 2000u) ? 8u : ((h >= 1000u) ? 4u : 1u);

    p0_ly  = ls->anc0_ly; p0_cb = ls->anc0_cb; p0_cr = ls->anc0_cr;
    p1_ly  = ls->anc1_ly; p1_cb = ls->anc1_cb; p1_cr = ls->anc1_cr;
    tmp_ly = ls->anc_lr;  tmp_cb = (int16_t *)(void *)ls->anc_lg; tmp_cr = (int16_t *)(void *)ls->anc_lb;

    nz0 = fx_build_leak_eval_row_anchors(ls, y_min, hm1, gx_min, gx_max, a0, a1,
                                         tier_gain, is_bw, p0_ly, p0_cb, p0_cr);
    if (step == 1u || y_min + 1u >= y_max) {
        if (do_inv_y || (do_inv_uv && !is_bw && uv_buf)) {
            uint32_t last_inv_uv_y = 0xffffffffu;
            for (y = y_min; y < y_max; ++y) {
                if (do_inv_y) {
                    fx_dcache_inv_nodsb(y_buf + (uint64_t)y * ystride + roi_x0, roi_x1 - roi_x0);
                }
                if (do_inv_uv && !is_bw && uv_buf) {
                    uint32_t uv_y = (yuv_fmt == 1u) ? (y >> 1) : y;
                    if (uv_y != last_inv_uv_y) {
                        fx_dcache_inv_nodsb(uv_buf + (uint64_t)uv_y * uvstride + roi_x0, roi_x1 - roi_x0);
                        last_inv_uv_y = uv_y;
                    }
                }
            }
            fx_dsb_sy();
        }
        for (y = y_min; y < y_max; ++y) {
            uint8_t *yr    = y_buf + (uint64_t)y * ystride;
            uint8_t *uv_wr = (!is_bw && uv_buf && (yuv_fmt == 0u || (y & 1u) == 0u))
                ? (uv_buf + (uint64_t)((yuv_fmt == 1u) ? (y >> 1) : y) * uvstride) : (uint8_t *)0;
            if (y != y_min) {
                nz0 = fx_build_leak_eval_row_anchors(ls, y, hm1, gx_min, gx_max, a0, a1,
                                                     tier_gain, is_bw, p0_ly, p0_cb, p0_cr);
            }
            if (nz0 != 0u) {
                fx_apply_leak_row_from_anchors(yr, uv_wr, roi_x0, roi_x1, y, p0_ly, p0_cb, p0_cr);
                if (do_clean_y)           fx_dcache_clean_inv_nodsb(yr + roi_x0, roi_x1 - roi_x0);
                if (do_clean_uv && uv_wr) fx_dcache_clean_inv_nodsb(uv_wr + roi_x0, roi_x1 - roi_x0);
            }
        }
    } else {
        uint32_t y_blk = y_min;
        while (y_blk < y_max - 1u) {
            uint32_t y_end = y_blk + step;
            uint32_t cur_step, k, s;
            uint32_t sx0[2], sx1[2], nseg;
            if (y_end >= y_max) y_end = y_max - 1u;
            cur_step = y_end - y_blk;
            nz1 = fx_build_leak_eval_row_anchors(ls, y_end, hm1, gx_min, gx_max, a0, a1,
                                                 tier_gain, is_bw, p1_ly, p1_cb, p1_cr);
            if ((nz0 | nz1) != 0u) {
                nseg = fx_leak_find_band_segs(p0_ly, p0_cb, p0_cr, p1_ly, p1_cb, p1_cr,
                                              a0, a1, roi_x0, roi_x1, sx0, sx1);
                if (nseg > 0u) {
                    /* V8.5.1: Tight per-band dc ivac ONLY on active segments (skips empty center!) */
                    if (do_inv_y || (do_inv_uv && !is_bw && uv_buf)) {
                        for (k = 0u; k < cur_step; ++k) {
                            uint32_t yy = y_blk + k;
                            uint8_t *yr = y_buf + (uint64_t)yy * ystride;
                            uint8_t *uv_wr = (!is_bw && uv_buf && (yuv_fmt == 0u || (yy & 1u) == 0u))
                                ? (uv_buf + (uint64_t)((yuv_fmt == 1u) ? (yy >> 1) : yy) * uvstride) : (uint8_t *)0;
                            for (s = 0u; s < nseg; ++s) {
                                if (do_inv_y)          fx_dcache_inv_nodsb(yr + sx0[s], sx1[s] - sx0[s]);
                                if (do_inv_uv && uv_wr) fx_dcache_inv_nodsb(uv_wr + sx0[s], sx1[s] - sx0[s]);
                            }
                        }
                        fx_dsb_sy();
                    }
                    /* Process y_blk directly from p0 */
                    if (nz0 != 0u) {
                        uint8_t *yr    = y_buf + (uint64_t)y_blk * ystride;
                        uint8_t *uv_wr = (!is_bw && uv_buf && (yuv_fmt == 0u || (y_blk & 1u) == 0u))
                            ? (uv_buf + (uint64_t)((yuv_fmt == 1u) ? (y_blk >> 1) : y_blk) * uvstride) : (uint8_t *)0;
                        for (s = 0u; s < nseg; ++s) {
                            fx_apply_leak_row_from_anchors(yr, uv_wr, sx0[s], sx1[s], y_blk, p0_ly, p0_cb, p0_cr);
                            if (do_clean_y)           fx_dcache_clean_inv_nodsb(yr + sx0[s], sx1[s] - sx0[s]);
                            if (do_clean_uv && uv_wr) fx_dcache_clean_inv_nodsb(uv_wr + sx0[s], sx1[s] - sx0[s]);
                        }
                    }
                    /* Interpolate interior rows [y_blk+1 .. y_end-1] ONLY over tight active segments */
                    for (k = 1u; k < cur_step; ++k) {
                        uint32_t yy = y_blk + k;
                        uint8_t *yr    = y_buf + (uint64_t)yy * ystride;
                        uint8_t *uv_wr = (!is_bw && uv_buf && (yuv_fmt == 0u || (yy & 1u) == 0u))
                            ? (uv_buf + (uint64_t)((yuv_fmt == 1u) ? (yy >> 1) : yy) * uvstride) : (uint8_t *)0;
                        for (s = 0u; s < nseg; ++s) {
                            uint32_t sa0 = (sx0[s] & ~1u) >> 3;
                            uint32_t sa1 = ((sx1[s] + 15u) >> 3) + 1u;
                            if (sa1 > a1) sa1 = a1;
                            fx_apply_leak_interp_anchors_neon(tmp_ly, tmp_cb, tmp_cr,
                                                              p0_ly, p0_cb, p0_cr,
                                                              p1_ly, p1_cb, p1_cr,
                                                              sa0, sa1, k, cur_step);
                            fx_apply_leak_row_from_anchors(yr, uv_wr, sx0[s], sx1[s], yy, tmp_ly, tmp_cb, tmp_cr);
                            if (do_clean_y)           fx_dcache_clean_inv_nodsb(yr + sx0[s], sx1[s] - sx0[s]);
                            if (do_clean_uv && uv_wr) fx_dcache_clean_inv_nodsb(uv_wr + sx0[s], sx1[s] - sx0[s]);
                        }
                    }
                }
            }
            /* Swap band boundaries */
            {
                uint16_t *t_ly = p0_ly; p0_ly = p1_ly; p1_ly = t_ly;
                int16_t  *t_cb = p0_cb; p0_cb = p1_cb; p1_cb = t_cb;
                int16_t  *t_cr = p0_cr; p0_cr = p1_cr; p1_cr = t_cr;
                nz0 = nz1;
            }
            y_blk = y_end;
        }
        /* Final row y_max - 1 */
        if (nz0 != 0u) {
            uint32_t yy = y_max - 1u, s;
            uint32_t sx0[2], sx1[2];
            uint32_t nseg = fx_leak_find_band_segs(p0_ly, p0_cb, p0_cr, p0_ly, p0_cb, p0_cr,
                                                   a0, a1, roi_x0, roi_x1, sx0, sx1);
            if (nseg > 0u) {
                uint8_t *yr    = y_buf + (uint64_t)yy * ystride;
                uint8_t *uv_wr = (!is_bw && uv_buf && (yuv_fmt == 0u || (yy & 1u) == 0u))
                    ? (uv_buf + (uint64_t)((yuv_fmt == 1u) ? (yy >> 1) : yy) * uvstride) : (uint8_t *)0;
                if (do_inv_y || (do_inv_uv && uv_wr)) {
                    for (s = 0u; s < nseg; ++s) {
                        if (do_inv_y)           fx_dcache_inv_nodsb(yr + sx0[s], sx1[s] - sx0[s]);
                        if (do_inv_uv && uv_wr) fx_dcache_inv_nodsb(uv_wr + sx0[s], sx1[s] - sx0[s]);
                    }
                    fx_dsb_sy();
                }
                for (s = 0u; s < nseg; ++s) {
                    fx_apply_leak_row_from_anchors(yr, uv_wr, sx0[s], sx1[s], yy, p0_ly, p0_cb, p0_cr);
                    if (do_clean_y)           fx_dcache_clean_inv_nodsb(yr + sx0[s], sx1[s] - sx0[s]);
                    if (do_clean_uv && uv_wr) fx_dcache_clean_inv_nodsb(uv_wr + sx0[s], sx1[s] - sx0[s]);
                }
            }
        }
    }
    if (do_clean_y || do_clean_uv) fx_dsb_sy();
}

/* ---------------- Stage 3 (V8.4.1): True 2D Isotropic Multi-Scale Emulsion Grain ----------------
 *   - Per-pixel 3-stream Gaussian white noise across all 24.4M pixels (0 512px tile repetition!)
 *   - Streaming 12-row WBWA ring buffer inside ZfHdfScratch (0 extra .bss, 0% int8 clipping!):
 *       * Coarse silver-halide shadow clump: radially symmetric 5x5 Binomial B_4 x B_4 (FWHM ~ 2.4 px)
 *       * Fine midtone/highlight micro-crystal: 75% 3x3 Binomial + 25% 1x1 crystal (FWHM ~ 1.4 px)
 *       * Color-negative dye-cloud UV chroma: decorrelated 5x5 smooth cloud (0 4x4 square blocks!)
 *   - Smooth 64-bin (Y >> 2, vqtbl4q_u8) H&D negative-film toe/shoulder density envelopes
 *   - 100% phase-invariant (0 2x2 mosaic grid!) and zero DC brightness shift
 * ----------------------------------------------------------------------------------------------- */

#define FX_GRAIN_PAD       16u
#define FX_GRAIN_STRIDE    (FX_JPEG_MAX_W + 2u * FX_GRAIN_PAD)        /* 8,224 B */
#define FX_GRAIN_HALF_W    ((FX_JPEG_MAX_W >> 1) + 2u * FX_GRAIN_PAD) /* 4,128 B */

/* V8.6.0 Opt-3+: L1D-resident 2D coprime dual-tile (128x64 + 112x56 5x5 clumps, 96x48 3x3 fine)
 * + zero-memory 1-register inline micro-dither (infinite fine period, full Y+UV dye cloud!). */

static const uint8_t k_neg_env_coarse64[64] = {
     36u,  45u,  62u,  86u, 115u, 145u, 174u, 202u,
    226u, 244u, 254u, 255u, 255u, 255u, 255u, 255u,
    255u, 255u, 255u, 255u, 252u, 246u, 237u, 226u,
    213u, 198u, 183u, 166u, 149u, 132u, 115u,  98u,
     82u,  67u,  53u,  40u,  29u,  20u,  13u,   7u,
      3u,   1u,   0u,   0u,   0u,   0u,   0u,   0u,
      0u,   0u,   0u,   0u,   0u,   0u,   0u,   0u,
      0u,   0u,   0u,   0u,   0u,   0u,   0u,   0u
};

static const uint8_t k_neg_env_fine64[64] = {
     61u, 118u, 164u, 200u, 227u, 245u, 254u, 255u,
    254u, 253u, 252u, 251u, 250u, 249u, 248u, 248u,
    247u, 246u, 245u, 244u, 243u, 242u, 241u, 240u,
    240u, 239u, 238u, 237u, 236u, 235u, 235u, 229u,
    219u, 209u, 199u, 189u, 179u, 170u, 160u, 151u,
    142u, 133u, 124u, 116u, 107u,  99u,  91u,  83u,
     76u,  68u,  61u,  54u,  48u,  41u,  35u,  29u,
     24u,  19u,  15u,  11u,   7u,   4u,   1u,   0u
};

static const uint8_t k_neg_env_uv64[64] = {
      0u,   0u,   2u,  15u,  40u,  72u, 108u, 147u,
    183u, 215u, 240u, 253u, 255u, 252u, 248u, 241u,
    232u, 222u, 210u, 198u, 184u, 170u, 155u, 140u,
    126u, 111u,  97u,  83u,  70u,  58u,  47u,  37u,
     28u,  21u,  14u,   9u,   6u,   3u,   1u,   0u,
      0u,   0u,   0u,   0u,   0u,   0u,   0u,   0u,
      0u,   0u,   0u,   0u,   0u,   0u,   0u,   0u,
      0u,   0u,   0u,   0u,   0u,   0u,   0u,   0u
};

static inline uint32_t fx_grain_mix32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return (x != 0u) ? x : 0x9e3779b9u;
}

static inline int8_t fx_grain_box121_pos(int8_t l, int8_t c, int8_t r)
{
    int32_t lr = ((int32_t)l + (int32_t)r) >> 1;
    return (int8_t)((lr + (int32_t)c + 1) >> 1);
}

static inline int8_t fx_grain_box121_neg(int8_t l, int8_t c, int8_t r)
{
    int32_t lr = ((int32_t)l + (int32_t)r + 1) >> 1;
    return (int8_t)((lr + (int32_t)c) >> 1);
}

/* V8.6.4 Opt-4: Zero-Tile Streaming 5-Row L1D Aperiodic 2D Binomial-Gaussian Emulsion Grain.
 * Eliminates all periodic tile repetition (r=0.000 past 4 px across 6048x4032!) while running
 * 100% 16B-aligned sequential NEON loads in L1D cache. */
static __attribute__((noinline)) void fx_build_grain2d_h3_row(
    int8_t *dst, uint32_t n_out_vec, int32_t ry, uint32_t seed)
{
    uint32_t u_ry = (uint32_t)(ry + 0x10000);
    uint32_t b0   = fx_grain_mix32(seed ^ (u_ry * 0x9e3779b1u + 0x7f4a7c15u));
    int odd       = (int)(u_ry & 1u);
    uint32_t vi;
#if defined(__aarch64__) && defined(__ARM_NEON)
    uint32x4_t st_v = { b0, b0 + 0x9e3779b9u, b0 + 0x3c6ef372u, b0 + 0xdaa66d2bu };
    const uint32x4_t v_step = vdupq_n_u32(0x6a09e667u);
    const uint32x4_t v_m1   = vdupq_n_u32(0x7feb352du);
    const uint32x4_t v_m2   = vdupq_n_u32(0x846ca68bu);
    const int8x16_t  v_one  = vdupq_n_s8(1);
    uint32x4_t z;
    int8x16_t prev, cur, nxt;

    st_v = vaddq_u32(st_v, v_step);
    z = veorq_u32(st_v, vshrq_n_u32(st_v, 16));
    z = vmulq_u32(z, v_m1);
    z = veorq_u32(z, vshrq_n_u32(z, 15));
    z = vmulq_u32(z, v_m2);
    z = veorq_u32(z, vshrq_n_u32(z, 16));
    cur  = vorrq_s8(vreinterpretq_s8_u32(z), v_one);
    prev = vdupq_n_s8(vgetq_lane_s8(cur, 0));

    for (vi = 0u; vi < n_out_vec; ++vi) {
        int8x16_t l, r, h3;
        st_v = vaddq_u32(st_v, v_step);
        z = veorq_u32(st_v, vshrq_n_u32(st_v, 16));
        z = vmulq_u32(z, v_m1);
        z = veorq_u32(z, vshrq_n_u32(z, 15));
        z = vmulq_u32(z, v_m2);
        z = veorq_u32(z, vshrq_n_u32(z, 16));
        nxt = vorrq_s8(vreinterpretq_s8_u32(z), v_one);

        l  = vextq_s8(prev, cur, 15);
        r  = vextq_s8(cur, nxt, 1);
        h3 = odd ? vhaddq_s8(cur, vrhaddq_s8(l, r))
                 : vrhaddq_s8(cur, vhaddq_s8(l, r));
        vst1q_s8(dst + (vi << 4), h3);
        prev = cur;
        cur  = nxt;
    }
#else
    uint32_t lanes[4] = { b0, b0 + 0x9e3779b9u, b0 + 0x3c6ef372u, b0 + 0xdaa66d2bu };
    int8_t prev_b = 0, cur_b[16], nxt_b[16];
    uint32_t k;
    for (k = 0u; k < 4u; ++k) {
        uint32_t z = fx_grain_mix32(lanes[k] += 0x6a09e667u);
        cur_b[k * 4u + 0u] = (int8_t)((z & 0xffu) | 1u);
        cur_b[k * 4u + 1u] = (int8_t)(((z >> 8) & 0xffu) | 1u);
        cur_b[k * 4u + 2u] = (int8_t)(((z >> 16) & 0xffu) | 1u);
        cur_b[k * 4u + 3u] = (int8_t)(((z >> 24) & 0xffu) | 1u);
    }
    prev_b = cur_b[0];
    for (vi = 0u; vi < n_out_vec; ++vi) {
        for (k = 0u; k < 4u; ++k) {
            uint32_t z = fx_grain_mix32(lanes[k] += 0x6a09e667u);
            nxt_b[k * 4u + 0u] = (int8_t)((z & 0xffu) | 1u);
            nxt_b[k * 4u + 1u] = (int8_t)(((z >> 8) & 0xffu) | 1u);
            nxt_b[k * 4u + 2u] = (int8_t)(((z >> 16) & 0xffu) | 1u);
            nxt_b[k * 4u + 3u] = (int8_t)(((z >> 24) & 0xffu) | 1u);
        }
        for (k = 0u; k < 16u; ++k) {
            int32_t l = (k == 0u) ? prev_b : cur_b[k - 1u];
            int32_t c = cur_b[k];
            int32_t r = (k == 15u) ? nxt_b[0] : cur_b[k + 1u];
            dst[(vi << 4) + k] = odd ? fx_grain_box121_neg((int8_t)l, (int8_t)c, (int8_t)r)
                                     : fx_grain_box121_pos((int8_t)l, (int8_t)c, (int8_t)r);
        }
        prev_b = cur_b[15];
        for (k = 0u; k < 16u; ++k) cur_b[k] = nxt_b[k];
    }
#endif
}

static __attribute__((noinline)) FX_COLD void fx_build_grain2d_stream(
    ZfGrain2dBank *gb, uint32_t grain_mode, uint32_t seed,
    uint32_t r_start, uint32_t w, int dual_scale, int do_uv)
{
    uint32_t amp_c = 0u, amp_f = 0u, uv_amp = 0u, i, y_vecs, uv_vecs;
    int32_t ry, ry_min, ry_init_max;

    switch (grain_mode) {
    case ZF_PHOTO_FX_GRAIN_CNEG_LO: amp_c = 17u; amp_f = 7u;  uv_amp = 5u;  break;
    case ZF_PHOTO_FX_GRAIN_CNEG_MD: amp_c = 28u; amp_f = 12u; uv_amp = 8u;  break;
    case ZF_PHOTO_FX_GRAIN_CNEG_HI: amp_c = 42u; amp_f = 18u; uv_amp = 12u; break;
    case ZF_PHOTO_FX_GRAIN_BW_LO:   amp_c = 20u; amp_f = 9u;  uv_amp = 0u;  break;
    case ZF_PHOTO_FX_GRAIN_BW_MD:   amp_c = 33u; amp_f = 15u; uv_amp = 0u;  break;
    case ZF_PHOTO_FX_GRAIN_BW_HI:   amp_c = 48u; amp_f = 22u; uv_amp = 0u;  break;
    default: return;
    }
    /* Variance-calibrated zero-mean (raw|1) Q8 multipliers (<0.01 LSB DC bias!) */
    if (w >= 3200u) {
        amp_c  = (amp_c  * 191u + 128u) >> 8;
        amp_f  = (amp_f  * 194u + 128u) >> 8;
        uv_amp = (uv_amp * 112u + 128u) >> 8;
    } else {
        amp_c  = (amp_c  *  90u + 128u) >> 8;
        amp_f  = (amp_f  * 125u + 128u) >> 8;
        uv_amp = (uv_amp *  90u + 128u) >> 8;
    }
    for (i = 0u; i < 64u; ++i) {
        uint32_t vc = ((uint32_t)k_neg_env_coarse64[i] * amp_c  + 128u) >> 8;
        uint32_t vf = ((uint32_t)k_neg_env_fine64[i]   * amp_f  + 128u) >> 8;
        uint32_t vu = ((uint32_t)k_neg_env_uv64[i]     * uv_amp + 128u) >> 8;
        /* Single-scale fast burst RMS-equivalent envelope: sqrt(vf^2 + (0.73*vc)^2) ~= vf + 0.58*vc */
        uint32_t vfc = vf + ((vc * 148u + 128u) >> 8);
        gb->lut_c[i]  = (uint8_t)((vc  > 255u) ? 255u : vc);
        gb->lut_f[i]  = (uint8_t)((vf  > 255u) ? 255u : vf);
        gb->lut_fc[i] = (uint8_t)((vfc > 255u) ? 255u : vfc);
        gb->lut_uv[i] = (uint8_t)((vu  > 255u) ? 255u : vu);
    }

    gb->eff_w    = (w > FX_G2D_MAX_W) ? FX_G2D_MAX_W : w;
    gb->uv_nodes = (gb->eff_w + 7u) >> 3;
    y_vecs       = ((gb->eff_w + 15u) >> 4) + 1u; /* <= 379 * 16 = 6064 <= 6080 */
    ry_min       = (int32_t)r_start - (dual_scale ? 2 : 1);
    ry_init_max  = (int32_t)r_start + (dual_scale ? 1 : 0);
    for (ry = ry_min; ry <= ry_init_max; ++ry) {
        fx_build_grain2d_h3_row(gb->y_h3[(uint32_t)(ry + 10) % 5u], y_vecs, ry, seed);
    }
    gb->y_ready_max = ry_init_max;

    if (do_uv) {
        int32_t uy0 = (int32_t)(r_start >> 1);
        int32_t uy;
        uv_vecs = ((gb->uv_nodes + 15u) >> 4);
        if (uv_vecs > (FX_G2D_UV_STR >> 4)) uv_vecs = (FX_G2D_UV_STR >> 4);
        for (uy = uy0 - 1; uy <= uy0; ++uy) {
            fx_build_grain2d_h3_row(gb->uv_cb[(uint32_t)(uy + 6) % 3u], uv_vecs, uy, seed ^ 0x35a9c1d7u);
            fx_build_grain2d_h3_row(gb->uv_cr[(uint32_t)(uy + 6) % 3u], uv_vecs, uy, seed ^ 0x6c8e97b3u);
        }
        gb->uv_ready_max = uy0;
    } else {
        gb->uv_ready_max = -8;
    }
}

/* Zero-spill L1D-stripmined aperiodic 2D binomial-Gaussian Y grain (5x5 clumps + 3x3 fine) */
static __attribute__((noinline)) void fx_apply_grain2d_y_row_neon(
    uint8_t *row, uint32_t w, uint32_t y, uint32_t seed,
    ZfGrain2dBank *gb, int dual_scale)
{
    uint32_t eff_w  = gb->eff_w;
    uint32_t y_vecs = ((eff_w + 15u) >> 4) + 1u;
    int32_t  ry     = (int32_t)y;
    int32_t  need   = ry + (dual_scale ? 2 : 1);
    int      odd    = (int)(y & 1u);
    uint32_t x      = 0u;

    if (ry - (dual_scale ? 2 : 1) > gb->y_ready_max) {
        gb->y_ready_max = ry - (dual_scale ? 3 : 2);
    }
    while (gb->y_ready_max < need) {
        gb->y_ready_max++;
        fx_build_grain2d_h3_row(gb->y_h3[(uint32_t)(gb->y_ready_max + 10) % 5u],
                                y_vecs, gb->y_ready_max, seed);
    }

    if (!dual_scale) {
        const int8_t *r1 = gb->y_h3[(uint32_t)(ry +  9) % 5u];
        const int8_t *r2 = gb->y_h3[(uint32_t)(ry + 10) % 5u];
        const int8_t *r3 = gb->y_h3[(uint32_t)(ry + 11) % 5u];
#if defined(__aarch64__) && defined(__ARM_NEON)
        const uint8x16x4_t tbl_fc = vld1q_u8_x4(gb->lut_fc);
        for (; x + 16u <= eff_w; x += 16u) {
            uint8x16_t p  = vld1q_u8(row + x);
            uint8x16_t sc = vqtbl4q_u8(tbl_fc, vshrq_n_u8(p, 2));
            int8x16_t v1  = vld1q_s8(r1 + x);
            int8x16_t v2  = vld1q_s8(r2 + x);
            int8x16_t v3  = vld1q_s8(r3 + x);
            int8x16_t nf  = odd ? vrhaddq_s8(v2, vhaddq_s8(v1, v3))
                                : vhaddq_s8(v2, vrhaddq_s8(v1, v3));
            int16x8_t dlo = vmulq_s16(vmovl_s8(vget_low_s8(nf)),
                                      vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(sc))));
            int16x8_t dhi = vmulq_s16(vmovl_high_s8(nf),
                                      vreinterpretq_s16_u16(vmovl_high_u8(sc)));
            int16x8_t slo = vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(p))), vrshrq_n_s16(dlo, 6));
            int16x8_t shi = vaddq_s16(vreinterpretq_s16_u16(vmovl_high_u8(p)), vrshrq_n_s16(dhi, 6));
            vst1q_u8(row + x, vqmovun_high_s16(vqmovun_s16(slo), shi));
        }
#endif
        for (; x < w; ++x) {
            uint32_t sx = (x < eff_w) ? x : (x % eff_w);
            int32_t  p  = (int32_t)row[x];
            int8_t   nf = odd ? fx_grain_box121_pos(r1[sx], r2[sx], r3[sx])
                              : fx_grain_box121_neg(r1[sx], r2[sx], r3[sx]);
            int32_t acc = (int32_t)nf * (int32_t)gb->lut_fc[(uint32_t)p >> 2];
            row[x] = fx_clamp_u8(p + ((acc + 32) >> 6));
        }
        return;
    }

    {
        const int8_t *r0 = gb->y_h3[(uint32_t)(ry +  8) % 5u];
        const int8_t *r1 = gb->y_h3[(uint32_t)(ry +  9) % 5u];
        const int8_t *r2 = gb->y_h3[(uint32_t)(ry + 10) % 5u];
        const int8_t *r3 = gb->y_h3[(uint32_t)(ry + 11) % 5u];
        const int8_t *r4 = gb->y_h3[(uint32_t)(ry + 12) % 5u];
#if defined(__aarch64__) && defined(__ARM_NEON)
        int8_t *nf_blk = gb->nf_blk;
        int8_t *v5_blk = gb->v5_blk;
        int8_t v5_carry = 0;

        for (; x + 16u <= eff_w; ) {
            uint32_t chunk = eff_w - x;
            uint32_t n16, j;
            if (chunk > 256u) chunk = 256u;
            n16 = chunk >> 4;
            if (n16 == 0u) break;
            chunk = n16 << 4;

            /* Stage 1 (9 Q-regs, 0 spills): vertical [1,2,1] fine & vertical [1,4,6,4,1] v5 */
            for (j = 0u; j <= chunk; j += 16u) {
                uint32_t ox  = x + j;
                int8x16_t a0 = vld1q_s8(r0 + ox);
                int8x16_t a1 = vld1q_s8(r1 + ox);
                int8x16_t a2 = vld1q_s8(r2 + ox);
                int8x16_t a3 = vld1q_s8(r3 + ox);
                int8x16_t a4 = vld1q_s8(r4 + ox);
                int8x16_t vm, vu, vd, v5;
                if (odd) {
                    vm = vrhaddq_s8(a2, vhaddq_s8(a1, a3));
                    vu = vrhaddq_s8(a1, vhaddq_s8(a0, a2));
                    vd = vrhaddq_s8(a3, vhaddq_s8(a2, a4));
                    v5 = vhaddq_s8(vm, vrhaddq_s8(vu, vd));
                } else {
                    vm = vhaddq_s8(a2, vrhaddq_s8(a1, a3));
                    vu = vhaddq_s8(a1, vrhaddq_s8(a0, a2));
                    vd = vrhaddq_s8(a3, vrhaddq_s8(a2, a4));
                    v5 = vrhaddq_s8(vm, vhaddq_s8(vu, vd));
                }
                if (j < chunk) vst1q_s8(nf_blk + j, vm);
                vst1q_s8(v5_blk + 16u + j, v5);
            }

            /* Stage 2 (100% 16B-aligned vld1q_s8 + vextq_s8, 0 spills, 0 stack arrays): horizontal [1,2,1] on v5 + H&D LUT */
            {
                const uint8x16x4_t tbl_c = vld1q_u8_x4(gb->lut_c);
                const uint8x16x4_t tbl_f = vld1q_u8_x4(gb->lut_f);
                int8x16_t v_prev = vdupq_n_s8((x == 0u) ? v5_blk[16] : v5_carry);
                int8x16_t vc     = vld1q_s8(v5_blk + 16u);
                v5_carry = v5_blk[16u + chunk - 1u];
                for (j = 0u; j < chunk; j += 16u) {
                    uint8x16_t p    = vld1q_u8(row + x + j);
                    uint8x16_t idx  = vshrq_n_u8(p, 2);
                    uint8x16_t sc_c = vqtbl4q_u8(tbl_c, idx);
                    uint8x16_t sc_f = vqtbl4q_u8(tbl_f, idx);
                    int8x16_t  nf   = vld1q_s8(nf_blk + j);
                    int8x16_t  vn   = vld1q_s8(v5_blk + 32u + j);
                    int8x16_t  vl   = vextq_s8(v_prev, vc, 15);
                    int8x16_t  vr   = vextq_s8(vc, vn, 1);
                    int8x16_t  nc   = odd ? vrhaddq_s8(vc, vhaddq_s8(vl, vr))
                                          : vhaddq_s8(vc, vrhaddq_s8(vl, vr));
                    int16x8_t  d_lo = vmlaq_s16(
                        vmulq_s16(vmovl_s8(vget_low_s8(nf)), vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(sc_f)))),
                        vmovl_s8(vget_low_s8(nc)), vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(sc_c))));
                    int16x8_t  d_hi = vmlaq_s16(
                        vmulq_s16(vmovl_high_s8(nf), vreinterpretq_s16_u16(vmovl_high_u8(sc_f))),
                        vmovl_high_s8(nc), vreinterpretq_s16_u16(vmovl_high_u8(sc_c)));
                    int16x8_t  s_lo = vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(p))), vrshrq_n_s16(d_lo, 6));
                    int16x8_t  s_hi = vaddq_s16(vreinterpretq_s16_u16(vmovl_high_u8(p)), vrshrq_n_s16(d_hi, 6));
                    vst1q_u8(row + x + j, vqmovun_high_s16(vqmovun_s16(s_lo), s_hi));
                    v_prev = vc;
                    vc     = vn;
                }
            }
            x += chunk;
        }
#endif
        for (; x < w; ++x) {
            uint32_t sx  = (x < eff_w) ? x : (x % eff_w);
            uint32_t sxl = (sx == 0u) ? 0u : (sx - 1u);
            uint32_t sxr = (sx + 1u < eff_w) ? (sx + 1u) : sx;
            int32_t  p   = (int32_t)row[x];
            uint32_t b   = (uint32_t)p >> 2;
            int8_t   nf  = odd ? fx_grain_box121_pos(r1[sx], r2[sx], r3[sx])
                               : fx_grain_box121_neg(r1[sx], r2[sx], r3[sx]);
            int8_t   v5l = odd
                ? fx_grain_box121_neg(fx_grain_box121_pos(r0[sxl], r1[sxl], r2[sxl]),
                                      fx_grain_box121_pos(r1[sxl], r2[sxl], r3[sxl]),
                                      fx_grain_box121_pos(r2[sxl], r3[sxl], r4[sxl]))
                : fx_grain_box121_pos(fx_grain_box121_neg(r0[sxl], r1[sxl], r2[sxl]),
                                      fx_grain_box121_neg(r1[sxl], r2[sxl], r3[sxl]),
                                      fx_grain_box121_neg(r2[sxl], r3[sxl], r4[sxl]));
            int8_t   v5c = odd
                ? fx_grain_box121_neg(fx_grain_box121_pos(r0[sx], r1[sx], r2[sx]), nf,
                                      fx_grain_box121_pos(r2[sx], r3[sx], r4[sx]))
                : fx_grain_box121_pos(fx_grain_box121_neg(r0[sx], r1[sx], r2[sx]), nf,
                                      fx_grain_box121_neg(r2[sx], r3[sx], r4[sx]));
            int8_t   v5r = odd
                ? fx_grain_box121_neg(fx_grain_box121_pos(r0[sxr], r1[sxr], r2[sxr]),
                                      fx_grain_box121_pos(r1[sxr], r2[sxr], r3[sxr]),
                                      fx_grain_box121_pos(r2[sxr], r3[sxr], r4[sxr]))
                : fx_grain_box121_pos(fx_grain_box121_neg(r0[sxr], r1[sxr], r2[sxr]),
                                      fx_grain_box121_neg(r1[sxr], r2[sxr], r3[sxr]),
                                      fx_grain_box121_neg(r2[sxr], r3[sxr], r4[sxr]));
            int8_t   nc  = odd ? fx_grain_box121_pos(v5l, v5c, v5r)
                               : fx_grain_box121_neg(v5l, v5c, v5r);
            int32_t acc  = (int32_t)nf * (int32_t)gb->lut_f[b] + (int32_t)nc * (int32_t)gb->lut_c[b];
            row[x] = fx_clamp_u8(p + ((acc + 32) >> 6));
        }
    }
}

/* Zero-spill aperiodic 2D color-negative coupler dye-cloud UV grain (returns 1 if modified). */
static __attribute__((noinline)) int fx_apply_grain2d_uv_pair_neon(
    const uint8_t *y_row, uint8_t *uv0, uint8_t *uv1, uint32_t w, uint32_t y,
    uint32_t seed, ZfGrain2dBank *gb)
{
    uint32_t eff_w   = gb->eff_w;
    uint32_t uv_vecs = (gb->uv_nodes + 15u) >> 4;
    int32_t  uy      = (int32_t)(y >> 1);
    int32_t  need    = uy + 1;
    const int8_t *cb0, *cb1, *cb2, *cr0, *cr1, *cr2;
    uint32_t x = 0u;
    int mod = 0;

    if (uv_vecs > (FX_G2D_UV_STR >> 4)) uv_vecs = (FX_G2D_UV_STR >> 4);
    if (uy - 1 > gb->uv_ready_max) {
        gb->uv_ready_max = uy - 2;
    }
    while (gb->uv_ready_max < need) {
        uint32_t sl;
        gb->uv_ready_max++;
        sl = (uint32_t)(gb->uv_ready_max + 6) % 3u;
        fx_build_grain2d_h3_row(gb->uv_cb[sl], uv_vecs, gb->uv_ready_max, seed ^ 0x35a9c1d7u);
        fx_build_grain2d_h3_row(gb->uv_cr[sl], uv_vecs, gb->uv_ready_max, seed ^ 0x6c8e97b3u);
    }
    cb0 = gb->uv_cb[(uint32_t)(uy + 5) % 3u];
    cb1 = gb->uv_cb[(uint32_t)(uy + 6) % 3u];
    cb2 = gb->uv_cb[(uint32_t)(uy + 7) % 3u];
    cr0 = gb->uv_cr[(uint32_t)(uy + 5) % 3u];
    cr1 = gb->uv_cr[(uint32_t)(uy + 6) % 3u];
    cr2 = gb->uv_cr[(uint32_t)(uy + 7) % 3u];

#if defined(__aarch64__) && defined(__ARM_NEON)
    {
        const uint8x16x4_t tbl_uv = vld1q_u8_x4(gb->lut_uv);
        for (; x + 16u <= eff_w; x += 16u) {
            uint8x16_t y16  = vld1q_u8(y_row + x);
            uint8x8_t  yavg = vshrn_n_u16(vpaddlq_u8(y16), 3);
            uint8x8_t  sc8  = vget_low_u8(vqtbl4q_u8(tbl_uv, vcombine_u8(yavg, yavg)));
            if (vmaxv_u8(sc8) != 0u) {
                uint32_t    k    = x >> 3;
                int8x8_t    vcb  = vrhadd_s8(vld1_s8(cb1 + k), vhadd_s8(vld1_s8(cb0 + k), vld1_s8(cb2 + k)));
                int8x8_t    vcr  = vrhadd_s8(vld1_s8(cr1 + k), vhadd_s8(vld1_s8(cr0 + k), vld1_s8(cr2 + k)));
                int8x8_t    cb_b = vext_s8(vcb, vcb, 1);
                int8x8_t    cr_b = vext_s8(vcr, vcr, 1);
                int8x8_t    cb_m = vhadd_s8(vcb, cb_b);
                int8x8_t    cr_m = vhadd_s8(vcr, cr_b);
                int8x8_t    ncb8 = vzip1_s8(vzip1_s8(vcb, cb_m),
                                            vzip1_s8(vrhadd_s8(vcb, cb_m), vrhadd_s8(cb_m, cb_b)));
                int8x8_t    ncr8 = vzip1_s8(vzip1_s8(vcr, cr_m),
                                            vzip1_s8(vrhadd_s8(vcr, cr_m), vrhadd_s8(cr_m, cr_b)));
                int16x8_t   sc16 = vreinterpretq_s16_u16(vmovl_u8(sc8));
                int8x8_t    dcb8 = vmovn_s16(vrshrq_n_s16(vmulq_s16(vmovl_s8(ncb8), sc16), 6));
                int8x8_t    dcr8 = vmovn_s16(vrshrq_n_s16(vmulq_s16(vmovl_s8(ncr8), sc16), 6));
                uint8x16_t  uv_a = vld1q_u8(uv0 + x);
                uint8x8_t   cba  = vsqadd_u8(vuzp1_u8(vget_low_u8(uv_a), vget_high_u8(uv_a)), dcb8);
                uint8x8_t   cra  = vsqadd_u8(vuzp2_u8(vget_low_u8(uv_a), vget_high_u8(uv_a)), dcr8);
                uint8x8x2_t zpa  = vzip_u8(cba, cra);
                vst1q_u8(uv0 + x, vcombine_u8(zpa.val[0], zpa.val[1]));
                if (uv1) {
                    uint8x16_t  uv_b = vld1q_u8(uv1 + x);
                    uint8x8_t   cbb  = vsqadd_u8(vuzp1_u8(vget_low_u8(uv_b), vget_high_u8(uv_b)), dcb8);
                    uint8x8_t   crb  = vsqadd_u8(vuzp2_u8(vget_low_u8(uv_b), vget_high_u8(uv_b)), dcr8);
                    uint8x8x2_t zpb  = vzip_u8(cbb, crb);
                    vst1q_u8(uv1 + x, vcombine_u8(zpb.val[0], zpb.val[1]));
                }
                mod = 1;
            }
        }
    }
#endif
    for (; x + 1u < w; x += 2u) {
        uint32_t sx = (x < eff_w) ? x : (x % eff_w);
        uint32_t yp = ((uint32_t)y_row[x] + (uint32_t)y_row[x + 1u] + 1u) >> 1;
        uint32_t sc = (uint32_t)gb->lut_uv[yp >> 2];
        if (sc != 0u) {
            uint32_t k   = sx >> 3;
            int32_t  fx4 = (int32_t)((sx >> 1) & 3u);
            int32_t  v0b = fx_grain_box121_pos(cb0[k], cb1[k], cb2[k]);
            int32_t  v1b = fx_grain_box121_pos(cb0[k + 1u], cb1[k + 1u], cb2[k + 1u]);
            int32_t  v0r = fx_grain_box121_pos(cr0[k], cr1[k], cr2[k]);
            int32_t  v1r = fx_grain_box121_pos(cr0[k + 1u], cr1[k + 1u], cr2[k + 1u]);
            int32_t  ncb = ((4 - fx4) * v0b + fx4 * v1b + 2) >> 2;
            int32_t  ncr = ((4 - fx4) * v0r + fx4 * v1r + 2) >> 2;
            int32_t  dcb = (ncb * (int32_t)sc + 32) >> 6;
            int32_t  dcr = (ncr * (int32_t)sc + 32) >> 6;
            uv0[x]      = fx_clamp_u8((int32_t)uv0[x]      + dcb);
            uv0[x + 1u] = fx_clamp_u8((int32_t)uv0[x + 1u] + dcr);
            if (uv1) {
                uv1[x]      = fx_clamp_u8((int32_t)uv1[x]      + dcb);
                uv1[x + 1u] = fx_clamp_u8((int32_t)uv1[x + 1u] + dcr);
            }
            mod = 1;
        }
    }
    return mod;
}

static __attribute__((noinline)) void fx_apply_grain2d_standalone(
    uint8_t *y_buf, uint8_t *uv_buf, uint32_t w, uint32_t h,
    uint32_t ystride, uint32_t uvstride, uint32_t yuv_fmt,
    uint32_t grain_mode, uint32_t seed, uint32_t is_bw,
    int fast_single_scale, int skip_inv, ZfGrain2dBank *gb)
{
    uint32_t y;
    int dual_scale = (w >= 3200u && !fast_single_scale) ? 1 : 0;
    int do_uv = (dual_scale && grain_mode <= ZF_PHOTO_FX_GRAIN_CNEG_HI && !is_bw && uv_buf != (uint8_t *)0) ? 1 : 0;

    if (!y_buf || !gb || w < 16u || w > FX_JPEG_MAX_W || h < 2u ||
        grain_mode == ZF_PHOTO_FX_GRAIN_OFF || grain_mode > ZF_PHOTO_FX_GRAIN_MAX) {
        return;
    }
    fx_build_grain2d_stream(gb, grain_mode, seed, 0u, w, dual_scale, do_uv);

    if (!skip_inv) {
        for (y = 0u; y < h; ++y) {
            fx_dcache_inv_nodsb(y_buf + (uint64_t)y * ystride, w);
            if (do_uv && (yuv_fmt == 0u || (y & 1u) == 0u)) {
                uint32_t uv_y = (yuv_fmt == 1u) ? (y >> 1) : y;
                fx_dcache_inv_nodsb(uv_buf + (uint64_t)uv_y * uvstride, w);
            }
        }
        fx_dsb_sy();
    }

    for (y = 0u; y < h; ++y) {
        uint8_t *yr = y_buf + (uint64_t)y * ystride;
        if (y + 1u < h) __builtin_prefetch(yr + ystride, 0, 0);
        fx_apply_grain2d_y_row_neon(yr, w, y, seed, gb, dual_scale);
        if (do_uv && (y & 1u) == 0u) {
            uint32_t uv_y = (yuv_fmt == 1u) ? (y >> 1) : y;
            uint8_t *uvr0 = uv_buf + (uint64_t)uv_y * uvstride;
            uint8_t *uvr1 = (yuv_fmt == 0u && (y + 1u < h)) ? (uvr0 + uvstride) : (uint8_t *)0;
            if (fx_apply_grain2d_uv_pair_neon(yr, uvr0, uvr1, w, y, seed, gb)) {
                fx_dcache_clean_inv_nodsb(uvr0, w);
                if (uvr1) fx_dcache_clean_inv_nodsb(uvr1, w);
            }
        }
        fx_dcache_clean_inv_nodsb(yr, w);
    }
    fx_dsb_sy();
}

/* ---------------- V8.6.0: Unified Single-Pass Fused 24MP Still Engine ----------------
 * Runs 33^3/17^3 8x4 NEON LUT + Mist/HDF + Tight-Seg Light Leak + Opt-3+ 2D Coprime Grain (Y+UV)
 * in ONE 49 MB IMGRAM sweep (0 redundant dc ivac / dc civac / RFO on interior uv1/2/3 via dc zva!). */

static __attribute__((noinline)) void fx_build_still_mist_vgrid_y1d(
    const uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t ystride,
    uint32_t cell_shift, int is_black_mist, const uint8_t *y1d,
    ZfHdfScratch *sc, uint8_t *vgrid_u8)
{
    uint32_t cell_size = 1u << cell_shift;
    uint32_t gw = (w + cell_size - 1u) >> cell_shift;
    uint32_t gh = (h + cell_size - 1u) >> cell_shift;
    uint32_t y_step = (cell_shift == 5u) ? 8u : ((cell_shift == 4u) ? 4u : 2u);
    uint16_t (*hrow)[FX_MAX_GRID_W] = (uint16_t (*)[FX_MAX_GRID_W])(void *)sc->wide;
    uint32_t by, bx;

    for (by = 0u; by < gh; ++by) {
        uint32_t y0 = by << cell_shift;
        uint32_t y1 = y0 + cell_size;
        uint16_t *out_r = hrow[by % 3u];
        if (y1 > h) y1 = h;
        for (bx = 0u; bx < gw; ++bx) {
            uint32_t x0 = bx << cell_shift;
            uint32_t x1 = x0 + cell_size;
            uint32_t yy, xx, sum = 0u, cnt = 0u;
            if (x1 > w) x1 = w;
            for (yy = y0; yy < y1; yy += y_step) {
                const uint8_t *yr = y_buf + (uint64_t)yy * ystride;
                for (xx = x0; xx < x1; xx += 2u) {
                    uint32_t p = y1d ? (uint32_t)y1d[yr[xx]] : (uint32_t)yr[xx];
                    if (is_black_mist) {
                        if (p > FX_BLACK_MIST_THRESH) {
                            uint32_t hi = (p - FX_BLACK_MIST_THRESH) * 3u;
                            sum += (hi > 255u) ? 255u : hi;
                        }
                    } else {
                        sum += p;
                    }
                    cnt++;
                }
            }
            if (cnt == 0u) cnt = 1u;
            {
                uint32_t avg_q8 = (sum << 8) / cnt;
                out_r[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        }
        if (gw > 1u) {
            uint32_t pass;
            for (pass = 0u; pass < 2u; ++pass) {
                uint32_t prev = out_r[0];
                for (bx = 0u; bx < gw; ++bx) {
                    uint32_t cur = out_r[bx];
                    uint32_t nxt = (bx + 1u < gw) ? out_r[bx + 1u] : cur;
                    out_r[bx] = (uint16_t)((prev + (cur << 1) + nxt + 2u) >> 2);
                    prev = cur;
                }
            }
        }
        if (by == 1u) {
            fx_vblur_row_u8(hrow[0], hrow[0], hrow[1], gw, vgrid_u8);
        } else if (by >= 2u) {
            fx_vblur_row_u8(hrow[(by - 2u) % 3u], hrow[(by - 1u) % 3u], hrow[by % 3u],
                            gw, vgrid_u8 + (by - 1u) * gw);
        }
    }
    if (gh == 1u) {
        fx_vblur_row_u8(hrow[0], hrow[0], hrow[0], gw, vgrid_u8);
    } else {
        fx_vblur_row_u8(hrow[(gh - 2u) % 3u], hrow[(gh - 1u) % 3u], hrow[(gh - 1u) % 3u],
                        gw, vgrid_u8 + (gh - 1u) * gw);
    }
}

static __attribute__((noinline)) void fx_apply_still_mist_row_neon(
    uint8_t *row, uint32_t w, uint32_t y, const uint8_t *vgrid_u8,
    uint32_t gw, uint32_t gh, uint32_t cell_shift, int is_black_mist,
    int32_t mist_alpha, uint8_t *rb)
{
    uint32_t cell_size = 1u << cell_shift;
    uint32_t by0 = y >> cell_shift, by1, wy, iwy, bx, x = 0u;
    uint32_t keep_u32 = (uint32_t)(256 - mist_alpha);
    uint32_t v_round = 1u << (cell_shift - 1u);
    int is_half_white = (!is_black_mist && mist_alpha == 128) ? 1 : 0;
    const uint8_t *vr0, *vr1;
    uint8_t row_nz = 0u;

    if (by0 >= gh - 1u) {
        by0 = gh - 1u; by1 = gh - 1u; wy = 0u; iwy = cell_size;
    } else {
        by1 = by0 + 1u; wy = y & (cell_size - 1u); iwy = cell_size - wy;
    }
    vr0 = vgrid_u8 + by0 * gw;
    vr1 = vgrid_u8 + by1 * gw;
    for (bx = 0u; bx < gw; ++bx) {
        uint32_t v = ((uint32_t)vr0[bx] * iwy + (uint32_t)vr1[bx] * wy + v_round) >> cell_shift;
        if (v > 255u) v = 255u;
        if (is_black_mist) v = (v * (uint32_t)mist_alpha + 128u) >> 8;
        rb[bx] = (uint8_t)v;
        row_nz |= (uint8_t)v;
    }
    rb[gw] = rb[gw - 1u];
    rb[gw + 1u] = rb[gw - 1u];
    if (is_black_mist && row_nz == 0u) return;

#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint8_t k_wx16[16]  = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15};
    static const uint8_t k_iwx16[16] = {16,15,14,13,12,11,10, 9, 8, 7, 6, 5, 4, 3, 2, 1};
    const uint8x8_t v_alpha_u8 = vdup_n_u8((uint8_t)mist_alpha);
    const uint8x8_t v_keep_u8  = vdup_n_u8((uint8_t)keep_u32);
    if (cell_shift == 5u) {
        for (; x + 16u <= w; x += 16u) {
            uint32_t bxi = x >> 5;
            uint8_t b0 = rb[bxi], b1 = rb[bxi + 1u];
            uint32_t px0 = x & 31u;
            if (is_black_mist && (b0 | b1) == 0u) continue;
            {
                uint8x16_t p = vld1q_u8(row + x);
                uint16x8_t wlo = vaddq_u16(vdupq_n_u16((uint16_t)px0), vmovl_u8(vget_low_u8(vld1q_u8(k_wx16))));
                uint16x8_t whi = vaddq_u16(vdupq_n_u16((uint16_t)px0), vmovl_u8(vget_high_u8(vld1q_u8(k_wx16))));
                uint16x8_t ilo = vsubq_u16(vdupq_n_u16(32u), wlo);
                uint16x8_t ihi = vsubq_u16(vdupq_n_u16(32u), whi);
                uint8x8_t bl_lo = vrshrn_n_u16(vmlaq_n_u16(vmulq_n_u16(ilo, b0), wlo, b1), 5);
                uint8x8_t bl_hi = vrshrn_n_u16(vmlaq_n_u16(vmulq_n_u16(ihi, b0), whi, b1), 5);
                uint8x16_t out;
                if (is_black_mist) {
                    out = vcombine_u8(vqadd_u8(vget_low_u8(p), vshrn_n_u16(vmull_u8(vmvn_u8(vget_low_u8(p)), bl_lo), 8)),
                                      vqadd_u8(vget_high_u8(p), vshrn_n_u16(vmull_u8(vmvn_u8(vget_high_u8(p)), bl_hi), 8)));
                } else if (is_half_white) {
                    out = vhaddq_u8(p, vcombine_u8(bl_lo, bl_hi));
                } else {
                    out = vcombine_u8(vrshrn_n_u16(vmlal_u8(vmull_u8(vget_low_u8(p), v_keep_u8), bl_lo, v_alpha_u8), 8),
                                      vrshrn_n_u16(vmlal_u8(vmull_u8(vget_high_u8(p), v_keep_u8), bl_hi, v_alpha_u8), 8));
                }
                vst1q_u8(row + x, out);
            }
        }
    } else if (cell_shift == 4u) {
        const uint8x16_t v_w16 = vld1q_u8(k_wx16), v_i16 = vld1q_u8(k_iwx16);
        for (; x + 16u <= w; x += 16u) {
            uint32_t bxi = x >> 4;
            uint8_t b0 = rb[bxi], b1 = rb[bxi + 1u];
            if (is_black_mist && (b0 | b1) == 0u) continue;
            {
                uint8x16_t bL = vdupq_n_u8(b0), bR = vdupq_n_u8(b1);
                uint16x8_t mlo = vmlal_u8(vmull_u8(vget_low_u8(bL), vget_low_u8(v_i16)), vget_low_u8(bR), vget_low_u8(v_w16));
                uint16x8_t mhi = vmlal_high_u8(vmull_high_u8(bL, v_i16), bR, v_w16);
                uint8x16_t bl  = vrshrn_high_n_u16(vrshrn_n_u16(mlo, 4), mhi, 4);
                uint8x16_t p   = vld1q_u8(row + x);
                uint8x16_t out;
                if (is_black_mist) {
                    uint8x16_t inv = vmvnq_u8(p);
                    out = vqaddq_u8(p, vuzp2q_u8(vreinterpretq_u8_u16(vmull_u8(vget_low_u8(inv), vget_low_u8(bl))),
                                                 vreinterpretq_u8_u16(vmull_high_u8(inv, bl))));
                } else if (is_half_white) {
                    out = vhaddq_u8(p, bl);
                } else {
                    out = vcombine_u8(vrshrn_n_u16(vmlal_u8(vmull_u8(vget_low_u8(p), v_keep_u8), vget_low_u8(bl), v_alpha_u8), 8),
                                      vrshrn_n_u16(vmlal_u8(vmull_u8(vget_high_u8(p), v_keep_u8), vget_high_u8(bl), v_alpha_u8), 8));
                }
                vst1q_u8(row + x, out);
            }
        }
    }
#endif
    for (; x < w; ++x) {
        uint32_t bxi = x >> cell_shift, wx = x & (cell_size - 1u), iwx = cell_size - wx;
        uint32_t bl = ((uint32_t)rb[bxi] * iwx + (uint32_t)rb[bxi + 1u] * wx + v_round) >> cell_shift;
        int32_t p = row[x];
        if (is_black_mist) {
            row[x] = fx_clamp_u8(bl ? (p + (((255 - p) * (int32_t)bl) >> 8)) : p);
        } else {
            row[x] = fx_clamp_u8((int32_t)(((uint32_t)p * keep_u32 + bl * (uint32_t)mist_alpha + 128u) >> 8));
        }
    }
}

static __attribute__((noinline)) void fx_build_still_hdf_energy_y1d(
    const uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t ystride,
    uint32_t gw, uint32_t gh, uint32_t cell_shift, const uint8_t *y1d,
    int8_t *dy64_scratch, uint16_t *core)
{
    uint32_t cell_size = 1u << cell_shift;
    uint32_t y_step = (cell_shift == 3u) ? 2u : 4u;
    uint32_t full_gw = w >> cell_shift;
    uint32_t full_gh = h >> cell_shift;
    uint32_t norm_shift = (cell_shift == 5u) ? 1u : ((cell_shift == 4u) ? 3u : 4u);
    const int8_t *dy64 = (const int8_t *)0;
    uint32_t total = gw * gh;
    uint32_t i, yy, xx, by, bx;

    for (i = 0u; i < total; ++i) {
        core[i] = 0u;
    }
    if (y1d && dy64_scratch) {
        dy64 = fx_lv3d_build_dy1d_64(y1d, dy64_scratch) ? dy64_scratch : (const int8_t *)0;
    }

#if defined(__aarch64__) && defined(__ARM_NEON)
    if (cell_shift == 5u && (!y1d || dy64 != (const int8_t *)0)) {
        const uint8x16_t v_thr = vdupq_n_u8(FX_HDF_THRESH);
        if (dy64) {
            const int8x16x4_t t64 = vld1q_s8_x4(dy64);
            for (yy = 0u; yy < h; yy += y_step) {
                const uint8_t *yr = y_buf + (uint64_t)yy * ystride;
                uint16_t *out_r = core + (yy >> 5) * gw;
                for (bx = 0u; bx < full_gw; ++bx) {
                    uint8x16_t a = vld2q_u8(yr + (bx << 5)).val[0];
                    a = vsqaddq_u8(a, vqtbl4q_s8(t64, vshrq_n_u8(a, 2)));
                    out_r[bx] = (uint16_t)(out_r[bx] + vaddlvq_u8(fx_hdf_energy16_neon(a, v_thr)));
                }
                for (xx = full_gw << 5; xx < w; xx += 2u) {
                    out_r[full_gw] = (uint16_t)(out_r[full_gw] + fx_hdf_energy_scalar(y1d[yr[xx]]));
                }
            }
        } else {
            for (yy = 0u; yy < h; yy += y_step) {
                const uint8_t *yr = y_buf + (uint64_t)yy * ystride;
                uint16_t *out_r = core + (yy >> 5) * gw;
                for (bx = 0u; bx < full_gw; ++bx) {
                    uint8x16_t a = vld2q_u8(yr + (bx << 5)).val[0];
                    out_r[bx] = (uint16_t)(out_r[bx] + vaddlvq_u8(fx_hdf_energy16_neon(a, v_thr)));
                }
                for (xx = full_gw << 5; xx < w; xx += 2u) {
                    out_r[full_gw] = (uint16_t)(out_r[full_gw] + fx_hdf_energy_scalar(yr[xx]));
                }
            }
        }
    } else if (cell_shift == 4u && (!y1d || dy64 != (const int8_t *)0)) {
        const uint8x16_t v_thr = vdupq_n_u8(FX_HDF_THRESH);
        if (dy64) {
            const int8x16x4_t t64 = vld1q_s8_x4(dy64);
            for (yy = 0u; yy < h; yy += y_step) {
                const uint8_t *yr = y_buf + (uint64_t)yy * ystride;
                uint16_t *out_r = core + (yy >> 4) * gw;
                for (bx = 0u; bx + 1u < full_gw; bx += 2u) {
                    uint8x16_t a = vld2q_u8(yr + (bx << 4)).val[0];
                    uint8x16_t e;
                    a = vsqaddq_u8(a, vqtbl4q_s8(t64, vshrq_n_u8(a, 2)));
                    e = fx_hdf_energy16_neon(a, v_thr);
                    out_r[bx]      = (uint16_t)(out_r[bx]      + vaddlv_u8(vget_low_u8(e)));
                    out_r[bx + 1u] = (uint16_t)(out_r[bx + 1u] + vaddlv_u8(vget_high_u8(e)));
                }
                for (xx = bx << 4; xx < w; xx += 2u) {
                    out_r[xx >> 4] = (uint16_t)(out_r[xx >> 4] + fx_hdf_energy_scalar(y1d[yr[xx]]));
                }
            }
        } else {
            for (yy = 0u; yy < h; yy += y_step) {
                const uint8_t *yr = y_buf + (uint64_t)yy * ystride;
                uint16_t *out_r = core + (yy >> 4) * gw;
                for (bx = 0u; bx + 1u < full_gw; bx += 2u) {
                    uint8x16_t a = vld2q_u8(yr + (bx << 4)).val[0];
                    uint8x16_t e = fx_hdf_energy16_neon(a, v_thr);
                    out_r[bx]      = (uint16_t)(out_r[bx]      + vaddlv_u8(vget_low_u8(e)));
                    out_r[bx + 1u] = (uint16_t)(out_r[bx + 1u] + vaddlv_u8(vget_high_u8(e)));
                }
                for (xx = bx << 4; xx < w; xx += 2u) {
                    out_r[xx >> 4] = (uint16_t)(out_r[xx >> 4] + fx_hdf_energy_scalar(yr[xx]));
                }
            }
        }
    } else
#endif
    {
        for (yy = 0u; yy < h; yy += y_step) {
            const uint8_t *yr = y_buf + (uint64_t)yy * ystride;
            uint16_t *out_r = core + (yy >> cell_shift) * gw;
            for (xx = 0u; xx < w; xx += 2u) {
                uint8_t p = y1d ? y1d[yr[xx]] : yr[xx];
                out_r[xx >> cell_shift] = (uint16_t)(out_r[xx >> cell_shift] + fx_hdf_energy_scalar(p));
            }
        }
    }

    for (by = 0u; by < gh; ++by) {
        uint16_t *out_r = core + by * gw;
        if (by < full_gh) {
            for (bx = 0u; bx < full_gw; ++bx) {
                uint32_t avg_q8 = (uint32_t)out_r[bx] << norm_shift;
                out_r[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
            for (; bx < gw; ++bx) {
                uint32_t x0 = bx << cell_shift;
                uint32_t x1 = (x0 + cell_size < w) ? (x0 + cell_size) : w;
                uint32_t ny = cell_size / y_step;
                uint32_t nx = ((x1 - x0) + 1u) >> 1;
                uint32_t cnt = ny * nx;
                uint32_t avg_q8 = ((uint32_t)out_r[bx] << 8) / (cnt ? cnt : 1u);
                out_r[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        } else {
            uint32_t y0 = by << cell_shift;
            uint32_t y1 = (y0 + cell_size < h) ? (y0 + cell_size) : h;
            uint32_t ny = ((y1 - y0) + y_step - 1u) / y_step;
            for (bx = 0u; bx < gw; ++bx) {
                uint32_t x0 = bx << cell_shift;
                uint32_t x1 = (x0 + cell_size < w) ? (x0 + cell_size) : w;
                uint32_t nx = ((x1 - x0) + 1u) >> 1;
                uint32_t cnt = ny * nx;
                uint32_t avg_q8 = ((uint32_t)out_r[bx] << 8) / (cnt ? cnt : 1u);
                out_r[bx] = (uint16_t)((avg_q8 > 65280u) ? 65280u : avg_q8);
            }
        }
    }
}

static __attribute__((noinline)) void fx_apply_still_hdf_row_neon(
    uint8_t *row, uint32_t w, uint32_t y, const uint16_t *core,
    uint32_t gw, uint32_t gh, uint32_t cell_shift, int32_t hdf_alpha, uint16_t *q4_pad)
{
    uint32_t cell_size = 1u << cell_shift;
    uint32_t cell_mask = cell_size - 1u;
    uint32_t half = cell_size >> 1;
    uint32_t v_shift = cell_shift + 4u, v_round = 1u << (v_shift - 1u);
    uint32_t by0, by1, wy, iwy, bx, row_nz = 0u, x = 0u;
    const uint16_t *c0, *c1;

    if (y < half) {
        by0 = 0u; by1 = 0u; wy = 0u; iwy = cell_size;
    } else {
        uint32_t yp = y - half;
        by0 = yp >> cell_shift;
        if (by0 >= gh - 1u) { by0 = gh - 1u; by1 = gh - 1u; wy = 0u; iwy = cell_size; }
        else { by1 = by0 + 1u; wy = yp & cell_mask; iwy = cell_size - wy; }
    }
    c0 = core + by0 * gw;
    c1 = core + by1 * gw;
    for (bx = 0u; bx < gw; ++bx) {
        uint32_t q4 = ((uint32_t)c0[bx] * iwy + (uint32_t)c1[bx] * wy + v_round) >> v_shift;
        if (q4 > 4080u) q4 = 4080u;
        q4 = (q4 * (uint32_t)hdf_alpha + 128u) >> 8;
        q4_pad[bx + 1u] = (uint16_t)q4;
        row_nz |= q4;
    }
    q4_pad[0] = q4_pad[1];
    q4_pad[gw + 1u] = q4_pad[gw];
    if (row_nz < 8u) return;

#if defined(__aarch64__) && defined(__ARM_NEON)
    static const uint16_t k_wx_lo16[8]  = { 0, 1, 2, 3, 4, 5, 6, 7};
    static const uint16_t k_iwx_lo16[8] = {16,15,14,13,12,11,10, 9};
    static const uint16_t k_wx_hi16[8]  = { 8, 9,10,11,12,13,14,15};
    static const uint16_t k_iwx_hi16[8] = { 8, 7, 6, 5, 4, 3, 2, 1};
    if (cell_shift == 4u) {
        const uint16x8_t vwl = vld1q_u16(k_wx_lo16), vil = vld1q_u16(k_iwx_lo16);
        const uint16x8_t vwh = vld1q_u16(k_wx_hi16), vih = vld1q_u16(k_iwx_hi16);
        for (; x + 16u <= w; x += 16u) {
            const uint16_t *qp = q4_pad + (x >> 4);
            if ((qp[0] | qp[1] | qp[2]) == 0u) continue;
            vst1q_u8(row + x, fx_hdf_reg16_q4_neon(vld1q_u8(row + x), qp, vwh, vih, vwl, vil));
        }
    } else if (cell_shift == 5u) {
        if (w >= 16u) {
            uint32_t bl0 = ((uint32_t)q4_pad[1] + 8u) >> 4;
            if (bl0 > 255u) bl0 = 255u;
            if (bl0 != 0u) {
                uint8x16_t p0  = vld1q_u8(row);
                uint8x16_t b0  = vdupq_n_u8((uint8_t)bl0);
                uint8x16_t inv = vmvnq_u8(p0);
                uint8x8_t  alo = vrshrn_n_u16(vmull_u8(vget_low_u8(inv),  vget_low_u8(b0)),  8);
                uint8x8_t  ahi = vrshrn_n_u16(vmull_u8(vget_high_u8(inv), vget_high_u8(b0)), 8);
                vst1q_u8(row, vcombine_u8(vqadd_u8(vget_low_u8(p0), alo),
                                          vqadd_u8(vget_high_u8(p0), ahi)));
            }
            x = 16u;
        }
        {
            static const uint16_t k_s5_lo[8] = { 0, 1, 2, 3, 4, 5, 6, 7};
            static const uint16_t k_s5_hi[8] = { 8, 9,10,11,12,13,14,15};
            const uint16x8_t v_lo = vld1q_u16(k_s5_lo);
            const uint16x8_t v_hi = vld1q_u16(k_s5_hi);
            const uint16x8_t v_32 = vdupq_n_u16(32u);
            for (; x + 16u <= w; x += 16u) {
                uint32_t xp  = x - 16u;
                uint32_t bx0 = xp >> 5;
                uint32_t px0 = xp & 31u;
                uint16_t q0, q1, h0, h1;
                if (bx0 >= gw - 1u) break;
                q0 = q4_pad[bx0 + 1u];
                q1 = q4_pad[bx0 + 2u];
                if ((q0 | q1) == 0u) continue;
                h0 = (uint16_t)((q0 + 1u) >> 1);
                h1 = (uint16_t)((q1 + 1u) >> 1);
                {
                    uint16x8_t wlo   = vaddq_u16(vdupq_n_u16((uint16_t)px0), v_lo);
                    uint16x8_t whi   = vaddq_u16(vdupq_n_u16((uint16_t)px0), v_hi);
                    uint8x8_t  bl_lo = vqmovn_u16(vrshrq_n_u16(vmlaq_n_u16(vmulq_n_u16(vsubq_u16(v_32, wlo), h0), wlo, h1), 8));
                    uint8x8_t  bl_hi = vqmovn_u16(vrshrq_n_u16(vmlaq_n_u16(vmulq_n_u16(vsubq_u16(v_32, whi), h0), whi, h1), 8));
                    uint8x16_t p     = vld1q_u8(row + x);
                    uint8x8_t  alo   = vrshrn_n_u16(vmull_u8(vmvn_u8(vget_low_u8(p)),  bl_lo), 8);
                    uint8x8_t  ahi   = vrshrn_n_u16(vmull_u8(vmvn_u8(vget_high_u8(p)), bl_hi), 8);
                    vst1q_u8(row + x, vcombine_u8(vqadd_u8(vget_low_u8(p), alo),
                                                  vqadd_u8(vget_high_u8(p), ahi)));
                }
            }
        }
    }
#endif
    for (; x < w; ++x) {
        uint32_t bl;
        if (x < half) bl = ((uint32_t)q4_pad[1] + 8u) >> 4;
        else {
            uint32_t xp = x - half, bx0 = xp >> cell_shift;
            if (bx0 >= gw - 1u) bl = ((uint32_t)q4_pad[gw] + 8u) >> 4;
            else {
                uint32_t wx = xp & cell_mask, iwx = cell_size - wx;
                bl = ((uint32_t)q4_pad[bx0 + 1u] * iwx + (uint32_t)q4_pad[bx0 + 2u] * wx + (1u << (cell_shift + 3u))) >> (cell_shift + 4u);
            }
        }
        if (bl > 255u) bl = 255u;
        if (bl != 0u) {
            int32_t p = row[x];
            row[x] = fx_clamp_u8(p + (((255 - p) * (int32_t)bl + 128) >> 8));
        }
    }
}

static __attribute__((noinline)) FX_COLD int fx_build_still_leak_setup(
    ZfLeakScratch *ls, uint32_t w, uint32_t h, uint32_t leak_mode, uint32_t leak_seed,
    uint32_t *out_gx_min, uint32_t *out_gx_max, uint32_t *out_roi_x0, uint32_t *out_roi_x1,
    uint32_t *out_y_min, uint32_t *out_y_max, uint32_t *out_a0, uint32_t *out_a1,
    uint32_t *out_tier_gain)
{
    uint32_t pal = 0u, tier_gain = 0u, nlobe = 0u, gx, gy;
    uint32_t gx_min = FX_LEAK_GW, gx_max = 0u, gy_min = FX_LEAK_GH, gy_max = 0u;
    uint32_t roi_x0, roi_x1, y_min, y_max, a0, a1;

    fx_build_leak_archetype(leak_mode, leak_seed, ls->lobes, &nlobe, &pal, &tier_gain);
    for (gy = 0u; gy < FX_LEAK_GH; ++gy) {
        int32_t v = ((int32_t)gy - 2) * 1024 / (int32_t)(FX_LEAK_GH - 5u);
        for (gx = 0u; gx < FX_LEAK_GW; ++gx) {
            int32_t u = ((int32_t)gx - 2) * 1024 / (int32_t)(FX_LEAK_GW - 5u);
            uint32_t idx = gy * FX_LEAK_GW + gx;
            fx_leak_eval_lobes_at_uv(ls->lobes, nlobe, u, v, &ls->g_main[idx], &ls->g_sec[idx]);
        }
    }
    fx_build_leak_blur3_grid(ls->g_main, ls->g_tmp);
    fx_build_leak_blur3_grid(ls->g_sec,  ls->g_tmp);
    for (gy = 0u; gy < FX_LEAK_GH; ++gy) {
        for (gx = 0u; gx < FX_LEAK_GW; ++gx) {
            if ((ls->g_main[gy * FX_LEAK_GW + gx] | ls->g_sec[gy * FX_LEAK_GW + gx]) != 0u) {
                if (gx < gx_min) gx_min = gx;
                if (gx > gx_max) gx_max = gx;
                if (gy < gy_min) gy_min = gy;
                if (gy > gy_max) gy_max = gy;
            }
        }
    }
    if (gx_min > gx_max || gy_min > gy_max) return 0;
    fx_build_leak_init_tables(ls, w, leak_mode, pal);
    gx_min = (gx_min > 3u) ? (gx_min - 3u) : 0u;
    gx_max = (gx_max + 3u < FX_LEAK_GW) ? (gx_max + 3u) : (FX_LEAK_GW - 1u);
    gy_min = (gy_min > 3u) ? (gy_min - 3u) : 0u;
    gy_max = (gy_max + 3u < FX_LEAK_GH) ? (gy_max + 3u) : (FX_LEAK_GH - 1u);
    roi_x0 = (gx_min <= 2u) ? 0u : (uint32_t)(((uint64_t)(gx_min - 2u) * (uint64_t)w) / (FX_LEAK_GW - 5u));
    roi_x1 = (gx_max >= FX_LEAK_GW - 3u) ? w : (uint32_t)(((uint64_t)(gx_max - 1u) * (uint64_t)w + (FX_LEAK_GW - 6u)) / (FX_LEAK_GW - 5u));
    y_min  = (gy_min <= 2u) ? 0u : (uint32_t)(((uint64_t)(gy_min - 2u) * (uint64_t)h) / (FX_LEAK_GH - 5u));
    y_max  = (gy_max >= FX_LEAK_GH - 3u) ? h : (uint32_t)(((uint64_t)(gy_max - 1u) * (uint64_t)h + (FX_LEAK_GH - 6u)) / (FX_LEAK_GH - 5u));
    roi_x0 &= ~15u;
    roi_x1 = (roi_x1 + 15u) & ~15u;
    if (roi_x1 > w) roi_x1 = w;
    if (y_max > h)  y_max  = h;
    if (roi_x0 >= roi_x1 || y_min >= y_max) return 0;
    for (gx = 0u; gx < FX_LEAK_GW; ++gx) {
        ls->row_m[gx] = 0u;
        ls->row_s[gx] = 0u;
    }
    a0 = (roi_x0 & ~1u) >> 3;
    a1 = ((roi_x1 + 15u) >> 3) + 1u;
    {
        uint32_t max_anc = (w >> 3) + 1u;
        if (max_anc >= FX_LEAK_MAX_ANC) max_anc = FX_LEAK_MAX_ANC - 1u;
        if (a1 > max_anc) a1 = max_anc;
    }
    *out_gx_min = gx_min; *out_gx_max = gx_max;
    *out_roi_x0 = roi_x0; *out_roi_x1 = roi_x1;
    *out_y_min  = y_min;  *out_y_max  = y_max;
    *out_a0     = a0;     *out_a1     = a1;
    *out_tier_gain = tier_gain;
    return 1;
}

typedef struct {
    ZfLeakScratch *ls;
    uint32_t gx_min, gx_max, roi_x0, roi_x1, y_min, y_max, a0, a1, tier_gain, hm1;
    uint32_t blk_y0, blk_step, nseg, sx0[2], sx1[2], nz0, nz1;
    uint32_t is_bw;
    int      active;
} FxFusedLeakCtx;

static __attribute__((noinline)) void fx_apply_leak_fused_row(
    FxFusedLeakCtx *lc, uint8_t *yr, uint8_t *uvr, uint32_t yy)
{
    ZfLeakScratch *ls = lc->ls;
    uint32_t s, k;
    if (!lc->active || yy < lc->y_min || yy >= lc->y_max) return;
    if (yy == lc->y_min) {
        lc->blk_y0 = lc->y_min;
        lc->nz0 = fx_build_leak_eval_row_anchors(ls, lc->y_min, lc->hm1, lc->gx_min, lc->gx_max,
                                                 lc->a0, lc->a1, lc->tier_gain, lc->is_bw,
                                                 ls->anc0_ly, ls->anc0_cb, ls->anc0_cr);
        lc->blk_step = (lc->y_min + 4u < lc->y_max) ? 4u : (lc->y_max - 1u - lc->y_min);
        if (lc->blk_step > 0u) {
            lc->nz1 = fx_build_leak_eval_row_anchors(ls, lc->y_min + lc->blk_step, lc->hm1,
                                                     lc->gx_min, lc->gx_max, lc->a0, lc->a1,
                                                     lc->tier_gain, lc->is_bw,
                                                     ls->anc1_ly, ls->anc1_cb, ls->anc1_cr);
            lc->nseg = ((lc->nz0 | lc->nz1) != 0u)
                ? fx_leak_find_band_segs(ls->anc0_ly, ls->anc0_cb, ls->anc0_cr,
                                         ls->anc1_ly, ls->anc1_cb, ls->anc1_cr,
                                         lc->a0, lc->a1, lc->roi_x0, lc->roi_x1, lc->sx0, lc->sx1)
                : 0u;
        } else {
            lc->nz1 = 0u;
            lc->nseg = (lc->nz0 != 0u)
                ? fx_leak_find_band_segs(ls->anc0_ly, ls->anc0_cb, ls->anc0_cr,
                                         ls->anc0_ly, ls->anc0_cb, ls->anc0_cr,
                                         lc->a0, lc->a1, lc->roi_x0, lc->roi_x1, lc->sx0, lc->sx1)
                : 0u;
        }
    } else if (yy == lc->blk_y0 + lc->blk_step && lc->blk_step > 0u) {
        for (s = 0u; s < FX_LEAK_MAX_ANC; ++s) {
            ls->anc0_ly[s] = ls->anc1_ly[s];
            ls->anc0_cb[s] = ls->anc1_cb[s];
            ls->anc0_cr[s] = ls->anc1_cr[s];
        }
        lc->nz0 = lc->nz1;
        lc->blk_y0 = yy;
        lc->blk_step = (yy + 4u < lc->y_max) ? 4u : (lc->y_max - 1u - yy);
        if (lc->blk_step > 0u) {
            lc->nz1 = fx_build_leak_eval_row_anchors(ls, yy + lc->blk_step, lc->hm1,
                                                     lc->gx_min, lc->gx_max, lc->a0, lc->a1,
                                                     lc->tier_gain, lc->is_bw,
                                                     ls->anc1_ly, ls->anc1_cb, ls->anc1_cr);
            lc->nseg = ((lc->nz0 | lc->nz1) != 0u)
                ? fx_leak_find_band_segs(ls->anc0_ly, ls->anc0_cb, ls->anc0_cr,
                                         ls->anc1_ly, ls->anc1_cb, ls->anc1_cr,
                                         lc->a0, lc->a1, lc->roi_x0, lc->roi_x1, lc->sx0, lc->sx1)
                : 0u;
        } else {
            lc->nseg = (lc->nz0 != 0u)
                ? fx_leak_find_band_segs(ls->anc0_ly, ls->anc0_cb, ls->anc0_cr,
                                         ls->anc0_ly, ls->anc0_cb, ls->anc0_cr,
                                         lc->a0, lc->a1, lc->roi_x0, lc->roi_x1, lc->sx0, lc->sx1)
                : 0u;
        }
    }
    if (lc->nseg == 0u) return;
    k = yy - lc->blk_y0;
    if (k == 0u) {
        if (lc->nz0 == 0u) return;
        for (s = 0u; s < lc->nseg; ++s) {
            fx_apply_leak_row_from_anchors(yr, lc->is_bw ? (uint8_t *)0 : uvr,
                                           lc->sx0[s], lc->sx1[s], yy,
                                           ls->anc0_ly, ls->anc0_cb, ls->anc0_cr);
        }
    } else {
        uint16_t *tly = ls->anc_lr;
        int16_t  *tcb = (int16_t *)(void *)ls->anc_lg;
        int16_t  *tcr = (int16_t *)(void *)ls->anc_lb;
        for (s = 0u; s < lc->nseg; ++s) {
            uint32_t sa0 = (lc->sx0[s] & ~1u) >> 3;
            uint32_t sa1 = ((lc->sx1[s] + 15u) >> 3) + 1u;
            if (sa1 > lc->a1) sa1 = lc->a1;
            fx_apply_leak_interp_anchors_neon(tly, tcb, tcr,
                                              ls->anc0_ly, ls->anc0_cb, ls->anc0_cr,
                                              ls->anc1_ly, ls->anc1_cb, ls->anc1_cr,
                                              sa0, sa1, k, lc->blk_step);
            fx_apply_leak_row_from_anchors(yr, lc->is_bw ? (uint8_t *)0 : uvr,
                                           lc->sx0[s], lc->sx1[s], yy, tly, tcb, tcr);
        }
    }
}

static __attribute__((noinline)) void fx_apply_still_fused_24mp(
    const ZfStillFrameParams *p, int use_mist, int is_black_mist, int use_hdf,
    uint32_t hdf_tier, int32_t mist_alpha, int32_t k_core, int32_t k_wide,
    int has_leak, int has_grain, int grain_do_uv)
{
    ZfStillFusedScratch *fs = p->fused_scratch;
    uint8_t *y_buf = p->y_buf, *uv_buf = p->uv_buf;
    uint32_t w = p->w, h = p->h, ystride = p->ystride, uvstride = p->uvstride;
    uint32_t r_start = p->r_start, r_end = p->r_end;
    const uint8_t *y1d = p->s33_lut ? p->s33_lut->y1d : p->lv3d_lut->y1d;
    const uint8_t (*tbl)[4] = p->s33_lut ? p->s33_lut->table : p->lv3d_lut->table;
    uint32_t sy = p->s33_lut ? 1089u : 289u;
    uint32_t su = p->s33_lut ? 33u : 17u;
    int8_t *dy0 = (int8_t *)(void *)fs->lut_work;
    int8_t *dy1 = dy0 + 3072u, *dy_a = dy1 + 3072u, *dy_b = dy_a + 3072u, *dy_c = dy_b + 3072u;
    uint32_t *ax = (uint32_t *)(void *)(fs->lut_work + 15360u);
    uint32_t cell_shift = p->cell_shift;
    uint32_t cell_size = 1u << cell_shift;
    uint32_t gw = (w + cell_size - 1u) >> cell_shift;
    uint32_t gh = (h + cell_size - 1u) >> cell_shift;
    uint32_t full_bands = (r_end - 1u - r_start) >> 2;
    uint32_t band_end = r_start + (full_bands << 2);
    int use_zva = fx_lv3d_can_dc_zva_64();
    int uv_zva_ok = (use_zva && (((uintptr_t)uv_buf | (uintptr_t)uvstride) & 63u) == 0u) ? 1 : 0;
    int dual_scale = (w >= 3200u && ((p->fast_grain & 1u) == 0u)) ? 1 : 0;
    uint64_t dl = p->deadline_tick;
    int shed_counted = 0;
    int8_t *cur_dy_top = dy0;
    uint32_t y;
    FxFusedLeakCtx lc;
    uint8_t *vgrid_u8 = (uint8_t *)(void *)fs->hdf.core;
    uint8_t *mist_rb = (uint8_t *)(void *)fs->hdf.row_bloom_q4;
    uint16_t *hdf_q4 = fs->hdf.row_bloom_q4;

    if (!dual_scale) {
        grain_do_uv = 0;
    }

    if (p->s33_lut) fx_lv3d_init_axis33_l1(ax);
    else            fx_lv3d_init_axis_l1(ax);

    /* Single upfront bulk dc ivac for Y + sampled UV rows (+ full UV when dc zva skipped for unaligned stride) */
    for (y = r_start; y < r_end; ++y) {
        uint8_t *ur = uv_buf + (uint64_t)y * uvstride;
        fx_dcache_inv_nodsb(y_buf + (uint64_t)y * ystride, w);
        if (!uv_zva_ok || y >= band_end || (((y - r_start) & 3u) == 0u)) {
            fx_dcache_inv_nodsb(ur, w);
        } else {
            if (((uintptr_t)ur & 63u) != 0u)      fx_dcache_inv_nodsb(ur, 1u);
            if ((((uintptr_t)ur + w) & 63u) != 0u) fx_dcache_inv_nodsb(ur + w - 1u, 1u);
        }
    }
    fx_dsb_sy();

    if (dl != 0ull && fx_kernel_cntvct() > dl && (use_hdf || use_mist || has_leak || has_grain)) {
        volatile uint32_t *cp = &zf_sync()->burst_fx_shed_hits;
        __atomic_store_n(cp, __atomic_load_n(cp, __ATOMIC_RELAXED) + 1u, __ATOMIC_RELAXED);
        use_hdf = 0; use_mist = 0; has_leak = 0; has_grain = 0; grain_do_uv = 0;
        shed_counted = 1;
    }

    /* Pre-pass 1: Mist or HDF energy grid (uses post-LUT y1d, ZERO extra DRAM invalidation!) */
    if (use_hdf) {
        if (gw == 0u || gw > FX_HDF_MAX_GW || gh == 0u || gh > FX_HDF_MAX_GH ||
            (uint64_t)gw * gh > (uint64_t)FX_HDF_CORE_U16S) {
            use_hdf = 0;
        } else {
            fx_build_still_hdf_energy_y1d(y_buf, w, h, ystride, gw, gh, cell_shift, y1d, dy0, fs->hdf.core);
            fx_run_hdf_dual_iir_l1(fs->hdf.core, fs->hdf.wide, hdf_q4, gw, gh, hdf_tier, k_core, k_wide);
        }
    } else if (use_mist) {
        if (gw == 0u || gw > FX_MAX_GRID_W || gh == 0u ||
            (uint64_t)gw * gh > (uint64_t)(sizeof(fs->hdf.core))) {
            use_mist = 0;
        } else {
            fx_build_still_mist_vgrid_y1d(y_buf, w, h, ystride, cell_shift, is_black_mist, y1d, &fs->hdf, vgrid_u8);
        }
    }

    /* Pre-pass 2: Light Leak 2D B-spline field (P2-9 zeros row_m/row_s inside!) */
    lc.active = 0;
    lc.ls = (ZfLeakScratch *)(void *)fs->leak_raw;
    lc.hm1 = (h > 1u) ? (h - 1u) : 1u;
    lc.is_bw = p->is_bw;
    if (has_leak) {
        lc.active = fx_build_still_leak_setup(lc.ls, w, h, p->leak_mode, p->leak_seed,
                                              &lc.gx_min, &lc.gx_max, &lc.roi_x0, &lc.roi_x1,
                                              &lc.y_min, &lc.y_max, &lc.a0, &lc.a1, &lc.tier_gain);
    }

    /* Pre-pass 3: Opt-4 Zero-Tile Streaming 5-Row L1D Aperiodic Emulsion Grain (<0.1 ms pre-warm!) */
    if (has_grain) {
        fx_build_grain2d_stream(&fs->grain, p->grain_mode, p->grain_seed,
                                r_start, w, dual_scale, grain_do_uv);
    }

    /* Single streaming 4-row main pass: LUT -> Mist/HDF -> Leak -> Grain2D(Y+UV) -> dc civac ONCE! */
    fx_lv3d_chroma_row_grid_8x2(y_buf + (uint64_t)r_start * ystride,
                                uv_buf + (uint64_t)r_start * uvstride,
                                uv_buf + (uint64_t)r_start * uvstride,
                                w, tbl, ax, sy, su, cur_dy_top);
    for (y = r_start; y + 4u < r_end; y += 4u) {
        uint8_t *yr0 = y_buf + (uint64_t)y * ystride;
        uint8_t *yr1 = yr0 + ystride, *yr2 = yr1 + ystride, *yr3 = yr2 + ystride, *yr4 = yr3 + ystride;
        uint8_t *uv0 = uv_buf + (uint64_t)y * uvstride;
        uint8_t *uv1 = uv0 + uvstride, *uv2 = uv1 + uvstride, *uv3 = uv2 + uvstride, *uv4 = uv3 + uvstride;
        int8_t *next_dy = (cur_dy_top == dy0) ? dy1 : dy0;
        uint32_t k;

        if (dl != 0ull && (((y - r_start) & 63u) == 0u) && (has_grain || use_hdf || use_mist || lc.active)) {
            uint64_t now_k = fx_kernel_cntvct();
            if (now_k > dl) {
                grain_do_uv = 0;
                has_grain   = 0;
                if (now_k > dl + 1920000ull) {
                    use_hdf   = 0;
                    use_mist  = 0;
                    lc.active = 0;
                }
                if (!shed_counted) {
                    volatile uint32_t *cp = &zf_sync()->burst_fx_shed_hits;
                    __atomic_store_n(cp, __atomic_load_n(cp, __ATOMIC_RELAXED) + 1u, __ATOMIC_RELAXED);
                    shed_counted = 1;
                }
            }
        }

        if (y + 8u < r_end) {
            __builtin_prefetch(yr4 + 4u * ystride, 0, 0);
            __builtin_prefetch(uv4 + 4u * uvstride, 0, 0);
        }
        fx_lv3d_chroma_row_grid_8x2(yr4, uv4, uv4, w, tbl, ax, sy, su, next_dy);
        fx_lv3d_interp_uv3_dy3_l1(uv0, uv4, uv1, uv2, uv3,
                                  cur_dy_top, next_dy, dy_a, dy_b, dy_c, w, use_zva);
        fx_lv3d_y_pair_2dy_l1(yr0, yr1, w, y1d, cur_dy_top, dy_a);
        fx_lv3d_y_pair_2dy_l1(yr2, yr3, w, y1d, dy_b, dy_c);

        for (k = 0u; k < 4u; ++k) {
            uint8_t *yr  = yr0 + (uint64_t)k * ystride;
            uint8_t *uvr = uv0 + (uint64_t)k * uvstride;
            uint32_t yy  = y + k;
            if (use_hdf) {
                fx_apply_still_hdf_row_neon(yr, w, yy, fs->hdf.core, gw, gh, cell_shift, mist_alpha, hdf_q4);
            } else if (use_mist) {
                fx_apply_still_mist_row_neon(yr, w, yy, vgrid_u8, gw, gh, cell_shift, is_black_mist, mist_alpha, mist_rb);
            }
            if (lc.active) fx_apply_leak_fused_row(&lc, yr, uvr, yy);
            if (has_grain) fx_apply_grain2d_y_row_neon(yr, w, yy, p->grain_seed, &fs->grain, dual_scale);
        }
        if (grain_do_uv) {
            (void)fx_apply_grain2d_uv_pair_neon(yr0, uv0, uv1, w, y,      p->grain_seed, &fs->grain);
            (void)fx_apply_grain2d_uv_pair_neon(yr2, uv2, uv3, w, y + 2u, p->grain_seed, &fs->grain);
        }
        fx_dcache_clean_inv_nodsb(yr0, w); fx_dcache_clean_inv_nodsb(yr1, w);
        fx_dcache_clean_inv_nodsb(yr2, w); fx_dcache_clean_inv_nodsb(yr3, w);
        fx_dcache_clean_inv_nodsb(uv0, w); fx_dcache_clean_inv_nodsb(uv1, w);
        fx_dcache_clean_inv_nodsb(uv2, w); fx_dcache_clean_inv_nodsb(uv3, w);
        cur_dy_top = next_dy;
    }

    /* Tail rows [y .. r_end - 1] (top_ready=1 skips re-LUTing band_end UV/dy!) */
    {
        int top_ready = 1;
        for (; y < r_end; ++y) {
            uint8_t *yr  = y_buf + (uint64_t)y * ystride;
            uint8_t *uvr = uv_buf + (uint64_t)y * uvstride;
            if (!top_ready) {
                fx_lv3d_chroma_row_grid_8x2(yr, uvr, uvr, w, tbl, ax, sy, su, dy0);
                cur_dy_top = dy0;
            }
            top_ready = 0;
            fx_lv3d_y_row_l1(yr, yr, w, y1d, cur_dy_top);
            if (use_hdf) {
                fx_apply_still_hdf_row_neon(yr, w, y, fs->hdf.core, gw, gh, cell_shift, mist_alpha, hdf_q4);
            } else if (use_mist) {
                fx_apply_still_mist_row_neon(yr, w, y, vgrid_u8, gw, gh, cell_shift, is_black_mist, mist_alpha, mist_rb);
            }
            if (lc.active) fx_apply_leak_fused_row(&lc, yr, uvr, y);
            if (has_grain) {
                fx_apply_grain2d_y_row_neon(yr, w, y, p->grain_seed, &fs->grain, dual_scale);
                if (grain_do_uv && (y & 1u) == 0u) {
                    (void)fx_apply_grain2d_uv_pair_neon(yr, uvr, (uint8_t *)0, w, y, p->grain_seed, &fs->grain);
                }
            }
            fx_dcache_clean_inv_nodsb(yr, w);
            fx_dcache_clean_inv_nodsb(uvr, w);
        }
    }
    fx_dsb_sy();
}

static __attribute__((noinline)) void fx_apply_still_lut_subres(const ZfStillFrameParams *p)
{
    uint8_t *y_buf = p->y_buf, *uv_buf = p->uv_buf;
    uint32_t w = p->w, h = p->h, ystride = p->ystride, uvstride = p->uvstride;
    uint32_t r_start = p->r_start, r_end = (p->r_end > 0u && p->r_end <= h) ? p->r_end : h;
    const uint8_t *y1d = p->s33_lut ? p->s33_lut->y1d : p->lv3d_lut->y1d;
    const uint8_t (*tbl)[4] = p->s33_lut ? p->s33_lut->table : p->lv3d_lut->table;
    uint32_t sy = p->s33_lut ? 1089u : 289u;
    uint32_t su = p->s33_lut ? 33u : 17u;
    int8_t *dy0 = (int8_t *)(void *)p->fused_scratch->lut_work;
    int8_t *dy1 = dy0 + 3072u;
    uint32_t *ax = (uint32_t *)(void *)(p->fused_scratch->lut_work + 15360u);
    uint32_t y;

    if (p->s33_lut) fx_lv3d_init_axis33_l1(ax);
    else            fx_lv3d_init_axis_l1(ax);
    for (y = r_start; y < r_end; ++y) {
        fx_dcache_inv_nodsb(y_buf + (uint64_t)y * ystride, w);
        fx_dcache_inv_nodsb(uv_buf + (uint64_t)y * uvstride, w);
    }
    fx_dsb_sy();
    for (y = r_start; y + 1u < r_end; y += 2u) {
        uint8_t *yr0 = y_buf + (uint64_t)y * ystride, *yr1 = yr0 + ystride;
        uint8_t *uv0 = uv_buf + (uint64_t)y * uvstride, *uv1 = uv0 + uvstride;
        fx_lv3d_chroma_row_grid_8x2(yr0, uv0, uv0, w, tbl, ax, sy, su, dy0);
        fx_lv3d_chroma_row_grid_8x2(yr1, uv1, uv1, w, tbl, ax, sy, su, dy1);
        fx_lv3d_y_pair_2dy_l1(yr0, yr1, w, y1d, dy0, dy1);
        fx_dcache_clean_inv_nodsb(yr0, w); fx_dcache_clean_inv_nodsb(yr1, w);
        fx_dcache_clean_inv_nodsb(uv0, w); fx_dcache_clean_inv_nodsb(uv1, w);
    }
    if (y < r_end) {
        uint8_t *yr = y_buf + (uint64_t)y * ystride, *uv = uv_buf + (uint64_t)y * uvstride;
        fx_lv3d_chroma_row_grid_8x2(yr, uv, uv, w, tbl, ax, sy, su, dy0);
        fx_lv3d_y_row_l1(yr, yr, w, y1d, dy0);
        fx_dcache_clean_inv_nodsb(yr, w); fx_dcache_clean_inv_nodsb(uv, w);
    }
    fx_dsb_sy();
}

void zf_photo_fx_apply_still_frame(const ZfStillFrameParams *p)
{
    int use_mist, is_black_mist, use_hdf, use_grain, is_hp5;
    int has_leak, has_still_grain, grain_do_uv, need_upfront_y, need_upfront_uv;
    int has_lut, y_dirty = 0;
    uint32_t hdf_tier, y, g_exec = 0u, r_start, r_end;
    uint64_t dl;
    int32_t mist_alpha, k_core, k_wide, grain_amp;

    if (!p || !p->y_buf || !p->hdf_scratch || p->w < 2u || p->h < 2u || p->ystride < p->w) return;
    dl      = p->deadline_tick;
    r_start = p->r_start;
    r_end   = (p->r_end > r_start && p->r_end <= p->h) ? p->r_end : p->h;
    has_lut = (p->s33_lut != (const ZfStill33Lut *)0 || p->lv3d_lut != (const ZfLv3dLut *)0) ? 1 : 0;

    fx_decode_modes(ZF_FX_PACK_MODES(p->mist_mode, p->grain_mode, p->cell_shift),
                    &use_mist, &is_black_mist, &use_hdf, &hdf_tier,
                    &mist_alpha, &k_core, &k_wide, &use_grain, &is_hp5, &grain_amp);

    has_leak        = (p->leak_mode != ZF_PHOTO_FX_LEAK_OFF && p->leak_mode <= ZF_PHOTO_FX_LEAK_RETRO &&
                       p->w >= 16u && p->w <= FX_LEAK_MAX_W && p->h >= 16u && p->h <= 6144u) ? 1 : 0;
    has_still_grain = (p->grain_mode != ZF_PHOTO_FX_GRAIN_OFF && p->grain_mode <= ZF_PHOTO_FX_GRAIN_MAX &&
                       p->w >= 16u && p->w <= FX_JPEG_MAX_W) ? 1 : 0;
    grain_do_uv     = (has_still_grain &&
                       p->grain_mode <= ZF_PHOTO_FX_GRAIN_CNEG_HI &&
                       !p->is_bw && p->uv_buf != (uint8_t *)0) ? 1 : 0;

    /* V8.6.4 FAST PATH: Unified single-pass fused Still for BOTH 24MP & >=640px JPEG1 previews! */
    if (has_lut && p->fused_scratch && p->uv_buf && p->yuv_fmt == 0u &&
        p->w >= 640u && p->w <= 6144u && (r_end - r_start) >= 5u) {
        fx_apply_still_fused_24mp(p, use_mist, is_black_mist, use_hdf, hdf_tier,
                                  mist_alpha, k_core, k_wide, has_leak,
                                  has_still_grain, grain_do_uv);
        return;
    }

    /* Sub-resolution or small-crop LUT path (reuses 33^3/17^3 8x2 NEON!) */
    {
        int subres_lut_ran = 0;
        if (has_lut && p->fused_scratch && p->uv_buf && p->yuv_fmt == 0u) {
            fx_apply_still_lut_subres(p);
            subres_lut_ran = 1;
        }

        /* Mode 0 / sub-res standalone FX (uses Opt-3+ 2D Coprime Grain + P2-9 + P2-10!) */
        grain_do_uv = (grain_do_uv && ((p->fast_grain & 1u) == 0u)) ? 1 : 0;
        need_upfront_y  = (use_mist || use_hdf || has_still_grain) ? 1 : 0;
        need_upfront_uv = grain_do_uv;
        if ((need_upfront_y || need_upfront_uv) && (!subres_lut_ran || r_start != 0u || r_end != p->h)) {
            for (y = 0u; y < p->h; ++y) {
                if (need_upfront_y) {
                    fx_dcache_inv_nodsb(p->y_buf + (uint64_t)y * p->ystride, p->w);
                }
                if (need_upfront_uv && (p->yuv_fmt == 0u || (y & 1u) == 0u)) {
                    uint32_t uv_y = (p->yuv_fmt == 1u) ? (y >> 1) : y;
                    fx_dcache_inv_nodsb(p->uv_buf + (uint64_t)uv_y * p->uvstride, p->w);
                }
            }
            fx_dsb_sy();
        }
    }

    /* 1. Optical Diffusion */
    if (use_hdf || use_mist) {
        if (dl != 0ull && fx_kernel_cntvct() + 2880000ull > dl) {
            volatile uint32_t *cp = &zf_sync()->burst_fx_shed_hits;
            __atomic_store_n(cp, __atomic_load_n(cp, __ATOMIC_RELAXED) + 1u, __ATOMIC_RELAXED);
        } else if (use_hdf) {
            fx_apply_hdf_iir_and_blend(p->y_buf, p->w, p->h, p->ystride, p->cell_shift, hdf_tier,
                                       k_core, k_wide, mist_alpha,
                                       0, 0, 0, p->grain_seed, p->hdf_scratch,
                                       0, 5 | 8 | (has_still_grain ? 2 : 0));
            if (has_still_grain) y_dirty = 1;
        } else {
            fx_apply_mist_fast(p->y_buf, p->w, p->h, p->ystride, p->cell_shift, is_black_mist, mist_alpha,
                               1 | 4 | (has_still_grain ? 2 : 0), p->hdf_scratch);
            if (has_still_grain) y_dirty = 1;
        }
    }

    /* 2. Random Light Leak */
    if (has_leak) {
        if (dl != 0ull && fx_kernel_cntvct() + 2400000ull > dl) {
            volatile uint32_t *cp = &zf_sync()->burst_fx_shed_hits;
            __atomic_store_n(cp, __atomic_load_n(cp, __ATOMIC_RELAXED) + 1u, __ATOMIC_RELAXED);
        } else {
            uint64_t lk_t0 = fx_kernel_cntvct();
            int leak_cflags = 0;
            if (need_upfront_y)  leak_cflags |= 1;
            if (has_still_grain) leak_cflags |= 2;
            if (need_upfront_uv) leak_cflags |= 8;
            fx_apply_still_light_leak(p->y_buf, p->uv_buf, p->w, p->h, p->ystride, p->uvstride,
                                      p->yuv_fmt, p->leak_mode, p->leak_seed, p->is_bw,
                                      leak_cflags, p->hdf_scratch);
            if (has_still_grain) y_dirty = 1;
            if (p->w >= ZF_STILL_FULL_MIN_W) {
                zf_lut_state()->still_leak_last_us = (uint32_t)((fx_kernel_cntvct() - lk_t0) / 24ull);
            }
        }
    }

    /* 3. Negative-Film Emulsion Grain (Opt-3+ 2D Coprime Dual-Tile) */
    if (has_still_grain) {
        uint64_t gr_t0 = fx_kernel_cntvct();
        g_exec = ((p->fast_grain & 1u) != 0u) ? 1u : 0u;
        if (dl != 0ull) {
            if (gr_t0 + 4320000ull > dl) {
                volatile uint32_t *cp = &zf_sync()->burst_fx_shed_hits;
                g_exec = 2u;
                __atomic_store_n(cp, __atomic_load_n(cp, __ATOMIC_RELAXED) + 1u, __ATOMIC_RELAXED);
            } else if (g_exec == 0u && gr_t0 + 12000000ull > dl) {
                volatile uint32_t *cp = &zf_sync()->burst_fast_grain_hits;
                g_exec = 1u;
                __atomic_store_n(cp, __atomic_load_n(cp, __ATOMIC_RELAXED) + 1u, __ATOMIC_RELAXED);
            }
        }
        if (g_exec < 2u && (p->fast_grain & 2u) != 0u) {
            uint32_t pm = zf_still_grain_preempt_mode(p->w);
            if (pm > g_exec) g_exec = pm;
        }
        if (g_exec < 2u && p->fused_scratch) {
            fx_apply_grain2d_standalone(p->y_buf, grain_do_uv ? p->uv_buf : (uint8_t *)0,
                                        p->w, p->h, p->ystride, p->uvstride, p->yuv_fmt,
                                        p->grain_mode, p->grain_seed, p->is_bw,
                                        (g_exec >= 1u) ? 1 : 0, 1, &p->fused_scratch->grain);
        } else if (g_exec == 1u) {
            fx_apply_grain_only_fast(p->y_buf, p->w, p->h, p->ystride,
                                     is_hp5, (grain_amp > 0) ? grain_amp : 18,
                                     p->grain_seed, 1, p->hdf_scratch);
        } else if (y_dirty) {
            for (y = 0u; y < p->h; ++y) {
                fx_dcache_clean_inv_nodsb(p->y_buf + (uint64_t)y * p->ystride, p->w);
            }
            fx_dsb_sy();
        }
        if (p->w >= ZF_STILL_FULL_MIN_W) {
            zf_lut_state()->still_grain_last_us = (uint32_t)((fx_kernel_cntvct() - gr_t0) / 24ull);
        }
    }
}
