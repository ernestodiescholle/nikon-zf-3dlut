/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ZF_LUT_STATE_H
#define ZF_LUT_STATE_H

#include <stdint.h>
#include "z8_lut_control.h"

#define ZFLUT_MAGIC           0x5A464C33u /* "ZFL3" */
#define ZFLUT_VERSION         4u          /* V5: 32-slot dir-enum + strength + shortcut/dial */
#define ZFLUT_MAX_SLOTS       32u         /* Slots 1..32 (0 = OFF / SAFE bypass) */
#define ZFLUT_PICKER_MAX_ROWS (ZFLUT_MAX_SLOTS + 5u) /* Off + 32 slots + Strength + Shortcut + LV + Reload */
#define ZFLUT_DEDUP_SLOTS     8u

/* Shortcut modes (live-shooting only; menus/playback untouched) */
#define ZFLUT_SHORTCUT_OFF     0u /* Disabled: all buttons/dials pass through to stock */
#define ZFLUT_SHORTCUT_FN_DIAL 1u /* Fn short-press: next LUT; Fn+MainDial: +/-LUT; Fn+SubDial: +/-10% strength */
#define ZFLUT_SHORTCUT_REC     2u /* REC (movie) button in Photo mode: next LUT */
#define ZFLUT_SHORTCUT_AEL     3u /* AE-L/AF-L button in Photo mode: next LUT */
#define ZFLUT_SHORTCUT_COUNT   4u

#define ZFLUT_FLAG_AUTOLOAD_CARD (1u << 0) /* Auto-scan & load slot 1 */
#define ZFLUT_FLAG_TRY_B_FIRST   (1u << 1) /* Probe B:\ before A:\ */
#define ZFLUT_FLAG_LIVEVIEW      (1u << 2) /* Grade LiveView NV12 preview */
#define ZFLUT_FLAG_MENU_ENABLED  (1u << 3) /* Native Zf menu hooks enabled */

/* Compact pre-packed .z8c container (64-byte header + Z8Cube payload). */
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

/* Native Nikon Zf C3.01 menu descriptors (exact binary layout) */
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
    uint8_t  valid;         /* +0: 1 if discovered on card */
    uint8_t  is_cube_text;  /* +1: 1=.cube text, 0=.z8c binary */
    uint8_t  grid;          /* +2: 17 / 33 (or 0 if parsed on demand) */
    uint8_t  drive;         /* +3: 'A' or 'B' */
    char     path[48];      /* +4: Openable VFS path, e.g. "A:\\LUT\\KODAK_~1.CUB" */
    char     label[28];     /* +52: Short ASCII diagnostic / fallback name */
    uint16_t utf16[32];     /* +80: Pre-encoded UTF-16LE menu row label (supports CJK LFN) */
    uint32_t utf16_bytes;   /* +144: Byte length excluding NUL */
} ZfLutSlot;

_Static_assert(sizeof(ZfLutSlot) == 148u, "ZfLutSlot must be 148 bytes");

typedef struct {
    uint32_t magic;                  /* +0x000 */
    uint32_t version;                /* +0x004: 3 */
    volatile uint32_t flags;         /* +0x008 */
    volatile uint32_t capture_epoch; /* +0x00c */

    Z8LutControl ctl;                /* +0x010..+0x028 */
    uint32_t *cache;                 /* +0x028: diagnostic copy of active 4 MiB cache */
    void *owned_buf_obj;             /* +0x030: active {Z8Cube+Cache} ZF_BUF_ALLOC handle */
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

    /* Multi-LUT catalog & hot-swap state */
    volatile uint32_t slot_count;    /* +0x198: discovered slots (0..32) */
    volatile uint32_t active_slot;   /* +0x19c: 0=OFF, 1..32=slot */
    volatile uint32_t swap_count;    /* +0x1a0: successful publish/disable swaps */
    volatile uint32_t lv_mode;       /* +0x1a4: 0=Photo+LV, 1=PhotoOnly */
    volatile uint32_t loader_lock;   /* +0x1a8: spinlock serializing scan/select */
    volatile uint32_t lv_busy;       /* +0x1ac: guard against concurrent LV unit calls */

    /* LiveView NV12 ping-pong shadow buffer & counters */
    void    *lv_buf_obj;             /* +0x1b0: persistent 2x NV12 shadow ZF_BUF_ALLOC handle */
    uint8_t *lv_buf_ptr;             /* +0x1b8 */
    uint64_t lv_pending_y[2];        /* +0x1c0: staged Y address per display unit (0/1) */
    volatile uint32_t lv_pingpong;   /* +0x1d0 */
    volatile uint32_t lv_last_fmt;   /* +0x1d4 */
    volatile uint32_t lv_last_w;     /* +0x1d8 */
    volatile uint32_t lv_last_h;     /* +0x1dc */
    volatile uint32_t hits_lv_calls; /* +0x1e0 */
    volatile uint32_t hits_lv_graded;/* +0x1e4 */
    volatile uint32_t hits_lv_bypass;/* +0x1e8 */
    volatile uint32_t hits_lv_invalid;/* +0x1ec */
    volatile uint32_t last_lv_invalid_rc; /* +0x1f0 */
    volatile uint32_t parse_lines;   /* +0x1f4: lines parsed in last .cube load */
    uint64_t lv_last_y;              /* +0x1f8 */
    uint64_t lv_last_uv;             /* +0x200 */

    /* Dynamic UTF-16LE summary badge for native Zf menu row */
    uint16_t summary_utf16[32];      /* +0x208 */
    uint32_t summary_utf16_bytes;    /* +0x248 */
    uint32_t picker_row_count;       /* +0x24c: active dynamic picker rows (3..35) */

    /* Directory enumeration telemetry & scan context (protected by loader_lock) */
    volatile int32_t  dir_rc_a_lut;  /* +0x250 */
    volatile int32_t  dir_rc_a_root; /* +0x254 */
    volatile int32_t  dir_rc_b_lut;  /* +0x258 */
    volatile uint32_t dir_entries_seen; /* +0x25c */

    /* Discovered card LUT slots (32 x 148B = 4,736B = 0x1280) */
    ZfLutSlot slots[ZFLUT_MAX_SLOTS];/* +0x260..+0x14e0 */

    /* Dynamic RW picker menu descriptors (empty slots hidden; rebuilt on scan) */
    ZfMenuPt  picker_pt;                         /* +0x14e0 (80 B) */
    uint64_t  picker_evgs[ZFLUT_PICKER_MAX_ROWS];/* +0x1530 (296 B) */
    ZfMenuRow picker_rows[ZFLUT_PICKER_MAX_ROWS];/* +0x1658 (1628 B) */

    /* Temporary scan callback context (protected by loader_lock, outside RX cave) */
    char     scan_dir_prefix[20];
    uint8_t  scan_drive;
    uint8_t  scan_pad[3];
    uint32_t scan_raw_count;

    /* V5: LUT Strength (0..100%) & Custom Shortcut/Dial Control (+0x1cd0) */
    volatile uint32_t v5_inited;              /* 0 on cold boot -> auto-init strength=100, shortcut=Fn+Dial */
    volatile uint32_t strength_pct;           /* 0..100 (default 100) */
    volatile uint32_t shortcut_mode;          /* 0=Off, 1=Fn+Dial, 2=REC, 3=AE-L */
    volatile int32_t  pending_slot_delta;     /* Queued slot steps from shortcut/Fn+MainDial */
    volatile int32_t  pending_strength_delta; /* Queued strength delta from Fn+SubDial */
    volatile uint32_t fn_held_lv;             /* 1 while Fn held & swallowed in LiveView */
    volatile uint32_t fn_used_dial;           /* 1 if dial moved while Fn held */
    volatile uint32_t hits_input_total;       /* Total 0x403ee574 calls observed */
    volatile uint32_t hits_shortcut_lut;      /* Shortcut/dial LUT switch triggers */
    volatile uint32_t hits_shortcut_strength; /* Fn+SubDial strength triggers */
    uint16_t strength_utf16_zh[24];           /* "LUT 强度: 100%" */
    uint16_t strength_utf16_en[24];           /* "LUT Strength: 100%" */
    uint32_t raw_prev_btn0;                   /* Previous raw MCU btn0 word (0x40d2a7dc) */
    uint32_t raw_prev_btn1;                   /* Previous raw MCU btn1 word (0x40d2a7dc) */
    uint32_t raw_masked_btn0;                 /* Currently masked btn0 bits (Fn/AE-L) */
    uint32_t raw_masked_btn1;                 /* Currently masked btn1 bits (REC) */
} ZfLutState;

#define ZFLUT_STATE_VA      0x0000000a02816400ull
#define ZFLUT_PICKER_PT_OFF 0x14e0u
#define ZFLUT_PICKER_PT_VA  (ZFLUT_STATE_VA + (uint64_t)ZFLUT_PICKER_PT_OFF)

_Static_assert(__builtin_offsetof(ZfLutState, slots) == 0x260u, "slots offset mismatch");
_Static_assert(__builtin_offsetof(ZfLutState, picker_pt) == ZFLUT_PICKER_PT_OFF, "picker_pt offset mismatch");
_Static_assert(__builtin_offsetof(ZfLutState, v5_inited) == 0x1cd0u, "v5_inited offset mismatch");
_Static_assert(sizeof(ZfLutState) <= 0x2400u, "ZfLutState exceeds 9 KiB verified RW cave");

static inline ZfLutState *zf_lut_state(void)
{
    return (ZfLutState *)(uintptr_t)ZFLUT_STATE_VA;
}

void zf_lut_on_151_start(const void *engine);
void zf_lut_on_jpeg_encode(const void *local_desc);
uint32_t zf_lut_on_lv_set_plane(void *unit, uint32_t plane_id, uint64_t *addr_box);
void *zf_lut_on_raw_mcu(const void *raw_52b, void *filtered_52b);
uint32_t zf_lut_scan_cards(void);
int32_t zf_lut_select_slot(uint32_t slot_1based);
void zf_lut_set_strength(uint32_t pct);
void zf_lut_cycle_strength_menu(void);
void zf_lut_cycle_shortcut_mode(void);
void zf_lut_ensure_defaults(void);
void zf_lut_refresh_summary(void);
void zf_lut_rebuild_picker_rows(void);

#endif
