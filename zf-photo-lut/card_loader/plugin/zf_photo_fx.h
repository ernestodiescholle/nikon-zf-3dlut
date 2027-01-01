/* SPDX-License-Identifier: GPL-3.0-only */
/* Z52-Aligned Photo FX: Soft Focus (White/Black Mist 1/4, 1/2, 1) & Film Grain (Fuji 400 / HP5 L/M/H).
 * Nikon Zf C3.01 port with retained-pair zero-tear LiveView preview & Still JPEG pre-encode.
 * All mutable state + atomic locks live in WBWA cave (0x0A02817A00 / 0x0A02818100). */
#ifndef ZF_PHOTO_FX_H
#define ZF_PHOTO_FX_H

#include <stdint.h>
#include "zf_isp_mipu_addrs.h"
#include "zf_osd_badge.h"

#define ZF_PHOTO_FX_MAGIC          0x5A464658u /* "ZFFX" */
#define ZF_PHOTO_FX_VERSION        14u

#define ZF_PHOTO_FX_MIST_OFF       0u
#define ZF_PHOTO_FX_MIST_WHITE_20  1u
#define ZF_PHOTO_FX_MIST_WHITE_35  2u
#define ZF_PHOTO_FX_MIST_WHITE_50  3u
#define ZF_PHOTO_FX_MIST_BLACK_20  4u
#define ZF_PHOTO_FX_MIST_BLACK_35  5u
#define ZF_PHOTO_FX_MIST_BLACK_50  6u
#define ZF_PHOTO_FX_MIST_HDF_LO    7u
#define ZF_PHOTO_FX_MIST_HDF_MD    8u
#define ZF_PHOTO_FX_MIST_HDF_HI    9u
#define ZF_PHOTO_FX_MIST_MAX       9u
#define ZF_PHOTO_FX_MIST_COUNT     10u
#define ZF_PHOTO_FX_MIST_IS_HDF(m) ((m) >= ZF_PHOTO_FX_MIST_HDF_LO && (m) <= ZF_PHOTO_FX_MIST_HDF_HI)

#define ZF_PHOTO_FX_GRAIN_OFF      0u
#define ZF_PHOTO_FX_GRAIN_FUJI_LO  1u
#define ZF_PHOTO_FX_GRAIN_FUJI_MD  2u
#define ZF_PHOTO_FX_GRAIN_FUJI_HI  3u
#define ZF_PHOTO_FX_GRAIN_HP5_LO   4u
#define ZF_PHOTO_FX_GRAIN_HP5_MD   5u
#define ZF_PHOTO_FX_GRAIN_HP5_HI   6u
#define ZF_PHOTO_FX_GRAIN_CNEG_LO  1u
#define ZF_PHOTO_FX_GRAIN_CNEG_MD  2u
#define ZF_PHOTO_FX_GRAIN_CNEG_HI  3u
#define ZF_PHOTO_FX_GRAIN_BW_LO    4u
#define ZF_PHOTO_FX_GRAIN_BW_MD    5u
#define ZF_PHOTO_FX_GRAIN_BW_HI    6u
#define ZF_PHOTO_FX_GRAIN_MAX      6u

#define ZF_PHOTO_FX_LEAK_OFF       0u
#define ZF_PHOTO_FX_LEAK_SOFT      1u /* Still-only Warm Soft */
#define ZF_PHOTO_FX_LEAK_MED       2u /* Still-only Warm Med */
#define ZF_PHOTO_FX_LEAK_HIGH      3u /* Still-only Warm High */
#define ZF_PHOTO_FX_LEAK_RETRO     4u /* Still-only Retro Mix */
#define ZF_PHOTO_FX_LEAK_LV_SOFT   5u /* LiveView WYSIWYG + Still Warm Soft */
#define ZF_PHOTO_FX_LEAK_LV_MED    6u /* LiveView WYSIWYG + Still Warm Med */
#define ZF_PHOTO_FX_LEAK_LV_HIGH   7u /* LiveView WYSIWYG + Still Warm High */
#define ZF_PHOTO_FX_LEAK_LV_RETRO  8u /* LiveView WYSIWYG + Still Retro Mix */
#define ZF_PHOTO_FX_LEAK_MAX       8u
#define ZF_PHOTO_FX_LEAK_COUNT     9u
#define ZF_PHOTO_FX_LEAK_IS_LV(m)     ((m) >= ZF_PHOTO_FX_LEAK_LV_SOFT && (m) <= ZF_PHOTO_FX_LEAK_LV_RETRO)
#define ZF_PHOTO_FX_LEAK_BASE_TIER(m) (ZF_PHOTO_FX_LEAK_IS_LV(m) ? ((m) - 4u) : (((m) <= 4u) ? (m) : 0u))

#define ZF_PHOTO_FX_DATE_OFF       0u
#define ZF_PHOTO_FX_DATE_YYMMDD    1u /* '26 12 29 */
#define ZF_PHOTO_FX_DATE_YYYYMMDD  2u /* 2026.12.29 */
#define ZF_PHOTO_FX_DATE_MMDDYY    3u /* 12 29 '26 */
#define ZF_PHOTO_FX_DATE_DATETIME  4u /* '26 12 29 14:35 */
#define ZF_PHOTO_FX_DATE_MAX       4u
#define ZF_PHOTO_FX_DATE_COUNT     5u

#define ZF_PHOTO_FX_DEDUP_TICKS    4u

#define ZF_LV_CACHE_MAGIC          0x5A464C59u /* "ZFLY" */
#define ZF_LV_GUARD_SLOTS          8u
#define ZF_LV_OWNER_PHOTO_FX       4u

typedef struct {
    uint64_t y_pa;
    uint64_t uv_pa;
    uint64_t active_va;
    uint32_t owner;
    uint32_t gen;
    uint32_t pre_fp;
    uint32_t post_fp;
    uint32_t crop_xy;
    uint32_t crop_wh;
} ZfLvGuardEntry;

_Static_assert(sizeof(ZfLvGuardEntry) == 48u, "ZfLvGuardEntry must be 48 bytes");

typedef struct {
    uint32_t magic;
    uint32_t guard_next;
    uint32_t busy;
    uint32_t frame_seq;
    uint32_t last_bypass_reason;
    uint32_t guard_y_post_fp[ZF_LV_GUARD_SLOTS];
    uint32_t _pad[3];
    ZfLvGuardEntry guard[ZF_LV_GUARD_SLOTS];
    uint64_t direct_desc[ZF_LV_DESC_MIN_SIZE / 8];
} ZfLvPipeCache;

_Static_assert(sizeof(ZfLvPipeCache) <= ZF_LV_PIPE_CACHE_SIZE, "ZfLvPipeCache exceeds WBWA slot");

#define FX_HDF_MAX_GW              256u /* 8192>>5 (Still) & 2048>>3 (LV) */
#define FX_HDF_MAX_GH              192u /* 6144>>5 (Still) & 1536>>3 (LV) */
#define FX_HDF_MAX_WGW             128u /* (FX_HDF_MAX_GW + 1u) >> 1 */
#define FX_HDF_MAX_WGH             96u  /* (FX_HDF_MAX_GH + 1u) >> 1 */
#define FX_HDF_CORE_U16S           38912u /* 77,824 B (+24,576 B wide = 102.4 KiB: enables EVF 1280x960 cache_even=1!) */

#define ZF_LV3D_GRID               17u
#define ZF_LV3D_ENTRIES            (ZF_LV3D_GRID * ZF_LV3D_GRID * ZF_LV3D_GRID) /* 4,913 */
#define ZF_LV3D_MAGIC              0x33444C5Au /* "ZLD3" */

typedef struct {
    uint32_t magic;
    uint32_t gen;
    uint8_t  y1d[256];
    uint8_t  table[ZF_LV3D_ENTRIES][4]; /* { (uint8_t)(dy + 128), cb', cr', 0 } */
    uint32_t lut_cfg;                    /* (ctl.gen << 8) ^ (strength_pct & 0xffu) */
    uint8_t  _pad[48];
} __attribute__((aligned(64))) ZfLv3dLut;

_Static_assert(sizeof(ZfLv3dLut) == 19968u, "ZfLv3dLut must be 19968 bytes");

#define ZF_STILL33_GRID            33u
#define ZF_STILL33_ENTRIES         (ZF_STILL33_GRID * ZF_STILL33_GRID * ZF_STILL33_GRID) /* 35,937 */
#define ZF_STILL33_MAGIC           0x33334C5Au /* "ZL33" */

typedef struct {
    uint32_t magic;
    uint32_t lut_cfg;                        /* (ctl.gen << 8) ^ (strength_pct & 0xffu) */
    uint8_t  y1d[256];
    uint8_t  table[ZF_STILL33_ENTRIES][4];   /* 143,748 B: { (uint8_t)(dy + 128), cb', cr', 0 } */
    uint8_t  _pad[52];
} __attribute__((aligned(64))) ZfStill33Lut;

_Static_assert(sizeof(ZfStill33Lut) == 144064u, "ZfStill33Lut must be 144064 bytes");

#define FX_G2D_MAX_W               6048u
#define FX_G2D_Y_STR               6080u /* 6048 + 32B lookahead, 64B aligned */
#define FX_G2D_UV_STR               768u /* 6048/8 + 12B lookahead, 64B aligned */

typedef struct {
    int8_t   y_h3[5][FX_G2D_Y_STR];   /* 30,400 B: 5-row L1D rolling horizontal-[1,2,1] Y noise */
    int8_t   uv_cb[3][FX_G2D_UV_STR]; /*  2,304 B: 3-row L1D rolling horizontal-[1,2,1] Cb noise */
    int8_t   uv_cr[3][FX_G2D_UV_STR]; /*  2,304 B: 3-row L1D rolling horizontal-[1,2,1] Cr noise */
    int8_t   nf_blk[256];             /*    256 B: 64B-aligned Stage-1 fine-grain strip buffer (off-stack!) */
    int8_t   v5_blk[288];             /*    288 B: 64B-aligned Stage-1 5-tap vertical strip buffer (off-stack!) */
    uint8_t  lut_c[64];
    uint8_t  lut_f[64];
    uint8_t  lut_fc[64];
    uint8_t  lut_uv[64];
    int32_t  y_ready_max;
    int32_t  uv_ready_max;
    uint32_t eff_w;
    uint32_t uv_nodes;
    uint8_t  _pad[16];
} __attribute__((aligned(64))) ZfGrain2dBank;

_Static_assert(sizeof(ZfGrain2dBank) == 35840u, "ZfGrain2dBank must be 35840 bytes");

typedef struct {
    int8_t   tile_l1[528];                             /* +0x00000: L1D-hot grain tile */
    uint16_t row_bloom_q4[FX_HDF_MAX_GW + 4u];         /* +0x00210: 520 B (Q4: 0..4080) */
    uint8_t  _pad0[40];                                /* +0x00418..+0x0043F */
    uint16_t core[FX_HDF_CORE_U16S];                   /* +0x00440: 73,728 B (Q8: 0..65280) */
    uint16_t wide[FX_HDF_MAX_WGH * FX_HDF_MAX_WGW];    /* +0x12440: 24,576 B (Q8: 0..65280) */
} __attribute__((aligned(64))) ZfHdfScratch;

_Static_assert(sizeof(ZfHdfScratch) == 103488u, "ZfHdfScratch must be 103488 bytes");

typedef struct {
    ZfHdfScratch  hdf;                                                          /* +0:       103,488 B */
    uint8_t       leak_raw[sizeof(ZfHdfScratch)] __attribute__((aligned(64)));  /* +103,488: 103,488 B */
    ZfGrain2dBank grain;                                                        /* +206,976:  35,328 B */
    uint8_t       lut_work[18496] __attribute__((aligned(64)));                 /* +242,304:  18,496 B */
} __attribute__((aligned(64))) ZfStillFusedScratch;

_Static_assert(sizeof(ZfStillFusedScratch) <= 262144u, "ZfStillFusedScratch exceeds 256 KiB");

typedef struct {
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  second;
    uint8_t  valid;
} ZfDateTimeLocal;

typedef struct {
    uint8_t        *y_buf;
    uint8_t        *uv_buf;       /* NULL if unavailable or unsupported fmt */
    uint32_t        w;
    uint32_t        h;
    uint32_t        ystride;
    uint32_t        uvstride;
    uint32_t        yuv_fmt;      /* 0=NV16 (4:2:2), 1=NV12 (4:2:0) */
    uint32_t        mist_mode;
    uint32_t        grain_mode;
    uint32_t        leak_mode;
    uint32_t        date_mode;
    uint32_t        cell_shift;
    uint32_t        grain_seed;
    uint32_t        leak_seed;
    uint32_t        is_bw;
    uint32_t        fast_grain;   /* bit0=force fast L1D grain, bit1=enable mid-shot preemption */
    uint64_t        deadline_tick; /* Per-engine hard wall-clock deadline (JPEG1=t0+760ms, JPEG0=t0+2200ms) */
    ZfDateTimeLocal dt;
    ZfHdfScratch   *hdf_scratch;
    const ZfStill33Lut  *s33_lut;       /* Non-NULL -> True 33^3 L2 LUT fused in same pass */
    const ZfLv3dLut     *lv3d_lut;      /* Non-NULL -> 17^3 fallback if s33_lut == NULL */
    uint32_t             r_start;
    uint32_t             r_end;
    uint32_t             lut_fast_8x2;
    ZfStillFusedScratch *fused_scratch; /* Non-NULL -> dedicated per-engine fused scratch */
} ZfStillFrameParams;

#define ZF_LV_LEAK_GW              65u
#define ZF_LV_LEAK_GH              45u
#define ZF_LV_LEAK_NODES           (ZF_LV_LEAK_GW * ZF_LV_LEAK_GH) /* 2,925 */
#define ZF_LV_LEAK_MAGIC           0x4C564C4Bu /* "LVLK" */

typedef struct {
    uint32_t magic;
    uint32_t baked_seed;
    uint32_t baked_tier;
    uint32_t baked_is_bw;
    uint16_t gx_min;
    uint16_t gx_max;
    uint16_t gy_min;
    uint16_t gy_max;
    uint8_t  ly[ZF_LV_LEAK_NODES];
    int8_t   scb[ZF_LV_LEAK_NODES];
    int8_t   scr[ZF_LV_LEAK_NODES];
    uint8_t  row_nz[ZF_LV_LEAK_GH];
    uint16_t cached_w;
    uint16_t cached_h;
    uint16_t roi_x0;
    uint16_t roi_x1;
    uint16_t y_min;
    uint16_t y_max;
    uint8_t  _pad[40];
} __attribute__((aligned(64))) ZfLvLeakCache;

_Static_assert(sizeof(ZfLvLeakCache) == 8896u, "ZfLvLeakCache must be 8896 bytes");

typedef struct {
    uint8_t          *y_crop;
    uint8_t          *uv_crop;
    uint32_t          w;
    uint32_t          h;
    uint32_t          ystride;
    uint32_t          uvstride;
    uint32_t          is_nv12;
    uint32_t          modes_shift; /* mist | (grain << 8) | (cell_shift << 16) */
    uint32_t          seed;
    uint32_t          leak_tier;   /* 0=off, 1..4=WYSIWYG LV light leak base tier */
    uint32_t          leak_seed;   /* Pre-rolled WYSIWYG seed matching next Still capture */
    uint32_t          is_bw;
    const ZfLv3dLut  *lv3d;        /* NULL if LUT3D disabled */
    ZfHdfScratch     *hdf_scratch; /* Dedicated L1D-cached WBWA scratch (slot 0=LV, slot 1=Still) */
    ZfLvLeakCache    *lv_leak;     /* Dedicated WBWA pre-baked 65x45 LiveView leak cache */
    const uint8_t    *src_y_crop;  /* Read-only DMA-complete source Y crop (NULL -> in-place y_crop) */
    const uint8_t    *src_uv_crop; /* Read-only DMA-complete source UV crop (NULL -> in-place uv_crop) */
} ZfLvFrameParams;

typedef struct {
    uint64_t y;
    uint64_t uv;
    uint64_t primed_y;
    uint32_t fmt;
    uint32_t post_fp;
    uint32_t cfg;
    uint32_t strides;
    uint32_t crop_xy;
    uint32_t crop_wh;
} ZfLvHeldSlot;

typedef struct {
    uint32_t magic;
    uint32_t version;
    volatile uint32_t mist_mode;
    volatile uint32_t grain_mode;
    volatile uint32_t processed_frames;
    volatile uint32_t skipped_frames;
    volatile uint32_t hsfc_bypasses;
    volatile uint32_t frame_seq;
    uint64_t last_y_pa;
    uint32_t dedup_ttl;
    uint32_t dedup_cfg;
    uint32_t last_w;
    uint32_t last_h;
    volatile uint32_t lv_inflight;
    volatile uint32_t lv_frames;
    volatile uint32_t lv_fallbacks;
    volatile uint32_t lv_delayed;
    uint64_t last_lv_y_pa;
    ZfOsdBadgeState badge;
    uint64_t pending_desc;
    uint64_t input_y;
    uint64_t input_uv;
    uint32_t dim;
    uint32_t strides;
    uint32_t origin;
    uint32_t end;
    uint32_t fmt;
    uint32_t cfg;
    uint64_t held_desc;
    volatile uint32_t last_badge_tag;
    volatile uint32_t osd_pre_flips;
    volatile uint64_t lv_last_cycles;
    volatile uint64_t lv_max_cycles;
    volatile uint32_t lv_warmup;
    uint32_t _pad_fx0;
    uint64_t orig_gfx_done_cb;
    volatile uint32_t gfx_cb_hits;
    volatile uint32_t last_hud_diag; /* packed: ui_page[15:0] | (pc_vis<<16) | (disp<<20) | (wb_ovl<<24) */
    uint64_t orig_lcd_vsync_cb;
    uint64_t orig_evf_vsync_cb;
    volatile uint32_t vsync_cb_hits;
    volatile uint32_t vsync_heal_hits;
    volatile uint32_t jpeg_dedup_lock;
    volatile uint32_t hdf_still_lock;
    ZfLvHeldSlot held[2];
    volatile uint32_t held_idx;
    volatile uint32_t held_bridged;
    volatile uint32_t lv_grading_active;
    volatile uint32_t prev_plus1_bridges;
    volatile uint64_t last_pop_tick;
    volatile uint32_t leak_mode;
    volatile uint32_t date_mode;
    volatile uint32_t last_leak_style;
    volatile uint32_t last_rtc_ymd;
    volatile uint32_t last_rtc_hm;
    volatile uint32_t lv_leak_seed;
    uint32_t          jpeg_dedup_next;
    uint32_t          last_leak_epoch;
    uint32_t          last_leak_seed;
    volatile uint32_t lv_leak_baked_epoch;
    volatile uint32_t s14_total;
    volatile uint32_t s14_bypasses;
    volatile uint32_t lv_leak_builds;
    volatile uint64_t vsync_latched_y_pa;
    uint32_t          shadow_wr_idx;
    volatile uint32_t shadow_grades;
    volatile uint64_t last_lv_grade_tick;
    ZfLiveHudOsdState live_hud_osd;
} ZfPhotoFxState;

_Static_assert(sizeof(ZfPhotoFxState) <= ZF_PHOTO_FX_RAM_SIZE, "ZfPhotoFxState exceeds WBWA slot");

static inline volatile ZfLvPipeCache *zf_lv_pipe_cache(void)
{
    return (volatile ZfLvPipeCache *)(uintptr_t)ZF_LV_PIPE_CACHE_VA;
}

static inline volatile ZfPhotoFxState *zf_photo_fx_state(void)
{
    return (volatile ZfPhotoFxState *)(uintptr_t)ZF_PHOTO_FX_RAM_VA;
}

uint64_t zf_mem_to_cacheable(uint64_t addr, uint64_t len);
uint32_t zf_still_sample_fp(uint64_t cy_va, uint64_t cuv_va,
                            uint32_t w, uint32_t h,
                            uint32_t ystride, uint32_t uvstride,
                            int is_nv12, int inv_first);
int zf_still_try_grade_fused(uint8_t *y_ptr, uint8_t *uv_ptr,
                             uint64_t y_pa, uint32_t w, uint32_t h,
                             uint32_t y_stride, uint32_t uv_stride,
                             uint32_t r_start, uint32_t r_end,
                             uint32_t epoch, uint32_t lut_cfg,
                             const ZfStill33Lut *s33, uint32_t fast_8x2,
                             uint64_t job_t0, uint32_t pre_live_fp,
                             uint32_t *out_post_fp);
void zf_photo_fx_init(void);
void zf_photo_fx_attach_gfx_hook(void);
void zf_photo_fx_tick(void);
void zf_photo_fx_pre_jpeg(uint64_t *regs);
void zf_photo_fx_lv_submit_before(uint64_t *regs);
void zf_photo_fx_lv_disp_before(uint64_t *regs);
void zf_photo_fx_lv_disp_after(uint64_t *regs);
uint32_t zf_photo_fx_on_lv_set_plane(void *unit, uint32_t plane_id, uint64_t *addr_box);

void zf_photo_fx_apply_y_plane_shift(
    uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t stride,
    uint32_t modes_shift, uint32_t seed, ZfHdfScratch *hdf_scratch);
void zf_photo_fx_apply_lv_frame(const ZfLvFrameParams *p);
void zf_photo_fx_lv_apply_tramp(const ZfLvFrameParams *p);
void zf_photo_fx_apply_still_frame(const ZfStillFrameParams *p);
void zf_photo_fx_still_apply_tramp(const ZfStillFrameParams *p);
void zf_photo_fx_invalidate_lv_pair(void);
int  zf_photo_fx_read_rtc_local(ZfDateTimeLocal *out);

uint32_t zf_photo_fx_mist_get(void);
void     zf_photo_fx_mist_set(uint32_t mode);
uint32_t zf_photo_fx_grain_get(void);
void     zf_photo_fx_grain_set(uint32_t mode);
uint32_t zf_photo_fx_native_grain_active(void);
uint32_t zf_photo_fx_leak_get(void);
void     zf_photo_fx_leak_set(uint32_t mode);
uint32_t zf_photo_fx_date_get(void);
void     zf_photo_fx_date_set(uint32_t mode);

#define ZF_FX_PACK_MODES(mist, grain, shift) \
    (((uint32_t)(mist) & 0xffu) | (((uint32_t)(grain) & 0xffu) << 8) | (((uint32_t)(shift) & 0xffu) << 16))

/* Callee-saved NEON trampoline (zf_fp_tramp.S -> zf_photo_fx_kernel.c) */
void zf_photo_fx_apply_tramp(
    uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t stride,
    uint32_t modes_shift, uint32_t seed, ZfHdfScratch *hdf_scratch);

void zf_photo_fx_apply_y_plane_shift(
    uint8_t *y_buf, uint32_t w, uint32_t h, uint32_t stride,
    uint32_t modes_shift, uint32_t seed, ZfHdfScratch *hdf_scratch);

#endif /* ZF_PHOTO_FX_H */
