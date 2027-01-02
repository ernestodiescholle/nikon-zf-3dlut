/* SPDX-License-Identifier: GPL-3.0-only */
/* Nikon Zf (C3.01 / zf-mods 03.01.02) EXPEED 7 ISP MIPU_LV & MIPU Still Capture
 * Hardware Color Pipeline Driver (V7.0, Dual-Hardware Scheme A2).
 * Ported from Wayne-u/z52-fxcore z52_isp_mipu.c + z52_isp_mipu_still.c with
 * disassembly-verified Zf C3.01 offsets:
 *   - LV metadata: lv_obj + 0xAA8, recipe +0x3B0, curve_ptr +0x4D0
 *   - LV photo/video gate: lv_obj + 0x10 (<5 Photo LV, >=5 Video/Log LV)
 *   - DISP VA state: 0x0A02F76370 (0/1=LV, 2=Menu, 3=Playback)
 *   - MIPU data at 0x0A02816800, exclusive guards in ZfPluginSync. */
#include "zf_isp_mipu.h"
#include "zf_plugin_state.h"
#include "zf_png_service.h"
#include "zf_photo_fx.h"

_Static_assert(ZF_MIPU_LV_S2_IN_SLICE_OFF == ZF_MIPU_LV_S2_IN_GATE_OFF + 4u,
               "LV S2 slice_id must be gate_off + 4");

static const uint16_t k_cpxs0_col_offs[ZF_MIPU_S2_CPXS_ROWS] = {
    ZF_MIPU_S2_CPXS0_A_OFF, ZF_MIPU_S2_CPXS0_B_OFF, ZF_MIPU_S2_CPXS0_C_OFF,
    ZF_MIPU_S2_CPXS0_D_OFF, ZF_MIPU_S2_CPXS0_E_OFF, ZF_MIPU_S2_CPXS0_F_OFF,
};
static const uint8_t k_cpxs0_flg_idx[ZF_MIPU_S2_CPXS_ROWS] = {
    ZF_MIPU_FLG_CPXS0_A, ZF_MIPU_FLG_CPXS0_B, ZF_MIPU_FLG_CPXS0_C,
    ZF_MIPU_FLG_CPXS0_D, ZF_MIPU_FLG_CPXS0_E, ZF_MIPU_FLG_CPXS0_F,
};
static const uint16_t k_cpxs_col_offs[ZF_MIPU_S2_CPXS_ROWS] = {
    ZF_MIPU_S2_CPXS_A_OFF, ZF_MIPU_S2_CPXS_B_OFF, ZF_MIPU_S2_CPXS_C_OFF,
    ZF_MIPU_S2_CPXS_D_OFF, ZF_MIPU_S2_CPXS_E_OFF, ZF_MIPU_S2_CPXS_F_OFF,
};
static const uint8_t k_cpxs_flg_idx[ZF_MIPU_S2_CPXS_ROWS] = {
    ZF_MIPU_FLG_CPXS_A, ZF_MIPU_FLG_CPXS_B, ZF_MIPU_FLG_CPXS_C,
    ZF_MIPU_FLG_CPXS_D, ZF_MIPU_FLG_CPXS_E, ZF_MIPU_FLG_CPXS_F,
};
/* Verified Nikon Zf EXPEED 7 CPXS centered 8-9-7-8 quadrant bijection (CCW -> HW sector). */
static const uint8_t k_cpxs_ccw_to_hw[ZF_MIPU_S2_CPXS_SECTORS] = {
     8u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, /* m= 0.. 7: theta =   0.00.. 78.75 deg (+Cb, +Cr) */
    24u, 23u, 22u, 21u, 20u, 19u, 18u, 17u, /* m= 8..15: theta =  90.00..168.75 deg (-Cb, +Cr) */
     0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u, /* m=16..23: theta = 180.00..258.75 deg (-Cb, -Cr) */
    16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u, /* m=24..31: theta = 270.00..348.75 deg (+Cb, -Cr) */
};
/* Centered boundary rays (m - 0.5) * pi/16 in Q14 (pure integer, zero FP/SIMD). */
static const int16_t k_cpxs_ray_cos_q14[ZF_MIPU_S2_CPXS_SECTORS] = {
     16305,  16305,  15679,  14449,  12665,  10394,   7723,   4756,
      1606,  -1606,  -4756,  -7723, -10394, -12665, -14449, -15679,
    -16305, -16305, -15679, -14449, -12665, -10394,  -7723,  -4756,
     -1606,   1606,   4756,   7723,  10394,  12665,  14449,  15679,
};
static const int16_t k_cpxs_ray_sin_q14[ZF_MIPU_S2_CPXS_SECTORS] = {
     -1606,   1606,   4756,   7723,  10394,  12665,  14449,  15679,
     16305,  16305,  15679,  14449,  12665,  10394,   7723,   4756,
      1606,  -1606,  -4756,  -7723, -10394, -12665, -14449, -15679,
    -16305, -16305, -15679, -14449, -12665, -10394,  -7723,  -4756,
};
#define ZF_CPXS_INV_DET_Q12 20995LL
/* Bank-0 CPXS stock snapshot kept in .bss to preserve ZfMipuPipeSnap == 792 B (idx: 0=LV, 1=Still). */
static int16_t g_stock_cpxs_b0[2][ZF_MIPU_S2_CPXS_ROWS][ZF_MIPU_S2_CPXS_SECTORS];
static const uint16_t k_rgb65_col_offs[3] = {
    ZF_MIPU_S2_RGB65_R_OFF, ZF_MIPU_S2_RGB65_G_OFF, ZF_MIPU_S2_RGB65_B_OFF,
};
static const uint8_t k_rgb65_flg_idx[3] = {
    ZF_MIPU_FLG_RGB65_R, ZF_MIPU_FLG_RGB65_G, ZF_MIPU_FLG_RGB65_B,
};

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline uint32_t next_non_zero_gen31(uint32_t g)
{
    uint32_t n = (g + 1u) & 0x7fffffffu;
    return (n != 0u) ? n : 1u;
}

static inline uint64_t zf_mipu_at_s1e1r(uint64_t va)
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

static int zf_mipu_ptr_valid(uint64_t ptr, uint64_t len)
{
    uint64_t par0, par1;
    if (ptr == 0ull || (ptr & 3ull) != 0ull || len == 0ull) {
        return 0;
    }
    if (ptr < 0x0000000800000000ull || ptr >= 0x0000001000000000ull ||
        len > (0x0000001000000000ull - ptr)) {
        return 0;
    }
    par0 = zf_mipu_at_s1e1r(ptr);
    par1 = zf_mipu_at_s1e1r(ptr + len - 1ull);
    if (((par0 | par1) & 1ull) != 0ull) {
        return 0;
    }
    /* Reject Device memory (PAR_EL1.ATTR == 0x00) */
    if (((par0 >> 56) & 0xffu) == 0u) {
        return 0;
    }
    return 1;
}

static int zf_mipu_mmio_valid(uint64_t ptr, uint64_t len)
{
    uint64_t par0, par1;
    if (ptr == 0ull || (ptr & 3ull) != 0ull || len == 0ull) {
        return 0;
    }
    par0 = zf_mipu_at_s1e1r(ptr);
    par1 = zf_mipu_at_s1e1r(ptr + len - 1ull);
    return (((par0 | par1) & 1ull) == 0ull);
}

typedef struct {
    uint32_t fn_va;
    uint16_t off;
    uint8_t  argc;  /* 2: (hw, ptr); 3: (hw, a1, ptr); 4: (hw, a1, a2, ptr) */
    uint8_t  flags; /* bit0: 0=out_s2, 1=s2_col; bits[2:1]=a1; bits[4:3]=a2 */
} ZfMipuStaticWr;

static const ZfMipuStaticWr k_lv_static_writers[62] = {
    /* 3 pre-s2_col (flags = 0, argc = 2) */
    {0x40c10dc4u, 0x0108u, 2u, 0u},
    {0x40c10e04u, 0x0350u, 2u, 0u},
    {0x40c10e54u, 0x0592u, 2u, 0u},

    /* 52 s2_col (bit0 = 1) */
    {0x40c116f8u, 0x0382u, 3u, 1u | (0u << 1)},
    {0x40c116f8u, 0x03c2u, 3u, 1u | (1u << 1)},
    {0x40c1174cu, 0x0402u, 3u, 1u | (0u << 1)},
    {0x40c1174cu, 0x0442u, 3u, 1u | (1u << 1)},
    {0x40c117a0u, 0x0482u, 3u, 1u | (0u << 1)},
    {0x40c117a0u, 0x04c2u, 3u, 1u | (1u << 1)},
    {0x40c117f4u, 0x0502u, 3u, 1u | (0u << 1)},
    {0x40c117f4u, 0x0542u, 3u, 1u | (1u << 1)},
    {0x40c11848u, 0x0582u, 2u, 1u},
    {0x40c1188cu, 0x05c2u, 3u, 1u | (0u << 1)},
    {0x40c1188cu, 0x0604u, 3u, 1u | (1u << 1)},
    {0x40c11904u, 0x0646u, 3u, 1u | (0u << 1)},
    {0x40c11904u, 0x0688u, 3u, 1u | (1u << 1)},
    {0x40c1197cu, 0x06cau, 3u, 1u | (0u << 1)},
    {0x40c1197cu, 0x070cu, 3u, 1u | (1u << 1)},
    {0x40c119f4u, 0x074eu, 3u, 1u | (0u << 1)},
    {0x40c119f4u, 0x0790u, 3u, 1u | (1u << 1)},
    {0x40c11a6cu, 0x07d2u, 2u, 1u},
    {0x40c11abcu, 0x0814u, 2u, 1u},
    {0x40c11b0cu, 0x0856u, 2u, 1u},
    {0x40c11b5cu, 0x0898u, 2u, 1u},
    {0x40c11bacu, 0x08dau, 2u, 1u},
    {0x40c11bfcu, 0x095cu, 2u, 1u},
    {0x40c11c4cu, 0x099eu, 2u, 1u},
    {0x40c11d64u, 0x0be6u, 4u, 1u | (0u << 1) | (0u << 3)},
    {0x40c11d64u, 0x0db0u, 4u, 1u | (1u << 1) | (0u << 3)},
    {0x40c11d64u, 0x0f7au, 4u, 1u | (0u << 1) | (1u << 3)},
    {0x40c11d64u, 0x1144u, 4u, 1u | (1u << 1) | (1u << 3)},
    {0x40c11d64u, 0x130eu, 4u, 1u | (0u << 1) | (2u << 3)},
    {0x40c11d64u, 0x14d8u, 4u, 1u | (1u << 1) | (2u << 3)},
    {0x40c11e18u, 0x16a2u, 2u, 1u},
    {0x40c11e6cu, 0x186cu, 2u, 1u},
    {0x40c11ec0u, 0x196eu, 3u, 1u | (0u << 1)},
    {0x40c11ec0u, 0x19f0u, 3u, 1u | (1u << 1)},
    {0x40c11f38u, 0x1a72u, 3u, 1u | (0u << 1)},
    {0x40c11f38u, 0x1af4u, 3u, 1u | (1u << 1)},
    {0x40c11fb0u, 0x1b76u, 3u, 1u | (0u << 1)},
    {0x40c11fb0u, 0x1bf8u, 3u, 1u | (1u << 1)},
    {0x40c12028u, 0x1c7au, 3u, 1u | (0u << 1)},
    {0x40c12028u, 0x1cfcu, 3u, 1u | (1u << 1)},
    {0x40c120a0u, 0x1d7eu, 2u, 1u},
    {0x40c120f4u, 0x1e80u, 2u, 1u},
    {0x40c12148u, 0x1f82u, 2u, 1u},
    {0x40c12214u, 0x2188u, 2u, 1u},
    {0x40c12268u, 0x2286u, 3u, 1u | (0u << 1)},
    {0x40c12268u, 0x2488u, 3u, 1u | (1u << 1)},
    {0x40c122e0u, 0x268au, 3u, 1u | (0u << 1)},
    {0x40c122e0u, 0x288cu, 3u, 1u | (1u << 1)},
    {0x40c123d0u, 0x2b92u, 2u, 1u},
    {0x40c12424u, 0x2c90u, 3u, 1u | (0u << 1)},
    {0x40c12424u, 0x2d12u, 3u, 1u | (1u << 1)},
    {0x40c1249cu, 0x2d94u, 2u, 1u},

    /* 7 post-s2_col (flags = 0, argc = 2) */
    {0x40c13098u, 0x369eu, 2u, 0u},
    {0x40c130e8u, 0x36dfu, 2u, 0u},
    {0x40c13138u, 0x3720u, 2u, 0u},
    {0x40c13188u, 0x3741u, 2u, 0u},
    {0x40c131d8u, 0x3762u, 2u, 0u},
    {0x40c13228u, 0x3783u, 2u, 0u},
    {0x40c13278u, 0x37a4u, 2u, 0u},
};

_Static_assert(sizeof(k_lv_static_writers) / sizeof(k_lv_static_writers[0]) == 62u,
               "expected 62 static writers");

static const uint64_t k_lv_upload_slots[6] = {
    ZF_MIPU_LV_UPLOAD_TBL_SLOT0_VA,
    ZF_MIPU_LV_UPLOAD_TBL_SLOT1_VA,
    ZF_MIPU_LV_UPLOAD_TBL_SLOT2_VA,
    ZF_MIPU_LV_UPLOAD_TBL_SLOT3_VA,
    ZF_MIPU_LV_UPLOAD_TBL_SLOT4_VA,
    ZF_MIPU_LV_UPLOAD_TBL_SLOT5_VA,
};

/* Pure-leaf MMIO writer loop (ZERO at s1e1r / PAR_EL1 access — safe in IRQ context!) */
static void __attribute__((noinline)) mipu_write_62_static_tables(uint64_t hw_obj, uint64_t out_s2)
{
    typedef void (*wr2_fn)(void *, const void *);
    typedef void (*wr3_fn)(void *, uint32_t, const void *);
    typedef void (*wr4_fn)(void *, uint32_t, uint32_t, const void *);
    uint64_t s2_col = out_s2 + (uint64_t)ZF_MIPU_S2_LV_COL_OFF;
    for (uint32_t i = 0u; i < 62u; ++i) {
        const ZfMipuStaticWr *w = &k_lv_static_writers[i];
        const void *src = (const void *)(uintptr_t)(((w->flags & 1u) ? s2_col : out_s2) + (uint64_t)w->off);
        uint32_t a1 = (uint32_t)((w->flags >> 1) & 3u);
        uint32_t a2 = (uint32_t)((w->flags >> 3) & 3u);
        if (w->argc == 2u) {
            ((wr2_fn)(uintptr_t)w->fn_va)((void *)(uintptr_t)hw_obj, src);
        } else if (w->argc == 3u) {
            ((wr3_fn)(uintptr_t)w->fn_va)((void *)(uintptr_t)hw_obj, a1, src);
        } else {
            ((wr4_fn)(uintptr_t)w->fn_va)((void *)(uintptr_t)hw_obj, a1, a2, src);
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

/* Task-context only: validates chan, shadow selector, hw_obj, and MMIO range via at s1e1r. */
static uint64_t __attribute__((noinline)) mipu_resolve_and_validate_hw_obj(uint32_t ch, uint64_t *out_chan)
{
    uint64_t chan, hw_obj, mmio;
    uint32_t use_sh;
    if (out_chan) *out_chan = 0ull;
    if (ch >= 2u) return 0ull;
    chan = ZF_MIPU_LV_CHAN_TBL_VA + (uint64_t)ch * ZF_MIPU_LV_CHAN_STRIDE;
    if (!zf_mipu_ptr_valid(chan, 64ull) ||
        *(const volatile uint8_t *)(uintptr_t)(chan + 1ull) == 0u) {
        return 0ull;
    }
    if (!zf_mipu_ptr_valid(ZF_MIPU_HW_SHADOW_SEL_VA + (uint64_t)ch * 4ull, 4ull) ||
        !zf_mipu_ptr_valid(ZF_MIPU_HW_OBJ_TBL_VA + (uint64_t)ch * 8ull, 8ull)) {
        return 0ull;
    }
    use_sh = *(const volatile uint32_t *)(uintptr_t)(ZF_MIPU_HW_SHADOW_SEL_VA + (uint64_t)ch * 4ull);
    hw_obj = (use_sh == 1u)
        ? (ch == 0u ? ZF_MIPU_HW_SHADOW_CH0_VA : ZF_MIPU_HW_SHADOW_CH1_VA)
        : *(const volatile uint64_t *)(uintptr_t)(ZF_MIPU_HW_OBJ_TBL_VA + (uint64_t)ch * 8ull);
    if (!zf_mipu_ptr_valid(hw_obj, 16ull)) {
        return 0ull;
    }
    mmio = *(const volatile uint64_t *)(uintptr_t)(hw_obj + 8ull);
    if (!zf_mipu_mmio_valid(mmio, 0x6800ull)) {
        return 0ull;
    }
    if (out_chan) *out_chan = chan;
    return hw_obj;
}

static void __attribute__((noinline)) mipu_lv_flush_static_hw_tables_ch(
    volatile ZfMipuRam *st, uint32_t ch, uint64_t out_s2)
{
    uint64_t chan;
    if (ch >= 2u || !zf_mipu_ptr_valid(out_s2, ZF_MIPU_S2_LV_MIN_BYTES)) {
        return;
    }
    chan = ZF_MIPU_LV_CHAN_TBL_VA + (uint64_t)ch * ZF_MIPU_LV_CHAN_STRIDE;
    if (!zf_mipu_ptr_valid(chan, 64ull) ||
        *(const volatile uint8_t *)(uintptr_t)(chan + 1ull) == 0u) {
        return;
    }
    (void)zf_fw_call2_tramp(ZF_MIPU_LV_MUTEX_LOCK_VA, chan + 4ull, 0ull);
    {
        uint64_t hw_obj = mipu_resolve_and_validate_hw_obj(ch, (uint64_t *)0);
        if (hw_obj != 0ull) {
            mipu_write_62_static_tables(hw_obj, out_s2);
            st->lv_static_hw_flush_count = st->lv_static_hw_flush_count + 1u;
        }
    }
    (void)zf_fw_call2_tramp(ZF_MIPU_LV_MUTEX_UNLOCK_VA, chan + 4ull, 0ull);
}

static void __attribute__((noinline)) mipu_lv_flush_static_hw_tables(volatile ZfMipuRam *st, uint64_t out_s2)
{
    if (!zf_mipu_ptr_valid(out_s2, ZF_MIPU_S2_LV_MIN_BYTES)) {
        return;
    }
    for (uint32_t ch = 0u; ch < 2u; ++ch) {
        mipu_lv_flush_static_hw_tables_ch(st, ch, out_s2);
    }
}

/* IRQ-context helper: ZERO at s1e1r / PAR_EL1, ZERO mutex, ZERO FP/SIMD, ZERO x18! */
static void __attribute__((noinline)) mipu_eof_irq_try_flush(uint32_t ch)
{
    volatile ZfMipuRam *st = zf_mipu_ram();
    uint64_t out_s2, hw_obj, chan, live_hw_obj;
    uint32_t use_sh;

    if (__atomic_load_n(&zf_sync()->irq_flush_armed, __ATOMIC_ACQUIRE) == 0u) {
        return;
    }
    if (st->irq_flush_ch != ch) {
        return;
    }
    if (__atomic_exchange_n(&zf_sync()->irq_flush_armed, 0u, __ATOMIC_ACQ_REL) == 0u) {
        return;
    }
    out_s2 = st->irq_flush_out_s2;
    hw_obj = st->irq_flush_hw_obj;
    chan   = st->irq_flush_chan;
    if (chan == 0ull || hw_obj == 0ull || out_s2 == 0ull ||
        *(const volatile uint8_t *)(uintptr_t)(chan + 1ull) == 0u) {
        st->lv_s0_last_state = 0xffffffffu;
        return;
    }
    use_sh = *(const volatile uint32_t *)(uintptr_t)(ZF_MIPU_HW_SHADOW_SEL_VA + (uint64_t)ch * 4ull);
    live_hw_obj = (use_sh == 1u)
        ? (ch == 0u ? ZF_MIPU_HW_SHADOW_CH0_VA : ZF_MIPU_HW_SHADOW_CH1_VA)
        : *(const volatile uint64_t *)(uintptr_t)(ZF_MIPU_HW_OBJ_TBL_VA + (uint64_t)ch * 8ull);
    if (live_hw_obj == hw_obj) {
        mipu_write_62_static_tables(hw_obj, out_s2);
        st->lv_static_hw_flush_count = st->lv_static_hw_flush_count + 1u;
        st->lv_irq_flush_count = st->lv_irq_flush_count + 1u;
    } else {
        st->lv_s0_last_state = 0xffffffffu;
    }
}

static void __attribute__((noinline)) zf_mipu_eof_irq_ch0(uint32_t evt, uint64_t status)
{
    if (evt == ZF_MIPU_EOF_EVT_CH0 && (status & 8ull) != 0ull) {
        mipu_eof_irq_try_flush(0u);
    }
    ((void (*)(uint32_t, uint64_t))(uintptr_t)ZF_MIPU_EOF_IRQ_ORIG_CH0_VA)(evt, status);
}

static void __attribute__((noinline)) zf_mipu_eof_irq_ch1(uint32_t evt, uint64_t status)
{
    if (evt == ZF_MIPU_EOF_EVT_CH1 && (status & 8ull) != 0ull) {
        mipu_eof_irq_try_flush(1u);
    }
    ((void (*)(uint32_t, uint64_t))(uintptr_t)ZF_MIPU_EOF_IRQ_ORIG_CH1_VA)(evt, status);
}

static int __attribute__((noinline)) mipu_ensure_eof_irq_hook(uint32_t ch)
{
    uint64_t slot_va, orig_va, hook_va, cur;
    if (ch >= 2u) return 0;
    slot_va = ZF_MIPU_EOF_IRQ_CB_TBL_VA + (uint64_t)ch * 8ull;
    if (!zf_mipu_ptr_valid(slot_va, 8ull)) return 0;
    orig_va = (ch == 0u) ? ZF_MIPU_EOF_IRQ_ORIG_CH0_VA : ZF_MIPU_EOF_IRQ_ORIG_CH1_VA;
    hook_va = (ch == 0u)
        ? (uint64_t)(uintptr_t)&zf_mipu_eof_irq_ch0
        : (uint64_t)(uintptr_t)&zf_mipu_eof_irq_ch1;
    cur = __atomic_load_n((volatile uint64_t *)(uintptr_t)slot_va, __ATOMIC_ACQUIRE);
    if (cur == orig_va) {
        __atomic_store_n((volatile uint64_t *)(uintptr_t)slot_va, hook_va, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
        cur = __atomic_load_n((volatile uint64_t *)(uintptr_t)slot_va, __ATOMIC_ACQUIRE);
    }
    return (cur == hook_va) ? 1 : 0;
}

static uint32_t __attribute__((noinline)) zf_lv_upload_stage_hook(void *frame_pkt)
{
    typedef uint32_t (*orig_fn)(void *);
    typedef uint32_t (*twai_fn)(void *, uint32_t, uint32_t *, uint32_t);
    volatile ZfMipuRam *st = zf_mipu_ram();
    uint64_t pkt_va = (uint64_t)(uintptr_t)frame_pkt;
    uint32_t pkt_seq, target_seq, mode, ch, wait_bit, rc;
    int32_t diff;
    uint64_t out_s2, lv_obj, hw_obj, chan = 0ull;
    int irq_ok;

    st->lv_upload_hook_hits = st->lv_upload_hook_hits + 1u;

    if (__atomic_load_n(&zf_sync()->lv_pending_flush_valid, __ATOMIC_ACQUIRE) == 0u) {
        return ((orig_fn)(uintptr_t)ZF_MIPU_LV_UPLOAD_STAGE_VA)(frame_pkt);
    }

    if (!zf_mipu_ptr_valid(pkt_va, (uint64_t)ZF_MIPU_LV_PKT_OUT_S2_OFF + ZF_MIPU_S2_LV_MIN_BYTES)) {
        return ((orig_fn)(uintptr_t)ZF_MIPU_LV_UPLOAD_STAGE_VA)(frame_pkt);
    }

    pkt_seq = *(const volatile uint32_t *)(uintptr_t)pkt_va;
    target_seq = st->lv_pending_flush_seq;
    diff = (int32_t)(pkt_seq - target_seq);
    if (diff < 0) {
        /* Frame N-1: leave pending flush armed for Frame N. */
        return ((orig_fn)(uintptr_t)ZF_MIPU_LV_UPLOAD_STAGE_VA)(frame_pkt);
    }

    if (__atomic_exchange_n(&zf_sync()->lv_pending_flush_valid, 0u, __ATOMIC_ACQ_REL) == 0u) {
        return ((orig_fn)(uintptr_t)ZF_MIPU_LV_UPLOAD_STAGE_VA)(frame_pkt);
    }

    if (diff > 0 || *(const volatile uint8_t *)(uintptr_t)(pkt_va + 4ull) != 0u) {
        /* Frame N was skipped or cancelled: force clean rebuild on next active frame. */
        st->lv_s0_last_state = 0xffffffffu;
        return ((orig_fn)(uintptr_t)ZF_MIPU_LV_UPLOAD_STAGE_VA)(frame_pkt);
    }

    out_s2 = st->lv_pending_flush_out_s2;
    lv_obj = *(const volatile uint64_t *)(uintptr_t)(pkt_va + 16ull);
    if (out_s2 != pkt_va + (uint64_t)ZF_MIPU_LV_PKT_OUT_S2_OFF ||
        !zf_mipu_ptr_valid(lv_obj, 96ull) ||
        !zf_mipu_ptr_valid(out_s2, ZF_MIPU_S2_LV_MIN_BYTES)) {
        st->lv_s0_last_state = 0xffffffffu;
        return ((orig_fn)(uintptr_t)ZF_MIPU_LV_UPLOAD_STAGE_VA)(frame_pkt);
    }

    mode = *(const volatile uint32_t *)(uintptr_t)(lv_obj + 16ull);
    ch = ((uint32_t)(mode - 6u) > 3u || mode == 8u) ? 1u : 0u;
    wait_bit = (ch != 0u) ? 0x200u : 0x400u;

    if (ch != 0u &&
        *(const volatile uint8_t *)(uintptr_t)(lv_obj + 84ull) == 0u &&
        *(const volatile uint8_t *)(uintptr_t)(lv_obj + 87ull) == 0u &&
        *(const volatile uint8_t *)(uintptr_t)(lv_obj + 85ull) == 0u) {
        /* orig 0x40e5aa38 will skip upload on ch 1. */
        st->lv_s0_last_state = 0xffffffffu;
        return ((orig_fn)(uintptr_t)ZF_MIPU_LV_UPLOAD_STAGE_VA)(frame_pkt);
    }

    hw_obj = mipu_resolve_and_validate_hw_obj(ch, &chan);
    if (hw_obj == 0ull) {
        st->lv_s0_last_state = 0xffffffffu;
        return ((orig_fn)(uintptr_t)ZF_MIPU_LV_UPLOAD_STAGE_VA)(frame_pkt);
    }

    irq_ok = mipu_ensure_eof_irq_hook(ch);
    if (irq_ok) {
        uint32_t flg_out = 0u;
        uint32_t already_set;
        st->irq_flush_out_s2 = out_s2;
        st->irq_flush_hw_obj = hw_obj;
        st->irq_flush_chan   = chan;
        st->irq_flush_ch     = ch;
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_store_n(&zf_sync()->irq_flush_armed, 1u, __ATOMIC_RELEASE);

        /* Non-blocking poll (timeout=0, does not clear flag). */
        already_set = ((twai_fn)(uintptr_t)ZF_MIPU_LV_TWAI_FLG_VA)(
            (void *)(uintptr_t)ZF_MIPU_LV_SYNC_FLG_VA, wait_bit, &flg_out, 0u);
        if (already_set != 0u) {
            if (__atomic_exchange_n(&zf_sync()->irq_flush_armed, 0u, __ATOMIC_ACQ_REL) != 0u) {
                mipu_lv_flush_static_hw_tables_ch(st, ch, out_s2);
                st->lv_pre_flush_count = st->lv_pre_flush_count + 1u;
            }
        }
    }

    rc = ((orig_fn)(uintptr_t)ZF_MIPU_LV_UPLOAD_STAGE_VA)(frame_pkt);

    if (!irq_ok || __atomic_exchange_n(&zf_sync()->irq_flush_armed, 0u, __ATOMIC_ACQ_REL) != 0u) {
        if (*(const volatile uint8_t *)(uintptr_t)(pkt_va + 4ull) == 0u) {
            mipu_lv_flush_static_hw_tables_ch(st, ch, out_s2);
            st->lv_fallback_flush_count = st->lv_fallback_flush_count + 1u;
        } else {
            st->lv_s0_last_state = 0xffffffffu;
        }
    }
    return rc;
}

void zf_isp_mipu_attach_lv_upload_hooks(void)
{
    volatile ZfMipuRam *st = zf_mipu_ram();
    uint64_t hook_va = (uint64_t)(uintptr_t)&zf_lv_upload_stage_hook;
    uint32_t attached = 0u;
    zf_isp_mipu_init();
    for (uint32_t i = 0u; i < 6u; ++i) {
        uint64_t va = k_lv_upload_slots[i];
        if (!zf_mipu_ptr_valid(va, 8ull)) continue;
        uint64_t cur = __atomic_load_n((volatile uint64_t *)(uintptr_t)va, __ATOMIC_ACQUIRE);
        if (cur == ZF_MIPU_LV_UPLOAD_STAGE_VA) {
            __atomic_store_n((volatile uint64_t *)(uintptr_t)va, hook_va, __ATOMIC_RELEASE);
            attached++;
        } else if (cur == hook_va) {
            attached++;
        }
    }
    __asm__ volatile("dmb ishst" ::: "memory");
    st->lv_upload_hook_attached = attached;
    (void)mipu_ensure_eof_irq_hook(0u);
    (void)mipu_ensure_eof_irq_hook(1u);
}

void zf_isp_mipu_arm_hooks(void)
{
    __asm__ volatile("dmb ishst" ::: "memory");
    __atomic_store_n(&zf_mipu_ram()->hooks_armed, 1u, __ATOMIC_RELEASE);
}

static inline void copy_vol_to_vol(volatile uint8_t *dst, volatile const uint8_t *src, uint32_t n)
{
    for (uint32_t i = 0u; i < n; ++i) dst[i] = src[i];
}

static inline void copy_ro_to_vol(volatile uint8_t *dst, const uint8_t *src, uint32_t n)
{
    for (uint32_t i = 0u; i < n; ++i) dst[i] = src[i];
}

static inline uint16_t eval_rgb65_u12(const volatile uint16_t curve[65], uint16_t x)
{
    uint32_t idx, frac, v0, v1, v;
    if (x >= ZF_MIPU_S2_RGB65_MAX) return curve[64];
    idx = (uint32_t)x >> 6;
    frac = (uint32_t)x & 63u;
    if (idx >= 64u) return curve[64];
    v0 = curve[idx];
    v1 = curve[idx + 1u];
    v = (v0 * (64u - frac) + v1 * frac + 32u) >> 6;
    return (uint16_t)(v > ZF_MIPU_S2_RGB65_MAX ? ZF_MIPU_S2_RGB65_MAX : v);
}

static inline uint32_t zf_disp_va_state(void)
{
    return *(const volatile uint32_t *)(uintptr_t)ZF_DISP_VA_STATE_VA;
}

static inline int mipu_neutral_active_now(volatile const ZfMipuRam *st, int is_still)
{
    uint32_t shoot_mode = *(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA;
    uint32_t bw_mode    = *(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA;
    if (st->magic != ZF_ISP_MIPU_MAGIC ||
        __atomic_load_n(&st->active, __ATOMIC_ACQUIRE) == 0u ||
        st->native_pc_recipe_va == 0ull) {
        return 0;
    }
    /* Photo Color mode only: bypass & restore native ISP when in Video or B&W Monochrome mode */
    if (shoot_mode != 0u || bw_mode != 0u) {
        return 0;
    }
    if (!is_still) {
        if (st->lv_enable == 0u || st->lv_is_photo == 0u) return 0;
        if (__atomic_load_n(&zf_sync()->ab_compare_held, __ATOMIC_ACQUIRE) != 0u) return 0;
    } else {
        if ((st->still_enable & (ZF_MIPU_STILL_EN_ALL | ZF_MIPU_STILL_EN_S0_ONLY)) == 0u) return 0;
    }
    return 1;
}

static inline int mipu_grade_active_now(volatile const ZfMipuRam *st, int is_still)
{
    uint32_t idx;
    if (!mipu_neutral_active_now(st, is_still)) {
        return 0;
    }
    idx = __atomic_load_n(&st->grade_active_idx, __ATOMIC_ACQUIRE) & 1u;
    if ((st->grade_slots[idx].flags & ZF_MIPU_GRADE_VALID) == 0u) {
        return 0;
    }
    /* Mode 1 normally uses only Stage 0. While Fn is open, use the
     * prepared hardware grade for preview only, leaving still policy intact. */
    if (!is_still && st->lv_enable != ZF_MIPU_LV_EN_GRADE &&
        !(st->lv_enable == ZF_MIPU_LV_EN_S0_ONLY &&
          __atomic_load_n(&zf_lut_state()->live_hud_open, __ATOMIC_ACQUIRE))) {
        return 0;
    }
    if (is_still &&
        (st->still_enable & (ZF_MIPU_STILL_EN_RGB65 | ZF_MIPU_STILL_EN_CPXS | ZF_MIPU_STILL_EN_M1)) == 0u) {
        /* V8.6.7 C15/C30 HSFC auto-takeover: software Still 3D LUT bypasses in HSFC, so seamlessly
         * promote the already-loaded MIPU hardware grade at 0 ms overhead (auto-restores on normal shot). */
        if ((st->still_enable & ZF_MIPU_STILL_EN_S0_ONLY) == 0u ||
            *(const volatile uint32_t *)(uintptr_t)ZF_STILL_IMB_LAYOUT_SEL_VA != 1u) {
            return 0;
        }
    }
    return 1;
}

void zf_isp_mipu_init(void)
{
    volatile ZfMipuRam *st = zf_mipu_ram();
    volatile uint8_t *raw = (volatile uint8_t *)st;
    if (st->magic == ZF_ISP_MIPU_MAGIC && st->version == ZF_ISP_MIPU_VERSION) {
        return;
    }
    for (uint32_t i = 0u; i < (uint32_t)sizeof(ZfMipuRam); ++i) {
        raw[i] = 0u;
    }
    st->version = ZF_ISP_MIPU_VERSION;
    st->grade_gen = 1u;
    st->native_pc_gen = 1u;
    st->grade_seq = 2u;
    st->lv_is_photo = 1u;
    st->lv_enable = 0u;
    st->still_enable = 0u;
    st->iso_mask = 7u;
    __asm__ volatile("dmb ishst" ::: "memory");
    st->magic = ZF_ISP_MIPU_MAGIC;
}

void zf_isp_mipu_set_grade(const ZfMipuGrade *grade, const uint8_t *neutral_recipe,
                           uint32_t lv_enable, uint32_t still_mask, uint32_t iso_mask)
{
    volatile ZfMipuRam *st = zf_mipu_ram();
    uint32_t masked_still = still_mask & (ZF_MIPU_STILL_EN_ALL | ZF_MIPU_STILL_EN_S0_ONLY);
    uint32_t lv_en = (lv_enable <= ZF_MIPU_LV_EN_S0_ONLY) ? lv_enable : ZF_MIPU_LV_EN_GRADE;
    uint32_t next_idx, seq;
    zf_isp_mipu_init();
    if (!neutral_recipe || (lv_en == ZF_MIPU_LV_EN_OFF && masked_still == 0u)) {
        zf_isp_mipu_clear();
        return;
    }
    next_idx = (__atomic_load_n(&st->grade_active_idx, __ATOMIC_RELAXED) & 1u) ^ 1u;
    if (grade && (grade->flags & ZF_MIPU_GRADE_VALID) != 0u) {
        /* Write full 800 B grade into inactive ping-pong slot BEFORE marking grade_seq odd
         * so concurrent readers keep using the active slot with zero wait during copy! */
        copy_ro_to_vol((volatile uint8_t *)&st->grade_slots[next_idx],
                       (const uint8_t *)grade, (uint32_t)sizeof(ZfMipuGrade));
        __asm__ volatile("dmb ishst" ::: "memory");
        seq = (st->grade_seq + 1u) | 1u;
        __atomic_store_n(&st->grade_seq, seq, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_store_n(&st->native_pc_recipe_va, (uint64_t)(uintptr_t)neutral_recipe, __ATOMIC_RELEASE);
        st->lv_enable = lv_en;
        st->still_enable = masked_still;
        st->iso_mask = iso_mask & 7u;
        __atomic_store_n(&st->grade_active_idx, next_idx, __ATOMIC_RELEASE);
        __atomic_store_n(&st->native_pc_gen, next_non_zero_gen31(st->native_pc_gen), __ATOMIC_RELEASE);
        __atomic_store_n(&st->grade_gen, st->grade_gen + 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&st->active, 1u, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_store_n(&st->grade_seq, seq + 1u, __ATOMIC_RELEASE);
    } else if (lv_en != ZF_MIPU_LV_EN_GRADE &&
               (lv_en == ZF_MIPU_LV_EN_S0_ONLY || (masked_still & ZF_MIPU_STILL_EN_S0_ONLY) != 0u)) {
        /* Stage-0 Neutral injection only (Mode 1 LV 3D-LUT / Mode 2 Still-only; zero MIPU grade curves) */
        st->grade_slots[next_idx].flags = 0u;
        __asm__ volatile("dmb ishst" ::: "memory");
        seq = (st->grade_seq + 1u) | 1u;
        __atomic_store_n(&st->grade_seq, seq, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_store_n(&st->native_pc_recipe_va, (uint64_t)(uintptr_t)neutral_recipe, __ATOMIC_RELEASE);
        st->lv_enable = lv_en;
        st->still_enable = masked_still;
        st->iso_mask = 0u;
        __atomic_store_n(&st->grade_active_idx, next_idx, __ATOMIC_RELEASE);
        __atomic_store_n(&st->native_pc_gen, next_non_zero_gen31(st->native_pc_gen), __ATOMIC_RELEASE);
        __atomic_store_n(&st->grade_gen, st->grade_gen + 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&st->active, 1u, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_store_n(&st->grade_seq, seq + 1u, __ATOMIC_RELEASE);
    } else {
        zf_isp_mipu_clear();
    }
}

void zf_isp_mipu_set_still_mask(uint32_t still_mask)
{
    volatile ZfMipuRam *st = zf_mipu_ram();
    uint32_t m = still_mask & (ZF_MIPU_STILL_EN_ALL | ZF_MIPU_STILL_EN_S0_ONLY);
    zf_isp_mipu_init();
    if (st->still_enable != m) {
        uint32_t seq = (st->grade_seq + 1u) | 1u;
        __atomic_store_n(&st->grade_seq, seq, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
        st->still_enable = m;
        __atomic_store_n(&st->grade_gen, st->grade_gen + 1u, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_store_n(&st->grade_seq, seq + 1u, __ATOMIC_RELEASE);
    }
}

void zf_isp_mipu_clear(void)
{
    volatile ZfMipuRam *st = zf_mipu_ram();
    zf_isp_mipu_init();
    if (st->active != 0u || st->lv_enable != 0u || st->still_enable != 0u) {
        uint32_t seq = (st->grade_seq + 1u) | 1u;
        __atomic_store_n(&st->grade_seq, seq, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_store_n(&st->active, 0u, __ATOMIC_RELEASE);
        st->lv_enable = 0u;
        st->still_enable = 0u;
        /* Keep native_pc_recipe_va non-NULL and leave lv_s0_ok/still_s0_ok owned exclusively
         * by the ISP Stage-0 thread so an in-flight frame finishes Stage-2 coherently! */
        __atomic_store_n(&st->grade_gen, st->grade_gen + 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&st->native_pc_gen, next_non_zero_gen31(st->native_pc_gen), __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_store_n(&st->grade_seq, seq + 1u, __ATOMIC_RELEASE);
    }
}

static void mipu_compose_m1_cmat(volatile ZfMipuRam *st, uint64_t out_s1, uint32_t col_off, int is_still)
{
    volatile int16_t *m1 = (volatile int16_t *)(uintptr_t)(out_s1 + (uint64_t)col_off + ZF_MIPU_S1_M1_OFF);
    int32_t s[9], l[9], r0, r1, r2;
    uint32_t diag_packed, attempt;
    int got = 0;
    for (attempt = 0u; attempt < 4u; ++attempt) {
        uint32_t seq0 = __atomic_load_n(&st->grade_seq, __ATOMIC_ACQUIRE);
        uint32_t idx;
        volatile const ZfMipuGrade *g;
        uint32_t seq1;
        if ((seq0 & 1u) != 0u) {
            __asm__ volatile("yield" ::: "memory");
            continue;
        }
        if (!mipu_grade_active_now(st, is_still)) return;
        idx = __atomic_load_n(&st->grade_active_idx, __ATOMIC_ACQUIRE) & 1u;
        g = &st->grade_slots[idx];
        if ((g->flags & ZF_MIPU_GRADE_VALID) == 0u) return;
        for (uint32_t i = 0u; i < 9u; ++i) {
            l[i] = (int32_t)g->cmat[i];
        }
        seq1 = __atomic_load_n(&st->grade_seq, __ATOMIC_ACQUIRE);
        if (seq1 == seq0) {
            got = 1;
            break;
        }
    }
    if (!got) return;
    for (uint32_t i = 0u; i < 9u; ++i) {
        s[i] = (int32_t)m1[i];
    }
    r0 = s[0] + s[1] + s[2];
    r1 = s[3] + s[4] + s[5];
    r2 = s[6] + s[7] + s[8];
    diag_packed = ((uint32_t)(uint16_t)s[0] << 16) | (uint32_t)(uint16_t)s[4];
    if (is_still) {
        st->still_m1_diag  = diag_packed;
        st->still_m1_r0sum = (uint32_t)r0;
    } else {
        st->lv_m1_diag  = diag_packed;
        st->lv_m1_r0sum = (uint32_t)r0;
    }
    /* Sanity guard: valid Q10 color matrix has row sums near 1024; never corrupt non-M1 blocks. */
    if (r0 < 768 || r0 > 1280 || r1 < 768 || r1 > 1280 || r2 < 768 || r2 > 1280) {
        return;
    }
    for (uint32_t r = 0u; r < 3u; ++r) {
        int32_t q[3], diff, best_abs;
        uint32_t best = 0u;
        for (uint32_t c = 0u; c < 3u; ++c) {
            int32_t acc = l[r * 3u + 0u] * s[c] +
                          l[r * 3u + 1u] * s[3u + c] +
                          l[r * 3u + 2u] * s[6u + c];
            int32_t v = (acc >= 0) ? ((acc + 512) >> 10) : -((-acc + 512) >> 10);
            q[c] = clamp_i32(v, -4096, 4096);
        }
        diff = 1024 - (q[0] + q[1] + q[2]);
        best_abs = (q[0] >= 0) ? q[0] : -q[0];
        for (uint32_t c = 1u; c < 3u; ++c) {
            int32_t a = (q[c] >= 0) ? q[c] : -q[c];
            if (a > best_abs) { best_abs = a; best = c; }
        }
        q[best] = clamp_i32(q[best] + diff, -4096, 4096);
        m1[r * 3u + 0u] = (int16_t)q[0];
        m1[r * 3u + 1u] = (int16_t)q[1];
        m1[r * 3u + 2u] = (int16_t)q[2];
    }
}

static void snapshot_s2_xray(uint64_t s2_col,
                             volatile uint16_t sat_out[5],
                             volatile uint16_t r15_out[5],
                             volatile uint16_t t1_out[6],
                             volatile uint16_t t2_out[6])
{
    static const uint16_t k_r15_idx[5] = { 0u, 64u, 128u, 192u, 228u };
    static const uint16_t k_t_idx[6]   = { 0u, 32u, 64u, 128u, 192u, 256u };
    volatile const uint16_t *sat = (volatile const uint16_t *)(uintptr_t)(s2_col + 0x0b64u);
    volatile const uint16_t *r15 = (volatile const uint16_t *)(uintptr_t)(s2_col + 0x0be6u);
    volatile const uint16_t *t1  = (volatile const uint16_t *)(uintptr_t)(s2_col + 0x2084u);
    volatile const uint16_t *t2  = (volatile const uint16_t *)(uintptr_t)(s2_col + 0x2a8eu);
    for (uint32_t j = 0u; j < 5u; ++j) {
        sat_out[j] = sat[j * 16u];
        r15_out[j] = r15[k_r15_idx[j]];
    }
    for (uint32_t j = 0u; j < 6u; ++j) {
        t1_out[j] = t1[k_t_idx[j]];
        t2_out[j] = t2[k_t_idx[j]];
    }
}

static void mipu_restore_cpxs_bank(
    uint64_t s2_col, volatile uint8_t *s2_flg,
    const uint16_t col_offs[ZF_MIPU_S2_CPXS_ROWS],
    const uint8_t flg_idx[ZF_MIPU_S2_CPXS_ROWS],
    volatile const int16_t stock[ZF_MIPU_S2_CPXS_ROWS][ZF_MIPU_S2_CPXS_SECTORS],
    int has_stock)
{
    for (uint32_t r = 0u; r < ZF_MIPU_S2_CPXS_ROWS; ++r) {
        volatile int16_t *dst = (volatile int16_t *)(uintptr_t)(s2_col + col_offs[r]);
        int16_t id = (r == 0u || r == 3u) ? 256 : 0;
        for (uint32_t s = 0u; s < ZF_MIPU_S2_CPXS_SECTORS; ++s) {
            dst[s] = has_stock ? stock[r][s] : id;
        }
        s2_flg[flg_idx[r]] = 1u;
    }
}

static inline int32_t rshift_round_i64(int64_t v, uint32_t sh)
{
    int64_t bias = 1LL << (sh - 1u);
    return (int32_t)((v >= 0) ? ((v + bias) >> sh) : -(((-v) + bias) >> sh));
}

static inline uint32_t cpxs_hw_sec_from_uv_q14(int32_t u, int32_t v, uint32_t fallback_hw)
{
    for (uint32_t m = 0u; m < ZF_MIPU_S2_CPXS_SECTORS; ++m) {
        uint32_t j = (m + 1u) & 31u;
        int64_t c1 = (int64_t)k_cpxs_ray_cos_q14[m] * (int64_t)v - (int64_t)k_cpxs_ray_sin_q14[m] * (int64_t)u;
        int64_t c2 = (int64_t)k_cpxs_ray_cos_q14[j] * (int64_t)v - (int64_t)k_cpxs_ray_sin_q14[j] * (int64_t)u;
        if (c1 >= 0 && c2 < 0) {
            return (uint32_t)k_cpxs_ccw_to_hw[m];
        }
    }
    return fallback_hw;
}

static void mipu_compose_cpxs_bank(
    uint64_t s2_col,
    const uint16_t col_offs[ZF_MIPU_S2_CPXS_ROWS],
    volatile const int16_t stock[ZF_MIPU_S2_CPXS_ROWS][ZF_MIPU_S2_CPXS_SECTORS],
    int has_stock,
    volatile const ZfMipuGrade *g,
    uint32_t en_cpxs,
    int is_mono)
{
    volatile int16_t *dst[ZF_MIPU_S2_CPXS_ROWS];
    for (uint32_t r = 0u; r < ZF_MIPU_S2_CPXS_ROWS; ++r) {
        dst[r] = (volatile int16_t *)(uintptr_t)(s2_col + col_offs[r]);
    }
    if (!en_cpxs) {
        for (uint32_t s = 0u; s < ZF_MIPU_S2_CPXS_SECTORS; ++s) {
            dst[0][s] = has_stock ? stock[0][s] : 256;
            dst[1][s] = has_stock ? stock[1][s] : 0;
            dst[2][s] = has_stock ? stock[2][s] : 0;
            dst[3][s] = has_stock ? stock[3][s] : 256;
            dst[4][s] = has_stock ? stock[4][s] : 0;
            dst[5][s] = has_stock ? stock[5][s] : 0;
        }
        return;
    }
    if (is_mono) {
        for (uint32_t s = 0u; s < ZF_MIPU_S2_CPXS_SECTORS; ++s) {
            dst[0][s] = 256; dst[1][s] = 0; dst[2][s] = 0;
            dst[3][s] = 256; dst[4][s] = 0; dst[5][s] = 0;
        }
        return;
    }
    if (!has_stock) {
        for (uint32_t r = 0u; r < ZF_MIPU_S2_CPXS_ROWS; ++r) {
            for (uint32_t s = 0u; s < ZF_MIPU_S2_CPXS_SECTORS; ++s) {
                dst[r][s] = (int16_t)clamp_i32((int32_t)g->cpxs[r][s], -511, 511);
            }
        }
        return;
    }
    /* Pure-integer C0-continuous ray composition O = L o S_stock across all 32 hardware rays. */
    {
        int32_t t_ray[3][ZF_MIPU_S2_CPXS_SECTORS];
        int32_t q0[ZF_MIPU_S2_CPXS_SECTORS];
        int32_t q1[ZF_MIPU_S2_CPXS_SECTORS];
        for (uint32_t m = 0u; m < ZF_MIPU_S2_CPXS_SECTORS; ++m) {
            uint32_t hw1 = (uint32_t)k_cpxs_ccw_to_hw[(m - 1u) & 31u];
            uint32_t hw2 = (uint32_t)k_cpxs_ccw_to_hw[m];
            int64_t rc = (int64_t)k_cpxs_ray_cos_q14[m];
            int64_t rs = (int64_t)k_cpxs_ray_sin_q14[m];
            int32_t wu = rshift_round_i64(
                ((int64_t)stock[0][hw1] + (int64_t)stock[0][hw2]) * rc +
                ((int64_t)stock[1][hw1] + (int64_t)stock[1][hw2]) * rs, 9u);
            int32_t wv = rshift_round_i64(
                ((int64_t)stock[2][hw1] + (int64_t)stock[2][hw2]) * rc +
                ((int64_t)stock[3][hw1] + (int64_t)stock[3][hw2]) * rs, 9u);
            int32_t wy = rshift_round_i64(
                ((int64_t)stock[4][hw1] + (int64_t)stock[4][hw2]) * rc +
                ((int64_t)stock[5][hw1] + (int64_t)stock[5][hw2]) * rs, 9u);
            uint32_t hw_w = cpxs_hw_sec_from_uv_q14(wu, wv, hw2);
            t_ray[0][m] = rshift_round_i64(
                (int64_t)g->cpxs[0][hw_w] * (int64_t)wu + (int64_t)g->cpxs[1][hw_w] * (int64_t)wv, 8u);
            t_ray[1][m] = rshift_round_i64(
                (int64_t)g->cpxs[2][hw_w] * (int64_t)wu + (int64_t)g->cpxs[3][hw_w] * (int64_t)wv, 8u);
            t_ray[2][m] = wy + rshift_round_i64(
                (int64_t)g->cpxs[4][hw_w] * (int64_t)wu + (int64_t)g->cpxs[5][hw_w] * (int64_t)wv, 8u);
        }
        for (uint32_t ch = 0u; ch < 3u; ++ch) {
            int32_t max_abs = 0;
            for (uint32_t m = 0u; m < ZF_MIPU_S2_CPXS_SECTORS; ++m) {
                uint32_t j = (m + 1u) & 31u;
                int64_t num0 = (int64_t)t_ray[ch][m] * (int64_t)k_cpxs_ray_sin_q14[j] -
                               (int64_t)t_ray[ch][j] * (int64_t)k_cpxs_ray_sin_q14[m];
                int64_t num1 = (int64_t)t_ray[ch][j] * (int64_t)k_cpxs_ray_cos_q14[m] -
                               (int64_t)t_ray[ch][m] * (int64_t)k_cpxs_ray_cos_q14[j];
                int32_t v0 = rshift_round_i64(num0 * ZF_CPXS_INV_DET_Q12, 32u);
                int32_t v1 = rshift_round_i64(num1 * ZF_CPXS_INV_DET_Q12, 32u);
                int32_t a0 = (v0 >= 0) ? v0 : -v0;
                int32_t a1 = (v1 >= 0) ? v1 : -v1;
                if (a0 > max_abs) max_abs = a0;
                if (a1 > max_abs) max_abs = a1;
                q0[m] = v0;
                q1[m] = v1;
            }
            if (max_abs > 511) {
                for (uint32_t m = 0u; m < ZF_MIPU_S2_CPXS_SECTORS; ++m) {
                    q0[m] = (int32_t)(((int64_t)q0[m] * 511LL) / (int64_t)max_abs);
                    q1[m] = (int32_t)(((int64_t)q1[m] * 511LL) / (int64_t)max_abs);
                }
            }
            for (uint32_t m = 0u; m < ZF_MIPU_S2_CPXS_SECTORS; ++m) {
                uint32_t hw_m = (uint32_t)k_cpxs_ccw_to_hw[m];
                dst[ch * 2u][hw_m]      = (int16_t)clamp_i32(q0[m], -511, 511);
                dst[ch * 2u + 1u][hw_m] = (int16_t)clamp_i32(q1[m], -511, 511);
            }
        }
    }
}

static void mipu_apply_s2_common(
    volatile ZfMipuRam *st, volatile ZfMipuPipeSnap *pipe,
    uint64_t out_s2, uint32_t col_off, uint32_t flg_off, uint32_t min_bytes,
    int is_still, int force_bypass)
{
    uint64_t s2_col = out_s2 + (uint64_t)col_off;
    volatile uint8_t *s2_flg = (volatile uint8_t *)(uintptr_t)(out_s2 + (uint64_t)flg_off);
    int16_t (*b0_stock)[ZF_MIPU_S2_CPXS_SECTORS] = g_stock_cpxs_b0[is_still ? 1 : 0];
    int fw_rgb, fw_cpxs0, fw_cpxs1, fw_cpxs, active, need_upload;
    uint32_t cur_gen, fbits = 0u;

    if (!zf_mipu_ptr_valid(out_s2, min_bytes)) return;

    fw_rgb = (s2_flg[ZF_MIPU_FLG_RGB65_R] || s2_flg[ZF_MIPU_FLG_RGB65_G] || s2_flg[ZF_MIPU_FLG_RGB65_B]);
    fw_cpxs0 = (s2_flg[ZF_MIPU_FLG_CPXS0_A] || s2_flg[ZF_MIPU_FLG_CPXS0_B] ||
                s2_flg[ZF_MIPU_FLG_CPXS0_C] || s2_flg[ZF_MIPU_FLG_CPXS0_D] ||
                s2_flg[ZF_MIPU_FLG_CPXS0_E] || s2_flg[ZF_MIPU_FLG_CPXS0_F]);
    fw_cpxs1 = (s2_flg[ZF_MIPU_FLG_CPXS_A]  || s2_flg[ZF_MIPU_FLG_CPXS_B]  ||
                s2_flg[ZF_MIPU_FLG_CPXS_C]  || s2_flg[ZF_MIPU_FLG_CPXS_D]  ||
                s2_flg[ZF_MIPU_FLG_CPXS_E]  || s2_flg[ZF_MIPU_FLG_CPXS_F]);
    fw_cpxs = (fw_cpxs0 || fw_cpxs1);
    for (uint32_t fi = 0u; fi < 22u; ++fi) {
        if (s2_flg[fi] != 0u) fbits |= (1u << fi);
    }
    if (is_still) {
        st->still_last_flags = (uint32_t)fw_rgb | ((uint32_t)fw_cpxs << 1);
        st->still_s2_flg_bits = fbits;
        snapshot_s2_xray(s2_col, st->still_sat65, st->still_r15, st->still_t1, st->still_t2);
    } else if (fbits != 0u) {
        st->lv_s2_flg_bits = st->lv_s2_flg_bits | fbits;
        snapshot_s2_xray(s2_col, st->lv_sat65, st->lv_r15, st->lv_t1, st->lv_t2);
    }

    if (fw_rgb) {
        for (uint32_t ch = 0u; ch < 3u; ++ch) {
            volatile const uint16_t *src = (volatile const uint16_t *)(uintptr_t)(s2_col + k_rgb65_col_offs[ch]);
            for (uint32_t k = 0u; k < ZF_MIPU_S2_RGB65_POINTS; ++k) pipe->stock_rgb65[ch][k] = src[k];
        }
        pipe->snap_flags |= ZF_MIPU_SNAP_RGB65;
    }
    if (fw_cpxs0) {
        for (uint32_t r = 0u; r < ZF_MIPU_S2_CPXS_ROWS; ++r) {
            volatile const int16_t *src = (volatile const int16_t *)(uintptr_t)(s2_col + k_cpxs0_col_offs[r]);
            for (uint32_t s = 0u; s < ZF_MIPU_S2_CPXS_SECTORS; ++s) b0_stock[r][s] = src[s];
        }
        pipe->snap_flags |= ZF_MIPU_SNAP_CPXS_B0;
    }
    if (fw_cpxs1) {
        for (uint32_t r = 0u; r < ZF_MIPU_S2_CPXS_ROWS; ++r) {
            volatile const int16_t *src = (volatile const int16_t *)(uintptr_t)(s2_col + k_cpxs_col_offs[r]);
            for (uint32_t s = 0u; s < ZF_MIPU_S2_CPXS_SECTORS; ++s) pipe->stock_cpxs[r][s] = src[s];
        }
        pipe->snap_flags |= ZF_MIPU_SNAP_CPXS;
    }

    active = (!force_bypass) && mipu_grade_active_now(st, is_still) &&
             ((is_still ? st->still_s0_ok : st->lv_s0_ok) != 0u);

    if (!active) {
        if (is_still && force_bypass) st->still_bypass_count = st->still_bypass_count + 1u;
        if (pipe->was_applied != 0u) {
            if (!fw_rgb) {
                int hs = ((pipe->snap_flags & ZF_MIPU_SNAP_RGB65) != 0u);
                for (uint32_t ch = 0u; ch < 3u; ++ch) {
                    volatile uint16_t *dst = (volatile uint16_t *)(uintptr_t)(s2_col + k_rgb65_col_offs[ch]);
                    for (uint32_t k = 0u; k < ZF_MIPU_S2_RGB65_POINTS; ++k) {
                        uint16_t id = (k == 64u) ? ZF_MIPU_S2_RGB65_MAX : (uint16_t)(k << 6);
                        dst[k] = hs ? pipe->stock_rgb65[ch][k] : id;
                    }
                    s2_flg[k_rgb65_flg_idx[ch]] = 1u;
                }
            }
            if (!fw_cpxs0) {
                mipu_restore_cpxs_bank(s2_col, s2_flg, k_cpxs0_col_offs, k_cpxs0_flg_idx,
                                       b0_stock, (pipe->snap_flags & ZF_MIPU_SNAP_CPXS_B0) != 0u);
            }
            if (!fw_cpxs1) {
                mipu_restore_cpxs_bank(s2_col, s2_flg, k_cpxs_col_offs, k_cpxs_flg_idx,
                                       pipe->stock_cpxs, (pipe->snap_flags & ZF_MIPU_SNAP_CPXS) != 0u);
            }
            pipe->was_applied = 0u;
            if (is_still) st->still_restore_count = st->still_restore_count + 1u;
            else          st->lv_restore_count    = st->lv_restore_count + 1u;
        }
        return;
    }

    cur_gen = __atomic_load_n(&st->grade_gen, __ATOMIC_ACQUIRE);
    need_upload = (fw_rgb || fw_cpxs || pipe->was_applied == 0u || pipe->applied_gen != cur_gen);
    if (!need_upload) return;

    {
        int hs_rgb = ((pipe->snap_flags & ZF_MIPU_SNAP_RGB65) != 0u);
        int hs_cx0 = ((pipe->snap_flags & ZF_MIPU_SNAP_CPXS_B0) != 0u);
        int hs_cx1 = ((pipe->snap_flags & ZF_MIPU_SNAP_CPXS) != 0u);
        int upload_ok = 0;
        uint32_t snap_gen = cur_gen;

        for (uint32_t attempt = 0u; attempt < 4u; ++attempt) {
            uint32_t seq0 = __atomic_load_n(&st->grade_seq, __ATOMIC_ACQUIRE);
            uint32_t idx, en_rgb, en_cpxs, seq1;
            volatile const ZfMipuGrade *g;
            int is_mono;

            if ((seq0 & 1u) != 0u) {
                __asm__ volatile("yield" ::: "memory");
                continue;
            }
            if (!mipu_grade_active_now(st, is_still)) {
                upload_ok = 0;
                break;
            }
            idx = __atomic_load_n(&st->grade_active_idx, __ATOMIC_ACQUIRE) & 1u;
            g = &st->grade_slots[idx];
            if ((g->flags & ZF_MIPU_GRADE_VALID) == 0u) {
                upload_ok = 0;
                break;
            }

            en_rgb = (st->iso_mask & 1u) != 0u;
            en_cpxs = (st->iso_mask & 2u) != 0u;
            snap_gen = __atomic_load_n(&st->grade_gen, __ATOMIC_ACQUIRE);
            is_mono = ((g->flags & ZF_MIPU_GRADE_MONO) != 0u);

            for (uint32_t ch = 0u; ch < 3u; ++ch) {
                volatile uint16_t *dst = (volatile uint16_t *)(uintptr_t)(s2_col + k_rgb65_col_offs[ch]);
                for (uint32_t k = 0u; k < ZF_MIPU_S2_RGB65_POINTS; ++k) {
                    uint16_t bv = hs_rgb ? pipe->stock_rgb65[ch][k]
                                         : ((k == 64u) ? ZF_MIPU_S2_RGB65_MAX : (uint16_t)(k << 6));
                    dst[k] = en_rgb ? eval_rgb65_u12(g->rgb65[ch], bv) : bv;
                }
            }
            mipu_compose_cpxs_bank(s2_col, k_cpxs0_col_offs, b0_stock, hs_cx0, g, en_cpxs, is_mono);
            mipu_compose_cpxs_bank(s2_col, k_cpxs_col_offs, pipe->stock_cpxs, hs_cx1, g, en_cpxs, is_mono);
            seq1 = __atomic_load_n(&st->grade_seq, __ATOMIC_ACQUIRE);
            if (seq1 == seq0) {
                for (uint32_t ch = 0u; ch < 3u; ++ch) {
                    s2_flg[k_rgb65_flg_idx[ch]] = 1u;
                }
                for (uint32_t r = 0u; r < ZF_MIPU_S2_CPXS_ROWS; ++r) {
                    s2_flg[k_cpxs0_flg_idx[r]] = 1u;
                    s2_flg[k_cpxs_flg_idx[r]] = 1u;
                }
                cur_gen = snap_gen;
                upload_ok = 1;
                break;
            }
        }
        if (!upload_ok) {
            /* Restore clean stock coefficients so ISP never reads a partially written table. */
            if (pipe->was_applied != 0u || fw_rgb || fw_cpxs) {
                for (uint32_t ch = 0u; ch < 3u; ++ch) {
                    volatile uint16_t *dst = (volatile uint16_t *)(uintptr_t)(s2_col + k_rgb65_col_offs[ch]);
                    for (uint32_t k = 0u; k < ZF_MIPU_S2_RGB65_POINTS; ++k) {
                        uint16_t id = (k == 64u) ? ZF_MIPU_S2_RGB65_MAX : (uint16_t)(k << 6);
                        dst[k] = hs_rgb ? pipe->stock_rgb65[ch][k] : id;
                    }
                    s2_flg[k_rgb65_flg_idx[ch]] = 1u;
                }
                mipu_restore_cpxs_bank(s2_col, s2_flg, k_cpxs0_col_offs, k_cpxs0_flg_idx, b0_stock, hs_cx0);
                mipu_restore_cpxs_bank(s2_col, s2_flg, k_cpxs_col_offs, k_cpxs_flg_idx, pipe->stock_cpxs, hs_cx1);
            }
            pipe->was_applied = 0u;
            pipe->applied_gen = 0u;
            return;
        }
    }

    if (is_still) {
        volatile const uint16_t *wr = (volatile const uint16_t *)(uintptr_t)(s2_col + ZF_MIPU_S2_RGB65_R_OFF);
        volatile const uint16_t *wg = (volatile const uint16_t *)(uintptr_t)(s2_col + ZF_MIPU_S2_RGB65_G_OFF);
        volatile const uint16_t *wb = (volatile const uint16_t *)(uintptr_t)(s2_col + ZF_MIPU_S2_RGB65_B_OFF);
        st->still_apply_flags = (uint32_t)fw_rgb | ((uint32_t)fw_cpxs << 1) |
                                ((pipe->snap_flags & 0xfu) << 4) | ((cur_gen & 0xffffu) << 8);
        st->still_out_rgb0      = (uint32_t)wr[0]  | ((uint32_t)wg[0]  << 16);
        st->still_out_rgb0b_32r = (uint32_t)wb[0]  | ((uint32_t)wr[32] << 16);
        st->still_out_rgb32gb   = (uint32_t)wg[32] | ((uint32_t)wb[32] << 16);
        {
            static const uint8_t k_out5[5] = { 0u, 8u, 16u, 32u, 48u };
            for (uint32_t j = 0u; j < 5u; ++j) {
                uint32_t ki = k_out5[j];
                st->still_out_r5[j] = wr[ki];
                st->still_out_g5[j] = wg[ki];
                st->still_out_b5[j] = wb[ki];
            }
        }
        for (uint32_t r = 0u; r < ZF_MIPU_S2_CPXS_ROWS; ++r) {
            volatile const int16_t *dc = (volatile const int16_t *)(uintptr_t)(s2_col + k_cpxs0_col_offs[r]);
            st->still_out_cpxs_s0[r]  = dc[0];
            st->still_out_cpxs_s11[r] = dc[11];
        }
    } else {
        st->lv_apply_flags = (uint32_t)fw_rgb | ((uint32_t)fw_cpxs << 1) |
                             ((pipe->snap_flags & 0xfu) << 4);
    }

    pipe->was_applied = 1u;
    pipe->applied_gen = cur_gen;
    if (is_still) st->still_s2_apply_count = st->still_s2_apply_count + 1u;
    else          st->lv_s2_apply_count    = st->lv_s2_apply_count + 1u;
}

/* Lock-free Stage-0 Neutral recipe swap:
 *   - use_lv_meta != 0 (LV_S0, and STILL_FE_S0 when r == 0): shares lv_meta + 0x3b0 via refcounted
 *     state machine lv_s0_in_use (0=stock, 1=copying, 2=Neutral w/ 1 reader, 3=Neutral w/ 2 readers)
 *     so concurrent LV_S0 + STILL_FE_S0 never corrupt lv_meta or spin!
 *   - use_lv_meta == 0 (STILL_BE_S0 when r != 0): owns independent m + 0x300 via still_s0_in_use. */
static void stage0_swap_in(volatile ZfMipuRam *st, uint64_t *regs, uint64_t recipe_va,
                           int use_lv_meta, int is_still, int is_fe, volatile uint32_t *ok_p)
{
    uint64_t npc_va = __atomic_load_n(&st->native_pc_recipe_va, __ATOMIC_ACQUIRE);
    volatile uint8_t *dst;

    if (!zf_mipu_ptr_valid(npc_va, ZF_PC_RECIPE_SIZE) ||
        !zf_mipu_ptr_valid(recipe_va, ZF_PC_RECIPE_SIZE)) {
        *ok_p = 0u;
        st->npc_bypass_count = st->npc_bypass_count + 1u;
        return;
    }

    if (use_lv_meta) {
        uint32_t exp = 0u;
        if (__atomic_compare_exchange_n(&zf_sync()->lv_s0_in_use, &exp, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
            dst = (volatile uint8_t *)(uintptr_t)recipe_va;
            copy_vol_to_vol(st->lv_s0_saved_recipe, dst, ZF_PC_RECIPE_SIZE);
            copy_ro_to_vol(dst, (const uint8_t *)(uintptr_t)npc_va, ZF_PC_RECIPE_SIZE);
            *(volatile uint64_t *)(uintptr_t)(recipe_va + ZF_PC_RECIPE_CURVE_PTR_OFF) = 0ull;
            *(volatile uint32_t *)(uintptr_t)(recipe_va + ZF_PC_RECIPE_CURVE_GEN_OFF) = 0u;
            st->lv_s0_target_va = recipe_va;
            __asm__ volatile("dmb ishst" ::: "memory");
            __atomic_store_n(&zf_sync()->lv_s0_in_use, 2u, __ATOMIC_RELEASE);
            regs[4] = recipe_va;
            regs[5] = 2ull;
            *ok_p = 1u;
            if (is_still) st->still_s0_inject_count = st->still_s0_inject_count + 1u;
            else          st->lv_s0_inject_count    = st->lv_s0_inject_count + 1u;
            return;
        }
        if (exp == 2u && st->lv_s0_target_va == recipe_va) {
            if (__atomic_compare_exchange_n(&zf_sync()->lv_s0_in_use, &exp, 3u, 0,
                                            __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                regs[4] = recipe_va;
                regs[5] = 2ull;
                *ok_p = 1u;
                if (is_still) st->still_s0_inject_count = st->still_s0_inject_count + 1u;
                else          st->lv_s0_inject_count    = st->lv_s0_inject_count + 1u;
                return;
            }
        }
        *ok_p = 0u;
        st->npc_bypass_count = st->npc_bypass_count + 1u;
        return;
    }

    if (is_fe) {
        ZfPluginState *ps = zf_lut_state();
        if (__atomic_exchange_n(&zf_sync()->still_fe_s0_in_use, 1u, __ATOMIC_ACQUIRE) != 0u) {
            *ok_p = 0u;
            st->npc_bypass_count = st->npc_bypass_count + 1u;
            return;
        }
        dst = (volatile uint8_t *)(uintptr_t)recipe_va;
        copy_vol_to_vol(ps->still_fe_s0_saved_recipe, dst, ZF_PC_RECIPE_SIZE);
        copy_ro_to_vol(dst, (const uint8_t *)(uintptr_t)npc_va, ZF_PC_RECIPE_SIZE);
        *(volatile uint64_t *)(uintptr_t)(recipe_va + ZF_PC_RECIPE_CURVE_PTR_OFF) = 0ull;
        *(volatile uint32_t *)(uintptr_t)(recipe_va + ZF_PC_RECIPE_CURVE_GEN_OFF) = 0u;
        regs[4] = recipe_va;
        regs[5] = 3ull;
        *ok_p = 1u;
        st->still_s0_inject_count = st->still_s0_inject_count + 1u;
        return;
    }

    if (__atomic_exchange_n(&zf_sync()->still_s0_in_use, 1u, __ATOMIC_ACQUIRE) != 0u) {
        *ok_p = 0u;
        st->npc_bypass_count = st->npc_bypass_count + 1u;
        return;
    }
    dst = (volatile uint8_t *)(uintptr_t)recipe_va;
    copy_vol_to_vol(st->still_s0_saved_recipe, dst, ZF_PC_RECIPE_SIZE);
    copy_ro_to_vol(dst, (const uint8_t *)(uintptr_t)npc_va, ZF_PC_RECIPE_SIZE);
    *(volatile uint64_t *)(uintptr_t)(recipe_va + ZF_PC_RECIPE_CURVE_PTR_OFF) = 0ull;
    *(volatile uint32_t *)(uintptr_t)(recipe_va + ZF_PC_RECIPE_CURVE_GEN_OFF) = 0u;
    regs[4] = recipe_va;
    regs[5] = 1ull;
    *ok_p = 1u;
    st->still_s0_inject_count = st->still_s0_inject_count + 1u;
}

static void stage0_restore(volatile ZfMipuRam *st, uint64_t *regs)
{
    if (regs[4] == 0ull || regs[5] == 0ull) return;
    if (regs[5] == 2ull) {
        uint32_t cur = __atomic_load_n(&zf_sync()->lv_s0_in_use, __ATOMIC_ACQUIRE);
        while (cur >= 2u) {
            if (cur >= 3u) {
                if (__atomic_compare_exchange_n(&zf_sync()->lv_s0_in_use, &cur, cur - 1u, 0,
                                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                    break;
                }
            } else {
                if (__atomic_compare_exchange_n(&zf_sync()->lv_s0_in_use, &cur, 1u, 0,
                                                __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
                    copy_vol_to_vol((volatile uint8_t *)(uintptr_t)regs[4],
                                    st->lv_s0_saved_recipe, ZF_PC_RECIPE_SIZE);
                    __asm__ volatile("dmb ishst" ::: "memory");
                    __atomic_store_n(&zf_sync()->lv_s0_in_use, 0u, __ATOMIC_RELEASE);
                    break;
                }
            }
        }
        regs[4] = 0ull;
        regs[5] = 0ull;
        return;
    }
    if (regs[5] == 3ull) {
        copy_vol_to_vol((volatile uint8_t *)(uintptr_t)regs[4],
                        zf_lut_state()->still_fe_s0_saved_recipe, ZF_PC_RECIPE_SIZE);
        __atomic_store_n(&zf_sync()->still_fe_s0_in_use, 0u, __ATOMIC_RELEASE);
        regs[4] = 0ull;
        regs[5] = 0ull;
        return;
    }
    copy_vol_to_vol((volatile uint8_t *)(uintptr_t)regs[4],
                    st->still_s0_saved_recipe, ZF_PC_RECIPE_SIZE);
    __atomic_store_n(&zf_sync()->still_s0_in_use, 0u, __ATOMIC_RELEASE);
    regs[4] = 0ull;
    regs[5] = 0ull;
}

/* pipe_kind: 0 = LV_S2, 1 = STILL_FE_S2, 2 = STILL_BE_S2 */
static void curve_s2_before(volatile ZfMipuRam *st, uint64_t *regs, int pipe_kind, int force_bypass)
{
    int is_still = (pipe_kind != 0);
    volatile uint32_t *last_gen_p = (pipe_kind == 0)
        ? &st->lv_npc_last_gen
        : ((pipe_kind == 1) ? &st->still_fe_npc_last_gen : &st->still_npc_last_gen);
    uint32_t s0_ok = (pipe_kind == 0)
        ? st->lv_s0_ok
        : ((pipe_kind == 1) ? st->still_fe_s0_ok : st->still_s0_ok);
    uint32_t gate_off = is_still ? ZF_MIPU_STILL_S2_IN_GATE_OFF : ZF_MIPU_LV_S2_IN_GATE_OFF;
    int want_native;
    int is_lv_curve = 0;
    uint64_t curve_ptr_va = 0ull;

    regs[2] = 0ull;
    regs[3] = 0ull;
    regs[4] = 0ull;
    regs[5] = 0ull;

    if (!is_still) {
        /* Lock-step LV_S2 to the exact Stage-0 decision made by LV_S0 on THIS frame! */
        want_native = (!force_bypass) && (s0_ok != 0u);
    } else {
        want_native = (!force_bypass) && mipu_neutral_active_now(st, 1) && (s0_ok != 0u);
    }

    if (!want_native) {
        uint64_t need_len = is_still ? ((uint64_t)gate_off + 1ull)
                                     : ((uint64_t)ZF_MIPU_LV_S2_IN_SLICE_OFF + 4ull);
        if (zf_mipu_ptr_valid(regs[0], need_len)) {
            uint64_t gva = regs[0] + (uint64_t)gate_off;
            uint8_t old_gate = *(volatile const uint8_t *)(uintptr_t)gva;
            if (*last_gen_p != 0u || (!is_still && old_gate != 0u)) {
                regs[2] = gva;
                if (!is_still) {
                    uint32_t old_slice = *(volatile const uint32_t *)(uintptr_t)(regs[0] + ZF_MIPU_LV_S2_IN_SLICE_OFF);
                    regs[3] = (1ull << 63) | ((uint64_t)old_slice << 8) | (uint64_t)old_gate;
                    *(volatile uint32_t *)(uintptr_t)(regs[0] + ZF_MIPU_LV_S2_IN_SLICE_OFF) = 0u;
                } else {
                    regs[3] = (uint64_t)old_gate;
                }
                *(volatile uint8_t *)(uintptr_t)gva = 1u;
                *last_gen_p = 0u;
            }
        }
        return;
    }

    if (!is_still) {
        if (zf_mipu_ptr_valid(regs[0], ZF_MIPU_LV_S2_IN_META_PTR_OFF + 8ull)) {
            uint64_t lv_meta = *(volatile const uint64_t *)(uintptr_t)(regs[0] + ZF_MIPU_LV_S2_IN_META_PTR_OFF);
            if (zf_mipu_ptr_valid(lv_meta, ZF_PC_LV_META_CURVE_PTR_OFF + 8ull)) {
                curve_ptr_va = lv_meta + ZF_PC_LV_META_CURVE_PTR_OFF;
                is_lv_curve = 1;
            }
        }
    } else if (zf_mipu_ptr_valid(regs[0], ZF_PC_STILL_S2_X0_LV_OBJ_OFF + 8ull)) {
        uint64_t r = *(volatile const uint64_t *)(uintptr_t)regs[0];
        if (r != 0ull) {
            if (zf_mipu_ptr_valid(r, ZF_MIPU_STILL_R_META_OFF + 8ull)) {
                uint64_t m = *(volatile const uint64_t *)(uintptr_t)(r + ZF_MIPU_STILL_R_META_OFF);
                if (zf_mipu_ptr_valid(m, ZF_PC_STILL_M_CURVE_PTR_OFF + 8ull)) {
                    curve_ptr_va = m + ZF_PC_STILL_M_CURVE_PTR_OFF;
                }
            }
        } else {
            uint64_t lv_obj = *(volatile const uint64_t *)(uintptr_t)(regs[0] + ZF_PC_STILL_S2_X0_LV_OBJ_OFF);
            if (zf_mipu_ptr_valid(lv_obj, ZF_PC_LV_OBJ_META_OFF + 8ull)) {
                uint64_t lv_meta = *(volatile const uint64_t *)(uintptr_t)(lv_obj + ZF_PC_LV_OBJ_META_OFF);
                if (zf_mipu_ptr_valid(lv_meta, ZF_PC_LV_META_CURVE_PTR_OFF + 8ull)) {
                    curve_ptr_va = lv_meta + ZF_PC_LV_META_CURVE_PTR_OFF;
                    is_lv_curve = 1;
                }
            }
        }
    }

    if (curve_ptr_va != 0ull && (curve_ptr_va & 7ull) == 0ull) {
        if (is_lv_curve) {
            uint32_t exp = 0u;
            if (__atomic_compare_exchange_n(&zf_sync()->lv_curve_in_use, &exp, 1u, 0,
                                            __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
                st->lv_saved_curve_ptr = *(volatile const uint64_t *)(uintptr_t)curve_ptr_va;
                st->lv_curve_target_va = curve_ptr_va;
                *(volatile uint64_t *)(uintptr_t)curve_ptr_va = 0ull;
                __asm__ volatile("dmb ishst" ::: "memory");
                __atomic_store_n(&zf_sync()->lv_curve_in_use, 2u, __ATOMIC_RELEASE);
                regs[4] = curve_ptr_va | 1ull;
            } else if (exp == 2u && st->lv_curve_target_va == curve_ptr_va) {
                if (__atomic_compare_exchange_n(&zf_sync()->lv_curve_in_use, &exp, 3u, 0,
                                                __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                    regs[4] = curve_ptr_va | 1ull;
                }
            }
        } else {
            regs[4] = curve_ptr_va;
            regs[5] = *(volatile const uint64_t *)(uintptr_t)curve_ptr_va;
            *(volatile uint64_t *)(uintptr_t)curve_ptr_va = 0ull;
        }
    }
    {
        uint32_t npc_gen = is_still
            ? (__atomic_load_n(&st->native_pc_gen, __ATOMIC_ACQUIRE) & 0x7fffffffu)
            : st->lv_s0_frame_gen;
        uint64_t need_len = is_still ? ((uint64_t)gate_off + 1ull)
                                     : ((uint64_t)ZF_MIPU_LV_S2_IN_SLICE_OFF + 4ull);
        if (npc_gen == 0u) npc_gen = 1u;
        if (zf_mipu_ptr_valid(regs[0], need_len)) {
            uint64_t gva = regs[0] + (uint64_t)gate_off;
            uint8_t old_gate = *(volatile const uint8_t *)(uintptr_t)gva;
            if (*last_gen_p != npc_gen || (!is_still && old_gate != 0u)) {
                regs[2] = gva;
                if (!is_still) {
                    uint32_t old_slice = *(volatile const uint32_t *)(uintptr_t)(regs[0] + ZF_MIPU_LV_S2_IN_SLICE_OFF);
                    regs[3] = (1ull << 63) | ((uint64_t)old_slice << 8) | (uint64_t)old_gate;
                    *(volatile uint32_t *)(uintptr_t)(regs[0] + ZF_MIPU_LV_S2_IN_SLICE_OFF) = 0u;
                } else {
                    regs[3] = (uint64_t)old_gate;
                }
                *(volatile uint8_t *)(uintptr_t)gva = 1u;
                *last_gen_p = npc_gen;
            }
        }
    }
}

static void curve_s2_after(volatile ZfMipuRam *st, uint64_t *regs)
{
    if (regs[2] != 0ull) {
        *(volatile uint8_t *)(uintptr_t)regs[2] = (uint8_t)(regs[3] & 0xffu);
        if ((regs[3] >> 63) != 0ull) {
            *(volatile uint32_t *)(uintptr_t)(regs[2] + 4ull) =
                (uint32_t)((regs[3] >> 8) & 0xffffffffull);
        }
        regs[2] = 0ull;
        regs[3] = 0ull;
    }
    if ((regs[4] & 1ull) != 0ull) {
        uint64_t cva = regs[4] & ~1ull;
        uint32_t cur = __atomic_load_n(&zf_sync()->lv_curve_in_use, __ATOMIC_ACQUIRE);
        while (cur >= 2u) {
            if (cur >= 3u) {
                if (__atomic_compare_exchange_n(&zf_sync()->lv_curve_in_use, &cur, cur - 1u, 0,
                                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                    break;
                }
            } else {
                if (__atomic_compare_exchange_n(&zf_sync()->lv_curve_in_use, &cur, 1u, 0,
                                                __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
                    *(volatile uint64_t *)(uintptr_t)cva = st->lv_saved_curve_ptr;
                    __asm__ volatile("dmb ishst" ::: "memory");
                    __atomic_store_n(&zf_sync()->lv_curve_in_use, 0u, __ATOMIC_RELEASE);
                    break;
                }
            }
        }
        regs[4] = 0ull;
        regs[5] = 0ull;
    } else if (regs[4] != 0ull) {
        *(volatile uint64_t *)(uintptr_t)regs[4] = regs[5];
        regs[4] = 0ull;
        regs[5] = 0ull;
    }
}

static int read_still_be_heif(volatile ZfMipuRam *st, uint64_t r)
{
    uint64_t m;
    uint32_t heif;
    if (!zf_mipu_ptr_valid(r, ZF_MIPU_STILL_R_META_OFF + 8ull)) return 0;
    m = *(volatile const uint64_t *)(uintptr_t)(r + ZF_MIPU_STILL_R_META_OFF);
    if (!zf_mipu_ptr_valid(m, ZF_MIPU_STILL_M_HEIF_OFF + 4ull)) return 0;
    heif = *(volatile const uint32_t *)(uintptr_t)(m + ZF_MIPU_STILL_M_HEIF_OFF);
    st->still_last_cat = *(volatile const uint32_t *)(uintptr_t)(m + ZF_MIPU_STILL_M_CAT_OFF);
    st->still_last_heif = heif;
    return (heif != 0u);
}

void zf_mipu_on_before(uint32_t slot, uint64_t *regs)
{
    volatile ZfMipuRam *st = zf_mipu_ram();
    zf_isp_mipu_init();
    if (slot < 9u) {
        if (__atomic_load_n(&st->hooks_armed, __ATOMIC_ACQUIRE) == 0u) {
            return;
        }
        (void)__atomic_fetch_add(&zf_sync()->slot_entered[slot], 1u, __ATOMIC_ACQ_REL);
        st->slot_hits[slot] = st->slot_hits[slot] + 1u;
    }
    switch (slot) {
    case ZF_MIPU_SLOT_LV_S0: {
        int want_native = 0;
        uint32_t npc_gen = 0u, cur_state;
        regs[4] = 0ull; regs[5] = 0ull;
        if (zf_mipu_ptr_valid(regs[0], 8ull)) {
            uint64_t lv_obj = *(volatile const uint64_t *)(uintptr_t)regs[0];
            if (zf_mipu_ptr_valid(lv_obj, ZF_PC_LV_OBJ_META_OFF + 8ull)) {
                uint32_t mode = *(volatile const uint32_t *)(uintptr_t)(lv_obj + ZF_PC_LV_OBJ_MODE_OFF);
                st->lv_mode_raw = mode;
                st->lv_modes_seen |= (mode < 32u) ? (1u << mode) : 0x80000000u;
                st->lv_is_photo = (mode <= 10u) ? 1u : 0u;
                if (mipu_neutral_active_now(st, 0)) {
                    uint64_t lv_meta = *(volatile const uint64_t *)(uintptr_t)(lv_obj + ZF_PC_LV_OBJ_META_OFF);
                    if (zf_mipu_ptr_valid(lv_meta, ZF_PC_LV_META_RECIPE_OFF + ZF_PC_RECIPE_SIZE)) {
                        npc_gen = __atomic_load_n(&st->native_pc_gen, __ATOMIC_ACQUIRE) & 0x7fffffffu;
                        if (npc_gen == 0u) npc_gen = 1u;
                        stage0_swap_in(st, regs, lv_meta + ZF_PC_LV_META_RECIPE_OFF, 1, 0, 0, &st->lv_s0_ok);
                        want_native = (st->lv_s0_ok != 0u);
                    }
                }
            }
        }
        if (!want_native) {
            st->lv_s0_ok = 0u;
            st->lv_s0_frame_gen = 0u;
        } else {
            st->lv_s0_frame_gen = npc_gen;
        }
        cur_state = want_native ? (npc_gen | 0x80000000u) : 0u;
        if (cur_state != st->lv_s0_last_state) {
            if (zf_mipu_ptr_valid(ZF_LV_INIT_DONE_VA, 1ull)) {
                *(volatile uint8_t *)(uintptr_t)ZF_LV_INIT_DONE_VA = 0u;
                __asm__ volatile("dmb ishst" ::: "memory");
                st->lv_init_reset_count = st->lv_init_reset_count + 1u;
                st->lv_init_need_rearm = 1u;
            }
            st->lv_s0_last_state = cur_state;
        }
        break;
    }

    case ZF_MIPU_SLOT_STILL_FE_S0:
    case ZF_MIPU_SLOT_STILL_BE_S0: {
        int is_fe = (slot == ZF_MIPU_SLOT_STILL_FE_S0);
        volatile uint32_t *ok_p = is_fe ? &st->still_fe_s0_ok : &st->still_s0_ok;
        if (!is_fe) {
            /* Genuine Still backend capture (fires once per real photo, never on LV magnifier zoom!) */
            zf_record_still_capture_start();
        }
        regs[4] = 0ull; regs[5] = 0ull;
        st->still_s0_r = 0ull;
        st->still_s0_m = 0ull;
        if (!mipu_neutral_active_now(st, 1)) {
            st->still_s0_fail = 1u;
            *ok_p = 0u;
            return;
        }
        if (!zf_mipu_ptr_valid(regs[0], ZF_PC_STILL_FE_X0_LV_OBJ_OFF + 8ull)) {
            st->still_s0_fail = 2u;
            *ok_p = 0u;
            return;
        }
        {
            uint64_t r = *(volatile const uint64_t *)(uintptr_t)regs[0];
            uint64_t recipe_va = 0ull;
            int use_lv_meta = 0;
            st->still_s0_r = r;
            if (r != 0ull) {
                if (!zf_mipu_ptr_valid(r, ZF_MIPU_STILL_R_META_OFF + 8ull)) {
                    st->still_s0_fail = 3u;
                    *ok_p = 0u;
                    return;
                }
                if (read_still_be_heif(st, r)) {
                    st->still_s0_fail = 4u;
                    *ok_p = 0u;
                    return;
                }
                uint64_t m = *(volatile const uint64_t *)(uintptr_t)(r + ZF_MIPU_STILL_R_META_OFF);
                st->still_s0_m = m;
                if (!zf_mipu_ptr_valid(m, ZF_PC_STILL_M_RECIPE_OFF + ZF_PC_RECIPE_SIZE)) {
                    st->still_s0_fail = 5u;
                    *ok_p = 0u;
                    return;
                }
                recipe_va = m + ZF_PC_STILL_M_RECIPE_OFF;
            } else {
                uint64_t lv_obj = *(volatile const uint64_t *)(uintptr_t)(regs[0] + ZF_PC_STILL_FE_X0_LV_OBJ_OFF);
                if (!zf_mipu_ptr_valid(lv_obj, ZF_PC_LV_OBJ_META_OFF + 8ull)) {
                    st->still_s0_fail = 6u;
                    *ok_p = 0u;
                    return;
                }
                uint64_t lv_meta = *(volatile const uint64_t *)(uintptr_t)(lv_obj + ZF_PC_LV_OBJ_META_OFF);
                st->still_s0_m = lv_meta;
                if (!zf_mipu_ptr_valid(lv_meta, ZF_PC_LV_META_RECIPE_OFF + ZF_PC_RECIPE_SIZE)) {
                    st->still_s0_fail = 7u;
                    *ok_p = 0u;
                    return;
                }
                recipe_va = lv_meta + ZF_PC_LV_META_RECIPE_OFF;
                use_lv_meta = 1;
            }
            stage0_swap_in(st, regs, recipe_va, use_lv_meta, 1, is_fe, ok_p);
            st->still_s0_fail = (*ok_p != 0u) ? 0u : 8u;
            return;
        }
    }

    case ZF_MIPU_SLOT_LV_S1:
        regs[6] = 0ull;
        if (zf_mipu_ptr_valid(regs[1], 16ull)) {
            regs[6] = *(volatile const uint64_t *)(uintptr_t)(regs[1] + 8ull);
        }
        break;

    case ZF_MIPU_SLOT_STILL_FE_S1:
    case ZF_MIPU_SLOT_STILL_BE_S1:
        regs[6] = 0ull;
        if (slot == ZF_MIPU_SLOT_STILL_FE_S1) st->still_fe_s1_hits = st->still_fe_s1_hits + 1u;
        else                                  st->still_be_s1_hits = st->still_be_s1_hits + 1u;
        if (zf_mipu_ptr_valid(regs[1], 16ull)) {
            regs[6] = *(volatile const uint64_t *)(uintptr_t)(regs[1] + 8ull);
        }
        break;

    case ZF_MIPU_SLOT_LV_S2:
        st->last_disp_va = zf_disp_va_state();
        st->lv_s2_cur_seq = zf_mipu_ptr_valid(regs[0], 4ull)
            ? *(const volatile uint32_t *)(uintptr_t)regs[0]
            : 0u;
        regs[6] = 0ull;
        if (zf_mipu_ptr_valid(regs[1], 8ull)) {
            regs[6] = *(volatile const uint64_t *)(uintptr_t)regs[1];
        }
        curve_s2_before(st, regs, 0, 0);
        break;

    case ZF_MIPU_SLOT_STILL_FE_S2:
        regs[6] = 0ull; regs[7] = 0ull;
        st->still_fe_s2_hits = st->still_fe_s2_hits + 1u;
        if (zf_mipu_ptr_valid(regs[1], 8ull)) {
            regs[6] = *(volatile const uint64_t *)(uintptr_t)regs[1];
        }
        curve_s2_before(st, regs, 1, 0);
        break;

    case ZF_MIPU_SLOT_STILL_BE_S2: {
        int is_heif = 0;
        regs[6] = 0ull; regs[7] = 0ull;
        st->still_be_s2_hits = st->still_be_s2_hits + 1u;
        if (zf_mipu_ptr_valid(regs[1], 8ull)) {
            regs[6] = *(volatile const uint64_t *)(uintptr_t)regs[1];
        }
        st->still_s2_out = regs[6];
        if (zf_mipu_ptr_valid(regs[0], 8ull)) {
            regs[7] = *(volatile const uint64_t *)(uintptr_t)regs[0];
            if (regs[7] != 0ull) is_heif = read_still_be_heif(st, regs[7]);
        }
        curve_s2_before(st, regs, 2, is_heif);
        break;
    }
    case ZF_HOOK_SLOT_PNG_GET_0:
    case ZF_HOOK_SLOT_PNG_GET_1:
        zf_png_service_before(regs);
        break;
    case ZF_HOOK_SLOT_JPEG_KICK_0:
    case ZF_HOOK_SLOT_JPEG_KICK_1:
        zf_photo_fx_pre_jpeg(regs);
        break;
    case ZF_HOOK_SLOT_LV_TASK_SUB:
        zf_photo_fx_lv_submit_before(regs);
        break;
    case ZF_HOOK_SLOT_LV_DISP_SUB:
        zf_photo_fx_lv_disp_before(regs);
        break;
    default:
        break;
    }
}

void zf_mipu_on_after(uint32_t slot, uint64_t *regs)
{
    volatile ZfMipuRam *st = zf_mipu_ram();
    if (slot < 9u) {
        uint8_t cur;
        if (__atomic_load_n(&st->hooks_armed, __ATOMIC_ACQUIRE) == 0u) {
            return;
        }
        cur = __atomic_load_n(&zf_sync()->slot_entered[slot], __ATOMIC_ACQUIRE);
        while (cur > 0u) {
            if (__atomic_compare_exchange_n(&zf_sync()->slot_entered[slot], &cur, (uint8_t)(cur - 1u),
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                break;
            }
        }
        if (cur == 0u) {
            return;
        }
    }
    switch (slot) {
    case ZF_MIPU_SLOT_LV_S0:
    case ZF_MIPU_SLOT_STILL_FE_S0:
    case ZF_MIPU_SLOT_STILL_BE_S0:
        stage0_restore(st, regs);
        break;

    case ZF_MIPU_SLOT_LV_S1:
        if (regs[6] != 0ull && zf_mipu_ptr_valid(regs[6], ZF_MIPU_S1_MIN_BYTES) &&
            mipu_grade_active_now(st, 0) && st->lv_s0_ok != 0u && ((st->iso_mask & 4u) != 0u)) {
            mipu_compose_m1_cmat(st, regs[6], ZF_MIPU_S1_PRIMARY_COL_OFF, 0);
            st->lv_s1_apply_count = st->lv_s1_apply_count + 1u;
        }
        break;

    case ZF_MIPU_SLOT_STILL_FE_S1:
    case ZF_MIPU_SLOT_STILL_BE_S1: {
        uint32_t s0_ok = (slot == ZF_MIPU_SLOT_STILL_FE_S1) ? st->still_fe_s0_ok : st->still_s0_ok;
        if (regs[6] != 0ull && zf_mipu_ptr_valid(regs[6], ZF_MIPU_S1_STILL_MIN_BYTES) &&
            mipu_grade_active_now(st, 1) && s0_ok != 0u && ((st->iso_mask & 4u) != 0u)) {
            mipu_compose_m1_cmat(st, regs[6], ZF_MIPU_S1_STILL_COL_OFF, 1);
            st->still_s1_apply_count = st->still_s1_apply_count + 1u;
        }
        break;
    }

    case ZF_MIPU_SLOT_LV_S2:
        st->last_disp_va = zf_disp_va_state();
        curve_s2_after(st, regs);
        if (regs[6] != 0ull) {
            mipu_apply_s2_common(st, &st->lv_pipe, regs[6],
                                 ZF_MIPU_S2_LV_COL_OFF, ZF_MIPU_S2_LV_FLG_OFF,
                                 ZF_MIPU_S2_LV_MIN_BYTES, 0, 0);
        }
        if (st->lv_init_need_rearm != 0u) {
            if (zf_mipu_ptr_valid(ZF_LV_INIT_DONE_VA, 1ull)) {
                *(volatile uint8_t *)(uintptr_t)ZF_LV_INIT_DONE_VA = 1u;
                __asm__ volatile("dmb ishst" ::: "memory");
            }
            st->lv_init_need_rearm = 0u;
            if (regs[6] != 0ull) {
                if (st->lv_upload_hook_attached != 0u) {
                    st->lv_pending_flush_out_s2 = regs[6];
                    st->lv_pending_flush_seq    = st->lv_s2_cur_seq;
                    __asm__ volatile("dmb ishst" ::: "memory");
                    __atomic_store_n(&zf_sync()->lv_pending_flush_valid, 1u, __ATOMIC_RELEASE);
                } else {
                    mipu_lv_flush_static_hw_tables(st, regs[6]);
                }
            }
        }
        zf_lut_lv_tick();
        break;

    case ZF_MIPU_SLOT_STILL_FE_S2:
        curve_s2_after(st, regs);
        if (regs[6] != 0ull) {
            mipu_apply_s2_common(st, &st->still_pipe, regs[6],
                                 ZF_MIPU_S2_STILL_COL_OFF, ZF_MIPU_S2_STILL_FLG_OFF,
                                 ZF_MIPU_S2_STILL_MIN_BYTES, 1, 0);
        }
        break;

    case ZF_MIPU_SLOT_STILL_BE_S2: {
        int force_bypass = 0;
        curve_s2_after(st, regs);
        if (regs[7] != 0ull) force_bypass = read_still_be_heif(st, regs[7]);
        if (regs[6] != 0ull) {
            mipu_apply_s2_common(st, &st->still_pipe, regs[6],
                                 ZF_MIPU_S2_STILL_COL_OFF, ZF_MIPU_S2_STILL_FLG_OFF,
                                 ZF_MIPU_S2_STILL_MIN_BYTES, 1, force_bypass);
        }
        break;
    }
    case ZF_HOOK_SLOT_PNG_GET_0:
    case ZF_HOOK_SLOT_PNG_GET_1:
        zf_png_service_after(regs);
        break;
    case ZF_HOOK_SLOT_LV_DISP_SUB:
        zf_photo_fx_lv_disp_after(regs);
        break;
    default:
        break;
    }
}
