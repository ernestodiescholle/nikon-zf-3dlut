/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ZF_ISP_MIPU_H
#define ZF_ISP_MIPU_H

#include <stdint.h>
#include "z8_lut_host.h"
#include "zf_isp_mipu_addrs.h"

#define ZF_ISP_MIPU_MAGIC         0x5A464D50u /* "ZFMP" */
#define ZF_ISP_MIPU_VERSION       3u

#define ZF_MIPU_GRADE_VALID       (1u << 0)
#define ZF_MIPU_GRADE_MONO        (1u << 1)

#define ZF_MIPU_SNAP_RGB65        (1u << 0)
#define ZF_MIPU_SNAP_CPXS         (1u << 1)
#define ZF_MIPU_SNAP_CPXS_B0      (1u << 2)

#define ZF_MIPU_LV_EN_OFF         0u
#define ZF_MIPU_LV_EN_GRADE       1u
#define ZF_MIPU_LV_EN_S0_ONLY     2u

#define ZF_MIPU_STILL_EN_RGB65    (1u << 0)
#define ZF_MIPU_STILL_EN_CPXS     (1u << 1)
#define ZF_MIPU_STILL_EN_M1       (1u << 2)
#define ZF_MIPU_STILL_EN_FE       (1u << 3)
#define ZF_MIPU_STILL_EN_BE       (1u << 4)
#define ZF_MIPU_STILL_EN_S0_ONLY  (1u << 5)
#define ZF_MIPU_STILL_EN_ALL      (ZF_MIPU_STILL_EN_RGB65 | ZF_MIPU_STILL_EN_CPXS | \
                                   ZF_MIPU_STILL_EN_M1 | ZF_MIPU_STILL_EN_FE | ZF_MIPU_STILL_EN_BE)

#define ZF_MIPU_FIT_WORK_BYTES    16384u

/* 800-byte EXPEED 7 MIPU 2A hardware grade */
typedef struct {
    int16_t  cmat[9];
    uint16_t _pad0;
    uint16_t rgb65[3][ZF_MIPU_S2_RGB65_POINTS];
    uint16_t _pad1;
    int16_t  cpxs[ZF_MIPU_S2_CPXS_ROWS][ZF_MIPU_S2_CPXS_SECTORS];
    uint32_t flags;
} ZfMipuGrade;

_Static_assert(sizeof(ZfMipuGrade) == 800u, "ZfMipuGrade must be 800 bytes");

/* 792-byte per-pipe stock snapshot */
typedef struct {
    uint32_t snap_flags;
    uint32_t applied_gen;
    uint32_t was_applied;
    uint32_t _pad0;
    uint16_t stock_rgb65[3][ZF_MIPU_S2_RGB65_POINTS];
    uint16_t _pad1;
    int16_t  stock_cpxs[ZF_MIPU_S2_CPXS_ROWS][ZF_MIPU_S2_CPXS_SECTORS];
} ZfMipuPipeSnap;

_Static_assert(sizeof(ZfMipuPipeSnap) == 792u, "ZfMipuPipeSnap must be 792 bytes");

/* WBWA-cacheable MIPU driver state in 0x0A02816800 (zero alloc, safe for LL/SC!) */
typedef struct {
    uint32_t magic;
    uint32_t version;
    volatile uint32_t active;
    volatile uint32_t grade_gen;
    volatile uint32_t still_enable;
    volatile uint32_t iso_mask; /* bit0=RGB65, bit1=CPXS, bit2=M1 (default 7) */
    volatile uint32_t lv_is_photo;
    volatile uint32_t lv_mode_raw;
    volatile uint32_t lv_s0_ok;
    volatile uint32_t still_s0_ok;
    volatile uint32_t lv_s0_in_use;
    volatile uint32_t still_s0_in_use;
    volatile uint32_t lv_npc_last_gen;
    volatile uint32_t still_npc_last_gen;
    volatile uint32_t native_pc_gen;
    uint64_t native_pc_recipe_va;

    /* Telemetry */
    volatile uint32_t lv_s0_inject_count;
    volatile uint32_t lv_s1_apply_count;
    volatile uint32_t lv_s2_apply_count;
    volatile uint32_t lv_restore_count;
    volatile uint32_t still_s0_inject_count;
    volatile uint32_t still_fe_s1_hits;
    volatile uint32_t still_fe_s2_hits;
    volatile uint32_t still_be_s1_hits;
    volatile uint32_t still_be_s2_hits;
    volatile uint32_t still_s1_apply_count;
    volatile uint32_t still_s2_apply_count;
    volatile uint32_t still_restore_count;
    volatile uint32_t still_bypass_count;
    volatile uint32_t still_last_cat;
    volatile uint32_t still_last_heif;
    volatile uint32_t still_last_flags;
    volatile uint32_t npc_bypass_count;
    volatile uint32_t slot_hits[9];
    volatile uint32_t last_disp_va;
    volatile uint32_t lv_modes_seen;
    volatile uint32_t still_s0_fail;
    volatile uint64_t still_s0_r;
    volatile uint64_t still_s0_m;
    volatile uint64_t still_s2_out;
    volatile uint32_t lv_m1_diag;
    volatile uint32_t lv_m1_r0sum;
    volatile uint32_t still_m1_diag;
    volatile uint32_t still_m1_r0sum;
    volatile uint32_t still_apply_flags;   /* fw_rgb | (fw_cpxs<<1) | (snap_flags<<4) | (cur_gen<<8) */
    volatile uint32_t lv_apply_flags;      /* fw_rgb | (fw_cpxs<<1) | (snap_flags<<4) */
    volatile uint32_t still_out_rgb0;      /* R[0]  | (G[0]  << 16) */
    volatile uint32_t still_out_rgb0b_32r; /* B[0]  | (R[32] << 16) */
    volatile uint32_t still_out_rgb32gb;   /* G[32] | (B[32] << 16) */
    volatile int16_t  still_out_cpxs_s0[6];
    volatile int16_t  still_out_cpxs_s11[6];
    volatile uint32_t still_s2_flg_bits;   /* 22-bit mask of Nikon s2_flg[0..21] != 0 before our write */
    volatile uint16_t still_out_r5[5];     /* Written RGB65[R] at k={0,8,16,32,48} */
    volatile uint16_t still_out_g5[5];     /* Written RGB65[G] at k={0,8,16,32,48} */
    volatile uint16_t still_out_b5[5];     /* Written RGB65[B] at k={0,8,16,32,48} */
    volatile uint16_t still_sat65[5];      /* s2_col+0xB64 at k={0,16,32,48,64} */
    volatile uint16_t still_r15[5];        /* s2_col+0xBE6 at idx={0,64,128,192,228} */
    volatile uint16_t still_t1[6];         /* s2_col+0x2084 (257-pt Tone1) at idx={0,32,64,128,192,256} */
    volatile uint16_t still_t2[6];         /* s2_col+0x2A8E (257-pt Tone2) at idx={0,32,64,128,192,256} */

    volatile uint32_t lv_s0_last_state;    /* 0=native/bypass, else (native_pc_gen & 0x7fffffffu) | 0x80000000u */
    volatile uint32_t lv_s0_frame_gen;     /* Stage-0 native_pc_gen active on THIS LV frame (0 if uninjected) */
    volatile uint32_t lv_init_reset_count; /* count of ZF_LV_INIT_DONE_VA=0 full-LV-rebuild triggers */
    volatile uint32_t lv_init_need_rearm;       /* 1 = LV_S0 cleared ZF_LV_INIT_DONE_VA; LV_S2 must restore to 1 & flush static HW */
    volatile uint32_t lv_static_hw_flush_count; /* count of 62-table static MIPU MMIO flushes performed */
    volatile uint32_t hooks_armed;
    volatile uint32_t lv_upload_hook_attached;
    volatile uint32_t lv_upload_hook_hits;
    volatile uint32_t lv_s2_cur_seq;
    volatile uint32_t lv_pending_flush_valid;
    volatile uint32_t lv_pending_flush_seq;
    volatile uint64_t lv_pending_flush_out_s2;
    volatile uint32_t irq_flush_armed;
    volatile uint32_t irq_flush_ch;
    volatile uint64_t irq_flush_out_s2;
    volatile uint64_t irq_flush_hw_obj;
    volatile uint64_t irq_flush_chan;
    volatile uint32_t lv_irq_flush_count;
    volatile uint32_t lv_pre_flush_count;
    volatile uint32_t lv_fallback_flush_count;
    volatile uint8_t  slot_entered[9];
    uint8_t           _pad_slot_entered[3];
    volatile uint32_t lv_s2_flg_bits;      /* cumulative OR of 22-bit s2_flg[0..21] seen in LV_S2 */
    volatile uint16_t lv_sat65[5];         /* LV s2_col+0xB64 at k={0,16,32,48,64} */
    volatile uint16_t lv_r15[5];           /* LV s2_col+0xBE6 at idx={0,64,128,192,228} */
    volatile uint16_t lv_t1[6];            /* LV s2_col+0x2084 at idx={0,32,64,128,192,256} */
    volatile uint16_t lv_t2[6];            /* LV s2_col+0x2A8E at idx={0,32,64,128,192,256} */

    volatile uint32_t lv_enable;
    volatile uint32_t grade_active_idx;
    volatile uint32_t grade_seq;
    ZfMipuGrade    grade_slots[2];
    ZfMipuPipeSnap lv_pipe;
    ZfMipuPipeSnap still_pipe;
    uint8_t        lv_s0_saved_recipe[ZF_PC_RECIPE_SIZE];
    uint8_t        still_s0_saved_recipe[ZF_PC_RECIPE_SIZE];

    /* V8.4.4: Lock-free refcounted lv_meta Stage-0/Stage-2 sharing (LV vs STILL_FE) & FE/BE isolation */
    volatile uint32_t still_fe_s0_ok;
    volatile uint32_t still_fe_npc_last_gen;
    volatile uint32_t lv_curve_in_use;
    volatile uint32_t still_fe_s0_in_use;
    volatile uint64_t lv_s0_target_va;
    volatile uint64_t lv_curve_target_va;
    volatile uint64_t lv_saved_curve_ptr;
} ZfMipuRam;

_Static_assert(sizeof(ZfMipuRam) <= ZF_MIPU_RAM_SIZE, "ZfMipuRam exceeds 4608 B");

static inline volatile ZfMipuRam *zf_mipu_ram(void)
{
    return (volatile ZfMipuRam *)(uintptr_t)ZF_MIPU_RAM_VA;
}

void zf_isp_mipu_init(void);
void zf_isp_mipu_attach_lv_upload_hooks(void);
void zf_isp_mipu_arm_hooks(void);
void zf_isp_mipu_set_grade(const ZfMipuGrade *grade, const uint8_t *neutral_recipe,
                           uint32_t lv_enable, uint32_t still_mask, uint32_t iso_mask);
void zf_isp_mipu_set_still_mask(uint32_t still_mask);
void zf_isp_mipu_clear(void);

void zf_mipu_on_before(uint32_t slot, uint64_t *regs);
void zf_mipu_on_after(uint32_t slot, uint64_t *regs);

/* Implemented in zf_plugin_main.c: lightweight 60 Hz LV tick for Fn+Dial / AB / CFG flush */
void zf_lut_lv_tick(void);

/* Implemented in zf_fp_tramp.S -> zf_mipu_fit.c (hardware scalar FP, callee-saved) */
void zf_mipu_fit_tramp(const Z8Cube *cube, uint32_t strength_pct, ZfMipuGrade *out_grade, void *work_buf);
void zf_mipu_fit_from_cube_fp(const Z8Cube *cube, uint32_t strength_pct, ZfMipuGrade *out_grade, void *work_buf);

#endif /* ZF_ISP_MIPU_H */
