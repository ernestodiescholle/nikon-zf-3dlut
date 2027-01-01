/* SPDX-License-Identifier: GPL-3.0-only */
/* Z52 Style-2 Left-Column LiveView OSD Badge Engine (Nikon Zf C3.01).
 * 68x30 badge at x=8, y=132 (Slot 0, alpha tags 225..227) over DISP1/DISP0 Slot 0 (YUV422+A8).
 * Pure-RO (.data = 0, .bss = 0). */
#ifndef ZF_OSD_BADGE_H
#define ZF_OSD_BADGE_H

#include <stdint.h>
#include "zf_isp_mipu_addrs.h"

#define ZF_OSD_BADGE_DEFAULT_X     8u
#define ZF_OSD_BADGE_DEFAULT_W     68u
#define ZF_OSD_BADGE_DEFAULT_H     30u
#define ZF_OSD_BADGE_SLOT0_Y       132u
#define ZF_OSD_BADGE_SLOT_COUNT    7u
#define ZF_OSD_BADGE_MAX_Y         372u
#define ZF_OSD_BADGE_ALPHA_BASE    224u
#define ZF_OSD_BADGE_TAG_MAX       8u

/* V8.8.7: Bottom Live-View Tuning HUD bar alpha tags (disjoint from left badge 225..232) */
#define ZF_LIVE_HUD_ALPHA_TAG0     220u
#define ZF_LIVE_HUD_ALPHA_TAG1     221u
#define ZF_LIVE_HUD_BAR_H          30u

/* Display Unit OSD Slot 0 MMIO register offsets */
#define ZF_DISP_R_CONTROL          0x1200u
#define ZF_DISP_R_FORMAT           0x2200u
#define ZF_DISP_R_ADDR0_LO         0x2440u
#define ZF_DISP_R_ADDR0_HI         0x2444u
#define ZF_DISP_R_ALPHA_LO         0x2500u
#define ZF_DISP_R_ALPHA_HI         0x2504u
#define ZF_DISP_R_STRIDE           0x2580u
#define ZF_DISP_R_ASTRIDE          0x25c0u
#define ZF_DISP_R_ROIEN            0x2640u

typedef struct {
    volatile uint8_t *color;
    volatile uint8_t *alpha;
    uint32_t stride;
    uint32_t astride;
    uint32_t surf_h;
} ZfOsdBadgeSurface;

typedef struct {
    uint8_t y, u, v, a;
} ZfYuva;

typedef struct {
    uint32_t  busy;       /* atomic non-blocking exclusion lock (must reside in WBWA RAM!) */
    uint16_t  plane_y[3]; /* per-plane Y coordinate where badge is currently painted */
    uint16_t  last_y;     /* diagnostic: most recent Y slot chosen */
    uint32_t  pre_paints; /* diagnostic: successful pre-flip / pre-ROI surface paints */
    uintptr_t planes[3];  /* 3-plane MRU ring of OSD alpha plane VAs */
} ZfOsdBadgeState;

_Static_assert(sizeof(ZfOsdBadgeState) == 40u, "ZfOsdBadgeState must be 40 bytes");

typedef struct {
    uintptr_t planes[3];   /* 3-plane MRU ring of OSD alpha plane VAs */
    uint32_t  plane_gen[3];
    uint16_t  plane_y[3];
    uint16_t  plane_w[3];
} ZfLiveHudOsdState;

typedef struct {
    uint8_t     visible;
    uint8_t     _pad[3];
    uint32_t    gen;
    const char *text;
} ZfLiveHudDraw;

typedef void (*zf_osd_badge_extra_fn)(
    const ZfOsdBadgeSurface *surf,
    uint32_t x, uint32_t y, uint32_t w, uint32_t h,
    ZfYuva fg, ZfYuva bg);

typedef struct {
    uint8_t  tag_id;     /* 0 = hide/erase; 1..3 = visible variant */
    uint8_t  text_x_off;
    uint8_t  text_y_off;
    uint8_t  _pad0;
    const char *text;
    ZfYuva   fg;
    ZfYuva   bg;
    zf_osd_badge_extra_fn extra_draw;
} ZfOsdBadgeDraw;

void zf_osd_badge_fill_box(const ZfOsdBadgeSurface *s,
                           uint32_t x0, uint32_t y0, uint32_t w, uint32_t h,
                           ZfYuva fill, ZfYuva border);

void zf_osd_badge_sync(volatile ZfOsdBadgeState *state, const ZfOsdBadgeDraw *draw,
                       volatile ZfLiveHudOsdState *hud_st, const ZfLiveHudDraw *hud_draw);
void zf_osd_badge_sync_unit(volatile ZfOsdBadgeState *state, uint64_t disp_base,
                            const ZfOsdBadgeDraw *draw,
                            volatile ZfLiveHudOsdState *hud_st, const ZfLiveHudDraw *hud_draw);
void zf_osd_badge_pre_flip(volatile ZfOsdBadgeState *state, uint64_t req, const ZfOsdBadgeDraw *draw,
                           volatile ZfLiveHudOsdState *hud_st, const ZfLiveHudDraw *hud_draw);
void zf_osd_badge_post_gfx(volatile ZfOsdBadgeState *state,
                           uint32_t disp_idx, uint32_t layer_mask, uint32_t buf_idx,
                           const ZfOsdBadgeDraw *draw,
                           volatile ZfLiveHudOsdState *hud_st, const ZfLiveHudDraw *hud_draw);

/* Shared verified AT S1E1R address helpers (implemented in zf_photo_fx.c) */
uint64_t zf_mem_to_pa(uint64_t addr, uint64_t len);
uint64_t zf_mem_to_cacheable(uint64_t addr, uint64_t len);

#endif /* ZF_OSD_BADGE_H */
