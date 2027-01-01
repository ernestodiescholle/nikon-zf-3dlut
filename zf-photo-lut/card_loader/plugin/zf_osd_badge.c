/* SPDX-License-Identifier: GPL-3.0-only */
/* Z52 Style-2 Left-Column LiveView OSD Badge Engine (Nikon Zf C3.01).
 * Draws a collision-safe 68x30 'MIST' / 'GRN' / 'M+G' badge at (8, 132) over DISP1/DISP0 Slot 0.
 * Pure-RO (.data = 0, .bss = 0); never stalls LV display task. */
#include "zf_osd_badge.h"
#include "zf_plugin_state.h"
#include <stddef.h>

static inline void badge_dcache_civac_nodsb(const void *addr, uint32_t len)
{
    uintptr_t p = ((uintptr_t)addr) & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
}

static inline void badge_dcache_clean_rect(const ZfOsdBadgeSurface *s,
                                           uint32_t x0, uint32_t y0, uint32_t w, uint32_t h)
{
    uint32_t cx_byte = (x0 & ~1u) * 2u;
    uint32_t cw_byte = ((w + (x0 & 1u) + 1u) & ~1u) * 2u;
    uint32_t y;
    for (y = y0; y < y0 + h; ++y) {
        uintptr_t cs = ((uintptr_t)(s->color + (uint64_t)y * s->stride + cx_byte)) & ~(uintptr_t)63u;
        uintptr_t ce = (uintptr_t)(s->color + (uint64_t)y * s->stride + cx_byte + cw_byte);
        uintptr_t as = ((uintptr_t)(s->alpha + (uint64_t)y * s->astride + x0)) & ~(uintptr_t)63u;
        uintptr_t ae = (uintptr_t)(s->alpha + (uint64_t)y * s->astride + x0 + w);
        uintptr_t p;
        for (p = cs; p < ce; p += 64u) __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        for (p = as; p < ae; p += 64u) __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static int badge_validate_surface(uint64_t cbus, uint64_t abus,
                                  uint32_t stride, uint32_t astride, uint32_t surf_h,
                                  uint32_t min_w, uint32_t min_h, uint32_t need_full_h,
                                  ZfOsdBadgeSurface *out)
{
    uint32_t max_h = ZF_OSD_BADGE_MAX_Y + ZF_OSD_BADGE_DEFAULT_H + 2u;
    uint32_t map_h;
    uint64_t clen, alen;

    if ((cbus >> 34) == 3ull) cbus -= 0x400000000ull;
    if ((abus >> 34) == 3ull) abus -= 0x400000000ull;
    if (stride < min_w * 2u || stride > 4096u || (stride & 3u) != 0u) return 0;
    if (astride < min_w || astride > 2048u) return 0;
    if (surf_h < min_h || surf_h > 2048u) return 0;

    map_h = (need_full_h || surf_h < max_h) ? surf_h : max_h;
    clen = (uint64_t)stride * (uint64_t)map_h;
    alen = (uint64_t)astride * (uint64_t)map_h;
    if (cbus < ZF_DRAM_BASE || cbus + clen > ZF_DRAM_LIMIT || cbus + clen < cbus) return 0;
    if (abus < ZF_DRAM_BASE || abus + alen > ZF_DRAM_LIMIT || abus + alen < abus) return 0;
    if (cbus + clen > abus && abus + alen > cbus) return 0;
    if (!zf_mem_to_pa(cbus, clen) || !zf_mem_to_pa(abus, alen)) return 0;

    out->color   = (volatile uint8_t *)(uintptr_t)cbus;
    out->alpha   = (volatile uint8_t *)(uintptr_t)abus;
    out->stride  = stride;
    out->astride = astride;
    out->surf_h  = surf_h;
    return 1;
}

static int badge_acquire_unit(uint64_t disp_base, ZfOsdBadgeSurface *out,
                              uint32_t min_w, uint32_t min_h, uint32_t need_full_h)
{
    uint32_t stride, astride, surf_h;
    uint64_t cbus, abus;
    if ((*(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_CONTROL) & 3u) != 3u) return 0;
    if ((*(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_FORMAT)  & 7u) != 6u) return 0;
    if ((*(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_ROIEN)   & 1u) == 0u) return 0;
    stride  = *(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_STRIDE)  & 0xffffu;
    astride = *(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_ASTRIDE) & 0xffffu;

    cbus = (uint64_t)*(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_ADDR0_LO) |
           ((uint64_t)(*(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_ADDR0_HI) & 0xfu) << 32);
    abus = (uint64_t)*(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_ALPHA_LO) |
           ((uint64_t)(*(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_ALPHA_HI) & 0xfu) << 32);

    surf_h = (disp_base == ZF_DISP1_BASE) ? 682u : 960u;
    if (need_full_h) {
        /* Do not combine different scanout generations or assume a full
         * display behind a smaller contiguous YUV plane. */
        if ((abus > cbus && abus - cbus < (uint64_t)stride * surf_h) ||
            *(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_ADDR0_LO) != (uint32_t)cbus ||
            *(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_ALPHA_LO) != (uint32_t)abus)
            return 0;
    }
    if (surf_h < min_h) return 0;
    return badge_validate_surface(cbus, abus, stride, astride, surf_h, min_w, min_h, need_full_h, out);
}

static inline void put_px(const ZfOsdBadgeSurface *s, uint32_t x, uint32_t y, ZfYuva c)
{
    volatile uint8_t *pair = s->color + (uint64_t)y * s->stride + (x & ~1u) * 2u;
    pair[x & 1u] = c.y;
    pair[2]      = c.u;
    pair[3]      = c.v;
    s->alpha[(uint64_t)y * s->astride + x] = c.a;
}

void zf_osd_badge_fill_box(const ZfOsdBadgeSurface *s,
                           uint32_t x0, uint32_t y0, uint32_t w, uint32_t h,
                           ZfYuva fill, ZfYuva border)
{
    uint32_t x, y;
    for (y = y0; y < y0 + h; ++y) {
        int is_by = (y < y0 + 2u || y >= y0 + h - 2u);
        for (x = x0; x < x0 + w; x += 2u) {
            int is_bx = (x < x0 + 2u || x + 1u >= x0 + w - 2u);
            ZfYuva c = (is_by || is_bx) ? border : fill;
            put_px(s, x, y, c);
            put_px(s, x + 1u, y, c);
        }
    }
    badge_dcache_clean_rect(s, x0, y0, w, h);
}

static inline void badge_dcache_clean_alpha_rect(const ZfOsdBadgeSurface *s,
                                                 uint32_t x0, uint32_t y0, uint32_t w, uint32_t h)
{
    uint32_t y;
    for (y = y0; y < y0 + h; ++y) {
        uintptr_t as = ((uintptr_t)(s->alpha + (uint64_t)y * s->astride + x0)) & ~(uintptr_t)63u;
        uintptr_t ae = (uintptr_t)(s->alpha + (uint64_t)y * s->astride + x0 + w);
        uintptr_t p;
        for (p = as; p < ae; p += 64u) __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void badge_clear_rect(const ZfOsdBadgeSurface *s,
                             uint32_t x0, uint32_t y0, uint32_t w, uint32_t h)
{
    uint32_t x, y;
    for (y = y0; y < y0 + h; ++y) {
        volatile uint8_t *arow = s->alpha + (uint64_t)y * s->astride;
        for (x = x0; x < x0 + w; ++x) arow[x] = 0u;
    }
    /* Clean ONLY s->alpha: never flush stale cached s->color lines (0x00000000 -> green YUV!) over GFX DMA! */
    badge_dcache_clean_alpha_rect(s, x0, y0, w, h);
}

/* Compact 5x7 LSB-first bitmap font: '0'..'9' (0..9), 'A'..'Z' (10..35),
 * ':', '+', '-', '/', '%', '<', '>', '.' (36..43). Total: 44 * 7 = 308 bytes .rodata! */
static const uint8_t k_font_5x7[44][7] = {
    {0x0e,0x11,0x19,0x15,0x13,0x11,0x0e}, /* 0 */
    {0x04,0x06,0x04,0x04,0x04,0x04,0x0e}, /* 1 */
    {0x0e,0x11,0x10,0x0c,0x02,0x01,0x1f}, /* 2 */
    {0x1f,0x08,0x04,0x0c,0x10,0x11,0x0e}, /* 3 */
    {0x08,0x0c,0x0a,0x09,0x1f,0x08,0x08}, /* 4 */
    {0x1f,0x01,0x0f,0x10,0x10,0x11,0x0e}, /* 5 */
    {0x0c,0x02,0x01,0x0f,0x11,0x11,0x0e}, /* 6 */
    {0x1f,0x10,0x08,0x04,0x02,0x02,0x02}, /* 7 */
    {0x0e,0x11,0x11,0x0e,0x11,0x11,0x0e}, /* 8 */
    {0x0e,0x11,0x11,0x1e,0x10,0x08,0x06}, /* 9 */
    {0x0e,0x11,0x11,0x1f,0x11,0x11,0x11}, /* A */
    {0x0f,0x11,0x11,0x0f,0x11,0x11,0x0f}, /* B */
    {0x0e,0x11,0x01,0x01,0x01,0x11,0x0e}, /* C */
    {0x0f,0x11,0x11,0x11,0x11,0x11,0x0f}, /* D */
    {0x1f,0x01,0x01,0x0f,0x01,0x01,0x1f}, /* E */
    {0x1f,0x01,0x01,0x0f,0x01,0x01,0x01}, /* F */
    {0x0e,0x11,0x01,0x1d,0x11,0x11,0x0e}, /* G */
    {0x11,0x11,0x11,0x1f,0x11,0x11,0x11}, /* H */
    {0x0e,0x04,0x04,0x04,0x04,0x04,0x0e}, /* I */
    {0x1c,0x08,0x08,0x08,0x08,0x09,0x06}, /* J */
    {0x11,0x09,0x05,0x03,0x05,0x09,0x11}, /* K */
    {0x01,0x01,0x01,0x01,0x01,0x01,0x1f}, /* L */
    {0x11,0x1b,0x15,0x15,0x11,0x11,0x11}, /* M */
    {0x11,0x13,0x15,0x19,0x11,0x11,0x11}, /* N */
    {0x0e,0x11,0x11,0x11,0x11,0x11,0x0e}, /* O */
    {0x0f,0x11,0x11,0x0f,0x01,0x01,0x01}, /* P */
    {0x0e,0x11,0x11,0x11,0x15,0x09,0x16}, /* Q */
    {0x0f,0x11,0x11,0x0f,0x05,0x09,0x11}, /* R */
    {0x1e,0x01,0x01,0x0e,0x10,0x10,0x0f}, /* S */
    {0x1f,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0e}, /* U */
    {0x11,0x11,0x11,0x11,0x11,0x0a,0x04}, /* V */
    {0x11,0x11,0x11,0x15,0x15,0x1b,0x11}, /* W */
    {0x11,0x11,0x0a,0x04,0x0a,0x11,0x11}, /* X */
    {0x11,0x11,0x0a,0x04,0x04,0x04,0x04}, /* Y */
    {0x1f,0x10,0x08,0x04,0x02,0x01,0x1f}, /* Z */
    {0x00,0x04,0x04,0x00,0x04,0x04,0x00}, /* : */
    {0x00,0x04,0x04,0x1f,0x04,0x04,0x00}, /* + */
    {0x00,0x00,0x00,0x1f,0x00,0x00,0x00}, /* - */
    {0x10,0x10,0x08,0x04,0x02,0x01,0x01}, /* / */
    {0x13,0x13,0x08,0x04,0x02,0x19,0x19}, /* % */
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, /* < */
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, /* > */
    {0x00,0x00,0x00,0x00,0x00,0x06,0x06}, /* . */
};

static const uint8_t *glyph_5x7(char c)
{
    static const uint8_t g_sp[7] = {0,0,0,0,0,0,0};
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    if (c >= '0' && c <= '9') return k_font_5x7[c - '0'];
    if (c >= 'A' && c <= 'Z') return k_font_5x7[10 + (c - 'A')];
    switch (c) {
    case ':': return k_font_5x7[36]; case '+': return k_font_5x7[37];
    case '-': return k_font_5x7[38]; case '/': return k_font_5x7[39];
    case '%': return k_font_5x7[40]; case '<': return k_font_5x7[41];
    case '>': return k_font_5x7[42]; case '.': return k_font_5x7[43];
    default:  return g_sp;
    }
}

static void badge_draw_text_2x_pitch(const ZfOsdBadgeSurface *s,
                                     uint32_t x0, uint32_t y0, const char *text,
                                     ZfYuva color, uint32_t pitch, int do_clean)
{
    uint32_t cx = x0;
    for (; *text; ++text) {
        const uint8_t *g = glyph_5x7(*text);
        uint32_t r, c;
        for (r = 0u; r < 7u; ++r) {
            uint8_t bits = g[r];
            for (c = 0u; c < 5u; ++c) {
                if ((bits >> c) & 1u) {
                    uint32_t px = cx + c * 2u;
                    uint32_t py = y0 + r * 2u;
                    put_px(s, px, py, color);
                    put_px(s, px + 1u, py, color);
                    put_px(s, px, py + 1u, color);
                    put_px(s, px + 1u, py + 1u, color);
                }
            }
        }
        cx += pitch;
    }
    if (do_clean && cx > x0) badge_dcache_clean_rect(s, x0, y0, cx - x0, 14u);
}

static void badge_draw_text_2x(const ZfOsdBadgeSurface *s,
                               uint32_t x0, uint32_t y0, const char *text, ZfYuva color)
{
    badge_draw_text_2x_pitch(s, x0, y0, text, color, 14u, 1);
}

static void hud_fill_box_fast(const ZfOsdBadgeSurface *s,
                              uint32_t x0, uint32_t y0, uint32_t w, uint32_t h,
                              ZfYuva fill, ZfYuva border)
{
    uint32_t fill_c   = (uint32_t)fill.y   | ((uint32_t)fill.y   << 8) | ((uint32_t)fill.u   << 16) | ((uint32_t)fill.v   << 24);
    uint32_t border_c = (uint32_t)border.y | ((uint32_t)border.y << 8) | ((uint32_t)border.u << 16) | ((uint32_t)border.v << 24);
    uint32_t fill_a   = (uint32_t)fill.a * 0x01010101u;
    uint32_t border_a = (uint32_t)border.a * 0x01010101u;
    uint32_t x, y, n_pairs = w >> 1;
    for (y = y0; y < y0 + h; ++y) {
        int is_by = (y < y0 + 2u || y >= y0 + h - 2u);
        volatile uint32_t *cp = (volatile uint32_t *)(s->color + (uint64_t)y * s->stride + x0 * 2u);
        volatile uint32_t *ap = (volatile uint32_t *)(s->alpha + (uint64_t)y * s->astride + x0);
        if (is_by) {
            for (x = 0u; x < n_pairs; ++x) cp[x] = border_c;
            for (x = 0u; x < (w >> 2); ++x) ap[x] = border_a;
        } else {
            cp[0] = border_c;
            for (x = 1u; x + 1u < n_pairs; ++x) cp[x] = fill_c;
            if (n_pairs > 1u) cp[n_pairs - 1u] = border_c;
            if ((w >> 2) >= 2u) {
                ap[0] = (fill_a & 0xffff0000u) | (border_a & 0x0000ffffu);
                for (x = 1u; x + 1u < (w >> 2); ++x) ap[x] = fill_a;
                ap[(w >> 2) - 1u] = (border_a & 0xffff0000u) | (fill_a & 0x0000ffffu);
            } else {
                for (x = 0u; x < w; ++x) s->alpha[(uint64_t)y * s->astride + x0 + x] = fill.a;
            }
        }
    }
}

/* Multi-slot left-column candidate Y positions (steps cleanly below [PC] LUT & factory icons) */
static const uint16_t k_badge_ys[ZF_OSD_BADGE_SLOT_COUNT] = {
    132u, 174u, 214u, 254u, 294u, 334u, 372u,
};

static void badge_record_plane_y(volatile ZfOsdBadgeState *state, uintptr_t plane, uint16_t y)
{
    if (!plane) return;
    if (state->planes[0] == plane) {
        state->plane_y[0] = y;
        return;
    }
    if (state->planes[1] == plane) {
        state->planes[1]  = state->planes[0];
        state->plane_y[1] = state->plane_y[0];
        state->planes[0]  = plane;
        state->plane_y[0] = y;
        return;
    }
    state->planes[2]  = state->planes[1];
    state->plane_y[2] = state->plane_y[1];
    state->planes[1]  = state->planes[0];
    state->plane_y[1] = state->plane_y[0];
    state->planes[0]  = plane;
    state->plane_y[0] = y;
}

static void badge_forget_plane_slot(volatile ZfOsdBadgeState *state, uint32_t pslot)
{
    uint32_t k;
    if (pslot >= 3u) return;
    for (k = pslot; k < 2u; ++k) {
        state->planes[k]  = state->planes[k + 1u];
        state->plane_y[k] = state->plane_y[k + 1u];
    }
    state->planes[2]  = (uintptr_t)0;
    state->plane_y[2] = 0u;
}

static void badge_draw_contents(const ZfOsdBadgeSurface *s, const ZfOsdBadgeDraw *draw,
                                uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint8_t tag)
{
    uint32_t row;
    ZfYuva fg = draw->fg;
    ZfYuva bg = draw->bg;

    for (row = y; row < y + h; ++row) {
        badge_dcache_civac_nodsb((const void *)(s->color + (uint64_t)row * s->stride + x * 2u), w * 2u);
    }
    __asm__ volatile("dsb sy" ::: "memory");

    fg.a = tag;
    bg.a = tag;
    zf_osd_badge_fill_box(s, x, y, w, h, bg, fg);
    if (draw->text && draw->text[0] != '\0') {
        uint32_t tx = x + (draw->text_x_off ? (uint32_t)draw->text_x_off : 8u);
        uint32_t ty = y + (draw->text_y_off ? (uint32_t)draw->text_y_off : 8u);
        badge_draw_text_2x(s, tx, ty, draw->text, fg);
    }
    if (draw->extra_draw) {
        draw->extra_draw(s, x, y, w, h, fg, bg);
    }
}

static inline int hud_active_or_tracked(volatile const ZfLiveHudOsdState *hs,
                                        const ZfLiveHudDraw *hd)
{
    if (hd && hd->visible) return 1;
    if (hs && (hs->planes[0] || hs->planes[1] || hs->planes[2])) return 1;
    return 0;
}

static void hud_record_plane(volatile ZfLiveHudOsdState *hs, uintptr_t plane,
                             uint32_t gen, uint16_t y, uint16_t w)
{
    uint32_t k;
    for (k = 0u; k < 3u; ++k) {
        if (hs->planes[k] == plane) {
            hs->plane_gen[k] = gen;
            hs->plane_y[k]   = y;
            hs->plane_w[k]   = w;
            return;
        }
    }
    hs->planes[2]    = hs->planes[1];    hs->plane_gen[2] = hs->plane_gen[1];
    hs->plane_y[2]   = hs->plane_y[1];   hs->plane_w[2]   = hs->plane_w[1];
    hs->planes[1]    = hs->planes[0];    hs->plane_gen[1] = hs->plane_gen[0];
    hs->plane_y[1]   = hs->plane_y[0];   hs->plane_w[1]   = hs->plane_w[0];
    hs->planes[0]    = plane;            hs->plane_gen[0] = gen;
    hs->plane_y[0]   = y;                hs->plane_w[0]   = w;
}

static void hud_forget_plane(volatile ZfLiveHudOsdState *hs, uint32_t pslot)
{
    uint32_t k;
    for (k = pslot; k < 2u; ++k) {
        hs->planes[k]    = hs->planes[k + 1u];
        hs->plane_gen[k] = hs->plane_gen[k + 1u];
        hs->plane_y[k]   = hs->plane_y[k + 1u];
        hs->plane_w[k]   = hs->plane_w[k + 1u];
    }
    hs->planes[2]    = (uintptr_t)0;
    hs->plane_gen[2] = 0u;
    hs->plane_y[2]   = 0u;
    hs->plane_w[2]   = 0u;
}

static void hud_paint_one(volatile ZfLiveHudOsdState *hs, const ZfOsdBadgeSurface *s,
                          const ZfLiveHudDraw *hd, uintptr_t plane)
{
    uint32_t pslot = 0u, row, col;
    uint32_t bar_w, bar_h = ZF_LIVE_HUD_BAR_H, bar_x, bar_y;
    uint32_t visible = (hd && hd->visible && hd->text && hd->text[0] != '\0') ? 1u : 0u;

    if (!hs || ((uintptr_t)s->color | (uintptr_t)s->alpha | s->stride | s->astride) & 3u) return;
    while (pslot < 3u && hs->planes[pslot] != plane) ++pslot;

    if (!visible) {
        if (pslot < 3u) {
            uint32_t oy = (uint32_t)hs->plane_y[pslot];
            uint32_t ow = (uint32_t)hs->plane_w[pslot];
            uint32_t ox = (ow <= s->astride) ? (((s->astride - ow) / 2u) & ~3u) : 0u;
            if (oy + bar_h <= s->surf_h && ox + ow <= s->astride && ow > 0u) {
                for (row = oy; row < oy + bar_h; ++row) {
                    badge_dcache_civac_nodsb((const void *)(s->alpha + (uint64_t)row * s->astride + ox), ow);
                }
                __asm__ volatile("dsb sy" ::: "memory");
                for (row = oy; row < oy + bar_h; ++row) {
                    volatile uint8_t *a = s->alpha + (uint64_t)row * s->astride + ox;
                    for (col = 0u; col < ow; ++col) {
                        if (a[col] == ZF_LIVE_HUD_ALPHA_TAG0 || a[col] == ZF_LIVE_HUD_ALPHA_TAG1) {
                            a[col] = 0u;
                        }
                    }
                }
                badge_dcache_clean_alpha_rect(s, ox, oy, ow, bar_h);
            }
            hud_forget_plane(hs, pslot);
        }
        return;
    }

    bar_w = (s->astride >= 452u) ? 420u : ((s->astride > 32u) ? ((s->astride - 32u) & ~3u) : 0u);
    bar_x = ((s->astride - bar_w) / 2u) & ~3u;
    bar_y = (s->surf_h >= 800u) ? (s->surf_h - 136u) : ((s->surf_h >= 140u) ? (s->surf_h - 110u) : 0u);
    if (bar_w < 120u || bar_x + bar_w > s->astride ||
        (bar_x + bar_w) * 2u > s->stride || bar_y + bar_h > s->surf_h) {
        return;
    }

    {
        uint8_t tag = (hd->gen & 1u) ? ZF_LIVE_HUD_ALPHA_TAG1 : ZF_LIVE_HUD_ALPHA_TAG0;
        if (pslot < 3u && hs->plane_gen[pslot] == hd->gen &&
            hs->plane_y[pslot] == (uint16_t)bar_y && hs->plane_w[pslot] == (uint16_t)bar_w) {
            volatile uint8_t *rt = s->alpha + (uint64_t)bar_y * s->astride + bar_x;
            volatile uint8_t *rm = s->alpha + (uint64_t)(bar_y + (bar_h >> 1)) * s->astride + bar_x;
            volatile uint8_t *rb = s->alpha + (uint64_t)(bar_y + bar_h - 1u) * s->astride + bar_x;
            /* A refreshed color buffer can retain the previous alpha tags.
             * Check the amber edge as well before skipping a redraw. */
            volatile uint8_t *edge = s->color + (uint64_t)bar_y * s->stride + 2u * bar_x;
            badge_dcache_civac_nodsb((const void *)edge, 1u);
            badge_dcache_civac_nodsb((const void *)rt, bar_w);
            badge_dcache_civac_nodsb((const void *)rm, bar_w);
            badge_dcache_civac_nodsb((const void *)rb, bar_w);
            __asm__ volatile("dsb sy" ::: "memory");
            if (edge[0] == 212u && rt[0] == tag && rt[bar_w - 1u] == tag &&
                rm[bar_w >> 2] == tag && rm[bar_w >> 1] == tag &&
                rm[bar_w - (bar_w >> 2)] == tag &&
                rb[0] == tag && rb[bar_w - 1u] == tag) {
                return;
            }
        }

        {
            ZfYuva fill   = {  22u, 128u, 128u, tag };
            ZfYuva border = { 212u,  42u, 146u, tag }; /* warm Nikon amber */
            ZfYuva fg     = { 242u, 128u, 128u, tag };
            uint32_t tlen = 0u, max_chars = (bar_w - 12u) / 12u;
            uint32_t tx, ty = bar_y + 8u;
            char clipped[36];
            if (max_chars > 35u) max_chars = 35u;
            while (hd->text[tlen] != '\0' && tlen < max_chars) {
                clipped[tlen] = hd->text[tlen];
                ++tlen;
            }
            clipped[tlen] = '\0';
            tx = bar_x + ((bar_w - tlen * 12u) >> 1);
            /* Drop stale CPU lines before partial writes to shared GFX rows. */
            for (row = bar_y; row < bar_y + bar_h; ++row) {
                badge_dcache_civac_nodsb((const void *)(s->alpha + (uint64_t)row * s->astride + bar_x), bar_w);
                badge_dcache_civac_nodsb((const void *)(s->color + (uint64_t)row * s->stride + 2u * bar_x), 2u * bar_w);
            }
            __asm__ volatile("dsb sy" ::: "memory");
            hud_fill_box_fast(s, bar_x, bar_y, bar_w, bar_h, fill, border);
            badge_draw_text_2x_pitch(s, tx, ty, clipped, fg, 12u, 0);
            badge_dcache_clean_rect(s, bar_x, bar_y, bar_w, bar_h);
        }
        hud_record_plane(hs, plane, hd->gen, (uint16_t)bar_y, (uint16_t)bar_w);
    }
}

static int badge_paint_surface_seen(volatile ZfOsdBadgeState *state,
                                    volatile ZfLiveHudOsdState *hud_st,
                                    ZfOsdBadgeSurface *s,
                                    const ZfOsdBadgeDraw *draw,
                                    const ZfLiveHudDraw *hud_draw,
                                    uintptr_t *seen, uint32_t *seen_cnt, uint32_t seen_cap)
{
    uint32_t tag_id = (draw && draw->tag_id <= ZF_OSD_BADGE_TAG_MAX) ? (uint32_t)draw->tag_id : 0u;
    uint32_t need_hud = (uint32_t)hud_active_or_tracked(hud_st, hud_draw);
    uint32_t x = ZF_OSD_BADGE_DEFAULT_X;
    uint32_t w = ZF_OSD_BADGE_DEFAULT_W;
    uint32_t h = ZF_OSD_BADGE_DEFAULT_H;
    uint32_t max_end_y = ZF_OSD_BADGE_MAX_Y + h + 2u;
    uint32_t map_end_y;
    uintptr_t plane;
    uint32_t pslot = 0u, row, col, si, y = 0u;
    uint8_t tag;

    if (s->surf_h != 0u && s->surf_h < max_end_y) max_end_y = s->surf_h;
    if (max_end_y < ZF_OSD_BADGE_SLOT0_Y + h) return 0;
    map_end_y = (need_hud && s->surf_h != 0u) ? s->surf_h : max_end_y;

    s->alpha = (volatile uint8_t *)(uintptr_t)zf_mem_to_cacheable(
        (uint64_t)(uintptr_t)s->alpha, (uint64_t)s->astride * (uint64_t)map_end_y);
    s->color = (volatile uint8_t *)(uintptr_t)zf_mem_to_cacheable(
        (uint64_t)(uintptr_t)s->color, (uint64_t)s->stride * (uint64_t)map_end_y);
    if (!s->alpha || !s->color) return 0;

    plane = (uintptr_t)s->alpha;
    if (seen && seen_cnt) {
        for (si = 0u; si < *seen_cnt; ++si) {
            if (seen[si] == plane) return 1;
        }
        if (*seen_cnt < seen_cap) {
            seen[(*seen_cnt)++] = plane;
        }
    }
    if (need_hud) {
        hud_paint_one(hud_st, s, hud_draw, plane);
    }
    if (!draw) return need_hud ? 1 : 0;
    while (pslot < 3u && state->planes[pslot] != plane) ++pslot;
    if (tag_id == 0u && pslot == 3u) return need_hud ? 1 : 0;

    /* 1. If we previously painted this exact OSD plane, check its remembered Y slot first
     *    (plane_y[pslot] packs y in bits [11:0] and tag_id in bits [15:12]). */
    if (pslot < 3u) {
        uint16_t packed = state->plane_y[pslot];
        uint32_t old_y = (uint32_t)(packed & 0x0fffu);
        uint32_t old_tid = (uint32_t)((packed >> 12) & 0xfu);
        if (old_y >= ZF_OSD_BADGE_SLOT0_Y && old_y + h <= max_end_y) {
            uint8_t first = 0u;
            uint8_t old_tag = (old_tid != 0u) ? (uint8_t)(ZF_OSD_BADGE_ALPHA_BASE + old_tid) : 0u;
            int uniform = 1, has_old_tag = 0;
            /* V8.7.4: 5-point fast probe (3 rows dc civac instead of 30 rows x 68 B) for intact badge. */
            if (tag_id != 0u && old_tid == tag_id) {
                volatile uint8_t *r_top = s->alpha + (uint64_t)old_y * s->astride + x;
                volatile uint8_t *r_mid = s->alpha + (uint64_t)(old_y + (h >> 1)) * s->astride + x;
                volatile uint8_t *r_bot = s->alpha + (uint64_t)(old_y + h - 1u) * s->astride + x;
                uint8_t expect = (uint8_t)(ZF_OSD_BADGE_ALPHA_BASE + tag_id);
                badge_dcache_civac_nodsb((const void *)r_top, w);
                badge_dcache_civac_nodsb((const void *)r_mid, w);
                badge_dcache_civac_nodsb((const void *)r_bot, w);
                __asm__ volatile("dsb sy" ::: "memory");
                if (r_top[0] == expect && r_top[w - 1u] == expect &&
                    r_mid[w >> 1] == expect &&
                    r_bot[0] == expect && r_bot[w - 1u] == expect) {
                    return 1;
                }
            }
            for (row = old_y; row < old_y + h; ++row) {
                badge_dcache_civac_nodsb((const void *)(s->alpha + (uint64_t)row * s->astride + x), w);
            }
            __asm__ volatile("dsb sy" ::: "memory");
            for (row = old_y; row < old_y + h; ++row) {
                volatile uint8_t *a = s->alpha + (uint64_t)row * s->astride + x;
                if (row == old_y) first = a[0];
                for (col = 0u; col < w; ++col) {
                    uint8_t av = a[col];
                    if (av != first) uniform = 0;
                    if (old_tag != 0u && av == old_tag) has_old_tag = 1;
                }
            }
            if (uniform && first > ZF_OSD_BADGE_ALPHA_BASE &&
                first <= ZF_OSD_BADGE_ALPHA_BASE + ZF_OSD_BADGE_TAG_MAX) {
                if (tag_id == 0u) {
                    badge_clear_rect(s, x, old_y, w, h);
                    badge_forget_plane_slot(state, pslot);
                    return 1;
                }
                tag = (uint8_t)(ZF_OSD_BADGE_ALPHA_BASE + tag_id);
                if (first == tag) return 1; /* Already has exact badge: zero writes, zero flicker! */
                state->plane_y[pslot] = (uint16_t)((old_y & 0x0fffu) | ((tag_id & 0xfu) << 12));
                badge_draw_contents(s, draw, x, old_y, w, h, tag);
                return 1;
            }
            /* Partial ROI overwrite (e.g. Nikon redrew FLICKER over old_y): erase ONLY our own
             * leftover old_tag alpha bytes without touching Nikon's icon alpha or color plane! */
            if (!uniform && has_old_tag) {
                for (row = old_y; row < old_y + h; ++row) {
                    volatile uint8_t *a = s->alpha + (uint64_t)row * s->astride + x;
                    for (col = 0u; col < w; ++col) {
                        if (a[col] == old_tag) a[col] = 0u;
                    }
                }
                badge_dcache_clean_alpha_rect(s, x, old_y, w, h);
            }
        }
        if (tag_id == 0u) {
            badge_forget_plane_slot(state, pslot);
            return 1;
        }
    } else if (tag_id == 0u) {
        return 0;
    }

    /* 2. Fresh/cleared OSD buffer: invalidate candidate strip once & pick highest free Y slot */
    {
        uint32_t inv_y0 = (k_badge_ys[0] >= 2u) ? (k_badge_ys[0] - 2u) : 0u;
        for (row = inv_y0; row < max_end_y; ++row) {
            badge_dcache_civac_nodsb((const void *)(s->alpha + (uint64_t)row * s->astride + x), w);
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }

    for (si = 0u; si < ZF_OSD_BADGE_SLOT_COUNT; ++si) {
        uint32_t cy = (uint32_t)k_badge_ys[si];
        uint32_t r0, r1;
        int free_slot = 1;
        if (cy + h > max_end_y) break;
        r0 = (cy >= 2u) ? (cy - 2u) : cy;
        r1 = (cy + h + 2u <= max_end_y) ? (cy + h + 2u) : (cy + h);
        for (row = r0; row < r1 && free_slot; ++row) {
            volatile uint8_t *a = s->alpha + (uint64_t)row * s->astride + x;
            for (col = 0u; col < w; ++col) {
                if (a[col] != 0u) {
                    free_slot = 0;
                    break;
                }
            }
        }
        if (free_slot) {
            y = cy;
            break;
        }
    }
    if (y == 0u) {
        if (pslot < 3u) badge_forget_plane_slot(state, pslot);
        return 0;
    }

    tag = (uint8_t)(ZF_OSD_BADGE_ALPHA_BASE + tag_id);
    badge_record_plane_y(state, plane, (uint16_t)((y & 0x0fffu) | ((tag_id & 0xfu) << 12)));
    state->last_y = (uint16_t)y;
    badge_draw_contents(s, draw, x, y, w, h, tag);
    return 1;
}

/* Parse a full-layer osd_req (is_roi == 0 at +0x08, osd_fmt 0x14 LCD or 0x15 EVF) and paint Slot 0.
 * Returns 1 if a full-layer Slot 0 surface was found & processed, 0 for w1==3 ROI-only packets. */
static int badge_paint_osd_req(volatile ZfOsdBadgeState *state,
                               volatile ZfLiveHudOsdState *hud_st,
                               uint64_t osd_req, uint32_t unit,
                               const ZfOsdBadgeDraw *draw, const ZfLiveHudDraw *hud_draw,
                               uint32_t min_w, uint32_t min_h,
                               uintptr_t *seen, uint32_t *seen_cnt, uint32_t seen_cap)
{
    uint32_t osd_fmt, layer_cnt, i;
    uint64_t ch2_unit, disp_base;
    uint32_t need_hud = (uint32_t)hud_active_or_tracked(hud_st, hud_draw);

    if ((osd_req & 3ull) != 0ull || zf_mem_to_pa(osd_req, 0x2f0ull) == 0ull) return 0;
    osd_fmt = *(const volatile uint32_t *)(uintptr_t)(osd_req + 0x00u);
    if (osd_fmt != 0x14u && osd_fmt != 0x15u) return 0;

    /* Verified at 0x402dee80 & 0x429ad11c: osd_req[+8] != 0 marks a w1==3 ROI-only packet */
    if (*(const volatile uint8_t *)(uintptr_t)(osd_req + 0x08u) != 0u) return 0;

    layer_cnt = *(const volatile uint32_t *)(uintptr_t)(osd_req + 0x2e0u);
    if (layer_cnt == 0u || layer_cnt > 10u) return 0;

    disp_base = (unit == 0u) ? ZF_DISP1_BASE : ZF_DISP0_BASE;
    ch2_unit  = 0x0000000a02f84a88ull + (uint64_t)unit * 0x1e0ull;

    for (i = 0u; i < layer_cnt; ++i) {
        uint64_t entry = osd_req + (uint64_t)i * 0x48ull;
        uint32_t slot_id = *(const volatile uint32_t *)(uintptr_t)(entry + 0x10u);
        uint32_t w, h, aw, stride, astride;
        uint64_t cbus, abus;
        ZfOsdBadgeSurface s;

        if (slot_id != 0u) continue;
        if (*(const volatile uint8_t *)(uintptr_t)(entry + 0x14u) == 0u) continue;
        if (*(const volatile uint8_t *)(uintptr_t)(entry + 0x28u) != 0u) {
            w  = *(const volatile uint16_t *)(uintptr_t)(entry + 0x2au);
            h  = *(const volatile uint16_t *)(uintptr_t)(entry + 0x2cu);
            aw = *(const volatile uint16_t *)(uintptr_t)(entry + 0x2eu);
        } else {
            w  = *(const volatile uint16_t *)(uintptr_t)(ch2_unit + 794u);
            h  = *(const volatile uint16_t *)(uintptr_t)(ch2_unit + 796u);
            aw = *(const volatile uint16_t *)(uintptr_t)(ch2_unit + 798u);
        }
        stride  = w * 2u;
        astride = aw;
        if (stride == 0u || astride == 0u) {
            stride  = *(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_STRIDE)  & 0xffffu;
            astride = *(const volatile uint32_t *)(uintptr_t)(disp_base + ZF_DISP_R_ASTRIDE) & 0xffffu;
        }
        if (need_hud && !h) return 0;
        if (h == 0u) h = (unit == 0u) ? 682u : 960u;
        cbus = *(const volatile uint64_t *)(uintptr_t)(entry + 0x18u);
        abus = *(const volatile uint64_t *)(uintptr_t)(entry + 0x20u);
        if (!badge_validate_surface(cbus, abus, stride, astride, h, min_w, min_h, need_hud, &s)) return 0;
        return badge_paint_surface_seen(state, hud_st, &s, draw, hud_draw, seen, seen_cnt, seen_cap);
    }
    return 0;
}

/* Pre-stamp committed post-render Slot 0 surfaces in ZF_OSD_LAYER_TBL_VA (0x0A0305AA08,
 * 0x4034888c & 0x4034d158): scans BOTH disp_idx==1 (+0x0100) and disp_idx==2 (+0x0b28). */
static int badge_paint_committed_tbl(volatile ZfOsdBadgeState *state,
                                     volatile ZfLiveHudOsdState *hud_st,
                                     const ZfOsdBadgeDraw *draw, const ZfLiveHudDraw *hud_draw,
                                     uint32_t min_w, uint32_t min_h,
                                     uintptr_t *seen, uint32_t *seen_cnt, uint32_t seen_cap)
{
    static const uint64_t k_disp_offs[2] = { 0x0100ull, 0x0b28ull };
    uint32_t tidx, d, slot;
    uint32_t need_hud = (uint32_t)hud_active_or_tracked(hud_st, hud_draw);
    int painted = 0;

    for (tidx = 0u; tidx < 3u; ++tidx) {
        uint64_t tbl_base = 0x0000000a0305aa08ull + (uint64_t)tidx * 0x1938ull;
        uint32_t fmt_idx;
        if (zf_mem_to_pa(tbl_base, 0x0dc0ull) == 0ull) continue;
        fmt_idx = *(const volatile uint32_t *)(uintptr_t)(tbl_base + 0x40u);
        if (fmt_idx != 5u && fmt_idx != 7u) continue; /* 5 -> 0x14, 7 -> 0x15 (YUV422+A8) */

        for (d = 0u; d < 2u; ++d) {
            uint64_t off_base = tbl_base + k_disp_offs[d];
            for (slot = 0u; slot < 10u; ++slot) {
                uint64_t desc = off_base + (uint64_t)slot * 0x28ull;
                uint32_t slot_id = *(const volatile uint32_t *)(uintptr_t)(desc + 0x00u);
                uint8_t  enabled = *(const volatile uint8_t  *)(uintptr_t)(desc + 0x04u);
                uint32_t w, h;
                uint64_t cbus, abus;
                ZfOsdBadgeSurface s;

                if (slot_id != 0u || enabled == 0u) continue;
                cbus = *(const volatile uint64_t *)(uintptr_t)(desc + 0x08u);
                w    = *(const volatile uint16_t *)(uintptr_t)(desc + 0x10u);
                h    = *(const volatile uint16_t *)(uintptr_t)(desc + 0x12u);
                abus = cbus + (uint64_t)w * (uint64_t)h * 2ull;
                if (badge_validate_surface(cbus, abus, w * 2u, w, h, min_w, min_h, need_hud, &s)) {
                    painted |= badge_paint_surface_seen(state, hud_st, &s, draw, hud_draw, seen, seen_cnt, seen_cap);
                }
                break;
            }
        }
    }
    return painted;
}

/* Pre-stamp any VSync-queued (+0xC78, 0x402d67fc), async-queued (0x0A030537D8 double-indirected
 * entry arrays, 0x4033d080), or live pending/active async osd_req (0x0A02F8C060..0x0A02F8C080). */
static int badge_paint_pending_queues(volatile ZfOsdBadgeState *state,
                                      volatile ZfLiveHudOsdState *hud_st,
                                      const ZfOsdBadgeDraw *draw, const ZfLiveHudDraw *hud_draw,
                                      uint32_t min_w, uint32_t min_h,
                                      uintptr_t *seen, uint32_t *seen_cnt, uint32_t seen_cap)
{
    static const struct { uint64_t ptr_va; uint32_t unit; } k_async_slots[4] = {
        { 0x0000000a02f8c078ull, 0u }, /* pending async LCD */
        { 0x0000000a02f8c080ull, 1u }, /* pending async EVF */
        { 0x0000000a02f8c060ull, 0u }, /* active async LCD */
        { 0x0000000a02f8c068ull, 1u }, /* active async EVF */
    };
    uint32_t cmd, q, k, i;
    int painted = 0;

    for (cmd = 1u; cmd <= 2u; ++cmd) {
        uint64_t qbase = 0x0000000a02f84a88ull + (uint64_t)cmd * 0x4d0ull;
        if (zf_mem_to_pa(qbase + 0x0c70ull, 0x0300ull) != 0ull &&
            *(const volatile uint32_t *)(uintptr_t)(qbase + 0x0c70ull) == 1u &&
            *(const volatile uint32_t *)(uintptr_t)(qbase + 0x0c78ull) == cmd) {
            painted |= badge_paint_osd_req(state, hud_st, qbase + 0x0c80ull, cmd - 1u, draw, hud_draw, min_w, min_h,
                                           seen, seen_cnt, seen_cap);
        }
    }

    for (q = 0u; q < 2u; ++q) {
        uint64_t qslot = 0x0000000a030537d8ull + (uint64_t)q * 0x28ull;
        if (zf_mem_to_pa(qslot, 0x10ull) != 0ull) {
            uint32_t cnt = *(const volatile uint32_t *)(uintptr_t)(qslot + 0x00u);
            uint64_t arr = *(const volatile uint64_t *)(uintptr_t)(qslot + 0x08u);
            if (cnt > 5u) cnt = 5u;
            if (cnt > 0u && (arr & 7ull) == 0ull &&
                zf_mem_to_pa(arr, (uint64_t)cnt * 16ull) != 0ull) {
                for (k = 0u; k < cnt; ++k) {
                    uint64_t ent = arr + (uint64_t)k * 16ull;
                    uint32_t ptype = *(const volatile uint32_t *)(uintptr_t)(ent + 0x00u);
                    uint64_t osd_req = *(const volatile uint64_t *)(uintptr_t)(ent + 0x08u);
                    if ((ptype == 1u || ptype == 2u) &&
                        (osd_req & 7ull) == 0ull &&
                        osd_req >= 0x0000000a03050858ull &&
                        osd_req <= 0x0000000a03059000ull) {
                        painted |= badge_paint_osd_req(state, hud_st, osd_req, ptype - 1u, draw, hud_draw, min_w, min_h,
                                                       seen, seen_cnt, seen_cap);
                    }
                }
            }
        }
    }

    for (i = 0u; i < 4u; ++i) {
        uint64_t slot_va = k_async_slots[i].ptr_va;
        if (zf_mem_to_pa(slot_va, 8ull) != 0ull) {
            uint64_t osd_req = *(const volatile uint64_t *)(uintptr_t)slot_va;
            if ((osd_req & 7ull) == 0ull &&
                osd_req >= 0x0000000a03050858ull &&
                osd_req <= 0x0000000a03059000ull) {
                painted |= badge_paint_osd_req(state, hud_st, osd_req, k_async_slots[i].unit, draw, hud_draw, min_w, min_h,
                                               seen, seen_cnt, seen_cap);
            }
        }
    }
    return painted;
}

static int badge_paint_gfx_layer(volatile ZfOsdBadgeState *state,
                                 volatile ZfLiveHudOsdState *hud_st,
                                 uint32_t disp_idx, uint32_t layer_mask, uint32_t buf_idx,
                                 const ZfOsdBadgeDraw *draw, const ZfLiveHudDraw *hud_draw,
                                 uint32_t min_w, uint32_t min_h)
{
    uint32_t tidx;
    uint32_t need_hud = (uint32_t)hud_active_or_tracked(hud_st, hud_draw);
    uint64_t tbl_base, layer_desc, cbus, abus;
    uint32_t fmt_tbl, fmt_desc, w, h;
    ZfOsdBadgeSurface s;

    if (disp_idx != 1u || buf_idx != 0u || layer_mask == 0u || layer_mask >= 16u) {
        return 0;
    }
    tidx = (uint32_t)((const uint8_t *)(uintptr_t)0x00000000429ad820ull)[layer_mask];
    if (tidx >= 3u) return 0;

    tbl_base   = 0x0000000a0305aa08ull + (uint64_t)tidx * 0x1938ull;
    layer_desc = tbl_base + 0xb0ull; /* buf_idx == 0 in 0x4034888c(1, layer_mask, 0) */
    if (zf_mem_to_pa(tbl_base, 0x2c0ull) == 0ull) return 0;

    fmt_tbl  = *(const volatile uint32_t *)(uintptr_t)(tbl_base + 0x40u);
    fmt_desc = *(const volatile uint32_t *)(uintptr_t)(layer_desc + 0x3cu);
    if (fmt_tbl != 5u && fmt_tbl != 7u && fmt_desc != 5u && fmt_desc != 7u) return 0;

    w    = *(const volatile uint16_t *)(uintptr_t)(layer_desc + 0x08u);
    h    = *(const volatile uint16_t *)(uintptr_t)(layer_desc + 0x0au);
    cbus = *(const volatile uint64_t *)(uintptr_t)(layer_desc + 0x28u);
    abus = cbus + (uint64_t)w * (uint64_t)h * 2ull;
    if (!badge_validate_surface(cbus, abus, w * 2u, w, h, min_w, min_h, need_hud, &s)) return 0;
    return badge_paint_surface_seen(state, hud_st, &s, draw, hud_draw, (uintptr_t *)0, (uint32_t *)0, 0u);
}

static void badge_sync_locked(volatile ZfOsdBadgeState *state,
                              volatile ZfLiveHudOsdState *hud_st,
                              const ZfOsdBadgeDraw *draw, const ZfLiveHudDraw *hud_draw)
{
    uint32_t tag_id = (draw->tag_id <= ZF_OSD_BADGE_TAG_MAX) ? (uint32_t)draw->tag_id : 0u;
    uint32_t need_hud = (uint32_t)hud_active_or_tracked(hud_st, hud_draw);
    uint32_t min_w = ZF_OSD_BADGE_DEFAULT_X + ZF_OSD_BADGE_DEFAULT_W;
    uint32_t min_h = ZF_OSD_BADGE_SLOT0_Y + ZF_OSD_BADGE_DEFAULT_H;
    uintptr_t seen[6];
    uint32_t seen_cnt = 0u;
    ZfOsdBadgeSurface s;

    if (tag_id == 0u && !state->planes[0] && !state->planes[1] && !state->planes[2] && !need_hud) {
        return;
    }
    (void)badge_paint_pending_queues(state, hud_st, draw, hud_draw, min_w, min_h, seen, &seen_cnt, 6u);
    if (hud_st && hud_draw && hud_draw->visible) {
        /* Only queued requests and current front buffers have explicit HUD
         * planes. Avoid inferring alpha addresses from the committed table. */
        zf_lut_state()->hud_cleanup_ticks = 0u;
    } else {
        (void)badge_paint_committed_tbl(state, hud_st, draw, hud_draw, min_w, min_h, seen, &seen_cnt, 6u);
    }
    if (badge_acquire_unit(ZF_DISP1_BASE, &s, min_w, min_h, need_hud)) {
        (void)badge_paint_surface_seen(state, hud_st, &s, draw, hud_draw, seen, &seen_cnt, 6u);
    }
    if (badge_acquire_unit(ZF_DISP0_BASE, &s, min_w, min_h, need_hud)) {
        (void)badge_paint_surface_seen(state, hud_st, &s, draw, hud_draw, seen, &seen_cnt, 6u);
    }
}

/* Pre-flip & pre-ROI OSD paint hooked at Slot 13 (0x402bf56c -> 0x402d6394) for cmd_type 1..4:
 *   - Full-layer flips (is_roi == 0, osd_fmt 0x14 LCD / 0x15 EVF): stamps new back-buffer pre-VSync
 *   - w1==3 ROI dirty-rect updates (is_roi != 0, 0x4033d4cc): re-stamps in-place plane pre-commit! */
static void badge_pre_flip_locked(volatile ZfOsdBadgeState *state,
                                  volatile ZfLiveHudOsdState *hud_st,
                                  uint64_t req,
                                  const ZfOsdBadgeDraw *draw, const ZfLiveHudDraw *hud_draw)
{
    uint32_t tag_id = (draw->tag_id <= ZF_OSD_BADGE_TAG_MAX) ? (uint32_t)draw->tag_id : 0u;
    uint32_t need_hud = (uint32_t)hud_active_or_tracked(hud_st, hud_draw);
    uint32_t min_w = ZF_OSD_BADGE_DEFAULT_X + ZF_OSD_BADGE_DEFAULT_W;
    uint32_t min_h = ZF_OSD_BADGE_SLOT0_Y + ZF_OSD_BADGE_DEFAULT_H;
    uint32_t cmd_type, unit;
    uint64_t disp_base;
    ZfOsdBadgeSurface s;
    int painted = 0;

    if (tag_id == 0u && !state->planes[0] && !state->planes[1] && !state->planes[2] && !need_hud) {
        return;
    }
    if ((req & 3ull) != 0ull || zf_mem_to_pa(req, 0x2f8ull) == 0ull) return;
    cmd_type = *(const volatile uint32_t *)(uintptr_t)req;

    if (cmd_type == 1u || cmd_type == 2u) {
        unit      = (cmd_type == 1u) ? 0u : 1u;
        disp_base = (unit == 0u) ? ZF_DISP1_BASE : ZF_DISP0_BASE;
        painted = badge_paint_osd_req(state, hud_st, req + 0x08ull, unit, draw, hud_draw, min_w, min_h,
                                      (uintptr_t *)0, (uint32_t *)0, 0u);
        if (!painted) {
            if (tag_id || state->planes[0]) painted |= badge_paint_committed_tbl(state, NULL, draw, NULL, min_w, min_h,
                                                 (uintptr_t *)0, (uint32_t *)0, 0u);
            if (badge_acquire_unit(disp_base, &s, min_w, min_h, need_hud)) {
                painted |= badge_paint_surface_seen(state, hud_st, &s, draw, hud_draw,
                                                    (uintptr_t *)0, (uint32_t *)0, 0u);
            }
        }
        if (painted) state->pre_paints = state->pre_paints + 1u;
        return;
    }

    if (cmd_type == 3u || cmd_type == 4u) {
        if (tag_id || state->planes[0]) painted |= badge_paint_pending_queues(state, NULL, draw, NULL, min_w, min_h,
                                              (uintptr_t *)0, (uint32_t *)0, 0u);
        if (tag_id || state->planes[0]) painted |= badge_paint_committed_tbl(state, NULL, draw, NULL, min_w, min_h,
                                             (uintptr_t *)0, (uint32_t *)0, 0u);
        if (badge_acquire_unit(ZF_DISP1_BASE, &s, min_w, min_h, need_hud)) {
            painted |= badge_paint_surface_seen(state, hud_st, &s, draw, hud_draw,
                                                (uintptr_t *)0, (uint32_t *)0, 0u);
        }
        if (badge_acquire_unit(ZF_DISP0_BASE, &s, min_w, min_h, need_hud)) {
            painted |= badge_paint_surface_seen(state, hud_st, &s, draw, hud_draw,
                                                (uintptr_t *)0, (uint32_t *)0, 0u);
        }
        if (painted) state->pre_paints = state->pre_paints + 1u;
    }
}

void zf_osd_badge_sync(volatile ZfOsdBadgeState *state, const ZfOsdBadgeDraw *draw,
                       volatile ZfLiveHudOsdState *hud_st, const ZfLiveHudDraw *hud_draw)
{
    if (!state || !draw) return;
    if (__atomic_exchange_n(&zf_sync()->badge_busy, 1u, __ATOMIC_ACQUIRE)) return;
    badge_sync_locked(state, hud_st, draw, hud_draw);
    __atomic_store_n(&zf_sync()->badge_busy, 0u, __ATOMIC_RELEASE);
}

/* V8.7.4: Single-unit active front-buffer VSync sync (low-cost 60 Hz zero-flicker guard).
 * V8.8.7 R2: When draw == NULL, syncs ONLY the bottom Live-Tuning HUD on disp_base (task context). */
void zf_osd_badge_sync_unit(volatile ZfOsdBadgeState *state, uint64_t disp_base,
                            const ZfOsdBadgeDraw *draw,
                            volatile ZfLiveHudOsdState *hud_st, const ZfLiveHudDraw *hud_draw)
{
    uint32_t tag_id, need_hud, min_w, min_h;
    ZfOsdBadgeSurface s;

    if (!state || (!draw && !hud_st)) return;
    if (__atomic_exchange_n(&zf_sync()->badge_busy, 1u, __ATOMIC_ACQUIRE)) return;

    /* Retire unreachable EVF/LCD entries under the same lock as painting.
     * Never follow old pointers after a plane has been recycled. */
    if (hud_st && hud_draw && disp_base == ZF_DISP0_BASE) {
        ZfPluginState *st = zf_lut_state();
        if (hud_draw->visible) st->hud_cleanup_ticks = 0u;
        else if (++st->hud_cleanup_ticks >= 12u) {
            for (uint32_t k = 0u; k < 3u; ++k) hud_st->planes[k] = 0;
            st->hud_cleanup_ticks = 0u;
        }
    }
    tag_id   = (draw && draw->tag_id <= ZF_OSD_BADGE_TAG_MAX) ? (uint32_t)draw->tag_id : 0u;
    need_hud = (uint32_t)hud_active_or_tracked(hud_st, hud_draw);
    if (tag_id == 0u && !need_hud) {
        if (draw && (state->planes[0] || state->planes[1] || state->planes[2])) {
            badge_sync_locked(state, hud_st, draw, hud_draw);
        }
        __atomic_store_n(&zf_sync()->badge_busy, 0u, __ATOMIC_RELEASE);
        return;
    }

    min_w = ZF_OSD_BADGE_DEFAULT_X + ZF_OSD_BADGE_DEFAULT_W;
    min_h = ZF_OSD_BADGE_SLOT0_Y + ZF_OSD_BADGE_DEFAULT_H;
    if (badge_acquire_unit(disp_base, &s, min_w, min_h, need_hud)) {
        (void)badge_paint_surface_seen(state, hud_st, &s, draw, hud_draw,
                                       (uintptr_t *)0, (uint32_t *)0, 0u);
    }
    __atomic_store_n(&zf_sync()->badge_busy, 0u, __ATOMIC_RELEASE);
}

void zf_osd_badge_pre_flip(volatile ZfOsdBadgeState *state, uint64_t req, const ZfOsdBadgeDraw *draw,
                           volatile ZfLiveHudOsdState *hud_st, const ZfLiveHudDraw *hud_draw)
{
    if (!state || !draw) return;
    if (__atomic_exchange_n(&zf_sync()->badge_busy, 1u, __ATOMIC_ACQUIRE)) return;
    badge_pre_flip_locked(state, hud_st, req, draw, hud_draw);
    __atomic_store_n(&zf_sync()->badge_busy, 0u, __ATOMIC_RELEASE);
}

void zf_osd_badge_post_gfx(volatile ZfOsdBadgeState *state,
                           uint32_t disp_idx, uint32_t layer_mask, uint32_t buf_idx,
                           const ZfOsdBadgeDraw *draw,
                           volatile ZfLiveHudOsdState *hud_st, const ZfLiveHudDraw *hud_draw)
{
    uint32_t tag_id, need_hud, min_w, min_h;
    int painted = 0;

    if (!state || !draw) return;
    if (__atomic_exchange_n(&zf_sync()->badge_busy, 1u, __ATOMIC_ACQUIRE)) return;

    tag_id   = (draw->tag_id <= ZF_OSD_BADGE_TAG_MAX) ? (uint32_t)draw->tag_id : 0u;
    need_hud = (uint32_t)hud_active_or_tracked(hud_st, hud_draw);
    if (tag_id == 0u && !state->planes[0] && !state->planes[1] && !state->planes[2] && !need_hud) {
        __atomic_store_n(&zf_sync()->badge_busy, 0u, __ATOMIC_RELEASE);
        return;
    }

    min_w = ZF_OSD_BADGE_DEFAULT_X + ZF_OSD_BADGE_DEFAULT_W;
    min_h = ZF_OSD_BADGE_SLOT0_Y + ZF_OSD_BADGE_DEFAULT_H;
    painted |= badge_paint_gfx_layer(state, hud_st, disp_idx, layer_mask, buf_idx, draw, hud_draw, min_w, min_h);
    painted |= badge_paint_committed_tbl(state, hud_st, draw, hud_draw, min_w, min_h,
                                         (uintptr_t *)0, (uint32_t *)0, 0u);
    painted |= badge_paint_pending_queues(state, hud_st, draw, hud_draw, min_w, min_h,
                                          (uintptr_t *)0, (uint32_t *)0, 0u);
    if (painted) {
        state->pre_paints = state->pre_paints + 1u;
    }
    __atomic_store_n(&zf_sync()->badge_busy, 0u, __ATOMIC_RELEASE);
}
