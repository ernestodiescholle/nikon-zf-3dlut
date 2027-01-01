/* SPDX-License-Identifier: GPL-3.0-only */
/* Z52-Aligned Photo FX Runtime (Nikon Zf C3.01):
 *   - Soft Focus (White/Black Mist 1/4, 1/2, 1) & Film Grain (Fuji 400 / HP5 L/M/H)
 *   - Retained-pair zero-tearing LiveView preview (Slots 13 & 14) + Z52 Style-2 68x30 OSD badge
 *   - Still JPEG pre-encode (Slots 11 & 12), auto-bypassing HSFC+ C15/C30, Video, Menu/Playback
 *   - Pure-RO (.data = 0, .bss = 0); all atomics live in WBWA 0x0A02817A00 / 0x0A02818100. */
#include "zf_photo_fx.h"
#include "zf_plugin_state.h"

_Static_assert(sizeof(((ZfPluginState *)0)->hdf_scratch_raw[0]) == sizeof(ZfHdfScratch),
               "hdf_scratch_raw slot size must match ZfHdfScratch");
_Static_assert(sizeof(((ZfPluginState *)0)->still_lv3d_scratch_raw[0]) >= 9216u,
               "still_lv3d_scratch_raw slot size must hold dy0[3072]+dy1[3072]+ax[3072]");

static ZfHdfScratch *fx_get_still_scratch(uint32_t idx)
{
    ZfPluginState *ps = zf_lut_state();
    return (ZfHdfScratch *)(uintptr_t)((idx & 1u) ? ps->still_sc1_ptr : ps->still_sc0_ptr);
}

static ZfHdfScratch *fx_get_hdf_scratch(uint32_t slot)
{
    if ((slot & 1u) != 0u) {
        return fx_get_still_scratch(0u);
    }
    uint64_t raw = (uint64_t)(uintptr_t)&zf_lut_state()->hdf_scratch_raw[0][0];
    uint64_t cached = zf_mem_to_cacheable(raw, (uint64_t)sizeof(ZfHdfScratch));
    return (ZfHdfScratch *)(uintptr_t)cached;
}

static uint8_t *fx_get_still_lv3d_scratch(uint32_t idx)
{
    uint64_t raw = (uint64_t)(uintptr_t)&zf_lut_state()->still_lv3d_scratch_raw[idx & 1u][0];
    uint64_t cached = zf_mem_to_cacheable(raw, 9280ull);
    return (uint8_t *)(uintptr_t)cached;
}

#define FX_JPEG_R_MODE      0x0000u
#define FX_JPEG_R_FMT       0x0400u /* bits [1:0]: 0=NV16 (4:2:2), 1=NV12 (4:2:0), 2=YUV444 */
#define FX_JPEG_R_Y_STRIDE  0x0410u
#define FX_JPEG_R_UV_STRIDE 0x0414u
#define FX_JPEG_R_WIDTH     0x0418u
#define FX_JPEG_R_HEIGHT    0x041cu
#define FX_JPEG_R_Y_ADDR    0x0430u
#define FX_JPEG_R_UV_ADDR   0x0434u
#define FX_JPEG_MODE_ENCODE 0x31u
#define FX_JPEG_MAX_W       8192u
#define FX_JPEG_MAX_H       6144u
#define FX_JPEG_MAX_STRIDE  16384u
#define FX_JPEG_MAX_PLANE   (64ull * 1024ull * 1024ull)

#define ZF_OSD_GFX_DONE_CB_VA    0x0000000a0305a9c0ull
#define ZF_LCD_VSYNC_CB_VA       0x0000000a02f74f70ull /* task-context LCD VSync slot 0 -> 0x402de2b0 */
#define ZF_EVF_VSYNC_CB_VA       0x0000000a02f74f78ull /* task-context EVF VSync slot 1 -> 0x402cfea4 */
#define ZF_LCD_VSYNC_AUX_CB_VA   0x0000000a02f74f80ull /* task-context LCD VSync slot 3 (unused by stock!) */
#define ZF_ORIG_LCD_VSYNC_CB_VA  0x00000000402de2b0ull
#define ZF_ORIG_EVF_VSYNC_CB_VA  0x00000000402cfea4ull
#define ZF_UI_PAGE_MGR_PTR_VA    0x0000000a03401c20ull
#define ZF_HUD_PC_SLOT_DESC_VA   0x0000000a02834648ull /* *(u64*)(0x429e86c8 + 0x23 * 8) */
#define ZF_WB_QUICK_OVL_VA       0x0000000a034582a1ull /* set to 1 by 0x4045f0d8 */

typedef void (*zf_vsync_cb_fn)(uint32_t a0, uint64_t a1);

static inline uint64_t fx_at_s1e1r(uint64_t va)
{
    uint64_t par;
    __asm__ volatile("at s1e1r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    return par;
}

uint64_t zf_mem_to_pa(uint64_t addr, uint64_t len)
{
    uint64_t p0, p1;
    if (addr == 0ull || len == 0ull) return 0ull;
    if ((addr >> 34) == 3ull) addr -= 0x400000000ull;
    if (addr < ZF_DRAM_BASE || addr >= ZF_DRAM_LIMIT || len > (ZF_DRAM_LIMIT - addr)) {
        return 0ull;
    }
    p0 = fx_at_s1e1r(addr);
    p1 = fx_at_s1e1r(addr + len - 1ull);
    if (((p0 | p1) & 1ull) != 0ull) return 0ull;
    if (((p0 >> 56) & 0xffu) == 0u || ((p1 >> 56) & 0xffu) == 0u) return 0ull;
    return (p0 & 0x0000fffffffff000ull) | (addr & 0xfffu);
}

static inline uint64_t fx_read_cntvct(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
}

uint64_t zf_mem_to_cacheable(uint64_t addr, uint64_t len)
{
    uint64_t base, alias, end_va, end_alias, p0, p1, q0, q1;
    if (addr == 0ull || len == 0ull) return 0ull;
    if ((addr >> 34) == 3ull) return addr; /* Already in WB alias 0x0C..0x0F */
    base = addr;
    if (!((base >= 0x800000000ull && base < 0x900000000ull) ||
          (base >= 0xa04000000ull && base < 0xa80000000ull))) {
        p0 = fx_at_s1e1r(base);
        return ((p0 & 1ull) == 0ull && ((p0 >> 56) & 0xffu) == 0xffu) ? base : 0ull;
    }
    end_va = base + len - 1ull;
    if (end_va < base) return 0ull;
    alias = base + 0x400000000ull;
    end_alias = end_va + 0x400000000ull;
    p0 = fx_at_s1e1r(base);
    p1 = fx_at_s1e1r(alias);
    q0 = fx_at_s1e1r(end_va);
    q1 = fx_at_s1e1r(end_alias);
    if (((p0 | p1 | q0 | q1) & 1ull) == 0ull &&
        (p0 & 0x0000fffffffff000ull) == (p1 & 0x0000fffffffff000ull) &&
        (q0 & 0x0000fffffffff000ull) == (q1 & 0x0000fffffffff000ull) &&
        ((p1 >> 56) & 0xffu) == 0xffu &&
        ((q1 >> 56) & 0xffu) == 0xffu) {
        return alias;
    }
    return 0ull;
}

static inline uint32_t fx_mmio_rd32(uint64_t base, uint32_t off)
{
    return *(const volatile uint32_t *)(uintptr_t)(base + (uint64_t)off);
}

static inline uint32_t fx_shoot_mode(void)
{
    return *(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA;
}

static inline uint32_t fx_disp_state(void)
{
    return *(const volatile uint32_t *)(uintptr_t)ZF_DISP_VA_STATE_VA;
}

static inline int fx_is_hsfc_active(void)
{
    return (*(const volatile uint32_t *)(uintptr_t)ZF_STILL_IMB_LAYOUT_SEL_VA == 1u) ? 1 : 0;
}

static inline uint64_t fx_direct_y_pa(uint64_t disp_base)
{
    const volatile uint32_t *r = (const volatile uint32_t *)(uintptr_t)disp_base;
    uint64_t lo, hi;
    if ((r[ZF_DISP_DIRECT_CTRL / 4u] & 3u) != 3u) return 0ull;
    lo = r[ZF_DISP_DIRECT_Y / 4u];
    hi = r[ZF_DISP_DIRECT_Y / 4u + 1u] & 15u;
    return zf_mem_to_pa(lo | (hi << 32), 1ull);
}

static inline int fx_lv_node_matches(uint64_t base, uint64_t node,
                                     uint64_t y, uint64_t uv, uint32_t fmt)
{
    uint64_t off = node - (base + ZF_LV_QUEUE_FIRST);
    if (off >= 8ull * ZF_LV_QUEUE_NODE_SIZE || (off % ZF_LV_QUEUE_NODE_SIZE) != 0ull) return 0;
    return *(const volatile uint8_t *)(uintptr_t)node == 1u &&
           *(const volatile uint64_t *)(uintptr_t)(node + 0xb0u) == ZF_LV_RELEASE_FN &&
           *(const volatile uint64_t *)(uintptr_t)(node + 0x20u) == y &&
           *(const volatile uint64_t *)(uintptr_t)(node + 0x28u) == uv &&
           *(const volatile uint32_t *)(uintptr_t)(node + 0x30u) == fmt;
}

/* Verified in 0x40cdab08..0x40cdabc0: ZF_LV_QUEUE_VA has a 2-stage retention shift register
 * (+0xa58 = prev[-1], +0xa60 = prev[0], +0xa68 = prev[+1] death-row).
 * - fx_lv_retained(): strict Slot-13 pre-grading check requiring prev[-1] == 0 and prev[0] == node
 *   so old_y cannot be evicted while Slot 13 reads it into a dedicated shadow scanout slot. */
static inline int fx_lv_retained(uint64_t y, uint64_t uv, uint32_t fmt)
{
    uint32_t i;
    for (i = 0u; i < 4u; ++i) {
        uint64_t base, node;
        const volatile uint64_t *prev;
        if (i == 1u) continue;
        base = ZF_LV_QUEUE_VA + (uint64_t)i * ZF_LV_QUEUE_STRIDE;
        prev = (const volatile uint64_t *)(uintptr_t)(base + ZF_LV_QUEUE_PREV);
        if (prev[-1] != 0ull) continue;
        node = *prev;
        if (fx_lv_node_matches(base, node, y, uv, fmt) && prev[-1] == 0ull && *prev == node) {
            return 1;
        }
    }
    return 0;
}

static void fx_publish_held(volatile ZfPhotoFxState *st,
                            uint64_t y, uint64_t uv, uint64_t primed_y,
                            uint32_t fmt, uint32_t post_fp, uint32_t cfg,
                            uint32_t strides, uint32_t crop_xy, uint32_t crop_wh,
                            uint64_t desc)
{
    uint32_t cur = __atomic_load_n(&st->held_idx, __ATOMIC_ACQUIRE) & 1u;
    uint32_t nxt = cur ^ 1u;
    st->held[nxt].y        = y;
    st->held[nxt].uv       = uv;
    st->held[nxt].primed_y = primed_y;
    st->held[nxt].fmt      = fmt;
    st->held[nxt].post_fp  = post_fp;
    st->held[nxt].cfg      = cfg;
    st->held[nxt].strides  = strides;
    st->held[nxt].crop_xy  = crop_xy;
    st->held[nxt].crop_wh  = crop_wh;
    st->held_desc          = desc;
    __atomic_store_n(&st->held_bridged, 0u, __ATOMIC_RELEASE);
    __asm__ volatile("dmb ishst" ::: "memory");
    __atomic_store_n(&st->held_idx, nxt, __ATOMIC_RELEASE);
}

static void fx_clear_held(volatile ZfPhotoFxState *st)
{
    st->held[0].y        = 0ull;
    st->held[0].primed_y = 0ull;
    st->held[1].y        = 0ull;
    st->held[1].primed_y = 0ull;
    st->held_desc        = 0ull;
    __atomic_store_n(&st->held_bridged, 0u, __ATOMIC_RELEASE);
    __asm__ volatile("dmb ishst" ::: "memory");
}

/* If st->input_y was cleared or changed while an ISP LiveView queue is actively streaming,
 * recover the DMA-complete retained prev[0] (+0xa60) pair from the same queue that owns cur_y
 * so Slot 13 never mutates an un-retained racing-beam incoming buffer. */
static int fx_lv_recover_queue_prev0(uint64_t cur_y, uint64_t cur_uv, uint32_t fmt,
                                     uint64_t *old_y_out, uint64_t *old_uv_out)
{
    uint32_t i, n;
    for (i = 0u; i < 4u; ++i) {
        uint64_t base, prev0, off, oy, ouv;
        const volatile uint64_t *prev;
        int owns_cur = 0;
        if (i == 1u) continue;
        base = ZF_LV_QUEUE_VA + (uint64_t)i * ZF_LV_QUEUE_STRIDE;
        if (zf_mem_to_pa(base, ZF_LV_QUEUE_STRIDE) == 0ull) continue;
        prev = (const volatile uint64_t *)(uintptr_t)(base + ZF_LV_QUEUE_PREV);
        if (prev[-1] != 0ull) continue;
        prev0 = prev[0];
        off = prev0 - (base + ZF_LV_QUEUE_FIRST);
        if (off >= 8ull * ZF_LV_QUEUE_NODE_SIZE || (off % ZF_LV_QUEUE_NODE_SIZE) != 0ull) continue;
        if (*(const volatile uint8_t *)(uintptr_t)prev0 != 1u ||
            *(const volatile uint64_t *)(uintptr_t)(prev0 + 0xb0u) != ZF_LV_RELEASE_FN ||
            *(const volatile uint32_t *)(uintptr_t)(prev0 + 0x30u) != fmt) {
            continue;
        }
        for (n = 0u; n < 8u; ++n) {
            uint64_t nd = base + ZF_LV_QUEUE_FIRST + (uint64_t)n * ZF_LV_QUEUE_NODE_SIZE;
            if (*(const volatile uint64_t *)(uintptr_t)(nd + 0xb0u) == ZF_LV_RELEASE_FN &&
                *(const volatile uint64_t *)(uintptr_t)(nd + 0x20u) == cur_y &&
                *(const volatile uint64_t *)(uintptr_t)(nd + 0x28u) == cur_uv &&
                *(const volatile uint32_t *)(uintptr_t)(nd + 0x30u) == fmt) {
                owns_cur = 1;
                break;
            }
        }
        if (!owns_cur) continue;
        oy  = *(const volatile uint64_t *)(uintptr_t)(prev0 + 0x20u);
        ouv = *(const volatile uint64_t *)(uintptr_t)(prev0 + 0x28u);
        if (oy != 0ull && ouv != 0ull && oy != cur_y &&
            fx_lv_node_matches(base, prev0, oy, ouv, fmt) &&
            prev[-1] == 0ull && prev[0] == prev0) {
            *old_y_out  = oy;
            *old_uv_out = ouv;
            return 1;
        }
    }
    return 0;
}

/* Returns 1 if (y, uv, fmt) belongs to an authentic EXPEED 7 ISP LiveView buffer
 * (active/popped ZF_LV_QUEUE_VA ring nodes with ZF_LV_RELEASE_FN, queue wakeup snapshot
 * at +0x9a8/+2504 verified at 0x40cdae88, or the two 6-slot ISP LV ring pools at
 * 0x0a03c7ec90 / 0x0a03c7ed00 verified in 0x40e5e9fc), strictly excluding Playback JPEGs. */
static int fx_lv_is_isp_queue_frame(uint64_t y, uint64_t uv, uint32_t fmt)
{
    static const uint64_t k_isp_lv_pools[2] = {
        0x0000000a03c7ec90ull,
        0x0000000a03c7ed00ull,
    };
    uint32_t i, n, p;
    if (y == 0ull || uv == 0ull) return 0;
    if (fmt != ZF_LV_FMT_NV16_8BIT && fmt != ZF_LV_FMT_NV12_8BIT) return 0;
    for (i = 0u; i < 4u; ++i) {
        uint64_t base;
        const volatile uint64_t *prev;
        if (i == 1u) continue;
        base = ZF_LV_QUEUE_VA + (uint64_t)i * ZF_LV_QUEUE_STRIDE;
        if (zf_mem_to_pa(base, ZF_LV_QUEUE_STRIDE) == 0ull) continue;
        prev = (const volatile uint64_t *)(uintptr_t)(base + ZF_LV_QUEUE_PREV);
        if (fx_lv_node_matches(base, prev[-1], y, uv, fmt) ||
            fx_lv_node_matches(base, prev[0], y, uv, fmt)) {
            return 1;
        }
        if (*(const volatile uint8_t *)(uintptr_t)(base + 2472u) != 0u &&
            *(const volatile uint64_t *)(uintptr_t)(base + 2504u) == y &&
            *(const volatile uint64_t *)(uintptr_t)(base + 2512u) == uv &&
            *(const volatile uint32_t *)(uintptr_t)(base + 2520u) == fmt) {
            return 1;
        }
        for (n = 0u; n < 8u; ++n) {
            uint64_t node = base + ZF_LV_QUEUE_FIRST + (uint64_t)n * ZF_LV_QUEUE_NODE_SIZE;
            if (*(const volatile uint64_t *)(uintptr_t)(node + 0xb0u) == ZF_LV_RELEASE_FN &&
                *(const volatile uint64_t *)(uintptr_t)(node + 0x20u) == y &&
                *(const volatile uint64_t *)(uintptr_t)(node + 0x28u) == uv &&
                *(const volatile uint32_t *)(uintptr_t)(node + 0x30u) == fmt) {
                return 1;
            }
        }
    }
    for (p = 0u; p < 2u; ++p) {
        uint64_t pool = k_isp_lv_pools[p];
        if (zf_mem_to_pa(pool, 96ull) != 0ull) {
            for (n = 0u; n < 6u; ++n) {
                if (*(const volatile uint64_t *)(uintptr_t)(pool + (uint64_t)n * 16ull) == y) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

#define ZF_DISP_SET_PLANE_FN   ((uint32_t (*)(void *, uint32_t, uint64_t *))0x00000000402b37e0ull)
#define ZF_DISP_CH2_UNIT_PTR   0x0000000a02f84a70ull

/* Returns 1 iff Mode 1 17^3 NEON 3D-LV is active right now (Photo Color mode, non-HSFC, no A/B hold). */
static inline int fx_lv3d_active_now(void)
{
    return (fx_shoot_mode() == 0u &&
            *(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA == 0u &&
            !fx_is_hsfc_active() &&
            __atomic_load_n(&zf_sync()->ab_compare_held, __ATOMIC_ACQUIRE) == 0u &&
            __atomic_load_n(&zf_sync()->lv3d_active, __ATOMIC_ACQUIRE) != 0u) ? 1 : 0;
}

static inline int fx_lv_any_active(volatile const ZfPhotoFxState *st)
{
    /* V8.4.9: Hold LV passthrough until boot ZFLUT.CFG + .cube + 17^3 LV3D load completes atomically! */
    if (__atomic_load_n(&zf_lut_state()->cfg_loaded, __ATOMIC_ACQUIRE) == 0u) {
        return 0;
    }
    /* V8.4.2: LiveView engages CPU for Mist/HDF, switchable LV Light Leak, or Mode 1 3D-LV. */
    return (st->mist_mode != ZF_PHOTO_FX_MIST_OFF ||
            ZF_PHOTO_FX_LEAK_IS_LV(st->leak_mode) ||
            fx_lv3d_active_now()) ? 1 : 0;
}

static ZfLvLeakCache *fx_get_lv_leak_cache(void)
{
    uint64_t raw = (uint64_t)(uintptr_t)&zf_lut_state()->lv_leak_cache_raw[0];
    uint64_t cached = zf_mem_to_cacheable(raw, (uint64_t)sizeof(ZfLvLeakCache));
    return (ZfLvLeakCache *)(uintptr_t)(cached ? cached : raw);
}

static const ZfLv3dLut *fx_get_lv3d_slot(uint32_t slot)
{
    uint64_t raw = (uint64_t)(uintptr_t)&zf_lut_state()->lv3d_slots_raw[slot & 1u][0];
    uint64_t cached = zf_mem_to_cacheable(raw, (uint64_t)sizeof(ZfLv3dLut));
    return (const ZfLv3dLut *)(uintptr_t)(cached ? cached : raw);
}

static const ZfLv3dLut *fx_lv3d_acquire_slot_ex(uint32_t *out_idx, uint32_t *out_gen, int require_lv_active)
{
    ZfPluginSync *sy = zf_sync();
    uint32_t attempt;
    for (attempt = 0u; attempt < 2u; ++attempt) {
        uint32_t idx = __atomic_load_n(&sy->lv3d_active_idx, __ATOMIC_ACQUIRE) & 1u;
        uint32_t rdy = require_lv_active
            ? __atomic_load_n(&sy->lv3d_active, __ATOMIC_ACQUIRE)
            : __atomic_load_n(&sy->lv3d_ready,  __ATOMIC_ACQUIRE);
        if (rdy == 0u) return (const ZfLv3dLut *)0;
        (void)__atomic_fetch_add(&sy->lv3d_readers[idx], 1u, __ATOMIC_ACQ_REL);
        rdy = require_lv_active
            ? __atomic_load_n(&sy->lv3d_active, __ATOMIC_ACQUIRE)
            : __atomic_load_n(&sy->lv3d_ready,  __ATOMIC_ACQUIRE);
        if (rdy == 0u) {
            (void)__atomic_fetch_sub(&sy->lv3d_readers[idx], 1u, __ATOMIC_RELEASE);
            return (const ZfLv3dLut *)0;
        }
        if ((__atomic_load_n(&sy->lv3d_active_idx, __ATOMIC_ACQUIRE) & 1u) == idx) {
            const ZfLv3dLut *lut = fx_get_lv3d_slot(idx);
            if (lut && lut->magic == ZF_LV3D_MAGIC) {
                if (out_idx) *out_idx = idx;
                if (out_gen) *out_gen = __atomic_load_n(&sy->lv3d_gen, __ATOMIC_ACQUIRE);
                return lut;
            }
            (void)__atomic_fetch_sub(&sy->lv3d_readers[idx], 1u, __ATOMIC_RELEASE);
            return (const ZfLv3dLut *)0;
        }
        (void)__atomic_fetch_sub(&sy->lv3d_readers[idx], 1u, __ATOMIC_RELEASE);
    }
    return (const ZfLv3dLut *)0;
}

static inline const ZfLv3dLut *fx_lv3d_acquire_slot(uint32_t *out_idx, uint32_t *out_gen)
{
    return fx_lv3d_acquire_slot_ex(out_idx, out_gen, 1);
}

static inline void fx_lv3d_release_slot(uint32_t slot_idx)
{
    (void)__atomic_fetch_sub(&zf_sync()->lv3d_readers[slot_idx & 1u], 1u, __ATOMIC_RELEASE);
}

int zf_still_try_grade_lv3d(uint8_t *y_ptr, uint8_t *uv_ptr,
                            uint32_t w, uint32_t h,
                            uint32_t y_stride, uint32_t uv_stride,
                            uint32_t r_start, uint32_t r_end,
                            uint32_t expected_lut_cfg, uint32_t fast_8x2)
{
    ZfPluginSync *sy = zf_sync();
    uint32_t lv3d_idx = 0u, s_try, claimed_sc = 2u;
    const ZfLv3dLut *lv3d;
    uint8_t *sc_9k = (uint8_t *)0;
    ZfStillLv3dParams p;

    if (!y_ptr || !uv_ptr || w < 2u || w > 6144u || h < 2u || r_end > h) return 0;
    lv3d = fx_lv3d_acquire_slot_ex(&lv3d_idx, (uint32_t *)0, 0);
    if (!lv3d) return 0;
    if (lv3d->lut_cfg != expected_lut_cfg) {
        fx_lv3d_release_slot(lv3d_idx);
        return 0;
    }

    for (s_try = 0u; s_try < 2u; ++s_try) {
        uint32_t cand = ((w < 2000u ? 1u : 0u) ^ s_try) & 1u;
        uint8_t *cand_sc = fx_get_still_lv3d_scratch(cand);
        if (cand_sc &&
            __atomic_exchange_n(&sy->still_lv3d_busy[cand], 1u, __ATOMIC_ACQUIRE) == 0u) {
            sc_9k = cand_sc;
            claimed_sc = cand;
            break;
        }
    }
    if (!sc_9k) {
        fx_lv3d_release_slot(lv3d_idx);
        return 0;
    }

    p.y_buf    = y_ptr;
    p.uv_buf   = uv_ptr;
    p.w        = w;
    p.h        = h;
    p.ystride  = y_stride;
    p.uvstride = uv_stride;
    p.is_nv12  = 0u;
    p.r_start  = r_start;
    p.r_end    = r_end;
    p.fast_8x2 = fast_8x2 ? 1u : 0u;
    p.lv3d     = lv3d;
    p.work_9k  = sc_9k;
    zf_photo_fx_still_lv3d_tramp(&p);

    __atomic_store_n(&sy->still_lv3d_busy[claimed_sc], 0u, __ATOMIC_RELEASE);
    fx_lv3d_release_slot(lv3d_idx);
    return 1;
}

static inline void fx_lv_guard_init(volatile ZfLvPipeCache *c)
{
    uint32_t i;
    if (c->magic == ZF_LV_CACHE_MAGIC) return;
    c->guard_next = 0u;
    c->busy = 0u;
    c->frame_seq = 0u;
    c->last_bypass_reason = 0u;
    for (i = 0u; i < ZF_LV_GUARD_SLOTS; ++i) {
        c->guard_y_post_fp[i] = 0u;
        c->guard[i].y_pa = 0ull;
        c->guard[i].uv_pa = 0ull;
        c->guard[i].active_va = 0ull;
        c->guard[i].owner = 0u;
        c->guard[i].gen = 0u;
        c->guard[i].pre_fp = 0u;
        c->guard[i].post_fp = 0u;
        c->guard[i].crop_xy = 0u;
        c->guard[i].crop_wh = 0u;
    }
    __asm__ volatile("dmb ishst" ::: "memory");
    c->magic = ZF_LV_CACHE_MAGIC;
}

void zf_photo_fx_init(void)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    volatile uint8_t *raw = (volatile uint8_t *)st;
    uint32_t i;
    if (st->magic == ZF_PHOTO_FX_MAGIC && st->version == ZF_PHOTO_FX_VERSION) {
        return;
    }
    for (i = 0u; i < (uint32_t)sizeof(ZfPhotoFxState); ++i) raw[i] = 0u;
    st->version   = ZF_PHOTO_FX_VERSION;
    st->frame_seq = 1u;
    st->lv_warmup = 8u; /* Cold-boot lens-handshake / DMA-ring settle cooldown */
    __asm__ volatile("dmb ishst" ::: "memory");
    st->magic = ZF_PHOTO_FX_MAGIC;
    fx_lv_guard_init(zf_lv_pipe_cache());
}

static inline void fx_dcache_inv_nodsb(const void *addr, uint32_t len)
{
    uintptr_t p = ((uintptr_t)addr) & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
}

static uint32_t fx_lv_sample_fp(const uint8_t *y_crop, const uint8_t *uv_crop,
                                uint32_t w, uint32_t h,
                                uint32_t ystride, uint32_t uvstride,
                                int is_nv12, int inv_first)
{
    uint32_t ys[4] = {
        2u,
        (h >> 2) & ~1u,
        ((h * 3u) >> 2) & ~1u,
        (h > 6u) ? ((h - 4u) & ~1u) : 0u
    };
    uint32_t xs[4] = {
        4u,
        ((w * 3u) >> 3) & ~3u,
        ((w * 5u) >> 3) & ~3u,
        (w > 12u) ? ((w - 8u) & ~3u) : 0u
    };
    uint32_t r, c, hash = 2166136261u;
    if (inv_first) {
        for (r = 0u; r < 4u; ++r) {
            const uint8_t *yr = y_crop + (uint64_t)ys[r] * ystride;
            const uint8_t *uvr = uv_crop ? (uv_crop + (uint64_t)(is_nv12 ? (ys[r] >> 1) : ys[r]) * uvstride) : (const uint8_t *)0;
            for (c = 0u; c < 4u; ++c) {
                fx_dcache_inv_nodsb(yr + xs[c], 4u);
                if (uvr) fx_dcache_inv_nodsb(uvr + xs[c], 2u);
            }
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }
    for (r = 0u; r < 4u; ++r) {
        const uint8_t *yr = y_crop + (uint64_t)ys[r] * ystride;
        const uint8_t *uvr = uv_crop ? (uv_crop + (uint64_t)(is_nv12 ? (ys[r] >> 1) : ys[r]) * uvstride) : (const uint8_t *)0;
        for (c = 0u; c < 4u; ++c) {
            uint32_t x = xs[c];
            hash = (hash ^ yr[x]) * 16777619u;
            hash = (hash ^ yr[x + 1u]) * 16777619u;
            hash = (hash ^ yr[x + 2u]) * 16777619u;
            hash = (hash ^ yr[x + 3u]) * 16777619u;
            if (uvr) {
                hash = (hash ^ uvr[x]) * 16777619u;
                hash = (hash ^ uvr[x + 1u]) * 16777619u;
            }
        }
    }
    return hash;
}

uint32_t zf_still_sample_fp(uint64_t cy_va, uint64_t cuv_va,
                            uint32_t w, uint32_t h,
                            uint32_t ystride, uint32_t uvstride,
                            int is_nv12, int inv_first)
{
    const uint8_t *y_buf  = (const uint8_t *)(uintptr_t)cy_va;
    const uint8_t *uv_buf = (const uint8_t *)(uintptr_t)cuv_va;
    uint32_t ys[4], xs[4];
    uint32_t r, c, hash = 2166136261u;

    if (!y_buf || w < 8u || h < 8u) return 1u;
    /* Interior 20%..80% grid avoids 160x120 letterbox bars & corner date stamps */
    ys[0] = (h / 5u) & ~1u;
    ys[1] = ((h * 2u) / 5u) & ~1u;
    ys[2] = ((h * 3u) / 5u) & ~1u;
    ys[3] = ((h * 4u) / 5u) & ~1u;
    xs[0] = (w / 5u) & ~3u;
    xs[1] = ((w * 2u) / 5u) & ~3u;
    xs[2] = ((w * 3u) / 5u) & ~3u;
    xs[3] = ((w * 4u) / 5u) & ~3u;
    if (xs[3] + 4u > w) xs[3] = (w - 4u) & ~1u;

    if (inv_first) {
        for (r = 0u; r < 4u; ++r) {
            const uint8_t *yr  = y_buf + (uint64_t)ys[r] * ystride;
            const uint8_t *uvr = uv_buf
                ? (uv_buf + (uint64_t)(is_nv12 ? (ys[r] >> 1) : ys[r]) * uvstride)
                : (const uint8_t *)0;
            for (c = 0u; c < 4u; ++c) {
                fx_dcache_inv_nodsb(yr + xs[c], 4u);
                if (uvr) fx_dcache_inv_nodsb(uvr + xs[c], 2u);
            }
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }
    for (r = 0u; r < 4u; ++r) {
        const uint8_t *yr  = y_buf + (uint64_t)ys[r] * ystride;
        const uint8_t *uvr = uv_buf
            ? (uv_buf + (uint64_t)(is_nv12 ? (ys[r] >> 1) : ys[r]) * uvstride)
            : (const uint8_t *)0;
        for (c = 0u; c < 4u; ++c) {
            uint32_t x = xs[c];
            hash = (hash ^ yr[x])      * 16777619u;
            hash = (hash ^ yr[x + 1u]) * 16777619u;
            hash = (hash ^ yr[x + 2u]) * 16777619u;
            hash = (hash ^ yr[x + 3u]) * 16777619u;
            if (uvr) {
                hash = (hash ^ uvr[x])      * 16777619u;
                hash = (hash ^ uvr[x + 1u]) * 16777619u;
            }
        }
    }
    if (hash == 0u || hash == 0xffffffffu) hash = 1u;
    return hash;
}

static inline uint32_t fx_seed(uint32_t seq);

static uint32_t fx_roll_fresh_leak_seed(volatile ZfPhotoFxState *st, uint32_t avoid_seed)
{
    uint64_t cnt = fx_read_cntvct();
    uint32_t rtc_s = *(const volatile uint32_t *)(uintptr_t)ZF_RTC_SEC2000_VA;
    uint32_t ep = __atomic_load_n(&zf_sync()->capture_epoch, __ATOMIC_ACQUIRE);
    uint32_t mix = ep ^ (uint32_t)cnt ^ (uint32_t)(cnt >> 17) ^
                   (rtc_s * 0x85ebca6bu) ^ (st->frame_seq * 0x27d4eb2du) ^
                   (st->lv_frames * 0x165667b1u);
    uint32_t s = fx_seed(mix ^ 0x4c45414bu);
    if (s == 0u || s == avoid_seed) {
        s = fx_seed((s ^ 0x9e3779b9u) + 0x517cc1b7u);
        if (s == 0u || s == avoid_seed) s = (avoid_seed ^ 0x6d2b79f5u) | 1u;
    }
    return s;
}

static inline uint32_t fx_get_or_init_lv_leak_seed(volatile ZfPhotoFxState *st)
{
    uint32_t s = __atomic_load_n(&st->lv_leak_seed, __ATOMIC_ACQUIRE);
    if (s == 0u) {
        s = fx_roll_fresh_leak_seed(st, 0u);
        __atomic_store_n(&st->lv_leak_baked_epoch,
                         __atomic_load_n(&zf_sync()->capture_epoch, __ATOMIC_ACQUIRE),
                         __ATOMIC_RELEASE);
        __atomic_store_n(&st->lv_leak_seed, s, __ATOMIC_RELEASE);
    }
    return s;
}

static inline uint32_t fx_lv_cfg_mode(uint32_t lv_mist, uint32_t lv_leak_tier)
{
    return (lv_mist & 0xffu) ^ ((lv_leak_tier & 0xffu) << 24);
}

static inline uint32_t fx_lv_cfg_base(uint32_t lv_mist, uint32_t lv_leak_tier, uint32_t lv_leak_seed)
{
    uint32_t leak_mix = (lv_leak_tier != 0u)
        ? ((lv_leak_tier << 24) ^ ((lv_leak_seed ^ (lv_leak_seed >> 16)) << 8))
        : 0u;
    return (lv_mist & 0xffu) ^ leak_mix;
}

static inline uint32_t fx_seed(uint32_t seq)
{
    return (seq * 0x9e3779b1u) ^ 0x5a35f11au;
}

static void fx_reset_pair(volatile ZfPhotoFxState *st)
{
    fx_clear_held(st);
    st->pending_desc = 0ull;
    st->input_y = 0ull;
    st->input_uv = 0ull;
    st->last_lv_y_pa = 0ull;
    st->dim = 0u;
    st->strides = 0u;
    st->origin = 0u;
    st->end = 0u;
    st->fmt = 0u;
    st->cfg = 0u;
}

static void fx_draw_plus(const ZfOsdBadgeSurface *s,
                         uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                         ZfYuva fg, ZfYuva bg)
{
    (void)w; (void)h; (void)bg;
    zf_osd_badge_fill_box(s, x + 28u, y + 14u, 12u, 2u, fg, fg);
    zf_osd_badge_fill_box(s, x + 32u, y + 10u, 2u, 10u, fg, fg);
}

/* Lock-free equivalent of ZF_GET_UI_PAGE (0x403e49d4 + 0x403f37a0): returns top UI page ID (5u = LiveView). */
static uint32_t fx_ui_page_id_lockfree(void)
{
    uint64_t mgr, base, slot_va, top;
    uint32_t stride, cnt;

    if (zf_mem_to_pa(ZF_UI_PAGE_MGR_PTR_VA, 8ull) == 0ull) return 0xffffu;
    mgr = *(const volatile uint64_t *)(uintptr_t)ZF_UI_PAGE_MGR_PTR_VA;
    if ((mgr & 7ull) != 0ull || zf_mem_to_pa(mgr, 24ull) == 0ull) return 0xffffu;

    stride = *(const volatile uint32_t *)(uintptr_t)(mgr + 0u);
    cnt    = *(const volatile uint32_t *)(uintptr_t)(mgr + 8u);
    base   = *(const volatile uint64_t *)(uintptr_t)(mgr + 16u);
    if (cnt == 0u || cnt > 64u || stride == 0u || stride > 256u || (base & 7ull) != 0ull) {
        return 0xffffu;
    }
    slot_va = base + (uint64_t)stride * (uint64_t)(cnt - 1u);
    if (zf_mem_to_pa(slot_va, 8ull) == 0ull) return 0xffffu;
    top = *(const volatile uint64_t *)(uintptr_t)slot_va;
    if ((top & 3ull) != 0ull || zf_mem_to_pa(top, 4ull) == 0ull) return 0xffffu;
    return (uint32_t)*(const volatile uint16_t *)(uintptr_t)top;
}

/* Matches Nikon's own [PC] HUD slot 0x23 visibility check at 0x4042ad8c..0x4042adf8. */
static int fx_pc_hud_slot_visible(void)
{
    uint8_t n, i;
    uint64_t arr;

    if (zf_mem_to_pa(ZF_HUD_PC_SLOT_DESC_VA, 16ull) == 0ull) return 0;
    n   = *(const volatile uint8_t  *)(uintptr_t)(ZF_HUD_PC_SLOT_DESC_VA + 2u);
    arr = *(const volatile uint64_t *)(uintptr_t)(ZF_HUD_PC_SLOT_DESC_VA + 8u);
    if (n == 0u || n > 8u || (arr & 7ull) != 0ull ||
        zf_mem_to_pa(arr, (uint64_t)n * 0x50ull) == 0ull) {
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        if (*(const volatile uint8_t *)(uintptr_t)(arr + (uint64_t)i * 0x50ull + 1u) != 0u) {
            return 1;
        }
    }
    return 0;
}

static int fx_wb_quick_overlay_active(void)
{
    if (zf_mem_to_pa(ZF_WB_QUICK_OVL_VA, 1ull) == 0ull) return 0;
    return (*(const volatile uint8_t *)(uintptr_t)ZF_WB_QUICK_OVL_VA != 0u) ? 1 : 0;
}

static void fx_build_badge_draw(volatile ZfPhotoFxState *st, ZfOsdBadgeDraw *draw)
{
    uint8_t badge = 0u;
    uint32_t disp = fx_disp_state();
    uint32_t ui_page = fx_ui_page_id_lockfree();
    int pc_vis = fx_pc_hud_slot_visible();
    int wb_ovl = fx_wb_quick_overlay_active();

    st->last_hud_diag = (ui_page & 0xffffu) |
                        ((uint32_t)(pc_vis & 1) << 16) |
                        ((disp & 0xfu) << 20) |
                        ((uint32_t)(wb_ovl & 1) << 24);

    if ((st->mist_mode != 0u || st->grain_mode != 0u ||
         st->leak_mode != 0u || st->date_mode != 0u) &&
        !fx_is_hsfc_active() &&
        fx_shoot_mode() != 1u &&
        disp <= 1u &&
        ui_page == 5u &&
        pc_vis != 0 &&
        wb_ovl == 0) {
        int has_film = (st->leak_mode != 0u || st->date_mode != 0u) ? 1 : 0;
        int has_grn  = (st->grain_mode != 0u) ? 1 : 0;
        if (ZF_PHOTO_FX_MIST_IS_HDF(st->mist_mode)) {
            badge = has_film ? 8u : (has_grn ? 5u : 4u);
        } else if (st->mist_mode != 0u) {
            badge = has_film ? 7u : (has_grn ? 3u : 1u);
        } else {
            badge = has_film ? 6u : 2u;
        }
    }
    draw->tag_id     = badge;
    draw->text_x_off = (badge == 1u || badge == 6u) ? 8u : 15u;
    draw->text_y_off = 8u;
    draw->_pad0      = 0u;
    if (badge == 4u) {
        draw->text = "HDF";
    } else if (badge == 5u) {
        draw->text = "H G";
    } else if (badge == 8u) {
        draw->text = "H F";
    } else if (badge == 1u) {
        draw->text = "MIST";
    } else if (badge == 2u) {
        draw->text = "GRN";
    } else if (badge == 6u) {
        draw->text = "FILM";
    } else if (badge == 7u) {
        draw->text = "M F";
    } else {
        draw->text = "M G";
    }
    draw->fg         = (ZfYuva){ 235u, 128u, 128u, 0u };
    draw->bg         = (ZfYuva){  16u, 128u, 128u, 0u };
    draw->extra_draw = (badge == 3u || badge == 5u || badge == 7u || badge == 8u)
        ? fx_draw_plus : (zf_osd_badge_extra_fn)0;
}

typedef void (*zf_osd_gfx_done_cb_fn)(uint32_t disp_idx, uint32_t layer_mask, uint32_t buf_idx);

static int fx_badge_active_or_tracked(volatile const ZfPhotoFxState *st)
{
    return (st->mist_mode != 0u || st->grain_mode != 0u ||
            st->leak_mode != 0u || st->date_mode != 0u ||
            st->badge.planes[0] || st->badge.planes[1] || st->badge.planes[2]) ? 1 : 0;
}

static void zf_photo_fx_osd_gfx_done_cb(uint32_t disp_idx, uint32_t layer_mask, uint32_t buf_idx)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    ZfOsdBadgeDraw draw;

    if (st->orig_gfx_done_cb != 0ull) {
        ((zf_osd_gfx_done_cb_fn)(uintptr_t)st->orig_gfx_done_cb)(disp_idx, layer_mask, buf_idx);
    }
    if (st->magic != ZF_PHOTO_FX_MAGIC) return;
    if (!fx_badge_active_or_tracked(st)) {
        return;
    }
    st->gfx_cb_hits = st->gfx_cb_hits + 1u;
    fx_build_badge_draw(st, &draw);
    st->last_badge_tag = (uint32_t)draw.tag_id;
    zf_osd_badge_post_gfx(&st->badge, disp_idx, layer_mask, buf_idx, &draw);
}

/* Front-buffer safety-net badge sync: when zf_osd_badge_pre_flip already painted the back-buffer
 * before VSync, badge_paint_surface_seen sees first == tag and exits in < 1 us with zero pixel writes! */
static void fx_update_badge(volatile ZfPhotoFxState *st, int force)
{
    ZfOsdBadgeDraw draw;
    (void)force;
    fx_build_badge_draw(st, &draw);
    st->last_badge_tag = (uint32_t)draw.tag_id;
    zf_osd_badge_sync(&st->badge, &draw);
}

static void fx_attach_vsync_hooks(volatile ZfPhotoFxState *st, int count_heal);

static void zf_photo_fx_lcd_vsync_cb(uint32_t a0, uint64_t a1)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    uint64_t orig = st->orig_lcd_vsync_cb ? st->orig_lcd_vsync_cb : ZF_ORIG_LCD_VSYNC_CB_VA;
    if (st->magic == ZF_PHOTO_FX_MAGIC) {
        uint64_t dy = fx_direct_y_pa(ZF_DISP1_BASE);
        if (dy != 0ull) {
            __atomic_store_n(&st->vsync_latched_y_pa, dy, __ATOMIC_RELEASE);
        }
        if (fx_badge_active_or_tracked(st)) {
            st->vsync_cb_hits = st->vsync_cb_hits + 1u;
            fx_update_badge(st, 0);
        }
    }
    ((zf_vsync_cb_fn)(uintptr_t)orig)(a0, a1);
}

static void zf_photo_fx_lcd_vsync_aux_cb(uint32_t a0, uint64_t a1)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    uint64_t cur;
    (void)a0; (void)a1;
    if (st->magic != ZF_PHOTO_FX_MAGIC) return;
    {
        uint64_t dy = fx_direct_y_pa(ZF_DISP1_BASE);
        if (dy != 0ull) {
            __atomic_store_n(&st->vsync_latched_y_pa, dy, __ATOMIC_RELEASE);
        }
    }
    if (zf_mem_to_pa(ZF_LCD_VSYNC_CB_VA, 8ull) == 0ull) return;
    cur = *(const volatile uint64_t *)(uintptr_t)ZF_LCD_VSYNC_CB_VA;
    if (cur >= 0x40160000ull && cur < 0x448d7000ull) {
        fx_attach_vsync_hooks(st, 1);
        if (fx_badge_active_or_tracked(st)) {
            st->vsync_cb_hits = st->vsync_cb_hits + 1u;
            fx_update_badge(st, 0);
        }
    } else if (cur == 0ull) {
        if (fx_badge_active_or_tracked(st)) {
            st->vsync_cb_hits = st->vsync_cb_hits + 1u;
            fx_update_badge(st, 0);
        }
    }
}

static void zf_photo_fx_evf_vsync_cb(uint32_t a0, uint64_t a1)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    uint64_t orig = st->orig_evf_vsync_cb ? st->orig_evf_vsync_cb : ZF_ORIG_EVF_VSYNC_CB_VA;
    if (st->magic == ZF_PHOTO_FX_MAGIC) {
        uint64_t dy = fx_direct_y_pa(ZF_DISP0_BASE);
        if (dy != 0ull) {
            __atomic_store_n(&st->vsync_latched_y_pa, dy, __ATOMIC_RELEASE);
        }
        if (fx_badge_active_or_tracked(st)) {
            st->vsync_cb_hits = st->vsync_cb_hits + 1u;
            fx_update_badge(st, 0);
        }
    }
    ((zf_vsync_cb_fn)(uintptr_t)orig)(a0, a1);
}

static void fx_attach_vsync_hooks(volatile ZfPhotoFxState *st, int count_heal)
{
    uint64_t lcd_self = (uint64_t)(uintptr_t)&zf_photo_fx_lcd_vsync_cb;
    uint64_t aux_self = (uint64_t)(uintptr_t)&zf_photo_fx_lcd_vsync_aux_cb;
    uint64_t evf_self = (uint64_t)(uintptr_t)&zf_photo_fx_evf_vsync_cb;
    int changed = 0;

    if (zf_mem_to_pa(ZF_LCD_VSYNC_CB_VA, 8ull) != 0ull) {
        uint64_t cur = *(const volatile uint64_t *)(uintptr_t)ZF_LCD_VSYNC_CB_VA;
        if (cur >= 0x40160000ull && cur < 0x448d7000ull && cur != lcd_self) {
            st->orig_lcd_vsync_cb = cur;
            *(volatile uint64_t *)(uintptr_t)ZF_LCD_VSYNC_CB_VA = lcd_self;
            if (count_heal) st->vsync_heal_hits = st->vsync_heal_hits + 1u;
            changed = 1;
        }
    }
    if (zf_mem_to_pa(ZF_EVF_VSYNC_CB_VA, 8ull) != 0ull) {
        uint64_t cur = *(const volatile uint64_t *)(uintptr_t)ZF_EVF_VSYNC_CB_VA;
        if (cur >= 0x40160000ull && cur < 0x448d7000ull && cur != evf_self) {
            st->orig_evf_vsync_cb = cur;
            *(volatile uint64_t *)(uintptr_t)ZF_EVF_VSYNC_CB_VA = evf_self;
            if (count_heal) st->vsync_heal_hits = st->vsync_heal_hits + 1u;
            changed = 1;
        }
    }
    if (zf_mem_to_pa(ZF_LCD_VSYNC_AUX_CB_VA, 8ull) != 0ull) {
        uint64_t cur = *(const volatile uint64_t *)(uintptr_t)ZF_LCD_VSYNC_AUX_CB_VA;
        if (cur != aux_self && !(cur >= 0x40160000ull && cur < 0x448d7000ull)) {
            *(volatile uint64_t *)(uintptr_t)ZF_LCD_VSYNC_AUX_CB_VA = aux_self;
            changed = 1;
        }
    }
    if (changed) {
        __asm__ volatile("dmb ishst" ::: "memory");
    }
}

void zf_photo_fx_attach_gfx_hook(void)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    uint64_t self = (uint64_t)(uintptr_t)&zf_photo_fx_osd_gfx_done_cb;

    zf_photo_fx_init();
    if (zf_mem_to_pa(ZF_OSD_GFX_DONE_CB_VA, 8ull) != 0ull) {
        uint64_t cur = *(const volatile uint64_t *)(uintptr_t)ZF_OSD_GFX_DONE_CB_VA;
        if (cur >= 0x40160000ull && cur < 0x448d7000ull && cur != self) {
            st->orig_gfx_done_cb = cur;
        }
        *(volatile uint64_t *)(uintptr_t)ZF_OSD_GFX_DONE_CB_VA = self;
        __asm__ volatile("dmb ishst" ::: "memory");
    }
    fx_attach_vsync_hooks(st, 0);
}

typedef struct {
    uint32_t buf_w, buf_h, ystride, uvstride;
    uint32_t crop_x0, crop_x1, crop_y1, crop_w, crop_h, fmt, disp_state;
    int32_t  crop_y0;
} FxLvGeom;

/* Read geometry from committed display driver globals and override with per-descriptor fields
 * (verified in 0x402d65d8..0x402d6610 where desc = req + 8 and 0x402de928..0x402de960):
 *   desc + 0x04 (req + 0x0c): disp_state (remains 0/1 even when ZF_DISP_VA_STATE_VA is 7 on menu exit!)
 *   desc + 0x0c (req + 0x14): has_dim  -> +0x0e..+0x14 = buf_w, buf_h, ystride, uvstride
 *   desc + 0x16 (req + 0x1e): has_crop -> +0x18..+0x1e = crop_x0, crop_y0, crop_x1, crop_y1 */
static void fx_read_desc_geom(uint64_t desc, FxLvGeom *g)
{
    uint32_t dim = *(const volatile uint32_t *)(uintptr_t)ZF_DISP_DRV_DIM_VA;
    g->buf_w      = dim & 0xffffu;
    g->buf_h      = (dim >> 16) & 0x3fffu;
    g->ystride    = *(const volatile uint16_t *)(uintptr_t)ZF_DISP_DRV_Y_STRIDE_VA;
    g->uvstride   = *(const volatile uint16_t *)(uintptr_t)ZF_DISP_DRV_UV_STRIDE_VA;
    g->crop_x0    = *(const volatile uint16_t *)(uintptr_t)ZF_DISP_DRV_CROP_X0_VA;
    g->crop_y0    = (int32_t)*(const volatile int16_t *)(uintptr_t)ZF_DISP_DRV_CROP_Y0_VA;
    g->crop_x1    = *(const volatile uint16_t *)(uintptr_t)ZF_DISP_DRV_CROP_X1_VA;
    g->crop_y1    = *(const volatile uint16_t *)(uintptr_t)ZF_DISP_DRV_CROP_Y1_VA;
    g->crop_w     = 0u;
    g->crop_h     = 0u;
    g->fmt        = 0u;
    g->disp_state = fx_disp_state();
    if (desc != 0ull && (desc & 3ull) == 0ull && zf_mem_to_pa(desc, ZF_LV_DESC_MIN_SIZE) != 0ull) {
        g->disp_state = *(const volatile uint32_t *)(uintptr_t)(desc + 0x04ull);
        if (*(const volatile uint8_t *)(uintptr_t)(desc + 0x0cull) != 0u) {
            g->buf_w    = *(const volatile uint16_t *)(uintptr_t)(desc + 0x0eull);
            g->buf_h    = *(const volatile uint16_t *)(uintptr_t)(desc + 0x10ull);
            g->ystride  = *(const volatile uint16_t *)(uintptr_t)(desc + 0x12ull);
            g->uvstride = *(const volatile uint16_t *)(uintptr_t)(desc + 0x14ull);
        }
        if (*(const volatile uint8_t *)(uintptr_t)(desc + 0x16ull) != 0u) {
            g->crop_x0 = *(const volatile uint16_t *)(uintptr_t)(desc + 0x18ull);
            g->crop_y0 = (int32_t)*(const volatile int16_t *)(uintptr_t)(desc + 0x1aull);
            g->crop_x1 = *(const volatile uint16_t *)(uintptr_t)(desc + 0x1cull);
            g->crop_y1 = *(const volatile uint16_t *)(uintptr_t)(desc + 0x1eull);
        }
    }
}

static int fx_validate_8bit_y(uint64_t desc, FxLvGeom *g,
                              uint64_t *raw_y_out, uint64_t *y_pa_out,
                              uint64_t *y_va_out, uint64_t *y_bytes_out)
{
    uint32_t fmt, uy0, crop_w, crop_h;
    uint64_t raw_y, y_addr, y_bytes, y_pa, y_va;
    if ((desc & 3ull) != 0ull || zf_mem_to_pa(desc, ZF_LV_DESC_MIN_SIZE) == 0ull) return 0;
    fmt = *(const volatile uint32_t *)(uintptr_t)(desc + ZF_LV_DESC_FMT_OFF);
    if (fmt != ZF_LV_FMT_NV16_8BIT && fmt != ZF_LV_FMT_NV12_8BIT) return 0;
    if (g->crop_y0 < 0 || (g->crop_x0 & 1u) != 0u) return 0;
    uy0 = (uint32_t)g->crop_y0;
    if (g->crop_x1 <= g->crop_x0 || g->crop_y1 <= uy0) return 0;
    crop_w = g->crop_x1 - g->crop_x0;
    crop_h = g->crop_y1 - uy0;
    if (crop_w < 64u || crop_w > 2048u || crop_h < 64u || crop_h > 1536u) return 0;
    if (g->ystride == 0u || g->ystride > 4096u || g->crop_x0 + crop_w > g->ystride) return 0;
    if ((g->buf_w != 0u && g->crop_x0 + crop_w > g->buf_w) ||
        (g->buf_h != 0u && uy0 + crop_h > g->buf_h)) return 0;
    raw_y   = *(const volatile uint64_t *)(uintptr_t)(desc + ZF_LV_DESC_Y_VA_OFF);
    y_addr  = raw_y + (uint64_t)g->ystride * (uint64_t)uy0;
    y_bytes = (uint64_t)g->ystride * (uint64_t)crop_h;
    if (y_addr < raw_y) return 0;
    y_pa = zf_mem_to_pa(y_addr, y_bytes);
    y_va = zf_mem_to_cacheable(y_addr, y_bytes);
    if (!y_pa || !y_va) return 0;
    g->fmt = fmt; g->crop_w = crop_w; g->crop_h = crop_h;
    *raw_y_out = raw_y; *y_pa_out = y_pa; *y_va_out = y_va; *y_bytes_out = y_bytes;
    return 1;
}

static void fx_guard_record_y(volatile ZfLvPipeCache *c, uint64_t y_pa, uint64_t uv_pa,
                              uint64_t cfg_key, uint32_t crop_xy, uint32_t crop_wh, uint32_t stride,
                              uint32_t pre_fp, uint32_t post_fp,
                              uint32_t pre_y_fp, uint32_t post_y_fp)
{
    uint32_t i, slot = ZF_LV_GUARD_SLOTS;
    volatile ZfLvGuardEntry *e;
    for (i = 0u; i < ZF_LV_GUARD_SLOTS; ++i) {
        if (c->guard[i].y_pa == y_pa && c->guard[i].owner == ZF_LV_OWNER_PHOTO_FX) {
            slot = i;
            break;
        }
    }
    if (slot >= ZF_LV_GUARD_SLOTS) {
        slot = c->guard_next & (ZF_LV_GUARD_SLOTS - 1u);
        c->guard_next = (slot + 1u) & (ZF_LV_GUARD_SLOTS - 1u);
    }
    c->guard_y_post_fp[slot] = (post_y_fp != pre_y_fp) ? post_y_fp : 0u;
    e = &c->guard[slot];
    e->y_pa = y_pa; e->uv_pa = uv_pa; e->active_va = cfg_key; e->owner = ZF_LV_OWNER_PHOTO_FX;
    e->gen = stride; e->pre_fp = pre_fp; e->post_fp = post_fp;
    e->crop_xy = crop_xy; e->crop_wh = crop_wh;
    c->frame_seq = c->frame_seq + 1u;
}

#define FX_LV_REQ_COPY_BYTES 0x04c8u /* Exact 1,224-byte LV task req copied at 0x402d65c0 */

static uint8_t *fx_resolve_uv_crop(uint64_t raw_uv, uint32_t uy0, uint32_t crop_x0,
                                    uint32_t crop_h, uint32_t uvstride, uint32_t fmt)
{
    uint32_t is_nv12 = (fmt == ZF_LV_FMT_NV12_8BIT) ? 1u : 0u;
    uint32_t uv_y0, uv_rows;
    uint64_t uv_addr, uv_va;
    if (raw_uv == 0ull || uvstride == 0u || uvstride > 4096u) return (uint8_t *)0;
    if (is_nv12 && (uy0 & 1u) != 0u) return (uint8_t *)0;
    uv_y0   = is_nv12 ? (uy0 >> 1) : uy0;
    uv_rows = is_nv12 ? ((crop_h + 1u) >> 1) : crop_h;
    uv_addr = raw_uv + (uint64_t)uvstride * (uint64_t)uv_y0;
    if (uv_addr < raw_uv) return (uint8_t *)0;
    uv_va = zf_mem_to_cacheable(uv_addr, (uint64_t)uvstride * (uint64_t)uv_rows);
    return uv_va ? ((uint8_t *)(uintptr_t)uv_va + crop_x0) : (uint8_t *)0;
}

/* V8.4.9: Pick a free 64B-aligned shadow display output slot guaranteed NOT to be latched by
 * DISP0/DISP1 active scanout (vsync_latched_y_pa), NOT pending in DISP0/DISP1 shadow MMIO +0x0210
 * (fx_direct_y_pa), and NOT the currently published held[held_idx] slot. */
static int fx_pick_lv_shadow_slot(volatile ZfPhotoFxState *st,
                                  uint64_t y_bytes, uint64_t uv_bytes,
                                  uint64_t *out_y_nc, uint64_t *out_uv_nc,
                                  uint64_t *out_y_wbwa, uint64_t *out_uv_wbwa)
{
    ZfPluginState *ps = zf_lut_state();
    uint64_t nc_base   = ps->lv_shadow_nc_base;
    uint64_t wbwa_base = ps->lv_shadow_wbwa_base;
    uint32_t slot_sz   = ps->lv_shadow_slot_bytes;
    uint32_t slot_cnt  = ps->lv_shadow_slot_count;
    uint64_t y_cap     = (y_bytes  + 63ull) & ~63ull;
    uint64_t uv_cap    = (uv_bytes + 63ull) & ~63ull;
    uint32_t cur_hidx, pass, k;
    uint64_t pub0_pa, pub1_pa, d0_pa, d1_pa, vlat_pa;

    if (nc_base == 0ull || wbwa_base == 0ull || slot_cnt < 3u || slot_sz == 0u ||
        y_cap == 0ull || uv_cap == 0ull || (y_cap + uv_cap) > (uint64_t)slot_sz) {
        return 0;
    }
    cur_hidx = __atomic_load_n(&st->held_idx, __ATOMIC_ACQUIRE) & 1u;
    pub0_pa  = (st->held[cur_hidx].y != 0ull)      ? zf_mem_to_pa(st->held[cur_hidx].y, 1ull)      : 0ull;
    pub1_pa  = (st->held[cur_hidx ^ 1u].y != 0ull) ? zf_mem_to_pa(st->held[cur_hidx ^ 1u].y, 1ull) : 0ull;
    d0_pa    = fx_direct_y_pa(ZF_DISP0_BASE);
    d1_pa    = fx_direct_y_pa(ZF_DISP1_BASE);
    vlat_pa  = __atomic_load_n(&st->vsync_latched_y_pa, __ATOMIC_ACQUIRE);

    for (pass = 0u; pass < 2u; ++pass) {
        for (k = 1u; k <= slot_cnt; ++k) {
            uint32_t cand = (st->shadow_wr_idx + k) % slot_cnt;
            uint64_t c_nc = nc_base + (uint64_t)cand * (uint64_t)slot_sz;
            uint64_t c_pa = zf_mem_to_pa(c_nc, 1ull);
            if (c_pa == 0ull) continue;
            if (c_pa == pub0_pa || c_pa == d0_pa || c_pa == d1_pa || c_pa == vlat_pa) continue;
            if (pass == 0u && c_pa == pub1_pa) continue;
            st->shadow_wr_idx = cand;
            *out_y_nc    = c_nc;
            *out_uv_nc   = c_nc + y_cap;
            *out_y_wbwa  = wbwa_base + (uint64_t)cand * (uint64_t)slot_sz;
            *out_uv_wbwa = *out_y_wbwa + y_cap;
            return 1;
        }
    }
    return 0;
}

static inline void fx_lv_disp_redirect_only(
    volatile ZfPhotoFxState *st, uint64_t desc, uint64_t *disp_regs, FxLvGeom *g)
{
    uint32_t lv_mist = st->mist_mode;
    uint32_t lv_leak = ZF_PHOTO_FX_LEAK_IS_LV(st->leak_mode) ? ZF_PHOTO_FX_LEAK_BASE_TIER(st->leak_mode) : 0u;
    int use_fx = (lv_mist != ZF_PHOTO_FX_MIST_OFF || lv_leak != 0u) ? 1 : 0;
    int want_lut3d = fx_lv3d_active_now();
    volatile ZfLvPipeCache *cache = zf_lv_pipe_cache();
    uint64_t raw_y = 0ull, y_pa = 0ull, y_va = 0ull, y_bytes = 0ull, uv;
    uint32_t base_idx, cur_gen, exp_cfg, exp_str, exp_cxy, exp_cwh, uy0, uv_y0, stry;

    if (!use_fx && !want_lut3d) return;
    if (fx_shoot_mode() == 1u || g->disp_state > 2u) return;
    if (!fx_validate_8bit_y(desc, g, &raw_y, &y_pa, &y_va, &y_bytes)) return;
    uv = *(const volatile uint64_t *)(uintptr_t)(desc + ZF_LV_DESC_UV_VA_OFF);

    uy0      = (uint32_t)g->crop_y0;
    uv_y0    = (g->fmt == ZF_LV_FMT_NV12_8BIT) ? (uy0 >> 1) : uy0;
    base_idx = __atomic_load_n(&st->held_idx, __ATOMIC_ACQUIRE) & 1u;
    cur_gen  = want_lut3d ? __atomic_load_n(&zf_sync()->lv3d_gen, __ATOMIC_ACQUIRE) : 0u;
    exp_cfg  = fx_lv_cfg_mode(lv_mist, lv_leak) ^ cur_gen;
    exp_str  = g->ystride | (g->uvstride << 16);
    exp_cxy  = g->crop_x0 | (g->crop_w << 16);
    exp_cwh  = g->crop_h  | ((uy0 & 0xffffu) << 16);

    st->s14_total = st->s14_total + 1u;
    for (stry = 0u; stry < 2u; ++stry) {
        uint32_t hidx = (base_idx ^ stry) & 1u;
        uint64_t hy   = st->held[hidx].y;
        if (hy != 0ull) {
            uint64_t huv  = st->held[hidx].uv;
            uint32_t hfmt = st->held[hidx].fmt;
            uint32_t hcfg = st->held[hidx].cfg;
            uint32_t hstr = st->held[hidx].strides;
            uint32_t hcxy = st->held[hidx].crop_xy;
            uint32_t hcwh = st->held[hidx].crop_wh;
            __asm__ volatile("dmb ishld" ::: "memory");
            if (huv != 0ull && g->fmt == hfmt && hcfg == exp_cfg &&
                hstr == exp_str && hcxy == exp_cxy && hcwh == exp_cwh) {
                uint64_t sh_y  = hy  - (uint64_t)(uint32_t)(g->ystride  * uy0);
                uint64_t sh_uv = huv - (uint64_t)(uint32_t)(g->uvstride * uv_y0);
                if (raw_y != sh_y || uv != sh_uv) {
                    uint32_t copy_u64 = (zf_mem_to_pa(desc, FX_LV_REQ_COPY_BYTES - 8u) != 0ull)
                        ? ((FX_LV_REQ_COPY_BYTES - 8u) / 8u)
                        : (ZF_LV_DESC_MIN_SIZE / 8u);
                    const volatile uint64_t *src64 = (const volatile uint64_t *)(uintptr_t)desc;
                    volatile uint64_t *dst64 = (volatile uint64_t *)(uintptr_t)ZF_LV_REQ_SHADOW_VA;
                    uint32_t k;
                    for (k = 0u; k < copy_u64; ++k) {
                        dst64[k] = src64[k];
                    }
                    *(volatile uint32_t *)(uintptr_t)(ZF_LV_REQ_SHADOW_VA + ZF_LV_DESC_FMT_OFF)   = hfmt;
                    *(volatile uint64_t *)(uintptr_t)(ZF_LV_REQ_SHADOW_VA + ZF_LV_DESC_Y_VA_OFF)  = sh_y;
                    *(volatile uint64_t *)(uintptr_t)(ZF_LV_REQ_SHADOW_VA + ZF_LV_DESC_UV_VA_OFF) = sh_uv;
                    disp_regs[0] = ZF_LV_REQ_SHADOW_VA;
                    st->lv_delayed = st->lv_delayed + 1u;
                }
                return;
            }
        }
    }
    /* Slot 14 runs on DISPVDSR (4 KiB stack): STRICT redirect-only, NEVER run NEON grading here! */
    if (__atomic_load_n(&st->lv_warmup, __ATOMIC_ACQUIRE) == 0u) {
        st->s14_bypasses = st->s14_bypasses + 1u;
    }
    if (cache->magic == ZF_LV_CACHE_MAGIC) {
        cache->last_bypass_reason = cache->last_bypass_reason | 0x004u;
    }
}

static int __attribute__((noinline))
fx_lv_grade_frame(volatile ZfPhotoFxState *st, uint64_t *req_io, uint64_t desc,
                  uint64_t *disp_regs, FxLvGeom *g)
{
    int task_submit = (!disp_regs);
    uint32_t lv_mist = st->mist_mode, lv_grain = 0u;
    uint32_t lv_leak = ZF_PHOTO_FX_LEAK_IS_LV(st->leak_mode) ? ZF_PHOTO_FX_LEAK_BASE_TIER(st->leak_mode) : 0u;
    uint32_t lv_leak_seed = (lv_leak != 0u) ? fx_get_or_init_lv_leak_seed(st) : 0u;
    int is_bw_lv = (*(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA != 0u) ? 1 : 0;
    int use_fx = (lv_mist != ZF_PHOTO_FX_MIST_OFF || lv_leak != 0u) ? 1 : 0;
    int want_lut3d = fx_lv3d_active_now();
    int use_lut3d = want_lut3d;
    int need_uv = (use_lut3d || (lv_leak != 0u && !is_bw_lv)) ? 1 : 0;
    volatile ZfLvPipeCache *cache = zf_lv_pipe_cache();
    uint64_t raw_y = 0ull, y_pa = 0ull, y_va = 0ull, y_bytes = 0ull;
    uint64_t uv, old_y = 0ull, old_uv = 0ull, rows, uv_rows, uv_bytes, uv_pa;
    uint64_t dst_y_nc = 0ull, dst_uv_nc = 0ull, dst_y_wbwa = 0ull, dst_uv_wbwa = 0ull;
    uint64_t t0, dt, cfg_key, prev_pop_tick = 0ull, now_pop_tick = 0ull;
    uint32_t uy0, fmt, ystride, uvstride, crop_x0, crop_w, crop_h, crop_xy, crop_wh, held_cwh;
    uint32_t dim, prev_dim, strides, origin, end, pre_fp, cfg_mode32;
    uint32_t lv3d_idx = 0u, lv3d_gen = 0u;
    int same = 0, uv_valid, use_old = 0, is_nv12;
    int clearing_warmup = 0, stream_gap = 0;
    const uint8_t *src_y_crop, *src_uv_crop = (const uint8_t *)0;
    uint8_t *dst_y_crop, *dst_uv_crop;
    const ZfLv3dLut *lv3d = (const ZfLv3dLut *)0;

    (void)req_io;
    if (!use_fx && !use_lut3d) return 0;
    if (!task_submit) return 0;
    if (fx_shoot_mode() == 1u || g->disp_state > 2u) {
        if (cache->magic == ZF_LV_CACHE_MAGIC) {
            cache->last_bypass_reason = cache->last_bypass_reason | 0x001u;
        }
        fx_reset_pair(st);
        return 0;
    }

    if (!fx_validate_8bit_y(desc, g, &raw_y, &y_pa, &y_va, &y_bytes)) {
        if (cache->magic == ZF_LV_CACHE_MAGIC) {
            cache->last_bypass_reason = cache->last_bypass_reason | 0x002u;
        }
        return -1;
    }
    uv = *(const volatile uint64_t *)(uintptr_t)(desc + ZF_LV_DESC_UV_VA_OFF);

    if (g->disp_state == 2u) {
        int isp_q = fx_lv_is_isp_queue_frame(raw_y, uv, g->fmt) ||
                    (st->input_y != 0ull && fx_lv_retained(st->input_y, st->input_uv, g->fmt));
        if (!isp_q) {
            if (cache->magic == ZF_LV_CACHE_MAGIC) {
                cache->last_bypass_reason = cache->last_bypass_reason | 0x001u;
            }
            fx_reset_pair(st);
            return 0;
        }
    }

    prev_pop_tick = __atomic_load_n(&st->last_pop_tick, __ATOMIC_ACQUIRE);
    now_pop_tick  = fx_read_cntvct();
    stream_gap = (prev_pop_tick != 0ull && now_pop_tick >= prev_pop_tick &&
                  (now_pop_tick - prev_pop_tick) > 6000000ull) ? 1 : 0; /* > 250 ms pause */
    __atomic_store_n(&st->last_pop_tick, now_pop_tick, __ATOMIC_RELEASE);

    if (__atomic_exchange_n(&cache->busy, 1u, __ATOMIC_ACQUIRE) != 0u) {
        int acquired = 0;
        uint64_t wait_t0 = fx_read_cntvct();
        while ((fx_read_cntvct() - wait_t0) < 48000ull) {
            __asm__ volatile("yield" ::: "memory");
            if (__atomic_exchange_n(&cache->busy, 1u, __ATOMIC_ACQUIRE) == 0u) {
                acquired = 1;
                break;
            }
        }
        if (!acquired) {
            if (cache->magic == ZF_LV_CACHE_MAGIC) {
                cache->last_bypass_reason = cache->last_bypass_reason | 0x004u;
            }
            return 0;
        }
    }
    __atomic_store_n(&st->lv_grading_active, 1u, __ATOMIC_RELEASE);
    fx_lv_guard_init(cache);

    uy0      = (uint32_t)g->crop_y0;
    fmt      = g->fmt; ystride = g->ystride; uvstride = g->uvstride;
    crop_x0  = g->crop_x0; crop_w = g->crop_w; crop_h = g->crop_h;
    is_nv12  = (fmt == ZF_LV_FMT_NV12_8BIT) ? 1 : 0;
    crop_xy  = crop_x0 | (crop_w << 16);
    crop_wh  = crop_h  | (fmt << 16);
    held_cwh = crop_h  | ((uy0 & 0xffffu) << 16);
    dim      = g->buf_w | (g->buf_h << 16);
    strides  = ystride | (uvstride << 16);
    origin   = crop_x0 | (uy0 << 16);
    end      = g->crop_x1 | (g->crop_y1 << 16);
    rows     = is_nv12 ? (g->crop_y1 + 1u) / 2u : g->crop_y1;
    uv_rows  = is_nv12 ? (crop_h + 1u) / 2u : crop_h;
    uv_bytes = uv_rows * uvstride;
    uv_pa    = zf_mem_to_pa(uv, rows * uvstride);
    uv_valid = (uv != 0ull && uv_pa != 0ull && uvstride >= g->crop_x1 && uvstride <= 4096u) ? 1 : 0;
    if (use_lut3d) {
        lv3d = fx_lv3d_acquire_slot(&lv3d_idx, &lv3d_gen);
        if (!lv3d) {
            goto release_out;
        }
    }
    cfg_key    = (uint64_t)fx_lv_cfg_base(lv_mist, lv_leak, lv_leak_seed) |
                 ((uint64_t)(use_lut3d ? lv3d_gen : 0u) << 32);
    cfg_mode32 = fx_lv_cfg_mode(lv_mist, lv_leak) ^ (use_lut3d ? lv3d_gen : 0u);

    /* Cold-boot / MIPU-Neutral settle cooldown:
     * - wu > 2: keep prev[0] tracking warm while staying on clean stock passthrough.
     * - wu == 2: pre-bake LV light-leak cache without publishing any ungraded ISP buffer.
     * - wu == 1: grade DMA-complete prev[0] -> shadow slot S_0, publish S_0 & clear lv_warmup = 0! */
    {
        uint32_t wu = __atomic_load_n(&st->lv_warmup, __ATOMIC_ACQUIRE);
        if (wu > 0u) {
            cache->last_bypass_reason = cache->last_bypass_reason | 0x008u;
            if (wu > 2u) {
                st->pending_desc = 0ull;
                st->dim = dim; st->strides = strides; st->origin = origin; st->end = end;
                st->fmt = fmt; st->cfg = cfg_mode32; st->input_uv = uv;
                st->input_y = uv_valid ? raw_y : 0ull;
                __atomic_store_n(&st->lv_warmup, wu - 1u, __ATOMIC_RELEASE);
                goto release_out;
            }
            if (wu == 2u) {
                if (lv_leak != 0u && crop_w >= 16u && crop_h >= 16u) {
                    ZfHdfScratch *pre_sc = fx_get_hdf_scratch(0u);
                    if (pre_sc) {
                        ZfLvFrameParams prebake_p;
                        prebake_p.y_crop      = (uint8_t *)0;
                        prebake_p.uv_crop     = (uint8_t *)0;
                        prebake_p.w           = crop_w;
                        prebake_p.h           = crop_h;
                        prebake_p.ystride     = ystride;
                        prebake_p.uvstride    = uvstride;
                        prebake_p.is_nv12     = (uint32_t)is_nv12;
                        prebake_p.modes_shift = 0u;
                        prebake_p.seed        = 0u;
                        prebake_p.leak_tier   = lv_leak;
                        prebake_p.leak_seed   = lv_leak_seed;
                        prebake_p.is_bw       = (uint32_t)is_bw_lv;
                        prebake_p.lv3d        = (const ZfLv3dLut *)0;
                        prebake_p.hdf_scratch = pre_sc;
                        prebake_p.lv_leak     = fx_get_lv_leak_cache();
                        prebake_p.src_y_crop  = (const uint8_t *)0;
                        prebake_p.src_uv_crop = (const uint8_t *)0;
                        zf_photo_fx_lv_apply_tramp(&prebake_p);
                    }
                }
                st->pending_desc = 0ull;
                st->dim = dim; st->strides = strides; st->origin = origin; st->end = end;
                st->fmt = fmt; st->cfg = cfg_mode32; st->input_uv = uv;
                st->input_y = uv_valid ? raw_y : 0ull;
                __atomic_store_n(&st->lv_warmup, 1u, __ATOMIC_RELEASE);
                goto release_out;
            }
            clearing_warmup = 1;
        }
    }

    if (stream_gap) {
        fx_clear_held(st);
        st->pending_desc = 0ull;
        st->last_lv_y_pa = 0ull;
        st->dim = dim; st->strides = strides; st->origin = origin; st->end = end;
        st->fmt = fmt; st->cfg = cfg_mode32; st->input_uv = uv;
        st->input_y = uv_valid ? raw_y : 0ull;
        cache->last_bypass_reason = cache->last_bypass_reason | 0x800u;
        goto release_out;
    }

    prev_dim = st->dim;
    same     = st->input_y && prev_dim == dim && st->strides == strides &&
               st->origin == origin && st->end == end && st->fmt == fmt;
    old_y    = st->input_y;
    old_uv   = st->input_uv;
    if (prev_dim != 0u && !same) {
        /* LCD <-> EVF or Zoom geometry change: clear old-geometry held slots immediately */
        fx_clear_held(st);
    }
    st->pending_desc = 0ull;
    st->dim = dim; st->strides = strides; st->origin = origin; st->end = end;
    st->fmt = fmt; st->cfg = cfg_mode32; st->input_uv = uv;
    st->input_y = uv_valid ? raw_y : 0ull;

    if (st->input_y) {
        int have_ret = (same && old_y != 0ull && fx_lv_retained(old_y, old_uv, fmt)) ? 1 : 0;
        if (!have_ret && (prev_dim == 0u || same)) {
            have_ret = fx_lv_recover_queue_prev0(raw_y, uv, fmt, &old_y, &old_uv);
            if (have_ret) same = 1;
        }
        if (have_ret) {
            uint64_t addr = old_y + (uint64_t)ystride * uy0;
            uint64_t prev = zf_mem_to_pa(addr, y_bytes);
            uint64_t prev_va = zf_mem_to_cacheable(addr, y_bytes);
            uint64_t prev_uv = zf_mem_to_pa(old_uv, rows * uvstride);
            if (prev && prev_va && prev_uv &&
                (prev + y_bytes <= prev_uv || prev_uv + rows * uvstride <= prev)) {
                use_old = 1;
                y_va = prev_va;
                y_pa = prev;
            } else {
                cache->last_bypass_reason = cache->last_bypass_reason | 0x040u;
            }
        } else if (same) {
            cache->last_bypass_reason = cache->last_bypass_reason | 0x020u;
        }
    }

    if (!use_old) {
        if (clearing_warmup) {
            cache->last_bypass_reason = cache->last_bypass_reason | 0x400u;
            __atomic_store_n(&st->lv_warmup, 0u, __ATOMIC_RELEASE);
        } else {
            cache->last_bypass_reason = cache->last_bypass_reason | 0x800u;
        }
        goto release_out;
    }

    src_uv_crop = fx_resolve_uv_crop(old_uv, uy0, crop_x0, crop_h, uvstride, fmt);
    if (!src_uv_crop) {
        cache->last_bypass_reason = cache->last_bypass_reason | 0x040u;
        goto release_out;
    }

    src_y_crop = (const uint8_t *)(uintptr_t)y_va + crop_x0;
    pre_fp = need_uv
        ? fx_lv_sample_fp(src_y_crop, src_uv_crop, crop_w, crop_h, ystride, uvstride, is_nv12, 1)
        : fx_lv_sample_fp(src_y_crop, (const uint8_t *)0, crop_w, crop_h, ystride, uvstride, is_nv12, 1);

    /* Static-buffer duplicate skip: if prev[0] is the exact same un-updated ISP buffer & config
     * already published in held[cur_hidx], keep held[cur_hidx] without re-running 9 ms NEON! */
    {
        uint32_t cur_hidx = __atomic_load_n(&st->held_idx, __ATOMIC_ACQUIRE) & 1u;
        if (st->held[cur_hidx].y != 0ull &&
            st->held[cur_hidx].primed_y == y_pa &&
            st->held[cur_hidx].post_fp  == pre_fp &&
            st->held[cur_hidx].fmt      == fmt &&
            st->held[cur_hidx].cfg      == cfg_mode32 &&
            st->held[cur_hidx].strides  == strides &&
            st->held[cur_hidx].crop_xy  == crop_xy &&
            st->held[cur_hidx].crop_wh  == held_cwh) {
            cache->last_bypass_reason = cache->last_bypass_reason | 0x080u;
            if (clearing_warmup) {
                __atomic_store_n(&st->lv_warmup, 0u, __ATOMIC_RELEASE);
            }
            goto release_out;
        }
    }

    if (!fx_pick_lv_shadow_slot(st, y_bytes, uv_bytes,
                                &dst_y_nc, &dst_uv_nc, &dst_y_wbwa, &dst_uv_wbwa)) {
        cache->last_bypass_reason = cache->last_bypass_reason | 0x200u;
        goto release_out;
    }

    dst_y_crop  = (uint8_t *)(uintptr_t)dst_y_wbwa  + crop_x0;
    dst_uv_crop = (uint8_t *)(uintptr_t)dst_uv_wbwa + crop_x0;

    {
        ZfHdfScratch *sc = fx_get_hdf_scratch(0u);
        uint32_t lv_shift = ZF_PHOTO_FX_MIST_IS_HDF(lv_mist) ? 4u : ((crop_w >= 2048u) ? 4u : 3u);
        ZfLvFrameParams params;
        if (!sc) {
            goto release_out;
        }
        t0 = fx_read_cntvct();
        params.y_crop      = dst_y_crop;
        params.uv_crop     = dst_uv_crop;
        params.w           = crop_w;
        params.h           = crop_h;
        params.ystride     = ystride;
        params.uvstride    = uvstride;
        params.is_nv12     = (uint32_t)is_nv12;
        params.modes_shift = ZF_FX_PACK_MODES(lv_mist, lv_grain, lv_shift);
        params.seed        = fx_seed(st->lv_frames);
        params.leak_tier   = lv_leak;
        params.leak_seed   = lv_leak_seed;
        params.is_bw       = (uint32_t)is_bw_lv;
        params.lv3d        = use_lut3d ? lv3d : (const ZfLv3dLut *)0;
        params.hdf_scratch = sc;
        params.lv_leak     = (lv_leak != 0u) ? fx_get_lv_leak_cache() : (ZfLvLeakCache *)0;
        params.src_y_crop  = src_y_crop;
        params.src_uv_crop = src_uv_crop;
        zf_photo_fx_lv_apply_tramp(&params);
        dt = fx_read_cntvct() - t0;
    }

    if (use_fx) {
        st->lv_last_cycles = dt;
        if (dt > st->lv_max_cycles) st->lv_max_cycles = dt;
    }
    if (use_lut3d) {
        ZfPluginState *ps = zf_lut_state();
        ps->lv3d_last_cycles = dt;
        if (dt > ps->lv3d_max_cycles) ps->lv3d_max_cycles = dt;
        ps->lv3d_frames = ps->lv3d_frames + 1u;
        ps->lv3d_last_geom = crop_w | (crop_h << 16);
        ps->lv3d_last_fmt = fmt;
    }

    fx_guard_record_y(cache, y_pa, dst_y_nc, cfg_key, crop_xy, crop_wh, ystride,
                      pre_fp, pre_fp, pre_fp, pre_fp);
    st->last_lv_y_pa  = y_pa;
    st->lv_frames     = st->lv_frames + 1u;
    st->shadow_grades = st->shadow_grades + 1u;

    fx_publish_held(st, dst_y_nc, dst_uv_nc, y_pa,
                    fmt, pre_fp, cfg_mode32, strides, crop_xy, held_cwh, desc);
    if (clearing_warmup) {
        __atomic_store_n(&st->lv_warmup, 0u, __ATOMIC_RELEASE);
    }

release_out:
    __atomic_store_n(&st->lv_grading_active, 0u, __ATOMIC_RELEASE);
    if (lv3d) {
        fx_lv3d_release_slot(lv3d_idx);
    }
    __atomic_store_n(&cache->busy, 0u, __ATOMIC_RELEASE);
    return 0;
}

uint32_t zf_photo_fx_on_lv_set_plane(void *unit, uint32_t plane_id, uint64_t *addr_box)
{
    /* V8.4.9: Slot 13 + Slot 14 redirect scanout to dedicated 4-slot shadow DRAM buffers without
     * mutating ISP ring buffers; never run in-place set_plane grading on DISPVDSR. */
    return ZF_DISP_SET_PLANE_FN(unit, plane_id, addr_box);
}

void zf_photo_fx_lv_submit_before(uint64_t *regs)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    uint64_t req;
    uint32_t cmd_type;
    FxLvGeom g;
    if (!regs || st->magic != ZF_PHOTO_FX_MAGIC) return;
    fx_attach_vsync_hooks(st, 1);
    req = regs[0];
    if ((req & 7ull) != 0ull || zf_mem_to_pa(req, 0x10ull) == 0ull) return;
    cmd_type = *(const volatile uint32_t *)(uintptr_t)req;
    if (cmd_type >= 1u && cmd_type <= 4u) {
        /* Pre-paint MIST/GRN/M+G/HDF badge into OSD back-buffer / ROI plane BEFORE VSync commit! */
        ZfOsdBadgeDraw draw;
        fx_build_badge_draw(st, &draw);
        st->last_badge_tag = (uint32_t)draw.tag_id;
        if (draw.tag_id != 0u || st->badge.planes[0] || st->badge.planes[1] || st->badge.planes[2]) {
            zf_osd_badge_pre_flip(&st->badge, req, &draw);
            st->osd_pre_flips = st->osd_pre_flips + 1u;
        }
        return;
    }
    if (cmd_type != 0u) return;
    if (fx_badge_active_or_tracked(st)) {
        fx_update_badge(st, 0);
    }
    if (!fx_lv_any_active(st)) {
        if (st->dim != 0u || st->pending_desc != 0ull || st->last_lv_y_pa != 0ull) {
            zf_photo_fx_invalidate_lv_pair();
        }
        return;
    }
    if (fx_is_hsfc_active()) { fx_reset_pair(st); return; }
    if (zf_mem_to_pa(req, FX_LV_REQ_COPY_BYTES) == 0ull) return;
    fx_read_desc_geom(req + 0x08ull, &g);
    if (fx_lv_grade_frame(st, &regs[0], req + 0x08ull, (uint64_t *)0, &g) != 0) {
        st->held_desc = 0ull; st->input_y = 0ull;
    }
}

void zf_photo_fx_lv_disp_before(uint64_t *regs)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    FxLvGeom g;
    if (!regs || st->magic != ZF_PHOTO_FX_MAGIC) return;
    if (!fx_lv_any_active(st)) {
        if (st->held[0].y != 0ull || st->held[1].y != 0ull ||
            st->held[0].primed_y != 0ull || st->held[1].primed_y != 0ull) {
            fx_clear_held(st);
        }
        return;
    }
    if (fx_is_hsfc_active()) { fx_reset_pair(st); return; }
    fx_read_desc_geom(regs[0], &g);
    fx_lv_disp_redirect_only(st, regs[0], regs, &g);
}

void zf_photo_fx_invalidate_lv_pair(void)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    volatile ZfLvPipeCache *cache = zf_lv_pipe_cache();
    int acquired = 0;
    if (st->magic != ZF_PHOTO_FX_MAGIC) return;
    if (__atomic_exchange_n(&cache->busy, 1u, __ATOMIC_ACQUIRE) == 0u) {
        acquired = 1;
    } else {
        uint64_t wait_t0 = fx_read_cntvct();
        while ((fx_read_cntvct() - wait_t0) < 48000ull) {
            __asm__ volatile("yield" ::: "memory");
            if (__atomic_exchange_n(&cache->busy, 1u, __ATOMIC_ACQUIRE) == 0u) {
                acquired = 1;
                break;
            }
        }
    }
    if (!acquired) return;
    /* Clear published held[0..1] while preserving st->input_y/geom so live config switches
     * keep grading DMA-complete retained prev[0] buffers without dropping into !use_old. */
    fx_clear_held(st);
    st->pending_desc = 0ull;
    st->last_lv_y_pa = 0ull;
    if (!fx_lv_any_active(st)) {
        st->input_y = 0ull;
        st->input_uv = 0ull;
        st->dim = 0u;
    }
    if (cache->magic == ZF_LV_CACHE_MAGIC) {
        cache->last_bypass_reason = 0u;
    }
    __asm__ volatile("dmb ishst" ::: "memory");
    __atomic_store_n(&cache->busy, 0u, __ATOMIC_RELEASE);
}

void zf_photo_fx_lv_disp_after(uint64_t *regs)
{
    (void)regs;
}

static uint64_t fx_resolve_jpeg_mmio(const uint64_t *regs)
{
    uint64_t desc;
    if (!regs) return 0ull;
    desc = regs[0];
    if (desc >= ZF_DRAM_BASE && desc + 16ull <= ZF_DRAM_LIMIT) {
        uint64_t c0 = *(const volatile uint64_t *)(uintptr_t)desc;
        uint64_t c1;
        if (c0 == ZF_JPEG0_MMIO || c0 == ZF_JPEG1_MMIO) return c0;
        c1 = *(const volatile uint64_t *)(uintptr_t)(desc + 8ull);
        if (c1 == ZF_JPEG0_MMIO || c1 == ZF_JPEG1_MMIO) return c1;
    }
    return 0ull;
}

int zf_photo_fx_read_rtc_local(ZfDateTimeLocal *out)
{
    static const uint8_t k_mdays[12] = { 31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u };
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    uint32_t sec2000, days, tod, year, month, is_leap;
    int32_t tz_min;
    uint8_t dst;
    int64_t total_sec;

    if (!out) return 0;
    out->year = 0u; out->month = 0u; out->day = 0u;
    out->hour = 0u; out->minute = 0u; out->second = 0u; out->valid = 0u;

    if (zf_mem_to_pa(0x0000000a0304e670ull, 32ull) == 0ull) return 0;
    if (*(const volatile uint64_t *)(uintptr_t)ZF_RTC_ACTIVE_VA == 0ull) return 0;

    sec2000 = *(const volatile uint32_t *)(uintptr_t)ZF_RTC_SEC2000_VA;
    tz_min  = (int32_t)(*(const volatile int16_t *)(uintptr_t)ZF_RTC_TZ_MIN_VA);
    dst     = *(const volatile uint8_t *)(uintptr_t)ZF_RTC_DST_VA;
    if (tz_min < -840 || tz_min > 840) tz_min = 0;

    total_sec = (int64_t)sec2000 + (int64_t)tz_min * 60ll + (dst ? 3600ll : 0ll);
    if (total_sec < 0ll || total_sec >= 3155760000ll) return 0;

    days = (uint32_t)((uint64_t)total_sec / 86400ull);
    tod  = (uint32_t)((uint64_t)total_sec % 86400ull);
    out->hour   = (uint8_t)(tod / 3600u);
    out->minute = (uint8_t)((tod % 3600u) / 60u);
    out->second = (uint8_t)(tod % 60u);

    year = 2000u;
    for (;;) {
        uint32_t ydays;
        is_leap = ((year & 3u) == 0u && ((year % 100u) != 0u || (year % 400u) == 0u)) ? 1u : 0u;
        ydays = 365u + is_leap;
        if (days < ydays) break;
        days -= ydays;
        year++;
        if (year > 2099u) return 0;
    }

    for (month = 0u; month < 12u; ++month) {
        uint32_t md = (uint32_t)k_mdays[month] + ((month == 1u) ? is_leap : 0u);
        if (days < md) break;
        days -= md;
    }
    if (month >= 12u) return 0;

    out->year  = (uint16_t)year;
    out->month = (uint8_t)(month + 1u);
    out->day   = (uint8_t)(days + 1u);
    out->valid = 1u;

    if (st->magic == ZF_PHOTO_FX_MAGIC) {
        st->last_rtc_ymd = year * 10000u + (month + 1u) * 100u + (days + 1u);
        st->last_rtc_hm  = (uint32_t)out->hour * 100u + (uint32_t)out->minute;
    }
    return 1;
}

static inline void fx_bump_jpeg_dedup_gen(void)
{
    (void)__atomic_fetch_add(&zf_sync()->fx_cfg_gen, 1u, __ATOMIC_ACQ_REL);
}

void zf_photo_fx_tick(void)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    zf_photo_fx_init();
    fx_attach_vsync_hooks(st, 1);
    if (st->last_rtc_ymd == 0u || (st->vsync_cb_hits & 31u) == 0u) {
        ZfDateTimeLocal dt;
        (void)zf_photo_fx_read_rtc_local(&dt);
    }
    if (ZF_PHOTO_FX_LEAK_IS_LV(st->leak_mode) &&
        __atomic_load_n(&zf_lut_state()->shutter_quiet_frames, __ATOMIC_ACQUIRE) == 0u) {
        uint32_t cur_ep = __atomic_load_n(&zf_sync()->capture_epoch, __ATOMIC_ACQUIRE);
        if (cur_ep != 0u && __atomic_load_n(&st->lv_leak_baked_epoch, __ATOMIC_ACQUIRE) != cur_ep) {
            uint32_t old_s = __atomic_load_n(&st->lv_leak_seed, __ATOMIC_ACQUIRE);
            uint32_t new_s = fx_roll_fresh_leak_seed(st, old_s);
            __atomic_store_n(&st->lv_leak_baked_epoch, cur_ep, __ATOMIC_RELEASE);
            __atomic_store_n(&st->lv_leak_seed, new_s, __ATOMIC_RELEASE);
        }
    }
    fx_update_badge(st, 0);
}

void zf_photo_fx_pre_jpeg(uint64_t *regs)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    ZfPluginSync *sy = zf_sync();
    uint32_t mist_mode, grain_mode, leak_mode, date_mode;
    uint32_t disp, stride, uvstride, w, h, yuv_fmt, cfg, wh, seq, epoch, eff_ep, leak_seed;
    uint32_t live_fp, post_fp, dedup_idx;
    uint64_t mmio, y_bus, uv_bus, plane, y_pa, y_va, uv_plane = 0ull, uv_pa = 0ull, uv_va = 0ull;

    if (st->magic != ZF_PHOTO_FX_MAGIC) return;
    mist_mode  = st->mist_mode;
    grain_mode = st->grain_mode;
    leak_mode  = st->leak_mode;
    date_mode  = st->date_mode;
    if (mist_mode == ZF_PHOTO_FX_MIST_OFF && grain_mode == ZF_PHOTO_FX_GRAIN_OFF &&
        leak_mode == ZF_PHOTO_FX_LEAK_OFF && date_mode == ZF_PHOTO_FX_DATE_OFF) {
        return;
    }

    disp = fx_disp_state();
    if (fx_shoot_mode() == 1u) return;
    if (disp == 2u || disp == 3u) {
        /* CH2 +0x30C (ZF_DISP_VA_STATE_VA) also becomes 2/3 during LiveView Magnifier Zoom
         * ('+'/'-' manual focus loupe) and can remain latched until a Menu/Playback round-trip.
         * Only bypass as Menu/Playback when NOT in LiveView (ui_page == 5) AND no Still
         * capture (engine151) fired within the last 5 seconds. */
        uint32_t ui_page = fx_ui_page_id_lockfree();
        int recent_still = 0;
        if (ui_page != 5u) {
            const ZfPluginState *ps_chk = zf_lut_state();
            uint64_t now_chk = fx_read_cntvct();
            uint32_t k;
            for (k = 0u; k < 4u; ++k) {
                uint64_t ts = __atomic_load_n(&ps_chk->still_151_ticks[k], __ATOMIC_ACQUIRE);
                if (ts != 0ull && now_chk >= ts && (now_chk - ts) <= 120000000ull) {
                    recent_still = 1;
                    break;
                }
            }
        }
        if (ui_page != 5u && !recent_still) {
            return;
        }
    }
    if (fx_is_hsfc_active()) {
        st->hsfc_bypasses = st->hsfc_bypasses + 1u;
        return;
    }
    mmio = fx_resolve_jpeg_mmio(regs);
    if (!mmio) return;
    if ((fx_mmio_rd32(mmio, FX_JPEG_R_MODE) & 0xffu) != FX_JPEG_MODE_ENCODE) return;

    yuv_fmt  = fx_mmio_rd32(mmio, FX_JPEG_R_FMT) & 3u;
    stride   = fx_mmio_rd32(mmio, FX_JPEG_R_Y_STRIDE);
    uvstride = fx_mmio_rd32(mmio, FX_JPEG_R_UV_STRIDE);
    w        = fx_mmio_rd32(mmio, FX_JPEG_R_WIDTH);
    h        = fx_mmio_rd32(mmio, FX_JPEG_R_HEIGHT);
    y_bus    = (uint64_t)fx_mmio_rd32(mmio, FX_JPEG_R_Y_ADDR) << 4;
    uv_bus   = (uint64_t)fx_mmio_rd32(mmio, FX_JPEG_R_UV_ADDR) << 4;

    if (w == 0u || w > FX_JPEG_MAX_W || (w & 1u) != 0u ||
        h == 0u || h > FX_JPEG_MAX_H || (h & 1u) != 0u ||
        stride < w || stride > FX_JPEG_MAX_STRIDE || uvstride != stride) {
        st->skipped_frames = st->skipped_frames + 1u;
        return;
    }
    /* Skip 160x120 EXIF APP1 micro-thumbnails so they never run 128x88 B-spline setup
     * or contend for Still scratch buffers (main JPEGs & 1620x1080 / 640x424 previews stay 100% graded). */
    if (w <= 320u || h <= 240u) {
        st->skipped_frames = st->skipped_frames + 1u;
        return;
    }
    plane = (uint64_t)stride * (uint64_t)h;
    if (plane == 0ull || plane > FX_JPEG_MAX_PLANE) {
        st->skipped_frames = st->skipped_frames + 1u;
        return;
    }
    y_pa = zf_mem_to_pa(y_bus, plane);
    if (!y_pa) { st->skipped_frames = st->skipped_frames + 1u; return; }
    y_va = zf_mem_to_cacheable(y_pa, plane);
    if (!y_va) { st->skipped_frames = st->skipped_frames + 1u; return; }

    if (yuv_fmt <= 1u && uv_bus != 0ull) {
        uv_plane = (uint64_t)uvstride * (uint64_t)((yuv_fmt == 1u) ? (h >> 1) : h);
        uv_pa = zf_mem_to_pa(uv_bus, uv_plane);
        if (uv_pa != 0ull && !(y_pa < uv_pa + uv_plane && uv_pa < y_pa + plane)) {
            uv_va = zf_mem_to_cacheable(uv_pa, uv_plane);
        }
    }

    epoch   = __atomic_load_n(&sy->capture_epoch, __ATOMIC_ACQUIRE);
    eff_ep  = (epoch != 0u) ? epoch : 1u;
    wh      = (w << 16) | (h & 0xffffu);
    cfg     = ((mist_mode & 0xfu) | ((grain_mode & 0xfu) << 4) |
               ((leak_mode & 0xfu) << 8) | ((date_mode & 0xfu) << 12)) ^
              (__atomic_load_n(&sy->fx_cfg_gen, __ATOMIC_ACQUIRE) << 16);
    live_fp = zf_still_sample_fp(y_va, uv_va, w, h, stride, uvstride,
                                 (yuv_fmt == 1u) ? 1 : 0, 1);

    /* Partitioned 16-slot lock-free post-fingerprint dedup:
     * [0..7] Full-Res (w >= 2000), [8..15] Sub-Res (w < 2000) so JPEG1 preview bursts
     * NEVER evict JPEG0's 24MP Fine* bitrate-retry entry! */
    {
        ZfPluginState *ps = zf_lut_state();
        uint32_t part = (w >= 2000u) ? 0u : 1u;
        uint32_t base = part * ZFLUT_DEDUP_PART_SLOTS;
        uint32_t cur_lut_cfg = (__atomic_load_n(&sy->ctl.generation, __ATOMIC_ACQUIRE) << 8) ^
                               (__atomic_load_n(&ps->strength_pct, __ATOMIC_ACQUIRE) & 0xffu);
        uint32_t b_tier, i;
        uint64_t now_fx, prev_t0;
        for (i = base; i < base + ZFLUT_DEDUP_PART_SLOTS; ++i) {
            if (__atomic_load_n(&ps->fx_dedup_pa_v845[i], __ATOMIC_ACQUIRE) == y_pa &&
                __atomic_load_n(&ps->fx_dedup_wh_v845[i], __ATOMIC_ACQUIRE) == wh &&
                __atomic_load_n(&sy->fx_dedup_cfg[i],     __ATOMIC_ACQUIRE) == cfg) {
                uint32_t s_post = __atomic_load_n(&sy->fx_dedup_post_fp[i],     __ATOMIC_ACQUIRE);
                uint32_t s_pre  = __atomic_load_n(&ps->fx_dedup_pre_fp_v845[i], __ATOMIC_ACQUIRE);
                uint32_t s_ep   = __atomic_load_n(&ps->fx_dedup_ep_v845[i],     __ATOMIC_ACQUIRE);
                if (s_post == 0xffffffffu) {
                    uint64_t w_t0 = fx_read_cntvct();
                    uint64_t w_cap = (w >= 2000u) ? 9600000ull : 3600000ull; /* 400ms / 150ms */
                    (void)__atomic_fetch_add(&sy->dedup_wait_hits, 1u, __ATOMIC_RELAXED);
                    while (__atomic_load_n(&sy->fx_dedup_post_fp[i], __ATOMIC_ACQUIRE) == 0xffffffffu &&
                           (fx_read_cntvct() - w_t0) < w_cap) {
                        __asm__ volatile("yield" ::: "memory");
                    }
                    st->skipped_frames = st->skipped_frames + 1u;
                    return;
                }
                if (s_post == live_fp || (s_ep == eff_ep && s_pre == live_fp)) {
                    st->skipped_frames = st->skipped_frames + 1u;
                    return;
                }
            }
        }
        now_fx  = fx_read_cntvct();
        prev_t0 = __atomic_load_n(&sy->still_job_t0[part], __ATOMIC_ACQUIRE);
        if ((__atomic_load_n(&ps->lv_mode, __ATOMIC_ACQUIRE) == ZFLUT_MODE_DUAL_HW &&
             __atomic_load_n(&sy->still_in_flight, __ATOMIC_ACQUIRE) == 0u) ||
            prev_t0 == 0ull || now_fx < prev_t0 || (now_fx - prev_t0) > 60000000ull) {
            __atomic_store_n(&sy->still_job_t0[part], now_fx, __ATOMIC_RELEASE);
        }

        /* Real-time burst & hard-deadline governor (Tier >= 2): shed secondary Mist/Leak/Grain
         * on rapid queued shots so Neither 3000ms (JPEG0) nor 1000ms (JPEG1) semaphore ever trips! */
        b_tier = zf_still_burst_tier(w, 1u);
        if (b_tier >= 2u) {
            if (date_mode == ZF_PHOTO_FX_DATE_OFF) {
                (void)__atomic_fetch_add(&sy->burst_fx_shed_hits, 1u, __ATOMIC_RELAXED);
                if (w >= 2000u) {
                    uint32_t cur_seq  = __atomic_load_n(&sy->still_151_seq, __ATOMIC_ACQUIRE);
                    uint32_t cur_done = __atomic_load_n(&sy->still_fx_done, __ATOMIC_ACQUIRE);
                    __atomic_store_n(&sy->still_fx_done_ep, eff_ep, __ATOMIC_RELEASE);
                    while (cur_done < cur_seq) {
                        if (__atomic_compare_exchange_n(&sy->still_fx_done, &cur_done, cur_done + 1u,
                                                        0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                            break;
                        }
                    }
                }
                st->skipped_frames = st->skipped_frames + 1u;
                return;
            }
            mist_mode  = ZF_PHOTO_FX_MIST_OFF;
            grain_mode = ZF_PHOTO_FX_GRAIN_OFF;
            leak_mode  = ZF_PHOTO_FX_LEAK_OFF;
            (void)__atomic_fetch_add(&sy->burst_fx_shed_hits, 1u, __ATOMIC_RELAXED);
        }

        dedup_idx = base + (__atomic_fetch_add(&sy->fx_dedup_seq[part], 1u, __ATOMIC_ACQ_REL) &
                            (ZFLUT_DEDUP_PART_SLOTS - 1u));
        __atomic_store_n(&sy->fx_dedup_post_fp[dedup_idx],        0xffffffffu, __ATOMIC_RELAXED);
        __atomic_store_n(&ps->fx_dedup_pre_fp_v845[dedup_idx],    live_fp,     __ATOMIC_RELAXED);
        __atomic_store_n(&ps->fx_dedup_wh_v845[dedup_idx],        wh,          __ATOMIC_RELAXED);
        __atomic_store_n(&sy->fx_dedup_cfg[dedup_idx],            cfg,         __ATOMIC_RELAXED);
        __atomic_store_n(&ps->fx_dedup_ep_v845[dedup_idx],        eff_ep,      __ATOMIC_RELAXED);
        __atomic_store_n(&ps->fx_dedup_lut_cfg_v845[dedup_idx],   cur_lut_cfg, __ATOMIC_RELAXED);
        __atomic_store_n(&ps->fx_dedup_pa_v845[dedup_idx],        y_pa,        __ATOMIC_RELEASE);
        st->jpeg_dedup_next = dedup_idx + 1u;
        st->last_y_pa = y_pa;
        st->dedup_cfg = cfg;
        st->last_w    = w;
        st->last_h    = h;
        seq = __atomic_fetch_add(&st->frame_seq, 1u, __ATOMIC_RELAXED);

        /* Atomic WBWA leak-seed latch so concurrent JPEG0 (24MP) & JPEG1 (1620/640) ALWAYS share
         * the exact same per-shot leak_seed without CAS race fallback! */
        {
            uint32_t cur_ep_rd = __atomic_load_n(&st->last_leak_epoch, __ATOMIC_ACQUIRE);
            uint32_t cur_sd_rd = __atomic_load_n(&st->last_leak_seed,  __ATOMIC_ACQUIRE);
            if (cur_ep_rd == eff_ep && cur_sd_rd != 0u) {
                leak_seed = cur_sd_rd;
            } else {
                uint64_t lk_t0 = fx_read_cntvct();
                int got_lk = 0;
                while (__atomic_exchange_n(&sy->leak_seed_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
                    if ((fx_read_cntvct() - lk_t0) > 4800ull) { /* 200 us self-heal cap */
                        __atomic_store_n(&sy->leak_seed_lock, 1u, __ATOMIC_RELAXED);
                        got_lk = 1;
                        break;
                    }
                    __asm__ volatile("yield" ::: "memory");
                }
                got_lk = 1;
                if (got_lk) {
                    cur_ep_rd = __atomic_load_n(&st->last_leak_epoch, __ATOMIC_ACQUIRE);
                    cur_sd_rd = __atomic_load_n(&st->last_leak_seed,  __ATOMIC_ACQUIRE);
                    if (cur_ep_rd != eff_ep || cur_sd_rd == 0u) {
                        uint32_t lv_s = __atomic_load_n(&st->lv_leak_seed, __ATOMIC_ACQUIRE);
                        uint32_t chosen;
                        if (ZF_PHOTO_FX_LEAK_IS_LV(leak_mode) && lv_s != 0u) {
                            uint32_t next_s = fx_roll_fresh_leak_seed(st, lv_s);
                            chosen = lv_s;
                            __atomic_store_n(&st->lv_leak_baked_epoch, eff_ep, __ATOMIC_RELEASE);
                            __atomic_store_n(&st->lv_leak_seed, next_s, __ATOMIC_RELEASE);
                        } else {
                            chosen = fx_roll_fresh_leak_seed(st, cur_sd_rd);
                        }
                        __atomic_store_n(&st->last_leak_seed,  chosen, __ATOMIC_RELEASE);
                        __atomic_store_n(&st->last_leak_epoch, eff_ep, __ATOMIC_RELEASE);
                        leak_seed = chosen;
                    } else {
                        leak_seed = cur_sd_rd;
                    }
                    __atomic_store_n(&sy->leak_seed_lock, 0u, __ATOMIC_RELEASE);
                } else {
                    leak_seed = fx_seed(eff_ep);
                }
            }
        }

        {
            uint32_t pref = (mmio == ZF_JPEG1_MMIO) ? 1u : 0u;
            uint32_t s_try, claimed_slot = 2u;
            ZfHdfScratch *sc = (ZfHdfScratch *)0;
            ZfStillFrameParams sp;
            sp.y_buf       = (uint8_t *)(uintptr_t)y_va;
            sp.uv_buf      = (uint8_t *)(uintptr_t)uv_va;
            sp.w           = w;
            sp.h           = h;
            sp.ystride     = stride;
            sp.uvstride    = uvstride;
            sp.yuv_fmt     = yuv_fmt;
            sp.mist_mode   = mist_mode;
            sp.grain_mode  = grain_mode;
            sp.leak_mode   = ZF_PHOTO_FX_LEAK_BASE_TIER(leak_mode);
            sp.date_mode   = date_mode;
            sp.cell_shift  = ZF_PHOTO_FX_MIST_IS_HDF(mist_mode)
                ? ((w >= 4096u || h >= 3072u) ? 5u : ((w >= 2048u || h >= 1536u) ? 4u : 3u))
                : 5u;
            sp.grain_seed  = fx_seed(seq);
            sp.leak_seed   = leak_seed;
            sp.is_bw       = (*(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA != 0u) ? 1u : 0u;
            sp.fast_grain  = ((b_tier >= 1u && w >= 2000u) ? 1u : 0u) | ((w >= 2000u) ? 2u : 0u);
            if ((sp.fast_grain & 1u) != 0u && grain_mode != ZF_PHOTO_FX_GRAIN_OFF) {
                (void)__atomic_fetch_add(&sy->burst_fast_grain_hits, 1u, __ATOMIC_RELAXED);
            }
            sp.dt.year = 0u; sp.dt.month = 0u; sp.dt.day = 0u;
            sp.dt.hour = 0u; sp.dt.minute = 0u; sp.dt.second = 0u; sp.dt.valid = 0u;
            if (date_mode != ZF_PHOTO_FX_DATE_OFF) {
                (void)zf_photo_fx_read_rtc_local(&sp.dt);
            }
            if (leak_mode != ZF_PHOTO_FX_LEAK_OFF) {
                st->last_leak_style = leak_seed;
            }

            /* Non-blocking per-engine scratch claim (JPEG0 -> slot 0, JPEG1 -> slot 1; ZERO spinlocks!) */
            for (s_try = 0u; s_try < 2u; ++s_try) {
                uint32_t cand = (pref ^ s_try) & 1u;
                ZfHdfScratch *cand_sc = fx_get_still_scratch(cand);
                if (cand_sc &&
                    __atomic_exchange_n(&sy->still_sc_busy[cand], 1u, __ATOMIC_ACQUIRE) == 0u) {
                    sc = cand_sc;
                    claimed_slot = cand;
                    break;
                }
            }
            if (sc) {
                uint64_t fx_t0 = fx_read_cntvct();
                sp.hdf_scratch = sc;
                (void)__atomic_fetch_add(&sy->still_in_flight, 1u, __ATOMIC_ACQ_REL);
                zf_photo_fx_still_apply_tramp(&sp);
                (void)__atomic_fetch_sub(&sy->still_in_flight, 1u, __ATOMIC_ACQ_REL);
                __atomic_store_n(&sy->still_sc_busy[claimed_slot], 0u, __ATOMIC_RELEASE);
                if (w >= 2000u) {
                    uint32_t fx_us = (uint32_t)((fx_read_cntvct() - fx_t0) / 24ull);
                    ps->still_fx_last_us = fx_us;
                    if (fx_us > ps->still_fx_max_us) ps->still_fx_max_us = fx_us;
                }
            }
        }
    }

    if (w >= 2000u) {
        uint32_t cur_seq  = __atomic_load_n(&sy->still_151_seq, __ATOMIC_ACQUIRE);
        uint32_t cur_done = __atomic_load_n(&sy->still_fx_done, __ATOMIC_ACQUIRE);
        __atomic_store_n(&sy->still_fx_done_ep, eff_ep, __ATOMIC_RELEASE);
        while (cur_done < cur_seq) {
            if (__atomic_compare_exchange_n(&sy->still_fx_done, &cur_done, cur_done + 1u,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                break;
            }
        }
    }
    post_fp = zf_still_sample_fp(y_va, uv_va, w, h, stride, uvstride,
                                 (yuv_fmt == 1u) ? 1 : 0, 1);
    __atomic_store_n(&sy->fx_dedup_post_fp[dedup_idx], post_fp, __ATOMIC_RELEASE);
    st->processed_frames = st->processed_frames + 1u;
    __asm__ volatile("dmb ishst" ::: "memory");
}

uint32_t zf_photo_fx_mist_get(void)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    zf_photo_fx_init();
    return (st->mist_mode <= ZF_PHOTO_FX_MIST_MAX) ? st->mist_mode : 0u;
}

void zf_photo_fx_mist_set(uint32_t mode)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    zf_photo_fx_init();
    if (mode > ZF_PHOTO_FX_MIST_MAX) mode = 0u;
    st->mist_mode = mode;
    __asm__ volatile("dmb ishst" ::: "memory");
    zf_photo_fx_invalidate_lv_pair();
    fx_bump_jpeg_dedup_gen();
    __asm__ volatile("dmb ishst" ::: "memory");
    fx_update_badge(st, 1);
}

uint32_t zf_photo_fx_grain_get(void)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    zf_photo_fx_init();
    return (st->grain_mode <= ZF_PHOTO_FX_GRAIN_MAX) ? st->grain_mode : 0u;
}

void zf_photo_fx_grain_set(uint32_t mode)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    zf_photo_fx_init();
    if (mode > ZF_PHOTO_FX_GRAIN_MAX) mode = 0u;
    st->grain_mode = mode;
    __asm__ volatile("dmb ishst" ::: "memory");
    fx_bump_jpeg_dedup_gen();
    __asm__ volatile("dmb ishst" ::: "memory");
    fx_update_badge(st, 1);
}

uint32_t zf_photo_fx_leak_get(void)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    zf_photo_fx_init();
    return (st->leak_mode <= ZF_PHOTO_FX_LEAK_MAX) ? st->leak_mode : 0u;
}

void zf_photo_fx_leak_set(uint32_t mode)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    zf_photo_fx_init();
    if (mode > ZF_PHOTO_FX_LEAK_MAX) mode = 0u;
    if (st->leak_mode == mode && ZF_PHOTO_FX_LEAK_IS_LV(mode) &&
        __atomic_load_n(&st->lv_leak_seed, __ATOMIC_ACQUIRE) != 0u) {
        return;
    }
    st->leak_mode = mode;
    if (ZF_PHOTO_FX_LEAK_IS_LV(mode)) {
        uint32_t old_s = __atomic_load_n(&st->lv_leak_seed, __ATOMIC_ACQUIRE);
        uint32_t new_s = fx_roll_fresh_leak_seed(st, old_s);
        __atomic_store_n(&st->lv_leak_baked_epoch,
                         __atomic_load_n(&zf_sync()->capture_epoch, __ATOMIC_ACQUIRE),
                         __ATOMIC_RELEASE);
        __atomic_store_n(&st->lv_leak_seed, new_s, __ATOMIC_RELEASE);
    }
    __asm__ volatile("dmb ishst" ::: "memory");
    zf_photo_fx_invalidate_lv_pair();
    fx_bump_jpeg_dedup_gen();
    __asm__ volatile("dmb ishst" ::: "memory");
    fx_update_badge(st, 1);
}

uint32_t zf_photo_fx_date_get(void)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    zf_photo_fx_init();
    return (st->date_mode <= ZF_PHOTO_FX_DATE_MAX) ? st->date_mode : 0u;
}

void zf_photo_fx_date_set(uint32_t mode)
{
    volatile ZfPhotoFxState *st = zf_photo_fx_state();
    zf_photo_fx_init();
    if (mode > ZF_PHOTO_FX_DATE_MAX) mode = 0u;
    st->date_mode = mode;
    __asm__ volatile("dmb ishst" ::: "memory");
    fx_bump_jpeg_dedup_gen();
    __asm__ volatile("dmb ishst" ::: "memory");
    fx_update_badge(st, 1);
}
