/* SPDX-License-Identifier: GPL-3.0-only */
/* Permanent Minimal EG Card-Loader Stub for Nikon Zf (C3.01) — Route B (V6.4.1).
 *
 * Responsibilities (and NOTHING else):
 *  1. Probe SD/microSD across bounded LiveView & UI-task boot checkpoints for:
 *       A:\LUT\ZFLUT.BIN, B:\LUT\ZFLUT.BIN, A:\ZFLUT.BIN, B:\ZFLUT.BIN
 *     (retries flags 0x20 -> 0x00 for real-hardware VFS compatibility).
 *  2. Validate 64-byte ZfPluginHeader ("ZFLMOD01", ABI v1, bounds <= 256 KiB) and IEEE CRC-32.
 *  3. Allocate 4 KiB-aligned DRAM via ZF_BUF_ALLOC (widened 0xa00000000..0xc00000000),
 *     copy image, zero BSS, apply R_AARCH64_RELATIVE.
 *  4. Split 1 GiB L1 block(s) if present, then ONLY the 2 MiB L2 block(s) covering plugin
 *     executable pages into 4 KiB L3 page tables, mapping [plugin_base .. plugin_base + exec_bytes)
 *     as hardware W^X (AP=10 EL1 RO, PXN=0, UXN=1), leaving sibling heap pages untouched.
 *  5. Clean D-cache to PoU + invalidate SMP I-cache (dc cvau; dsb ish; ic ialluis; dsb ish; isb).
 *  6. Invoke plugin entry `zf_plugin_init(ZfStubState *stub)` and publish `plugin_ready = 1`.
 *  7. If no valid ZFLUT.BIN exists, stay 100% stock passthrough with zero menu/UI changes.
 *  8. Opt-in X-ray diagnostics: writes A:\LUT\ZFSTUB.LOG (or B:\) ONLY if ZFDIAG.REQ exists.
 */
#include <stddef.h>
#include <stdint.h>
#include "zf_card_abi.h"

typedef int      (*zf_open_fn)(const char *path, uint32_t mode, uint32_t flags);
typedef int      (*zf_read_fn)(int handle, void *buffer, uint32_t bytes, uint32_t *transferred);
typedef int      (*zf_write_fn)(int handle, const void *buffer, uint32_t bytes, uint32_t *transferred);
typedef int      (*zf_close_fn)(int handle);
typedef int      (*zf_delete_fn)(const char *path);
typedef void    *(*zf_alloc_fn)(uint32_t arena, uint32_t type, uint32_t bytes);
typedef void     (*zf_free_fn)(void *object);
typedef uint32_t (*zf_disp_set_plane_fn)(void *unit, uint32_t plane_id, uint64_t *addr_box);

#define ZF_FILE_OPEN       ((zf_open_fn)0x402e3ad0ull)
#define ZF_FILE_READ       ((zf_read_fn)0x402e3bd0ull)
#define ZF_FILE_WRITE      ((zf_write_fn)0x402e3c3cull)
#define ZF_FILE_CLOSE      ((zf_close_fn)0x402e3b30ull)
#define ZF_FILE_DELETE     ((zf_delete_fn)0x402e3e2cull)
#define ZF_BUF_ALLOC       ((zf_alloc_fn)0x410173b8ull)
#define ZF_BUF_FREE        ((zf_free_fn)0x410176a0ull)
#define ZF_DISP_SET_PLANE  ((zf_disp_set_plane_fn)0x402b37e0ull)

/* Widened 8 GiB SYSRAM window covering real-hardware Zf DRAM (> 1 GiB) */
#define ZF_SYSRAM_LO       0x0000000a00000000ull
#define ZF_SYSRAM_HI       0x0000000c00000000ull
#define STUB_BOUNCE_BYTES  1024u

static const uint8_t k_plugin_magic[8] = { 'Z', 'F', 'L', 'M', 'O', 'D', '0', '1' };
static const uint16_t k_fallback_empty[2] = { 0u, 0u };

static const char *const k_plugin_paths[4] = {
    "A:\\LUT\\ZFLUT.BIN",
    "B:\\LUT\\ZFLUT.BIN",
    "A:\\ZFLUT.BIN",
    "B:\\ZFLUT.BIN",
};

static const char *const k_diag_req_paths[2] = {
    "A:\\LUT\\ZFDIAG.REQ",
    "B:\\LUT\\ZFDIAG.REQ",
};

static const char *const k_diag_out_paths[2] = {
    "A:\\LUT\\ZFSTUB.LOG",
    "B:\\LUT\\ZFSTUB.LOG",
};

static void stub_copy_str(char *dst, uint32_t cap, const char *src)
{
    uint32_t i = 0u;
    if (!cap) return;
    while (i + 1u < cap && src[i]) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    uint32_t i, bit;
    for (i = 0u; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (bit = 0u; bit < 8u; ++bit) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return crc;
}

static uint8_t *buf_from_alloc_obj(void *obj)
{
    uintptr_t u = (uintptr_t)obj;
    uint8_t **slot;
    uintptr_t s;
    if (!obj || u < ZF_SYSRAM_LO || u >= ZF_SYSRAM_HI) {
        return (uint8_t *)0;
    }
    slot = *(uint8_t ***)((uint8_t *)obj + 8u);
    s = (uintptr_t)slot;
    if (!slot || s < ZF_SYSRAM_LO || s >= ZF_SYSRAM_HI) {
        return (uint8_t *)0;
    }
    return *slot;
}

static void *alloc_zf_buf(ZfStubState *st, uint32_t bytes, uint8_t **out_ptr)
{
    void *obj = ZF_BUF_ALLOC(0u, 0x6fu, bytes);
    uint8_t *p = buf_from_alloc_obj(obj);
    st->dbg_alloc_obj = (uint64_t)(uintptr_t)obj;
    st->dbg_alloc_ptr = (uint64_t)(uintptr_t)p;
    if (obj && p) {
        *out_ptr = p;
        return obj;
    }
    if (obj) ZF_BUF_FREE(obj);
    obj = ZF_BUF_ALLOC(0u, 0x68u, bytes);
    p = buf_from_alloc_obj(obj);
    st->dbg_alloc_obj = (uint64_t)(uintptr_t)obj;
    st->dbg_alloc_ptr = (uint64_t)(uintptr_t)p;
    if (obj && p) {
        *out_ptr = p;
        return obj;
    }
    if (obj) ZF_BUF_FREE(obj);
    *out_ptr = (uint8_t *)0;
    return (void *)0;
}

static int open_read_probe(const char *path, uint32_t *out_flags, int32_t *out_rc)
{
    int fd = ZF_FILE_OPEN(path, 0u, 0x20u);
    if (fd >= 0) {
        if (out_flags) *out_flags = 0x20u;
        if (out_rc) *out_rc = fd;
        return fd;
    }
    if (out_rc) *out_rc = fd;
    fd = ZF_FILE_OPEN(path, 0u, 0u);
    if (fd >= 0) {
        if (out_flags) *out_flags = 0u;
        if (out_rc) *out_rc = fd;
        return fd;
    }
    if (out_rc) *out_rc = fd;
    return -1;
}

/* ---------------- Compact Pure-Integer Formatting for Opt-In ZFSTUB.LOG ---------------- */

static uint32_t __attribute__((noinline)) fmt_str(char *buf, uint32_t pos, uint32_t cap, const char *s)
{
    while (*s && pos + 1u < cap) {
        buf[pos++] = *s++;
    }
    return pos;
}

static uint32_t __attribute__((noinline)) fmt_hex(char *buf, uint32_t pos, uint32_t cap, uint64_t v)
{
    static const char k_hex[] = "0123456789abcdef";
    char tmp[16];
    uint32_t n = 0u;
    pos = fmt_str(buf, pos, cap, "0x");
    if (v == 0ull) {
        if (pos + 1u < cap) buf[pos++] = '0';
        return pos;
    }
    while (v != 0ull && n < 16u) {
        tmp[n++] = k_hex[v & 0xfu];
        v >>= 4;
    }
    while (n > 0u && pos + 1u < cap) {
        buf[pos++] = tmp[--n];
    }
    return pos;
}

static uint32_t __attribute__((noinline)) fmt_dec_u32(char *buf, uint32_t pos, uint32_t cap, uint32_t v)
{
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) {
        if (pos + 1u < cap) buf[pos++] = '0';
        return pos;
    }
    while (v != 0u && n < 12u) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u && pos + 1u < cap) {
        buf[pos++] = tmp[--n];
    }
    return pos;
}

static uint32_t __attribute__((noinline)) fmt_dec_i32(char *buf, uint32_t pos, uint32_t cap, int32_t v)
{
    if (v < 0) {
        if (pos + 1u < cap) buf[pos++] = '-';
        return fmt_dec_u32(buf, pos, cap, 0u - (uint32_t)v);
    }
    return fmt_dec_u32(buf, pos, cap, (uint32_t)v);
}

static uint32_t __attribute__((noinline)) fmt_kv_hex(char *buf, uint32_t pos, uint32_t cap, const char *k, uint64_t v)
{
    pos = fmt_str(buf, pos, cap, k);
    return fmt_hex(buf, pos, cap, v);
}

static uint32_t __attribute__((noinline)) fmt_kv_u32(char *buf, uint32_t pos, uint32_t cap, const char *k, uint32_t v)
{
    pos = fmt_str(buf, pos, cap, k);
    return fmt_dec_u32(buf, pos, cap, v);
}

static void __attribute__((noinline, optimize("Os"))) dcache_civac_range(const void *addr, uint32_t bytes)
{
    uintptr_t p = (uintptr_t)addr & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + bytes;
    while (p < end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
}

/* 100% read-only when ZFDIAG.REQ does NOT exist on A:\LUT\ or B:\LUT\. */
static void __attribute__((noinline, optimize("Os"))) maybe_write_stub_diag(ZfStubState *st)
{
    __attribute__((aligned(64))) char buf[448];
    uint32_t dumped = __atomic_load_n(&st->diag_dumped, __ATOMIC_ACQUIRE);
    int32_t rc = st->load_rc;
    uint32_t idx;
    int req_fd = -1;
    uint32_t p = 0u;
    int out_fd;
    uint32_t wrote = 0u;
    uint64_t ttbr0_val, tcr_val;

    if (dumped == 2u || (dumped == 1u && rc == -1)) {
        return;
    }

    for (idx = 0u; idx < 2u; ++idx) {
        req_fd = open_read_probe(k_diag_req_paths[idx], (uint32_t *)0, (int32_t *)0);
        if (req_fd >= 0) {
            ZF_FILE_CLOSE(req_fd);
            break;
        }
    }
    if (req_fd < 0) {
        return;
    }

    __atomic_store_n(&st->diag_dumped, (rc == -1) ? 1u : 2u, __ATOMIC_RELEASE);

    ttbr0_val = st->mapped_ttbr0;
    if (ttbr0_val == 0ull) {
        __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(ttbr0_val));
    }
    tcr_val = st->dbg_tcr;
    if (tcr_val == 0ull) {
        __asm__ volatile("mrs %0, tcr_el1" : "=r"(tcr_val));
    }

    p = fmt_str(buf, p, sizeof(buf), "ZFSTUB=1\nRC=");
    p = fmt_dec_i32(buf, p, sizeof(buf), rc);
    p = fmt_str(buf, p, sizeof(buf), " MMU_RC=");
    p = fmt_dec_i32(buf, p, sizeof(buf), st->mmu_rc);
    p = fmt_kv_hex(buf, p, sizeof(buf), " OPEN_RC=", (uint64_t)(uint32_t)st->last_open_rc);
    p = fmt_kv_hex(buf, p, sizeof(buf), " FLAGS=", (uint64_t)st->last_open_flags);

    p = fmt_kv_u32(buf, p, sizeof(buf), "\nREADY=", st->plugin_ready);
    p = fmt_kv_u32(buf, p, sizeof(buf), " ATT=", st->load_attempted);
    p = fmt_kv_u32(buf, p, sizeof(buf), " ESC=", st->escape_held);

    p = fmt_kv_u32(buf, p, sizeof(buf), "\nLV=", st->hits_lv_calls);
    p = fmt_kv_u32(buf, p, sizeof(buf), " LV0=", st->hits_lv0_calls);
    p = fmt_kv_u32(buf, p, sizeof(buf), " MCU=", st->hits_mcu_calls);
    p = fmt_kv_u32(buf, p, sizeof(buf), " STR=", st->hits_str_all);

    p = fmt_kv_hex(buf, p, sizeof(buf), "\nBTN0=", (uint64_t)st->last_raw_btn0);
    p = fmt_kv_hex(buf, p, sizeof(buf), " BTN1=", (uint64_t)st->last_raw_btn1);
    p = fmt_kv_hex(buf, p, sizeof(buf), " FBTN1=", (uint64_t)st->first_raw_btn1);
    p = fmt_kv_u32(buf, p, sizeof(buf), " DSTR=", st->delete_streak);

    p = fmt_kv_hex(buf, p, sizeof(buf), "\nALLOC=", st->dbg_alloc_obj);
    p = fmt_kv_hex(buf, p, sizeof(buf), " PTR=", st->dbg_alloc_ptr);
    p = fmt_kv_hex(buf, p, sizeof(buf), " BASE=", (uint64_t)(uintptr_t)st->plugin_base);

    p = fmt_kv_hex(buf, p, sizeof(buf), "\nTTBR0=", ttbr0_val);
    p = fmt_kv_hex(buf, p, sizeof(buf), " TCR=", tcr_val);
    p = fmt_kv_hex(buf, p, sizeof(buf), " E1=", st->dbg_e1);
    p = fmt_kv_hex(buf, p, sizeof(buf), " E2=", st->dbg_e2);

    p = fmt_kv_hex(buf, p, sizeof(buf), "\nCRCE=", (uint64_t)st->crc_expected);
    p = fmt_kv_hex(buf, p, sizeof(buf), " CRCA=", (uint64_t)st->crc_actual);

    p = fmt_str(buf, p, sizeof(buf), "\nPATH=");
    p = fmt_str(buf, p, sizeof(buf), st->loaded_path);
    p = fmt_str(buf, p, sizeof(buf), "\n");

    dcache_civac_range(buf, (p + 63u) & ~63u);

    (void)ZF_FILE_DELETE(k_diag_out_paths[idx]);
    out_fd = ZF_FILE_OPEN(k_diag_out_paths[idx], 0x101u, 0x20u);
    if (out_fd < 0) {
        out_fd = ZF_FILE_OPEN(k_diag_out_paths[idx], 0x101u, 0u);
    }
    if (out_fd >= 0) {
        (void)ZF_FILE_WRITE(out_fd, buf, p, &wrote);
        ZF_FILE_CLOSE(out_fd);
    }
}

/* Low-DRAM 64B-aligned bounce reader with Cortex-A53 D-cache coherency (dc civac)
 * before & after SDHCI ADMA2 transfers so real silicon never reads stale cached lines. */
static int __attribute__((noinline, optimize("Os"))) read_exact(int fd, uint8_t *dst, uint32_t total)
{
    __attribute__((aligned(64))) uint8_t bounce[STUB_BOUNCE_BYTES];
    uint32_t done = 0u;
    while (done < total) {
        uint32_t want = total - done;
        uint32_t got = 0u;
        uint32_t i;
        int rc;
        if (want > STUB_BOUNCE_BYTES) want = STUB_BOUNCE_BYTES;
        dcache_civac_range(bounce, STUB_BOUNCE_BYTES);
        rc = ZF_FILE_READ(fd, bounce, want, &got);
        dcache_civac_range(bounce, STUB_BOUNCE_BYTES);
        if (rc < 0 || got == 0u || got > want) {
            return -1;
        }
        for (i = 0u; i < got; ++i) {
            dst[done + i] = bounce[i];
        }
        done += got;
    }
    return (int)done;
}

/* Hardware Stage-1 EL1 VA -> PA translation via AT S1E1R / PAR_EL1 (never blindly assume VA == PA). */
static int va_to_pa_el1(uintptr_t va, uint64_t *out_pa)
{
    uint64_t par;
    __asm__ volatile(
        "at s1e1r, %1\n\t"
        "isb\n\t"
        "mrs %0, par_el1"
        : "=r"(par)
        : "r"(va)
        : "memory");
    if (par & 1ull) {
        return -1;
    }
    *out_pa = (par & 0x0000fffffffff000ull) | ((uint64_t)va & 0xfffull);
    return 0;
}

static int __attribute__((optimize("Os"))) mmu_map_exec_wx(ZfStubState *st, uintptr_t exec_start, uint32_t exec_bytes)
{
    uint64_t ttbr0, tcr;
    uint64_t t0sz;
    uintptr_t va, end = exec_start + exec_bytes;
    uint32_t l2_used = 0u;
    uint32_t l3_used = 0u;
    uint32_t split_done = 0u;

    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(ttbr0));
    __asm__ volatile("mrs %0, tcr_el1"   : "=r"(tcr));
    st->dbg_tcr = tcr;
    t0sz = tcr & 0x3fu;
    if (t0sz < 25u || t0sz > 33u) {
        st->mmu_rc = -1;
        return -1; /* Unexpected VA geometry */
    }

    /* Phase 1: check l2_used/l3_used caps */
    for (va = exec_start; va < end; va += 4096u) {
        uint64_t *l1_tbl = (uint64_t *)(uintptr_t)(ttbr0 & 0x0000fffffffff000ull);
        uint64_t idx1 = (va >> 30) & 0x1ffu;
        uint64_t e1 = l1_tbl[idx1];
        uint64_t *l2_tbl, *l3_tbl;
        uint64_t idx2, e2;

        st->dbg_e1 = e1;
        if ((e1 & 3u) == 1u) {
            uint8_t *raw_l2 = (uint8_t *)0;
            void *l2_obj;
            uint64_t l2_pa = 0ull;
            uint64_t blk1g_pa = e1 & 0x0000ffffc0000000ull;
            uint64_t blk2m_attrs = (e1 & ~0x0000fffffffff003ull) | 1ull;
            uint64_t i, off;
            if (l2_used >= 2u) {
                st->mmu_rc = -3;
                return -3;
            }
            l2_obj = alloc_zf_buf(st, 8192u, &raw_l2);
            if (!l2_obj || !raw_l2) {
                st->mmu_rc = -4;
                return -4;
            }
            l2_tbl = (uint64_t *)(((uintptr_t)raw_l2 + 4095u) & ~(uintptr_t)4095u);
            if (va_to_pa_el1((uintptr_t)l2_tbl, &l2_pa) != 0 || (l2_pa & 4095ull) != 0ull) {
                ZF_BUF_FREE(l2_obj);
                st->mmu_rc = -6;
                return -6;
            }
            for (i = 0u; i < 512u; ++i) {
                l2_tbl[i] = (blk1g_pa + (i << 21)) | blk2m_attrs;
            }
            for (off = 0u; off < 4096u; off += 64u) {
                __asm__ volatile("dc cvac, %0" :: "r"((uintptr_t)l2_tbl + off) : "memory");
            }
            __asm__ volatile("dsb ish" ::: "memory");

            l1_tbl[idx1] = (l2_pa & 0x0000fffffffff000ull) | 3ull;
            __asm__ volatile("dc cvac, %0" :: "r"(&l1_tbl[idx1]) : "memory");
            __asm__ volatile(
                "dsb ish\n\t"
                "tlbi vmalle1is\n\t"
                "dsb ish\n\t"
                "isb"
                ::: "memory");

            st->l2_objs[l2_used] = l2_obj;
            st->l2_pas[l2_used] = l2_pa;
            st->l2_split_l1_idxs[l2_used] = (uint32_t)idx1;
            l2_used++;
            e1 = l1_tbl[idx1];
            st->dbg_e1 = e1;
        }
        if ((e1 & 3u) != 3u) {
            st->mmu_rc = -2;
            return -2;
        }

        l2_tbl = (uint64_t *)(uintptr_t)(e1 & 0x0000fffffffff000ull);
        idx2 = (va >> 21) & 0x1ffu;
        e2 = l2_tbl[idx2];
        st->dbg_e2 = e2;

        if ((e2 & 3u) == 1u) {
            uint8_t *raw_l3 = (uint8_t *)0;
            void *l3_obj;
            uint64_t l3_pa = 0ull;
            uint64_t blk_pa = e2 & 0x0000ffffffe00000ull;
            uint64_t page_attrs = (e2 & ~0x0000fffffffff003ull) | 3ull;
            uint64_t i, off;
            if (l3_used >= 2u) {
                st->mmu_rc = -3;
                return -3;
            }
            l3_obj = alloc_zf_buf(st, 8192u, &raw_l3);
            if (!l3_obj || !raw_l3) {
                st->mmu_rc = -4;
                return -4;
            }
            l3_tbl = (uint64_t *)(((uintptr_t)raw_l3 + 4095u) & ~(uintptr_t)4095u);
            if (va_to_pa_el1((uintptr_t)l3_tbl, &l3_pa) != 0 || (l3_pa & 4095ull) != 0ull) {
                ZF_BUF_FREE(l3_obj);
                st->mmu_rc = -6;
                return -6;
            }
            for (i = 0u; i < 512u; ++i) {
                l3_tbl[i] = (blk_pa + (i << 12)) | page_attrs;
            }
            for (off = 0u; off < 4096u; off += 64u) {
                __asm__ volatile("dc cvac, %0" :: "r"((uintptr_t)l3_tbl + off) : "memory");
            }
            __asm__ volatile("dsb ish" ::: "memory");

            l2_tbl[idx2] = (l3_pa & 0x0000fffffffff000ull) | 3ull;
            __asm__ volatile("dc cvac, %0" :: "r"(&l2_tbl[idx2]) : "memory");
            st->l3_objs[l3_used] = l3_obj;
            st->l3_vas[l3_used] = (uint64_t)(uintptr_t)l3_tbl;
            st->l3_pas[l3_used] = l3_pa;
            st->l1_idxs[l3_used] = (uint32_t)idx1;
            st->l2_idxs[l3_used] = (uint32_t)idx2;
            l3_used++;
            split_done = 1u;
        } else if ((e2 & 3u) != 3u) {
            st->mmu_rc = -5;
            return -5;
        }
    }

    if (split_done) {
        /* Flush all 2 MiB block TLB entries across SMP cores BEFORE tightening any L3 permissions */
        __asm__ volatile(
            "dsb ish\n\t"
            "tlbi vmalle1is\n\t"
            "dsb ish\n\t"
            "isb"
            ::: "memory");
    }

    /* Phase 2: Mark ONLY freshly allocated plugin executable pages EL1 RO+X + WBWA cacheable
     * (AP=10, PXN=0, UXN=1, AttrIndx=3 / MAIR[3]=0xff) via direct VA (same VA as Phase 1). */
    for (va = exec_start; va < end; va += 4096u) {
        uint64_t *l1_tbl = (uint64_t *)(uintptr_t)(ttbr0 & 0x0000fffffffff000ull);
        uint64_t *l2_tbl = (uint64_t *)(uintptr_t)(l1_tbl[(va >> 30) & 0x1ffu] & 0x0000fffffffff000ull);
        uint64_t *l3_tbl = (uint64_t *)(uintptr_t)(l2_tbl[(va >> 21) & 0x1ffu] & 0x0000fffffffff000ull);
        uint64_t idx3 = (va >> 12) & 0x1ffu;
        uint64_t e3 = l3_tbl[idx3];
        e3 &= ~((1ull << 53) | (3ull << 6) | (7ull << 2));
        e3 |= (1ull << 54) | (2ull << 6) | (3ull << 2);
        l3_tbl[idx3] = e3;
        __asm__ volatile("dc civac, %0" :: "r"(&l3_tbl[idx3]) : "memory");
    }

    st->l2_split_count = l2_used;
    st->l3_count = l3_used;
    st->mapped_ttbr0 = ttbr0;
    st->mmu_rc = 0;
    __asm__ volatile(
        "dsb sy\n\t"
        "tlbi vmalle1is\n\t"
        "ic ialluis\n\t"
        "dsb ish\n\t"
        "isb"
        ::: "memory");
    return 0;
}

/* Zero-allocation standby-wake / dynamic-MMU self-heal: re-attach split L1->L2 and L2->L3
 * table(s) if TTBR0_EL1 ever changes or a block entry reverts (prevents Instruction Abort). */
static void __attribute__((noinline)) rearm_exec_wx_slow(ZfStubState *st, uint64_t ttbr0)
{
    uint32_t i, l2_cnt = st->l2_split_count, count = st->l3_count;
    uint64_t *l1_tbl = (uint64_t *)(uintptr_t)(ttbr0 & 0x0000fffffffff000ull);

    if (l2_cnt > 2u || count == 0u || count > 2u) {
        return;
    }
    for (i = 0u; i < l2_cnt; ++i) {
        uint32_t idx1 = st->l2_split_l1_idxs[i];
        uint64_t l2_pa = st->l2_pas[i];
        if (!l2_pa) continue;
        if ((l1_tbl[idx1] & 3u) == 1u) {
            l1_tbl[idx1] = (l2_pa & 0x0000fffffffff000ull) | 3ull;
            __asm__ volatile("dc cvac, %0" :: "r"(&l1_tbl[idx1]) : "memory");
        }
    }
    if (l2_cnt > 0u) {
        __asm__ volatile("dsb ish" ::: "memory");
    }
    for (i = 0u; i < count; ++i) {
        uint64_t e1 = l1_tbl[st->l1_idxs[i]];
        uint64_t *l2_tbl;
        uint64_t l3_pa = st->l3_pas[i];
        if ((e1 & 3u) != 3u || !l3_pa) {
            continue;
        }
        l2_tbl = (uint64_t *)(uintptr_t)(e1 & 0x0000fffffffff000ull);
        if ((l2_tbl[st->l2_idxs[i]] & 3u) == 1u) {
            l2_tbl[st->l2_idxs[i]] = (l3_pa & 0x0000fffffffff000ull) | 3ull;
            __asm__ volatile("dc cvac, %0" :: "r"(&l2_tbl[st->l2_idxs[i]]) : "memory");
        }
    }
    st->mapped_ttbr0 = ttbr0;
    __atomic_fetch_add(&st->wx_rearm_count, 1u, __ATOMIC_RELAXED);
    __asm__ volatile(
        "dsb ish\n\t"
        "tlbi vmalle1is\n\t"
        "ic ialluis\n\t"
        "dsb ish\n\t"
        "isb"
        ::: "memory");
}

static inline void ensure_exec_wx_live(ZfStubState *st)
{
    uint64_t ttbr0;
    uint32_t cnt = st->l3_count;
    if (__builtin_expect(cnt == 0u, 0)) {
        return;
    }
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(ttbr0));
    if (__builtin_expect(ttbr0 == st->mapped_ttbr0, 1)) {
        uint64_t *l1 = (uint64_t *)(uintptr_t)(ttbr0 & 0x0000fffffffff000ull);
        uint32_t l2_cnt = st->l2_split_count;
        if (__builtin_expect(l2_cnt > 0u, 0)) {
            if ((l1[st->l2_split_l1_idxs[0]] & 3u) != 3u) goto rearm;
            if (l2_cnt > 1u && (l1[st->l2_split_l1_idxs[1]] & 3u) != 3u) goto rearm;
        }
        {
            uint64_t e1_0 = l1[st->l1_idxs[0]];
            if (__builtin_expect((e1_0 & 3u) == 3u, 1)) {
                uint64_t *l2_0 = (uint64_t *)(uintptr_t)(e1_0 & 0x0000fffffffff000ull);
                if (__builtin_expect((l2_0[st->l2_idxs[0]] & 3u) == 3u, 1)) {
                    if (__builtin_expect(cnt == 1u, 1)) {
                        return;
                    }
                    {
                        uint64_t e1_1 = l1[st->l1_idxs[1]];
                        if (__builtin_expect((e1_1 & 3u) == 3u, 1)) {
                            uint64_t *l2_1 = (uint64_t *)(uintptr_t)(e1_1 & 0x0000fffffffff000ull);
                            if (__builtin_expect((l2_1[st->l2_idxs[1]] & 3u) == 3u, 1)) {
                                return;
                            }
                        }
                    }
                }
            }
        }
    }
rearm:
    rearm_exec_wx_slow(st, ttbr0);
}

static void sync_icache_range(uintptr_t start, uint32_t bytes)
{
    uintptr_t p = start & ~(uintptr_t)63u;
    uintptr_t end = start + bytes;
    while (p < end) {
        __asm__ volatile("dc cvau, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    __asm__ volatile(
        "dsb ish\n\t"
        "ic ialluis\n\t"
        "dsb ish\n\t"
        "isb"
        ::: "memory");
}

static void __attribute__((optimize("Os"))) try_load_plugin(ZfStubState *st)
{
    int fd = -1;
    uint32_t p_idx;
    ZfPluginHeader hdr;
    uint32_t total_bytes, alloc_bytes, reloc_bytes, i;
    uint8_t *raw_buf = (uint8_t *)0;
    uint8_t *base = (uint8_t *)0;
    void *buf_obj = (void *)0;
    uint32_t crc;
    uint32_t *relocs = (uint32_t *)0;
    void *reloc_obj = (void *)0;
    uint8_t *reloc_raw = (uint8_t *)0;
    zf_plugin_init_fn entry;
    int init_rc;

    if (__atomic_exchange_n(&st->loader_lock, 1u, __ATOMIC_ACQ_REL) != 0u) {
        return;
    }
    if (__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) != 0u ||
        __atomic_load_n(&st->escape_held, __ATOMIC_ACQUIRE) != 0u ||
        (__atomic_load_n(&st->load_attempted, __ATOMIC_ACQUIRE) != 0u && st->load_rc != -1)) {
        __atomic_store_n(&st->loader_lock, 0u, __ATOMIC_RELEASE);
        return;
    }

    st->magic = ZF_STUB_MAGIC;
    st->abi_version = ZF_STUB_ABI_VERSION;

    for (p_idx = 0u; p_idx < 4u; ++p_idx) {
        uint32_t used_flags = 0u;
        int32_t open_rc = 0;
        fd = open_read_probe(k_plugin_paths[p_idx], &used_flags, &open_rc);
        st->last_open_rc = open_rc;
        if (fd >= 0) {
            st->last_open_flags = used_flags;
            stub_copy_str(st->loaded_path, sizeof(st->loaded_path), k_plugin_paths[p_idx]);
            break;
        }
    }
    if (fd < 0) {
        st->load_rc = -1; /* No ZFLUT.BIN found yet -> clean stock passthrough */
        __atomic_store_n(&st->load_attempted, 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&st->loader_lock, 0u, __ATOMIC_RELEASE);
        if (st->hits_lv_calls >= 180u || st->hits_str_all >= 256u) {
            maybe_write_stub_diag(st);
        }
        return;
    }

    __atomic_store_n(&st->load_attempted, 1u, __ATOMIC_RELEASE);

    if (read_exact(fd, (uint8_t *)&hdr, (uint32_t)sizeof(hdr)) != (int)sizeof(hdr)) {
        st->load_rc = -2;
        goto fail;
    }
    for (i = 0u; i < 8u; ++i) {
        if (hdr.magic[i] != k_plugin_magic[i]) {
            st->load_rc = -2;
            goto fail;
        }
    }
    if (hdr.abi_version != ZF_STUB_ABI_VERSION) {
        st->load_rc = -2;
        goto fail;
    }

    if (hdr.image_bytes == 0u || hdr.exec_bytes == 0u ||
        (hdr.exec_bytes & 4095u) != 0u || hdr.exec_bytes > hdr.image_bytes ||
        hdr.exec_bytes > ZF_PLUGIN_MAX_EXEC_BYTES ||
        hdr.entry_off >= hdr.exec_bytes || (hdr.entry_off & 3u) != 0u ||
        hdr.reloc_count > 4096u) {
        st->load_rc = -3;
        goto fail;
    }

    total_bytes = hdr.image_bytes + hdr.bss_bytes;
    if (total_bytes < hdr.image_bytes || total_bytes > ZF_PLUGIN_MAX_TOTAL_BYTES) {
        st->load_rc = -3;
        goto fail;
    }
    /* Round total to 4 KiB pages + 4 KiB leading alignment slack so plugin shares NO 4 KiB page */
    alloc_bytes = ((total_bytes + 4095u) & ~4095u) + 8192u;
    buf_obj = alloc_zf_buf(st, alloc_bytes, &raw_buf);
    if (!buf_obj || !raw_buf) {
        st->load_rc = -4;
        goto fail;
    }
    base = (uint8_t *)(((uintptr_t)raw_buf + 4095u) & ~(uintptr_t)4095u);

    if (read_exact(fd, base, hdr.image_bytes) != (int)hdr.image_bytes) {
        st->load_rc = -5;
        goto fail;
    }

    reloc_bytes = hdr.reloc_count * 4u;
    if (reloc_bytes > 0u) {
        reloc_obj = alloc_zf_buf(st, reloc_bytes, &reloc_raw);
        if (!reloc_obj || !reloc_raw) {
            st->load_rc = -4;
            goto fail;
        }
        relocs = (uint32_t *)reloc_raw;
        if (read_exact(fd, reloc_raw, reloc_bytes) != (int)reloc_bytes) {
            st->load_rc = -5;
            goto fail;
        }
    }
    ZF_FILE_CLOSE(fd);
    fd = -1;

    /* Verify IEEE CRC-32 over raw on-disk image + reloc table BEFORE applying relocations */
    crc = 0xffffffffu;
    crc = crc32_update(crc, base, hdr.image_bytes);
    if (reloc_bytes > 0u) {
        crc = crc32_update(crc, reloc_raw, reloc_bytes);
    }
    crc = ~crc;
    st->crc_expected = hdr.crc32;
    st->crc_actual = crc;
    if (crc != hdr.crc32) {
        st->load_rc = -6;
        goto fail;
    }

    /* Zero BSS */
    for (i = 0u; i < hdr.bss_bytes; ++i) {
        base[hdr.image_bytes + i] = 0u;
    }

    /* Apply R_AARCH64_RELATIVE 64-bit fixups while pages are still writable */
    for (i = 0u; i < hdr.reloc_count; ++i) {
        uint32_t off = relocs[i];
        if ((off & 7u) != 0u || off + 8u > hdr.image_bytes) {
            st->load_rc = -3;
            goto fail;
        }
        *(uint64_t *)(base + off) += (uint64_t)(uintptr_t)base;
    }
    if (reloc_obj) {
        ZF_BUF_FREE(reloc_obj);
        reloc_obj = (void *)0;
    }

    /* Record main plugin buffer before MMU split allocations touch dbg_alloc_* */
    st->plugin_buf_obj = buf_obj;
    st->plugin_base = base;
    st->dbg_alloc_obj = (uint64_t)(uintptr_t)buf_obj;
    st->dbg_alloc_ptr = (uint64_t)(uintptr_t)base;

    /* Lock [base .. base + exec_bytes) as hardware W^X (EL1 RO + Executable) and sync SMP I-cache */
    if (mmu_map_exec_wx(st, (uintptr_t)base, hdr.exec_bytes) != 0) {
        st->load_rc = -7;
        goto fail;
    }
    sync_icache_range((uintptr_t)base, hdr.exec_bytes);

    st->plugin_version = hdr.plugin_version;
    st->image_bytes = hdr.image_bytes;
    st->exec_bytes = hdr.exec_bytes;
    st->bss_bytes = hdr.bss_bytes;
    st->reloc_count = hdr.reloc_count;
    stub_copy_str(st->build_tag, sizeof(st->build_tag), hdr.build_tag);

    entry = (zf_plugin_init_fn)(uintptr_t)(base + hdr.entry_off);
    init_rc = entry(st);
    if (init_rc != 0) {
        st->load_rc = -8;
        /* Keep buf_obj allocated because MMU pages point into it, leave plugin_ready=0 */
        __atomic_store_n(&st->loader_lock, 0u, __ATOMIC_RELEASE);
        maybe_write_stub_diag(st);
        return;
    }

    __atomic_store_n(&st->plugin_ready, 1u, __ATOMIC_RELEASE);
    st->load_rc = 0;
    __atomic_store_n(&st->loader_lock, 0u, __ATOMIC_RELEASE);
    maybe_write_stub_diag(st);
    return;

fail:
    if (fd >= 0) ZF_FILE_CLOSE(fd);
    if (reloc_obj) ZF_BUF_FREE(reloc_obj);
    if (buf_obj) {
        if (st->load_rc != -7) {
            st->plugin_buf_obj = (void *)0;
            st->plugin_base = (uint8_t *)0;
        }
        ZF_BUF_FREE(buf_obj);
    }
    __atomic_store_n(&st->loader_lock, 0u, __ATOMIC_RELEASE);
    maybe_write_stub_diag(st);
}

/* ---------------- Permanent Stub Hook Dispatchers ---------------- */

void zf_stub_on_151_start(const void *engine)
{
    ZfStubState *st = zf_stub_state();
    __atomic_fetch_add(&st->hits_151_calls, 1u, __ATOMIC_RELAXED);
    if (__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) && st->ops.on_151_start) {
        ensure_exec_wx_live(st);
        st->ops.on_151_start(engine);
    }
}

void zf_stub_on_jpeg_encode(const void *local_desc)
{
    ZfStubState *st = zf_stub_state();
    __atomic_fetch_add(&st->hits_jpeg_calls, 1u, __ATOMIC_RELAXED);
    if (__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) && st->ops.on_jpeg_encode) {
        ensure_exec_wx_live(st);
        st->ops.on_jpeg_encode(local_desc);
    }
}

void zf_stub_on_mipu_boot_probe(void)
{
    ZfStubState *st = zf_stub_state();
    uint32_t c = __atomic_fetch_add(&st->hits_lv_calls, 1u, __ATOMIC_RELAXED) + 1u;
    if ((c == 30u || c == 60u || c == 120u || c == 180u ||
         c == 240u || c == 300u || c == 450u || c == 600u || c == 900u) &&
        !__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&st->escape_held, __ATOMIC_ACQUIRE) &&
        (!__atomic_load_n(&st->load_attempted, __ATOMIC_ACQUIRE) || st->load_rc == -1)) {
        try_load_plugin(st);
    } else if (__atomic_load_n(&st->escape_held, __ATOMIC_ACQUIRE) &&
               c == 60u &&
               !__atomic_load_n(&st->diag_dumped, __ATOMIC_ACQUIRE)) {
        maybe_write_stub_diag(st);
    }
}

void zf_stub_on_mipu_before(uint32_t slot, uint64_t *regs)
{
    ZfStubState *st = zf_stub_state();
    if (slot < 9u) {
        __atomic_fetch_add(&st->hits_mipu_calls, 1u, __ATOMIC_RELAXED);
    }
    if (__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) && st->ops.on_mipu_before) {
        ensure_exec_wx_live(st);
        st->ops.on_mipu_before(slot, regs);
    }
}

void zf_stub_on_mipu_after(uint32_t slot, uint64_t *regs)
{
    ZfStubState *st = zf_stub_state();
    if (__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) && st->ops.on_mipu_after) {
        ensure_exec_wx_live(st);
        st->ops.on_mipu_after(slot, regs);
    }
}

uint32_t __attribute__((optimize("Os"))) zf_stub_on_lv_set_plane(void *unit, uint32_t plane_id, uint64_t *addr_box)
{
    ZfStubState *st = zf_stub_state();
    if (plane_id == 0u) {
        __atomic_fetch_add(&st->hits_lv0_calls, 1u, __ATOMIC_RELAXED);
    } else if (plane_id == 1u) {
        uint32_t c = __atomic_fetch_add(&st->hits_lv_calls, 1u, __ATOMIC_RELAXED) + 1u;
        if ((c == 30u || c == 60u || c == 120u || c == 180u ||
             c == 240u || c == 300u || c == 450u || c == 600u || c == 900u) &&
            !__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&st->escape_held, __ATOMIC_ACQUIRE) &&
            (!__atomic_load_n(&st->load_attempted, __ATOMIC_ACQUIRE) || st->load_rc == -1)) {
            try_load_plugin(st);
        } else if (__atomic_load_n(&st->escape_held, __ATOMIC_ACQUIRE) &&
                   c == 60u &&
                   !__atomic_load_n(&st->diag_dumped, __ATOMIC_ACQUIRE)) {
            maybe_write_stub_diag(st);
        }
    }
    if (__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) && st->ops.on_lv_set_plane) {
        ensure_exec_wx_live(st);
        return st->ops.on_lv_set_plane(unit, plane_id, addr_box);
    }
    return ZF_DISP_SET_PLANE(unit, plane_id, addr_box);
}

void zf_stub_on_str_boot_probe(void)
{
    ZfStubState *st = zf_stub_state();
    uint32_t s;
    if (__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) != 0u) {
        return;
    }
    if (__atomic_exchange_n(&st->str_probe_lock, 1u, __ATOMIC_ACQ_REL) != 0u) {
        return;
    }
    s = __atomic_fetch_add(&st->hits_str_all, 1u, __ATOMIC_RELAXED) + 1u;
    if ((s == 512u || s == 1024u || s == 2048u || s == 4096u) &&
        (st->hits_mcu_calls >= 1u || st->hits_lv_calls >= 30u || st->hits_lv0_calls >= 30u)) {
        if (!__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&st->escape_held, __ATOMIC_ACQUIRE) &&
            (!__atomic_load_n(&st->load_attempted, __ATOMIC_ACQUIRE) || st->load_rc == -1)) {
            try_load_plugin(st);
        } else if (!__atomic_load_n(&st->diag_dumped, __ATOMIC_ACQUIRE)) {
            maybe_write_stub_diag(st);
        }
    }
    __atomic_store_n(&st->str_probe_lock, 0u, __ATOMIC_RELEASE);
}

void * __attribute__((optimize("Os"))) zf_stub_on_raw_mcu(const void *raw_52b, void *filtered_52b)
{
    ZfStubState *st = zf_stub_state();
    __atomic_fetch_add(&st->hits_mcu_calls, 1u, __ATOMIC_RELAXED);
    if (__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) && st->ops.on_raw_mcu) {
        ensure_exec_wx_live(st);
        return st->ops.on_raw_mcu(raw_52b, filtered_52b);
    }
    /* Physical boot escape key: Nikon Zf MCU is event-driven (1 packet on press, 1 on release),
     * so latch escape_held immediately when DELETE (btn1 & 0x4000, cur1 != 0xffffffff) arrives
     * before plugin loading begins! */
    if (raw_52b) {
        uint32_t cur0 = *(const uint32_t *)((const uint8_t *)raw_52b + 0u);
        uint32_t cur1 = *(const uint32_t *)((const uint8_t *)raw_52b + 4u);
        st->last_raw_btn0 = cur0;
        st->last_raw_btn1 = cur1;
        if (st->first_raw_btn1 == 0u && cur1 != 0u) {
            st->first_raw_btn1 = cur1;
        }
        if (!__atomic_load_n(&st->escape_held, __ATOMIC_ACQUIRE)) {
            if (cur1 != 0xffffffffu && (cur1 & 0x4000u) != 0u) {
                uint32_t ds = __atomic_fetch_add(&st->delete_streak, 1u, __ATOMIC_RELAXED) + 1u;
                if (ds >= 1u &&
                    !__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) &&
                    !__atomic_load_n(&st->load_attempted, __ATOMIC_ACQUIRE)) {
                    st->magic = ZF_STUB_MAGIC;
                    st->abi_version = ZF_STUB_ABI_VERSION;
                    st->load_rc = -99;
                    __atomic_store_n(&st->escape_held, 1u, __ATOMIC_RELEASE);
                    __atomic_store_n(&st->load_attempted, 1u, __ATOMIC_RELEASE);
                }
            } else {
                __atomic_store_n(&st->delete_streak, 0u, __ATOMIC_RELAXED);
            }
        }
    }
    return (void *)raw_52b;
}

void zf_stub_on_str_lookup(uint32_t lang_id, uint32_t str_id,
                           const uint16_t **out_ptr, uint32_t *out_len)
{
    ZfStubState *st = zf_stub_state();
    __atomic_fetch_add(&st->hits_str_calls, 1u, __ATOMIC_RELAXED);
    if (__atomic_load_n(&st->plugin_ready, __ATOMIC_ACQUIRE) && st->ops.on_str_lookup) {
        ensure_exec_wx_live(st);
        st->ops.on_str_lookup(lang_id, str_id, out_ptr, out_len);
        return;
    }
    if (out_ptr) *out_ptr = k_fallback_empty;
    if (out_len) *out_len = 0u;
}
