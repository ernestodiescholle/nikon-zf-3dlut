/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ZF_LUT_OSD_H
#define ZF_LUT_OSD_H

#include <stdint.h>
#include "zf_plugin_state.h"

#define ZF_OSD_FMT_RGBA8888 1u
#define ZF_OSD_FMT_YUV_A8   2u
#define ZF_OSD_FMT_YUV_A4   3u

typedef struct {
    uint8_t *fb;
    uint8_t *alpha;
    uint32_t w;
    uint32_t h;
    uint32_t stride;
    uint32_t astride;
    uint32_t fmt;
    int      cacheable;
} ZfOsdSurface;

typedef struct {
    uint32_t redrawn;     /* 1 if frontbuffer was drawn on this call */
    uint32_t flipped;     /* 1 if frontbuffer fb/alpha differed from previous call */
    uint32_t sent_missed; /* 1 if same frontbuffer had overwritten sentinels */
    uint32_t pool_count;  /* current number of distinct buffers in pool (1..4) */
} ZfOsdUpdateStats;

/* Zero-flicker hardware alpha-composited OSD Plane 2/3 toast with cacheable alias
 * and multi-buffer pool synchronization. Returns 1 if frontbuffer was redrawn. */
int zf_lut_osd_hw_update(const ZfPluginState *st, const ZfOsdSurface *surf,
                         int ab_original, ZfOsdUpdateStats *out_stats);

/* Sentinel-checked lossless restore of OSD background when hiding toast or leaving LiveView. */
void zf_lut_osd_hw_hide(void);

/* Legacy NV12 fallback renderer (used only if no active HW OSD Plane 2/3 surface is found). */
void zf_lut_osd_draw(const ZfPluginState *st, uint8_t *y_dst, uint8_t *uv_dst,
                     uint32_t vw, uint32_t vh, uint32_t ys, uint32_t cs,
                     int ab_original);

#endif
