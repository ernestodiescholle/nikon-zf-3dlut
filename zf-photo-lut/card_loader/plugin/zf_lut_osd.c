/* SPDX-License-Identifier: GPL-3.0-only */
/* Freestanding AArch64 scalar LiveView HUD Toast renderer for Nikon Zf 3D LUT (V7.0.12):
 *  - Primary path: EXPEED 7 hardware alpha-composited OSD Plane 2/3 (RGBA8888 / YUV+A8 / YUV+A4)
 *    with 64px-aligned rect cache maintenance, 64-bit bulk copy/fill, 4-slot multi-buffer pool
 *    synchronization, lossless background save/restore, and 2-corner sentinel safety guard.
 *  - Fallback path: Direct LiveView NV12 overlay (zf_lut_osd_draw) if no HW OSD window is active.
 */
#include "zf_lut_osd.h"

#define HUD_BW 512u
#define HUD_BH 58u
#define HUD_CACHE_LINE 64u
#define HUD_POOL_MAX 4u

/* Compact 5x7 column-major bitmap font for ASCII 0x20..0x5F (64 glyphs x 5 bytes = 320 bytes).
 * Lowercase letters 'a'..'z' map cleanly to uppercase for crisp, unmistakable EVF/LCD legibility. */
static const uint8_t k_font5x7[64][5] = {
    {0x00,0x00,0x00,0x00,0x00}, /* ' ' 0x20 */
    {0x00,0x00,0x5f,0x00,0x00}, /* '!' 0x21 */
    {0x00,0x07,0x00,0x07,0x00}, /* '"' 0x22 */
    {0x14,0x7f,0x14,0x7f,0x14}, /* '#' 0x23 */
    {0x24,0x2a,0x7f,0x2a,0x12}, /* '$' 0x24 */
    {0x23,0x13,0x08,0x64,0x62}, /* '%' 0x25 */
    {0x36,0x49,0x55,0x22,0x50}, /* '&' 0x26 */
    {0x00,0x05,0x03,0x00,0x00}, /* ''' 0x27 */
    {0x00,0x1c,0x22,0x41,0x00}, /* '(' 0x28 */
    {0x00,0x41,0x22,0x1c,0x00}, /* ')' 0x29 */
    {0x14,0x08,0x3e,0x08,0x14}, /* '*' 0x2A */
    {0x08,0x08,0x3e,0x08,0x08}, /* '+' 0x2B */
    {0x00,0x50,0x30,0x00,0x00}, /* ',' 0x2C */
    {0x08,0x08,0x08,0x08,0x08}, /* '-' 0x2D */
    {0x00,0x60,0x60,0x00,0x00}, /* '.' 0x2E */
    {0x20,0x10,0x08,0x04,0x02}, /* '/' 0x2F */
    {0x3e,0x51,0x49,0x45,0x3e}, /* '0' 0x30 */
    {0x00,0x42,0x7f,0x40,0x00}, /* '1' 0x31 */
    {0x42,0x61,0x51,0x49,0x46}, /* '2' 0x32 */
    {0x21,0x41,0x45,0x4b,0x31}, /* '3' 0x33 */
    {0x18,0x14,0x12,0x7f,0x10}, /* '4' 0x34 */
    {0x27,0x45,0x45,0x45,0x39}, /* '5' 0x35 */
    {0x3c,0x4a,0x49,0x49,0x30}, /* '6' 0x36 */
    {0x01,0x71,0x09,0x05,0x03}, /* '7' 0x37 */
    {0x36,0x49,0x49,0x49,0x36}, /* '8' 0x38 */
    {0x06,0x49,0x49,0x29,0x1e}, /* '9' 0x39 */
    {0x00,0x36,0x36,0x00,0x00}, /* ':' 0x3A */
    {0x00,0x56,0x36,0x00,0x00}, /* ';' 0x3B */
    {0x08,0x14,0x22,0x41,0x00}, /* '<' 0x3C */
    {0x14,0x14,0x14,0x14,0x14}, /* '=' 0x3D */
    {0x00,0x41,0x22,0x14,0x08}, /* '>' 0x3E */
    {0x02,0x01,0x51,0x09,0x06}, /* '?' 0x3F */
    {0x32,0x49,0x79,0x41,0x3e}, /* '@' 0x40 */
    {0x7e,0x11,0x11,0x11,0x7e}, /* 'A' 0x41 */
    {0x7f,0x49,0x49,0x49,0x36}, /* 'B' 0x42 */
    {0x3e,0x41,0x41,0x41,0x22}, /* 'C' 0x43 */
    {0x7f,0x41,0x41,0x22,0x1c}, /* 'D' 0x44 */
    {0x7f,0x49,0x49,0x49,0x41}, /* 'E' 0x45 */
    {0x7f,0x09,0x09,0x09,0x01}, /* 'F' 0x46 */
    {0x3e,0x41,0x49,0x49,0x7a}, /* 'G' 0x47 */
    {0x7f,0x08,0x08,0x08,0x7f}, /* 'H' 0x48 */
    {0x00,0x41,0x7f,0x41,0x00}, /* 'I' 0x49 */
    {0x20,0x40,0x41,0x3f,0x01}, /* 'J' 0x4A */
    {0x7f,0x08,0x14,0x22,0x41}, /* 'K' 0x4B */
    {0x7f,0x40,0x40,0x40,0x40}, /* 'L' 0x4C */
    {0x7f,0x02,0x0c,0x02,0x7f}, /* 'M' 0x4D */
    {0x7f,0x04,0x08,0x10,0x7f}, /* 'N' 0x4E */
    {0x3e,0x41,0x41,0x41,0x3e}, /* 'O' 0x4F */
    {0x7f,0x09,0x09,0x09,0x06}, /* 'P' 0x50 */
    {0x3e,0x41,0x51,0x21,0x5e}, /* 'Q' 0x51 */
    {0x7f,0x09,0x19,0x29,0x46}, /* 'R' 0x52 */
    {0x46,0x49,0x49,0x49,0x31}, /* 'S' 0x53 */
    {0x01,0x01,0x7f,0x01,0x01}, /* 'T' 0x54 */
    {0x3f,0x40,0x40,0x40,0x3f}, /* 'U' 0x55 */
    {0x1f,0x20,0x40,0x20,0x1f}, /* 'V' 0x56 */
    {0x3f,0x40,0x38,0x40,0x3f}, /* 'W' 0x57 */
    {0x63,0x14,0x08,0x14,0x63}, /* 'X' 0x58 */
    {0x07,0x08,0x70,0x08,0x07}, /* 'Y' 0x59 */
    {0x61,0x51,0x49,0x45,0x43}, /* 'Z' 0x5A */
    {0x00,0x7f,0x41,0x41,0x00}, /* '[' 0x5B */
    {0x02,0x04,0x08,0x10,0x20}, /* '\' 0x5C */
    {0x00,0x41,0x41,0x7f,0x00}, /* ']' 0x5D */
    {0x04,0x02,0x01,0x02,0x04}, /* '^' 0x5E */
    {0x40,0x40,0x40,0x40,0x40}  /* '_' 0x5F */
};

/* Static .bss backup buffer holding saved Nikon OSD pixels under the 512x58 toast rect:
 *  - RGBA8888: 512 * 58 * 4 = 118,784 B
 *  - YUV+A8:   512 * 58 * 2 (59,392 B) + 512 * 58 * 1 (29,696 B) = 89,088 B
 *  - YUV+A4:   512 * 58 * 2 (59,392 B) + 256 * 58 * 1 (14,848 B) = 74,240 B */
static uint8_t g_hud_bg_save[HUD_BW * HUD_BH * 4u];

typedef struct {
    ZfOsdSurface surf;
    uint32_t valid;
    uint32_t sent_slot;
    uint32_t sent_pct;
    uint32_t sent_ab;
    uint8_t  sent_px[4];
} ZfOsdPoolSlot;

typedef struct {
    ZfOsdPoolSlot slots[HUD_POOL_MAX];
    uint32_t pool_count;
    uint32_t last_idx;
    uint32_t active;
    uint32_t bg_valid;
    uint32_t bx;
    uint32_t by;
    uint32_t w;
    uint32_t h;
    uint32_t fmt;
} ZfOsdHwCtx;

static ZfOsdHwCtx g_osd_hw_ctx;

typedef struct {
    uint8_t r, g, b, a;
    uint8_t y, cb, cr, a4;
} HudColor;

static uint64_t __attribute__((noinline)) osd_at_s1e1r(uint64_t va)
{
    uint64_t daif, par;
    __asm__ volatile(
        "mrs %0, daif\n\t"
        "msr daifset, #3\n\t"
        "at s1e1r, %2\n\t"
        "isb\n\t"
        "mrs %1, par_el1\n\t"
        "msr daif, %0"
        : "=&r"(daif), "=&r"(par)
        : "r"(va)
        : "memory");
    return par;
}

static void __attribute__((noinline)) osd_dcache_civac_range(const void *addr, size_t size)
{
    uintptr_t p, end;
    if (!addr || !size) {
        return;
    }
    p = ((uintptr_t)addr) & ~(uintptr_t)(HUD_CACHE_LINE - 1u);
    end = (uintptr_t)addr + size;
    while (p < end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += HUD_CACHE_LINE;
    }
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
}

static int osd_range_mapped_nondev(const void *ptr, size_t bytes)
{
    uint64_t va = (uint64_t)(uintptr_t)ptr;
    uint64_t p0, p1;
    if (!ptr || bytes == 0u) {
        return 0;
    }
    p0 = osd_at_s1e1r(va);
    p1 = osd_at_s1e1r(va + (uint64_t)bytes - 1ull);
    if (((p0 | p1) & 1ull) != 0ull ||
        ((p0 >> 56) & 0xffu) == 0u ||
        ((p1 >> 56) & 0xffu) == 0u) {
        return 0;
    }
    return 1;
}

/* Extract a clean printable ASCII name for a slot (uses slot->label if clean ASCII,
 * otherwise falls back to the filename stem from slot->path). */
static void extract_ascii_slot_name(const ZfLutSlot *slot, char *out, uint32_t cap)
{
    const char *src = slot->label;
    int from_path = 0;
    uint32_t n = 0u;
    if (src[0] == '\0') {
        const char *p = slot->path;
        src = p;
        while (*p) {
            if (*p == '\\' || *p == '/') src = p + 1;
            p++;
        }
        from_path = 1;
    }
    while (src[n] && n + 1u < cap) {
        char c = src[n];
        if (from_path && (c == '.' || c == '~')) break;
        if (c == '~') c = '-';
        else if (c == '_') c = ' ';
        out[n++] = c;
    }
    while (n > 0u && out[n - 1u] == ' ') n--;
    out[n] = '\0';
}

static uint32_t format_hud_labels(const ZfPluginState *st, int ab_original,
                                  char left_txt[32], char right_txt[12],
                                  uint32_t *out_pct, HudColor *out_acc)
{
    uint32_t pct = st->strength_pct;
    uint32_t pos = 0u, rlen = 0u;
    if (pct > 100u) pct = 100u;

    left_txt[0] = '\0';
    right_txt[0] = '\0';

    if (ab_original) {
        /* Cool Cyan */
        out_acc->r = 140u; out_acc->g = 235u; out_acc->b = 255u; out_acc->a = 255u;
        out_acc->y = 205u; out_acc->cb = 185u; out_acc->cr = 82u; out_acc->a4 = 0xffu;
        pos = zf_str_append(left_txt, 0u, 32u, "[A/B] ORIGINAL");
        rlen = zf_str_append(right_txt, 0u, 12u, "0%");
        pct = 0u;
    } else if (st->active_slot == 0u || st->active_slot > st->slot_count) {
        /* Neutral Silver */
        out_acc->r = 160u; out_acc->g = 160u; out_acc->b = 160u; out_acc->a = 255u;
        out_acc->y = 160u; out_acc->cb = 128u; out_acc->cr = 128u; out_acc->a4 = 0xffu;
        pos = zf_str_append(left_txt, 0u, 32u, "3D LUT: OFF");
        rlen = zf_str_append(right_txt, 0u, 12u, "OFF");
        pct = 0u;
    } else {
        char name[18];
        /* Classic Nikon Gold/Yellow */
        out_acc->r = 255u; out_acc->g = 210u; out_acc->b = 40u; out_acc->a = 255u;
        out_acc->y = 224u; out_acc->cb = 38u; out_acc->cr = 148u; out_acc->a4 = 0xffu;
        pos = zf_str_append(left_txt, 0u, 32u, "[");
        pos = zf_append_u64_dec(left_txt, pos, 32u, (uint64_t)st->active_slot);
        pos = zf_str_append(left_txt, pos, 32u, "/");
        pos = zf_append_u64_dec(left_txt, pos, 32u, (uint64_t)st->slot_count);
        pos = zf_str_append(left_txt, pos, 32u, "] ");
        extract_ascii_slot_name(&st->slots[st->active_slot - 1u], name, sizeof(name));
        if (name[0] != '\0') {
            pos = zf_str_append(left_txt, pos, 32u, name);
        } else {
            pos = zf_str_append(left_txt, pos, 32u, "LUT ");
            pos = zf_append_u64_dec(left_txt, pos, 32u, (uint64_t)st->active_slot);
        }
        rlen = zf_append_u64_dec(right_txt, 0u, 12u, (uint64_t)pct);
        rlen = zf_str_append(right_txt, rlen, 12u, "%");
    }
    (void)pos;
    *out_pct = pct;
    return rlen;
}

/* ---------------- Hardware Alpha-Composited OSD Plane 2/3 Renderer ---------------- */

static void osd_dcache_civac_nobar(const void *addr, size_t size)
{
    uintptr_t p, end;
    if (!addr || !size) {
        return;
    }
    p = ((uintptr_t)addr) & ~(uintptr_t)(HUD_CACHE_LINE - 1u);
    end = (uintptr_t)addr + size;
    while (p < end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += HUD_CACHE_LINE;
    }
}

static void __attribute__((noinline)) osd_hw_rect_civac(const ZfOsdSurface *surf,
                                                        uint32_t bx, uint32_t by)
{
    uint32_t y;
    size_t fb_xoff, fb_bytes, a_xoff = 0u, a_bytes = 0u;
    if (surf->fmt == ZF_OSD_FMT_RGBA8888) {
        fb_xoff = (size_t)bx * 4u;
        fb_bytes = (size_t)HUD_BW * 4u;
    } else if (surf->fmt == ZF_OSD_FMT_YUV_A8) {
        fb_xoff = (size_t)bx * 2u;
        fb_bytes = (size_t)HUD_BW * 2u;
        a_xoff = (size_t)bx;
        a_bytes = (size_t)HUD_BW;
    } else {
        fb_xoff = (size_t)bx * 2u;
        fb_bytes = (size_t)HUD_BW * 2u;
        a_xoff = (size_t)(bx >> 1);
        a_bytes = (size_t)(HUD_BW >> 1);
    }
    for (y = 0u; y < HUD_BH; ++y) {
        osd_dcache_civac_nobar(surf->fb + (size_t)(by + y) * surf->stride + fb_xoff, fb_bytes);
        if (a_bytes != 0u && surf->alpha) {
            osd_dcache_civac_nobar(surf->alpha + (size_t)(by + y) * surf->astride + a_xoff, a_bytes);
        }
    }
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
}

static void osd_copy_row(uint8_t *dst, const uint8_t *src, size_t n)
{
    if ((((uintptr_t)dst | (uintptr_t)src | n) & 7u) == 0u) {
        uint64_t *d64 = (uint64_t *)(void *)dst;
        const uint64_t *s64 = (const uint64_t *)(const void *)src;
        size_t q = n >> 3;
        size_t i;
        for (i = 0u; i < q; ++i) {
            d64[i] = s64[i];
        }
    } else {
        size_t i;
        for (i = 0u; i < n; ++i) {
            dst[i] = src[i];
        }
    }
}

static void osd_hw_save_bg(const ZfOsdSurface *surf, uint32_t bx, uint32_t by)
{
    uint32_t y;
    if (surf->fmt == ZF_OSD_FMT_RGBA8888) {
        uint8_t *dst = g_hud_bg_save;
        const size_t row_bytes = (size_t)HUD_BW * 4u;
        for (y = 0u; y < HUD_BH; ++y) {
            const uint8_t *src = surf->fb + (size_t)(by + y) * surf->stride + (size_t)bx * 4u;
            osd_copy_row(dst, src, row_bytes);
            dst += row_bytes;
        }
    } else {
        const size_t fb_row_bytes = (size_t)HUD_BW * 2u;
        const size_t a_row_bytes = (surf->fmt == ZF_OSD_FMT_YUV_A8) ? (size_t)HUD_BW : (size_t)(HUD_BW >> 1);
        uint8_t *dst_fb = g_hud_bg_save;
        uint8_t *dst_a  = g_hud_bg_save + fb_row_bytes * HUD_BH;
        for (y = 0u; y < HUD_BH; ++y) {
            const uint8_t *src_fb = surf->fb + (size_t)(by + y) * surf->stride + (size_t)bx * 2u;
            const uint8_t *src_a  = surf->alpha + (size_t)(by + y) * surf->astride +
                                    ((surf->fmt == ZF_OSD_FMT_YUV_A8) ? (size_t)bx : (size_t)(bx >> 1));
            osd_copy_row(dst_fb, src_fb, fb_row_bytes);
            osd_copy_row(dst_a, src_a, a_row_bytes);
            dst_fb += fb_row_bytes;
            dst_a  += a_row_bytes;
        }
    }
}

static void osd_hw_restore_bg(const ZfOsdSurface *surf, uint32_t bx, uint32_t by)
{
    uint32_t y;
    if (surf->fmt == ZF_OSD_FMT_RGBA8888) {
        const uint8_t *src = g_hud_bg_save;
        const size_t row_bytes = (size_t)HUD_BW * 4u;
        for (y = 0u; y < HUD_BH; ++y) {
            uint8_t *dst = surf->fb + (size_t)(by + y) * surf->stride + (size_t)bx * 4u;
            osd_copy_row(dst, src, row_bytes);
            src += row_bytes;
        }
    } else {
        const size_t fb_row_bytes = (size_t)HUD_BW * 2u;
        const size_t a_row_bytes = (surf->fmt == ZF_OSD_FMT_YUV_A8) ? (size_t)HUD_BW : (size_t)(HUD_BW >> 1);
        const uint8_t *src_fb = g_hud_bg_save;
        const uint8_t *src_a  = g_hud_bg_save + fb_row_bytes * HUD_BH;
        for (y = 0u; y < HUD_BH; ++y) {
            uint8_t *dst_fb = surf->fb + (size_t)(by + y) * surf->stride + (size_t)bx * 2u;
            uint8_t *dst_a  = surf->alpha + (size_t)(by + y) * surf->astride +
                              ((surf->fmt == ZF_OSD_FMT_YUV_A8) ? (size_t)bx : (size_t)(bx >> 1));
            osd_copy_row(dst_fb, src_fb, fb_row_bytes);
            osd_copy_row(dst_a, src_a, a_row_bytes);
            src_fb += fb_row_bytes;
            src_a  += a_row_bytes;
        }
    }
}

static void osd_hw_corner_ptrs(const ZfOsdSurface *surf, uint32_t bx, uint32_t by,
                               const uint8_t **tl_fb, const uint8_t **br_fb,
                               const uint8_t **tl_a,  const uint8_t **br_a)
{
    uint32_t brx = bx + HUD_BW - 2u;
    uint32_t bry = by + HUD_BH - 1u;
    if (surf->fmt == ZF_OSD_FMT_RGBA8888) {
        *tl_fb = surf->fb + (size_t)by * surf->stride + (size_t)bx * 4u;
        *br_fb = surf->fb + (size_t)bry * surf->stride + (size_t)brx * 4u;
        *tl_a = (const uint8_t *)0;
        *br_a = (const uint8_t *)0;
    } else if (surf->fmt == ZF_OSD_FMT_YUV_A8) {
        *tl_fb = surf->fb + (size_t)by * surf->stride + (size_t)bx * 2u;
        *br_fb = surf->fb + (size_t)bry * surf->stride + (size_t)brx * 2u;
        *tl_a  = surf->alpha + (size_t)by * surf->astride + (size_t)bx;
        *br_a  = surf->alpha + (size_t)bry * surf->astride + (size_t)brx;
    } else {
        *tl_fb = surf->fb + (size_t)by * surf->stride + (size_t)bx * 2u;
        *br_fb = surf->fb + (size_t)bry * surf->stride + (size_t)brx * 2u;
        *tl_a  = surf->alpha + (size_t)by * surf->astride + (size_t)(bx >> 1);
        *br_a  = surf->alpha + (size_t)bry * surf->astride + (size_t)(brx >> 1);
    }
}

static int osd_hw_sentinels_match(const ZfOsdSurface *surf, uint32_t bx, uint32_t by,
                                  const uint8_t sent_px[4])
{
    const uint8_t *tl_fb, *br_fb, *tl_a, *br_a;
    osd_hw_corner_ptrs(surf, bx, by, &tl_fb, &br_fb, &tl_a, &br_a);
    if (surf->cacheable) {
        osd_dcache_civac_range(tl_fb, 4u);
        osd_dcache_civac_range(br_fb, 4u);
        if (tl_a && br_a) {
            osd_dcache_civac_range(tl_a, 1u);
            osd_dcache_civac_range(br_a, 1u);
        }
    }
    if (tl_fb[0] != sent_px[0] || tl_fb[1] != sent_px[1] ||
        tl_fb[2] != sent_px[2] || tl_fb[3] != sent_px[3] ||
        br_fb[0] != sent_px[0] || br_fb[1] != sent_px[1] ||
        br_fb[2] != sent_px[2] || br_fb[3] != sent_px[3]) {
        return 0;
    }
    if (tl_a && br_a && (tl_a[0] != 0xffu || br_a[0] != 0xffu)) {
        return 0;
    }
    return 1;
}

static void __attribute__((noinline)) osd_hw_fill_rect(const ZfOsdSurface *surf,
                                                       uint32_t x0, uint32_t y0,
                                                       uint32_t w, uint32_t h,
                                                       const HudColor *c)
{
    uint32_t x, y;
    if (surf->fmt == ZF_OSD_FMT_RGBA8888) {
        uint32_t px = (uint32_t)c->r | ((uint32_t)c->g << 8) |
                      ((uint32_t)c->b << 16) | ((uint32_t)c->a << 24);
        uint64_t px2 = ((uint64_t)px << 32) | (uint64_t)px;
        for (y = y0; y < y0 + h; ++y) {
            uint8_t *row = surf->fb + (size_t)y * surf->stride + (size_t)x0 * 4u;
            uint32_t rem = w;
            if (((uintptr_t)row & 7u) != 0u && rem > 0u) {
                *(uint32_t *)(void *)row = px;
                row += 4u;
                rem--;
            }
            {
                uint64_t *r64 = (uint64_t *)(void *)row;
                uint32_t pairs = rem >> 1;
                for (x = 0u; x < pairs; ++x) r64[x] = px2;
                if (rem & 1u) {
                    *(uint32_t *)(void *)(r64 + pairs) = px;
                }
            }
        }
    } else {
        uint32_t ex0 = x0 & ~1u;
        uint32_t ew  = (w + (x0 - ex0) + 1u) & ~1u;
        uint32_t mac = (uint32_t)c->y | ((uint32_t)c->y << 8) |
                       ((uint32_t)c->cb << 16) | ((uint32_t)c->cr << 24);
        uint64_t mac2 = ((uint64_t)mac << 32) | (uint64_t)mac;
        uint8_t aval = (surf->fmt == ZF_OSD_FMT_YUV_A8) ? c->a : c->a4;
        uint64_t a64 = (uint64_t)aval * 0x0101010101010101ull;
        for (y = y0; y < y0 + h; ++y) {
            uint8_t *row = surf->fb + (size_t)y * surf->stride + (size_t)ex0 * 2u;
            uint32_t rem = ew;
            if (((uintptr_t)row & 7u) != 0u && rem >= 2u) {
                *(uint32_t *)(void *)row = mac;
                row += 4u;
                rem -= 2u;
            }
            {
                uint64_t *r64 = (uint64_t *)(void *)row;
                uint32_t quads = rem >> 2;
                for (x = 0u; x < quads; ++x) r64[x] = mac2;
                if ((rem & 2u) != 0u) {
                    *(uint32_t *)(void *)(r64 + quads) = mac;
                }
            }
            {
                uint32_t ab = (surf->fmt == ZF_OSD_FMT_YUV_A8) ? ew : (ew >> 1);
                uint8_t *ar = surf->alpha + (size_t)y * surf->astride +
                              ((surf->fmt == ZF_OSD_FMT_YUV_A8) ? (size_t)ex0 : (size_t)(ex0 >> 1));
                while (ab > 0u && (((uintptr_t)ar & 7u) != 0u)) {
                    *ar++ = aval;
                    ab--;
                }
                {
                    uint64_t *a64p = (uint64_t *)(void *)ar;
                    uint32_t aq = ab >> 3;
                    for (x = 0u; x < aq; ++x) a64p[x] = a64;
                    ar = (uint8_t *)(void *)(a64p + aq);
                    ab &= 7u;
                    while (ab > 0u) {
                        *ar++ = aval;
                        ab--;
                    }
                }
            }
        }
    }
}

static void osd_hw_draw_glyph_2x(const ZfOsdSurface *surf, uint32_t px, uint32_t py,
                                 char ch, const HudColor *c)
{
    uint32_t ci = (uint8_t)ch;
    uint32_t col, row;
    const uint8_t *cols;
    if (ci >= 'a' && ci <= 'z') {
        ci -= ('a' - 'A');
    }
    if (ci < 0x20u || ci > 0x5fu) {
        ci = 0x20u;
    }
    cols = k_font5x7[ci - 0x20u];
    for (col = 0u; col < 5u; ++col) {
        uint8_t bits = cols[col];
        uint32_t gx = px + col * 2u;
        for (row = 0u; row < 7u; ++row) {
            if (bits & (1u << row)) {
                uint32_t gy = py + row * 2u;
                if (surf->fmt == ZF_OSD_FMT_RGBA8888) {
                    uint8_t *r0 = surf->fb + (size_t)gy * surf->stride + (size_t)gx * 4u;
                    uint8_t *r1 = r0 + surf->stride;
                    r0[0] = c->r; r0[1] = c->g; r0[2] = c->b; r0[3] = c->a;
                    r0[4] = c->r; r0[5] = c->g; r0[6] = c->b; r0[7] = c->a;
                    r1[0] = c->r; r1[1] = c->g; r1[2] = c->b; r1[3] = c->a;
                    r1[4] = c->r; r1[5] = c->g; r1[6] = c->b; r1[7] = c->a;
                } else {
                    uint8_t *r0 = surf->fb + (size_t)gy * surf->stride + (size_t)gx * 2u;
                    uint8_t *r1 = r0 + surf->stride;
                    r0[0] = c->y; r0[1] = c->y; r0[2] = c->cb; r0[3] = c->cr;
                    r1[0] = c->y; r1[1] = c->y; r1[2] = c->cb; r1[3] = c->cr;
                    if (surf->fmt == ZF_OSD_FMT_YUV_A8) {
                        uint8_t *a0 = surf->alpha + (size_t)gy * surf->astride + (size_t)gx;
                        uint8_t *a1 = a0 + surf->astride;
                        a0[0] = c->a; a0[1] = c->a;
                        a1[0] = c->a; a1[1] = c->a;
                    } else {
                        uint8_t *a0 = surf->alpha + (size_t)gy * surf->astride + (size_t)(gx >> 1);
                        uint8_t *a1 = a0 + surf->astride;
                        a0[0] = c->a4;
                        a1[0] = c->a4;
                    }
                }
            }
        }
    }
}

static void osd_hw_draw_text_2x(const ZfOsdSurface *surf, uint32_t x, uint32_t y,
                                const char *s, const HudColor *c)
{
    while (*s) {
        osd_hw_draw_glyph_2x(surf, x, y, *s++, c);
        x += 12u; /* 10px glyph + 2px spacing (always even-aligned) */
    }
}

static void osd_hw_render_banner(const ZfOsdSurface *surf, uint32_t bx, uint32_t by,
                                 const char left_txt[32], const char right_txt[12],
                                 uint32_t rlen, uint32_t pct, const HudColor *acc)
{
    static const HudColor k_backdrop = {  24u,  24u,  26u, 216u,  24u, 128u, 128u, 0xddu };
    static const HudColor k_track    = {  68u,  68u,  70u, 235u,  68u, 128u, 128u, 0xeeu };
    static const HudColor k_white    = { 248u, 248u, 248u, 255u, 248u, 128u, 128u, 0xffu };
    static const uint16_t k_bdr[4][4] = {
        { 0u, 0u, HUD_BW, 2u }, { 0u, HUD_BH - 2u, HUD_BW, 2u },
        { 0u, 0u, 2u, HUD_BH }, { HUD_BW - 2u, 0u, 2u, HUD_BH }
    };
    const uint32_t bar_x = bx + 16u;
    const uint32_t bar_y = by + 36u;
    const uint32_t bar_w = HUD_BW - 32u; /* 428 px */
    const uint32_t bar_h = 10u;
    uint32_t fill_w = ((bar_w * pct) / 100u) & ~1u;
    uint32_t i, q;

    /* 1. Hardware alpha dark glass backdrop */
    osd_hw_fill_rect(surf, bx, by, HUD_BW, HUD_BH, &k_backdrop);

    /* 2. Crisp 2px accent border */
    for (i = 0u; i < 4u; ++i) {
        osd_hw_fill_rect(surf, bx + k_bdr[i][0], by + k_bdr[i][1],
                         k_bdr[i][2], k_bdr[i][3], acc);
    }

    /* 3. Text row: left white label + right-aligned accent percentage/state */
    osd_hw_draw_text_2x(surf, bx + 16u, by + 12u, left_txt, &k_white);
    if (rlen > 0u) {
        uint32_t rx = (bx + HUD_BW - 16u - rlen * 12u) & ~1u;
        osd_hw_draw_text_2x(surf, rx, by + 12u, right_txt, acc);
    }

    /* 4. Graphical 0%..100% strength meter bar + 2px aligned 25/50/75% divider ticks */
    osd_hw_fill_rect(surf, bar_x, bar_y, bar_w, bar_h, &k_track);
    if (fill_w >= 2u) {
        osd_hw_fill_rect(surf, bar_x, bar_y, fill_w, bar_h, acc);
    }
    for (q = 1u; q <= 3u; ++q) {
        uint32_t tx = (bar_x + (bar_w * q) / 4u) & ~1u;
        osd_hw_fill_rect(surf, tx, bar_y, 2u, bar_h, &k_backdrop);
    }
}

static int osd_hw_slot_valid_now(const ZfOsdSurface *surf, uint32_t bx, uint32_t by)
{
    size_t fb_bytes;
    if (!surf->fb || surf->h < by + HUD_BH || surf->w < bx + HUD_BW) {
        return 0;
    }
    fb_bytes = (size_t)HUD_BH * surf->stride;
    if (!osd_range_mapped_nondev(surf->fb + (size_t)by * surf->stride, fb_bytes)) {
        return 0;
    }
    if (surf->fmt != ZF_OSD_FMT_RGBA8888) {
        size_t a_bytes = (size_t)HUD_BH * surf->astride;
        if (!surf->alpha ||
            !osd_range_mapped_nondev(surf->alpha + (size_t)by * surf->astride, a_bytes)) {
            return 0;
        }
    }
    return 1;
}

void zf_lut_osd_hw_hide(void)
{
    ZfOsdHwCtx *ctx = &g_osd_hw_ctx;
    uint32_t k;
    if (!ctx->active) {
        return;
    }
    for (k = 0u; k < ctx->pool_count; ++k) {
        ZfOsdPoolSlot *slot = &ctx->slots[k];
        if (slot->valid && ctx->bg_valid &&
            osd_hw_slot_valid_now(&slot->surf, ctx->bx, ctx->by) &&
            osd_hw_sentinels_match(&slot->surf, ctx->bx, ctx->by, slot->sent_px)) {
            if (slot->surf.cacheable) {
                osd_hw_rect_civac(&slot->surf, ctx->bx, ctx->by);
            }
            osd_hw_restore_bg(&slot->surf, ctx->bx, ctx->by);
            if (slot->surf.cacheable) {
                osd_hw_rect_civac(&slot->surf, ctx->bx, ctx->by);
            } else {
                __asm__ volatile("dsb sy" ::: "memory");
            }
        }
        slot->valid = 0u;
    }
    ctx->pool_count = 0u;
    ctx->active = 0u;
    ctx->bg_valid = 0u;
}

static void osd_hw_set_slot_meta(ZfOsdPoolSlot *slot, const ZfOsdSurface *surf,
                                 const ZfPluginState *st, uint32_t ab_u,
                                 const HudColor *acc)
{
    slot->surf = *surf;
    slot->valid = 1u;
    slot->sent_slot = st->active_slot;
    slot->sent_pct = st->strength_pct;
    slot->sent_ab = ab_u;
    if (surf->fmt == ZF_OSD_FMT_RGBA8888) {
        slot->sent_px[0] = acc->r; slot->sent_px[1] = acc->g;
        slot->sent_px[2] = acc->b; slot->sent_px[3] = 0xffu;
    } else {
        slot->sent_px[0] = acc->y;  slot->sent_px[1] = acc->y;
        slot->sent_px[2] = acc->cb; slot->sent_px[3] = acc->cr;
    }
}

int zf_lut_osd_hw_update(const ZfPluginState *st, const ZfOsdSurface *surf,
                         int ab_original, ZfOsdUpdateStats *out_stats)
{
    ZfOsdHwCtx *ctx = &g_osd_hw_ctx;
    char left_txt[32], right_txt[12];
    HudColor acc;
    uint32_t bx, by, pct = 0u, rlen = 0u, ab_u = ab_original ? 1u : 0u;
    uint32_t idx = HUD_POOL_MAX, k;
    uint32_t flipped = 0u, sent_missed = 0u;
    int redrawn = 0, labels_ready = 0, sent_ok = 0, same_content = 0;
    ZfOsdPoolSlot *slot;

    if (out_stats) {
        out_stats->redrawn = 0u;
        out_stats->flipped = 0u;
        out_stats->sent_missed = 0u;
        out_stats->pool_count = ctx->pool_count;
    }
    if (!st || !surf || !surf->fb || surf->w < HUD_BW + 32u || surf->h < 220u) {
        return 0;
    }
    if (surf->fmt != ZF_OSD_FMT_RGBA8888 && !surf->alpha) {
        return 0;
    }

    bx = (((surf->w - HUD_BW) >> 1) + 32u) & ~63u;
    if (bx + HUD_BW > surf->w) {
        bx = (surf->w - HUD_BW) & ~63u;
    }
    by = ((surf->h * 19u) / 100u) & ~1u;
    if (by + HUD_BH > surf->h) {
        by = (surf->h - HUD_BH) & ~1u;
    }

    /* Geometry/format change: cleanly restore old-geometry buffers and reset pool. */
    if (ctx->active &&
        (ctx->w != surf->w || ctx->h != surf->h || ctx->fmt != surf->fmt ||
         ctx->bx != bx || ctx->by != by)) {
        zf_lut_osd_hw_hide();
    }

    /* Lookup matching buffer in pool (DO NOT hide on double-buffer flip!). */
    for (k = 0u; k < ctx->pool_count; ++k) {
        if (ctx->slots[k].valid &&
            ctx->slots[k].surf.fb == surf->fb &&
            ctx->slots[k].surf.alpha == surf->alpha &&
            ctx->slots[k].surf.stride == surf->stride &&
            ctx->slots[k].surf.astride == surf->astride) {
            idx = k;
            break;
        }
    }

    if (idx == HUD_POOL_MAX) {
        if (ctx->pool_count < HUD_POOL_MAX) {
            idx = ctx->pool_count++;
        } else {
            idx = (ctx->last_idx + 1u) % HUD_POOL_MAX;
            slot = &ctx->slots[idx];
            if (slot->valid && ctx->bg_valid &&
                osd_hw_slot_valid_now(&slot->surf, bx, by) &&
                osd_hw_sentinels_match(&slot->surf, bx, by, slot->sent_px)) {
                if (slot->surf.cacheable) {
                    osd_hw_rect_civac(&slot->surf, bx, by);
                }
                osd_hw_restore_bg(&slot->surf, bx, by);
                if (slot->surf.cacheable) {
                    osd_hw_rect_civac(&slot->surf, bx, by);
                } else {
                    __asm__ volatile("dsb sy" ::: "memory");
                }
            }
        }
        ctx->slots[idx].valid = 0u;
    }

    flipped = (ctx->active && idx != ctx->last_idx) ? 1u : 0u;
    slot = &ctx->slots[idx];

    if (slot->valid) {
        sent_ok = osd_hw_sentinels_match(&slot->surf, bx, by, slot->sent_px);
        same_content = (slot->sent_slot == st->active_slot &&
                        slot->sent_pct == st->strength_pct &&
                        slot->sent_ab == ab_u) ? 1 : 0;
        if (!sent_ok && !flipped) {
            sent_missed = 1u;
        }
    }

    if (!sent_ok || !same_content) {
        rlen = format_hud_labels(st, ab_original, left_txt, right_txt, &pct, &acc);
        labels_ready = 1;

        if (surf->cacheable && (!ctx->bg_valid || !sent_ok)) {
            osd_hw_rect_civac(surf, bx, by);
        }
        if (!ctx->bg_valid || !sent_ok) {
            osd_hw_save_bg(surf, bx, by);
            ctx->bg_valid = 1u;
        }

        osd_hw_render_banner(surf, bx, by, left_txt, right_txt, rlen, pct, &acc);

        if (surf->cacheable) {
            osd_hw_rect_civac(surf, bx, by);
        } else {
            __asm__ volatile("dsb sy" ::: "memory");
        }
        osd_hw_set_slot_meta(slot, surf, st, ab_u, &acc);
        redrawn = 1;
    }

    /* Proactive twin-buffer sync: keep all other pooled buffers identical so flips never blink. */
    for (k = 0u; k < ctx->pool_count; ++k) {
        ZfOsdPoolSlot *o = &ctx->slots[k];
        int o_sent, o_same;
        if (k == idx || !o->valid) {
            continue;
        }
        if (!osd_hw_slot_valid_now(&o->surf, bx, by)) {
            continue;
        }
        o_sent = osd_hw_sentinels_match(&o->surf, bx, by, o->sent_px);
        o_same = (o->sent_slot == st->active_slot &&
                  o->sent_pct == st->strength_pct &&
                  o->sent_ab == ab_u) ? 1 : 0;
        if (!o_sent || !o_same) {
            if (!labels_ready) {
                rlen = format_hud_labels(st, ab_original, left_txt, right_txt, &pct, &acc);
                labels_ready = 1;
            }
            osd_hw_render_banner(&o->surf, bx, by, left_txt, right_txt, rlen, pct, &acc);
            if (o->surf.cacheable) {
                osd_hw_rect_civac(&o->surf, bx, by);
            } else {
                __asm__ volatile("dsb sy" ::: "memory");
            }
            osd_hw_set_slot_meta(o, &o->surf, st, ab_u, &acc);
        }
    }

    ctx->active = 1u;
    ctx->last_idx = idx;
    ctx->bx = bx;
    ctx->by = by;
    ctx->w = surf->w;
    ctx->h = surf->h;
    ctx->fmt = surf->fmt;

    if (out_stats) {
        out_stats->redrawn = (uint32_t)redrawn;
        out_stats->flipped = flipped;
        out_stats->sent_missed = sent_missed;
        out_stats->pool_count = ctx->pool_count;
    }
    return redrawn;
}

/* ---------------- Legacy NV12 LiveView Fallback Renderer ---------------- */

typedef struct {
    uint8_t *y;
    uint8_t *uv;
    uint32_t ys;
    uint32_t cs;
} OsdFb;

static void __attribute__((noinline)) fill_rect_nv12(const OsdFb *fb, uint32_t x0, uint32_t y0,
                                                     uint32_t w, uint32_t h, uint32_t ycbcr)
{
    uint8_t yv  = (uint8_t)(ycbcr >> 16);
    uint8_t cbv = (uint8_t)(ycbcr >> 8);
    uint8_t crv = (uint8_t)ycbcr;
    uint32_t x, y;
    for (y = y0; y < y0 + h; ++y) {
        uint8_t *yr = fb->y + (size_t)y * fb->ys;
        for (x = x0; x < x0 + w; ++x) {
            yr[x] = yv;
        }
    }
    for (y = (y0 & ~1u); y < y0 + h; y += 2u) {
        uint8_t *cr = fb->uv + (size_t)(y >> 1) * fb->cs;
        for (x = (x0 & ~1u); x < x0 + w; x += 2u) {
            cr[x]      = cbv;
            cr[x + 1u] = crv;
        }
    }
}

static void draw_glyph_2x(uint8_t *y_dst, uint32_t ys, uint32_t px, uint32_t py, char ch, uint8_t yv)
{
    uint32_t c = (uint8_t)ch;
    uint32_t col, row;
    if (c >= 'a' && c <= 'z') {
        c -= ('a' - 'A');
    }
    if (c < 0x20u || c > 0x5fu) {
        c = 0x20u;
    }
    const uint8_t *cols = k_font5x7[c - 0x20u];
    for (col = 0u; col < 5u; ++col) {
        uint8_t bits = cols[col];
        for (row = 0u; row < 7u; ++row) {
            if (bits & (1u << row)) {
                uint8_t *r0 = y_dst + (size_t)(py + row * 2u) * ys + px + col * 2u;
                uint8_t *r1 = r0 + ys;
                r0[0] = yv; r0[1] = yv;
                r1[0] = yv; r1[1] = yv;
            }
        }
    }
}

static void draw_text_2x(uint8_t *y_dst, uint32_t ys, uint32_t x, uint32_t y, const char *s, uint8_t yv)
{
    while (*s) {
        draw_glyph_2x(y_dst, ys, x, y, *s++, yv);
        x += 12u; /* 10px glyph + 2px spacing */
    }
}

void zf_lut_osd_draw(const ZfPluginState *st, uint8_t *y_dst, uint8_t *uv_dst,
                     uint32_t vw, uint32_t vh, uint32_t ys, uint32_t cs,
                     int ab_original)
{
    uint32_t bx, by, x, y;
    uint32_t pct = 0u;
    char left_txt[32];
    char right_txt[12];
    HudColor acc;
    uint32_t acc_col, rlen;

    if (!st || !y_dst || !uv_dst || vw < HUD_BW + 32u || vh < 220u) {
        return;
    }

    bx = ((vw - HUD_BW) >> 1) & ~1u;
    by = 132u;
    rlen = format_hud_labels(st, ab_original, left_txt, right_txt, &pct, &acc);
    acc_col = ((uint32_t)acc.y << 16) | ((uint32_t)acc.cb << 8) | (uint32_t)acc.cr;

    {
        OsdFb fb = { y_dst, uv_dst, ys, cs };
        fill_rect_nv12(&fb, bx, by, HUD_BW, HUD_BH, (28u << 16) | (128u << 8) | 128u);

        {
            static const uint16_t k_bdr[4][4] = {
                { 0u, 0u, HUD_BW, 2u }, { 0u, HUD_BH - 2u, HUD_BW, 2u },
                { 0u, 0u, 2u, HUD_BH }, { HUD_BW - 2u, 0u, 2u, HUD_BH }
            };
            for (uint32_t i = 0u; i < 4u; ++i) {
                fill_rect_nv12(&fb, bx + k_bdr[i][0], by + k_bdr[i][1],
                               k_bdr[i][2], k_bdr[i][3], acc_col);
            }
        }

        draw_text_2x(y_dst, ys, bx + 16u, by + 12u, left_txt, 248u);
        if (rlen > 0u) {
            uint32_t rx = bx + HUD_BW - 16u - rlen * 12u;
            draw_text_2x(y_dst, ys, rx, by + 12u, right_txt, acc.y);
            for (y = (by + 12u) & ~1u; y < by + 28u; y += 2u) {
                uint8_t *cr = uv_dst + (size_t)(y >> 1) * cs;
                for (x = rx & ~1u; x < bx + HUD_BW - 14u; x += 2u) {
                    cr[x]      = acc.cb;
                    cr[x + 1u] = acc.cr;
                }
            }
        }

        {
            const uint32_t bar_x = bx + 16u;
            const uint32_t bar_y = by + 36u;
            const uint32_t bar_w = HUD_BW - 32u;
            const uint32_t bar_h = 10u;
            uint32_t fill_w = ((bar_w * pct) / 100u) & ~1u;
            fill_rect_nv12(&fb, bar_x, bar_y, bar_w, bar_h, (68u << 16) | (128u << 8) | 128u);
            if (fill_w >= 2u) {
                fill_rect_nv12(&fb, bar_x, bar_y, fill_w, bar_h, acc_col);
            }
            for (uint32_t q = 1u; q <= 3u; ++q) {
                uint32_t tx = bar_x + (bar_w * q) / 4u;
                for (y = bar_y; y < bar_y + bar_h; ++y) {
                    y_dst[(size_t)y * ys + tx] = 28u;
                }
            }
        }
    }
}
