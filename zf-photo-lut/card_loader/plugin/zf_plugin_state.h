/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ZF_PLUGIN_STATE_H
#define ZF_PLUGIN_STATE_H

#include <stdint.h>
#include "z8_lut_control.h"
#include "zf_card_abi.h"
#include "zf_png_service.h"

#define ZFLUT_MAGIC           0x5A464C33u /* "ZFL3" */
#define ZFLUT_VERSION         6u          /* V6 Card-Loaded Plugin */
#define ZFLUT_MAX_SLOTS           32u
#define ZFLUT_MAX_SCAN_CANDIDATES 64u
#define ZFLUT_MAX_PHOTO_ROWS      64u
#define ZFLUT_PICKER_LEGACY_ROWS  37u
#define ZFLUT_PICKER_MAX_ROWS     (ZFLUT_MAX_SLOTS + 7u) /* Off + 32 slots + 6 controls = 39 */
#define ZFLUT_PICKER_MAX_ROWS_V8  (ZFLUT_MAX_SLOTS + 12u) /* Off + 32 slots + 11 controls = 44 */

#define ZFLUT_PC_BASE_NEUTRAL     0u
#define ZFLUT_PC_BASE_STANDARD    1u
#define ZFLUT_PC_BASE_FLAT        2u
#define ZFLUT_PC_BASE_COUNT       3u
#define ZFLUT_POST_GAMMA_COUNT    11u
#define ZFLUT_POST_GAMMA_DEFAULT  5u /* 1.00 */

static inline uint32_t zf_pack_lut_cfg(uint32_t gen, uint32_t strength_pct, uint32_t post_gamma_idx)
{
    return (gen << 12) ^ ((post_gamma_idx & 0xfu) << 8) ^ (strength_pct & 0xffu);
}
#define ZFLUT_DEDUP_SLOTS         8u
#define ZFLUT_DEDUP_PART_SLOTS    8u
#define ZF_STILL_FULL_MIN_W       1952u /* Separates all 24 main crop sizes (min DX S = 1984px) from <=1620/1920px previews */
#define ZFLUT_DEDUP_V845_SLOTS    16u /* [0..7] Full-Res (w>=2000), [8..15] Sub-Res (w<2000) */

#define ZFLUT_LV_MODE_STD         0u /* Legacy alias: Dual-HW (MIPU_LV + MIPU Still) */
#define ZFLUT_LV_MODE_OFF         1u /* Legacy alias: HW-LV + True 3D LUT Still */
#define ZFLUT_LV_MODE_FAST        2u /* Legacy alias: Still 3D LUT Only */

/* V7.0/V8.6.7 dual-hardware & hybrid pipeline modes (numeric values match ZFLUT.CFG LV_MODE=0..3) */
#define ZFLUT_MODE_DUAL_HW                0u /* MIPU_LV 0ms + MIPU Still 0ms (0% burst speed loss) */
#define ZFLUT_MODE_HW_LV_3DLUT_STILL      1u /* 17^3 4x2 NEON 3D-LV + engine15e2 True 3D LUT Still JPEG */
#define ZFLUT_MODE_STILL_3DLUT_ONLY       2u /* Both MIPU off + engine15e2 True 3D LUT Still JPEG */
#define ZFLUT_MODE_HW_LV_ONLY_3DLUT_STILL 3u /* MIPU_LV 0ms + True 3D LUT Still (+ C15/C30 HSFC HW Still) */

#define ZFLUT_SHORTCUT_OFF     0u
#define ZFLUT_SHORTCUT_FN_DIAL 1u
#define ZFLUT_SHORTCUT_REC     2u
#define ZFLUT_SHORTCUT_AEL     3u
#define ZFLUT_SHORTCUT_COUNT   4u

/* Verified Zf C3.01 raw 52B MCU packet btn0 (cur0) masks from stock EG 0x429d6254/0x429d6294 */
#define ZF_BTN0_RIGHT          0x00000080u /* 0x02af */
#define ZF_BTN0_LEFT           0x00000040u /* 0x02ae */
#define ZF_BTN0_UP             0x00000020u /* 0x02ac */
#define ZF_BTN0_DOWN           0x00000010u /* 0x02ad */
#define ZF_BTN0_DIAG           0x0000000Fu /* 4 diagonals */
#define ZF_BTN0_FN             0x00004000u /* 0x02dc */
#define ZF_BTN0_OK             0x00008000u /* 0x02b4 */
#define ZF_BTN0_SW1            0xA8000000u /* shutter half-press */
#define ZF_BTN0_HUD_SWALLOW    0x000080FFu /* all 8 D-pad bits + OK */

#define ZFLUT_FLAG_AUTOLOAD_CARD (1u << 0)
#define ZFLUT_FLAG_TRY_B_FIRST   (1u << 1)
#define ZFLUT_FLAG_LIVEVIEW      (1u << 2)
#define ZFLUT_FLAG_MENU_ENABLED  (1u << 3)

typedef struct {
    uint8_t  magic[8];      /* "ZFLUT8C1" */
    uint32_t version;       /* 1 */
    uint32_t cube_bytes;    /* sizeof(Z8Cube) = 217196 */
    uint32_t crc32;         /* IEEE CRC-32 of Z8Cube payload */
    uint32_t flags;         /* 0 */
    uint8_t  name[40];      /* NUL-terminated ASCII label */
} ZfLutFileHeader;

typedef struct {
    uint64_t y_addr;
    uint64_t uv_addr;
    uint32_t epoch;
    uint32_t width;
    uint32_t height;
    uint32_t pad;
} ZfDedupEntry;

typedef struct {
    uint32_t str0;
    uint32_t str1;
    uint32_t str2;
    uint32_t unk3;
    uint32_t flags;
    uint32_t icon;
    uint32_t item_id;
    uint32_t type;
    uint32_t unk8;
    uint32_t unk9;
    uint32_t unk10;
} ZfMenuRow;

typedef struct {
    uint64_t evt;
    uint64_t fn1;
    uint64_t fn2;
    uint64_t arg;
} ZfMenuEvent;

typedef struct {
    uint64_t flags;
    uint64_t header;
    uint64_t rows;
    uint64_t evgs;
    uint64_t rect0;
    uint64_t rect1;
    uint64_t rect2;
    uint64_t unk38;
    uint64_t meta_ptr;
    uint64_t meta_cnt;
} ZfMenuPt;

_Static_assert(sizeof(ZfMenuRow) == 44u, "ZfMenuRow must be 44 bytes");
_Static_assert(sizeof(ZfMenuEvent) == 32u, "ZfMenuEvent must be 32 bytes");
_Static_assert(sizeof(ZfMenuPt) == 80u, "ZfMenuPt must be 80 bytes");

typedef struct {
    int8_t  highlight;    /* -2..+4 (0=neutral; + harder/brighter, - softer/rolled-off) */
    int8_t  shadow;       /* -2..+4 (0=neutral; + deeper/darker, - lifted/open) */
    int8_t  color;        /* -4..+4 (saturation) */
    uint8_t chrome;       /* 0=Off, 1=Weak, 2=Strong */
    uint8_t chrome_blue;  /* 0=Off, 1=Weak, 2=Strong */
    int8_t  wb_rb;        /* -4..+4 (Red/Blue warm/cool shift) */
    int8_t  wb_gm;        /* -4..+4 (Green/Magenta shift) */
    uint8_t recipe_mode;  /* 1=Per LUT (.rcp, default), 0=Global (ZFLUT.CFG) */
} ZfLookTuning;

typedef struct {
    uint8_t  valid;         /* +0 */
    uint8_t  is_cube_text;  /* +1 */
    uint8_t  grid;          /* +2 */
    uint8_t  drive;         /* +3 */
    char     path[48];      /* +4 */
    char     label[28];     /* +52 */
    uint16_t utf16[32];     /* +80 */
    uint32_t utf16_bytes;   /* +144 */
} ZfLutSlot;

_Static_assert(sizeof(ZfLutSlot) == 148u, "ZfLutSlot must be 148 bytes");

typedef struct {
    uint64_t y_src;
    uint64_t uv_src;
    uint32_t lut_gen;
    uint32_t strength;
    uint32_t geom;      /* vw | (vh << 16) */
    uint32_t fp;        /* 8-point FNV-1a fingerprint */
    uint32_t valid;     /* 1 = clean graded frame (no OSD) */
    uint32_t pad;
} ZfLvSlotCache;

typedef struct {
    uint32_t magic;                  /* +0x000 */
    uint32_t version;                /* +0x004: 6 */
    volatile uint32_t flags;         /* +0x008 */
    volatile uint32_t capture_epoch; /* +0x00c */

    Z8LutControl ctl;                /* +0x010..+0x028 */
    uint32_t *cache;                 /* +0x028 */
    void *owned_buf_obj;             /* +0x030 */
    uint8_t *owned_buf_ptr;          /* +0x038 */

    volatile uint32_t scan_attempted;/* +0x040 */
    volatile int32_t  load_rc;       /* +0x044 */
    volatile int32_t  open_a_fd;     /* +0x048 */
    volatile int32_t  open_b_fd;     /* +0x04c */
    volatile uint32_t bytes_read;    /* +0x050 */
    volatile uint32_t crc_expected;  /* +0x054 */
    volatile uint32_t crc_actual;    /* +0x058 */
    volatile uint32_t loaded_grid;   /* +0x05c */

    volatile uint32_t hits_151_still;/* +0x060 */
    volatile uint32_t hits_151_other;/* +0x064 */
    volatile uint32_t hits_jpeg_total;/* +0x068 */
    volatile uint32_t hits_bypass;   /* +0x06c */
    volatile uint32_t hits_invalid;  /* +0x070 */
    volatile uint32_t last_invalid_rc;/* +0x074 */
    volatile uint32_t hits_dedup_skip;/* +0x078 */
    volatile uint32_t hits_graded;   /* +0x07c */
    volatile uint64_t total_misses;  /* +0x080 */
    volatile uint64_t total_pixels;  /* +0x088 */

    uint32_t dedup_next;             /* +0x090 */
    uint32_t alloc_type_used;        /* +0x094 */
    ZfDedupEntry dedup[ZFLUT_DEDUP_SLOTS]; /* +0x098..+0x198 */

    volatile uint32_t slot_count;    /* +0x198 */
    volatile uint32_t active_slot;   /* +0x19c */
    volatile uint32_t swap_count;    /* +0x1a0 */
    volatile uint32_t lv_mode;       /* +0x1a4 */
    volatile uint32_t loader_lock;   /* +0x1a8 */
    volatile uint32_t lv_busy;       /* +0x1ac */

    void    *lv_buf_obj;             /* +0x1b0 */
    uint8_t *lv_buf_ptr;             /* +0x1b8 */
    uint64_t lv_pending_y[2];        /* +0x1c0 */
    volatile uint32_t lv_pingpong;   /* +0x1d0 */
    volatile uint32_t lv_last_fmt;   /* +0x1d4 */
    volatile uint32_t lv_last_w;     /* +0x1d8 */
    volatile uint32_t lv_last_h;     /* +0x1dc */
    volatile uint32_t hits_lv_calls; /* +0x1e0 */
    volatile uint32_t hits_lv_graded;/* +0x1e4 */
    volatile uint32_t hits_lv_bypass;/* +0x1e8 */
    volatile uint32_t hits_lv_invalid;/* +0x1ec */
    volatile uint32_t last_lv_invalid_rc; /* +0x1f0 */
    volatile uint32_t parse_lines;   /* +0x1f4 */
    uint64_t lv_last_y;              /* +0x1f8 */
    uint64_t lv_last_uv;             /* +0x200 */

    uint16_t summary_utf16[32];      /* +0x208 */
    uint32_t summary_utf16_bytes;    /* +0x248 */
    uint32_t picker_row_count;       /* +0x24c */

    volatile int32_t  dir_rc_a_lut;  /* +0x250 */
    volatile int32_t  dir_rc_a_root; /* +0x254 */
    volatile int32_t  dir_rc_b_lut;  /* +0x258 */
    volatile uint32_t dir_entries_seen; /* +0x25c */

    ZfLutSlot slots[ZFLUT_MAX_SLOTS];/* +0x260..+0x14e0 */

    ZfMenuPt  picker_pt;                                /* +0x14e0 (80 B) */
    uint64_t  picker_evgs_legacy[ZFLUT_PICKER_LEGACY_ROWS];/* +0x1530 (296 B, kept for offset stability) */
    ZfMenuRow picker_rows_legacy[ZFLUT_PICKER_LEGACY_ROWS];/* +0x1658 (1628 B, kept for offset stability) */

    char     scan_dir_prefix[20];
    uint8_t  scan_drive;
    uint8_t  scan_pad[3];
    uint32_t scan_raw_count;

    /* V5: LUT Strength & Shortcut Controls (+0x1cd0) */
    volatile uint32_t v5_inited;
    volatile uint32_t strength_pct;
    volatile uint32_t shortcut_mode;
    volatile int32_t  pending_slot_delta;
    volatile int32_t  pending_strength_delta;
    volatile uint32_t fn_held_lv;
    volatile uint32_t fn_used_dial;
    volatile uint32_t hits_input_total;
    volatile uint32_t hits_shortcut_lut;
    volatile uint32_t hits_shortcut_strength;
    uint16_t strength_utf16_zh[24];
    uint16_t strength_utf16_en[24];
    uint32_t raw_prev_btn0;
    uint32_t raw_prev_btn1;
    uint32_t raw_masked_btn0;
    uint32_t raw_masked_btn1;

    /* V6: LiveView OSD Toast + Hold-Fn A/B Compare + SD Card ZFLUT.CFG Persistence (+0x1d68) */
    volatile uint32_t osd_ttl;
    volatile uint32_t ab_compare_held;
    volatile uint32_t fn_hold_frames;
    volatile uint32_t cfg_loaded;
    volatile uint32_t cfg_restored;
    volatile uint32_t cfg_dirty;
    volatile uint32_t cfg_save_delay;
    volatile uint32_t cfg_save_count;
    volatile int32_t  cfg_last_rc;
    volatile uint32_t hits_ab_compare;
    volatile uint32_t hits_osd_drawn;
    volatile uint32_t plugin_version;
    char     cfg_path[32];
    char     last_saved_cfg[160];

    /* Gate 0 real-hardware SMP lock & CNTVCT_EL0 timing telemetry (+0x1e58..+0x1ea0) */
    volatile uint32_t dedup_lock;
    volatile uint32_t exfat_nonascii_skipped;
    uint64_t cntfrq_hz;
    volatile uint64_t lv_last_cycles;
    volatile uint64_t lv_max_cycles;
    volatile uint64_t jpeg_last_cycles;
    volatile uint64_t jpeg_max_cycles;
    volatile uint64_t jpeg_full_last_cycles;
    volatile uint64_t jpeg_full_max_cycles;

    /* Dynamic RW 50-row Photo Shooting Menu splice (lives cleanly in plugin DRAM!) */
    ZfMenuRow spliced_photo_rows[50];
    uint64_t  spliced_photo_evgs[50];

    /* Phase-A raw directory staging buffer (64 slots so macOS ._*.cube AppleDouble
     * entries on FAT32 never steal any of the 32 final valid LUT slots!) */
    ZfLutSlot scan_cands[ZFLUT_MAX_SCAN_CANDIDATES];

    /* V6.2: 38-row dynamic Picker table (Off + 32 slots + 5 controls incl. Export Diag Log) */
    uint64_t  picker_evgs_v6[ZFLUT_PICKER_MAX_ROWS];
    ZfMenuRow picker_rows_v6[ZFLUT_PICKER_MAX_ROWS];

    /* On-demand ZFLUT.LOG diagnostic export telemetry (zero background writes!) */
    volatile uint32_t diag_export_state; /* 0=idle, 1=saved OK, 2=failed */
    volatile uint32_t diag_export_count;
    volatile int32_t  diag_last_rc;
    volatile uint32_t diag_last_bytes;
    char     diag_path[32];

    /* V6.3 Real-hardware hardening: dual-unit LV isolation, in-place reuse stats, Gate 2 read-only */
    void    *lv_buf1_obj;                 /* Dedicated 2-slot 1280x960 NV12 buffer for display unit 1 */
    uint8_t *lv_buf1_ptr;
    volatile uint32_t lv_unit_pingpong[2];
    volatile uint32_t lv_unit_busy[2];
    volatile uint32_t lv_unit_hits[2];
    volatile uint32_t lv_unit_w[2];
    volatile uint32_t lv_unit_h[2];

    volatile uint32_t lut_alloc_count;
    volatile uint32_t lut_inplace_reuse_count;

    volatile uint32_t cfg_readonly;       /* 0=Auto-Save ON, 1=Read-Only (zero auto SD writes!) */
    volatile uint32_t cfg_write_blocked_count;
    volatile uint32_t shutter_quiet_frames;
    volatile uint32_t cfg_shutter_defer_count;

    /* V6.4 Universal Stock + zf-mods Coexistence (appended after 0x5630 for zero offset shift) */
    ZfMenuRow   spliced_photo_rows_v64[ZFLUT_MAX_PHOTO_ROWS]; /* +0x5630 (2816 B) */
    uint64_t    spliced_photo_evgs_v64[ZFLUT_MAX_PHOTO_ROWS]; /* +0x6130 (512 B) */
    ZfMenuEvent photo_evg0_dyn[16];                           /* +0x6330 (512 B) */
    uint64_t    orig_photo_refresh_va;                        /* +0x6530 */
    uint32_t    orig_photo_row_count;                         /* +0x6538 */
    uint32_t    picker_pid_used;                              /* +0x653c */
    uint32_t    edition_is_zfmods;                            /* +0x6540 */
    uint32_t    pad_v64;                                      /* +0x6544 */

    /* V6.4.3: Clean plane-0 defer tracking & passive LiveView stride telemetry */
    volatile uint32_t lv_plane0_deferred[2];                  /* +0x6548 */
    volatile uint32_t lv_last_ys;                             /* +0x6550 */
    volatile uint32_t lv_last_cs;                             /* +0x6554 */

    /* V6.4.6: Passive engine15e2 JPEG descriptor telemetry */
    uint32_t jpeg_last_fmt;                                   /* +0x6558 */
    uint32_t jpeg_last_lay;                                   /* +0x655c */
    uint32_t jpeg_last_w;                                     /* +0x6560 */
    uint32_t jpeg_last_h;                                     /* +0x6564 */
    uint32_t jpeg_last_ys;                                    /* +0x6568 */
    uint32_t jpeg_last_us;                                    /* +0x656c */
    uint64_t jpeg_last_y;                                     /* +0x6570 */
    uint64_t jpeg_last_uv;                                    /* +0x6578 */

    /* V6.4.7: Hardware AT S1E1R PAR_EL1 proof for cacheable .text & JPEG alias */
    uint64_t text_par;                                        /* +0x6580 */
    uint64_t jpeg_alias_par;                                  /* +0x6588 */

    /* V6.4.9: LCD<->EVF geometry switch passthrough cooldown (frames per unit) */
    volatile uint32_t lv_switch_cooldown[2];                  /* +0x6590 */

    /* V6.4.13: Split timing for dcache_civac_range on LiveView source planes */
    volatile uint64_t lv_civac_cycles;                        /* +0x6598 */

    /* V6.4.17: Pre-baked 17^3 + y1d[256] telemetry & 3-slot FNV-1a LiveView dedup */
    volatile uint32_t hits_lv_dedup;                          /* +0x65a0 */
    volatile uint32_t lv_bake_count;                          /* +0x65a4 */
    ZfLvSlotCache     lv_slot_cache[2][3];                    /* +0x65a8 */

    /* V7.0: OKLab -> MIPU 2A fitter duration telemetry */
    volatile uint64_t mipu_fit_last_cycles;

    /* V7.0.10: LiveView HUD & passive OSD Plane 2 X-ray telemetry */
    uint32_t osd_xray_captured;
    uint32_t osd_disp_sel;
    uint32_t osd_hw_wh;
    uint32_t osd_hw_str;
    uint32_t osd_hw_astr;
    uint32_t osd_hw_en;
    uint32_t osd_sys_fmt;
    uint32_t osd_cm_fmt;
    uint32_t osd_sys_subm;
    uint32_t osd_pad0;
    uint64_t osd_mmio_va;
    uint64_t osd_hw_fb;
    uint64_t osd_hw_a;
    uint64_t osd_sys_fb;

    /* V7.0.12: Hardware OSD cacheable-alias & multi-buffer pool diagnostics */
    uint32_t osd_redraw_cnt;
    uint32_t osd_flip_cnt;
    uint32_t osd_sent_miss_cnt;
    uint32_t osd_pool_cnt;
    uint32_t osd_p3_ctrl;
    uint32_t osd_p3_cfg;
    uint32_t osd_p3_en;
    uint32_t osd_pad1;
    uint64_t osd_alias_par;

    /* V8.0.0/V8.1.5: Z52-aligned Mist+HDF (10 opts) & Grain (7 opts) native menus */
    ZfMenuPt    mist_pt;
    uint64_t    mist_evgs[10];
    ZfMenuRow   mist_rows[10];
    ZfMenuPt    grain_pt;
    uint64_t    grain_evgs[7];
    ZfMenuRow   grain_rows[7];
    ZfMenuEvent photo_evg1_dyn[16];
    ZfMenuEvent photo_evg2_dyn[16];
    uint32_t    mist_pid_used;
    uint32_t    grain_pid_used;

    /* V8.0.1/V8.0.4: Picture Control + Cloud Picture Control (云创) mutual exclusion & state restore */
    uint64_t    orig_photo_avail_va;     /* PHOTO_VTBL[3] @ 0x0A028EA330 */
    uint64_t    orig_set_pc_avail_va;    /* Set PC (pid=0x53) vtbl[3] @ 0x0A028EADF8 */
    uint64_t    orig_mng_pc_avail_va;    /* Manage PC (pid=0x64) vtbl[3] @ 0x0A028EB0A0 */
    uint64_t    orig_hlg_pc_avail_va;    /* Set PC HLG (pid=0x6b) vtbl[3] @ 0x0A028EB2A8 */
    volatile uint32_t pc_override_active;/* 1 = user's PC/Cloud PC saved & camera forced to Neutral */
    volatile uint32_t pc_sync_pending;   /* 1 = sync property state on next UI/LV tick */
    uint32_t    saved_pc_502;            /* legacy V8.0.1-V8.0.3 (unused in V8.0.4) */
    uint32_t    saved_pc_503;            /* legacy V8.0.1-V8.0.3 (unused in V8.0.4) */
    uint32_t    saved_pc_510;            /* legacy V8.0.1-V8.0.3 (unused in V8.0.4) */
    uint32_t    saved_pc_517;            /* legacy V8.0.1-V8.0.3 (unused in V8.0.4) */
    uint32_t    pc_guard_divider;
    uint32_t    saved_pc_id;             /* V8.0.4: true unified pc_id (0..48; 2=Neutral, 31..39=C1..C9, 40..48=Cloud 1..9) */
    uint32_t    last_live_pc_id;         /* V8.0.4: diagnostic last observed/applied pc_id */

    /* V8.0.5/V8.0.6: LiveView Photo i-Menu Picture Control -> 3D LUT Picker redirect */
    uint64_t    orig_imenu_event_va;     /* EVF Photo i-Menu on_event @ 0x0A02845B48 (orig 0x40493B9C) */
    uint64_t    orig_substrip_open_va;   /* i-Menu Sub-Strip on_open @ 0x0A02846AE0 (orig 0x404B46BC) */
    volatile uint32_t imenu_lut_launches;/* Diagnostic counter of i-Menu -> 3D LUT Picker redirects */
    uint32_t    pad_v805;

    /* V8.0.6: LCD Photo i-Menu on_event hook @ 0x0A02840E48 (orig 0x40459828) */
    uint64_t    orig_lcd_imenu_event_va;

    /* V8.0.8: MIPU fitted-grade cache & streaming 65^3 .cube decimation telemetry */
    uint32_t    scan_gen;
    uint32_t    cube_buf_slot;
    uint32_t    mipu_cache_hits;
    uint32_t    mipu_cache_misses;
    uint32_t    cube_decimated_count;
    uint32_t    pad_v808;

    /* V8.1.0: Persistent SD-card ZFLUT.CACHE metadata & telemetry */
    uint32_t    cand_size[ZFLUT_MAX_SCAN_CANDIDATES];
    uint32_t    cand_mtime_mdate[ZFLUT_MAX_SCAN_CANDIDATES];
    uint32_t    slot_content_fp[ZFLUT_MAX_SLOTS];
    volatile uint32_t cache_dirty;
    volatile uint32_t cache_save_delay;
    uint32_t    cache_disk_loaded;
    uint32_t    cache_disk_saved;
    int32_t     cache_last_rc;
    uint16_t    pc_hud_followup_ticks;
    uint16_t    prev_mode_key;

    /* V8.1.7/V8.4.7: Dedicated WBWA-aliased LV HDF scratch slot (Still slots 0/1 dynamically allocated!) */
    uint8_t     hdf_scratch_raw[1][103488] __attribute__((aligned(64)));

    /* V8.2.2: LiveView set_plane choke-point & Menu/Playback exit transition trace */
    volatile uint32_t fx_sp_calls;
    volatile uint32_t fx_sp_catches;
    volatile uint32_t fx_disp_unhide_catches;
    volatile uint32_t fx_dma_clobbers;
    uint32_t    fx_prev_ui_page;
    uint32_t    fx_prev_disp_state;
    volatile uint32_t fx_trace_wr;
    uint32_t    pad_v822;
    struct {
        uint32_t ms;      /* relative ms via cntvct_el0 / 24000 */
        uint32_t meta;    /* tag[7:0] | (disp_state[3:0]<<8) | (ui_page[7:0]<<12) | (flags[11:0]<<20) */
        uint32_t y_pa_lo; /* low 32 bits of y_pa */
        uint32_t info;    /* pre_fp[15:0] | (post_fp[15:0]<<16) */
    } fx_trace[16];

    /* V8.3.0: Ping-pong 17^3 LiveView 3D LUT slots (WBWA-aliased) & telemetry */
    uint8_t  lv3d_slots_raw[2][19968] __attribute__((aligned(64)));
    volatile uint64_t lv3d_bake_last_cycles;
    volatile uint64_t lv3d_last_cycles;
    volatile uint64_t lv3d_max_cycles;
    volatile uint32_t lv3d_frames;
    volatile uint32_t lv3d_last_geom; /* crop_w | (crop_h << 16) */
    volatile uint32_t lv3d_last_fmt;
    uint32_t pad_v830;

    /* V8.4.0/V8.4.2: Random Light Leak (9 choices) & Quartz Date Stamp native menus + LV leak cache */
    ZfMenuPt    leak_pt;
    uint64_t    leak_evgs[9];
    ZfMenuRow   leak_rows[9];
    ZfMenuPt    date_pt;
    uint64_t    date_evgs[5];
    ZfMenuRow   date_rows[5];
    ZfMenuEvent photo_evg3_dyn[16];
    ZfMenuEvent photo_evg4_dyn[16];
    uint32_t    leak_pid_used;
    uint32_t    date_pid_used;
    char        last_saved_cfg_v840[320];
    uint8_t     lv_leak_cache_raw[8896] __attribute__((aligned(64)));

    /* V8.4.4/V8.5.1: Dynamic Still FX WBWA scratches (JPEG0 & JPEG1) + dedicated Still LV3D 18K scratches */
    void       *still_sc1_obj;
    uint8_t    *still_sc1_ptr;
    void       *still_sc0_obj;
    uint8_t    *still_sc0_ptr;

    /* V8.4.5: Partitioned 16-slot Still dedup (8 Full-Res + 8 Sub-Res), 151 cadence ring & FE S0 save */
    ZfDedupEntry      dedup_v845[ZFLUT_DEDUP_V845_SLOTS];
    uint64_t          fx_dedup_pa_v845[ZFLUT_DEDUP_V845_SLOTS];
    uint32_t          fx_dedup_wh_v845[ZFLUT_DEDUP_V845_SLOTS];
    uint32_t          fx_dedup_pre_fp_v845[ZFLUT_DEDUP_V845_SLOTS];
    uint32_t          fx_dedup_ep_v845[ZFLUT_DEDUP_V845_SLOTS];
    uint32_t          fx_dedup_lut_cfg_v845[ZFLUT_DEDUP_V845_SLOTS];
    volatile uint64_t still_151_ticks[4];
    uint8_t           still_fe_s0_saved_recipe[344];

    /* V8.4.6: Per-stage Still FX microsecond telemetry */
    volatile uint32_t still_fx_last_us;
    volatile uint32_t still_fx_max_us;
    volatile uint32_t still_leak_last_us;
    volatile uint32_t still_grain_last_us;

    /* V8.4.9: 4-slot dedicated LiveView shadow display scanout pool (100% VSync-phase & ISP-DMA immune) */
    uint64_t          lv_shadow_nc_base;
    uint64_t          lv_shadow_wbwa_base;
    uint32_t          lv_shadow_slot_bytes;
    uint32_t          lv_shadow_slot_count;

    /* V8.5.1: Per-JPEG-engine 24MP telemetry (distinguishes JPEG0 3000ms vs JPEG1 1000ms hold times) */
    volatile uint32_t jpeg0_full_hits;
    volatile uint32_t jpeg0_full_max_us;
    volatile uint32_t jpeg1_full_hits;
    volatile uint32_t jpeg1_full_max_us;
    volatile uint64_t lut_job_t0_v851[ZFLUT_DEDUP_V845_SLOTS];

    /* V8.6.0: True 33^3 fused Still telemetry & runtime DCZID_EL0 cache */
    volatile uint32_t s33_still_hits;
    volatile uint32_t fused_still_hits;
    volatile uint32_t dczid_el0;

    /* V8.6.9: Nikon native Film Grain (PID 0x79, item 0x2d52) vtbl[3] hook */
    uint32_t          pad_v869;
    uint64_t          orig_native_grain_avail_va;

    /* V8.8.4: Route A (Stage-0 dynamic PC recipe) + Lightweight Route B (Post-LUT Midtone Gamma) */
    uint8_t   pc_base_preset;       /* 0=Neutral, 1=Standard, 2=Flat */
    int8_t    pc_contrast_q;        /* -12..+12 quarter-steps (-3.00..+3.00) */
    int8_t    pc_sat_q;             /* -12..+12 quarter-steps (-3.00..+3.00) */
    int8_t    pc_bright_q;          /* -6..+6 quarter-steps (-1.50..+1.50) */
    uint8_t   post_gamma_idx;       /* 0..10 -> 0.75..1.25 (default 5 = 1.00) */
    uint8_t   pc_recipe_active_idx; /* 0 or 1 ping-pong slot */
    uint8_t   pad_v884[2];
    uint8_t   pc_recipe_buf[2][344] __attribute__((aligned(64)));
    uint64_t  picker_evgs_v8[ZFLUT_PICKER_MAX_ROWS_V8];
    ZfMenuRow picker_rows_v8[ZFLUT_PICKER_MAX_ROWS_V8];
    uint16_t  tone_utf16_zh[4][24]; /* [0]=Contrast, [1]=Sat, [2]=Bright, [3]=Midtone Gamma */
    uint16_t  tone_utf16_en[4][24];

    /* V8.8.6: Adaptive 6-tier continuous-shutter guardrail */
    uint64_t  shutter_last_shot_ticks;
    uint32_t  shutter_guard_cuts;
    uint32_t  shutter_guard_pulses;
    uint32_t  shutter_guard_last_policy;
    uint32_t  shutter_guard_pad;
    uint64_t  shutter_inh_post_ticks;
    uint64_t  shutter_inh_set_ticks;
    uint32_t  shutter_cb_set;
    uint32_t  shutter_cb_clr;
    uint32_t  shutter_cb_last_held;
    uint64_t  orig_auto_bkt_avail_va;
    uint8_t   shutter_inj_pkt[56] __attribute__((aligned(8))); /* unused in r4; kept for layout stability */

    /* Look Tuning & Per-Slot .rcp Recipes */
    ZfLookTuning      tuning;
    uint32_t          tuning_pid_used;
    uint32_t          tuning_hash;
    volatile uint32_t rcp_dirty;
    uint32_t          active_slot_has_rcp;
    uint32_t          rcp_load_count;
    uint32_t          rcp_save_count;
    int32_t           rcp_last_rc;
    ZfMenuPt          tuning_pt;
    uint64_t          tuning_evgs[10];
    ZfMenuRow         tuning_rows[10];
    uint8_t           tuning_row_alt[10];
    uint8_t           tuning_pad[2];
    uint16_t          tuning_row_utf16[10][32];
    uint16_t          tuning_sum_utf16[16];
    char              last_saved_cfg_v886[384];

    /* V8.8.7: Live-View Tuning HUD state (Option B: LUT + Strength + 7 Look Tuning sliders + WB Kelvin) */
    volatile uint32_t live_hud_open;
    volatile uint32_t live_hud_row;        /* 0=LUT, 1=Strength, 2..8=Look Tuning 0..6, 9=WB Kelvin */
    volatile uint32_t live_hud_gen;
    volatile uint32_t hud_last_frame;
    volatile uint32_t hud_cleanup_ticks;
    volatile uint64_t edit_ticks, fit_end_ticks, hud_fit_preview;
    char              live_hud_text[48];
    struct {
        uint8_t  saved;        /* 1 = valid baseline captured in orig_* */
        uint8_t  applied;      /* 1 = active 5600K override owned for 22_Pacific_Mist.z8c */
        uint8_t  locked;       /* 1 = error occurred; automatic WB writes disabled */
        uint8_t  changed_mask; /* bit0 = 0x07000502 (mode), bit1 = 0x07000515 (kelvin) */
        uint8_t  last_op;      /* 0=NONE, 1=APPLY, 2=RESTORE, 3=SKIP */
        uint8_t  last_rc;      /* status/error enum */
        uint16_t target_k;     /* 0 = camera WB unchanged, else 2500..10000 */
        uint16_t applied_k;    /* active override Kelvin currently owned */
        uint16_t rcp_k;        /* Kelvin loaded from active slot .RCP */
        uint32_t orig_mode;
        uint32_t orig_auto;
        uint32_t orig_k;
        uint32_t rb_mode;
        uint32_t rb_auto;
        uint32_t rb_k;
        uint32_t apply_count;
        uint32_t restore_count;
        uint32_t skip_count;
        uint32_t error_count;
    } wb_r13;
} ZfPluginState;

_Static_assert(__builtin_offsetof(ZfPluginState, slots) == 0x260u, "slots offset mismatch");
_Static_assert(__builtin_offsetof(ZfPluginState, picker_pt) == 0x14e0u, "picker_pt offset mismatch");
_Static_assert(__builtin_offsetof(ZfPluginState, v5_inited) == 0x1cd0u, "v5_inited offset mismatch");
_Static_assert(__builtin_offsetof(ZfPluginState, osd_ttl) == 0x1d68u, "osd_ttl offset mismatch");
_Static_assert(__builtin_offsetof(ZfPluginState, dedup_lock) == 0x1e58u, "dedup_lock offset mismatch");
_Static_assert(__builtin_offsetof(ZfPluginState, orig_photo_refresh_va) == 0x6530u, "v64 offset mismatch");

extern ZfPluginState g_zf_plugin_state;

static inline ZfPluginState *zf_lut_state(void)
{
    return &g_zf_plugin_state;
}

/* Proven-cacheable (MAIR[3]=0xff WBWA) sync block immediately after ZfStubState
 * (0xa02816400..0xa028165ff, inside 8,944 B unused zero cave 0xa02816600..0xa028188f0).
 * Real Cortex-A53 silicon livelocks on LL/SC (ldxr/stxr/ldaxr/stlxr) in Non-Cacheable
 * ZF_BUF_ALLOC DRAM (MAIR[4]=0x44), so ALL atomic RMW locks/exchanges MUST live here! */
#define ZF_PLUGIN_SYNC_VA 0x0000000a02816600ull

typedef struct {
    Z8LutControl ctl;                        /* +0x00 (24 B) */
    volatile uint32_t v5_inited;             /* +0x18 */
    volatile uint32_t loader_lock;           /* +0x1c */
    volatile uint32_t dedup_lock;            /* +0x20 */
    volatile uint32_t lv_unit_busy[2];       /* +0x24 */
    volatile uint32_t lv_plane0_deferred[2]; /* +0x2c */
    volatile uint32_t ab_compare_held;       /* +0x34 */
    volatile int32_t  pending_slot_delta;    /* +0x38 */
    volatile int32_t  pending_strength_delta;/* +0x3c */
    volatile uint32_t capture_epoch;         /* +0x40 */
    volatile uint32_t pc_sync_pending;       /* +0x44 */
    volatile uint32_t lv3d_active;           /* +0x48: 1 = Mode 1 17^3 NEON 3D-LV active */
    volatile uint32_t lv3d_active_idx;       /* +0x4c: ping-pong slot 0 or 1 */
    volatile uint32_t lv3d_gen;              /* +0x50: non-zero monotonic generation */
    volatile uint32_t lv3d_reading_slot;     /* +0x54: 0=idle, 1=slot0 in use, 2=slot1 in use */

    /* V8.4.4/V8.4.5: Lock-free partitioned Still dedup, multi-reader LV3D & burst watchdog governor (WBWA!) */
    volatile uint32_t lv3d_ready;                                 /* 1 = 17^3 table baked for active LUT+strength */
    volatile uint32_t lv3d_readers[2];                            /* concurrent LV/JPEG0/JPEG1 reader refcount */
    volatile uint32_t still_151_seq;                              /* monotonic 151_start timestamp ring index */
    volatile uint32_t still_lut_done;                             /* completed Full-Res Still LUT count */
    volatile uint32_t still_fx_done;                              /* completed Full-Res Still FX count */
    volatile uint32_t still_in_flight;                            /* active concurrent Still LUT/FX workers */
    volatile uint32_t burst_fast_lut_hits;                        /* count of Still frames accelerated via 17^3 NEON */
    volatile uint32_t burst_fx_shed_hits;                         /* count of extreme-burst FX watchdog sheds */
    volatile uint32_t lut_dedup_seq[2];                           /* [0]=Full-Res, [1]=Sub-Res */
    volatile uint32_t fx_dedup_seq[2];                            /* [0]=Full-Res, [1]=Sub-Res */
    volatile uint32_t fx_cfg_gen;
    volatile uint32_t still_sc_busy[2];
    volatile uint32_t lut_dedup_cfg[ZFLUT_DEDUP_V845_SLOTS];
    volatile uint32_t lut_dedup_post_fp[ZFLUT_DEDUP_V845_SLOTS];
    /* R3: all exclusive accesses, including legacy ISP/OSD/PNG guards,
     * share this 512-byte WBWA block. Keep downstream offsets stable. */
    volatile uint32_t lv_s0_in_use, still_s0_in_use, still_fe_s0_in_use;
    volatile uint32_t lv_curve_in_use, irq_flush_armed, lv_pending_flush_valid;
    volatile uint8_t slot_entered[9], reserved_slot[3];
    volatile uint32_t badge_busy, pipe_busy, fx_frame_seq;
    volatile uint32_t png_magic, png_before_calls, png_after_calls, png_matched_calls;
    volatile uint32_t png_paired_after, png_replaced_calls, png_passthru_after;
    volatile uint32_t png_overflow_skips, png_invalid_before, png_active_count, png_max_depth_seen;
    volatile uint32_t png_slot[8];
    volatile uint32_t control_job;

    /* V8.4.6: Real-time Still deadline timestamps, fast-grain counter & atomic leak-seed lock */
    volatile uint64_t still_job_t0[2];       /* [0]=Full-Res >=2000, [1]=Sub-Res <2000 */
    volatile uint32_t burst_fast_grain_hits;
    volatile uint32_t leak_seed_lock;

    /* V8.4.7: Per-epoch done dedup, 4 MiB cache trylock, dedicated Still LV3D scratch & telemetry */
    volatile uint32_t lut_cache_lock;
    volatile uint32_t still_lut_done_ep;
    volatile uint32_t still_fx_done_ep;
    volatile uint32_t still_lv3d_busy[2];
    volatile uint32_t burst_cache_fallback_hits;
    volatile uint32_t dedup_wait_hits;
    volatile uint32_t still_part_in_flight[2]; /* [0]=Full-Res >=2000, [1]=Sub-Res <2000 active workers */

    /* V8.8.6: Adaptive 6-tier continuous-shutter guardrail (WBWA atomics) */
    volatile uint32_t shutter_inh_seq;
    volatile uint32_t shutter_phys_sw2;
    volatile uint32_t shutter_gate_active;
    volatile uint32_t shutter_inh_want;
    volatile uint32_t shutter_inh_applied;
    volatile uint32_t shutter_inh_dirty;

    /* One WBWA transaction claims all controls. No RMW in plugin DRAM. */
    volatile uint32_t hud_dirty;
    volatile uint64_t edits;
} ZfPluginSync;

_Static_assert(sizeof(ZfPluginSync) <= 512u, "ZfPluginSync exceeds 512B WBWA cave");

static inline ZfPluginSync *zf_sync(void)
{
    return (ZfPluginSync *)(uintptr_t)ZF_PLUGIN_SYNC_VA;
}

/* Only plain load/store metadata occupies the unused tail of the PNG WBWA slot. */
typedef struct {
    volatile uint32_t fx_dedup_cfg[ZFLUT_DEDUP_V845_SLOTS];
    volatile uint32_t fx_dedup_post_fp[ZFLUT_DEDUP_V845_SLOTS];
} ZfFxDedup;
_Static_assert(sizeof(ZfPngServiceState) + sizeof(ZfFxDedup) <= ZF_PNG_SERVICE_RAM_SIZE, "PNG tail overflow");
_Static_assert(ZF_PNG_MAX_ACTIVE_CALLS == 8u, "PNG guard count");
static inline ZfFxDedup *zf_fx_dedup(void)
{
    return (ZfFxDedup *)(uintptr_t)(ZF_PNG_SERVICE_RAM_VA + sizeof(ZfPngServiceState));
}

/* Plugin internal exports */
void zf_lut_on_151_start(const void *engine);
void zf_record_still_capture_start(void);
void zf_lut_on_jpeg_encode(const void *local_desc);
uint32_t zf_still_burst_tier(uint32_t w, uint32_t is_fx_stage);
uint32_t zf_still_grain_preempt_mode(uint32_t w);
void *zf_lut_on_raw_mcu(const void *raw_52b, void *filtered_52b);
void zf_lut_str_lookup_c(uint32_t lang_id, uint32_t str_id,
                         const uint16_t **out_ptr, uint32_t *out_len);

uint32_t zf_lut_scan_cards(void);
int32_t zf_lut_select_slot(uint32_t slot_1based);
void zf_lut_set_strength(uint32_t pct);
void zf_lut_cycle_strength_menu(void);
void zf_lut_cycle_pc_base(void);
void zf_lut_cycle_pc_contrast(void);
void zf_lut_cycle_pc_sat(void);
void zf_lut_cycle_pc_bright(void);
void zf_lut_cycle_post_gamma(void);
void zf_lut_cycle_shortcut_mode(void);
void zf_lut_toggle_lv_mode(void);
void zf_lut_toggle_cfg_readonly(void);
void zf_lut_save_config_now(void);
void zf_lut_save_cache_now(void);
void zf_lut_mark_cfg_dirty(void);
void zf_lut_mark_rcp_dirty(void);
void zf_lut_tuning_cycle_row(uint32_t row_idx);
void zf_lut_tuning_reset_all(void);
void zf_lut_tuning_format_all(void);
int  zf_lut_get_live_hud_info(uint32_t *out_gen, char *out_text, uint32_t out_cap);
int32_t zf_lut_export_diag_log(void);
void zf_lut_ensure_defaults(void);
void zf_lut_refresh_summary(void);
void zf_lut_rebuild_picker_rows(void);
void zf_lut_sync_leak_picker_rows(void);
void zf_lut_attach_native_menu(void);
int  zf_lut_is_pc_locked(void);
void zf_lut_sync_pc_exclusivity(void);
uint64_t zf_fw_call2_tramp(uint64_t fn_va, uint64_t a0, uint64_t a1);
uint32_t zf_str_append(char *dst, uint32_t pos, uint32_t cap, const char *s);
uint32_t zf_append_u64_dec(char *dst, uint32_t pos, uint32_t cap, uint64_t v);

#endif
