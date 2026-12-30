/* SPDX-License-Identifier: GPL-3.0-only */
/* Frozen ABI v1 between the permanent minimal Nikon Zf (C3.01) EG Card-Loader Stub
 * and dynamically SD-card-loaded AArch64 plugins (A:\LUT\ZFLUT.BIN / B:\LUT\ZFLUT.BIN).
 *
 * Permanent design guarantee:
 *  - EG stub contains ZERO LUT math, ZERO .cube parsing, ZERO menu tables, ZERO OSD code.
 *  - When no valid CRC-32 ZFLUT.BIN is on the card, the camera behaves 100% stock
 *    (even Photo Shooting Menu stays stock 49 rows).
 *  - Future feature upgrades/bugfixes only replace ZFLUT.BIN on the SD card.
 */
#ifndef ZF_CARD_ABI_H
#define ZF_CARD_ABI_H

#include <stdint.h>

#define ZF_STUB_MAGIC        0x5A465354u /* "ZFST" */
#define ZF_STUB_ABI_VERSION  3u
#define ZF_STUB_STATE_VA     0x0000000a02816400ull

#define ZF_STUB_FLAG_LIVEVIEW     (1u << 2)
#define ZF_STUB_FLAG_MENU_ENABLED (1u << 3)

#define ZF_PLUGIN_MAX_TOTAL_BYTES (512u * 1024u) /* 512 KiB cap for ZFLUT.BIN + BSS */
#define ZF_PLUGIN_MAX_EXEC_BYTES  (192u * 1024u) /* 192 KiB exec cap in V8.0 stub */

/* Hook slot indices passed to on_mipu_before / on_mipu_after (ABI v3) */
#define ZF_MIPU_SLOT_LV_S0        0u /* 0x40e574ac -> bl 0x4101d2b0 */
#define ZF_MIPU_SLOT_STILL_FE_S0  1u /* 0x40e596a0 -> bl 0x4101e000 */
#define ZF_MIPU_SLOT_STILL_BE_S0  2u /* 0x40e6c20c -> bl 0x4101e000 */
#define ZF_MIPU_SLOT_LV_S1        3u /* 0x40e578d4 -> bl 0x4101d73c */
#define ZF_MIPU_SLOT_LV_S2        4u /* 0x40e57a14 -> bl 0x4101d980 */
#define ZF_MIPU_SLOT_STILL_FE_S1  5u /* 0x40e5981c -> bl 0x4101e670 */
#define ZF_MIPU_SLOT_STILL_FE_S2  6u /* 0x40e599bc -> bl 0x4101e924 */
#define ZF_MIPU_SLOT_STILL_BE_S1  7u /* 0x40e6c474 -> bl 0x4101e670 */
#define ZF_MIPU_SLOT_STILL_BE_S2  8u /* 0x40e6c62c -> bl 0x4101e924 */
#define ZF_HOOK_SLOT_PNG_GET_0         9u /* 0x40335c3c -> bl 0x40338a1c */
#define ZF_HOOK_SLOT_PNG_GET_1        10u /* 0x40335dc4 -> bl 0x40338a1c */
#define ZF_HOOK_SLOT_JPEG_KICK_0      11u /* 0x40c9cd7c -> bl 0x40c0d5c0 */
#define ZF_HOOK_SLOT_JPEG_KICK_1      12u /* 0x40c9cdc4 -> bl 0x40c0d5c0 */
#define ZF_HOOK_SLOT_LV_TASK_SUB      13u /* 0x402bf56c -> b  0x402d6394 (tail branch) */
#define ZF_HOOK_SLOT_LV_DISP_SUB      14u /* 0x402d6644 -> bl 0x402d9930 */
#define ZF_HOOK_SLOT_HUD_ASSIST_VIS   15u /* 6x bl 0x40417a24 (Z52 Slot 44 shared) */
#define ZF_HOOK_SLOT_HUD_ASSIST_COMMIT 16u /* 0x40444bd4 -> bl 0x4043674c (Z52 Slot 63) */
#define ZF_HOOK_SLOT_MIPU_LV_AUX      17u /* 0x40e57c10 -> bl 0x4101d870 (aux/video MIPU_LV) */
#define ZF_HOOK_SLOT_COUNT            18u

/* 64-byte header at offset 0 of ZFLUT.BIN */
typedef struct {
    uint8_t  magic[8];       /* "ZFLMOD01" */
    uint32_t abi_version;    /* 1 */
    uint32_t plugin_version; /* e.g. 600 = V6.0, 601 = V6.1 */
    uint32_t image_bytes;    /* Bytes of flat .text+.rodata+.data loaded at plugin_base */
    uint32_t exec_bytes;     /* 4 KiB-aligned executable prefix (.text+.rodata) locked EL1 RO+X */
    uint32_t bss_bytes;      /* Zero-initialized tail bytes immediately after image_bytes */
    uint32_t entry_off;      /* Byte offset of `int zf_plugin_init(ZfStubState *stub)` */
    uint32_t reloc_count;    /* Number of uint32_t R_AARCH64_RELATIVE offsets following image_bytes */
    uint32_t crc32;          /* IEEE CRC-32 covering [image_bytes + reloc_count*4] after header */
    uint32_t flags;          /* Reserved (0) */
    char     build_tag[20];  /* NUL-terminated ASCII version tag, e.g. "ZFLUT-V6.0-CARD" */
} ZfPluginHeader;

_Static_assert(sizeof(ZfPluginHeader) == 64u, "ZfPluginHeader must be 64 bytes");

/* Callbacks registered by the card-loaded plugin into ZfStubState.ops */
typedef struct {
    void     (*on_151_start)(const void *engine);
    void     (*on_jpeg_encode)(const void *local_desc);
    uint32_t (*on_lv_set_plane)(void *unit, uint32_t plane_id, uint64_t *addr_box);
    void    *(*on_raw_mcu)(const void *raw_52b, void *filtered_52b);
    void     (*on_str_lookup)(uint32_t lang_id, uint32_t str_id,
                              const uint16_t **out_ptr, uint32_t *out_len);
    void     (*on_mipu_before)(uint32_t slot, uint64_t *regs);
    void     (*on_mipu_after)(uint32_t slot, uint64_t *regs);
    uint64_t (*reserved2)(void);
} ZfPluginOps;

/* Resident permanent stub control block in stock zero RW cave (0xa02816400) */
typedef struct {
    uint32_t magic;                  /* +0x00: "ZFST" */
    uint32_t abi_version;            /* +0x04: 1 */
    volatile uint32_t flags;         /* +0x08: boot flags patched into EG (e.g. 0x0c) */
    volatile uint32_t plugin_ready;  /* +0x0c: 0=stock passthrough, 1=plugin active */

    volatile uint32_t load_attempted;/* +0x10 */
    volatile int32_t  load_rc;       /* +0x14: 0=OK, <0=diagnostic failure code */
    volatile uint32_t plugin_version;/* +0x18 */
    volatile uint32_t image_bytes;   /* +0x1c */
    volatile uint32_t exec_bytes;    /* +0x20 */
    volatile uint32_t bss_bytes;     /* +0x24 */
    volatile uint32_t reloc_count;   /* +0x28 */
    volatile uint32_t crc_expected;  /* +0x2c */
    volatile uint32_t crc_actual;    /* +0x30 */
    volatile uint32_t loader_lock;   /* +0x34 */

    void    *plugin_buf_obj;         /* +0x38: ZF_BUF_ALLOC handle */
    uint8_t *plugin_base;            /* +0x40: 4 KiB-aligned plugin load VA */
    void    *plugin_state;           /* +0x48: plugin-owned diagnostic state pointer */
    void    *l3_objs[2];             /* +0x50: allocated 4 KiB L3 table handles */
    uint64_t l3_vas[2];              /* +0x60: installed L3 table VAs */

    volatile uint32_t hits_lv_calls; /* +0x70 */
    volatile uint32_t hits_mcu_calls;/* +0x74 */
    volatile uint32_t hits_str_calls;/* +0x78 */
    volatile uint32_t hits_jpeg_calls;/* +0x7c */
    volatile uint32_t hits_151_calls;/* +0x80 */
    volatile uint32_t hits_mipu_calls;/* +0x84 */

    char     loaded_path[32];        /* +0x88 */
    char     build_tag[24];          /* +0xa8 */

    ZfPluginOps ops;                 /* +0xc0..+0x100 */

    /* Gate 0 real-hardware hardening & wake-recovery telemetry (+0x100..+0x138) */
    uint64_t mapped_ttbr0;           /* +0x100: TTBR0_EL1 where L3 W^X tables were installed */
    uint64_t l3_pas[2];              /* +0x108: AT S1E1R verified physical addresses of L3 tables */
    uint32_t l1_idxs[2];             /* +0x118: L1 indices covering [plugin_base..exec_end) */
    uint32_t l2_idxs[2];             /* +0x120: L2 indices split for [plugin_base..exec_end) */
    uint32_t l3_count;               /* +0x128: number of L2 blocks split (1 or 2) */
    volatile uint32_t escape_held;   /* +0x12c: 1 if DELETE held during boot -> skipped ZFLUT.BIN */
    volatile uint32_t wx_rearm_count;/* +0x130: times L3 W^X self-healed after wake/remap */
    volatile uint32_t pad1;          /* +0x134 */
    uint64_t str_chain_va;           /* +0x138: 0=Stock C3.01 (0x40338eec); nonzero=zf-mods 28-loc VA */

    /* V6.4.1 real-hardware hardening & on-demand X-ray telemetry (+0x140..+0x1c0) */
    volatile uint32_t hits_lv0_calls;/* +0x140 */
    volatile uint32_t hits_str_all;  /* +0x144 */
    volatile uint32_t last_raw_btn0; /* +0x148 */
    volatile uint32_t last_raw_btn1; /* +0x14c */
    volatile uint32_t first_raw_btn1;/* +0x150 */
    volatile uint32_t delete_streak; /* +0x154 */
    volatile int32_t  last_open_rc;  /* +0x158 */
    volatile int32_t  mmu_rc;        /* +0x15c */
    volatile uint32_t diag_dumped;   /* +0x160: 0=none, 1=dumped -1, 2=dumped terminal */
    volatile uint32_t l2_split_count;/* +0x164: number of 1 GiB L1 blocks split into L2 */
    uint64_t dbg_alloc_obj;          /* +0x168 */
    uint64_t dbg_alloc_ptr;          /* +0x170 */
    uint64_t dbg_tcr;                /* +0x178 */
    uint64_t dbg_e1;                 /* +0x180 */
    uint64_t dbg_e2;                 /* +0x188 */
    void    *l2_objs[2];             /* +0x190: allocated 4 KiB L2 table handles */
    uint64_t l2_pas[2];              /* +0x1a0: AT S1E1R verified physical addresses of L2 tables */
    uint32_t l2_split_l1_idxs[2];    /* +0x1b0: L1 indices split from 1 GiB blocks */
    volatile uint32_t str_probe_lock;/* +0x1b8 */
    volatile uint32_t last_open_flags;/* +0x1bc */
} ZfStubState;

_Static_assert(__builtin_offsetof(ZfStubState, flags) == 0x08u, "flags must stay at +0x08");
_Static_assert(__builtin_offsetof(ZfStubState, ops) == 0xc0u, "ops offset mismatch");
_Static_assert(__builtin_offsetof(ZfStubState, mapped_ttbr0) == 0x100u, "mapped_ttbr0 offset mismatch");
_Static_assert(__builtin_offsetof(ZfStubState, str_chain_va) == 0x138u, "str_chain_va must be at +0x138");
_Static_assert(__builtin_offsetof(ZfStubState, hits_lv0_calls) == 0x140u, "hits_lv0_calls must be at +0x140");
_Static_assert(sizeof(ZfStubState) <= 0x200u, "ZfStubState must stay compact");

typedef int (*zf_plugin_init_fn)(ZfStubState *stub);

static inline ZfStubState *zf_stub_state(void)
{
    return (ZfStubState *)(uintptr_t)ZF_STUB_STATE_VA;
}

#endif
