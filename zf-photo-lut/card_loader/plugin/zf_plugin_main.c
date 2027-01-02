/* SPDX-License-Identifier: GPL-3.0-only */
/* Nikon Zf C3.01 in-camera 3D LUT runtime (V7.0 Dual-Hardware MIPU Scheme A2):
 *  - Mode 0 (Default, Dual-HW): MIPU_LV 0ms + MIPU Still 0ms (0% burst loss, RAW/HEIF untouched)
 *  - Mode 1 (HW-LV + 3D LUT):   MIPU_LV 0ms + engine15e2 True 3D LUT Still JPEG
 *  - Mode 2 (Still 3D LUT):     Both MIPU off + engine15e2 True 3D LUT Still JPEG
 *  - Automatic VFS directory enumeration (0x402e4120) for up to 32 *.cube / *.cub / *.z8c files
 *  - OKLab perceptual fitter runs in callee-saved FP trampoline (zf_fp_tramp.S)
 *
 * Strictly freestanding AArch64 scalar (-mgeneral-regs-only -ffixed-x18) except zf_mipu_fit.c.
 */
#include "zf_plugin_state.h"
#include "zf_isp_mipu.h"
#include "zf_png_service.h"
#include "zf_photo_fx.h"
#include "zf_pc_recipes_c301.h"
#include "zf_post_gamma_lut.h"

#define ZF_COLD __attribute__((noinline))

ZfPluginState g_zf_plugin_state;
static ZfMipuGrade g_mipu_grade;
static ZfMipuGrade g_mipu_grade_eff;

/* V8.0.8/V8.1.0/V8.2.3: 64-entry LRU RAM cache + persistent SD ZFLUT.CACHE (v4: EXPEED 7 CPXS order) */
#define ZFLUT_GRADE_CACHE_SLOTS  40u
#define ZFLUT_CUBE_SRC_GRID_MAX  65u
#define ZFLUT_CACHE_FILE_MAGIC   0x3143465Au /* "ZFC1" */
#define ZFLUT_CACHE_FILE_VERSION 4u

typedef struct {
    uint32_t    valid;
    uint32_t    content_fp;
    uint32_t    path_crc;
    uint32_t    strength_pct;
    uint32_t    loaded_grid;
    uint32_t    lru_stamp;
    ZfMipuGrade grade;
} ZfMipuGradeCacheEntry;

_Static_assert(sizeof(ZfMipuGradeCacheEntry) == 824u, "ZfMipuGradeCacheEntry must be 824 bytes");

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t entry_size;
    uint32_t entry_count;
    uint32_t payload_crc;
    uint32_t header_crc;
    uint32_t reserved[2];
} ZfCacheFileHeader;

_Static_assert(sizeof(ZfCacheFileHeader) == 32u, "ZfCacheFileHeader must be 32 bytes");

static ZfMipuGradeCacheEntry g_mipu_grade_cache[ZFLUT_GRADE_CACHE_SLOTS];
static uint32_t g_mipu_cache_clock;

/* Verified Zf C3.01 stock firmware function addresses */
typedef int      (*zf_open_fn)(const char *path, uint32_t mode, uint32_t flags);
typedef int      (*zf_read_fn)(int handle, void *buffer, uint32_t bytes, uint32_t *transferred);
typedef int      (*zf_close_fn)(int handle);
typedef int      (*zf_dir_cb_fn)(const void *dirent);
typedef int      (*zf_dir_enum_fn)(const char *dir_path, uint32_t attr_mask, zf_dir_cb_fn cb);
typedef void    *(*zf_alloc_fn)(uint32_t arena, uint32_t type, uint32_t bytes);
typedef void     (*zf_free_fn)(void *object);
typedef uint32_t (*zf_disp_set_plane_fn)(void *unit, uint32_t plane_id, uint64_t *addr_box);
typedef void    *(*zf_get_ui_page_fn)(void);

#define ZF_FILE_OPEN       ((zf_open_fn)0x402e3ad0ull)
#define ZF_FILE_READ       ((zf_read_fn)0x402e3bd0ull)
#define ZF_FILE_CLOSE      ((zf_close_fn)0x402e3b30ull)
typedef int (*zf_write_fn)(int handle, const void *buffer, uint32_t bytes, uint32_t *transferred);
typedef int (*zf_delete_fn)(const char *path);
#define ZF_FILE_WRITE      ((zf_write_fn)0x402e3c3cull)
#define ZF_FILE_DELETE     ((zf_delete_fn)0x402e3e2cull)
#define ZF_DIR_ENUM        ((zf_dir_enum_fn)0x402e4120ull)
#define ZF_BUF_ALLOC       ((zf_alloc_fn)0x410173b8ull)
#define ZF_BUF_FREE        ((zf_free_fn)0x410176a0ull)
#define ZF_DISP_SET_PLANE  ((zf_disp_set_plane_fn)0x402b37e0ull)
#define ZF_GET_UI_PAGE     ((zf_get_ui_page_fn)0x403e49d4ull)

/* Disassembly-verified Nikon Zf C3.01 Picture Control & Cloud Picture Control (云创) APIs */
#define ZF_FW_PROP_GET_VA      0x403f6118ull
#define ZF_FW_PROP_SET_VA      0x403f611cull
#define ZF_PROP_WB_MODE        0x07000502u
#define ZF_PROP_WB_AUTO        0x07000503u
#define ZF_PROP_WB_SUB510      0x07000510u
#define ZF_PROP_WB_KELVIN      0x07000515u
#define ZF_WB_MODE_AUTO        0u
#define ZF_WB_MODE_KELVIN      7u
#define ZF_WB_MODE_MAX         9u
#define ZF_WB_AUTO_MAX         2u
#define ZF_WB_K_MIN            2500u
#define ZF_WB_K_MAX            10000u
#define ZF_WB_R13_TARGET_K     5600u
#define ZF_WB_CHG_MODE         1u
#define ZF_WB_CHG_KELVIN       2u
#define ZF_FW_PC_GET_VA        0x40404638ull /* Active PC ID (Photo: 0..48 via prop 0x07000518 & table 0x429d93e8; 2=Neutral, 31..39=C1..C9, 40..48=Cloud 1..9) */
#define ZF_FW_PC_SET_VA        0x40404780ull /* Set PC ID (0..48 -> 0x410a3db8 -> 0x410a4e9c: writes 0x07000518 & 0x01001c28 + calls 0x40e98d70 ISP/HUD notify) */
#define ZF_FW_PC_NOTIFY_VA     0x40e98d70ull /* Thread-safe PC event 0x40000410 notify (zero NVRAM write!) */
#define ZF_PROP_SHOOT_MODE     0x00001f8cu   /* 0=Photo, 1=Video (546 refs) */
#define ZF_PROP_BW_MODE        0x06000015u   /* 0=Color, 1=B&W Monochrome */
#define ZF_PROP_PC_PHOTO       0x07000518u   /* Photo Picture Control raw property (for diagnostics) */
#define ZF_PC_ID_STANDARD      1u
#define ZF_PC_ID_NEUTRAL       2u
#define ZF_PC_ID_MAX           48u

/* Verified Zf C3.01 VFS directory entry struct (544 B = 0x220, verified at 0x4087bfbc & 0x40883b78) */
typedef struct {
    char     short_name[14]; /* +0x000: NUL-terminated 8.3 ASCII short name */
    uint16_t lfn[256];       /* +0x00e: NUL-terminated UTF-16LE Long File Name (or 0) */
    uint8_t  attr;           /* +0x20e: FAT attributes (0x10=DIR, 0x08=VOL) */
    uint8_t  pad0;           /* +0x20f */
    uint16_t mtime;          /* +0x210 */
    uint16_t mdate;          /* +0x212 */
    uint8_t  flags2;         /* +0x214 */
    uint8_t  pad1[3];        /* +0x215 */
    uint32_t size_lo;        /* +0x218 */
    uint32_t size_hi;        /* +0x21c */
} ZfDirEntry;

_Static_assert(sizeof(ZfDirEntry) == 0x220u, "ZfDirEntry must be 544 bytes");
_Static_assert(__builtin_offsetof(ZfDirEntry, lfn) == 0x00eu, "lfn offset mismatch");
_Static_assert(__builtin_offsetof(ZfDirEntry, attr) == 0x20eu, "attr offset mismatch");
_Static_assert(__builtin_offsetof(ZfDirEntry, size_lo) == 0x218u, "size_lo offset mismatch");

/* Widened Zf EL1 memory bounds for real-hardware DRAM (> 1 GiB) */
#define ZF_SYSRAM_LO   0x0000000a00000000ull
#define ZF_SYSRAM_HI   0x0000000c00000000ull
#define ZF_IMGRAM_LO   0x0000000800000000ull
#define ZF_IMGRAM_HI   0x0000000a00000000ull

#define ZF_ENGINE151_STILL_BASE 0x15100000ull

/* Verified Zf C3.01 / zf-mods 03.01.02 cacheable SYSRAM DISP channel structs (ZERO MMIO reads!)
 * Disassembled from LV_SITE_1 (0x402ca9d4) & LV_SITE_2 (0x402d9930) + 0x402b3a00. */
#define ZF_DISP_CH1_UNIT_PTR ((const void * const *)0x0000000a02f75ff0ull)
#define ZF_DISP_CH1_CTX      ((const uint8_t *)     0x0000000a02f76070ull)
#define ZF_DISP_CH2_UNIT_PTR ((const void * const *)0x0000000a02f84a70ull)
#define ZF_DISP_CH2_CTX      ((const uint8_t *)     0x0000000a02f84a88ull)
#define ZF_DISP_ACTIVE_SEL_VA  0x0000000a02810500ull /* 0=LCD, 1=EVF (0x402d6b44) */
#define ZF_OSD_LAYER_TBL_VA    0x0000000a0305aa08ull /* 0x4034888c, stride 0x1938, L1 +0x0b0 */
#define ZF_OSD_COMMIT_L1_VA    0x0000000a03050d18ull /* 0x4033d080 last committed L1 (+0=hw_fmt) */

/* Single contiguous allocation for Z8Cube (217,196 B) + L2-resident 33^3 Still LUT (144,064 B) + 16 KiB OKLab fit work + untuned base Z8Cube */
#define ZFLUT_CACHE_OFFSET     0x00036000u /* 221,184 B (> sizeof(Z8Cube), 4 KiB aligned) */
#define ZFLUT_FIT_WORK_OFFSET  0x0005a000u /* 368,640 B (221,184 + 144,064 = 365,248 <= 368,640) */
#define ZFLUT_BASE_CUBE_OFFSET 0x00060000u /* 393,216 B (untuned Z8Cube, 4 KiB aligned) */
#define ZFLUT_ALLOC_BYTES      0x00096000u /* 614,400 B (600 KiB, 4 KiB aligned) */

_Static_assert(ZFLUT_CACHE_OFFSET + sizeof(ZfStill33Lut) <= ZFLUT_FIT_WORK_OFFSET, "ZfStill33Lut overflow");
_Static_assert(ZFLUT_FIT_WORK_OFFSET + ZF_MIPU_FIT_WORK_BYTES <= ZFLUT_BASE_CUBE_OFFSET, "FIT_WORK overflow");
_Static_assert(ZFLUT_BASE_CUBE_OFFSET + sizeof(Z8Cube) <= ZFLUT_ALLOC_BYTES, "ZFLUT_BASE_CUBE overflow");

#define ZFLUT_BOUNCE_BYTES 512u       /* Low-DRAM stack bounce for A:\ NoC group12 DMA */
#define CACHE_LINE_BYTES   64u

static const uint8_t k_file_magic[8] = { 'Z', 'F', 'L', 'U', 'T', '8', 'C', '1' };

static inline uint64_t read_cntvct_el0(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
}

static inline uint64_t read_cntfrq_el0(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v;
}

static uint64_t __attribute__((noinline)) at_s1e1r_raw(uint64_t va)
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

static uint64_t __attribute__((noinline)) to_cacheable_alias(uint64_t va)
{
    uint64_t alias, p0, p1;
    if ((va >> 34) == 3ull) {
        return va;
    }
    if (!((va >= 0x800000000ull && va < 0x900000000ull) ||
          (va >= 0xa04000000ull && va < 0xa80000000ull))) {
        return va;
    }
    alias = va + 0x400000000ull;
    p0 = at_s1e1r_raw(va);
    p1 = at_s1e1r_raw(alias);
    if (((p0 | p1) & 1ull) == 0ull &&
        (p0 & 0x0000fffffffff000ull) == (p1 & 0x0000fffffffff000ull) &&
        ((p1 >> 56) & 0xffu) == 0xffu) {
        return alias;
    }
    return va;
}

static void __attribute__((noinline)) dcache_civac_nodsb_range(const void *addr, size_t size)
{
    uintptr_t p, end;
    if (!addr || !size) {
        return;
    }
    p = ((uintptr_t)addr) & ~(uintptr_t)(CACHE_LINE_BYTES - 1u);
    end = (uintptr_t)addr + size;
    while (p < end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += CACHE_LINE_BYTES;
    }
}

/* Boundary-safe D-cache invalidate (dc civac on partial 64B edges, fast dc ivac on interior lines). */
static void __attribute__((noinline)) dcache_inv_nodsb_range(const void *addr, size_t size)
{
    const uintptr_t mask = ~(uintptr_t)(CACHE_LINE_BYTES - 1u);
    uintptr_t raw_start, raw_end, p, full_end;
    if (!addr || !size) {
        return;
    }
    raw_start = (uintptr_t)addr;
    raw_end = raw_start + size;
    if (raw_end < raw_start) {
        return;
    }
    p = raw_start & mask;
    if (p < raw_start) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += CACHE_LINE_BYTES;
    }
    full_end = raw_end & mask;
    while (p < full_end) {
        __asm__ volatile("dc ivac, %0" :: "r"(p) : "memory");
        p += CACHE_LINE_BYTES;
    }
    if (p < raw_end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    }
}

static void __attribute__((noinline)) dcache_civac_range(const void *addr, size_t size)
{
    if (!addr || !size) {
        return;
    }
    dcache_civac_nodsb_range(addr, size);
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
}

static void __attribute__((noinline)) dcache_civac_alias(const void *p, size_t n)
{
    if ((uint64_t)(uintptr_t)p >= 0xc00000000ull) {
        dcache_civac_range(p, n);
    }
}

/* SDHCI ADMA2 D-cache coherency wrapper for real Cortex-A53 silicon:
 * ZF_FILE_READ (0x402e3bd0) does not invalidate CPU D-cache around DMA writes. */
static int zf_file_read_dma(int fd, void *buf, uint32_t want, uint32_t *got)
{
    uint32_t aligned = (want + 63u) & ~63u;
    int rc;
    dcache_civac_range(buf, (size_t)aligned);
    rc = ZF_FILE_READ(fd, buf, want, got);
    dcache_civac_range(buf, (size_t)aligned);
    return rc;
}

static int __attribute__((noinline)) zf_open_ro(const char *path)
{
    return ZF_FILE_OPEN(path, 0u, 0x20u);
}

static void __attribute__((noinline)) zf_close(int fd)
{
    ZF_FILE_CLOSE(fd);
}

static int __attribute__((noinline)) zf_write_file(const char *path, const void *buf,
                                                   uint32_t len, uint32_t *out_wrote,
                                                   int write_err_rc)
{
    int fd;
    uint32_t wrote = 0u;
    dcache_civac_range(buf, (size_t)((len + 63u) & ~63u));
    (void)ZF_FILE_DELETE(path);
    fd = ZF_FILE_OPEN(path, 0x101u, 0x20u);
    if (fd < 0) {
        if (out_wrote) *out_wrote = 0u;
        return fd;
    }
    if (ZF_FILE_WRITE(fd, buf, len, &wrote) < 0 || wrote != len) {
        zf_close(fd);
        if (out_wrote) *out_wrote = wrote;
        return write_err_rc;
    }
    zf_close(fd);
    if (out_wrote) *out_wrote = wrote;
    return 0;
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

static uint32_t crc32_ieee(const uint8_t *data, uint32_t len)
{
    return ~crc32_update(0xffffffffu, data, len);
}

static void zero_u32(uint32_t *dst, uint32_t words)
{
    uint32_t i;
    for (i = 0; i < words; ++i) {
        dst[i] = 0u;
    }
}

/* Freestanding memcpy/memset emitted by GCC -Os for large struct copies/clears. */
__attribute__((visibility("hidden"))) void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) {
        *d++ = *s++;
    }
    return dst;
}

__attribute__((visibility("hidden"))) void *memset(void *dst, int c, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    while (n--) {
        *d++ = (uint8_t)c;
    }
    return dst;
}

static uint32_t ascii_upper(uint32_t c)
{
    if (c >= 'a' && c <= 'z') {
        return c - ('a' - 'A');
    }
    return c;
}

static void __attribute__((noinline)) copy_str(char *dst, uint32_t cap, const char *src)
{
    uint32_t i = 0;
    if (!cap) return;
    while (i + 1u < cap && src[i]) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static int str_eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        if (ascii_upper((uint8_t)*a) != ascii_upper((uint8_t)*b)) {
            return 0;
        }
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0');
}

static int str_eq_prefix(const char *s, const char *prefix)
{
    while (*prefix) {
        if (*s++ != *prefix++) return 0;
    }
    return 1;
}

static uint32_t ascii_to_utf16(uint16_t *dst, uint32_t max_chars, const char *src)
{
    uint32_t i = 0;
    while (i + 1u < max_chars && src[i]) {
        dst[i] = (uint16_t)(uint8_t)src[i];
        ++i;
    }
    dst[i] = 0u;
    return i * 2u;
}

/* Decode UTF-8 (ASCII + BMP CJK U+0080..U+FFFF) into UTF-16LE. Returns char count (excl NUL). */
static uint32_t utf8_to_utf16_chars(uint16_t *dst, uint32_t max_chars, const char *src)
{
    uint32_t out = 0;
    const uint8_t *p = (const uint8_t *)src;
    while (*p && out + 1u < max_chars) {
        uint8_t b0 = *p++;
        if (b0 < 0x80u) {
            if (b0 >= 0x20u) {
                dst[out++] = (uint16_t)b0;
            }
        } else if ((b0 & 0xe0u) == 0xc0u && (p[0] & 0xc0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(b0 & 0x1fu) << 6) | (uint32_t)(p[0] & 0x3fu);
            p += 1;
            dst[out++] = (uint16_t)cp;
        } else if ((b0 & 0xf0u) == 0xe0u && (p[0] & 0xc0u) == 0x80u && (p[1] & 0xc0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(b0 & 0x0fu) << 12) |
                          ((uint32_t)(p[0] & 0x3fu) << 6) |
                          (uint32_t)(p[1] & 0x3fu);
            p += 2;
            dst[out++] = (uint16_t)cp;
        } else if ((b0 & 0xf8u) == 0xf0u && p[0] && p[1] && p[2]) {
            p += 3; /* Skip non-BMP astral codepoints */
        }
    }
    dst[out] = 0u;
    return out;
}

static uint32_t utf16_len(const uint16_t *s)
{
    uint32_t n = 0;
    while (s[n] != 0u) {
        ++n;
    }
    return n;
}

/* Sanitize ASCII characters absent from Nikon Zf's subsetted CJK menu bitmap font
 * ('~', '_', '{', '}', etc. and lowercase 'j' -> uppercase word like "Fuji" -> "FUJI")
 * so menu rows and badges render with zero missing-glyph boxes. */
static void sanitize_menu_utf16(uint16_t *s, uint32_t len)
{
    uint32_t i = 0u;
    for (i = 0u; i < len; ++i) {
        uint16_t c = s[i];
        if (c == (uint16_t)'~') {
            s[i] = (uint16_t)'-';
        } else if (c == (uint16_t)'_') {
            s[i] = (uint16_t)' ';
        } else if (c == (uint16_t)'{' || c == (uint16_t)'[') {
            s[i] = (uint16_t)'(';
        } else if (c == (uint16_t)'}' || c == (uint16_t)']') {
            s[i] = (uint16_t)')';
        } else if (c == (uint16_t)'&') {
            s[i] = (uint16_t)'+';
        } else if (c == (uint16_t)'@') {
            s[i] = (uint16_t)'-';
        } else if (c == (uint16_t)'|' || c == (uint16_t)'\\' || c == (uint16_t)'^' ||
                   c == (uint16_t)'`' || c == (uint16_t)'"') {
            s[i] = (uint16_t)' ';
        }
    }
    /* Lowercase 'j' is absent from Nikon Zf's Simplified Chinese menu font while 'J' exists:
     * cleanly uppercase any ASCII word containing 'j' (e.g., "Fuji" -> "FUJI"). */
    i = 0u;
    while (i < len) {
        while (i < len && s[i] == (uint16_t)' ') {
            ++i;
        }
        uint32_t ws = i;
        int has_lower_j = 0;
        while (i < len && s[i] != (uint16_t)' ') {
            if (s[i] == (uint16_t)'j') {
                has_lower_j = 1;
            }
            ++i;
        }
        if (has_lower_j) {
            uint32_t k;
            for (k = ws; k < i; ++k) {
                if (s[k] >= (uint16_t)'a' && s[k] <= (uint16_t)'z') {
                    s[k] = (uint16_t)(s[k] - ('a' - 'A'));
                }
            }
        }
    }
}

/* Format slot menu row UTF-16LE: "<1..32>: <name_utf16>" */
static void format_slot_menu_utf16(ZfLutSlot *slot, uint32_t slot_1based, const uint16_t *name_u16)
{
    uint16_t tmp[32];
    uint32_t p = 0u;
    uint32_t name_start;
    uint32_t i = 0u;

    if (slot_1based >= 10u) {
        tmp[p++] = (uint16_t)('0' + (slot_1based / 10u));
        tmp[p++] = (uint16_t)('0' + (slot_1based % 10u));
    } else {
        tmp[p++] = (uint16_t)('0' + slot_1based);
    }
    tmp[p++] = (uint16_t)':';
    tmp[p++] = (uint16_t)' ';
    name_start = p;
    while (p < 31u && name_u16[i] != 0u) {
        tmp[p++] = name_u16[i++];
    }
    tmp[p] = 0u;
    sanitize_menu_utf16(tmp + name_start, p - name_start);
    for (i = 0u; i <= p; ++i) {
        slot->utf16[i] = tmp[i];
    }
    slot->utf16_bytes = p * 2u;
}

#define str_append zf_str_append
#define append_u64_dec zf_append_u64_dec

static void format_strength_strings(ZfPluginState *st)
{
    static const uint16_t k_zh_pfx[] = u"LUT \u5f3a\u5ea6: "; /* LUT 强度:  */
    static const uint16_t k_en_pfx[] = u"LUT Strength: ";
    const uint16_t *const pfx[2] = { k_zh_pfx, k_en_pfx };
    uint16_t *const dst[2] = { st->strength_utf16_zh, st->strength_utf16_en };
    char pct_buf[8];
    uint32_t pct = st->strength_pct;
    uint32_t n = 0u, k, i, j;
    if (pct > 100u) pct = 100u;
    n = append_u64_dec(pct_buf, 0u, sizeof(pct_buf), (uint64_t)pct);
    pct_buf[n++] = '%';
    pct_buf[n] = '\0';

    for (k = 0u; k < 2u; ++k) {
        for (i = 0u; pfx[k][i] != 0u && i < 16u; ++i) {
            dst[k][i] = pfx[k][i];
        }
        for (j = 0u; j < n && i + 1u < 24u; ++j) {
            dst[k][i++] = (uint16_t)(uint8_t)pct_buf[j];
        }
        dst[k][i] = 0u;
    }
}

static void format_labeled_utf16(uint16_t dst[24], const uint16_t *pfx, const char *val)
{
    uint32_t i = 0u, j = 0u;
    while (pfx[i] != 0u && i < 16u) {
        dst[i] = pfx[i];
        ++i;
    }
    while (val[j] != '\0' && i + 1u < 24u) {
        dst[i++] = (uint16_t)(uint8_t)val[j++];
    }
    dst[i] = 0u;
}

static void format_qstep_ascii(char out[12], int32_t q)
{
    uint32_t n = 0u, abs_q, cent, ip, rem, tenths, hundredths;
    if (q > 0) out[n++] = '+';
    else if (q < 0) out[n++] = '-';
    abs_q = (uint32_t)((q < 0) ? -q : q);
    cent = abs_q * 25u;
    ip = cent / 100u;
    rem = cent % 100u;
    tenths = rem / 10u;
    hundredths = rem % 10u;
    n = append_u64_dec(out, n, 12u, (uint64_t)ip);
    out[n++] = '.';
    out[n++] = (char)('0' + tenths);
    if (hundredths != 0u) out[n++] = (char)('0' + hundredths);
    out[n] = '\0';
}

static void format_tone_strings(ZfPluginState *st)
{
    static const uint16_t k_zh_cont[] = u"\u5bf9\u6bd4\u5ea6: "; /* 对比度: */
    static const uint16_t k_en_cont[] = u"Contrast: ";
    static const uint16_t k_zh_sat[]  = u"\u9971\u548c\u5ea6: "; /* 饱和度: */
    static const uint16_t k_en_sat[]  = u"Saturation: ";
    static const uint16_t k_zh_bri[]  = u"\u4eae\u5ea6: ";       /* 亮度: */
    static const uint16_t k_en_bri[]  = u"Brightness: ";
    static const uint16_t k_zh_gam[]  = u"\u4e2d\u7070: ";       /* 中灰: */
    static const uint16_t k_en_gam[]  = u"Midtone: ";
    static const uint16_t *const k_zh[4] = { k_zh_cont, k_zh_sat, k_zh_bri, k_zh_gam };
    static const uint16_t *const k_en[4] = { k_en_cont, k_en_sat, k_en_bri, k_en_gam };
    int32_t qs[3] = { st->pc_contrast_q, st->pc_sat_q, st->pc_bright_q };
    char val[12];
    uint32_t k, g;

    for (k = 0u; k < 3u; ++k) {
        format_qstep_ascii(val, qs[k]);
        format_labeled_utf16(st->tone_utf16_zh[k], k_zh[k], val);
        format_labeled_utf16(st->tone_utf16_en[k], k_en[k], val);
    }
    g = st->post_gamma_idx;
    if (g >= ZFLUT_POST_GAMMA_COUNT) g = ZFLUT_POST_GAMMA_DEFAULT;
    g = 75u + g * 5u;
    val[0] = (char)('0' + (g / 100u));
    val[1] = '.';
    val[2] = (char)('0' + ((g / 10u) % 10u));
    val[3] = (char)('0' + (g % 10u));
    val[4] = '\0';
    format_labeled_utf16(st->tone_utf16_zh[3], k_zh[3], val);
    format_labeled_utf16(st->tone_utf16_en[3], k_en[3], val);
}

static void rebuild_active_pc_recipe_locked(ZfPluginState *st)
{
    uint32_t preset = st->pc_base_preset;
    const uint8_t *base = (preset == ZFLUT_PC_BASE_STANDARD) ? k_zf_standard_recipe
                        : (preset == ZFLUT_PC_BASE_FLAT)     ? k_zf_flat_recipe
                                                             : k_zf_neutral_recipe;
    uint32_t next = (st->pc_recipe_active_idx ^ 1u) & 1u;
    uint8_t *dst = st->pc_recipe_buf[next];
    uint32_t i;
    for (i = 0u; i < ZF_PC_RECIPE_SIZE; ++i) {
        dst[i] = base[i];
    }
    zf_pc_recipe_set_param(dst, ZF_PC_PARAM_CONTRAST,   (int32_t)st->pc_contrast_q);
    zf_pc_recipe_set_param(dst, ZF_PC_PARAM_SATURATION, (int32_t)st->pc_sat_q);
    zf_pc_recipe_set_param(dst, ZF_PC_PARAM_BRIGHTNESS, (int32_t)st->pc_bright_q);
    for (i = 0u; i < 8u; ++i) {
        dst[ZF_PC_RECIPE_CURVE_OFF + i] = 0u;
    }
    dcache_civac_range(dst, ZF_PC_RECIPE_SIZE);
    __asm__ volatile("dmb ishst" ::: "memory");
    __atomic_store_n(&st->pc_recipe_active_idx, (uint8_t)next, __ATOMIC_RELEASE);
}

void zf_lut_ensure_defaults(void)
{
    ZfPluginState *st = zf_lut_state();
    ZfPluginSync *sy = zf_sync();
    if (__atomic_load_n(&sy->v5_inited, __ATOMIC_ACQUIRE) == 0u) {
        if (__atomic_exchange_n(&sy->v5_inited, 1u, __ATOMIC_ACQ_REL) == 0u) {
            uint32_t i;
            st->v5_inited = 1u;
            st->strength_pct = 100u;
            st->shortcut_mode = ZFLUT_SHORTCUT_FN_DIAL;
            st->pc_base_preset = ZFLUT_PC_BASE_NEUTRAL;
            st->pc_contrast_q = 0;
            st->pc_sat_q = 0;
            st->pc_bright_q = 0;
            st->post_gamma_idx = ZFLUT_POST_GAMMA_DEFAULT;
            st->pc_recipe_active_idx = 0u;
            for (i = 0u; i < ZF_PC_RECIPE_SIZE; ++i) {
                st->pc_recipe_buf[0][i] = k_zf_neutral_recipe[i];
            }
            dcache_civac_range(st->pc_recipe_buf[0], ZF_PC_RECIPE_SIZE);
            st->tuning.recipe_mode = 1u;
            format_strength_strings(st);
            format_tone_strings(st);
            zf_lut_tuning_format_all();
        }
    }
}

static inline int lv_mode_needs_mipu_grade(uint32_t lv_mode)
{
    return (lv_mode == ZFLUT_MODE_DUAL_HW ||
            lv_mode == ZFLUT_MODE_HW_LV_ONLY_3DLUT_STILL) ? 1 : 0;
}

/* Extract the raw display name (skipping leading "<n>: ") from slot->utf16 and compute visual width units
 * (ASCII = 1 unit, CJK/wide > 0x7f = 2 units) so the Photo Shooting Menu badge never overlaps '>'. */
static void update_summary_label(ZfPluginState *st)
{
    uint32_t slot = st->active_slot;
    uint32_t pct;
    if (slot == 0u || slot > st->slot_count || !st->slots[slot - 1u].valid) {
        st->summary_utf16_bytes = ascii_to_utf16(st->summary_utf16, 32u, "Off");
        return;
    }

    pct = st->strength_pct;
    if (pct > 100u) pct = 100u;

    char buf[16];
    uint32_t p = 0u;

    if (st->lv_mode != ZFLUT_MODE_DUAL_HW) {
        /* Mode 1 (3D-LV + True 3D):    "L3-3D"/"L3-503"
         * Mode 2 (Still 3D Only):      "L3-S3"/"L3-50S"
         * Mode 3 (HW-LV + True 3D):    "L3-H3"/"L3-50H" */
        buf[p++] = 'L';
        p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)slot);
        buf[p++] = '-';
        if (pct < 100u) {
            p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)pct);
            buf[p++] = (st->lv_mode == ZFLUT_MODE_HW_LV_3DLUT_STILL) ? '3'
                     : ((st->lv_mode == ZFLUT_MODE_HW_LV_ONLY_3DLUT_STILL) ? 'H' : 'S');
        } else if (st->lv_mode == ZFLUT_MODE_HW_LV_3DLUT_STILL) {
            buf[p++] = '3';
            buf[p++] = 'D';
        } else if (st->lv_mode == ZFLUT_MODE_HW_LV_ONLY_3DLUT_STILL) {
            buf[p++] = 'H';
            buf[p++] = '3';
        } else {
            buf[p++] = 'S';
            buf[p++] = '3';
        }
        buf[p] = '\0';
        st->summary_utf16_bytes = ascii_to_utf16(st->summary_utf16, 32u, buf);
        return;
    }

    if (pct < 100u) {
        /* Compact strength badge: "L9 50%" / "L9 0%" (<=6 chars, zero clip) */
        buf[p++] = 'L';
        p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)slot);
        buf[p++] = ' ';
        p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)pct);
        if (p < 6u) {
            buf[p++] = '%';
        }
        buf[p] = '\0';
        st->summary_utf16_bytes = ascii_to_utf16(st->summary_utf16, 32u, buf);
        return;
    }

    /* Check if raw name fits comfortably inside right-side cell (<= 6 visual width units) */
    {
        const uint16_t *u = st->slots[slot - 1u].utf16;
        uint32_t off = 0u;
        uint32_t units = 0u;
        uint32_t chars = 0u;
        while (u[off] != 0u && u[off] != (uint16_t)':') {
            off++;
        }
        if (u[off] == (uint16_t)':') {
            off++;
            if (u[off] == (uint16_t)' ') off++;
        } else {
            off = 0u;
        }
        while (u[off + chars] != 0u) {
            units += (u[off + chars] > 0x7fu) ? 2u : 1u;
            chars++;
        }
        if (chars > 0u && units <= 6u && chars < 31u) {
            uint32_t i;
            for (i = 0u; i < chars; ++i) {
                st->summary_utf16[i] = u[off + i];
            }
            st->summary_utf16[chars] = 0u;
            st->summary_utf16_bytes = chars * 2u;
            return;
        }
    }

    /* Compact badge for longer names: "LUT 1" .. "LUT 32" (<= 6 chars) */
    buf[p++] = 'L'; buf[p++] = 'U'; buf[p++] = 'T'; buf[p++] = ' ';
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)slot);
    buf[p] = '\0';
    st->summary_utf16_bytes = ascii_to_utf16(st->summary_utf16, 32u, buf);
}

void zf_lut_refresh_summary(void)
{
    update_summary_label(zf_lut_state());
}

static uint8_t *buffer_from_alloc_obj(void *obj)
{
    uint8_t **slot;
    uintptr_t u = (uintptr_t)obj;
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

static void *alloc_zf_buf(uint32_t bytes, uint8_t **out_ptr, uint32_t *out_type)
{
    static const uint32_t k_types[2] = { 0x6fu, 0x68u };
    uint32_t i;
    for (i = 0u; i < 2u; ++i) {
        void *obj = ZF_BUF_ALLOC(0u, k_types[i], bytes);
        uint8_t *buf = buffer_from_alloc_obj(obj);
        if (obj && buf) {
            *out_ptr = buf;
            if (out_type) *out_type = k_types[i];
            return obj;
        }
        if (obj) {
            ZF_BUF_FREE(obj);
        }
    }
    *out_ptr = (uint8_t *)0;
    return (void *)0;
}

/* Bounce-buffered exact read through 64B-aligned low-DRAM stack buffer so
 * primary SDHCI (A:\) NoC group12 DMA works into any target DRAM region.
 * Never mixes a partial-sector CPU memcpy and a full-sector ADMA2 transfer
 * inside the same ZF_FILE_READ call (prevents 64B cache-line clobbering!). */
static int read_exact_at(int fd, uint8_t *dst, uint32_t total, uint32_t file_pos)
{
    __attribute__((aligned(64))) uint8_t bounce[ZFLUT_BOUNCE_BYTES];
    uint32_t done = 0;
    while (done < total) {
        uint32_t want = total - done;
        uint32_t sec_off = (file_pos + done) & 511u;
        uint32_t got = 0;
        uint32_t i;
        if (sec_off != 0u) {
            uint32_t to_sec_end = 512u - sec_off;
            if (want > to_sec_end) {
                want = to_sec_end;
            }
        } else if (want >= 512u) {
            want = (want >= ZFLUT_BOUNCE_BYTES) ? ZFLUT_BOUNCE_BYTES : (want & ~511u);
        }
        if (zf_file_read_dma(fd, bounce, want, &got) < 0 || got == 0u) {
            return -1;
        }
        if (got > want || done + got > total) {
            return -2;
        }
        for (i = 0; i < got; ++i) {
            dst[done + i] = bounce[i];
        }
        done += got;
    }
    return (int)done;
}

static int is_z8c_magic(const uint8_t *p)
{
    unsigned i;
    for (i = 0; i < 8u; ++i) {
        if (p[i] != k_file_magic[i]) {
            return 0;
        }
    }
    return 1;
}

static int check_z8c_header(const ZfLutFileHeader *hdr)
{
    if (!is_z8c_magic(hdr->magic)) {
        return 0;
    }
    if (hdr->version != 1u || hdr->cube_bytes != (uint32_t)sizeof(Z8Cube)) {
        return 0;
    }
    return 1;
}

/* Check UTF-16LE filename extension: returns 1=.cube/.cub, 2=.z8c, 0=other.
 * Also sets *out_stem_len to length before the extension dot. */
static int check_lut_ext_u16(const uint16_t *name, uint32_t *out_stem_len)
{
    static const struct { const char *ext; uint8_t len, kind; } k_exts[3] = {
        { "CUBE", 4u, 1u },
        { "CUB",  3u, 1u },
        { "Z8C",  3u, 2u },
    };
    uint32_t len = utf16_len(name);
    uint32_t dot = len;
    uint32_t i, k;
    for (i = len; i > 0u; --i) {
        if (name[i - 1u] == (uint16_t)'.') {
            dot = i - 1u;
            break;
        }
    }
    if (dot == 0u || dot >= len) {
        return 0;
    }
    {
        uint32_t elen = len - dot - 1u;
        const uint16_t *e = name + dot + 1u;
        for (k = 0u; k < 3u; ++k) {
            if (elen == k_exts[k].len) {
                for (i = 0u; i < elen; ++i) {
                    if (ascii_upper(e[i]) != (uint32_t)(uint8_t)k_exts[k].ext[i]) {
                        break;
                    }
                }
                if (i == elen) {
                    *out_stem_len = dot;
                    return (int)k_exts[k].kind;
                }
            }
        }
    }
    return 0;
}

static int check_lut_ext_ascii(const char *name, uint32_t *out_stem_len)
{
    uint16_t tmp[32];
    (void)ascii_to_utf16(tmp, 32u, name);
    return check_lut_ext_u16(tmp, out_stem_len);
}

/* True if stem is a generic legacy placeholder like "LUT1".."LUT6" or "ZFLUT" */
static int is_generic_stem_u16(const uint16_t *stem, uint32_t len)
{
    if (len == 4u &&
        ascii_upper(stem[0]) == 'L' && ascii_upper(stem[1]) == 'U' &&
        ascii_upper(stem[2]) == 'T' && stem[3] >= '1' && stem[3] <= '9') {
        return 1;
    }
    if (len == 5u &&
        ascii_upper(stem[0]) == 'Z' && ascii_upper(stem[1]) == 'F' &&
        ascii_upper(stem[2]) == 'L' && ascii_upper(stem[3]) == 'U' &&
        ascii_upper(stem[4]) == 'T') {
        return 1;
    }
    if (len >= 6u && stem[len - 2u] == (uint16_t)'~' &&
        stem[len - 1u] >= '1' && stem[len - 1u] <= '9') {
        /* 8.3 tilde-mangled fallback name (e.g. LUT1~1) */
        return 1;
    }
    return 0;
}

/* Extract TITLE (UTF-8) and LUT_3D_SIZE from first <=256 bytes of a .cube file.
 * Returns 1 if header looks like a valid text .cube file, 0 for binary/corrupt/AppleDouble files. */
static int parse_cube_header(const uint8_t *buf, uint32_t len,
                             char *out_title, uint32_t cap, uint8_t *out_grid)
{
    uint32_t pos = 0;
    uint32_t k;
    int saw_cube_keyword = 0;
    out_title[0] = '\0';
    *out_grid = 0u;

    if (len < 32u) {
        return 0;
    }
    /* Reject binary files (e.g. macOS AppleDouble ._* starting with 0x00 0x05 0x16 0x07) */
    for (k = 0u; k < len; ++k) {
        uint8_t c = buf[k];
        if (c == 0x00u || (c < 0x09u) || (c >= 0x0eu && c < 0x20u)) {
            return 0;
        }
    }

    if (len >= 3u && buf[0] == 0xEFu && buf[1] == 0xBBu && buf[2] == 0xBFu) {
        pos = 3u;
    }
    while (pos < len) {
        char line[96];
        uint32_t n = 0;
        while (pos < len && buf[pos] != '\n') {
            uint8_t c = buf[pos++];
            if (c != '\r' && n + 1u < sizeof(line)) {
                line[n++] = (char)c;
            }
        }
        if (pos < len && buf[pos] == '\n') pos++;
        line[n] = '\0';

        if (str_eq_prefix(line, "TITLE")) {
            const char *p = line + 5;
            saw_cube_keyword = 1;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '"') {
                uint32_t m = 0;
                p++;
                while (*p && *p != '"' && m + 1u < cap) {
                    out_title[m++] = *p++;
                }
                out_title[m] = '\0';
            }
        } else if (str_eq_prefix(line, "LUT_3D_SIZE")) {
            const char *p = line + 11;
            unsigned g = 0;
            saw_cube_keyword = 1;
            while (*p == ' ' || *p == '\t') p++;
            while (*p >= '0' && *p <= '9') {
                g = g * 10u + (unsigned)(*p++ - '0');
            }
            if (g >= 2u && g <= ZFLUT_CUBE_SRC_GRID_MAX) {
                *out_grid = (uint8_t)g;
            }
        } else if (str_eq_prefix(line, "DOMAIN_") || line[0] == '#') {
            saw_cube_keyword = 1;
        }
    }
    /* Ignore boilerplate Resolve/generic TITLE strings */
    if (str_eq_prefix(out_title, "Generated by")) {
        out_title[0] = '\0';
    }
    return saw_cube_keyword;
}

/* Phase A callback for ZF_DIR_ENUM (0x402e4120): pure in-memory capture, NO nested VFS calls! */
static int zf_lut_dir_cb(const void *raw)
{
    ZfPluginState *st = zf_lut_state();
    const ZfDirEntry *ent = (const ZfDirEntry *)raw;
    uint32_t stem_len = 0u;
    int ext_kind = 0;
    int has_lfn = 0;
    char full_path[48];
    uint32_t plen, slen, i;
    ZfLutSlot *slot;

    if (!ent) {
        return 0;
    }
    st->dir_entries_seen = st->dir_entries_seen + 1u;

    if (st->scan_raw_count >= ZFLUT_MAX_SCAN_CANDIDATES) {
        return 0;
    }
    /* Skip directories (0x10) and volume labels (0x08) */
    if (ent->attr & (0x10u | 0x08u)) {
        return 0;
    }
    /* P3-1 fix: inspect exFAT LFN entries with empty short_name before rejecting */
    if (ent->short_name[0] == '\0' && ent->lfn[0] != 0u) {
        uint32_t tmp_stem = 0u;
        if (check_lut_ext_u16(ent->lfn, &tmp_stem) != 0) {
            uint32_t li, all_ascii = 1u;
            for (li = 0u; ent->lfn[li] != 0u; ++li) {
                if (ent->lfn[li] < 0x20u || ent->lfn[li] >= 0x7fu) {
                    all_ascii = 0u;
                    break;
                }
            }
            if (!all_ascii) {
                st->exfat_nonascii_skipped = st->exfat_nonascii_skipped + 1u;
                return 0;
            }
        } else {
            return 0;
        }
    } else if (ent->short_name[0] == '\0' || ent->short_name[0] == '.') {
        return 0;
    }
    if (ent->lfn[0] == (uint16_t)'.' && ent->lfn[1] == (uint16_t)'_') {
        return 0;
    }
    /* Reject empty/tiny (<64 B) or oversized (>16 MiB) files immediately */
    if (ent->size_hi != 0u || ent->size_lo < 64u || ent->size_lo > 16u * 1024u * 1024u) {
        return 0;
    }

    if (ent->lfn[0] != 0u) {
        ext_kind = check_lut_ext_u16(ent->lfn, &stem_len);
        has_lfn = 1;
    }
    if (ext_kind == 0) {
        ext_kind = check_lut_ext_ascii(ent->short_name, &stem_len);
        has_lfn = 0;
    }
    if (ext_kind == 0) {
        return 0;
    }

    /* Build openable path: on exFAT (has_lfn), prefer full ASCII LFN if pure ASCII & fits;
     * otherwise use "<prefix><short_name>" (FAT32 8.3 short alias). */
    plen = 0u;
    while (st->scan_dir_prefix[plen] && plen + 1u < sizeof(full_path)) {
        full_path[plen] = st->scan_dir_prefix[plen];
        plen++;
    }
    {
        int used_ascii_lfn = 0;
        if (has_lfn) {
            uint32_t llen = utf16_len(ent->lfn);
            int all_ascii = (llen > 0u && plen + llen < sizeof(full_path));
            for (i = 0u; all_ascii && i < llen; ++i) {
                if (ent->lfn[i] < 0x20u || ent->lfn[i] >= 0x7fu) {
                    all_ascii = 0;
                }
            }
            if (all_ascii) {
                for (i = 0u; i < llen; ++i) {
                    full_path[plen++] = (char)ent->lfn[i];
                }
                full_path[plen] = '\0';
                used_ascii_lfn = 1;
            }
        }
        if (!used_ascii_lfn) {
            if (ent->short_name[0] == '\0') {
                /* exFAT non-ASCII filename without an 8.3 short alias: skip cleanly instead of
                 * queuing a bare directory path! */
                st->exfat_nonascii_skipped = st->exfat_nonascii_skipped + 1u;
                return 0;
            }
            slen = 0u;
            while (ent->short_name[slen] && plen + 1u < sizeof(full_path)) {
                full_path[plen++] = ent->short_name[slen++];
            }
            full_path[plen] = '\0';
            if (ent->short_name[slen] != '\0') {
                return 0; /* Path truncated */
            }
        }
    }

    /* Deduplicate against already queued raw candidates */
    for (i = 0u; i < st->scan_raw_count; ++i) {
        if (str_eq_ci(st->scan_cands[i].path, full_path)) {
            return 0;
        }
    }

    /* Stage raw candidate into scan_cands[scan_raw_count]; Phase B will open, filter out
     * binary/AppleDouble junk, and keep up to ZFLUT_MAX_SLOTS (32) valid LUTs.
     * Temporarily stash has_lfn inside slot->grid (overwritten in Phase B). */
    {
        uint32_t cand_idx = st->scan_raw_count++;
        st->cand_size[cand_idx] = ent->size_lo;
        st->cand_mtime_mdate[cand_idx] = ((uint32_t)ent->mdate << 16) | (uint32_t)ent->mtime;
        slot = &st->scan_cands[cand_idx];
    }
    slot->valid = 1u;
    slot->is_cube_text = (ext_kind == 1) ? 1u : 0u;
    slot->grid = (uint8_t)has_lfn;
    slot->drive = st->scan_drive;
    copy_str(slot->path, sizeof(slot->path), full_path);

    /* Temporarily store raw UTF-16LE display stem in slot->utf16 (without "<n>: " prefix yet) */
    {
        uint32_t ncpy = (stem_len > 26u) ? 26u : stem_len;
        if (has_lfn) {
            for (i = 0u; i < ncpy; ++i) {
                slot->utf16[i] = ent->lfn[i];
            }
            slot->utf16[ncpy] = 0u;
            /* Also keep ASCII-safe diagnostic label */
            for (i = 0u; i < ncpy && i + 1u < sizeof(slot->label); ++i) {
                uint16_t ch = ent->lfn[i];
                slot->label[i] = (ch >= 0x20u && ch < 0x7fu) ? (char)ch : '_';
            }
            slot->label[i] = '\0';
        } else {
            for (i = 0u; i < ncpy; ++i) {
                slot->utf16[i] = (uint16_t)(uint8_t)ent->short_name[i];
            }
            slot->utf16[ncpy] = 0u;
            for (i = 0u; i < ncpy && i + 1u < sizeof(slot->label); ++i) {
                slot->label[i] = ent->short_name[i];
            }
            slot->label[i] = '\0';
        }
        slot->utf16_bytes = ncpy * 2u;
    }
    return 0;
}

static int enum_one_dir(ZfPluginState *st, char drive, const char *enum_path, const char *open_prefix)
{
    st->scan_drive = (uint8_t)drive;
    copy_str(st->scan_dir_prefix, sizeof(st->scan_dir_prefix), open_prefix);
    return ZF_DIR_ENUM(enum_path, 0x27u, zf_lut_dir_cb);
}

/* Case-insensitive UTF-16 comparison for deterministic alphabetical slot sorting */
static int cmp_u16_ci(const uint16_t *a, const uint16_t *b)
{
    while (*a && *b) {
        uint32_t ca = ascii_upper(*a);
        uint32_t cb = ascii_upper(*b);
        if (ca != cb) {
            return (ca < cb) ? -1 : 1;
        }
        ++a;
        ++b;
    }
    if (*a == *b) return 0;
    return (*a < *b) ? -1 : 1;
}

/* Release can be preempted by UI. Never spin in a menu callback.
 * Busy actions leave the setting unchanged; saves remain pending. */
static int __attribute__((noinline,noclone)) try_lock_loader(ZfPluginState *st)
{
    (void)st;
    return (__atomic_exchange_n(&zf_sync()->loader_lock, 1u, __ATOMIC_ACQUIRE) == 0u) ? 1 : 0;
}

static void unlock_loader(ZfPluginState *st)
{
    (void)st;
    __atomic_store_n(&zf_sync()->loader_lock, 0u, __ATOMIC_RELEASE);
}

static void copy_slot(ZfLutSlot *dst, const ZfLutSlot *src)
{
    uint8_t *d = (uint8_t *)(void *)dst;
    const uint8_t *s = (const uint8_t *)(const void *)src;
    uint32_t i;
    for (i = 0u; i < (uint32_t)sizeof(ZfLutSlot); ++i) {
        d[i] = s[i];
    }
}

/* Isolated noinline helper so head[512] stays in low-DRAM stack for SDHCI ADMA2
 * without inflating scan_cards_locked's stack frame. */
static int ZF_COLD probe_lut_candidate_header(ZfPluginState *st,
                                                                const ZfLutSlot *cand,
                                                                uint32_t cand_size,
                                                                uint32_t cand_mtime_mdate,
                                                                ZfLutSlot *out_slot,
                                                                uint32_t *out_fp)
{
    __attribute__((aligned(64))) uint8_t head[512];
    uint32_t got = 0u, j, fp = 0u;
    int fd;
    uint16_t final_name[32];
    uint32_t stem_chars;
    int from_lfn;
    int use_title;

    copy_slot(out_slot, cand);
    from_lfn = (out_slot->grid != 0u);
    out_slot->grid = 0u;
    fd = zf_open_ro(out_slot->path);
    stem_chars = utf16_len(out_slot->utf16);
    /* On FAT32 (no LFN), prefer meaningful UTF-8 TITLE over 8.3 short alias;
     * on exFAT (true LFN), keep LFN unless filename is generic (LUT1..LUT6/ZFLUT). */
    use_title = (!from_lfn) || is_generic_stem_u16(out_slot->utf16, stem_chars);

    if (out_slot->drive == 'A') {
        if (st->open_a_fd < 0) st->open_a_fd = fd;
    } else {
        if (st->open_b_fd < 0) st->open_b_fd = fd;
    }
    if (fd < 0) {
        return 0;
    }
    if (zf_file_read_dma(fd, head, (uint32_t)sizeof(head), &got) < 0 || got < 16u) {
        zf_close(fd);
        return 0;
    }
    zf_close(fd);

    for (j = 0u; j <= stem_chars && j < 31u; ++j) {
        final_name[j] = out_slot->utf16[j];
    }
    final_name[31] = 0u;

    if (got >= sizeof(ZfLutFileHeader) && is_z8c_magic(head)) {
        const ZfLutFileHeader *hdr = (const ZfLutFileHeader *)head;
        if (!check_z8c_header(hdr)) {
            return 0;
        }
        fp = hdr->crc32 ^ 0x5A384331u;
        out_slot->is_cube_text = 0u;
        if (got >= 68u) {
            uint32_t g = *(const uint32_t *)(head + 64u);
            out_slot->grid = (g >= 2u && g <= Z8_GRID_MAX) ? (uint8_t)g : 0u;
        } else {
            out_slot->grid = 0u;
        }
        if (use_title && hdr->name[0] >= 0x20u && hdr->name[0] != 0x7fu) {
            copy_str(out_slot->label, sizeof(out_slot->label), (const char *)hdr->name);
            (void)utf8_to_utf16_chars(final_name, 28u, (const char *)hdr->name);
        }
    } else {
        char title[48];
        uint32_t meta[3];
        if (!out_slot->is_cube_text) {
            return 0; /* .z8c file without valid ZFLUT8C1 header */
        }
        if (!parse_cube_header(head, got, title, sizeof(title), &out_slot->grid)) {
            return 0; /* Reject binary/corrupt/macOS AppleDouble ._* files */
        }
        meta[0] = cand_size;
        meta[1] = cand_mtime_mdate;
        meta[2] = crc32_ieee(head, got);
        fp = crc32_ieee((const uint8_t *)meta, (uint32_t)sizeof(meta));
        if (use_title && title[0] != '\0') {
            copy_str(out_slot->label, sizeof(out_slot->label), title);
            (void)utf8_to_utf16_chars(final_name, 28u, title);
        }
    }

    if (fp == 0u) fp = 1u;
    if (out_fp) *out_fp = fp;

    /* Keep clean stem in out_slot->utf16 for sorting before prefixing "<idx>: " */
    for (j = 0u; j < 32u; ++j) {
        out_slot->utf16[j] = final_name[j];
    }
    out_slot->valid = 1u;
    return 1;
}

static void mark_cfg_dirty_debounced(ZfPluginState *st);
static int32_t ZF_COLD select_slot_locked(ZfPluginState *st, uint32_t slot_1based);

/* Scan A:\LUT, B:\LUT, A:\, B:\ via ZF_DIR_ENUM (up to 32 LUTs), validate headers,
 * build UTF-16LE labels, and rebuild dynamic picker menu rows (zero empty rows). */
static uint32_t scan_cards_locked(ZfPluginState *st)
{
    char prev_active_path[48];
    uint32_t prev_active_slot = st->active_slot;
    uint32_t prev_active_fp = 0u;
    char drives[2];
    uint32_t raw_n, valid_n = 0u, i, j;

    prev_active_path[0] = '\0';
    if (prev_active_slot > 0u && prev_active_slot <= st->slot_count &&
        st->slots[prev_active_slot - 1u].valid) {
        copy_str(prev_active_path, sizeof(prev_active_path), st->slots[prev_active_slot - 1u].path);
        prev_active_fp = st->slot_content_fp[prev_active_slot - 1u];
    }

    if (st->flags & ZFLUT_FLAG_TRY_B_FIRST) {
        drives[0] = 'B';
        drives[1] = 'A';
    } else {
        drives[0] = 'A';
        drives[1] = 'B';
    }

    st->open_a_fd = -999;
    st->open_b_fd = -999;
    st->dir_rc_a_lut = -999;
    st->dir_rc_a_root = -999;
    st->dir_rc_b_lut = -999;
    st->dir_entries_seen = 0u;
    st->scan_raw_count = 0u;

    for (i = 0u; i < ZFLUT_MAX_SLOTS; ++i) {
        st->slots[i].valid = 0u;
    }

    /* Phase A: Pure in-memory directory enumeration (no nested VFS calls!) */
    for (i = 0u; i < 2u; ++i) {
        char d = drives[i];
        char dir_lut[8]  = { d, ':', '\\', 'L', 'U', 'T', '\0', '\0' };
        char pfx_lut[8]  = { d, ':', '\\', 'L', 'U', 'T', '\\', '\0' };
        int rc = enum_one_dir(st, d, dir_lut, pfx_lut);
        if (d == 'A') st->dir_rc_a_lut = rc;
        else          st->dir_rc_b_lut = rc;
    }
    for (i = 0u; i < 2u; ++i) {
        char d = drives[i];
        char dir_root[4] = { d, ':', '\\', '\0' };
        int rc = enum_one_dir(st, d, dir_root, dir_root);
        if (rc != 0 && (uint32_t)rc != 0x80000030u) {
            /* Fallback: try "A:" without trailing slash if "A:\\" rejected */
            char dir_bare[3] = { d, ':', '\0' };
            rc = enum_one_dir(st, d, dir_bare, dir_root);
        }
        if (d == 'A') st->dir_rc_a_root = rc;
    }

    /* Phase B: Open each discovered file sequentially (outside ZF_DIR_ENUM!), validate header,
     * filter out macOS AppleDouble/corrupt files, and keep up to ZFLUT_MAX_SLOTS (32) valid LUTs. */
    raw_n = st->scan_raw_count;
    for (i = 0u; i < raw_n && valid_n < ZFLUT_MAX_SLOTS; ++i) {
        if (probe_lut_candidate_header(st, &st->scan_cands[i],
                                       st->cand_size[i], st->cand_mtime_mdate[i],
                                       &st->slots[valid_n], &st->slot_content_fp[valid_n])) {
            valid_n++;
        }
    }

    /* Deterministic sort by display name (case-insensitive ASCII, codepoint order for Unicode) */
    for (i = 1u; i < valid_n; ++i) {
        ZfLutSlot key;
        uint32_t key_fp = st->slot_content_fp[i];
        copy_slot(&key, &st->slots[i]);
        j = i;
        while (j > 0u && cmp_u16_ci(key.utf16, st->slots[j - 1u].utf16) < 0) {
            copy_slot(&st->slots[j], &st->slots[j - 1u]);
            st->slot_content_fp[j] = st->slot_content_fp[j - 1u];
            --j;
        }
        copy_slot(&st->slots[j], &key);
        st->slot_content_fp[j] = key_fp;
    }

    /* Format final "<1..32>: <name>" UTF-16LE menu strings */
    for (i = 0u; i < valid_n; ++i) {
        uint16_t raw_name[32];
        for (j = 0u; j < 32u; ++j) {
            raw_name[j] = st->slots[i].utf16[j];
        }
        format_slot_menu_utf16(&st->slots[i], i + 1u, raw_name);
    }

    for (i = valid_n; i < ZFLUT_MAX_SLOTS; ++i) {
        st->slots[i].valid = 0u;
        st->slot_content_fp[i] = 0u;
    }
    st->slot_count = valid_n;

    st->scan_gen = st->scan_gen + 1u;

    zf_lut_rebuild_picker_rows();
    __atomic_store_n(&st->scan_attempted, 1u, __ATOMIC_RELEASE);

    /* Preserve active slot index if the previously active LUT path is still present after rescan;
     * cleanly deactivate/free if deleted, and reload if file contents changed. */
    if (prev_active_path[0] != '\0' && prev_active_slot != 0u) {
        uint32_t matched_slot = 0u;
        for (i = 0u; i < valid_n; ++i) {
            if (str_eq_ci(st->slots[i].path, prev_active_path)) {
                matched_slot = i + 1u;
                break;
            }
        }
        if (matched_slot == 0u) {
            (void)select_slot_locked(st, 0u);
            mark_cfg_dirty_debounced(st);
        } else if (st->slot_content_fp[matched_slot - 1u] != prev_active_fp) {
            st->active_slot = matched_slot;
            st->cube_buf_slot = (st->cube_buf_slot == prev_active_slot) ? matched_slot : 0u;
            (void)select_slot_locked(st, matched_slot);
        } else {
            st->active_slot = matched_slot;
            st->cube_buf_slot = (st->cube_buf_slot == prev_active_slot) ? matched_slot : 0u;
        }
    } else if (st->cube_buf_slot != 0u) {
        st->cube_buf_slot = 0u;
    }

    update_summary_label(st);
    return valid_n;
}

uint32_t zf_lut_scan_cards(void)
{
    ZfPluginState *st = zf_lut_state();
    uint32_t n;
    if (!try_lock_loader(st)) return st->slot_count;
    n = scan_cards_locked(st);
    unlock_loader(st);
    return n;
}

static int feed_cube_decim_line(Z8Cube *cube, char *line, uint32_t *src_grid,
                                uint32_t *raw_idx, uint32_t *raw_total,
                                uint32_t *cur_r, uint32_t *cur_g, uint32_t *cur_b,
                                uint8_t keep[ZFLUT_CUBE_SRC_GRID_MAX + 1u])
{
    char *p = line;
    while (*p == ' ' || *p == '\t' || *p == '\r') {
        ++p;
    }
    if (*p == '\0') {
        return 1;
    }
    if (*p == '#') {
        if (*raw_idx == 0u && str_eq_prefix(p, "#LUMIXPHOTOSTYLE")) {
            return z8_cube_line(cube, line);
        }
        return 1;
    }
    if (*raw_idx == 0u && *src_grid == 0u && str_eq_prefix(p, "LUT_3D_SIZE") &&
        (p[11] == ' ' || p[11] == '\t')) {
        const char *q = p + 11;
        uint32_t g = 0u;
        while (*q == ' ' || *q == '\t') ++q;
        if (*q < '0' || *q > '9') return 0;
        while (*q >= '0' && *q <= '9') {
            g = g * 10u + (uint32_t)(*q++ - '0');
            if (g > ZFLUT_CUBE_SRC_GRID_MAX) return 0;
        }
        while (*q == ' ' || *q == '\t' || *q == '\r') ++q;
        if (*q != '\0' && *q != '#') return 0;
        if (g < 2u) return 0;

        *src_grid = g;
        *raw_total = g * g * g;
        if (g <= Z8_GRID_MAX) {
            return z8_cube_line(cube, line);
        }
        for (uint32_t i = 0u; i <= ZFLUT_CUBE_SRC_GRID_MAX; ++i) {
            keep[i] = 0xffu;
        }
        for (uint32_t d = 0u; d < Z8_GRID_MAX; ++d) {
            uint32_t idx = (d * (g - 1u) + 16u) / 32u;
            keep[idx] = (uint8_t)d;
        }
        {
            char syn[] = "LUT_3D_SIZE 33";
            return z8_cube_line(cube, syn);
        }
    }
    if (*src_grid > Z8_GRID_MAX &&
        ((*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.')) {
        int want;
        if (*raw_idx >= *raw_total) {
            return 0;
        }
        want = (keep[*cur_r] != 0xffu && keep[*cur_g] != 0xffu && keep[*cur_b] != 0xffu);
        (*raw_idx)++;
        if (++(*cur_r) == *src_grid) {
            *cur_r = 0u;
            if (++(*cur_g) == *src_grid) {
                *cur_g = 0u;
                (*cur_b)++;
            }
        }
        if (want) {
            return z8_cube_line(cube, line);
        }
        return 1;
    }
    return z8_cube_line(cube, line);
}

/* Stream-parse a raw Adobe .cube text file through one-sector low-DRAM stack bounce buffer.
 * Supports 17^3..33^3 natively and streaming decimation for 34^3..65^3 (incl. 64^3/65^3 -> 33^3).
 * Kept noinline so its stack frame never inflates select_slot_locked or overlaps MIPU fitting. */
static int __attribute__((noinline)) load_cube_text_stream(int fd, Z8Cube *cube, uint32_t *out_bytes,
                                                         uint32_t *out_lines, int *out_decimated)
{
    __attribute__((aligned(64))) uint8_t bounce[ZFLUT_BOUNCE_BYTES];
    uint8_t keep[ZFLUT_CUBE_SRC_GRID_MAX + 1u];
    char line[128];
    uint32_t line_len = 0;
    uint32_t total_bytes = 0;
    uint32_t total_lines = 0;
    uint32_t src_grid = 0u, raw_idx = 0u, raw_total = 0u;
    uint32_t cur_r = 0u, cur_g = 0u, cur_b = 0u;
    int first_byte = 1;
    uint8_t bom_skip = 0;

    if (out_decimated) *out_decimated = 0;
    z8_cube_init(cube);
    for (;;) {
        uint32_t got = 0;
        uint32_t i;
        if (zf_file_read_dma(fd, bounce, ZFLUT_BOUNCE_BYTES, &got) < 0) {
            return -21;
        }
        if (got == 0u) {
            break;
        }
        total_bytes += got;
        if (total_bytes > 16u * 1024u * 1024u) {
            return -22;
        }
        for (i = 0; i < got; ++i) {
            uint8_t ch = bounce[i];
            if (first_byte) {
                first_byte = 0;
                if (ch == 0xEFu) {
                    bom_skip = 2u;
                    continue;
                }
            } else if (bom_skip > 0u) {
                bom_skip--;
                continue;
            }
            if (ch == '\n') {
                line[line_len] = '\0';
                total_lines++;
                if (!feed_cube_decim_line(cube, line, &src_grid, &raw_idx, &raw_total,
                                          &cur_r, &cur_g, &cur_b, keep)) {
                    *out_bytes = total_bytes;
                    *out_lines = total_lines;
                    return -23;
                }
                line_len = 0;
            } else if (ch != '\r') {
                if (line_len + 1u >= sizeof(line)) {
                    if (line[0] == '#' || str_eq_prefix(line, "TITLE")) {
                        continue;
                    }
                    return -24;
                }
                line[line_len++] = (char)ch;
            }
        }
    }
    if (line_len > 0u) {
        line[line_len] = '\0';
        total_lines++;
        if (!feed_cube_decim_line(cube, line, &src_grid, &raw_idx, &raw_total,
                                  &cur_r, &cur_g, &cur_b, keep)) {
            *out_bytes = total_bytes;
            *out_lines = total_lines;
            return -23;
        }
    }
    *out_bytes = total_bytes;
    *out_lines = total_lines;
    if (src_grid > Z8_GRID_MAX && raw_idx != raw_total) {
        return -25;
    }
    if (!z8_cube_finish(cube)) {
        return -25;
    }
    if (out_decimated && src_grid > Z8_GRID_MAX) {
        *out_decimated = 1;
    }
    return 0;
}

static void clear_lv3d_lut_locked(void)
{
    ZfPluginSync *sy = zf_sync();
    if (__atomic_load_n(&sy->lv3d_active, __ATOMIC_ACQUIRE) != 0u ||
        __atomic_load_n(&sy->lv3d_ready,  __ATOMIC_ACQUIRE) != 0u) {
        __atomic_store_n(&sy->lv3d_active, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&sy->lv3d_ready,  0u, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ishst" ::: "memory");
    }
    zf_photo_fx_invalidate_lv_pair();
}

/* V8.6.1: Pure-integer 8.8 fractional RGB -> 16-bit tetrahedral -> direct BT.601 YCbCr baker.
 * Eliminates double 8-bit RGB truncation at bake time with zero runtime memory/speed cost! */
static uint32_t sample_cube_ycc_exact88(
    const Z8Cube *cube, uint32_t y8, uint32_t cb8, uint32_t cr8,
    uint32_t strength_pct, uint32_t post_gamma_idx)
{
    int32_t b_c = (int32_t)cb8 - 128;
    int32_t r_c = (int32_t)cr8 - 128;
    int32_t base_q8 = (int32_t)y8 << 8;
    int32_t ch_q8[3];
    uint32_t n = cube->grid, n_m1 = n - 1u, s1 = n, s2 = n * n;
    uint32_t lo[3], f[3], c, base;
    uint32_t fa, fd, fe, sa, sd, se, w0, w1, w2, w3;
    const uint16_t *v0, *v1, *v2, *v3;
    int64_t ro16, go16, bo16, in_rgb16[3], y_num, cb_num, cr_num;
    int32_t gy, gcb, gcr;
    const int64_t denom = 16842752ll; /* 65536 * 257 */
    const int64_t half  = 8421376ll;

    if (strength_pct == 0u || n < 2u || n > Z8_GRID_MAX) {
        return y8 | (cb8 << 8) | (cr8 << 16);
    }

    ch_q8[0] = base_q8 + ((91881 * r_c + 128) >> 8);
    ch_q8[1] = base_q8 + ((-22554 * b_c - 46802 * r_c + 128) >> 8);
    ch_q8[2] = base_q8 + ((116130 * b_c + 128) >> 8);

    for (c = 0u; c < 3u; ++c) {
        int32_t cv = ch_q8[c];
        int64_t off, span, top, pos;
        if (cv < 0) cv = 0;
        if (cv > 65280) cv = 65280;
        in_rgb16[c] = ((int64_t)cv * 257ll + 128ll) >> 8;
        off  = (int64_t)cv * 1000000ll - (int64_t)cube->low[c] * 65280ll;
        span = ((int64_t)cube->high[c] - (int64_t)cube->low[c]) * 65280ll;
        top  = (int64_t)n_m1 << 8;
        if (span <= 0ll || off <= 0ll) {
            pos = 0ll;
        } else if (off >= span) {
            pos = top;
        } else {
            pos = (off * top + (span >> 1)) / span;
        }
        lo[c] = (uint32_t)(pos >> 8);
        f[c]  = (uint32_t)(pos & 255ll);
        if (lo[c] >= n_m1) { lo[c] = n_m1 - 1u; f[c] = 256u; }
    }

    base = lo[0] + lo[1] * s1 + lo[2] * s2;
    fa = f[0]; sa = 1u;
    fd = f[1]; sd = s1;
    fe = f[2]; se = s2;
    if (fa < fd) { uint32_t tf = fa, ts = sa; fa = fd; sa = sd; fd = tf; sd = ts; }
    if (fd < fe) { uint32_t tf = fd, ts = sd; fd = fe; sd = se; fe = tf; se = ts; }
    if (fa < fd) { uint32_t tf = fa, ts = sa; fa = fd; sa = sd; fd = tf; sd = ts; }

    w0 = 256u - fa;
    w1 = fa - fd;
    w2 = fd - fe;
    w3 = fe;
    v0 = cube->rgb[base];
    v1 = v0 + sa * 3u;
    v2 = v1 + sd * 3u;
    v3 = v2 + se * 3u;

    ro16 = (int64_t)((w0 * v0[0] + w1 * v1[0] + w2 * v2[0] + w3 * v3[0] + 128u) >> 8);
    go16 = (int64_t)((w0 * v0[1] + w1 * v1[1] + w2 * v2[1] + w3 * v3[1] + 128u) >> 8);
    bo16 = (int64_t)((w0 * v0[2] + w1 * v1[2] + w2 * v2[2] + w3 * v3[2] + 128u) >> 8);

    if (strength_pct < 100u) {
        int64_t inv = (int64_t)(100u - strength_pct);
        int64_t sp  = (int64_t)strength_pct;
        ro16 = (in_rgb16[0] * inv + ro16 * sp + 50ll) / 100ll;
        go16 = (in_rgb16[1] * inv + go16 * sp + 50ll) / 100ll;
        bo16 = (in_rgb16[2] * inv + bo16 * sp + 50ll) / 100ll;
    }

    if (post_gamma_idx != ZFLUT_POST_GAMMA_DEFAULT) {
        ro16 = zf_apply_post_gamma16(ro16, post_gamma_idx);
        go16 = zf_apply_post_gamma16(go16, post_gamma_idx);
        bo16 = zf_apply_post_gamma16(bo16, post_gamma_idx);
    }

    y_num  =  19595ll * ro16 + 38470ll * go16 +  7471ll * bo16;
    cb_num = -11059ll * ro16 - 21709ll * go16 + 32768ll * bo16;
    cr_num =  32768ll * ro16 - 27439ll * go16 -  5329ll * bo16;

    gy  = (int32_t)((y_num + half) / denom);
    gcb = 128 + (int32_t)(((cb_num >= 0ll) ? (cb_num + half) : (cb_num - half)) / denom);
    gcr = 128 + (int32_t)(((cr_num >= 0ll) ? (cr_num + half) : (cr_num - half)) / denom);

    if (gy  < 0) gy  = 0; else if (gy  > 255) gy  = 255;
    if (gcb < 0) gcb = 0; else if (gcb > 255) gcb = 255;
    if (gcr < 0) gcr = 0; else if (gcr > 255) gcr = 255;
    return (uint32_t)gy | ((uint32_t)gcb << 8) | ((uint32_t)gcr << 16);
}

/* Pure-integer 17^3 + 33^3 full-range [0..255] YUV->(dy+128, Cb', Cr') baker matching z52-fxcore.
 * Runs inside ping-pong wbwa-aliased slots (~3 ms, zero FP/SIMD). Baked in Mode 1 & Mode 2! */
static void __attribute__((noinline)) bake_lv3d_lut_locked(
    ZfPluginState *st, const Z8Cube *cube, uint32_t strength_pct)
{
    ZfPluginSync *sy = zf_sync();
    uint32_t next_idx, next_gen, cur_ctl_gen, y, yi, ui, vi, idx = 0u;
    uint64_t t0, wait_t0;
    ZfLv3dLut *dst;

    if (!cube || strength_pct == 0u || st->lv_mode == ZFLUT_MODE_DUAL_HW) {
        clear_lv3d_lut_locked();
        st->lv3d_bake_last_cycles = 0ull;
        return;
    }
    t0 = read_cntvct_el0();
    next_idx = (__atomic_load_n(&sy->lv3d_active_idx, __ATOMIC_RELAXED) & 1u) ^ 1u;
    wait_t0 = t0;
    while (__atomic_load_n(&sy->lv3d_readers[next_idx], __ATOMIC_ACQUIRE) != 0u) {
        if ((read_cntvct_el0() - wait_t0) > 2400000ull &&
            __atomic_load_n(&sy->still_in_flight, __ATOMIC_ACQUIRE) == 0u) {
            __atomic_store_n(&sy->lv3d_readers[next_idx], 0u, __ATOMIC_RELEASE);
            break;
        }
        __asm__ volatile("yield" ::: "memory");
    }

    {
        uint64_t raw_va = (uint64_t)(uintptr_t)&st->lv3d_slots_raw[next_idx][0];
        uint64_t cached_va = zf_mem_to_cacheable(raw_va, (uint64_t)sizeof(ZfLv3dLut));
        dst = (ZfLv3dLut *)(uintptr_t)(cached_va ? cached_va : raw_va);
    }
    dcache_civac_range(dst, sizeof(ZfLv3dLut));

    uint32_t pg = __atomic_load_n(&st->post_gamma_idx, __ATOMIC_ACQUIRE);
    if (pg >= ZFLUT_POST_GAMMA_COUNT) pg = ZFLUT_POST_GAMMA_DEFAULT;

    /* 1. Full-resolution 256-entry neutral axis luma curve (y1d) */
    for (y = 0u; y < 256u; ++y) {
        uint32_t g = sample_cube_ycc_exact88(cube, y, 128u, 128u, strength_pct, pg);
        dst->y1d[y] = (uint8_t)(g & 0xffu);
    }

    /* 2. Full-range [0..255] 17^3 YUV->(dy+128, Cb', Cr', 0) table */
    for (yi = 0u; yi < ZF_LV3D_GRID; ++yi) {
        uint32_t y8 = (yi * 255u + 8u) >> 4;
        int32_t y_base = (int32_t)dst->y1d[y8];
        for (ui = 0u; ui < ZF_LV3D_GRID; ++ui) {
            uint32_t cb8 = (ui * 255u + 8u) >> 4;
            for (vi = 0u; vi < ZF_LV3D_GRID; ++vi) {
                uint32_t cr8 = (vi * 255u + 8u) >> 4;
                uint32_t g = sample_cube_ycc_exact88(cube, y8, cb8, cr8, strength_pct, pg);
                int32_t dy = (int32_t)(g & 0xffu) - y_base;
                if (dy < -127) dy = -127;
                if (dy > 127)  dy = 127;
                dst->table[idx][0] = (uint8_t)(dy + 128);
                dst->table[idx][1] = (uint8_t)((g >> 8) & 0xffu);
                dst->table[idx][2] = (uint8_t)((g >> 16) & 0xffu);
                dst->table[idx][3] = 0u;
                idx++;
            }
        }
    }

    next_gen = sy->lv3d_gen + 1u;
    if (next_gen == 0u) next_gen = 1u;
    cur_ctl_gen  = __atomic_load_n(&sy->ctl.generation, __ATOMIC_ACQUIRE);
    dst->magic   = ZF_LV3D_MAGIC;
    dst->gen     = next_gen;
    dst->lut_cfg = zf_pack_lut_cfg(cur_ctl_gen, strength_pct, pg);
    dcache_civac_range(dst, sizeof(ZfLv3dLut));

    /* V8.6.0/V8.6.1: Bake L2-resident True 33^3 direct YCbCr Still LUT (144 KB) into ALLOC_LUT! */
    {
        ZfStill33Lut *s33 = (ZfStill33Lut *)(void *)((uint8_t *)cube + ZFLUT_CACHE_OFFSET);
        uint32_t s_idx = 0u;
        for (y = 0u; y < 256u; ++y) s33->y1d[y] = dst->y1d[y];
        for (yi = 0u; yi < ZF_STILL33_GRID; ++yi) {
            uint32_t y8 = (yi * 255u + 16u) >> 5;
            int32_t y_base = (int32_t)s33->y1d[y8];
            for (ui = 0u; ui < ZF_STILL33_GRID; ++ui) {
                uint32_t cb8 = (ui * 255u + 16u) >> 5;
                for (vi = 0u; vi < ZF_STILL33_GRID; ++vi) {
                    uint32_t cr8 = (vi * 255u + 16u) >> 5;
                    uint32_t g = sample_cube_ycc_exact88(cube, y8, cb8, cr8, strength_pct, pg);
                    int32_t dy = (int32_t)(g & 0xffu) - y_base;
                    if (dy < -127) dy = -127;
                    if (dy > 127)  dy = 127;
                    s33->table[s_idx][0] = (uint8_t)(dy + 128);
                    s33->table[s_idx][1] = (uint8_t)((g >> 8) & 0xffu);
                    s33->table[s_idx][2] = (uint8_t)((g >> 16) & 0xffu);
                    s33->table[s_idx][3] = 0u;
                    s_idx++;
                }
            }
        }
        s33->lut_cfg = zf_pack_lut_cfg(cur_ctl_gen, strength_pct, pg);
        s33->magic   = ZF_STILL33_MAGIC;
        dcache_civac_range(s33, sizeof(ZfStill33Lut));
    }

    __asm__ volatile("dmb ishst" ::: "memory");
    __atomic_store_n(&sy->lv3d_active_idx, next_idx, __ATOMIC_RELEASE);
    __atomic_store_n(&sy->lv3d_gen, next_gen, __ATOMIC_RELEASE);
    __atomic_store_n(&sy->lv3d_ready, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&sy->lv3d_active,
                     (st->lv_mode == ZFLUT_MODE_HW_LV_3DLUT_STILL) ? 1u : 0u,
                     __ATOMIC_RELEASE);
    __asm__ volatile("dmb ishst" ::: "memory");
    st->lv3d_bake_last_cycles = read_cntvct_el0() - t0;
    zf_photo_fx_invalidate_lv_pair();
}

static void sync_mipu_from_state(ZfPluginState *st)
{
    const ZfMipuGrade *cached_g = ((g_mipu_grade.flags & ZF_MIPU_GRADE_VALID) != 0u)
        ? &g_mipu_grade : (const ZfMipuGrade *)0;
    const ZfMipuGrade *eff_g = cached_g;
    uint32_t pg = __atomic_load_n(&st->post_gamma_idx, __ATOMIC_ACQUIRE);
    const uint8_t *recipe;
    if (st->active_slot == 0u || st->strength_pct == 0u) {
        clear_lv3d_lut_locked();
        zf_isp_mipu_clear();
        return;
    }
    if (cached_g && pg != ZFLUT_POST_GAMMA_DEFAULT && pg < ZFLUT_POST_GAMMA_COUNT) {
        uint32_t c, k;
        g_mipu_grade_eff = *cached_g;
        for (c = 0u; c < 3u; ++c) {
            for (k = 0u; k < ZF_MIPU_S2_RGB65_POINTS; ++k) {
                uint32_t v12 = g_mipu_grade_eff.rgb65[c][k];
                int64_t o16, o12;
                if (v12 > 4095u) v12 = 4095u;
                o16 = zf_apply_post_gamma16((int64_t)((v12 << 4) | (v12 >> 8)), pg);
                o12 = (o16 + 8ll) >> 4;
                if (o12 < 0ll) o12 = 0ll;
                if (o12 > 4095ll) o12 = 4095ll;
                g_mipu_grade_eff.rgb65[c][k] = (uint16_t)o12;
            }
        }
        eff_g = &g_mipu_grade_eff;
    }
    recipe = st->pc_recipe_buf[__atomic_load_n(&st->pc_recipe_active_idx, __ATOMIC_ACQUIRE) & 1u];
    if (recipe[0] == 0u) {
        rebuild_active_pc_recipe_locked(st);
        recipe = st->pc_recipe_buf[__atomic_load_n(&st->pc_recipe_active_idx, __ATOMIC_ACQUIRE) & 1u];
    }
    if (st->lv_mode == ZFLUT_MODE_DUAL_HW) {
        clear_lv3d_lut_locked();
        zf_isp_mipu_set_grade(eff_g ? eff_g : &g_mipu_grade, recipe, ZF_MIPU_LV_EN_GRADE, ZF_MIPU_STILL_EN_ALL, 7u);
    } else if (st->lv_mode == ZFLUT_MODE_HW_LV_ONLY_3DLUT_STILL) {
        /* Mode 3: MIPU_LV 0ms HW grading + Stage-0 Neutral Still for True 3D LUT Still
         * (keeps lv3d_ready=1 for Still 17^3 burst/subres; C15/C30 HSFC auto-promotes HW Still!) */
        __atomic_store_n(&zf_sync()->lv3d_active, 0u, __ATOMIC_RELEASE);
        zf_photo_fx_invalidate_lv_pair();
        zf_isp_mipu_set_grade(eff_g ? eff_g : &g_mipu_grade, recipe,
                              ZF_MIPU_LV_EN_GRADE, ZF_MIPU_STILL_EN_S0_ONLY, 7u);
    } else if (st->lv_mode == ZFLUT_MODE_HW_LV_3DLUT_STILL) {
        /* Mode 1: MIPU_LV Stage-0 Neutral only + 17^3 4x2 NEON 3D-LV + True 3D LUT Still JPEG */
        if (__atomic_load_n(&zf_sync()->lv3d_ready, __ATOMIC_ACQUIRE) != 0u) {
            __atomic_store_n(&zf_sync()->lv3d_active, 1u, __ATOMIC_RELEASE);
        }
        zf_isp_mipu_set_grade(eff_g, recipe,
                              ZF_MIPU_LV_EN_S0_ONLY, ZF_MIPU_STILL_EN_S0_ONLY, eff_g ? 7u : 0u);
    } else {
        /* Mode 2: Still Stage-0 Neutral only (LV off, keeps lv3d_ready=1 for Still sub/burst!) */
        __atomic_store_n(&zf_sync()->lv3d_active, 0u, __ATOMIC_RELEASE);
        zf_photo_fx_invalidate_lv_pair();
        zf_isp_mipu_set_grade(eff_g, recipe,
                              ZF_MIPU_LV_EN_OFF, ZF_MIPU_STILL_EN_S0_ONLY, eff_g ? 7u : 0u);
    }
}

static uint32_t fw_prop_get(uint32_t prop_id)
{
    return (uint32_t)zf_fw_call2_tramp(ZF_FW_PROP_GET_VA, (uint64_t)prop_id, 0ull);
}

static uint32_t fw_prop_set(uint32_t prop_id, uint32_t val)
{
    return (uint32_t)zf_fw_call2_tramp(ZF_FW_PROP_SET_VA, (uint64_t)prop_id, (uint64_t)val) & 1u;
}

static uint32_t fw_pc_get(void)
{
    return (uint32_t)zf_fw_call2_tramp(ZF_FW_PC_GET_VA, 0ull, 0ull);
}

static void fw_pc_set(uint32_t pc_id)
{
    (void)zf_fw_call2_tramp(ZF_FW_PC_SET_VA, (uint64_t)pc_id, 0ull);
}

int zf_lut_is_pc_locked(void)
{
    uint32_t shoot_mode = *(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA;
    uint32_t bw_mode    = *(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA;
    /* Photo Color mode only; Video mode (future independent Video LUT lock) & B&W mode excluded */
    return (shoot_mode == 0u && bw_mode == 0u && zf_lut_state()->active_slot > 0u) ? 1 : 0;
}

static void mark_cfg_dirty_debounced(ZfPluginState *st);

static void __attribute__((noinline)) poke_pc_hud_prev_byte(void)
{
    if (zf_mem_to_pa(ZF_HUD_STATE_BASE_VA, 0x200ull) != 0ull &&
        zf_mem_to_pa(ZF_HUD_PREV_STATE_BASE_VA, 0x200ull) != 0ull) {
        uint8_t cur = *(const volatile uint8_t *)(uintptr_t)(ZF_HUD_STATE_BASE_VA + ZF_HUD_STATE_PC_ID_OFF);
        *(volatile uint8_t *)(uintptr_t)(ZF_HUD_PREV_STATE_BASE_VA + ZF_HUD_STATE_PC_ID_OFF) = (uint8_t)(cur ^ 0xffu);
        __asm__ volatile("dmb ishst" ::: "memory");
    }
}

/* Nikon-native [PC] HUD refresh (zero NVRAM write, zero cross-thread widget mutation):
 * Bitwise-invert Nikon's previous-state PC byte (0x0A0341D068 + 423) relative to
 * current-state (0x0A0341C9B0 + 423), arm two lightweight follow-up pokes (+66 ms / +133 ms
 * to defeat the ~20 us 0x404369c0 SMP memcpy window & cold-boot HUD inhibit), and post
 * event 0x40000410 (0x40E98D70) so Nikon's UI thread erases and redraws '[PC] LUT' cleanly. */
static void __attribute__((noinline)) invalidate_pc_hud_cache_and_notify(ZfPluginState *st)
{
    poke_pc_hud_prev_byte();
    if (st) {
        st->pc_hud_followup_ticks = 8u;
    }
    (void)zf_fw_call2_tramp(ZF_FW_PC_NOTIFY_VA, 0ull, 0ull);
}

/* V8.1.2 No-NVRAM Picture Control scheme (Z52-aligned):
 *   - NEVER writes ZF_PC_ID_NEUTRAL to camera NVRAM; Stage-0 RAM Neutral injection guarantees
 *     clean Neutral base in Mode 0/1/2 without leaving residue if the SD card is removed.
 *   - If migrating from legacy V8.0.1..V8.0.9 (pc_override_active==1), restores user's saved
 *     Picture Control ONCE in Photo Color mode and clears pc_override_active.
 *   - When pc_sync_pending!=0 in steady state, invalidates Nikon's previous-state PC HUD byte
 *     and broadcasts event 0x40000410 (0x40e98d70) so Nikon's UI thread erases and redraws
 *     the [PC] icon cleanly with ZERO NVRAM or cross-thread widget writes. */
void zf_lut_sync_pc_exclusivity(void)
{
    ZfPluginState *st = zf_lut_state();
    uint32_t shoot_mode = *(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA;
    uint32_t bw_mode    = *(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA;
    uint32_t pend, cur_pc;

    if (ZF_GET_UI_PAGE() == (void *)0) {
        return;
    }
    pend = __atomic_exchange_n(&zf_sync()->pc_sync_pending, 0u, __ATOMIC_ACQ_REL);

    if (shoot_mode != 0u || bw_mode != 0u ||
        fw_prop_get(ZF_PROP_SHOOT_MODE) != 0u || fw_prop_get(ZF_PROP_BW_MODE) != 0u) {
        /* Video mode & B&W mode are untouched; defer migration/HUD refresh until Photo Color mode */
        if (pend || st->pc_override_active) {
            __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
        }
        return;
    }

    cur_pc = fw_pc_get();
    st->last_live_pc_id = cur_pc;

    if (st->pc_override_active) {
        uint32_t restore_id = (st->saved_pc_id <= ZF_PC_ID_MAX) ? st->saved_pc_id : ZF_PC_ID_STANDARD;
        fw_pc_set(restore_id);
        invalidate_pc_hud_cache_and_notify(st);
        st->last_live_pc_id    = restore_id;
        st->pc_override_active = 0u;
        mark_cfg_dirty_debounced(st);
    } else if (pend != 0u) {
        /* Zero NVRAM write: invalidate Nikon prev-state PC byte and broadcast event 0x40000410 */
        invalidate_pc_hud_cache_and_notify(st);
    }
}

static uint32_t __attribute__((noinline)) append_i32_dec(char *dst, uint32_t pos, uint32_t cap, int32_t v);
static int32_t ZF_COLD select_slot_core_locked(ZfPluginState *st, uint32_t slot_1based, int apply_slot_rcp);
static void ZF_COLD save_slot_recipe_locked(ZfPluginState *st, uint32_t slot_1based);
static int ZF_COLD load_slot_recipe_locked(ZfPluginState *st, const ZfLutSlot *slot);

static int tuning_is_neutral(const ZfLookTuning *t)
{
    return (t->highlight == 0 && t->shadow == 0 && t->color == 0 &&
            t->chrome == 0u && t->chrome_blue == 0u &&
            t->wb_rb == 0 && t->wb_gm == 0) ? 1 : 0;
}

static uint32_t zf_tuning_hash(const ZfLookTuning *t)
{
    uint32_t h;
    if (tuning_is_neutral(t)) return 0u;
    h = 0x811c9dc5u;
    h = (h ^ (uint8_t)t->highlight) * 0x01000193u;
    h = (h ^ (uint8_t)t->shadow) * 0x01000193u;
    h = (h ^ (uint8_t)t->color) * 0x01000193u;
    h = (h ^ t->chrome) * 0x01000193u;
    h = (h ^ t->chrome_blue) * 0x01000193u;
    h = (h ^ (uint8_t)t->wb_rb) * 0x01000193u;
    h = (h ^ (uint8_t)t->wb_gm) * 0x01000193u;
    return (h == 0u) ? 1u : h;
}

static void tuning_reset_sliders(ZfLookTuning *t)
{
    t->highlight   = 0;
    t->shadow      = 0;
    t->color       = 0;
    t->chrome      = 0u;
    t->chrome_blue = 0u;
    t->wb_rb       = 0;
    t->wb_gm       = 0;
}

static inline int32_t clamp_q12(int32_t v)
{
    if (v < 0) return 0;
    if (v > 4095) return 4095;
    return v;
}

static void ZF_COLD copy_cube(Z8Cube *dst, const Z8Cube *src)
{
    uint32_t *d = (uint32_t *)(void *)dst;
    const uint32_t *s = (const uint32_t *)(const void *)src;
    uint32_t words = (uint32_t)(sizeof(Z8Cube) / 4u);
    uint32_t i;
    for (i = 0u; i < words; ++i) d[i] = s[i];
}

/* Pure-integer Q12 Fujifilm-style Look Tuning baker (zero FP/SIMD, zero per-vertex division). */
static void ZF_COLD zf_apply_tuning_to_cube(Z8Cube *dst, const Z8Cube *src,
                                            const ZfLookTuning *t)
{
    uint32_t i, cnt, hdr_words;
    int32_t hi = (int32_t)t->highlight;
    int32_t sh = (int32_t)t->shadow;
    int32_t col = (int32_t)t->color;
    int32_t ch = (int32_t)t->chrome;
    int32_t cb = (int32_t)t->chrome_blue;
    int32_t rb = (int32_t)t->wb_rb;
    int32_t gm = (int32_t)t->wb_gm;
    int do_wb = (rb != 0 || gm != 0);
    int32_t nr = 4096, ng = 4096, nb = 4096;
    int32_t sat_q12 = 4096 + col * 448;

    if (tuning_is_neutral(t)) {
        copy_cube(dst, src);
        return;
    }

    hdr_words = (uint32_t)(__builtin_offsetof(Z8Cube, rgb) / 4u);
    {
        uint32_t *d = (uint32_t *)(void *)dst;
        const uint32_t *s = (const uint32_t *)(const void *)src;
        for (i = 0u; i < hdr_words; ++i) d[i] = s[i];
    }

    if (do_wb) {
        int32_t gr = 4096 + rb * 160 - gm * 48;
        int32_t gg = 4096 + gm * 112;
        int32_t gb = 4096 - rb * 160 - gm * 48;
        int32_t lum_g = (gr * 218 + gg * 732 + gb * 74) >> 10;
        if (lum_g < 1024) lum_g = 1024;
        nr = (gr << 12) / lum_g;
        ng = (gg << 12) / lum_g;
        nb = (gb << 12) / lum_g;
    }

    cnt = src->count;
    if (cnt > Z8_GRID_MAX * Z8_GRID_MAX * Z8_GRID_MAX) {
        cnt = Z8_GRID_MAX * Z8_GRID_MAX * Z8_GRID_MAX;
    }

    for (i = 0u; i < cnt; ++i) {
        int32_t r = (int32_t)((src->rgb[i][0] + 8u) >> 4);
        int32_t g = (int32_t)((src->rgb[i][1] + 8u) >> 4);
        int32_t b = (int32_t)((src->rgb[i][2] + 8u) >> 4);
        if (r > 4095) r = 4095;
        if (g > 4095) g = 4095;
        if (b > 4095) b = 4095;

        if (do_wb) {
            r = clamp_q12((r * nr + 2048) >> 12);
            g = clamp_q12((g * ng + 2048) >> 12);
            b = clamp_q12((b * nb + 2048) >> 12);
        }

        if (sh != 0 || hi != 0) {
            int32_t chv[3] = { r, g, b };
            uint32_t ci;
            for (ci = 0u; ci < 3u; ++ci) {
                int32_t c = chv[ci];
                if (c < 2048 && sh != 0) {
                    int32_t bell = (c * (2048 - c)) >> 11;
                    int32_t delta = (bell * 3) >> 4;
                    c = clamp_q12(c - sh * delta);
                } else if (c > 2048 && hi != 0) {
                    int32_t u = c - 2048;
                    int32_t bell = (u * (2048 - u)) >> 11;
                    int32_t delta = (bell * 3) >> 4;
                    c = clamp_q12(c + hi * delta);
                }
                chv[ci] = c;
            }
            r = chv[0]; g = chv[1]; b = chv[2];
        }

        if (col != 0) {
            int32_t y = (r * 218 + g * 732 + b * 74 + 512) >> 10;
            r = clamp_q12(y + (((r - y) * sat_q12) >> 12));
            g = clamp_q12(y + (((g - y) * sat_q12) >> 12));
            b = clamp_q12(y + (((b - y) * sat_q12) >> 12));
        }

        if (ch != 0) {
            int32_t mx = r, mn = r, c_ex;
            if (g > mx) mx = g;
            if (b > mx) mx = b;
            if (g < mn) mn = g;
            if (b < mn) mn = b;
            c_ex = (mx - mn) - 1024;
            if (c_ex > 0) {
                int32_t rg_max = (r > g) ? r : g;
                int32_t b_dom = b - rg_max;
                int32_t non_blue = (b_dom <= 0) ? 512 : ((b_dom >= 512) ? 0 : (512 - b_dom));
                int32_t darken = (ch * c_ex * non_blue) >> 12;
                int32_t sc;
                if (darken > 1024) darken = 1024;
                sc = 4096 - darken;
                r = (r * sc) >> 12;
                g = (g * sc) >> 12;
                b = (b * sc) >> 12;
            }
        }

        if (cb != 0) {
            int32_t rg_max = (r > g) ? r : g;
            int32_t b_ex = b - rg_max;
            if (b_ex > 256) {
                int32_t darken = (cb * (b_ex - 256) * 3) >> 4;
                int32_t sc_rg, sc_b;
                if (darken > 1280) darken = 1280;
                sc_rg = 4096 - darken;
                sc_b  = 4096 - ((darken * 3) >> 2);
                r = (r * sc_rg) >> 12;
                g = (g * sc_rg) >> 12;
                b = (b * sc_b) >> 12;
            }
        }

        dst->rgb[i][0] = (uint16_t)((r << 4) | (r >> 8));
        dst->rgb[i][1] = (uint16_t)((g << 4) | (g >> 8));
        dst->rgb[i][2] = (uint16_t)((b << 4) | (b >> 8));
    }
}

static uint32_t append_signed_tuning(char *dst, uint32_t pos, uint32_t cap, int32_t v)
{
    if (v > 0 && pos + 1u < cap) {
        dst[pos++] = '+';
        dst[pos] = '\0';
    }
    return append_i32_dec(dst, pos, cap, v);
}

void ZF_COLD zf_lut_tuning_format_all(void)
{
    static const char *const k_labels[9] = {
        "Highlight: ",
        "Shadow: ",
        "Colour: ",
        "Color Chrome: ",
        "Chrome Blue: ",
        "WB Red/Blue: ",
        "WB Grn/Mag: ",
        "WB Kelvin: ",
        "Recipe Mode: ",
    };
    static const char *const k_strength3[3] = { "Off", "Weak", "Strong" };
    ZfPluginState *st = zf_lut_state();
    const ZfLookTuning *t = &st->tuning;
    char tmp[32];
    uint32_t r, p;

    for (r = 0u; r < 9u; ++r) {
        tmp[0] = '\0';
        p = str_append(tmp, 0u, sizeof(tmp), k_labels[r]);
        switch (r) {
        case 0u: (void)append_signed_tuning(tmp, p, sizeof(tmp), (int32_t)t->highlight); break;
        case 1u: (void)append_signed_tuning(tmp, p, sizeof(tmp), (int32_t)t->shadow); break;
        case 2u: (void)append_signed_tuning(tmp, p, sizeof(tmp), (int32_t)t->color); break;
        case 3u: (void)str_append(tmp, p, sizeof(tmp), k_strength3[(t->chrome <= 2u) ? t->chrome : 0u]); break;
        case 4u: (void)str_append(tmp, p, sizeof(tmp), k_strength3[(t->chrome_blue <= 2u) ? t->chrome_blue : 0u]); break;
        case 5u: (void)append_signed_tuning(tmp, p, sizeof(tmp), (int32_t)t->wb_rb); break;
        case 6u: (void)append_signed_tuning(tmp, p, sizeof(tmp), (int32_t)t->wb_gm); break;
        case 7u:
            if (st->wb_r13.target_k == 0u) {
                (void)str_append(tmp, p, sizeof(tmp), "Off");
            } else {
                p = append_u64_dec(tmp, p, sizeof(tmp), (uint64_t)st->wb_r13.target_k);
                (void)str_append(tmp, p, sizeof(tmp), "K");
            }
            break;
        default: (void)str_append(tmp, p, sizeof(tmp), t->recipe_mode ? "Per LUT" : "Global"); break;
        }
        (void)ascii_to_utf16(st->tuning_row_utf16[r], 32u, tmp);
    }
    (void)ascii_to_utf16(st->tuning_row_utf16[9], 32u, "Reset Tuning");

    if (!tuning_is_neutral(t) || st->wb_r13.target_k != 0u) {
        (void)ascii_to_utf16(st->tuning_sum_utf16, 16u, "Tune");
    } else if (st->active_slot_has_rcp) {
        (void)ascii_to_utf16(st->tuning_sum_utf16, 16u, "RCP");
    } else {
        (void)ascii_to_utf16(st->tuning_sum_utf16, 16u, "Off");
    }
}

static uint32_t slot_path_crc(const ZfLutSlot *slot)
{
    uint32_t len = 0u;
    while (len < sizeof(slot->path) && slot->path[len] != '\0') {
        ++len;
    }
    return crc32_ieee((const uint8_t *)slot->path, len);
}

static const ZfMipuGrade *mipu_cache_lookup_locked(const ZfPluginState *st, uint32_t slot_1based,
                                                   uint32_t strength_pct, uint32_t *out_grid)
{
    uint32_t path_crc, content_fp, i;
    if (slot_1based == 0u || slot_1based > st->slot_count || strength_pct == 0u) {
        return (const ZfMipuGrade *)0;
    }
    content_fp = st->slot_content_fp[slot_1based - 1u];
    if (content_fp == 0u) {
        return (const ZfMipuGrade *)0;
    }
    content_fp ^= st->tuning_hash;
    if (content_fp == 0u) content_fp = 1u;
    path_crc = slot_path_crc(&st->slots[slot_1based - 1u]);
    for (i = 0u; i < ZFLUT_GRADE_CACHE_SLOTS; ++i) {
        ZfMipuGradeCacheEntry *e = &g_mipu_grade_cache[i];
        if (e->valid && e->content_fp == content_fp &&
            e->path_crc == path_crc && e->strength_pct == strength_pct &&
            (e->grade.flags & ZF_MIPU_GRADE_VALID) != 0u) {
            e->lru_stamp = ++g_mipu_cache_clock;
            if (out_grid) *out_grid = e->loaded_grid;
            return &e->grade;
        }
    }
    return (const ZfMipuGrade *)0;
}

static void mipu_cache_store_locked(ZfPluginState *st, uint32_t slot_1based,
                                    uint32_t strength_pct, uint32_t loaded_grid,
                                    const ZfMipuGrade *grade)
{
    uint32_t path_crc, content_fp, i, victim = 0u, min_stamp = 0xffffffffu;
    int found_free = 0, exact_hit = 0;
    if (!grade || slot_1based == 0u || slot_1based > st->slot_count ||
        strength_pct == 0u || (grade->flags & ZF_MIPU_GRADE_VALID) == 0u) {
        return;
    }
    content_fp = st->slot_content_fp[slot_1based - 1u];
    if (content_fp == 0u) {
        return;
    }
    content_fp ^= st->tuning_hash;
    if (content_fp == 0u) content_fp = 1u;
    path_crc = slot_path_crc(&st->slots[slot_1based - 1u]);
    for (i = 0u; i < ZFLUT_GRADE_CACHE_SLOTS; ++i) {
        ZfMipuGradeCacheEntry *e = &g_mipu_grade_cache[i];
        if (e->valid && e->content_fp == content_fp &&
            e->path_crc == path_crc && e->strength_pct == strength_pct) {
            victim = i;
            exact_hit = 1;
            break;
        }
        if (!found_free) {
            if (!e->valid || e->content_fp == 0u) {
                victim = i;
                found_free = 1;
            } else if (e->lru_stamp < min_stamp) {
                min_stamp = e->lru_stamp;
                victim = i;
            }
        }
    }
    /* On a full cache prefer the oldest redundant variant. Protect the
     * newest grade per LUT even when a single slider generates 40+ fits.
     * Bounded scan on worker misses only. Fall back to LRU for unique paths. */
    if (!found_free && !exact_hit) {
        uint32_t oldest = 0xffffffffu;
        for (i = 0u; i < ZFLUT_GRADE_CACHE_SLOTS; ++i) {
            const ZfMipuGradeCacheEntry *e = &g_mipu_grade_cache[i];
            if (e->lru_stamp >= oldest) continue;
            for (uint32_t j = 0u; j < ZFLUT_GRADE_CACHE_SLOTS; ++j) {
                const ZfMipuGradeCacheEntry *other = &g_mipu_grade_cache[j];
                if (other->path_crc == e->path_crc && other->lru_stamp > e->lru_stamp) {
                    victim = i;
                    oldest = e->lru_stamp;
                    break;
                }
            }
        }
    }
    {
        ZfMipuGradeCacheEntry *dst = &g_mipu_grade_cache[victim];
        int changed = (!exact_hit) || (dst->loaded_grid != loaded_grid);
        if (!changed) {
            const uint8_t *a = (const uint8_t *)&dst->grade;
            const uint8_t *b = (const uint8_t *)grade;
            for (i = 0u; i < (uint32_t)sizeof(ZfMipuGrade); ++i) {
                if (a[i] != b[i]) {
                    changed = 1;
                    break;
                }
            }
        }
        dst->valid        = 1u;
        dst->content_fp   = content_fp;
        dst->path_crc     = path_crc;
        dst->strength_pct = strength_pct;
        dst->loaded_grid  = loaded_grid;
        dst->lru_stamp    = ++g_mipu_cache_clock;
        dst->grade        = *grade;
        if (changed && __atomic_load_n(&st->cfg_readonly, __ATOMIC_ACQUIRE) == 0u) {
            __atomic_store_n(&st->cache_save_delay, 90u, __ATOMIC_RELEASE);
            __atomic_store_n(&st->cache_dirty, 1u, __ATOMIC_RELEASE);
        }
    }
}

static void fit_mipu_grade_locked(ZfPluginState *st, const Z8Cube *cube, uint8_t *buf_base, uint32_t strength_pct)
{
    uint64_t t0;
    if (!cube || !buf_base || strength_pct == 0u) {
        g_mipu_grade.flags = 0u;
        st->mipu_fit_last_cycles = 0ull;
        return;
    }
    g_mipu_grade.flags = 0u;
    t0 = read_cntvct_el0();
    zf_mipu_fit_tramp(cube, strength_pct, &g_mipu_grade, buf_base + ZFLUT_FIT_WORK_OFFSET);
    st->mipu_fit_last_cycles = read_cntvct_el0() - t0;
    st->lv_bake_count++;
}

static void mirror_ctl_state(ZfPluginState *st)
{
    const ZfPluginSync *sy = zf_sync();
    st->ctl.active = sy->ctl.active;
    st->ctl.generation = sy->ctl.generation;
    st->ctl.table = sy->ctl.table;
}

/* V8.8.5: Safe 64B header invalidation for 144 KiB ZfStill33Lut inside 384 KiB ZFLUT_ALLOC_BYTES.
 * Replaces legacy 4 MiB zero_u32(cache, Z8_CACHE_WORDS) heap buffer overflow! */
static inline void invalidate_s33_cache(uint32_t *cache)
{
    if (cache) {
        ZfStill33Lut *s33 = (ZfStill33Lut *)(void *)cache;
        __atomic_store_n(&s33->magic,   0u, __ATOMIC_RELEASE);
        __atomic_store_n(&s33->lut_cfg, 0u, __ATOMIC_RELEASE);
        dcache_civac_range(s33, 64u);
    }
}

/* Signed fields [0..34] tuning, [35..43] strength, [44..59] slot, [60..63] WB Kelvin step.
 * One CAS includes every row, including the full -4 to +4 WB excursion. */
#define EDIT_STRENGTH 35u
#define EDIT_SLOT 44u
#define EDIT_WBK 60u
#define EDIT_SLOT_MASK (0xffffull << EDIT_SLOT)
#define EDIT_VALUES (~EDIT_SLOT_MASK)
#define ZF_WB_K_PRESET_COUNT 10u
static const uint16_t k_wb_k_presets[ZF_WB_K_PRESET_COUNT] = {
    0u, 3200u, 4000u, 4500u, 5000u, 5200u, 5600u, 6000u, 6500u, 7000u
};
_Static_assert(sizeof(ZfLookTuning) == 8 && __builtin_offsetof(ZfLookTuning, recipe_mode) == 7,
               "HUD slider byte layout");

static int32_t bounded(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static int32_t edit_delta(uint64_t edits, uint32_t shift, uint32_t bits)
{
    return (int32_t)((int64_t)(edits << (64u - shift - bits)) >> (64u - bits));
}

static uint32_t wb_k_step(uint32_t cur_k, int32_t delta)
{
    int32_t i;
    if (delta == 0) return cur_k;
    for (i = 0; i < (int32_t)ZF_WB_K_PRESET_COUNT; ++i) {
        if ((uint32_t)k_wb_k_presets[i] == cur_k) {
            return (uint32_t)k_wb_k_presets[bounded(i + delta, 0, (int32_t)ZF_WB_K_PRESET_COUNT - 1)];
        }
    }
    if (delta > 0) {
        for (i = 0; i < (int32_t)ZF_WB_K_PRESET_COUNT; ++i) {
            if ((uint32_t)k_wb_k_presets[i] > cur_k) {
                return (uint32_t)k_wb_k_presets[bounded(i + delta - 1, 0, (int32_t)ZF_WB_K_PRESET_COUNT - 1)];
            }
        }
        return (uint32_t)k_wb_k_presets[ZF_WB_K_PRESET_COUNT - 1u];
    }
    for (i = (int32_t)ZF_WB_K_PRESET_COUNT - 1; i >= 0; --i) {
        if ((uint32_t)k_wb_k_presets[i] < cur_k) {
            return (uint32_t)k_wb_k_presets[bounded(i + delta + 1, 0, (int32_t)ZF_WB_K_PRESET_COUNT - 1)];
        }
    }
    return 0u;
}

static uint32_t wb_k_cycle_next(uint32_t cur_k)
{
    uint32_t i;
    for (i = 0u; i < ZF_WB_K_PRESET_COUNT; ++i) {
        if ((uint32_t)k_wb_k_presets[i] > cur_k) {
            return (uint32_t)k_wb_k_presets[i];
        }
    }
    return 0u;
}

static uint32_t edit_wb_k(uint32_t cur_k, uint64_t edits)
{
    return wb_k_step(cur_k, edit_delta(edits, EDIT_WBK, 4u));
}

static uint32_t edit_slot(const ZfPluginState *st, uint64_t edits)
{
    int32_t n = (int32_t)st->slot_count + 1;
    int32_t v = ((int32_t)st->active_slot + edit_delta(edits, EDIT_SLOT, 16u)) % n;
    return (uint32_t)(v < 0 ? v + n : v);
}

static const int8_t edit_lo[8] = {-2,-2,-4,0,0,-4,-4,0};
static const int8_t edit_hi[8] = {4,4,4,2,2,4,4,100};

static uint32_t edit_values(ZfLookTuning *t, uint32_t pct, uint64_t edits)
{
    unsigned char *p = (unsigned char *)t;
    for (uint32_t i = 0; i < 7; ++i) {
        p[i] = (uint8_t)bounded((int8_t)p[i] + edit_delta(edits, i * 5u, 5u), edit_lo[i], edit_hi[i]);
    }
    return (uint32_t)bounded((int32_t)pct + edit_delta(edits, EDIT_STRENGTH, 9u), 0, 100);
}

/* While the worker owns loader_lock, LV may read this immutable scalar
 * snapshot. The eighth byte is a nonzero strength code, not recipe_mode. */
typedef union { ZfLookTuning t; uint64_t bits; } HudValues;
static void publish_preview(ZfPluginState *st, ZfLookTuning t, uint32_t pct)
{
    HudValues v = { .t = t };
    v.t.recipe_mode = (uint8_t)(pct + 1u);
    __atomic_store_n(&st->hud_fit_preview, v.bits, __ATOMIC_RELEASE);
}

/* Atomically switch active LUT:
 *  - 0 = OFF (SAFE bypass, frees 4.25 MiB allocation cleanly, zero leak).
 *  - 1..slot_count = double-buffer load first so corrupt new LUT NEVER drops the active LUT;
 *    falls back to in-place reuse only if heap cannot allocate a second 4.25 MiB block. */
static int32_t ZF_COLD select_slot_batch_locked(ZfPluginState *st, uint32_t slot_1based, int apply_slot_rcp, uint64_t edits)
{
    int fd = -1;
    void *new_obj = (void *)0;
    uint8_t *new_buf = (uint8_t *)0;
    void *old_obj = st->owned_buf_obj;
    uint8_t *old_ptr = st->owned_buf_ptr;
    const Z8Cube *old_cube = (const Z8Cube *)0;
    Z8Cube *cube;
    uint32_t *cache;
    uint32_t alloc_type = st->alloc_type_used;
    uint32_t prev_slot = st->active_slot;
    uint32_t prev_grid = st->loaded_grid;
    const ZfLutSlot *slot;
    int reusing = 0;

    if (st->rcp_dirty != 0u && prev_slot > 0u && st->tuning.recipe_mode != 0u && slot_1based != prev_slot) {
        st->rcp_dirty = 0u;
        save_slot_recipe_locked(st, prev_slot);
    }

    if (slot_1based == 0u) {
        __atomic_store_n(&st->wb_r13.target_k, 0u, __ATOMIC_RELEASE);
        z8_ctl_disable(&zf_sync()->ctl);
        mirror_ctl_state(st);
        st->owned_buf_obj = (void *)0;
        st->owned_buf_ptr = (uint8_t *)0;
        st->cache = (uint32_t *)0;
        st->active_slot = 0u;
        st->cube_buf_slot = 0u;
        st->loaded_grid = 0u;
        st->load_rc = 0;
        st->swap_count = st->swap_count + 1u;
        if (st->active_slot_has_rcp) {
            tuning_reset_sliders(&st->tuning);
            st->tuning_hash = 0u;
            st->active_slot_has_rcp = 0u;
        }
        if (old_obj) {
            dcache_civac_alias(old_ptr, ZFLUT_ALLOC_BYTES);
            ZF_BUF_FREE(old_obj);
        }
        g_mipu_grade.flags = 0u;
        st->mipu_fit_last_cycles = 0ull;
        clear_lv3d_lut_locked();
        zf_isp_mipu_clear();
        zf_lut_tuning_format_all();
        update_summary_label(st);
        __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
        return 0;
    }

    if (slot_1based > st->slot_count || !st->slots[slot_1based - 1u].valid) {
        st->load_rc = -10;
        return -10;
    }
    slot = &st->slots[slot_1based - 1u];

    if (apply_slot_rcp && st->tuning.recipe_mode != 0u) {
        uint32_t prev_had_rcp = st->active_slot_has_rcp;
        if (load_slot_recipe_locked(st, slot)) {
            st->active_slot_has_rcp = 1u;
        } else {
            __atomic_store_n(&st->wb_r13.target_k, 0u, __ATOMIC_RELEASE);
            tuning_reset_sliders(&st->tuning);
            st->tuning_hash = 0u;
            st->active_slot_has_rcp = 0u;
            if (prev_had_rcp) {
                st->strength_pct = 100u;
                zf_photo_fx_mist_set(0u);
                zf_photo_fx_grain_set(0u);
                zf_photo_fx_leak_set(0u);
                zf_photo_fx_date_set(0u);
                zf_lut_sync_leak_picker_rows();
                format_strength_strings(st);
            }
        }
        zf_lut_tuning_format_all();
    }

    if (edits) {
        st->strength_pct = edit_values(&st->tuning, st->strength_pct, edits);
        st->tuning_hash = zf_tuning_hash(&st->tuning);
        if (edits >> EDIT_WBK) {
            __atomic_store_n(&st->wb_r13.target_k,
                             (uint16_t)edit_wb_k(st->wb_r13.target_k, edits),
                             __ATOMIC_RELEASE);
        }
        publish_preview(st, st->tuning, st->strength_pct);
    }

    /* Fast path (Mode 0 Dual-HW): reuse cached MIPU grade in < 0.1 ms with ZERO SD I/O or refit! */
    if (st->lv_mode == ZFLUT_MODE_DUAL_HW && st->strength_pct > 0u) {
        uint32_t cached_grid = 0u;
        const ZfMipuGrade *hit = mipu_cache_lookup_locked(st, slot_1based, st->strength_pct, &cached_grid);
        if (hit) {
            if (st->cube_buf_slot != slot_1based || prev_slot != slot_1based) {
                /* A retained working cube may contain different recipe edits. */
                st->cube_buf_slot = 0u;
                z8_ctl_disable(&zf_sync()->ctl);
                mirror_ctl_state(st);
            }
            g_mipu_grade = *hit;
            st->active_slot = slot_1based;
            st->loaded_grid = cached_grid;
            st->load_rc = 0;
            st->mipu_fit_last_cycles = 0ull;
            st->mipu_cache_hits = st->mipu_cache_hits + 1u;
            st->swap_count = st->swap_count + 1u;
            sync_mipu_from_state(st);
            update_summary_label(st);
            __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
            return 0;
        }
    }

    fd = zf_open_ro(slot->path);
    if (fd < 0) {
        /* Existing LUT remains untouched and active if opening the target file fails. */
        st->load_rc = -10;
        return -10;
    }

    /* Lossless double-buffer first: load & validate new LUT completely before retiring old_obj. */
    new_obj = alloc_zf_buf(ZFLUT_ALLOC_BYTES, &new_buf, &alloc_type);
    if (new_obj && new_buf) {
        new_buf = (uint8_t *)(uintptr_t)to_cacheable_alias((uint64_t)(uintptr_t)new_buf);
        dcache_civac_alias(new_buf, ZFLUT_ALLOC_BYTES);
        st->alloc_type_used = alloc_type;
        st->lut_alloc_count = st->lut_alloc_count + 1u;
        reusing = 0;
    } else if (old_obj && old_ptr) {
        /* Low-DRAM fallback: drain readers and reuse existing block in place. */
        z8_ctl_disable(&zf_sync()->ctl);
        mirror_ctl_state(st);
        reusing = 1;
        new_obj = old_obj;
        new_buf = old_ptr;
    } else {
        st->load_rc = -13;
        goto fail;
    }
    cube = (Z8Cube *)new_buf;

    if (slot->is_cube_text) {
        uint32_t nbytes = 0, nlines = 0;
        int decimated = 0;
        int prc = load_cube_text_stream(fd, cube, &nbytes, &nlines, &decimated);
        st->bytes_read = nbytes;
        st->parse_lines = nlines;
        st->crc_expected = 0u;
        st->crc_actual = 0u;
        if (prc != 0) {
            st->load_rc = prc;
            goto fail;
        }
        if (decimated) {
            st->cube_decimated_count = st->cube_decimated_count + 1u;
        }
    } else {
        ZfLutFileHeader hdr;
        int n = read_exact_at(fd, (uint8_t *)&hdr, (uint32_t)sizeof(hdr), 0u);
        uint32_t crc;
        if (n != (int)sizeof(hdr)) {
            st->load_rc = -11;
            goto fail;
        }
        if (!check_z8c_header(&hdr)) {
            st->load_rc = -12;
            goto fail;
        }
        st->crc_expected = hdr.crc32;
        n = read_exact_at(fd, (uint8_t *)cube, (uint32_t)sizeof(Z8Cube), (uint32_t)sizeof(hdr));
        if (n != (int)sizeof(Z8Cube)) {
            st->load_rc = -14;
            goto fail;
        }
        st->bytes_read = (uint32_t)sizeof(hdr) + (uint32_t)n;
        crc = crc32_ieee((const uint8_t *)cube, (uint32_t)sizeof(Z8Cube));
        st->crc_actual = crc;
        if (crc != hdr.crc32) {
            st->load_rc = -15;
            goto fail;
        }
        if (!z8_cube_finish(cube)) {
            st->load_rc = -16;
            goto fail;
        }
    }

    zf_close(fd);
    fd = -1;

    {
        Z8Cube *base_cube = (Z8Cube *)(new_buf + ZFLUT_BASE_CUBE_OFFSET);
        copy_cube(base_cube, cube);
        if (!tuning_is_neutral(&st->tuning)) {
            zf_apply_tuning_to_cube(cube, base_cube, &st->tuning);
        }
    }

    cache = (uint32_t *)(new_buf + ZFLUT_CACHE_OFFSET);
    invalidate_s33_cache(cache);
    /* V8.6.0: 4 MiB hash cache replaced by L2-resident True 33^3 LUT (baked below) */
    {
        uint32_t cached_grid = 0u;
        const ZfMipuGrade *hit = (st->strength_pct > 0u)
            ? mipu_cache_lookup_locked(st, slot_1based, st->strength_pct, &cached_grid)
            : (const ZfMipuGrade *)0;
        if (hit) {
            g_mipu_grade = *hit;
            st->mipu_fit_last_cycles = 0ull;
            st->mipu_cache_hits = st->mipu_cache_hits + 1u;
        } else if (lv_mode_needs_mipu_grade(st->lv_mode)) {
            if (st->strength_pct > 0u) {
                st->mipu_cache_misses = st->mipu_cache_misses + 1u;
            }
            fit_mipu_grade_locked(st, cube, new_buf, st->strength_pct);
            mipu_cache_store_locked(st, slot_1based, st->strength_pct, cube->grid, &g_mipu_grade);
        } else {
            /* Mode 1/2: skip 370 ms OKLab MIPU fit; Mode 1 bakes 17^3 LV3D table in ~3 ms! */
            g_mipu_grade.flags = 0u;
            st->mipu_fit_last_cycles = 0ull;
        }
    }
    if (!z8_ctl_publish(&zf_sync()->ctl, cube, &old_cube)) {
        st->load_rc = -17;
        goto fail;
    }
    if (st->lv_mode != ZFLUT_MODE_DUAL_HW) {
        bake_lv3d_lut_locked(st, cube, st->strength_pct);
    } else {
        clear_lv3d_lut_locked();
    }
    mirror_ctl_state(st);
    st->owned_buf_obj = new_obj;
    st->owned_buf_ptr = new_buf;
    __atomic_store_n(&st->cache, cache, __ATOMIC_RELEASE);
    st->active_slot = slot_1based;
    st->cube_buf_slot = slot_1based;
    st->loaded_grid = cube->grid;
    st->load_rc = 0;
    if (reusing) {
        st->lut_inplace_reuse_count = st->lut_inplace_reuse_count + 1u;
    }
    st->swap_count = st->swap_count + 1u;
    sync_mipu_from_state(st);
    if (!reusing && old_obj && old_obj != new_obj) {
        dcache_civac_alias(old_ptr, ZFLUT_ALLOC_BYTES);
        ZF_BUF_FREE(old_obj);
    }
    update_summary_label(st);
    __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
    return 0;

fail:
    if (fd >= 0) {
        zf_close(fd);
    }
    if (!reusing) {
        /* Double-buffer path failed: drop only new_obj; previous active LUT stays 100% live! */
        if (new_obj) {
            dcache_civac_alias(new_buf, ZFLUT_ALLOC_BYTES);
            ZF_BUF_FREE(new_obj);
        }
        return st->load_rc;
    }
    /* Low-DRAM in-place reuse failed: release broken buffer and recover Mode-0 grade if cached. */
    st->owned_buf_obj = (void *)0;
    st->owned_buf_ptr = (uint8_t *)0;
    __atomic_store_n(&st->cache, (uint32_t *)0, __ATOMIC_RELEASE);
    st->cube_buf_slot = 0u;
    if (new_obj) {
        dcache_civac_alias(new_buf, ZFLUT_ALLOC_BYTES);
        ZF_BUF_FREE(new_obj);
    }
    if (st->lv_mode == ZFLUT_MODE_DUAL_HW && prev_slot > 0u && st->strength_pct > 0u) {
        uint32_t rec_grid = prev_grid;
        const ZfMipuGrade *rec_hit = mipu_cache_lookup_locked(st, prev_slot, st->strength_pct, &rec_grid);
        if (rec_hit) {
            g_mipu_grade = *rec_hit;
            st->active_slot = prev_slot;
            st->loaded_grid = rec_grid;
            sync_mipu_from_state(st);
            update_summary_label(st);
            __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
            return st->load_rc;
        }
    }
    st->active_slot = 0u;
    st->loaded_grid = 0u;
    g_mipu_grade.flags = 0u;
    clear_lv3d_lut_locked();
    zf_isp_mipu_clear();
    update_summary_label(st);
    __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
    return st->load_rc;
}

static int32_t ZF_COLD select_slot_core_locked(ZfPluginState *st, uint32_t slot, int recipe)
{
    return select_slot_batch_locked(st, slot, recipe, 0ull);
}

static int32_t ZF_COLD select_slot_locked(ZfPluginState *st, uint32_t slot_1based)
{
    return select_slot_core_locked(st, slot_1based, 1);
}


/* ============================================================================
 * V6 Runtime: SD Card ZFLUT.CFG Persistence + LiveView OSD Toast + Hold-Fn A/B
 * ============================================================================ */

static const char *const k_cfg_probe_paths[4] = {
    "A:\\LUT\\ZFLUT.CFG",
    "B:\\LUT\\ZFLUT.CFG",
    "A:\\ZFLUT.CFG",
    "B:\\ZFLUT.CFG",
};

static void ensure_lv_shadow_buf_locked(ZfPluginState *st)
{
    /* V7.0 Scheme A2: LiveView runs on EXPEED 7 MIPU_LV hardware (0 bytes shadow allocation). */
    (void)st;
}

static void trigger_osd_toast(ZfPluginState *st, uint32_t frames)
{
    __atomic_store_n(&st->osd_ttl, frames, __ATOMIC_RELEASE);
}

uint32_t __attribute__((noinline)) zf_str_append(char *dst, uint32_t pos, uint32_t cap, const char *s)
{
    while (*s && pos + 1u < cap) {
        dst[pos++] = *s++;
    }
    dst[pos] = '\0';
    return pos;
}

static void resolve_cfg_path_locked(ZfPluginState *st)
{
    uint32_t i;
    if (st->cfg_path[0] != '\0') {
        return;
    }
    for (i = 0u; i < st->slot_count; ++i) {
        if (str_eq_prefix(st->slots[i].path, "A:\\LUT\\")) {
            copy_str(st->cfg_path, sizeof(st->cfg_path), "A:\\LUT\\ZFLUT.CFG");
            return;
        }
    }
    for (i = 0u; i < st->slot_count; ++i) {
        if (str_eq_prefix(st->slots[i].path, "B:\\LUT\\")) {
            copy_str(st->cfg_path, sizeof(st->cfg_path), "B:\\LUT\\ZFLUT.CFG");
            return;
        }
    }
    if (st->slot_count > 0u && st->slots[0].drive == 'B') {
        copy_str(st->cfg_path, sizeof(st->cfg_path), "B:\\ZFLUT.CFG");
        return;
    }
    if (st->dir_rc_a_lut == 0 || (uint32_t)st->dir_rc_a_lut == 0x80000030u) {
        copy_str(st->cfg_path, sizeof(st->cfg_path), "A:\\LUT\\ZFLUT.CFG");
    } else {
        copy_str(st->cfg_path, sizeof(st->cfg_path), "A:\\ZFLUT.CFG");
    }
}

static uint32_t __attribute__((noinline)) append_i32_dec(char *dst, uint32_t pos, uint32_t cap, int32_t v);

static uint32_t __attribute__((noinline)) mini_fmt(char *buf, uint32_t cap, const char *fmt, const uint64_t *args);

/* Format plain-text ZFLUT.CFG (~170 bytes) and write to SD card ONLY if changed
 * (and blocked when cfg_readonly==1 unless force_write is set by explicit menu toggle). */
static void save_config_core_locked(ZfPluginState *st, int force_write)
{
    __attribute__((aligned(64))) char buf[384];
    static const char k_cfg_fmt_label[] =
        "ZFLUTCFG=1\nPATH=%s\nLABEL=%s\nSTRENGTH=%u\nSHORTCUT=%u\nLV_MODE=%u\nREADONLY=%u\nMIST=%u\nGRAIN=%u\nLEAK=%u\nDATE=%u\nPCID_SAVE=%u/%u\nBASE_PC=%u\nCONTRAST=%d\nSATURATION=%d\nBRIGHTNESS=%d\nPOST_GAMMA=%u\n";
    static const char k_cfg_fmt_nolabel[] =
        "ZFLUTCFG=1\nPATH=%s\nSTRENGTH=%u\nSHORTCUT=%u\nLV_MODE=%u\nREADONLY=%u\nMIST=%u\nGRAIN=%u\nLEAK=%u\nDATE=%u\nPCID_SAVE=%u/%u\nBASE_PC=%u\nCONTRAST=%d\nSATURATION=%d\nBRIGHTNESS=%d\nPOST_GAMMA=%u\n";
    uint64_t a[17];
    uint32_t n = 0u, p = 0u, i;
    const char *fmt = k_cfg_fmt_nolabel;
    int same = 1;
    int wrc;
    uint32_t wrote = 0u;

    if (!force_write && __atomic_load_n(&st->cfg_readonly, __ATOMIC_ACQUIRE) != 0u) {
        st->cfg_write_blocked_count = st->cfg_write_blocked_count + 1u;
        st->cfg_dirty = 0u;
        return;
    }

    resolve_cfg_path_locked(st);

    if (st->active_slot > 0u && st->active_slot <= st->slot_count &&
        st->slots[st->active_slot - 1u].valid) {
        const ZfLutSlot *act = &st->slots[st->active_slot - 1u];
        a[n++] = (uint64_t)(uintptr_t)act->path;
        if (act->label[0] != '\0') {
            a[n++] = (uint64_t)(uintptr_t)act->label;
            fmt = k_cfg_fmt_label;
        }
    } else {
        a[n++] = (uint64_t)(uintptr_t)"OFF";
    }
    a[n++] = st->strength_pct;
    a[n++] = st->shortcut_mode;
    a[n++] = st->lv_mode;
    a[n++] = st->cfg_readonly ? 1u : 0u;
    a[n++] = zf_photo_fx_mist_get();
    a[n++] = zf_photo_fx_grain_get();
    a[n++] = zf_photo_fx_leak_get();
    a[n++] = zf_photo_fx_date_get();
    a[n++] = st->pc_override_active ? 1u : 0u;
    a[n++] = (st->saved_pc_id <= ZF_PC_ID_MAX) ? st->saved_pc_id : ZF_PC_ID_STANDARD;
    a[n++] = (uint64_t)st->pc_base_preset;
    a[n++] = (uint64_t)(uint32_t)(int32_t)st->pc_contrast_q;
    a[n++] = (uint64_t)(uint32_t)(int32_t)st->pc_sat_q;
    a[n++] = (uint64_t)(uint32_t)(int32_t)st->pc_bright_q;
    a[n++] = (uint64_t)st->post_gamma_idx;
    p = mini_fmt(buf, sizeof(buf), fmt, a);
    p = str_append(buf, p, sizeof(buf), "RECIPE_MODE=");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)(st->tuning.recipe_mode ? 1u : 0u));
    p = str_append(buf, p, sizeof(buf), "\nTUNING=");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.highlight);
    p = str_append(buf, p, sizeof(buf), "/");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.shadow);
    p = str_append(buf, p, sizeof(buf), "/");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.color);
    p = str_append(buf, p, sizeof(buf), "/");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)st->tuning.chrome);
    p = str_append(buf, p, sizeof(buf), "/");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)st->tuning.chrome_blue);
    p = str_append(buf, p, sizeof(buf), "/");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.wb_rb);
    p = str_append(buf, p, sizeof(buf), "/");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.wb_gm);
    p = str_append(buf, p, sizeof(buf), "\n");

    if (st->rcp_dirty != 0u) {
        st->rcp_dirty = 0u;
        if (st->tuning.recipe_mode != 0u && st->active_slot > 0u &&
            __atomic_load_n(&st->cfg_readonly, __ATOMIC_ACQUIRE) == 0u) {
            save_slot_recipe_locked(st, st->active_slot);
        }
    }

    /* Skip redundant flash write if identical to last saved content (protects SD lifespan!) */
    for (i = 0u; i <= p && i < sizeof(st->last_saved_cfg_v886); ++i) {
        if (buf[i] != st->last_saved_cfg_v886[i]) {
            same = 0;
            break;
        }
    }
    if (same) {
        st->cfg_dirty = 0u;
        return;
    }

    wrc = zf_write_file(st->cfg_path, buf, p, &wrote, -31);
    if (wrc != 0 && wrc != -31 && str_eq_prefix(st->cfg_path, "A:\\LUT\\")) {
        copy_str(st->cfg_path, sizeof(st->cfg_path), "A:\\ZFLUT.CFG");
        wrc = zf_write_file(st->cfg_path, buf, p, &wrote, -31);
    }
    if (wrc != 0) {
        st->cfg_last_rc = wrc;
        st->cfg_dirty = 0u;
        return;
    }

    for (i = 0u; i <= p && i < sizeof(st->last_saved_cfg_v886); ++i) {
        st->last_saved_cfg_v886[i] = buf[i];
    }
    st->cfg_last_rc = 0;
    st->cfg_dirty = 0u;
    st->cfg_save_count = st->cfg_save_count + 1u;
}

static void save_config_locked(ZfPluginState *st)
{
    save_config_core_locked(st, 0);
}

static uint32_t parse_u32_ascii(const char *s, uint32_t fallback)
{
    uint32_t v = 0u;
    int any = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (uint32_t)(*s++ - '0');
        any = 1;
    }
    return any ? v : fallback;
}

static int32_t parse_i32_ascii(const char *s, int32_t fallback)
{
    int neg = 0;
    if (*s == '-') { neg = 1; ++s; }
    else if (*s == '+') { ++s; }
    if (*s < '0' || *s > '9') return fallback;
    {
        int32_t v = (int32_t)parse_u32_ascii(s, 0u);
        return neg ? -v : v;
    }
}

static int32_t parse_i32_clamped(const char *s, int32_t fallback, int32_t lo, int32_t hi)
{
    int32_t v = parse_i32_ascii(s, fallback);
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

static void ZF_COLD make_rcp_path(const char *lut_path, char out_path[52])
{
    uint32_t i = 0u, last_sep = 0u, last_dot = 0u;
    while (lut_path[i] != '\0' && i < 47u) {
        char c = lut_path[i];
        out_path[i] = c;
        if (c == '\\' || c == '/') last_sep = i + 1u;
        if (c == '.') last_dot = i;
        ++i;
    }
    if (last_dot >= last_sep && last_dot > 0u) i = last_dot;
    out_path[i++] = '.';
    out_path[i++] = 'r';
    out_path[i++] = 'c';
    out_path[i++] = 'p';
    out_path[i]   = '\0';
}

static int ZF_COLD load_slot_recipe_locked(ZfPluginState *st, const ZfLutSlot *slot)
{
    __attribute__((aligned(64))) uint8_t raw[384];
    char rcp_path[52];
    uint32_t got = 0u, pos = 0u;
    int fd, saw_magic = 0;
    uint32_t r_str = 100u, r_mist = 0u, r_grain = 0u, r_leak = 0u, r_date = 0u, r_wb_k = 0u;
    ZfLookTuning rt;

    if (!slot || !slot->valid) return 0;
    st->wb_r13.rcp_k = 0u;
    rt.recipe_mode = st->tuning.recipe_mode;
    tuning_reset_sliders(&rt);

    make_rcp_path(slot->path, rcp_path);
    fd = zf_open_ro(rcp_path);
    if (fd < 0) return 0;
    if (zf_file_read_dma(fd, raw, (uint32_t)(sizeof(raw) - 1u), &got) < 0 || got < 7u) {
        zf_close(fd);
        return 0;
    }
    zf_close(fd);
    raw[got] = 0u;

    while (pos < got) {
        char line[64];
        uint32_t n = 0u;
        while (pos < got && raw[pos] != '\n') {
            uint8_t c = raw[pos++];
            if (c != '\r' && n + 1u < sizeof(line)) line[n++] = (char)c;
        }
        if (pos < got && raw[pos] == '\n') pos++;
        line[n] = '\0';

        if (str_eq_prefix(line, "ZFRCP=1")) saw_magic = 1;
        else if (str_eq_prefix(line, "STRENGTH=")) { r_str = parse_u32_ascii(line + 9, 100u); if (r_str > 100u) r_str = 100u; }
        else if (str_eq_prefix(line, "MIST=")) { r_mist = parse_u32_ascii(line + 5, 0u); if (r_mist > ZF_PHOTO_FX_MIST_MAX) r_mist = 0u; }
        else if (str_eq_prefix(line, "GRAIN=")) { r_grain = parse_u32_ascii(line + 6, 0u); if (r_grain > 6u) r_grain = 0u; }
        else if (str_eq_prefix(line, "LEAK=")) { r_leak = parse_u32_ascii(line + 5, 0u); if (r_leak > ZF_PHOTO_FX_LEAK_MAX) r_leak = 0u; }
        else if (str_eq_prefix(line, "DATE=")) { r_date = parse_u32_ascii(line + 5, 0u); if (r_date > ZF_PHOTO_FX_DATE_MAX) r_date = 0u; }
        else if (str_eq_prefix(line, "HIGHLIGHT=")) rt.highlight = (int8_t)parse_i32_clamped(line + 10, 0, -2, 4);
        else if (str_eq_prefix(line, "SHADOW=")) rt.shadow = (int8_t)parse_i32_clamped(line + 7, 0, -2, 4);
        else if (str_eq_prefix(line, "COLOR=")) rt.color = (int8_t)parse_i32_clamped(line + 6, 0, -4, 4);
        else if (str_eq_prefix(line, "CHROME=")) rt.chrome = (uint8_t)parse_i32_clamped(line + 7, 0, 0, 2);
        else if (str_eq_prefix(line, "CHROME_BLUE=")) rt.chrome_blue = (uint8_t)parse_i32_clamped(line + 12, 0, 0, 2);
        else if (str_eq_prefix(line, "WB_RB=")) rt.wb_rb = (int8_t)parse_i32_clamped(line + 6, 0, -4, 4);
        else if (str_eq_prefix(line, "WB_GM=")) rt.wb_gm = (int8_t)parse_i32_clamped(line + 6, 0, -4, 4);
        else if (str_eq_prefix(line, "WB_K=")) {
            uint32_t kv = parse_u32_ascii(line + 5, 0u);
            r_wb_k = (kv >= ZF_WB_K_MIN && kv <= ZF_WB_K_MAX) ? kv : 0u;
        }
    }

    if (!saw_magic) return 0;

    /* V8.8.6 interlock sanitizer on loaded .rcp */
    if (st->lv_mode != ZFLUT_MODE_DUAL_HW && r_mist != 0u && r_grain != 0u) {
        r_grain = 0u;
    }
    if (r_grain != 0u && zf_photo_fx_native_grain_active() != 0u) {
        r_grain = 0u;
    }
    if (st->lv_mode != ZFLUT_MODE_DUAL_HW && ZF_PHOTO_FX_LEAK_IS_LV(r_leak)) {
        r_leak = ZF_PHOTO_FX_LEAK_BASE_TIER(r_leak);
    }

    st->strength_pct = r_str;
    zf_photo_fx_mist_set(r_mist);
    zf_photo_fx_grain_set(r_grain);
    zf_photo_fx_leak_set(r_leak);
    zf_photo_fx_date_set(r_date);
    zf_lut_sync_leak_picker_rows();
    st->tuning = rt;
    st->tuning_hash = zf_tuning_hash(&st->tuning);
    st->wb_r13.rcp_k = (uint16_t)r_wb_k;
    __atomic_store_n(&st->wb_r13.target_k, (uint16_t)r_wb_k, __ATOMIC_RELEASE);
    format_strength_strings(st);
    st->rcp_load_count = st->rcp_load_count + 1u;
    st->rcp_last_rc = 0;
    return 1;
}

static void ZF_COLD save_slot_recipe_locked(ZfPluginState *st, uint32_t slot_1based)
{
    __attribute__((aligned(64))) char buf[256];
    char rcp_path[52];
    uint32_t p = 0u, wrote = 0u;
    uint32_t m, g, lk, dt;
    int wrc;

    if (slot_1based == 0u || slot_1based > st->slot_count || !st->slots[slot_1based - 1u].valid) return;
    if (__atomic_load_n(&st->cfg_readonly, __ATOMIC_ACQUIRE) != 0u) return;

    m  = zf_photo_fx_mist_get();
    g  = zf_photo_fx_grain_get();
    lk = zf_photo_fx_leak_get();
    dt = zf_photo_fx_date_get();
    make_rcp_path(st->slots[slot_1based - 1u].path, rcp_path);

    if (st->strength_pct == 100u && m == 0u && g == 0u && lk == 0u && dt == 0u &&
        st->wb_r13.target_k == 0u && tuning_is_neutral(&st->tuning)) {
        if (st->active_slot_has_rcp) {
            (void)ZF_FILE_DELETE(rcp_path);
            st->active_slot_has_rcp = 0u;
            st->rcp_last_rc = 0;
        }
        return;
    }

    buf[0] = '\0';
    p = str_append(buf, p, sizeof(buf), "ZFRCP=1\nSTRENGTH=");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)st->strength_pct);
    p = str_append(buf, p, sizeof(buf), "\nGRAIN=");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)g);
    p = str_append(buf, p, sizeof(buf), "\nMIST=");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)m);
    p = str_append(buf, p, sizeof(buf), "\nLEAK=");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)lk);
    p = str_append(buf, p, sizeof(buf), "\nDATE=");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)dt);
    p = str_append(buf, p, sizeof(buf), "\nHIGHLIGHT=");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.highlight);
    p = str_append(buf, p, sizeof(buf), "\nSHADOW=");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.shadow);
    p = str_append(buf, p, sizeof(buf), "\nCOLOR=");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.color);
    p = str_append(buf, p, sizeof(buf), "\nCHROME=");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)st->tuning.chrome);
    p = str_append(buf, p, sizeof(buf), "\nCHROME_BLUE=");
    p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)st->tuning.chrome_blue);
    p = str_append(buf, p, sizeof(buf), "\nWB_RB=");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.wb_rb);
    p = str_append(buf, p, sizeof(buf), "\nWB_GM=");
    p = append_i32_dec(buf, p, sizeof(buf), (int32_t)st->tuning.wb_gm);
    if (st->wb_r13.target_k != 0u) {
        p = str_append(buf, p, sizeof(buf), "\nWB_K=");
        p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)st->wb_r13.target_k);
    }
    p = str_append(buf, p, sizeof(buf), "\n");

    wrc = zf_write_file(rcp_path, buf, p, &wrote, -51);
    if (wrc != 0) {
        st->rcp_last_rc = wrc;
        return;
    }
    st->active_slot_has_rcp = 1u;
    st->rcp_save_count = st->rcp_save_count + 1u;
    st->rcp_last_rc = 0;
}

static const char *path_basename_ci(const char *path)
{
    const char *base = path;
    while (*path) {
        if (*path == '\\' || *path == '/') {
            base = path + 1;
        }
        ++path;
    }
    return base;
}

static const uint16_t *slot_utf16_after_prefix(const uint16_t *u)
{
    const uint16_t *p = u;
    while (*p) {
        if (p[0] == (uint16_t)':' && p[1] == (uint16_t)' ') {
            return p + 2;
        }
        ++p;
    }
    return u;
}

/* Isolated noinline helper so raw[256] stays in low-DRAM stack for SDHCI ADMA2
 * and is freed before load_config_on_boot_locked calls select_slot_locked -> fitter. */
static int ZF_COLD read_and_parse_cfg_locked(ZfPluginState *st,
                                                               char want_path[48],
                                                               char want_label[32])
{
    __attribute__((aligned(64))) uint8_t raw[448];
    uint32_t got = 0u, p_idx, pos = 0u, i;
    int fd = -1;
    int saw_magic = 0;
    uint32_t want_str = 100u;
    uint32_t want_sc = ZFLUT_SHORTCUT_FN_DIAL;
    uint32_t want_lv = 0u;
    uint32_t want_ro = 0u;
    uint32_t want_mist = 0u;
    uint32_t want_grain = 0u;
    uint32_t want_leak = 0u;
    uint32_t want_date = 0u;
    uint32_t want_pc_ov = 0u, want_pc_id = ZF_PC_ID_STANDARD;
    uint32_t want_base_pc = ZFLUT_PC_BASE_NEUTRAL;
    int32_t  want_cont_q = 0, want_sat_q = 0, want_bri_q = 0;
    uint32_t want_pgam = ZFLUT_POST_GAMMA_DEFAULT;
    uint32_t want_rcp_mode = 1u;
    ZfLookTuning want_t;
    int saw_pc_save = 0;
    want_t.recipe_mode = 1u;
    tuning_reset_sliders(&want_t);

    want_path[0] = '\0';
    want_label[0] = '\0';

    for (p_idx = 0u; p_idx < 4u; ++p_idx) {
        fd = zf_open_ro(k_cfg_probe_paths[p_idx]);
        if (fd >= 0) {
            copy_str(st->cfg_path, sizeof(st->cfg_path), k_cfg_probe_paths[p_idx]);
            break;
        }
    }
    if (fd < 0) {
        st->cfg_last_rc = -1; /* No ZFLUT.CFG yet -> stay cleanly in OFF / defaults */
        return 0;
    }
    if (zf_file_read_dma(fd, raw, (uint32_t)(sizeof(raw) - 1u), &got) < 0 || got < 10u) {
        zf_close(fd);
        st->cfg_last_rc = -2;
        return 0;
    }
    zf_close(fd);
    raw[got] = 0u;

    while (pos < got) {
        char line[80];
        uint32_t n = 0u;
        while (pos < got && raw[pos] != '\n') {
            uint8_t c = raw[pos++];
            if (c != '\r' && n + 1u < sizeof(line)) line[n++] = (char)c;
        }
        if (pos < got && raw[pos] == '\n') pos++;
        line[n] = '\0';

        if (str_eq_prefix(line, "ZFLUTCFG=1")) {
            saw_magic = 1;
        } else if (str_eq_prefix(line, "PATH=")) {
            copy_str(want_path, 48u, line + 5);
        } else if (str_eq_prefix(line, "LABEL=")) {
            copy_str(want_label, 32u, line + 6);
        } else if (str_eq_prefix(line, "STRENGTH=")) {
            want_str = parse_u32_ascii(line + 9, 100u);
            if (want_str > 100u) want_str = 100u;
        } else if (str_eq_prefix(line, "SHORTCUT=")) {
            want_sc = parse_u32_ascii(line + 9, ZFLUT_SHORTCUT_FN_DIAL);
            if (want_sc >= ZFLUT_SHORTCUT_COUNT) want_sc = ZFLUT_SHORTCUT_FN_DIAL;
        } else if (str_eq_prefix(line, "LV_MODE=")) {
            want_lv = parse_u32_ascii(line + 8, 0u);
            if (want_lv > 3u) want_lv = 0u;
        } else if (str_eq_prefix(line, "READONLY=")) {
            want_ro = parse_u32_ascii(line + 9, 0u) ? 1u : 0u;
        } else if (str_eq_prefix(line, "MIST=")) {
            want_mist = parse_u32_ascii(line + 5, 0u);
            if (want_mist > ZF_PHOTO_FX_MIST_MAX) want_mist = 0u;
        } else if (str_eq_prefix(line, "GRAIN=")) {
            want_grain = parse_u32_ascii(line + 6, 0u);
            if (want_grain > 6u) want_grain = 0u;
        } else if (str_eq_prefix(line, "LEAK=")) {
            want_leak = parse_u32_ascii(line + 5, 0u);
            if (want_leak > ZF_PHOTO_FX_LEAK_MAX) want_leak = 0u;
        } else if (str_eq_prefix(line, "DATE=")) {
            (void)parse_u32_ascii(line + 5, 0u);
            want_date = 0u; /* V8.6.8: Date Stamp removed (delegated to zf-mods 48-date-stamp) */
        } else if (str_eq_prefix(line, "PCID_SAVE=")) {
            const char *q = line + 10;
            uint32_t vals[2] = { 0u, ZF_PC_ID_STANDARD };
            uint32_t vi;
            for (vi = 0u; vi < 2u; ++vi) {
                vals[vi] = parse_u32_ascii(q, vals[vi]);
                while (*q >= '0' && *q <= '9') ++q;
                if (*q == '/') ++q;
            }
            want_pc_ov = vals[0] ? 1u : 0u;
            want_pc_id = (vals[1] <= ZF_PC_ID_MAX) ? vals[1] : ZF_PC_ID_STANDARD;
            saw_pc_save = 1;
        } else if (str_eq_prefix(line, "PC_SAVE=")) {
            /* Legacy V8.0.1-V8.0.3 key stored White Balance props by mistake; intentionally ignored! */
        } else if (str_eq_prefix(line, "BASE_PC=")) {
            want_base_pc = parse_u32_ascii(line + 8, ZFLUT_PC_BASE_NEUTRAL);
            if (want_base_pc >= ZFLUT_PC_BASE_COUNT) want_base_pc = ZFLUT_PC_BASE_NEUTRAL;
        } else if (str_eq_prefix(line, "CONTRAST=")) {
            want_cont_q = parse_i32_ascii(line + 9, 0);
            if (want_cont_q < -12) want_cont_q = -12;
            if (want_cont_q > 12)  want_cont_q = 12;
        } else if (str_eq_prefix(line, "SATURATION=")) {
            want_sat_q = parse_i32_ascii(line + 11, 0);
            if (want_sat_q < -12) want_sat_q = -12;
            if (want_sat_q > 12)  want_sat_q = 12;
        } else if (str_eq_prefix(line, "BRIGHTNESS=")) {
            want_bri_q = parse_i32_ascii(line + 11, 0);
            if (want_bri_q < -6) want_bri_q = -6;
            if (want_bri_q > 6)  want_bri_q = 6;
        } else if (str_eq_prefix(line, "POST_GAMMA=")) {
            want_pgam = parse_u32_ascii(line + 11, ZFLUT_POST_GAMMA_DEFAULT);
            if (want_pgam >= ZFLUT_POST_GAMMA_COUNT) want_pgam = ZFLUT_POST_GAMMA_DEFAULT;
        } else if (str_eq_prefix(line, "RECIPE_MODE=")) {
            want_rcp_mode = parse_u32_ascii(line + 12, 1u) ? 1u : 0u;
        } else if (str_eq_prefix(line, "TUNING=")) {
            const char *q = line + 7;
            static const int8_t k_lo[7] = { -2, -2, -4, 0, 0, -4, -4 };
            static const int8_t k_hi[7] = {  4,  4,  4, 2, 2,  4,  4 };
            int32_t tv[7] = { 0, 0, 0, 0, 0, 0, 0 };
            uint32_t vi;
            for (vi = 0u; vi < 7u; ++vi) {
                tv[vi] = parse_i32_clamped(q, 0, (int32_t)k_lo[vi], (int32_t)k_hi[vi]);
                if (*q == '-' || *q == '+') ++q;
                while (*q >= '0' && *q <= '9') ++q;
                if (*q == '/') ++q;
            }
            want_t.highlight   = (int8_t)tv[0];
            want_t.shadow      = (int8_t)tv[1];
            want_t.color       = (int8_t)tv[2];
            want_t.chrome      = (uint8_t)tv[3];
            want_t.chrome_blue = (uint8_t)tv[4];
            want_t.wb_rb       = (int8_t)tv[5];
            want_t.wb_gm       = (int8_t)tv[6];
        }
    }

    if (!saw_magic) {
        st->cfg_last_rc = -3;
        return 0;
    }

    st->strength_pct = want_str;
    st->shortcut_mode = want_sc;
    st->lv_mode = want_lv;
    __atomic_store_n(&st->cfg_readonly, want_ro, __ATOMIC_RELEASE);
    /* V8.6.6 Option B boot sanitizer: Mode 0 (DUAL_HW) allows all FX;
     * Mode 1/2 (True 3D LUT) interlocks ONLY Mist <-> Grain (priority: Mist > Grain; Leak free). */
    if (want_lv != ZFLUT_MODE_DUAL_HW && want_mist != 0u && want_grain != 0u) {
        want_grain = 0u;
    }
    /* V8.6.9: Nikon Native Film Grain > Plugin Film Grain (all modes) */
    if (want_grain != 0u && zf_photo_fx_native_grain_active() != 0u) {
        want_grain = 0u;
    }
    /* V8.7.1: LV Light Leak preview is DUAL_HW-only; downgrade 5..8 -> 1..4 in True 3D modes. */
    if (want_lv != ZFLUT_MODE_DUAL_HW && ZF_PHOTO_FX_LEAK_IS_LV(want_leak)) {
        want_leak = ZF_PHOTO_FX_LEAK_BASE_TIER(want_leak);
    }
    zf_photo_fx_mist_set(want_mist);
    zf_photo_fx_grain_set(want_grain);
    zf_photo_fx_leak_set(want_leak);
    zf_photo_fx_date_set(want_date);
    zf_lut_sync_leak_picker_rows();
    if (saw_pc_save) {
        st->pc_override_active = want_pc_ov;
        st->saved_pc_id        = want_pc_id;
    }
    st->pc_base_preset = (uint8_t)want_base_pc;
    st->pc_contrast_q  = (int8_t)want_cont_q;
    st->pc_sat_q       = (int8_t)want_sat_q;
    st->pc_bright_q    = (int8_t)want_bri_q;
    __atomic_store_n(&st->post_gamma_idx, (uint8_t)want_pgam, __ATOMIC_RELEASE);
    rebuild_active_pc_recipe_locked(st);
    want_t.recipe_mode = (uint8_t)want_rcp_mode;
    st->tuning = want_t;
    st->tuning_hash = zf_tuning_hash(&st->tuning);
    format_strength_strings(st);
    format_tone_strings(st);
    zf_lut_tuning_format_all();

    /* Record restored snapshot into last_saved_cfg_v886 so we don't needlessly rewrite on boot */
    for (i = 0u; i < got && i + 1u < sizeof(st->last_saved_cfg_v886); ++i) {
        st->last_saved_cfg_v886[i] = (char)raw[i];
    }
    st->last_saved_cfg_v886[i] = '\0';
    return 1;
}

/* Build ZFLUT.CACHE path in the same directory as st->cfg_path (A:\LUT\ZFLUT.CACHE etc.). */
static void make_cache_path_from_cfg(const ZfPluginState *st, char out_path[48])
{
    uint32_t i = 0u, last_sep = 0u;
    const char *src = st->cfg_path;
    const char *name = "ZFLUT.CACHE";
    if (src[0] == '\0') {
        copy_str(out_path, 48u, "A:\\LUT\\ZFLUT.CACHE");
        return;
    }
    while (src[i] != '\0' && i + 1u < 48u) {
        out_path[i] = src[i];
        if (src[i] == '\\' || src[i] == '/') last_sep = i + 1u;
        ++i;
    }
    if (last_sep == 0u) {
        copy_str(out_path, 48u, "A:\\LUT\\ZFLUT.CACHE");
        return;
    }
    i = 0u;
    while (name[i] != '\0' && last_sep + i + 1u < 48u) {
        out_path[last_sep + i] = name[i];
        ++i;
    }
    out_path[last_sep + i] = '\0';
}

/* Isolated noinline streaming SD cache reader (one-sector low-DRAM bounce inside read_exact). */
static void __attribute__((noinline)) load_mipu_cache_from_card_locked(ZfPluginState *st)
{
    static const char *const k_cache_probe[4] = {
        "A:\\LUT\\ZFLUT.CACHE",
        "B:\\LUT\\ZFLUT.CACHE",
        "A:\\ZFLUT.CACHE",
        "B:\\ZFLUT.CACHE",
    };
    char derived[48];
    ZfCacheFileHeader hdr;
    int fd = -1;
    uint32_t i, n, max_lru = 0u, hcrc, pcrc;

    make_cache_path_from_cfg(st, derived);
    fd = zf_open_ro(derived);
    if (fd < 0) {
        for (i = 0u; i < 4u; ++i) {
            fd = zf_open_ro(k_cache_probe[i]);
            if (fd >= 0) break;
        }
    }
    if (fd < 0) {
        st->cache_last_rc = -1;
        return;
    }
    if (read_exact_at(fd, (uint8_t *)&hdr, (uint32_t)sizeof(hdr), 0u) != (int)sizeof(hdr)) {
        zf_close(fd);
        st->cache_last_rc = -2;
        return;
    }
    hcrc = hdr.header_crc;
    hdr.header_crc = 0u;
    if (hdr.magic != ZFLUT_CACHE_FILE_MAGIC ||
        hdr.version != ZFLUT_CACHE_FILE_VERSION ||
        hdr.entry_size != (uint32_t)sizeof(ZfMipuGradeCacheEntry) ||
        hdr.entry_count > ZFLUT_GRADE_CACHE_SLOTS ||
        crc32_ieee((const uint8_t *)&hdr, (uint32_t)sizeof(hdr)) != hcrc) {
        zf_close(fd);
        st->cache_last_rc = -3;
        return;
    }
    n = hdr.entry_count;
    if (n > 0u) {
        uint32_t pbytes = n * (uint32_t)sizeof(ZfMipuGradeCacheEntry);
        if (read_exact_at(fd, (uint8_t *)g_mipu_grade_cache, pbytes, (uint32_t)sizeof(hdr)) != (int)pbytes) {
            zf_close(fd);
            zero_u32((uint32_t *)g_mipu_grade_cache,
                     (uint32_t)(sizeof(g_mipu_grade_cache) / 4u));
            st->cache_last_rc = -4;
            return;
        }
        pcrc = crc32_ieee((const uint8_t *)g_mipu_grade_cache, pbytes);
        if (pcrc != hdr.payload_crc) {
            zf_close(fd);
            zero_u32((uint32_t *)g_mipu_grade_cache,
                     (uint32_t)(sizeof(g_mipu_grade_cache) / 4u));
            st->cache_last_rc = -5;
            return;
        }
    }
    zf_close(fd);

    for (i = 0u; i < n; ++i) {
        if (g_mipu_grade_cache[i].valid &&
            (g_mipu_grade_cache[i].grade.flags & ZF_MIPU_GRADE_VALID) != 0u &&
            g_mipu_grade_cache[i].content_fp != 0u &&
            g_mipu_grade_cache[i].strength_pct > 0u &&
            g_mipu_grade_cache[i].strength_pct <= 100u &&
            g_mipu_grade_cache[i].loaded_grid >= 2u &&
            g_mipu_grade_cache[i].loaded_grid <= Z8_GRID_MAX) {
            if (g_mipu_grade_cache[i].lru_stamp > max_lru) {
                max_lru = g_mipu_grade_cache[i].lru_stamp;
            }
        } else {
            g_mipu_grade_cache[i].valid = 0u;
        }
    }
    if (max_lru > 0x40000000u) {
        max_lru = 0u;
        for (i = 0u; i < n; ++i) {
            if (g_mipu_grade_cache[i].valid) {
                uint32_t s = (g_mipu_grade_cache[i].lru_stamp >> 1) + 1u;
                g_mipu_grade_cache[i].lru_stamp = s;
                if (s > max_lru) max_lru = s;
            }
        }
    }
    for (i = n; i < ZFLUT_GRADE_CACHE_SLOTS; ++i) {
        g_mipu_grade_cache[i].valid = 0u;
    }
    g_mipu_cache_clock = max_lru;
    st->cache_disk_loaded = n;
    st->cache_last_rc = 0;
}

/* Isolated noinline streaming SD cache writer using one-sector low-DRAM stack bounce for ADMA2. */
static void __attribute__((noinline)) save_mipu_cache_locked(ZfPluginState *st)
{
    __attribute__((aligned(64))) uint8_t bounce[ZFLUT_BOUNCE_BYTES];
    char path[48];
    ZfCacheFileHeader hdr;
    uint32_t i, j, valid_n = 0u, pcrc = 0xffffffffu, fill = 0u, wrote = 0u;
    int fd;

    if (__atomic_load_n(&st->cfg_readonly, __ATOMIC_ACQUIRE) != 0u) {
        st->cache_dirty = 0u;
        return;
    }
    resolve_cfg_path_locked(st);
    make_cache_path_from_cfg(st, path);

    for (i = 0u; i < ZFLUT_GRADE_CACHE_SLOTS; ++i) {
        const ZfMipuGradeCacheEntry *e = &g_mipu_grade_cache[i];
        if (e->valid && e->content_fp != 0u && (e->grade.flags & ZF_MIPU_GRADE_VALID) != 0u) {
            valid_n++;
            pcrc = crc32_update(pcrc, (const uint8_t *)e, (uint32_t)sizeof(ZfMipuGradeCacheEntry));
        }
    }

    hdr.magic       = ZFLUT_CACHE_FILE_MAGIC;
    hdr.version     = ZFLUT_CACHE_FILE_VERSION;
    hdr.entry_size  = (uint32_t)sizeof(ZfMipuGradeCacheEntry);
    hdr.entry_count = valid_n;
    hdr.payload_crc = ~pcrc;
    hdr.header_crc  = 0u;
    hdr.reserved[0] = 0u;
    hdr.reserved[1] = 0u;
    hdr.header_crc  = crc32_ieee((const uint8_t *)&hdr, (uint32_t)sizeof(hdr));

    (void)ZF_FILE_DELETE(path);
    fd = ZF_FILE_OPEN(path, 0x101u, 0x20u);
    if (fd < 0 && str_eq_prefix(path, "A:\\LUT\\")) {
        copy_str(path, sizeof(path), "A:\\ZFLUT.CACHE");
        (void)ZF_FILE_DELETE(path);
        fd = ZF_FILE_OPEN(path, 0x101u, 0x20u);
    } else if (fd < 0 && str_eq_prefix(path, "B:\\LUT\\")) {
        copy_str(path, sizeof(path), "B:\\ZFLUT.CACHE");
        (void)ZF_FILE_DELETE(path);
        fd = ZF_FILE_OPEN(path, 0x101u, 0x20u);
    }
    if (fd < 0) {
        st->cache_last_rc = fd;
        st->cache_dirty = 0u;
        return;
    }

    {
        const uint8_t *hp = (const uint8_t *)&hdr;
        for (j = 0u; j < (uint32_t)sizeof(hdr); ++j) {
            bounce[fill++] = hp[j];
        }
    }

    for (i = 0u; i < ZFLUT_GRADE_CACHE_SLOTS; ++i) {
        const ZfMipuGradeCacheEntry *e = &g_mipu_grade_cache[i];
        const uint8_t *ep;
        if (!(e->valid && e->content_fp != 0u && (e->grade.flags & ZF_MIPU_GRADE_VALID) != 0u)) {
            continue;
        }
        ep = (const uint8_t *)e;
        for (j = 0u; j < (uint32_t)sizeof(ZfMipuGradeCacheEntry); ++j) {
            bounce[fill++] = ep[j];
            if (fill == ZFLUT_BOUNCE_BYTES) {
                dcache_civac_range(bounce, ZFLUT_BOUNCE_BYTES);
                wrote = 0u;
                if (ZF_FILE_WRITE(fd, bounce, ZFLUT_BOUNCE_BYTES, &wrote) < 0 ||
                    wrote != ZFLUT_BOUNCE_BYTES) {
                    zf_close(fd);
                    (void)ZF_FILE_DELETE(path);
                    st->cache_last_rc = -12;
                    st->cache_dirty = 0u;
                    return;
                }
                fill = 0u;
            }
        }
    }
    if (fill > 0u) {
        dcache_civac_range(bounce, (fill + 63u) & ~63u);
        wrote = 0u;
        if (ZF_FILE_WRITE(fd, bounce, fill, &wrote) < 0 || wrote != fill) {
            zf_close(fd);
            (void)ZF_FILE_DELETE(path);
            st->cache_last_rc = -12;
            st->cache_dirty = 0u;
            return;
        }
    }
    zf_close(fd);
    st->cache_disk_saved = valid_n;
    st->cache_last_rc = 0;
    st->cache_dirty = 0u;
}

/* Probe SD card for ZFLUT.CFG at plugin boot; if valid, restore strength, shortcut, LV mode, and active LUT! */
static void load_config_on_boot_locked(ZfPluginState *st)
{
    uint32_t i;
    char want_path[48];
    char want_label[32];
    volatile ZfPhotoFxState *fx = zf_photo_fx_state();
    int have_cfg;

    if (fx->magic == ZF_PHOTO_FX_MAGIC) {
        __atomic_store_n(&fx->lv_warmup, 60u, __ATOMIC_RELEASE);
    }
    have_cfg = read_and_parse_cfg_locked(st, want_path, want_label);

    load_mipu_cache_from_card_locked(st);
    if (!have_cfg) {
        if (fx->magic == ZF_PHOTO_FX_MAGIC) {
            __atomic_store_n(&fx->lv_warmup, 0u, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&st->cfg_loaded, 1u, __ATOMIC_RELEASE);
        return;
    }

    if (want_path[0] != '\0' && !str_eq_ci(want_path, "OFF")) {
        uint32_t matched_slot = 0u;
        if (!st->scan_attempted) {
            (void)scan_cards_locked(st);
        }
        /* Stage 1: Exact path match (fast path) */
        for (i = 0u; i < st->slot_count; ++i) {
            if (str_eq_ci(st->slots[i].path, want_path)) {
                matched_slot = i + 1u;
                break;
            }
        }
        /* Stage 2: Basename match (handles A:\ <-> B:\ drive swaps) */
        if (matched_slot == 0u) {
            const char *want_base = path_basename_ci(want_path);
            if (want_base[0] != '\0') {
                for (i = 0u; i < st->slot_count; ++i) {
                    if (str_eq_ci(path_basename_ci(st->slots[i].path), want_base)) {
                        matched_slot = i + 1u;
                        break;
                    }
                }
            }
        }
        /* Stage 3: LABEL fallback (handles FAT32 8.3 short alias <-> exFAT LFN seamlessly) */
        if (matched_slot == 0u && want_label[0] != '\0') {
            uint16_t want_u16[32];
            (void)utf8_to_utf16_chars(want_u16, 28u, want_label);
            sanitize_menu_utf16(want_u16, 28u);
            for (i = 0u; i < st->slot_count; ++i) {
                if (str_eq_ci(st->slots[i].label, want_label) ||
                    cmp_u16_ci(slot_utf16_after_prefix(st->slots[i].utf16), want_u16) == 0) {
                    matched_slot = i + 1u;
                    break;
                }
            }
        }
        if (matched_slot != 0u) {
            (void)select_slot_locked(st, matched_slot);
        }
    }

    if (st->active_slot > 0u || st->pc_override_active) {
        __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
    }
    if (st->active_slot > 0u) {
        sync_mipu_from_state(st);
    }
    update_summary_label(st);
    st->cfg_restored = 1u;
    st->cfg_last_rc = 0;
    st->cfg_dirty = 0u;
    if (fx->magic == ZF_PHOTO_FX_MAGIC) {
        uint32_t settle = (st->active_slot > 0u || fx->mist_mode != 0u ||
                           fx->grain_mode != 0u || fx->leak_mode != 0u) ? 6u : 0u;
        zf_photo_fx_invalidate_lv_pair();
        __atomic_store_n(&fx->lv_warmup, settle, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&st->cfg_loaded, 1u, __ATOMIC_RELEASE);
}

void zf_lut_save_config_now(void)
{
    ZfPluginState *st = zf_lut_state();
    if (!try_lock_loader(st)) { mark_cfg_dirty_debounced(st); return; }
    save_config_locked(st);
    unlock_loader(st);
}

void zf_lut_save_cache_now(void)
{
    ZfPluginState *st = zf_lut_state();
    if (!try_lock_loader(st)) return;
    if (st->cache_dirty) {
        save_mipu_cache_locked(st);
    }
    unlock_loader(st);
}

uint32_t __attribute__((noinline)) zf_append_u64_dec(char *dst, uint32_t pos, uint32_t cap, uint64_t v)
{
    char tmp[24];
    uint32_t n = 0u;
    if (pos + 1u >= cap) return pos;
    if (v == 0ull) {
        dst[pos++] = '0';
        dst[pos] = '\0';
        return pos;
    }
    while (v > 0ull && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10ull));
        v /= 10ull;
    }
    while (n > 0u && pos + 1u < cap) {
        dst[pos++] = tmp[--n];
    }
    dst[pos] = '\0';
    return pos;
}

static uint32_t __attribute__((noinline)) append_u64_hex(char *dst, uint32_t pos, uint32_t cap, uint64_t v)
{
    static const char k_hex[] = "0123456789abcdef";
    char tmp[20];
    uint32_t n = 0u;
    pos = str_append(dst, pos, cap, "0x");
    if (pos + 1u >= cap) return pos;
    if (v == 0ull) {
        dst[pos++] = '0';
        dst[pos] = '\0';
        return pos;
    }
    while (v > 0ull && n < sizeof(tmp)) {
        tmp[n++] = k_hex[v & 0xfu];
        v >>= 4;
    }
    while (n > 0u && pos + 1u < cap) {
        dst[pos++] = tmp[--n];
    }
    dst[pos] = '\0';
    return pos;
}

#define ZF_WB_DIAG_R13 1
#if !ZF_WB_DIAG_R13
static uint64_t cycles_to_us(uint64_t cyc, uint64_t freq)
{
    if (freq == 0ull) return 0ull;
    return (cyc / freq) * 1000000ull + ((cyc % freq) * 1000000ull) / freq;
}

#endif
static uint32_t __attribute__((noinline)) append_i32_dec(char *dst, uint32_t pos, uint32_t cap, int32_t v);

static uint32_t __attribute__((noinline)) mini_fmt(char *buf, uint32_t cap, const char *fmt, const uint64_t *args)
{
    uint32_t pos = 0u, ai = 0u;
    while (*fmt && pos + 1u < cap) {
        if (*fmt == '%' && fmt[1]) {
            char sp = fmt[1];
            fmt += 2;
            if (sp == 's') {
                pos = str_append(buf, pos, cap, (const char *)(uintptr_t)args[ai++]);
            } else if (sp == 'u') {
                pos = append_u64_dec(buf, pos, cap, args[ai++]);
            } else if (sp == 'd') {
                pos = append_i32_dec(buf, pos, cap, (int32_t)args[ai++]);
            } else if (sp == 'x') {
                pos = append_u64_hex(buf, pos, cap, args[ai++]);
            } else {
                buf[pos++] = sp;
            }
        } else {
            buf[pos++] = *fmt++;
        }
    }
    if (cap) buf[pos] = '\0';
    return pos;
}

static uint32_t __attribute__((noinline)) append_i32_dec(char *dst, uint32_t pos, uint32_t cap, int32_t v)
{
    if (v < 0) {
        if (pos + 1u < cap) {
            dst[pos++] = '-';
            dst[pos] = '\0';
        }
        return append_u64_dec(dst, pos, cap, (uint64_t)(0u - (uint32_t)v));
    }
    return append_u64_dec(dst, pos, cap, (uint64_t)(uint32_t)v);
}

#if ZF_WB_DIAG_R13
/* R14: manual WB14 diagnostic exporter (read-only on camera properties; preserves WB12/WB13 logs). */
int32_t ZF_COLD zf_lut_export_diag_log(void)
{
    ZfPluginState *st = zf_lut_state();
    const ZfStubState *stub = zf_stub_state();
    __attribute__((aligned(64))) char buf[256];
    char path[] = "A:\\LUT\\WB14_00.LOG";
    uint64_t args[22];
    uint32_t n, p, wrote = 0u;
    int rc = -41;

    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return -1;
    if (fw_prop_get(ZF_PROP_SHOOT_MODE) || fw_prop_get(ZF_PROP_BW_MODE)) goto done;
    if (st->cfg_path[0] == 'B' || stub->loaded_path[0] == 'B') path[0] = 'B';
    for (n = st->diag_export_count; n < 100u; ++n) {
        path[12] = (char)('0' + n / 10u);
        path[13] = (char)('0' + n % 10u);
        int fd = zf_open_ro(path);
        if (fd < 0) break;
        zf_close(fd);
    }
    if (n == 100u) goto done;
    args[0] = fw_prop_get(ZF_PROP_WB_MODE);
    args[1] = fw_prop_get(ZF_PROP_WB_AUTO);
    args[2] = fw_prop_get(ZF_PROP_WB_SUB510);
    args[3] = fw_prop_get(ZF_PROP_WB_KELVIN);
    if (args[0] != fw_prop_get(ZF_PROP_WB_MODE) || args[3] != fw_prop_get(ZF_PROP_WB_KELVIN)) goto done;
    args[4]  = st->wb_r13.saved;
    args[5]  = st->wb_r13.orig_mode;
    args[6]  = st->wb_r13.orig_auto;
    args[7]  = st->wb_r13.orig_k;
    args[8]  = st->wb_r13.target_k;
    args[9]  = st->wb_r13.applied_k;
    args[10] = st->wb_r13.rb_mode;
    args[11] = st->wb_r13.rb_auto;
    args[12] = st->wb_r13.rb_k;
    args[13] = st->wb_r13.applied;
    args[14] = st->wb_r13.locked;
    args[15] = st->wb_r13.changed_mask;
    args[16] = st->wb_r13.last_op;
    args[17] = st->wb_r13.last_rc;
    args[18] = st->wb_r13.apply_count;
    args[19] = st->wb_r13.restore_count;
    args[20] = st->wb_r13.skip_count;
    args[21] = st->wb_r13.error_count;
    p = mini_fmt(buf, sizeof(buf),
        "ZF_WB_R14=1\n"
        "LIVE=%u/%u/%u/%u\n"
        "ORIG=%u/%u/%u/%u\n"
        "TGT=%u/%u\n"
        "RB=%u/%u/%u\n"
        "STATE=%u/%u/%u/%u/%u\n"
        "CNT=%u/%u/%u/%u\n",
        args);
    if (!p || p >= sizeof(buf) - 1u) goto done;
    /* Create once. Never use zf_write_file here: it deletes before opening. */
    dcache_civac_range(buf, sizeof(buf));
    int fd = ZF_FILE_OPEN(path, 0x101u, 0x20u);
    if (fd < 0) goto done;
    rc = (ZF_FILE_WRITE(fd, buf, p, &wrote) < 0 || wrote != p) ? -42 : 0;
    zf_close(fd);
    if (!rc) st->diag_export_count = n + 1u;
done:
    copy_str(st->diag_path, sizeof(st->diag_path), path);
    st->diag_last_rc = rc;
    st->diag_last_bytes = wrote;
    st->diag_export_state = rc ? 2u : 1u;
    unlock_loader(st);
    return rc;
}
#else
static uint32_t read_vol_u32_le(const volatile uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t read_vol_u64_le(const volatile uint8_t *p)
{
    return (uint64_t)read_vol_u32_le(p) | ((uint64_t)read_vol_u32_le(p + 4u) << 32);
}

static uint32_t __attribute__((noinline)) append_cpxs_vec6(char *dst, uint32_t pos, uint32_t cap,
                                                           const int16_t v[6])
{
    uint32_t r;
    for (r = 0u; r < 6u; ++r) {
        if (r != 0u) pos = str_append(dst, pos, cap, ",");
        pos = append_i32_dec(dst, pos, cap, (int32_t)v[r]);
    }
    return pos;
}

static uint32_t __attribute__((noinline)) append_cpxs_sec(char *dst, uint32_t pos, uint32_t cap,
                                                          const volatile int16_t tbl[6][32], uint32_t sec)
{
    int16_t tmp[6];
    uint32_t r;
    for (r = 0u; r < 6u; ++r) tmp[r] = tbl[r][sec];
    return append_cpxs_vec6(dst, pos, cap, tmp);
}

static uint32_t __attribute__((noinline)) append_rgb_triple(char *dst, uint32_t pos, uint32_t cap,
                                                            uint32_t a, uint32_t b, uint32_t c)
{
    pos = append_u64_dec(dst, pos, cap, (uint64_t)a);
    pos = str_append(dst, pos, cap, "/");
    pos = append_u64_dec(dst, pos, cap, (uint64_t)b);
    pos = str_append(dst, pos, cap, "/");
    return append_u64_dec(dst, pos, cap, (uint64_t)c);
}

static uint32_t __attribute__((noinline)) append_u16_list(char *dst, uint32_t pos, uint32_t cap,
                                                          const volatile uint16_t *arr, uint32_t n)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (i != 0u) pos = str_append(dst, pos, cap, ",");
        pos = append_u64_dec(dst, pos, cap, (uint64_t)arr[i]);
    }
    return pos;
}

/* On-demand diagnostic report export -> A:\LUT\ZFLUT.LOG / B:\LUT\ZFLUT.LOG (zero background writes!). */
int32_t ZF_COLD zf_lut_export_diag_log(void)
{
    static const char k_diag_fmt[] =
        "ZFLUT_DIAG=1\nBUILD=%s\nPLUGIN_VER=%u\nSTUB_PATH=%s\nPLUGIN_BASE=%x"
        "\nIMAGE_EXEC_BSS=%u/%u/%u\nMMU_TTBR0=%x\nL3_CNT=%u\nL3_PA0=%x\nL3_PA1=%x"
        "\nWX_REARM=%u\nESC=%u\nSLOTS=%u\nACTIVE=%u\nACTIVE_PATH=%s"
        "\nGRID=%u\nSTRENGTH=%u\nSHORTCUT=%u\nLV_MODE=%u"
        "\nALLOC_LUT=%x\nALLOC_LV=%x\nALLOC_TYPE=%x\nCFG_PATH=%s"
        "\nCFG_SAVES=%u\nEXFAT_SKIP_NONASCII=%u"
        "\nHITS_151=%u/%u\nHITS_JPEG=%u/%u/%u/%u/%u\nHITS_LV=%u/%u/%u/%u"
        "\nLV_GEOM=%ux%u\nLV_FMT=%u\nDEDUP_LOCK=%u"
        "\nCNTFRQ_HZ=%u\nLV_LAST_US=%u\nLV_MAX_US=%u"
        "\nJPEG_LAST_US=%u\nJPEG_MAX_US=%u\nJPEG_FULL_LAST_US=%u\nJPEG_FULL_MAX_US=%u"
        "\nALLOC_LV1=%x\nALLOC_STATS=%u/%u\nLV_UNITS=%u(%ux%u)/%u(%ux%u)"
        "\nREADONLY=%u\nCFG_WR_BLOCKED=%u\nSHUTTER_DEFER=%u"
        "\nEDITION=%s\nPHOTO_ROWS=%u\nPICKER_PID=%x\nSTR_CHAIN=%x"
        "\nLV_LAST_Y=%x\nLV_LAST_UV=%x\nLV_STRIDES=%u/%u"
        "\nSTUB_E1=%x\nSTUB_E2=%x\nSTUB_MMU_RC=%x"
        "\nLOAD_RC=%x\nSWAP_CNT=%u\nJPEG_INV_RC=%u\nJPEG_DESC=%u/%u/%ux%u/%u/%u\nJPEG_YUV=%x/%x"
        "\nTEXT_PAR=%x\nJPEG_PAR=%x\nLV_CIVAC_US=%u\nLV_DEDUP=%u\nLV_BAKE=%u"
        "\nHITS_MIPU=%u\nMIPU_ACTIVE=%u\nMIPU_LV=%u/%u/%u/%u/%u"
        "\nMIPU_STILL=%u/%u/%u/%u/%u/%u/%u/%u/%u/%u\nMIPU_FIT_US=%u"
        "\nMIPU_SLOTS=%u/%u/%u/%u/%u/%u/%u/%u/%u\nMIPU_DBG=%u/%u/%u/%u/%x/%x"
        "\nMIPU_XRAY=%x/%u/%x/%x/%x\nMIPU_M1=%x/%u/%x/%u\n";
    ZfPluginState *st = zf_lut_state();
    const ZfStubState *stub = zf_stub_state();
    volatile const ZfMipuRam *mr = zf_mipu_ram();
    __attribute__((aligned(64))) char buf[3584];
    const char *primary_path = "A:\\ZFLUT.LOG";
    const char *fallback_path = "A:\\ZFLUT.LOG";
    const char *chosen_path;
    const char *act_path;
    uint32_t p = 0u, wrote = 0u;
    uint64_t freq;
    int fd;

    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return -1;
    resolve_cfg_path_locked(st);
    freq = st->cntfrq_hz;
    act_path = (st->active_slot > 0u && st->active_slot <= st->slot_count &&
                st->slots[st->active_slot - 1u].valid)
                   ? st->slots[st->active_slot - 1u].path : "OFF";

    {
        typedef struct { uint16_t off; uint8_t kind; } DiagField;
        enum {
            DF_STUB_U32 = 0, DF_STUB_U64, DF_STUB_STR,
            DF_ST_U32, DF_ST_U64, DF_ST_STR, DF_ST_US, DF_MIPU_U32, DF_MIPU_U64, DF_EXTRA
        };
        #define D_SB32(f) { (uint16_t)__builtin_offsetof(ZfStubState, f), DF_STUB_U32 }
        #define D_SB64(f) { (uint16_t)__builtin_offsetof(ZfStubState, f), DF_STUB_U64 }
        #define D_SBS(f)  { (uint16_t)__builtin_offsetof(ZfStubState, f), DF_STUB_STR }
        #define D_ST32(f) { (uint16_t)__builtin_offsetof(ZfPluginState, f), DF_ST_U32 }
        #define D_ST64(f) { (uint16_t)__builtin_offsetof(ZfPluginState, f), DF_ST_U64 }
        #define D_STS(f)  { (uint16_t)__builtin_offsetof(ZfPluginState, f), DF_ST_STR }
        #define D_US(f)   { (uint16_t)__builtin_offsetof(ZfPluginState, f), DF_ST_US }
        #define D_MP32(f) { (uint16_t)__builtin_offsetof(ZfMipuRam, f), DF_MIPU_U32 }
        #define D_MP64(f) { (uint16_t)__builtin_offsetof(ZfMipuRam, f), DF_MIPU_U64 }
        #define D_EX(i)   { (uint16_t)(i), DF_EXTRA }
        static const DiagField k_diag_desc[] = {
            D_SBS(build_tag),
            D_SB32(plugin_version),
            D_SBS(loaded_path),
            D_SB64(plugin_base),
            D_SB32(image_bytes),
            D_SB32(exec_bytes),
            D_SB32(bss_bytes),
            D_SB64(mapped_ttbr0),
            D_SB32(l3_count),
            D_SB64(l3_pas[0]),
            D_SB64(l3_pas[1]),
            D_SB32(wx_rearm_count),
            D_SB32(escape_held),
            D_ST32(slot_count),
            D_ST32(active_slot),
            D_EX(0),
            D_ST32(loaded_grid),
            D_ST32(strength_pct),
            D_ST32(shortcut_mode),
            D_ST32(lv_mode),
            D_ST64(owned_buf_ptr),
            D_ST64(lv_buf_ptr),
            D_ST32(alloc_type_used),
            D_STS(cfg_path),
            D_ST32(cfg_save_count),
            D_ST32(exfat_nonascii_skipped),
            D_ST32(hits_151_still),
            D_ST32(hits_151_other),
            D_ST32(hits_jpeg_total),
            D_ST32(hits_graded),
            D_ST32(hits_dedup_skip),
            D_ST32(hits_bypass),
            D_ST32(hits_invalid),
            D_ST32(hits_lv_calls),
            D_ST32(hits_lv_graded),
            D_ST32(hits_lv_bypass),
            D_ST32(hits_lv_invalid),
            D_ST32(lv_last_w),
            D_ST32(lv_last_h),
            D_ST32(lv_last_fmt),
            D_ST32(dedup_lock),
            D_ST64(cntfrq_hz),
            D_US(lv_last_cycles),
            D_US(lv_max_cycles),
            D_US(jpeg_last_cycles),
            D_US(jpeg_max_cycles),
            D_US(jpeg_full_last_cycles),
            D_US(jpeg_full_max_cycles),
            D_ST64(lv_buf1_ptr),
            D_ST32(lut_alloc_count),
            D_ST32(lut_inplace_reuse_count),
            D_ST32(lv_unit_hits[0]),
            D_ST32(lv_unit_w[0]),
            D_ST32(lv_unit_h[0]),
            D_ST32(lv_unit_hits[1]),
            D_ST32(lv_unit_w[1]),
            D_ST32(lv_unit_h[1]),
            D_ST32(cfg_readonly),
            D_ST32(cfg_write_blocked_count),
            D_ST32(cfg_shutter_defer_count),
            D_EX(1),
            D_EX(2),
            D_ST32(picker_pid_used),
            D_SB64(str_chain_va),
            D_ST64(lv_last_y),
            D_ST64(lv_last_uv),
            D_ST32(lv_last_ys),
            D_ST32(lv_last_cs),
            D_SB64(dbg_e1),
            D_SB64(dbg_e2),
            D_SB32(mmu_rc),
            D_ST32(load_rc),
            D_ST32(swap_count),
            D_ST32(last_invalid_rc),
            D_ST32(jpeg_last_fmt),
            D_ST32(jpeg_last_lay),
            D_ST32(jpeg_last_w),
            D_ST32(jpeg_last_h),
            D_ST32(jpeg_last_ys),
            D_ST32(jpeg_last_us),
            D_ST64(jpeg_last_y),
            D_ST64(jpeg_last_uv),
            D_ST64(text_par),
            D_ST64(jpeg_alias_par),
            D_US(lv_civac_cycles),
            D_ST32(hits_lv_dedup),
            D_ST32(lv_bake_count),
            D_SB32(hits_mipu_calls),
            D_MP32(active),
            D_MP32(lv_s0_inject_count),
            D_MP32(lv_s1_apply_count),
            D_MP32(lv_s2_apply_count),
            D_MP32(lv_restore_count),
            D_MP32(lv_is_photo),
            D_MP32(still_s0_inject_count),
            D_MP32(still_fe_s1_hits),
            D_MP32(still_fe_s2_hits),
            D_MP32(still_be_s1_hits),
            D_MP32(still_be_s2_hits),
            D_MP32(still_s1_apply_count),
            D_MP32(still_s2_apply_count),
            D_MP32(still_restore_count),
            D_MP32(still_bypass_count),
            D_MP32(still_last_heif),
            D_US(mipu_fit_last_cycles),
            D_MP32(slot_hits[0]),
            D_MP32(slot_hits[1]),
            D_MP32(slot_hits[2]),
            D_MP32(slot_hits[3]),
            D_MP32(slot_hits[4]),
            D_MP32(slot_hits[5]),
            D_MP32(slot_hits[6]),
            D_MP32(slot_hits[7]),
            D_MP32(slot_hits[8]),
            D_MP32(lv_mode_raw),
            D_MP32(last_disp_va),
            D_EX(3),
            D_ST32(hits_input_total),
            D_ST32(raw_prev_btn0),
            D_ST32(raw_prev_btn1),
            D_MP32(lv_modes_seen),
            D_MP32(still_s0_fail),
            D_MP64(still_s0_r),
            D_MP64(still_s0_m),
            D_MP64(still_s2_out),
            D_MP32(lv_m1_diag),
            D_MP32(lv_m1_r0sum),
            D_MP32(still_m1_diag),
            D_MP32(still_m1_r0sum),
        };
        #undef D_SB32
        #undef D_SB64
        #undef D_SBS
        #undef D_ST32
        #undef D_ST64
        #undef D_STS
        #undef D_US
        #undef D_MP32
        #undef D_MP64
        #undef D_EX
        _Static_assert(sizeof(k_diag_desc) / sizeof(k_diag_desc[0]) == 129u, "diag desc count");

        const uint16_t *ui_page = (const uint16_t *)ZF_GET_UI_PAGE();
        uint64_t extra[4] = {
            (uint64_t)(uintptr_t)act_path,
            (uint64_t)(uintptr_t)(st->edition_is_zfmods ? "ZFMODS" : "STOCK"),
            (uint64_t)(st->orig_photo_row_count + 1u),
            (uint64_t)(ui_page ? ui_page[0] : 0xffffu),
        };
        const uint8_t *sb_b = (const uint8_t *)stub;
        const uint8_t *st_b = (const uint8_t *)st;
        volatile const uint8_t *mp_b = (volatile const uint8_t *)mr;
        uint64_t a[129];
        uint32_t i;
        for (i = 0u; i < 129u; ++i) {
            uint16_t off = k_diag_desc[i].off;
            switch (k_diag_desc[i].kind) {
            case DF_STUB_U32: a[i] = *(const uint32_t *)(sb_b + off); break;
            case DF_STUB_U64: a[i] = *(const uint64_t *)(sb_b + off); break;
            case DF_STUB_STR: a[i] = (uint64_t)(uintptr_t)(sb_b + off); break;
            case DF_ST_U32:   a[i] = *(const uint32_t *)(st_b + off); break;
            case DF_ST_U64:   a[i] = *(const uint64_t *)(st_b + off); break;
            case DF_ST_STR:   a[i] = (uint64_t)(uintptr_t)(st_b + off); break;
            case DF_ST_US:    a[i] = cycles_to_us(*(const uint64_t *)(st_b + off), freq); break;
            case DF_MIPU_U32: a[i] = *(volatile const uint32_t *)(mp_b + off); break;
            case DF_MIPU_U64: a[i] = *(volatile const uint64_t *)(mp_b + off); break;
            default:          a[i] = extra[off]; break;
            }
        }
        p = mini_fmt(buf, sizeof(buf), k_diag_fmt, a);
    }

    /* V7.0.4 MIPU live-RAM X-ray telemetry (grade / stock / written s2_col / saved Stage-0 recipe) */
    {
        uint32_t i;
        volatile const ZfMipuGrade *mg = &mr->grade_slots[mr->grade_active_idx & 1u];
        p = str_append(buf, p, sizeof(buf), "MIPU_GRADE=");
        p = append_u64_hex(buf, p, sizeof(buf), (uint64_t)mg->flags);
        p = str_append(buf, p, sizeof(buf), " CMAT=");
        for (i = 0u; i < 9u; ++i) {
            if (i != 0u) p = str_append(buf, p, sizeof(buf), (i == 3u || i == 6u) ? ";" : ",");
            p = append_i32_dec(buf, p, sizeof(buf), (int32_t)mg->cmat[i]);
        }
        p = str_append(buf, p, sizeof(buf), "\nMIPU_GRGB_R=");
        for (i = 0u; i < 5u; ++i) {
            if (i != 0u) p = str_append(buf, p, sizeof(buf), ",");
            p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)mg->rgb65[0][i * 16u]);
        }
        p = str_append(buf, p, sizeof(buf), " G=");
        for (i = 0u; i < 5u; ++i) {
            if (i != 0u) p = str_append(buf, p, sizeof(buf), ",");
            p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)mg->rgb65[1][i * 16u]);
        }
        p = str_append(buf, p, sizeof(buf), " B=");
        for (i = 0u; i < 5u; ++i) {
            if (i != 0u) p = str_append(buf, p, sizeof(buf), ",");
            p = append_u64_dec(buf, p, sizeof(buf), (uint64_t)mg->rgb65[2][i * 16u]);
        }
        p = str_append(buf, p, sizeof(buf), "\nMIPU_GCPXS=S0:");
        p = append_cpxs_sec(buf, p, sizeof(buf), mg->cpxs, 0u);
        p = str_append(buf, p, sizeof(buf), " S11:");
        p = append_cpxs_sec(buf, p, sizeof(buf), mg->cpxs, 11u);

        p = str_append(buf, p, sizeof(buf), "\nMIPU_STILL_STK=");
        p = append_u64_hex(buf, p, sizeof(buf), (uint64_t)mr->still_apply_flags);
        p = str_append(buf, p, sizeof(buf), " R:");
        p = append_rgb_triple(buf, p, sizeof(buf), mr->still_pipe.stock_rgb65[0][0],
                              mr->still_pipe.stock_rgb65[0][32], mr->still_pipe.stock_rgb65[0][64]);
        p = str_append(buf, p, sizeof(buf), " G:");
        p = append_rgb_triple(buf, p, sizeof(buf), mr->still_pipe.stock_rgb65[1][0],
                              mr->still_pipe.stock_rgb65[1][32], mr->still_pipe.stock_rgb65[1][64]);
        p = str_append(buf, p, sizeof(buf), " B:");
        p = append_rgb_triple(buf, p, sizeof(buf), mr->still_pipe.stock_rgb65[2][0],
                              mr->still_pipe.stock_rgb65[2][32], mr->still_pipe.stock_rgb65[2][64]);
        p = str_append(buf, p, sizeof(buf), " S0:");
        p = append_cpxs_sec(buf, p, sizeof(buf), mr->still_pipe.stock_cpxs, 0u);
        p = str_append(buf, p, sizeof(buf), " S11:");
        p = append_cpxs_sec(buf, p, sizeof(buf), mr->still_pipe.stock_cpxs, 11u);

        {
            int16_t s0[6], s11[6];
            for (i = 0u; i < 6u; ++i) {
                s0[i]  = mr->still_out_cpxs_s0[i];
                s11[i] = mr->still_out_cpxs_s11[i];
            }
            p = str_append(buf, p, sizeof(buf), "\nMIPU_STILL_OUT=RGB0:");
            p = append_rgb_triple(buf, p, sizeof(buf),
                                  mr->still_out_rgb0 & 0xffffu,
                                  mr->still_out_rgb0 >> 16,
                                  mr->still_out_rgb0b_32r & 0xffffu);
            p = str_append(buf, p, sizeof(buf), " RGB32:");
            p = append_rgb_triple(buf, p, sizeof(buf),
                                  mr->still_out_rgb0b_32r >> 16,
                                  mr->still_out_rgb32gb & 0xffffu,
                                  mr->still_out_rgb32gb >> 16);
            p = str_append(buf, p, sizeof(buf), " S0:");
            p = append_cpxs_vec6(buf, p, sizeof(buf), s0);
            p = str_append(buf, p, sizeof(buf), " S11:");
            p = append_cpxs_vec6(buf, p, sizeof(buf), s11);
        }

        p = str_append(buf, p, sizeof(buf), "\nMIPU_LV_STK=");
        p = append_u64_hex(buf, p, sizeof(buf), (uint64_t)mr->lv_apply_flags);
        p = str_append(buf, p, sizeof(buf), " R:");
        p = append_rgb_triple(buf, p, sizeof(buf), mr->lv_pipe.stock_rgb65[0][0],
                              mr->lv_pipe.stock_rgb65[0][32], mr->lv_pipe.stock_rgb65[0][64]);
        p = str_append(buf, p, sizeof(buf), " G:");
        p = append_rgb_triple(buf, p, sizeof(buf), mr->lv_pipe.stock_rgb65[1][0],
                              mr->lv_pipe.stock_rgb65[1][32], mr->lv_pipe.stock_rgb65[1][64]);
        p = str_append(buf, p, sizeof(buf), " B:");
        p = append_rgb_triple(buf, p, sizeof(buf), mr->lv_pipe.stock_rgb65[2][0],
                              mr->lv_pipe.stock_rgb65[2][32], mr->lv_pipe.stock_rgb65[2][64]);
        p = str_append(buf, p, sizeof(buf), " S0:");
        p = append_cpxs_sec(buf, p, sizeof(buf), mr->lv_pipe.stock_cpxs, 0u);

        {
            const volatile uint8_t *ps = mr->still_s0_saved_recipe;
            const volatile uint8_t *pl = mr->lv_s0_saved_recipe;
            static const char k_diag_fmt2[] =
                "\nMIPU_PC_STILL=N:%x F14:%x P20:%x/%x/%x/%x ID:%x ROM:%x CURV:%x EXT:%x"
                "\nMIPU_PC_LV=N:%x F14:%x ID:%x ROM:%x CURV:%x"
                "\nMIPU_ISO=%x\nMIPU_S2FLG=%x\nMIPU_OUT5_R=";
            uint64_t a2[17] = {
                read_vol_u64_le(ps + 0x00u), (uint64_t)read_vol_u32_le(ps + 0x14u),
                (uint64_t)read_vol_u32_le(ps + 0x20u), (uint64_t)read_vol_u32_le(ps + 0x24u),
                (uint64_t)read_vol_u32_le(ps + 0x28u), (uint64_t)read_vol_u32_le(ps + 0x2cu),
                (uint64_t)read_vol_u32_le(ps + 0x110u), read_vol_u64_le(ps + 0x118u),
                read_vol_u64_le(ps + 0x120u), (uint64_t)read_vol_u32_le(ps + 0x12cu),
                read_vol_u64_le(pl + 0x00u), (uint64_t)read_vol_u32_le(pl + 0x14u),
                (uint64_t)read_vol_u32_le(pl + 0x110u), read_vol_u64_le(pl + 0x118u),
                read_vol_u64_le(pl + 0x120u),
                (uint64_t)mr->iso_mask, (uint64_t)mr->still_s2_flg_bits,
            };
            p += mini_fmt(buf + p, (uint32_t)sizeof(buf) - p, k_diag_fmt2, a2);
            p = append_u16_list(buf, p, sizeof(buf), mr->still_out_r5, 5u);
            p = str_append(buf, p, sizeof(buf), " G=");
            p = append_u16_list(buf, p, sizeof(buf), mr->still_out_g5, 5u);
            p = str_append(buf, p, sizeof(buf), " B=");
            p = append_u16_list(buf, p, sizeof(buf), mr->still_out_b5, 5u);
            p = str_append(buf, p, sizeof(buf), "\nMIPU_SAT65=");
            p = append_u16_list(buf, p, sizeof(buf), mr->still_sat65, 5u);
            p = str_append(buf, p, sizeof(buf), "\nMIPU_R15=");
            p = append_u16_list(buf, p, sizeof(buf), mr->still_r15, 5u);
            p = str_append(buf, p, sizeof(buf), "\nMIPU_T1=");
            p = append_u16_list(buf, p, sizeof(buf), mr->still_t1, 6u);
            p = str_append(buf, p, sizeof(buf), "\nMIPU_T2=");
            p = append_u16_list(buf, p, sizeof(buf), mr->still_t2, 6u);
            {
                static const char k_diag_fmt3[] =
                    "\nMIPU_LV_INIT=%u/%x/%u/%u/%u/%u/%u/%u\nMIPU_LV_SAT65=";
                uint64_t a3[8] = {
                    mr->lv_init_reset_count, mr->lv_s2_flg_bits,
                    mr->lv_static_hw_flush_count, mr->lv_irq_flush_count,
                    mr->lv_pre_flush_count, mr->lv_fallback_flush_count,
                    mr->lv_upload_hook_attached, mr->lv_upload_hook_hits,
                };
                p += mini_fmt(buf + p, (uint32_t)sizeof(buf) - p, k_diag_fmt3, a3);
            }
            p = append_u16_list(buf, p, sizeof(buf), mr->lv_sat65, 5u);
            p = str_append(buf, p, sizeof(buf), "\nMIPU_LV_R15=");
            p = append_u16_list(buf, p, sizeof(buf), mr->lv_r15, 5u);
            p = str_append(buf, p, sizeof(buf), "\nMIPU_LV_T1=");
            p = append_u16_list(buf, p, sizeof(buf), mr->lv_t1, 6u);
            p = str_append(buf, p, sizeof(buf), "\nMIPU_LV_T2=");
            p = append_u16_list(buf, p, sizeof(buf), mr->lv_t2, 6u);
        }
        {
            volatile const ZfPhotoFxState *fx = zf_photo_fx_state();
            volatile const ZfLvPipeCache *lc = zf_lv_pipe_cache();
            const ZfPluginSync *sy = zf_sync();
            static const char k_diag_fmt4[] =
                "\nHUD_OSD=%u/%u/%u/%u/%x"
                "\nOSD_HW=%x/%x/%x/%x/%u/%u/%u/%x/%x/%x"
                "\nOSD_STAT=%u/%u/%u/%u/%x/%x/%x/%x"
                "\nPNG_SVC=%u/%u/%u/%u/%u"
                "\nPHOTO_FX=%u/%u/%u/%u/%u"
                "\nLV_PIPE=%u/%u/%u/%u/%x/%x"
                "\nFX_US=%u/%u/%u/%u/%u"
                "\nFX_HUD=%u/%u/%u/%x"
                "\nFX_BYP=%x"
                "\nFX_SP=%u/%u/%u/%u/%u"
                "\nFILM=L%u/D%u/RTC=%u_%u"
                "\nFX_TRC=";
            static const char k_diag_fmt5[] =
                "\nPC_LOCK=%u/%u/%u/%u/%u/%u/%u"
                "\nMIPU_CACHE=%u/%u/%u/%u/%u/%d"
                "\nLV3D=%u/%u/%u/%u/%u/%u/%ux%u/%u"
                "\nBURST=%u/%u/%u/%u/%u/%u/%u/%u/%u"
                "\nLV_DIAG=%u/%u/%u/%x/S%u:%u"
                "\nSTILL_FX_US=%u/%u/%u/%u/%u"
                "\nJ_ENG=%u/%u/%u/%u"
                "\nV860=%u/%u/%x/%u"
                "\nTONE=%u/%d/%d/%d/%u"
                "\nSHUTTER=%u/%u/%u/%u/%u/%u/%u/%u/%x\n";
            uint64_t a4[] = {
                st->hits_osd_drawn, st->last_lv_invalid_rc, st->osd_ttl, st->osd_disp_sel, st->osd_mmio_va,
                st->osd_hw_wh, st->osd_hw_str, st->osd_hw_astr, st->osd_hw_en,
                st->osd_sys_fmt, st->osd_cm_fmt, st->osd_sys_subm, st->osd_hw_fb, st->osd_hw_a, st->osd_sys_fb,
                st->osd_redraw_cnt, st->osd_flip_cnt, st->osd_sent_miss_cnt, st->osd_pool_cnt,
                st->osd_alias_par, st->osd_p3_ctrl, st->osd_p3_cfg, st->osd_p3_en,
                sy->png_before_calls, sy->png_matched_calls, sy->png_paired_after, sy->png_replaced_calls, sy->png_overflow_skips,
                fx->mist_mode, fx->grain_mode, fx->processed_frames, fx->skipped_frames, fx->hsfc_bypasses,
                fx->lv_frames, fx->lv_delayed, fx->lv_fallbacks, lc->frame_seq, st->mist_pid_used, st->grain_pid_used,
                cycles_to_us(fx->lv_last_cycles, freq), cycles_to_us(fx->lv_max_cycles, freq),
                fx->osd_pre_flips, fx->badge.last_y, fx->badge.pre_paints,
                fx->gfx_cb_hits, fx->vsync_cb_hits, fx->vsync_heal_hits, fx->last_hud_diag,
                lc->last_bypass_reason,
                st->fx_sp_calls, st->fx_sp_catches, st->fx_disp_unhide_catches, st->fx_dma_clobbers, fx->prev_plus1_bridges,
                fx->leak_mode, fx->date_mode, fx->last_rtc_ymd, fx->last_rtc_hm,
            };
            uint64_t a5[] = {
                st->pc_override_active, st->saved_pc_id, st->last_live_pc_id, fw_prop_get(ZF_PROP_PC_PHOTO),
                st->imenu_lut_launches,
                *(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA,
                *(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA,
                st->mipu_cache_hits, st->mipu_cache_misses, st->cube_decimated_count,
                st->cache_disk_loaded, st->cache_disk_saved, (uint64_t)(uint32_t)st->cache_last_rc,
                sy->lv3d_active, sy->lv3d_gen, cycles_to_us(st->lv3d_bake_last_cycles, freq),
                st->lv3d_frames, cycles_to_us(st->lv3d_last_cycles, freq), cycles_to_us(st->lv3d_max_cycles, freq),
                st->lv3d_last_geom & 0xffffu, st->lv3d_last_geom >> 16, st->lv3d_last_fmt,
                sy->lv3d_ready, sy->still_lut_done, sy->still_fx_done, sy->burst_fast_lut_hits,
                sy->burst_fx_shed_hits, sy->burst_fast_grain_hits, sy->still_151_seq,
                sy->burst_cache_fallback_hits, sy->dedup_wait_hits,
                fx->s14_total, fx->s14_bypasses, fx->lv_leak_builds, fx->lv_leak_seed,
                st->lv_shadow_slot_count, fx->shadow_grades,
                st->still_fx_last_us, st->still_fx_max_us, st->still_leak_last_us, st->still_grain_last_us,
                (uint64_t)((st->still_sc0_ptr != (uint8_t *)0) + (st->still_sc1_ptr != (uint8_t *)0)),
                st->jpeg0_full_hits, st->jpeg0_full_max_us, st->jpeg1_full_hits, st->jpeg1_full_max_us,
                st->s33_still_hits, st->fused_still_hits, st->dczid_el0, (uint64_t)(ZFLUT_ALLOC_BYTES / 1024u),
                st->pc_base_preset,
                (uint64_t)(uint32_t)(int32_t)st->pc_contrast_q,
                (uint64_t)(uint32_t)(int32_t)st->pc_sat_q,
                (uint64_t)(uint32_t)(int32_t)st->pc_bright_q,
                st->post_gamma_idx,
                *(const volatile uint32_t *)(uintptr_t)ZF_RELEASE_MODE_VA,
                *(const volatile uint32_t *)(uintptr_t)ZF_RELEASE_SELFTIMER_VA,
                *(const volatile uint32_t *)(uintptr_t)ZF_RELEASE_CONT_SUB_VA,
                st->shutter_guard_last_policy,
                st->shutter_guard_cuts,
                st->shutter_guard_pulses,
                st->shutter_cb_set,
                st->shutter_cb_clr,
                st->shutter_cb_last_held,
            };
            p += mini_fmt(buf + p, (uint32_t)sizeof(buf) - p, k_diag_fmt4, a4);
            {
                uint32_t wr = st->fx_trace_wr;
                uint32_t cnt = (wr < 8u) ? wr : 8u;
                uint32_t ti;
                for (ti = 0u; ti < cnt; ++ti) {
                    uint32_t idx = (wr - cnt + ti) & 15u;
                    uint32_t meta = st->fx_trace[idx].meta;
                    char tc = (char)(meta & 0xffu);
                    char tag_str[2];
                    uint64_t at[4];
                    if (ti != 0u) p = str_append(buf, p, sizeof(buf), " ");
                    tag_str[0] = (tc >= 32 && tc < 127) ? tc : '?';
                    tag_str[1] = '\0';
                    at[0] = (uint64_t)(uintptr_t)tag_str;
                    at[1] = (uint64_t)st->fx_trace[idx].ms;
                    at[2] = (uint64_t)(meta >> 8);
                    at[3] = (uint64_t)(st->fx_trace[idx].y_pa_lo & 0xffffffu);
                    p += mini_fmt(buf + p, (uint32_t)sizeof(buf) - p, "%s@%u:%x:%x", at);
                }
            }
            p += mini_fmt(buf + p, (uint32_t)sizeof(buf) - p, k_diag_fmt5, a5);
        }
    }

    {
        static const char *const k_log_p[2][2] = {
            { "A:\\ZFLUT.LOG", "A:\\LUT\\ZFLUT.LOG" },
            { "B:\\ZFLUT.LOG", "B:\\LUT\\ZFLUT.LOG" },
        };
        uint32_t drv = (st->cfg_path[0] == 'B' || stub->loaded_path[0] == 'B') ? 1u : 0u;
        uint32_t has_lut = (str_eq_prefix(st->cfg_path + 1, ":\\LUT\\") ||
                            str_eq_prefix(stub->loaded_path + 1, ":\\LUT\\")) ? 1u : 0u;
        primary_path = k_log_p[drv][has_lut];
        fallback_path = k_log_p[drv][0];
    }

    chosen_path = primary_path;
    fd = zf_write_file(chosen_path, buf, p, &wrote, -41);
    if (fd != 0 && fd != -41 && fallback_path != primary_path) {
        chosen_path = fallback_path;
        fd = zf_write_file(chosen_path, buf, p, &wrote, -41);
    }
    copy_str(st->diag_path, sizeof(st->diag_path), chosen_path);
    st->diag_last_rc = fd;
    st->diag_last_bytes = wrote;
    if (fd != 0) {
        st->diag_export_state = 2u;
        unlock_loader(st);
        return fd;
    }
    st->diag_export_state = 1u;
    st->diag_export_count = st->diag_export_count + 1u;
    unlock_loader(st);
    return 0;
}

#endif

static void mark_cfg_dirty_debounced(ZfPluginState *st)
{
    if (__atomic_load_n(&st->cfg_readonly, __ATOMIC_ACQUIRE) != 0u) {
        st->cfg_write_blocked_count = st->cfg_write_blocked_count + 1u;
        return;
    }
    __atomic_store_n(&st->cfg_save_delay, 18u, __ATOMIC_RELEASE);
    __atomic_store_n(&st->cfg_dirty, 1u, __ATOMIC_RELEASE);
}

void zf_lut_mark_cfg_dirty(void)
{
    mark_cfg_dirty_debounced(zf_lut_state());
}

void zf_lut_mark_rcp_dirty(void)
{
    zf_lut_state()->rcp_dirty = 1u;
}

static int ZF_COLD rebake_tuning_locked(ZfPluginState *st)
{
    Z8Cube *work;
    const Z8Cube *base;
    st->tuning_hash = zf_tuning_hash(&st->tuning);
    if (st->active_slot == 0u) return 0;
    if (!st->owned_buf_ptr || st->cube_buf_slot != st->active_slot) {
        return select_slot_core_locked(st, st->active_slot, 0);
    }
    work = (Z8Cube *)st->owned_buf_ptr;
    base = (const Z8Cube *)(st->owned_buf_ptr + ZFLUT_BASE_CUBE_OFFSET);
    z8_ctl_reconfigure_begin(&zf_sync()->ctl);
    zf_apply_tuning_to_cube(work, base, &st->tuning);
    invalidate_s33_cache(st->cache);
    if (st->lv_mode != ZFLUT_MODE_DUAL_HW && st->strength_pct > 0u) {
        bake_lv3d_lut_locked(st, work, st->strength_pct);
    }
    z8_ctl_reconfigure_end(&zf_sync()->ctl);

    if (!lv_mode_needs_mipu_grade(st->lv_mode)) {
        g_mipu_grade.flags = 0u;
        sync_mipu_from_state(st);
    } else {
        uint32_t hit_grid = 0u;
        const ZfMipuGrade *hit = (st->strength_pct > 0u)
            ? mipu_cache_lookup_locked(st, st->active_slot, st->strength_pct, &hit_grid)
            : (const ZfMipuGrade *)0;
        if (hit) {
            g_mipu_grade = *hit;
            st->mipu_fit_last_cycles = 0ull;
            st->mipu_cache_hits = st->mipu_cache_hits + 1u;
        } else {
            if (st->strength_pct > 0u) st->mipu_cache_misses = st->mipu_cache_misses + 1u;
            fit_mipu_grade_locked(st, work, st->owned_buf_ptr, st->strength_pct);
            mipu_cache_store_locked(st, st->active_slot, st->strength_pct, st->loaded_grid, &g_mipu_grade);
        }
        sync_mipu_from_state(st);
    }
    zf_photo_fx_invalidate_lv_pair();
    return 0;
}

enum {
    ZF_WB_OP_NONE = 0,
    ZF_WB_OP_APPLY = 1,
    ZF_WB_OP_RESTORE = 2,
    ZF_WB_OP_SKIP = 3
};

enum {
    ZF_WB_RC_OK = 0,
    ZF_WB_RC_ALREADY = 1,
    ZF_WB_RC_MANUAL_KEEP = 2,
    ZF_WB_RC_PARTIAL_RB = 3,
    ZF_WB_RC_ERR_UNSTABLE = 4,
    ZF_WB_RC_ERR_INVALID = 5,
    ZF_WB_RC_ERR_SET_MODE = 6,
    ZF_WB_RC_ERR_SET_K = 7,
    ZF_WB_RC_ERR_VERIFY = 8,
    ZF_WB_RC_ERR_RESTORE = 9,
    ZF_WB_RC_SKIP_GUARD = 10,
    ZF_WB_RC_SKIP_LOCKED = 11
};

static uint32_t ZF_COLD wb_r13_want_k(const ZfPluginState *st)
{
    uint32_t k;
    if (st->tuning.recipe_mode == 0u ||
        st->active_slot == 0u || st->active_slot > st->slot_count ||
        !st->slots[st->active_slot - 1u].valid) {
        return 0u;
    }
    k = (uint32_t)st->wb_r13.target_k;
    return (k >= ZF_WB_K_MIN && k <= ZF_WB_K_MAX) ? k : 0u;
}

static int ZF_COLD wb_r13_shutter_busy(const ZfPluginState *st)
{
    const ZfPluginSync *sy = zf_sync();
    return (__atomic_load_n(&sy->still_in_flight, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&st->shutter_quiet_frames, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&sy->shutter_inh_want, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&sy->shutter_inh_applied, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&sy->shutter_phys_sw2, __ATOMIC_ACQUIRE) != 0u) ? 1 : 0;
}

static int ZF_COLD wb_r13_photo_color(void)
{
    if (*(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA != 0u ||
        *(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA != 0u) {
        return 0;
    }
    return (fw_prop_get(ZF_PROP_SHOOT_MODE) == 0u &&
            fw_prop_get(ZF_PROP_BW_MODE) == 0u) ? 1 : 0;
}

static int ZF_COLD wb_r13_read_consistent(uint32_t *m, uint32_t *a, uint32_t *k)
{
    uint32_t m1 = fw_prop_get(ZF_PROP_WB_MODE);
    uint32_t a1 = fw_prop_get(ZF_PROP_WB_AUTO);
    uint32_t k1 = fw_prop_get(ZF_PROP_WB_KELVIN);
    if (fw_prop_get(ZF_PROP_WB_MODE) != m1 ||
        fw_prop_get(ZF_PROP_WB_KELVIN) != k1) {
        return 0;
    }
    *m = m1;
    *a = a1;
    *k = k1;
    return 1;
}

static int ZF_COLD wb_r13_valid(uint32_t m, uint32_t a, uint32_t k)
{
    return (m <= ZF_WB_MODE_MAX && a <= ZF_WB_AUTO_MAX &&
            k >= ZF_WB_K_MIN && k <= ZF_WB_K_MAX) ? 1 : 0;
}

static void ZF_COLD wb_r13_sample_rb(ZfPluginState *st)
{
    st->wb_r13.rb_mode = fw_prop_get(ZF_PROP_WB_MODE);
    st->wb_r13.rb_auto = fw_prop_get(ZF_PROP_WB_AUTO);
    st->wb_r13.rb_k    = fw_prop_get(ZF_PROP_WB_KELVIN);
}

/* R14: general per-LUT native WB Kelvin override & restore.
 * Called ONLY under loader_lock from normal task contexts (Release worker / UI menu).
 * Never called from boot, rescan, Fn open, LV tick, ISR, or capture paths. */
static void ZF_COLD wb_r13_sync_locked(ZfPluginState *st, int allow_apply)
{
    uint32_t want_k = wb_r13_want_k(st);

    if ((!want_k && !st->wb_r13.applied) || (want_k && !allow_apply && !st->wb_r13.applied)) {
        return;
    }
    if (want_k && st->wb_r13.applied && st->wb_r13.applied_k == want_k) {
        st->wb_r13.skip_count = st->wb_r13.skip_count + 1u;
        return;
    }
    if (want_k && !allow_apply) {
        return;
    }
    if (st->wb_r13.locked) {
        st->wb_r13.last_op = ZF_WB_OP_SKIP;
        st->wb_r13.last_rc = ZF_WB_RC_SKIP_LOCKED;
        st->wb_r13.skip_count = st->wb_r13.skip_count + 1u;
        return;
    }
    if (wb_r13_shutter_busy(st) || !wb_r13_photo_color()) {
        st->wb_r13.last_op = ZF_WB_OP_SKIP;
        st->wb_r13.last_rc = ZF_WB_RC_SKIP_GUARD;
        st->wb_r13.skip_count = st->wb_r13.skip_count + 1u;
        return;
    }

    if (want_k) {
        uint32_t cur_m = 0u, cur_a = 0u, cur_k = 0u;
        uint32_t m_rb, k_rb;
        uint8_t chg = 0u;

        if (!wb_r13_read_consistent(&cur_m, &cur_a, &cur_k)) {
            st->wb_r13.locked = 1u;
            st->wb_r13.last_op = ZF_WB_OP_APPLY;
            st->wb_r13.last_rc = ZF_WB_RC_ERR_UNSTABLE;
            st->wb_r13.error_count = st->wb_r13.error_count + 1u;
            return;
        }
        if (!wb_r13_valid(cur_m, cur_a, cur_k)) {
            st->wb_r13.rb_mode = cur_m;
            st->wb_r13.rb_auto = cur_a;
            st->wb_r13.rb_k    = cur_k;
            st->wb_r13.locked = 1u;
            st->wb_r13.last_op = ZF_WB_OP_APPLY;
            st->wb_r13.last_rc = ZF_WB_RC_ERR_INVALID;
            st->wb_r13.error_count = st->wb_r13.error_count + 1u;
            return;
        }
        if (!st->wb_r13.saved) {
            st->wb_r13.orig_mode = cur_m;
            st->wb_r13.orig_auto = cur_a;
            st->wb_r13.orig_k    = cur_k;
            st->wb_r13.saved     = 1u;
            st->wb_r13.changed_mask = 0u;
        }
        if (cur_m == ZF_WB_MODE_KELVIN && cur_k == want_k) {
            st->wb_r13.rb_mode = cur_m;
            st->wb_r13.rb_auto = cur_a;
            st->wb_r13.rb_k    = cur_k;
            st->wb_r13.applied = 1u;
            st->wb_r13.applied_k = (uint16_t)want_k;
            st->wb_r13.last_op = ZF_WB_OP_APPLY;
            st->wb_r13.last_rc = st->wb_r13.changed_mask ? ZF_WB_RC_OK : ZF_WB_RC_ALREADY;
            st->wb_r13.apply_count = st->wb_r13.apply_count + 1u;
            return;
        }
        if (cur_m != ZF_WB_MODE_KELVIN) {
            uint32_t ok = fw_prop_set(ZF_PROP_WB_MODE, ZF_WB_MODE_KELVIN);
            m_rb = fw_prop_get(ZF_PROP_WB_MODE);
            if (!ok || m_rb != ZF_WB_MODE_KELVIN) {
                if (m_rb != cur_m) {
                    (void)fw_prop_set(ZF_PROP_WB_MODE, cur_m);
                }
                wb_r13_sample_rb(st);
                if (!st->wb_r13.applied) {
                    st->wb_r13.saved = 0u;
                    st->wb_r13.changed_mask = 0u;
                }
                st->wb_r13.locked = 1u;
                st->wb_r13.last_op = ZF_WB_OP_APPLY;
                st->wb_r13.last_rc = ZF_WB_RC_ERR_SET_MODE;
                st->wb_r13.error_count = st->wb_r13.error_count + 1u;
                return;
            }
            chg |= ZF_WB_CHG_MODE;
        }
        if (cur_k != want_k) {
            uint32_t ok = fw_prop_set(ZF_PROP_WB_KELVIN, want_k);
            k_rb = fw_prop_get(ZF_PROP_WB_KELVIN);
            m_rb = fw_prop_get(ZF_PROP_WB_MODE);
            if (!ok || k_rb != want_k || m_rb != ZF_WB_MODE_KELVIN) {
                if (k_rb != cur_k) {
                    (void)fw_prop_set(ZF_PROP_WB_KELVIN, cur_k);
                }
                if ((chg & ZF_WB_CHG_MODE) != 0u || m_rb != cur_m) {
                    (void)fw_prop_set(ZF_PROP_WB_MODE, cur_m);
                }
                if (cur_m == ZF_WB_MODE_AUTO && fw_prop_get(ZF_PROP_WB_AUTO) != cur_a) {
                    (void)fw_prop_set(ZF_PROP_WB_AUTO, cur_a);
                }
                wb_r13_sample_rb(st);
                if (!st->wb_r13.applied) {
                    st->wb_r13.saved = 0u;
                    st->wb_r13.changed_mask = 0u;
                }
                st->wb_r13.locked = 1u;
                st->wb_r13.last_op = ZF_WB_OP_APPLY;
                st->wb_r13.last_rc = ZF_WB_RC_PARTIAL_RB;
                st->wb_r13.error_count = st->wb_r13.error_count + 1u;
                return;
            }
            chg |= ZF_WB_CHG_KELVIN;
        }
        wb_r13_sample_rb(st);
        if (st->wb_r13.rb_mode != ZF_WB_MODE_KELVIN || st->wb_r13.rb_k != want_k) {
            if ((chg & ZF_WB_CHG_KELVIN) != 0u) {
                (void)fw_prop_set(ZF_PROP_WB_KELVIN, cur_k);
            }
            if ((chg & ZF_WB_CHG_MODE) != 0u) {
                (void)fw_prop_set(ZF_PROP_WB_MODE, cur_m);
            }
            wb_r13_sample_rb(st);
            if (!st->wb_r13.applied) {
                st->wb_r13.saved = 0u;
                st->wb_r13.changed_mask = 0u;
            }
            st->wb_r13.locked = 1u;
            st->wb_r13.last_op = ZF_WB_OP_APPLY;
            st->wb_r13.last_rc = ZF_WB_RC_ERR_VERIFY;
            st->wb_r13.error_count = st->wb_r13.error_count + 1u;
            return;
        }
        st->wb_r13.changed_mask |= chg;
        st->wb_r13.applied = 1u;
        st->wb_r13.applied_k = (uint16_t)want_k;
        st->wb_r13.last_op = ZF_WB_OP_APPLY;
        st->wb_r13.last_rc = ZF_WB_RC_OK;
        st->wb_r13.apply_count = st->wb_r13.apply_count + 1u;
        return;
    }

    /* Restore path (!want_k && st->wb_r13.applied) */
    {
        uint32_t now_m = 0u, now_a = 0u, now_k = 0u;
        int do_k, do_m, skip_k_same, partial_manual;

        if (!st->wb_r13.saved) {
            st->wb_r13.applied = 0u;
            st->wb_r13.applied_k = 0u;
            return;
        }
        if (st->wb_r13.changed_mask == 0u) {
            wb_r13_sample_rb(st);
            st->wb_r13.applied = 0u;
            st->wb_r13.applied_k = 0u;
            st->wb_r13.saved = 0u;
            st->wb_r13.last_op = ZF_WB_OP_RESTORE;
            st->wb_r13.last_rc = ZF_WB_RC_ALREADY;
            st->wb_r13.restore_count = st->wb_r13.restore_count + 1u;
            return;
        }
        if (!wb_r13_read_consistent(&now_m, &now_a, &now_k)) {
            st->wb_r13.locked = 1u;
            st->wb_r13.last_op = ZF_WB_OP_RESTORE;
            st->wb_r13.last_rc = ZF_WB_RC_ERR_UNSTABLE;
            st->wb_r13.error_count = st->wb_r13.error_count + 1u;
            return;
        }
        if (now_m == ZF_WB_MODE_KELVIN && now_k != st->wb_r13.applied_k) {
            st->wb_r13.rb_mode = now_m;
            st->wb_r13.rb_auto = now_a;
            st->wb_r13.rb_k    = now_k;
            st->wb_r13.applied = 0u;
            st->wb_r13.applied_k = 0u;
            st->wb_r13.saved = 0u;
            st->wb_r13.changed_mask = 0u;
            st->wb_r13.last_op = ZF_WB_OP_RESTORE;
            st->wb_r13.last_rc = ZF_WB_RC_MANUAL_KEEP;
            st->wb_r13.restore_count = st->wb_r13.restore_count + 1u;
            return;
        }
        skip_k_same = (now_k == st->wb_r13.orig_k) ? 1 : 0;
        do_k = ((st->wb_r13.changed_mask & ZF_WB_CHG_KELVIN) != 0u &&
                now_k == st->wb_r13.applied_k && !skip_k_same) ? 1 : 0;
        do_m = ((st->wb_r13.changed_mask & ZF_WB_CHG_MODE) != 0u &&
                now_m == ZF_WB_MODE_KELVIN) ? 1 : 0;
        if (!do_k && !do_m) {
            int already = (skip_k_same &&
                ((st->wb_r13.changed_mask & ZF_WB_CHG_MODE) == 0u || now_m == st->wb_r13.orig_mode)) ? 1 : 0;
            st->wb_r13.rb_mode = now_m;
            st->wb_r13.rb_auto = now_a;
            st->wb_r13.rb_k    = now_k;
            st->wb_r13.applied = 0u;
            st->wb_r13.applied_k = 0u;
            st->wb_r13.saved = 0u;
            st->wb_r13.changed_mask = 0u;
            st->wb_r13.last_op = ZF_WB_OP_RESTORE;
            st->wb_r13.last_rc = already ? ZF_WB_RC_ALREADY : ZF_WB_RC_MANUAL_KEEP;
            st->wb_r13.restore_count = st->wb_r13.restore_count + 1u;
            return;
        }
        if (do_k) {
            int ok = (fw_prop_set(ZF_PROP_WB_KELVIN, st->wb_r13.orig_k) &&
                      fw_prop_get(ZF_PROP_WB_KELVIN) == st->wb_r13.orig_k) ? 1 : 0;
            if (!do_m && fw_prop_get(ZF_PROP_WB_MODE) != now_m) {
                if (!fw_prop_set(ZF_PROP_WB_MODE, now_m) ||
                    fw_prop_get(ZF_PROP_WB_MODE) != now_m) {
                    ok = 0;
                }
            }
            if (!ok) {
                wb_r13_sample_rb(st);
                st->wb_r13.locked = 1u;
                st->wb_r13.last_op = ZF_WB_OP_RESTORE;
                st->wb_r13.last_rc = ZF_WB_RC_ERR_RESTORE;
                st->wb_r13.error_count = st->wb_r13.error_count + 1u;
                return;
            }
        }
        if (do_m) {
            int ok = (fw_prop_set(ZF_PROP_WB_MODE, st->wb_r13.orig_mode) &&
                      fw_prop_get(ZF_PROP_WB_MODE) == st->wb_r13.orig_mode) ? 1 : 0;
            if (ok && st->wb_r13.orig_mode == ZF_WB_MODE_AUTO &&
                now_a == st->wb_r13.orig_auto &&
                fw_prop_get(ZF_PROP_WB_AUTO) != st->wb_r13.orig_auto) {
                ok = (fw_prop_set(ZF_PROP_WB_AUTO, st->wb_r13.orig_auto) &&
                      fw_prop_get(ZF_PROP_WB_AUTO) == st->wb_r13.orig_auto) ? 1 : 0;
            }
            if (!ok) {
                wb_r13_sample_rb(st);
                st->wb_r13.locked = 1u;
                st->wb_r13.last_op = ZF_WB_OP_RESTORE;
                st->wb_r13.last_rc = ZF_WB_RC_ERR_RESTORE;
                st->wb_r13.error_count = st->wb_r13.error_count + 1u;
                return;
            }
        }
        wb_r13_sample_rb(st);
        if ((do_k && st->wb_r13.rb_k != st->wb_r13.orig_k) ||
            (do_m && st->wb_r13.rb_mode != st->wb_r13.orig_mode) ||
            (do_m && st->wb_r13.orig_mode == ZF_WB_MODE_AUTO &&
             now_a == st->wb_r13.orig_auto && st->wb_r13.rb_auto != st->wb_r13.orig_auto)) {
            st->wb_r13.locked = 1u;
            st->wb_r13.last_op = ZF_WB_OP_RESTORE;
            st->wb_r13.last_rc = ZF_WB_RC_ERR_RESTORE;
            st->wb_r13.error_count = st->wb_r13.error_count + 1u;
            return;
        }
        partial_manual = ((st->wb_r13.changed_mask & ZF_WB_CHG_MODE) != 0u && !do_m) ? 1 : 0;
        st->wb_r13.applied = 0u;
        st->wb_r13.applied_k = 0u;
        st->wb_r13.saved = 0u;
        st->wb_r13.changed_mask = 0u;
        st->wb_r13.last_op = ZF_WB_OP_RESTORE;
        st->wb_r13.last_rc = partial_manual ? ZF_WB_RC_MANUAL_KEEP : ZF_WB_RC_OK;
        st->wb_r13.restore_count = st->wb_r13.restore_count + 1u;
    }
}

void ZF_COLD zf_lut_tuning_cycle_row(uint32_t row_idx)
{
    ZfPluginState *st = zf_lut_state();
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    switch (row_idx) {
    case 0u: st->tuning.highlight   = (st->tuning.highlight >= 4)   ? -2 : (int8_t)(st->tuning.highlight + 1); break;
    case 1u: st->tuning.shadow      = (st->tuning.shadow >= 4)      ? -2 : (int8_t)(st->tuning.shadow + 1); break;
    case 2u: st->tuning.color       = (st->tuning.color >= 4)       ? -4 : (int8_t)(st->tuning.color + 1); break;
    case 3u: st->tuning.chrome      = (uint8_t)((st->tuning.chrome + 1u) % 3u); break;
    case 4u: st->tuning.chrome_blue = (uint8_t)((st->tuning.chrome_blue + 1u) % 3u); break;
    case 5u: st->tuning.wb_rb       = (st->tuning.wb_rb >= 4)       ? -4 : (int8_t)(st->tuning.wb_rb + 1); break;
    case 6u: st->tuning.wb_gm       = (st->tuning.wb_gm >= 4)       ? -4 : (int8_t)(st->tuning.wb_gm + 1); break;
    case 7u:
        if (st->tuning.recipe_mode != 0u && st->active_slot > 0u) {
            uint32_t next_k = wb_k_cycle_next(st->wb_r13.target_k);
            __atomic_store_n(&st->wb_r13.target_k, (uint16_t)next_k, __ATOMIC_RELEASE);
            wb_r13_sync_locked(st, 1);
            st->rcp_dirty = 1u;
            mark_cfg_dirty_debounced(st);
        }
        zf_lut_tuning_format_all();
        unlock_loader(st);
        return;
    case 8u:
        if (st->tuning.recipe_mode == 0u) {
            st->tuning.recipe_mode = 1u;
            if (st->active_slot > 0u && st->active_slot <= st->slot_count) {
                if (load_slot_recipe_locked(st, &st->slots[st->active_slot - 1u])) {
                    st->active_slot_has_rcp = 1u;
                } else {
                    __atomic_store_n(&st->wb_r13.target_k, 0u, __ATOMIC_RELEASE);
                    st->active_slot_has_rcp = 0u;
                }
                rebake_tuning_locked(st);
            }
        } else {
            st->tuning.recipe_mode = 0u;
            wb_r13_sync_locked(st, 0);
        }
        mark_cfg_dirty_debounced(st);
        zf_lut_tuning_format_all();
        unlock_loader(st);
        return;
    default:
        unlock_loader(st);
        return;
    }
    rebake_tuning_locked(st);
    st->rcp_dirty = 1u;
    mark_cfg_dirty_debounced(st);
    zf_lut_tuning_format_all();
    unlock_loader(st);
}

void ZF_COLD zf_lut_tuning_reset_all(void)
{
    ZfPluginState *st = zf_lut_state();
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    tuning_reset_sliders(&st->tuning);
    __atomic_store_n(&st->wb_r13.target_k, 0u, __ATOMIC_RELEASE);
    wb_r13_sync_locked(st, 0);
    rebake_tuning_locked(st);
    st->rcp_dirty = 1u;
    mark_cfg_dirty_debounced(st);
    zf_lut_tuning_format_all();
    unlock_loader(st);
}

int32_t zf_lut_select_slot(uint32_t slot_1based)
{
    ZfPluginState *st = zf_lut_state();
    int32_t rc;
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return -1;
    if (!st->scan_attempted) {
        (void)scan_cards_locked(st);
    }
    rc = select_slot_locked(st, slot_1based);
    if (rc == 0) {
        wb_r13_sync_locked(st, 1);
    }
    ensure_lv_shadow_buf_locked(st);
    trigger_osd_toast(st, 90u);
    unlock_loader(st);
    zf_lut_sync_pc_exclusivity();
    return rc;
}

static void set_strength_locked(ZfPluginState *st, uint32_t pct)
{
    uint32_t *cache;
    if (pct > 100u) pct = 100u;
    if (st->strength_pct == pct) {
        format_strength_strings(st);
        update_summary_label(st);
        trigger_osd_toast(st, 90u);
        return;
    }
    if (pct == 0u || st->active_slot == 0u) {
        z8_ctl_reconfigure_begin(&zf_sync()->ctl);
        __atomic_store_n(&st->strength_pct, pct, __ATOMIC_RELEASE);
        cache = __atomic_load_n(&st->cache, __ATOMIC_ACQUIRE);
        invalidate_s33_cache(cache);
        g_mipu_grade.flags = 0u;
        st->mipu_fit_last_cycles = 0ull;
        sync_mipu_from_state(st);
        z8_ctl_reconfigure_end(&zf_sync()->ctl);
    } else if (!lv_mode_needs_mipu_grade(st->lv_mode) &&
               st->owned_buf_ptr && st->cube_buf_slot == st->active_slot) {
        /* Mode 1/2: zero 370 ms OKLab fit; Mode 1 bakes 17^3 LV3D table in ~3 ms! */
        uint32_t hit_grid = 0u;
        const ZfMipuGrade *hit = mipu_cache_lookup_locked(st, st->active_slot, pct, &hit_grid);
        if (hit) {
            g_mipu_grade = *hit;
            st->mipu_fit_last_cycles = 0ull;
            st->mipu_cache_hits = st->mipu_cache_hits + 1u;
        } else {
            g_mipu_grade.flags = 0u;
            st->mipu_fit_last_cycles = 0ull;
        }
        z8_ctl_reconfigure_begin(&zf_sync()->ctl);
        __atomic_store_n(&st->strength_pct, pct, __ATOMIC_RELEASE);
        cache = __atomic_load_n(&st->cache, __ATOMIC_ACQUIRE);
        invalidate_s33_cache(cache);
        bake_lv3d_lut_locked(st, (const Z8Cube *)st->owned_buf_ptr, pct);
        sync_mipu_from_state(st);
        z8_ctl_reconfigure_end(&zf_sync()->ctl);
    } else {
        uint32_t hit_grid = 0u;
        const ZfMipuGrade *hit = mipu_cache_lookup_locked(st, st->active_slot, pct, &hit_grid);
        if (hit && (st->lv_mode == ZFLUT_MODE_DUAL_HW ||
                    (st->owned_buf_ptr && st->cube_buf_slot == st->active_slot))) {
            z8_ctl_reconfigure_begin(&zf_sync()->ctl);
            __atomic_store_n(&st->strength_pct, pct, __ATOMIC_RELEASE);
            cache = __atomic_load_n(&st->cache, __ATOMIC_ACQUIRE);
            invalidate_s33_cache(cache);
            g_mipu_grade = *hit;
            st->mipu_fit_last_cycles = 0ull;
            st->mipu_cache_hits = st->mipu_cache_hits + 1u;
            if (st->lv_mode != ZFLUT_MODE_DUAL_HW) {
                bake_lv3d_lut_locked(st, (const Z8Cube *)st->owned_buf_ptr, pct);
            }
            sync_mipu_from_state(st);
            z8_ctl_reconfigure_end(&zf_sync()->ctl);
        } else if (st->owned_buf_ptr && st->cube_buf_slot == st->active_slot) {
            /* Fit 370 ms OKLab grade OUTSIDE z8_ctl_reconfigure lock so still readers never drop! */
            st->mipu_cache_misses = st->mipu_cache_misses + 1u;
            fit_mipu_grade_locked(st, (const Z8Cube *)st->owned_buf_ptr, st->owned_buf_ptr, pct);
            mipu_cache_store_locked(st, st->active_slot, pct, st->loaded_grid, &g_mipu_grade);
            z8_ctl_reconfigure_begin(&zf_sync()->ctl);
            __atomic_store_n(&st->strength_pct, pct, __ATOMIC_RELEASE);
            cache = __atomic_load_n(&st->cache, __ATOMIC_ACQUIRE);
            invalidate_s33_cache(cache);
            if (st->lv_mode != ZFLUT_MODE_DUAL_HW) {
                bake_lv3d_lut_locked(st, (const Z8Cube *)st->owned_buf_ptr, pct);
            }
            sync_mipu_from_state(st);
            z8_ctl_reconfigure_end(&zf_sync()->ctl);
        } else {
            /* Fast Mode-0 cache hit skipped loading Z8Cube; reload OUTSIDE reconfigure_begin/end! */
            uint32_t old_pct = st->strength_pct;
            __atomic_store_n(&st->strength_pct, pct, __ATOMIC_RELEASE);
            if (select_slot_core_locked(st, st->active_slot, 0) != 0) {
                __atomic_store_n(&st->strength_pct, old_pct, __ATOMIC_RELEASE);
            }
        }
    }
    format_strength_strings(st);
    update_summary_label(st);
    __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
    trigger_osd_toast(st, 90u);
}

void zf_lut_set_strength(uint32_t pct)
{
    ZfPluginState *st = zf_lut_state();
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    set_strength_locked(st, pct);
    if (st->strength_pct == pct) st->rcp_dirty = 1u;
    unlock_loader(st);
}

void zf_lut_cycle_strength_menu(void)
{
    ZfPluginState *st = zf_lut_state();
    uint32_t cur, next;
    zf_lut_ensure_defaults();
    cur = st->strength_pct;
    if (cur == 0u) next = 100u;
    else if (cur <= 25u) next = 0u;
    else next = ((cur - 1u) / 25u) * 25u;
    zf_lut_set_strength(next);
}

static void apply_pc_recipe_change_locked(ZfPluginState *st)
{
    rebuild_active_pc_recipe_locked(st);
    sync_mipu_from_state(st);
    format_tone_strings(st);
}

void zf_lut_cycle_pc_base(void)
{
    ZfPluginState *st = zf_lut_state();
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    st->pc_base_preset = (uint8_t)((st->pc_base_preset + 1u) % ZFLUT_PC_BASE_COUNT);
    apply_pc_recipe_change_locked(st);
    unlock_loader(st);
}

void zf_lut_cycle_pc_contrast(void)
{
    ZfPluginState *st = zf_lut_state();
    int32_t next;
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    next = (int32_t)st->pc_contrast_q + 2;
    if (next > 12) next = -12;
    st->pc_contrast_q = (int8_t)next;
    apply_pc_recipe_change_locked(st);
    unlock_loader(st);
}

void zf_lut_cycle_pc_sat(void)
{
    ZfPluginState *st = zf_lut_state();
    int32_t next;
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    next = (int32_t)st->pc_sat_q + 2;
    if (next > 12) next = -12;
    st->pc_sat_q = (int8_t)next;
    apply_pc_recipe_change_locked(st);
    unlock_loader(st);
}

void zf_lut_cycle_pc_bright(void)
{
    ZfPluginState *st = zf_lut_state();
    int32_t next;
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    next = (int32_t)st->pc_bright_q + 2;
    if (next > 6) next = -6;
    st->pc_bright_q = (int8_t)next;
    apply_pc_recipe_change_locked(st);
    unlock_loader(st);
}

void zf_lut_cycle_post_gamma(void)
{
    ZfPluginState *st = zf_lut_state();
    uint32_t cur, next;
    int need_rebake;
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    cur = __atomic_load_n(&st->post_gamma_idx, __ATOMIC_ACQUIRE);
    if (cur >= ZFLUT_POST_GAMMA_COUNT) cur = ZFLUT_POST_GAMMA_DEFAULT;
    next = (cur == 0u) ? (ZFLUT_POST_GAMMA_COUNT - 1u) : (cur - 1u);
    need_rebake = (st->active_slot > 0u && st->strength_pct > 0u &&
                   st->lv_mode != ZFLUT_MODE_DUAL_HW &&
                   st->owned_buf_ptr && st->cube_buf_slot == st->active_slot) ? 1 : 0;
    if (need_rebake) {
        z8_ctl_reconfigure_begin(&zf_sync()->ctl);
        __atomic_store_n(&st->post_gamma_idx, (uint8_t)next, __ATOMIC_RELEASE);
        bake_lv3d_lut_locked(st, (const Z8Cube *)st->owned_buf_ptr, st->strength_pct);
        z8_ctl_reconfigure_end(&zf_sync()->ctl);
    } else {
        __atomic_store_n(&st->post_gamma_idx, (uint8_t)next, __ATOMIC_RELEASE);
    }
    format_tone_strings(st);
    sync_mipu_from_state(st);
    unlock_loader(st);
}

void zf_lut_cycle_shortcut_mode(void)
{
    ZfPluginState *st = zf_lut_state();
    zf_lut_ensure_defaults();
    st->shortcut_mode = (st->shortcut_mode + 1u) % ZFLUT_SHORTCUT_COUNT;
    st->fn_held_lv = 0u;
    st->fn_used_dial = 0u;
    __atomic_store_n(&zf_sync()->ab_compare_held, 0u, __ATOMIC_RELEASE);
    st->ab_compare_held = 0u;
    st->fn_hold_frames = 0u;
}

void zf_lut_toggle_lv_mode(void)
{
    ZfPluginState *st = zf_lut_state();
    uint32_t cur, next;
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    cur = st->lv_mode;
    /* Cycle: 0 Dual-HW -> 3 HW-LV + True 3D Still -> 1 3D-LV + True 3D Still -> 2 Still 3D Only -> 0 */
    if (cur == ZFLUT_MODE_DUAL_HW) next = ZFLUT_MODE_HW_LV_ONLY_3DLUT_STILL;
    else if (cur == ZFLUT_MODE_HW_LV_ONLY_3DLUT_STILL) next = ZFLUT_MODE_HW_LV_3DLUT_STILL;
    else if (cur == ZFLUT_MODE_HW_LV_3DLUT_STILL) next = ZFLUT_MODE_STILL_3DLUT_ONLY;
    else next = ZFLUT_MODE_DUAL_HW;
    if (st->active_slot > 0u && st->strength_pct > 0u) {
        if (next != ZFLUT_MODE_DUAL_HW) {
            if (!st->owned_buf_ptr || st->cube_buf_slot != st->active_slot || !zf_sync()->ctl.active) {
                st->lv_mode = next;
                if (select_slot_locked(st, st->active_slot) != 0) {
                    st->lv_mode = cur;
                    sync_mipu_from_state(st);
                }
            } else {
                if (next == ZFLUT_MODE_HW_LV_ONLY_3DLUT_STILL) {
                    uint32_t hit_grid = 0u;
                    const ZfMipuGrade *hit = mipu_cache_lookup_locked(st, st->active_slot, st->strength_pct, &hit_grid);
                    if (hit) {
                        g_mipu_grade = *hit;
                        st->mipu_fit_last_cycles = 0ull;
                        st->mipu_cache_hits = st->mipu_cache_hits + 1u;
                    } else {
                        st->mipu_cache_misses = st->mipu_cache_misses + 1u;
                        fit_mipu_grade_locked(st, (const Z8Cube *)st->owned_buf_ptr, st->owned_buf_ptr, st->strength_pct);
                        mipu_cache_store_locked(st, st->active_slot, st->strength_pct, st->loaded_grid, &g_mipu_grade);
                    }
                }
                z8_ctl_reconfigure_begin(&zf_sync()->ctl);
                st->lv_mode = next;
                bake_lv3d_lut_locked(st, (const Z8Cube *)st->owned_buf_ptr, st->strength_pct);
                sync_mipu_from_state(st);
                z8_ctl_reconfigure_end(&zf_sync()->ctl);
            }
        } else {
            uint32_t hit_grid = 0u;
            const ZfMipuGrade *hit = mipu_cache_lookup_locked(st, st->active_slot, st->strength_pct, &hit_grid);
            if (hit) {
                g_mipu_grade = *hit;
                st->mipu_fit_last_cycles = 0ull;
                st->mipu_cache_hits = st->mipu_cache_hits + 1u;
                z8_ctl_reconfigure_begin(&zf_sync()->ctl);
                st->lv_mode = next;
                clear_lv3d_lut_locked();
                sync_mipu_from_state(st);
                z8_ctl_reconfigure_end(&zf_sync()->ctl);
            } else if (st->owned_buf_ptr && st->cube_buf_slot == st->active_slot) {
                st->mipu_cache_misses = st->mipu_cache_misses + 1u;
                fit_mipu_grade_locked(st, (const Z8Cube *)st->owned_buf_ptr, st->owned_buf_ptr, st->strength_pct);
                mipu_cache_store_locked(st, st->active_slot, st->strength_pct, st->loaded_grid, &g_mipu_grade);
                z8_ctl_reconfigure_begin(&zf_sync()->ctl);
                st->lv_mode = next;
                clear_lv3d_lut_locked();
                sync_mipu_from_state(st);
                z8_ctl_reconfigure_end(&zf_sync()->ctl);
            } else {
                st->lv_mode = next;
                clear_lv3d_lut_locked();
                if (select_slot_locked(st, st->active_slot) != 0) {
                    st->lv_mode = cur;
                    sync_mipu_from_state(st);
                }
            }
        }
    } else {
        st->lv_mode = next;
        clear_lv3d_lut_locked();
        sync_mipu_from_state(st);
    }
    /* V8.6.6 Option B + V8.7.1: switching into Mode 1/2/3 (True 3D LUT) enforces
     * Mist <-> Grain interlock (Mist > Grain) and auto-downgrades LV Light Leak (5..8 -> 1..4)
     * so Still background Light Leak stays active while LV preview is DUAL_HW-only. */
    if (st->lv_mode != ZFLUT_MODE_DUAL_HW) {
        if (zf_photo_fx_mist_get() != 0u && zf_photo_fx_grain_get() != 0u) {
            zf_photo_fx_grain_set(0u);
            mark_cfg_dirty_debounced(st);
        }
        {
            uint32_t raw_lk = zf_photo_fx_state()->leak_mode;
            if (ZF_PHOTO_FX_LEAK_IS_LV(raw_lk)) {
                zf_photo_fx_leak_set(ZF_PHOTO_FX_LEAK_BASE_TIER(raw_lk));
                mark_cfg_dirty_debounced(st);
            }
        }
    }
    zf_lut_sync_leak_picker_rows();
    zf_photo_fx_invalidate_lv_pair();
    update_summary_label(st);
    trigger_osd_toast(st, 90u);
    unlock_loader(st);
}

void zf_lut_toggle_cfg_readonly(void)
{
    ZfPluginState *st = zf_lut_state();
    zf_lut_ensure_defaults();
    if (!try_lock_loader(st)) return;
    st->cfg_readonly = st->cfg_readonly ? 0u : 1u;
    /* Explicit user toggle writes READONLY flag once; afterward all auto-saves are blocked. */
    save_config_core_locked(st, 1);
    unlock_loader(st);
}

static uint32_t hud_append_i32_signed(char *dst, uint32_t pos, uint32_t cap, int32_t v)
{
    if (pos + 2u >= cap) return pos;
    if (v > 0) {
        dst[pos++] = '+';
    } else if (v < 0) {
        dst[pos++] = '-';
        v = -v;
    }
    return zf_append_u64_dec(dst, pos, cap, (uint64_t)(uint32_t)v);
}

static void ZF_COLD format_live_hud_text(ZfPluginState *st)
{
    static const char *const k_names[10] = {
        "LUT", "STRENGTH", "HIGHLIGHT", "SHADOW",
        "COLOUR", "CHROME", "CHR BLUE", "WB R/B", "WB G/M", "WB KELVIN",
    };
    static const char *const k_lvl[3] = { "OFF", "WEAK", "STRONG" };
    uint32_t r;
    char buf[48];
    uint32_t p = 0u, cap = (uint32_t)sizeof(buf);
    uint32_t i;

    ZfPluginSync *sy = zf_sync();
    if (!__atomic_exchange_n(&sy->hud_dirty, 0u, __ATOMIC_ACQ_REL)) return;
    r = st->live_hud_row;
    if (r >= 10u) r = 0u;
    int locked = try_lock_loader(st);
    HudValues v;
    uint32_t pct;
    if (locked) {
        v.t = st->tuning;
        pct = st->strength_pct;
    } else {
        v.bits = __atomic_load_n(&st->hud_fit_preview, __ATOMIC_ACQUIRE);
        if (!v.bits || !r) {
            __atomic_store_n(&sy->hud_dirty, 1u, __ATOMIC_RELEASE);
            return;
        }
        pct = v.t.recipe_mode - 1u;
    }
    uint64_t edits = __atomic_load_n(&sy->edits, __ATOMIC_ACQUIRE);
    pct = edit_values(&v.t, pct, edits);
    p = zf_append_u64_dec(buf, p, cap, (uint64_t)(r + 1u));
    p = zf_str_append(buf, p, cap, "/10 ");
    p = zf_str_append(buf, p, cap, k_names[r]);

    if (r == 0u) {
        uint32_t slot = edit_slot(st, edits);
        if (slot == 0u || slot > st->slot_count) {
            p = zf_str_append(buf, p, cap, ": < OFF >");
        } else {
            const char *lbl = st->slots[slot - 1u].label;
            uint32_t k = 0u;
            p = zf_str_append(buf, p, cap, " ");
            p = zf_append_u64_dec(buf, p, cap, (uint64_t)slot);
            p = zf_str_append(buf, p, cap, ": < ");
            while (lbl[k] != '\0' && k < 15u && p + 3u < cap) {
                char ch = lbl[k++];
                if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
                else if (ch == '_') ch = ' ';
                else if (ch < 32 || ch > 126) ch = ' ';
                buf[p++] = ch;
            }
            p = zf_str_append(buf, p, cap, " >");
        }
    } else if (r == 1u) {
        p = zf_str_append(buf, p, cap, ": < ");
        p = zf_append_u64_dec(buf, p, cap, (uint64_t)pct);
        p = zf_str_append(buf, p, cap, "% >");
    } else {
        p = zf_str_append(buf, p, cap, ": < ");
        if (r == 9u) {
            uint32_t active = __atomic_load_n(&st->active_slot, __ATOMIC_ACQUIRE);
            uint32_t rm = __atomic_load_n(&st->tuning.recipe_mode, __ATOMIC_ACQUIRE);
            if (!active || !rm) {
                p = zf_str_append(buf, p, cap, "OFF");
            } else {
                uint32_t k = edit_wb_k(__atomic_load_n(&st->wb_r13.target_k, __ATOMIC_ACQUIRE), edits);
                if (k == 0u) {
                    p = zf_str_append(buf, p, cap, "OFF");
                } else {
                    p = zf_append_u64_dec(buf, p, cap, (uint64_t)k);
                    p = zf_str_append(buf, p, cap, "K");
                }
            }
        } else {
            int32_t value = ((const int8_t *)&v.t)[r - 2u];
            if (r == 5u || r == 6u)
                p = zf_str_append(buf, p, cap, k_lvl[(uint32_t)value < 3u ? (uint32_t)value : 0u]);
            else
                p = hud_append_i32_signed(buf, p, cap, value);
        }
        p = zf_str_append(buf, p, cap, " >");
    }
    if (locked) unlock_loader(st);
    if (p >= cap) p = cap - 1u;
    buf[p] = '\0';

    /* A completed batch often confirms the exact preview already visible.
     * Preserve its generation to avoid repainting every rotating plane. */
    for (i = 0u; i <= p && buf[i] == st->live_hud_text[i]; ++i) {}
    if (i > p) return;

    /* LV is the sole publisher. Odd sequences denote an incomplete copy. */
    uint32_t seq = st->live_hud_gen;
    __atomic_store_n(&st->live_hud_gen, seq + 1u, __ATOMIC_RELAXED);
    __asm__ volatile("dmb ishst" ::: "memory");
    for (i = 0u; i <= p; ++i) {
        __atomic_store_n(&st->live_hud_text[i], buf[i], __ATOMIC_RELAXED);
    }
    __atomic_store_n(&st->live_hud_gen, seq + 2u, __ATOMIC_RELEASE);

}

int zf_lut_get_live_hud_info(uint32_t *out_gen, char *out_text, uint32_t out_cap)
{
    const ZfPluginState *st = zf_lut_state();
    uint32_t open, g1, g2, i;
    open = __atomic_load_n(&st->live_hud_open, __ATOMIC_ACQUIRE);
    if (!open || !out_text || out_cap < 2u) {
        if (out_gen) *out_gen = 0u;
        if (out_text && out_cap > 0u) out_text[0] = '\0';
        return 0;
    }
    g1 = __atomic_load_n(&st->live_hud_gen, __ATOMIC_ACQUIRE);
    for (i = 0u; i + 1u < out_cap && i < (uint32_t)sizeof(st->live_hud_text); ++i) {
        char ch = __atomic_load_n(&st->live_hud_text[i], __ATOMIC_RELAXED);
        out_text[i] = ch;
        if (ch == '\0') break;
    }
    out_text[out_cap - 1u] = '\0';
    __asm__ volatile("dmb ishld" ::: "memory");
    g2 = __atomic_load_n(&st->live_hud_gen, __ATOMIC_ACQUIRE);
    if ((g1 & 1u) || g1 != g2) return -1; /* preserve existing pixels */
    if (out_gen) *out_gen = g1 >> 1;
    return (out_text[0] != '\0') ? 1 : 0;
}

static void queue_edit(ZfPluginState *st, uint32_t shift, int32_t step)
{
    ZfPluginSync *sy = zf_sync();
    uint32_t bits = shift == EDIT_SLOT ? 16u : (shift == EDIT_STRENGTH ? 9u : (shift == EDIT_WBK ? 4u : 5u));
    int32_t limit = shift == EDIT_SLOT ? 32767 : (shift == EDIT_STRENGTH ? 100 : (shift == EDIT_WBK ? 7 : 8));
    uint64_t mask = ((1ull << bits) - 1ull) << shift;
    uint64_t cur = __atomic_load_n(&sy->edits, __ATOMIC_RELAXED), next;
    __atomic_store_n(&st->edit_ticks, read_cntvct_el0(), __ATOMIC_RELEASE);
    do {
        int32_t v = bounded(edit_delta(cur, shift, bits) + step, -limit, limit);
        /* Do not accumulate invisible overshoot at either end of a slider.
         * A pending slot may load another .rcp, so keep its edits relative. */
        if (shift == EDIT_WBK && !(cur & EDIT_SLOT_MASK)) {
            uint32_t ck = __atomic_load_n(&st->wb_r13.target_k, __ATOMIC_ACQUIRE);
            for (int32_t ki = 0; ki < (int32_t)ZF_WB_K_PRESET_COUNT; ++ki) {
                if ((uint32_t)k_wb_k_presets[ki] == ck) {
                    v = bounded(v, -ki, (int32_t)ZF_WB_K_PRESET_COUNT - 1 - ki);
                    break;
                }
            }
        }
        if (shift <= EDIT_STRENGTH && !(cur & EDIT_SLOT_MASK)) {
            uint32_t i = shift / 5u;
            HudValues base;
            base.bits = __atomic_load_n(&st->hud_fit_preview, __ATOMIC_ACQUIRE);
            if (base.bits || !__atomic_load_n(&sy->loader_lock, __ATOMIC_ACQUIRE)) {
                int32_t value = base.bits
                    ? (i == 7u ? (int32_t)base.t.recipe_mode - 1 : ((int8_t *)&base.t)[i])
                    : (i == 7u ? (int32_t)__atomic_load_n(&st->strength_pct, __ATOMIC_RELAXED)
                               : __atomic_load_n((int8_t *)&st->tuning + i, __ATOMIC_RELAXED));
                v = bounded(v, edit_lo[i] - value, edit_hi[i] - value);
            }
        }
        next = (cur & ~mask) | (((uint64_t)v << shift) & mask);
    } while (!__atomic_compare_exchange_n(&sy->edits, &cur, next, 0,
                                          __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    __atomic_store_n(&sy->hud_dirty, 1u, __ATOMIC_RELEASE);
}

static int edits_ready(const ZfPluginState *st)
{
    uint64_t now = read_cntvct_el0(), pause = st->cntfrq_hz / 5u;
    uint64_t last = __atomic_load_n(&st->edit_ticks, __ATOMIC_ACQUIRE);
    uint64_t end = __atomic_load_n(&st->fit_end_ticks, __ATOMIC_ACQUIRE);
    return (int64_t)(now - last) >= (int64_t)pause &&
           (int64_t)(now - end) >= (int64_t)pause;
}

static inline __attribute__((always_inline)) void apply_controls_locked(ZfPluginState *st)
{
    ZfPluginSync *sy = zf_sync();
    uint64_t edits = __atomic_load_n(&sy->edits, __ATOMIC_ACQUIRE);
    if (!edits || !edits_ready(st)) return;
    if ((edits & EDIT_SLOT_MASK) && !st->scan_attempted) {
        (void)scan_cards_locked(st);
        return; /* scan may itself reload a changed LUT */
    }
    if (!__atomic_compare_exchange_n(&sy->edits, &edits, 0ull, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    uint32_t previous_slot = st->active_slot;
    uint32_t old_pct = st->strength_pct, target = edit_slot(st, edits);
    ZfLookTuning old = st->tuning;
    uint32_t had_rcp = st->active_slot_has_rcp;
    int rc = 0;
    if (target != st->active_slot) {
        /* Apply the edits AFTER the destination recipe and BEFORE lookup/fit. */
        rc = select_slot_batch_locked(st, target, 1, edits);
        if (!rc) {
            wb_r13_sync_locked(st, 1);
            if (!target) {
                st->strength_pct = edit_values(&st->tuning, st->strength_pct, edits);
                st->tuning_hash = zf_tuning_hash(&st->tuning);
            }
            ensure_lv_shadow_buf_locked(st);
            trigger_osd_toast(st, 90u);
        }
    } else {
        ZfLookTuning next = old;
        uint32_t pct = edit_values(&next, old_pct, edits);
        publish_preview(st, next, pct);
        if (((HudValues){ .t = next }).bits != ((HudValues){ .t = old }).bits) {
            st->tuning = next;
            st->strength_pct = pct;
            rc = rebake_tuning_locked(st);
        } else if (pct != old_pct) {
            set_strength_locked(st, pct);
            if (st->strength_pct != pct) rc = -1;
        } else if (!target || !(edits >> EDIT_WBK)) {
            goto done;
        }
    }
    if (!rc && target && target == previous_slot && (edits >> EDIT_WBK) &&
        st->tuning.recipe_mode != 0u) {
        uint32_t next_k = edit_wb_k(st->wb_r13.target_k, edits);
        __atomic_store_n(&st->wb_r13.target_k, (uint16_t)next_k, __ATOMIC_RELEASE);
        wb_r13_sync_locked(st, 1);
    }
    if (rc) {
        st->strength_pct = old_pct;
        st->tuning = old;
        st->tuning_hash = zf_tuning_hash(&old);
        st->active_slot_has_rcp = had_rcp;
    } else {
        if (edits & EDIT_VALUES) st->rcp_dirty = 1u;
        mark_cfg_dirty_debounced(st);
    }
    format_strength_strings(st);
    update_summary_label(st);
    zf_lut_tuning_format_all();
    if (lv_mode_needs_mipu_grade(st->lv_mode))
        __atomic_store_n(&st->fit_end_ticks, read_cntvct_el0(), __ATOMIC_RELEASE);
done:
    __atomic_store_n(&st->hud_fit_preview, 0ull, __ATOMIC_RELEASE);
    __atomic_store_n(&sy->hud_dirty, 1u, __ATOMIC_RELEASE);
}

static int controls_pending(const ZfPluginSync *sy)
{
    return __atomic_load_n(&sy->edits, __ATOMIC_ACQUIRE) != 0ull;
}

/* Release queue copies its argument. One job per batch, no spin or drain
 * loop. Leave deltas intact on contention and during shutter activity. */
static void apply_pending_controls(const void *arg)
{
    ZfPluginState *st = zf_lut_state();
    ZfPluginSync *sy = zf_sync();
    uint32_t ticket = *(const uint32_t *)arg;
    /* Only the current ticket may claim the job. A running fit never expires. */
    if (!__atomic_compare_exchange_n(&sy->control_job, &ticket, 0xffffffffu, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    if (try_lock_loader(st)) {
        if (!__atomic_load_n(&sy->still_in_flight, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&st->shutter_quiet_frames, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&sy->shutter_inh_want, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&sy->shutter_inh_applied, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&sy->shutter_phys_sw2, __ATOMIC_ACQUIRE)) {
            if (!__atomic_load_n(&st->cfg_loaded, __ATOMIC_ACQUIRE)) {
                load_config_on_boot_locked(st);
            } else if (controls_pending(sy)) {
                apply_controls_locked(st);
            } else if (st->cfg_dirty) {
                if (!st->cfg_save_delay) save_config_locked(st);
            } else if (st->cache_dirty && !st->cache_save_delay) {
                save_mipu_cache_locked(st);
            }
        }
        unlock_loader(st);
    }
    __atomic_store_n(&sy->control_job, 0u, __ATOMIC_RELEASE);
}

static void schedule_controls(ZfPluginState *st)
{
    ZfPluginSync *sy = zf_sync();
    /* POST_JOB returns void. Retry a lost, unclaimed copy after 120 LV ticks. */
    uint32_t prev = __atomic_load_n(&sy->control_job, __ATOMIC_ACQUIRE);
    uint32_t arg = st->hits_lv_calls;
    if (__atomic_load_n(&sy->shutter_inh_want, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&sy->shutter_inh_applied, __ATOMIC_ACQUIRE)) return;
    if (!arg || arg == 0xffffffffu || prev == 0xffffffffu ||
        (prev && arg - prev < 120u) ||
        __atomic_load_n(&sy->loader_lock, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&sy->still_in_flight, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&sy->shutter_phys_sw2, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&st->shutter_quiet_frames, __ATOMIC_ACQUIRE)) return;
    if (__atomic_load_n(&st->cfg_loaded, __ATOMIC_ACQUIRE)) {
        if (controls_pending(sy)) {
            if (!edits_ready(st)) return;
        } else if (st->cfg_dirty ? st->cfg_save_delay : (!st->cache_dirty || st->cache_save_delay)) return;
    }
    if (__atomic_compare_exchange_n(&sy->control_job, &prev, arg, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        ((void (*)(void (*)(const void *), const void *, uint32_t))(uintptr_t)ZF_REL_POST_JOB_VA)(
            apply_pending_controls, &arg, sizeof(arg));
    }
}

/* V8.8.6: Adaptive 6-tier continuous-shutter guardrail (pure SD-card, 0 NOR, 0 NVRAM). */
#define ZF_SHUTTER_LOCK_SINGLE 9999u

static uint32_t zf_shutter_guard_compute_policy(int is_photo, int is_normal_cont,
                                                int is_cl, uint32_t cl_fps_idx,
                                                int is_true3d, int has_mist, int has_grain)
{
    uint32_t pol;
    if (!is_photo || !is_normal_cont) {
        return 0u; /* Video, Single (S), Self-timer, or Tier 1 C15/C30 HSFC */
    }
    if (is_true3d) {
        if (has_mist || has_grain) {
            return ZF_SHUTTER_LOCK_SINGLE; /* Tier 6: lock single-shot */
        }
        pol = 500u; /* Tier 5a: 2 FPS (incl. Leak/Date-only) */
    } else if (has_mist && has_grain) {
        pol = 500u; /* Tier 5b: Mode 0 + Mist/HDF + Grain = 2 FPS */
    } else if (has_mist) {
        pol = 333u; /* Tier 4: Mode 0 + Mist/HDF = 3 FPS */
    } else if (has_grain) {
        pol = 250u; /* Tier 3: Mode 0 + Grain = 4 FPS */
    } else {
        return 0u; /* Tier 2: Mode 0 / LUT OFF + no heavy FX (incl. Leak/Date-only) = unlimited */
    }
    if (is_cl) {
        uint32_t cl_fps = (cl_fps_idx <= 6u) ? (cl_fps_idx + 1u) : 7u;
        uint32_t cl_ms  = 1000u / cl_fps;
        if (cl_ms > pol) {
            pol = cl_ms; /* Never accelerate user's slower CL FPS setting (e.g. 1..3 FPS) */
        }
    }
    return pol;
}

static uint32_t zf_shutter_guard_policy_ms(const ZfPluginState *st)
{
    volatile const ZfPhotoFxState *fx = zf_photo_fx_state();
    int is_photo = (*(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA == 0u) ? 1 : 0;
    int is_bw    = (*(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA != 0u) ? 1 : 0;
    uint32_t rel_base   = *(const volatile uint32_t *)(uintptr_t)ZF_RELEASE_MODE_VA;
    uint32_t rel_timer  = *(const volatile uint32_t *)(uintptr_t)ZF_RELEASE_SELFTIMER_VA;
    uint32_t cont_sub   = *(const volatile uint32_t *)(uintptr_t)ZF_RELEASE_CONT_SUB_VA;
    uint32_t cl_fps_idx = *(const volatile uint32_t *)(uintptr_t)ZF_RELEASE_CL_FPS_IDX_VA;
    int is_normal_cont = (rel_timer == 0u && rel_base == 1u && cont_sub <= 2u &&
                          *(const volatile uint32_t *)(uintptr_t)ZF_STILL_IMB_LAYOUT_SEL_VA == 0u) ? 1 : 0;
    int is_cl = (cont_sub == 0u) ? 1 : 0;
    /* In B&W Photo mode, 3D LUT is skipped (is_true3d=0), while Mist/HDF/Grain still run! */
    int is_true3d = (!is_bw && st->active_slot > 0u &&
                     __atomic_load_n(&st->strength_pct, __ATOMIC_ACQUIRE) > 0u &&
                     __atomic_load_n(&st->lv_mode, __ATOMIC_ACQUIRE) != ZFLUT_MODE_DUAL_HW) ? 1 : 0;
    int has_mist  = (fx->mist_mode != 0u) ? 1 : 0;
    int has_grain = (fx->grain_mode != 0u && zf_photo_fx_native_grain_active() == 0u) ? 1 : 0;
    return zf_shutter_guard_compute_policy(is_photo, is_normal_cont, is_cl, cl_fps_idx,
                                           is_true3d, has_mist, has_grain);
}

void __attribute__((noinline, used)) zf_rel_inhibit_cb(const void *arg)
{
    /* Runs inside Nikon Release-Control task (native context of 0x40fa1948/19bc) */
    ZfPluginState *st = zf_lut_state();
    ZfPluginSync *sy = zf_sync();
    uint32_t on = arg ? *(const uint32_t *)arg : 0u;
    if (on) {
        st->shutter_cb_last_held = *(const volatile uint32_t *)(uintptr_t)ZF_REL_SW2_HELD_VA;
        ((void (*)(uint32_t))(uintptr_t)ZF_REL_SW2_INHIBIT_SET_VA)(ZF_REL_SW2_PLUGIN_INHIBIT);
        st->shutter_cb_set++;
    } else {
        ((void (*)(uint32_t))(uintptr_t)ZF_REL_SW2_INHIBIT_CLR_VA)(ZF_REL_SW2_PLUGIN_INHIBIT);
        st->shutter_cb_clr++;
    }
    __atomic_store_n(&sy->shutter_inh_applied, on, __ATOMIC_RELEASE);
    __atomic_store_n(&sy->shutter_inh_seq, sy->shutter_inh_seq + 1u, __ATOMIC_RELEASE);
}

static void zf_rel_post_inhibit(ZfPluginState *st, uint32_t on)
{
    uint32_t a = on ? 1u : 0u;
    st->shutter_inh_post_ticks = read_cntvct_el0();
    __atomic_store_n(&zf_sync()->shutter_inh_want, a, __ATOMIC_RELEASE);
    __atomic_store_n(&zf_sync()->shutter_inh_dirty, 0u, __ATOMIC_RELEASE);
    ((void (*)(void (*)(const void *), const void *, uint32_t))(uintptr_t)ZF_REL_POST_JOB_VA)(zf_rel_inhibit_cb, &a, 4u);
}

static int zf_body_sw2_gpio(void)
{
    return (((uint32_t (*)(uint32_t))(uintptr_t)ZF_REL_BODY_SW2_GPIO_VA)(ZF_REL_BODY_SW2_GPIO_PORT) & 1u) ? 1 : 0;
}

static void zf_shutter_guard_lv_tick(ZfPluginState *st)
{
    ZfPluginSync *sy = zf_sync();
    const uint16_t *ui_page;
    uint32_t want, phys_sw2, pol, seq, done, queued;
    uint64_t now, freq, elapsed, min_ticks;
    int is_true3d;

    want     = __atomic_load_n(&sy->shutter_inh_want, __ATOMIC_ACQUIRE);
    phys_sw2 = __atomic_load_n(&sy->shutter_phys_sw2, __ATOMIC_ACQUIRE);
    now      = read_cntvct_el0();
    freq     = read_cntfrq_el0();
    if (freq < 1000000ull) freq = 24000000ull;

    /* Lift safety: clear inhibit if MCU or body SW2 GPIO indicates finger released. */
    if (want != 0u && (phys_sw2 == 0u || !zf_body_sw2_gpio())) {
        zf_rel_post_inhibit(st, 0u);
        __atomic_store_n(&sy->shutter_gate_active, 0u, __ATOMIC_RELEASE);
        return;
    }

    /* Hard cap: never allow inhibit to remain asserted beyond 30 s. */
    if (want != 0u && now >= st->shutter_inh_set_ticks &&
        (now - st->shutter_inh_set_ticks) > freq * 30ull) {
        zf_rel_post_inhibit(st, 0u);
        return;
    }

    /* Repost watchdog: fire-and-forget queue return value is unreliable. */
    if (want != __atomic_load_n(&sy->shutter_inh_applied, __ATOMIC_ACQUIRE) &&
        now >= st->shutter_inh_post_ticks &&
        (now - st->shutter_inh_post_ticks) > (freq / 1000ull) * 150ull &&
        *(const volatile uint32_t *)(uintptr_t)ZF_REL_JOB_QUEUE_COUNT_VA == 0u) {
        zf_rel_post_inhibit(st, want);
        return;
    }

    if (__atomic_load_n(&sy->shutter_gate_active, __ATOMIC_ACQUIRE) == 0u || want == 0u) {
        return;
    }
    ui_page = (const uint16_t *)ZF_GET_UI_PAGE();
    if (!ui_page || ui_page[0] != 5u) {
        return;
    }
    pol = zf_shutter_guard_policy_ms(st);
    st->shutter_guard_last_policy = pol;
    if (pol == ZF_SHUTTER_LOCK_SINGLE) {
        return; /* Hold inhibit until physical finger lift */
    }
    if (pol == 0u) {
        zf_rel_post_inhibit(st, 0u);
        return;
    }
    if (__atomic_load_n(&sy->still_in_flight, __ATOMIC_ACQUIRE) != 0u) {
        return;
    }
    elapsed = (now >= st->shutter_last_shot_ticks) ? (now - st->shutter_last_shot_ticks) : 0ull;
    min_ticks = (freq / 1000ull) * (uint64_t)pol;
    if (elapsed < min_ticks) {
        return;
    }
    seq = __atomic_load_n(&sy->still_151_seq, __ATOMIC_ACQUIRE);
    is_true3d = (*(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA == 0u &&
                 st->active_slot > 0u &&
                 __atomic_load_n(&st->strength_pct, __ATOMIC_ACQUIRE) > 0u &&
                 __atomic_load_n(&st->lv_mode, __ATOMIC_ACQUIRE) != ZFLUT_MODE_DUAL_HW) ? 1 : 0;
    done = is_true3d ? __atomic_load_n(&sy->still_lut_done, __ATOMIC_ACQUIRE)
                     : __atomic_load_n(&sy->still_fx_done, __ATOMIC_ACQUIRE);
    queued = (seq > done) ? (seq - done) : 0u;
    if (queued > 0u && elapsed < (freq / 1000ull) * 650ull) {
        return; /* 650 ms grace cap prevents RAW-only deadlock while catching JPEG worker start */
    }
    phys_sw2 = __atomic_load_n(&sy->shutter_phys_sw2, __ATOMIC_ACQUIRE);
    if (phys_sw2 != 0u && __atomic_load_n(&sy->shutter_gate_active, __ATOMIC_ACQUIRE) != 0u) {
        zf_rel_post_inhibit(st, 0u); /* Firmware re-presses natively if GPIO still held */
        st->shutter_guard_pulses = st->shutter_guard_pulses + 1u;
    }
}

/* Hook 4: Root 52B MCU raw input filter (called via stub veneer at 0x40d2a7dc).
 * Adds Hold-Fn A/B Original Comparison alongside short-tap Fn, Fn+MainDial, Fn+SubDial, REC, AE-L! */
void *zf_lut_on_raw_mcu(const void *raw_52b, void *filtered_52b)
{
    ZfPluginState *st = zf_lut_state();
    ZfPluginSync *sy = zf_sync();
    const uint8_t *src = (const uint8_t *)raw_52b;
    uint8_t *dst = (uint8_t *)filtered_52b;
    const uint16_t *ui_page;
    uint32_t i, mode, cur0, cur1, prev0, prev1, press0, rel0, press1, rel1, phys_sw2;
    int32_t main_dial, sub_dial;
    int in_lv;

    if (!raw_52b || !filtered_52b) {
        return (void *)raw_52b;
    }
    if (raw_52b == (const void *)st->shutter_inj_pkt) {
        return (void *)raw_52b; /* Zero-race bypass for our own synthetic SW2 pulse/cut */
    }

    for (i = 0u; i < 52u; ++i) {
        dst[i] = src[i];
    }

    zf_lut_ensure_defaults();
    st->hits_input_total = st->hits_input_total + 1u;

    cur0      = *(const uint32_t *)(dst + 0x00u);
    cur1      = *(const uint32_t *)(dst + 0x04u);
    if (cur0 == 0xffffffffu || cur1 == 0xffffffffu) {
        return filtered_52b; /* Doubt #8 fix: ignore invalid MCU sentinel reports */
    }
    main_dial = *(const int32_t  *)(dst + 0x10u);
    sub_dial  = *(const int32_t  *)(dst + 0x14u);

    prev0 = st->raw_prev_btn0;
    prev1 = st->raw_prev_btn1;
    st->raw_prev_btn0 = cur0;
    st->raw_prev_btn1 = cur1;

    press0 = cur0 & ~prev0;
    rel0   = ~cur0 & prev0;
    press1 = cur1 & ~prev1;
    rel1   = ~cur1 & prev1;

    ui_page = (const uint16_t *)ZF_GET_UI_PAGE();
    in_lv = (ui_page && ui_page[0] == 5u) ? 1 : 0;
    mode = st->shortcut_mode;

    phys_sw2 = cur0 & ZF_SW2_MASK;
    __atomic_store_n(&sy->shutter_phys_sw2, phys_sw2, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (phys_sw2 == 0u) {
        __atomic_store_n(&sy->shutter_gate_active, 0u, __ATOMIC_RELEASE);
        if (__atomic_load_n(&sy->shutter_inh_want, __ATOMIC_ACQUIRE) != 0u) {
            zf_rel_post_inhibit(st, 0u);
        }
    } else if ((prev0 & ZF_SW2_MASK) == 0u) {
        /* Evaluate regardless of ui_page so Playback / Image Review / Menu shutter press cannot bypass! */
        uint32_t pol = zf_shutter_guard_policy_ms(st);
        st->shutter_guard_last_policy = pol;
        __atomic_store_n(&sy->shutter_gate_active, (pol != 0u) ? 1u : 0u, __ATOMIC_RELEASE);
    }

    if (rel0 & ZF_BTN0_HUD_SWALLOW) {
        st->raw_masked_btn0 &= ~(rel0 & ZF_BTN0_HUD_SWALLOW);
    }
    if (st->live_hud_open != 0u) {
        if (!in_lv ||
            *(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA != 0u ||
            *(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA != 0u ||
            (cur0 & (ZF_BTN0_SW1 | ZF_SW2_MASK)) != 0u) {
            st->live_hud_open = 0u;
        }
    }

    if (rel0 & 0x4000u) {
        if (st->fn_held_lv) {
            uint32_t was_ab = __atomic_exchange_n(&zf_sync()->ab_compare_held, 0u, __ATOMIC_ACQ_REL);
            st->ab_compare_held = 0u;
            st->fn_hold_frames = 0u;
            if (was_ab) {
                /* Released from A/B original peek: restore graded LUT & flash brief toast (NO slot skip!) */
                __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
                trigger_osd_toast(st, 45u);
            } else if (!st->fn_used_dial && in_lv && mode == ZFLUT_SHORTCUT_FN_DIAL) {
                /* Short Fn press opens Live-View Tuning HUD (Option B: LUT + Strength + 7 Tuning sliders) */
                st->hud_last_frame = st->hits_lv_calls;
                __atomic_store_n(&st->live_hud_open, 1u, __ATOMIC_RELEASE);
                __atomic_store_n(&sy->hud_dirty, 1u, __ATOMIC_RELEASE);
            }
            st->fn_held_lv = 0u;
            st->fn_used_dial = 0u;
        }
        st->raw_masked_btn0 &= ~0x4000u;
    }
    if (rel0 & 0x2000u) {
        st->raw_masked_btn0 &= ~0x2000u;
    }
    if (rel1 & 0x2000u) {
        st->raw_masked_btn1 &= ~0x2000u;
    }

    if (in_lv && mode != ZFLUT_SHORTCUT_OFF &&
        *(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA == 0u &&
        *(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA == 0u) {
        if (mode == ZFLUT_SHORTCUT_FN_DIAL) {
            if (press0 & 0x4000u) {
                if (st->live_hud_open != 0u) {
                    st->live_hud_open = 0u;
                    st->fn_held_lv = 0u;
                    st->fn_used_dial = 0u;
                    st->fn_hold_frames = 0u;
                    st->raw_masked_btn0 |= 0x4000u;
                } else {
                    st->fn_held_lv = 1u;
                    st->fn_used_dial = 0u;
                    st->fn_hold_frames = 0u;
                    __atomic_store_n(&zf_sync()->ab_compare_held, 0u, __ATOMIC_RELEASE);
                    st->ab_compare_held = 0u;
                    st->raw_masked_btn0 |= 0x4000u;
                }
            }
            if ((cur0 & 0x4000u) && st->fn_held_lv) {
                if (main_dial != 0) {
                    int32_t step = (main_dial > 0) ? 1 : -1;
                    st->fn_used_dial = 1u;
                    __atomic_store_n(&zf_sync()->ab_compare_held, 0u, __ATOMIC_RELEASE);
                    st->ab_compare_held = 0u;
                    queue_edit(st, EDIT_SLOT, step);
                    st->hits_shortcut_lut = st->hits_shortcut_lut + 1u;
                    *(int32_t *)(dst + 0x10u) = 0;
                }
                if (sub_dial != 0) {
                    int32_t step = (sub_dial > 0) ? 25 : -25;
                    st->fn_used_dial = 1u;
                    __atomic_store_n(&zf_sync()->ab_compare_held, 0u, __ATOMIC_RELEASE);
                    st->ab_compare_held = 0u;
                    queue_edit(st, EDIT_STRENGTH, step);
                    st->hits_shortcut_strength = st->hits_shortcut_strength + 1u;
                    *(int32_t *)(dst + 0x14u) = 0;
                }
            }
        } else if (mode == ZFLUT_SHORTCUT_REC) {
            if (press1 & 0x2000u) {
                st->raw_masked_btn1 |= 0x2000u;
                queue_edit(st, EDIT_SLOT, 1);
                st->hits_shortcut_lut = st->hits_shortcut_lut + 1u;
            }
        } else if (mode == ZFLUT_SHORTCUT_AEL) {
            if (press0 & 0x2000u) {
                st->raw_masked_btn0 |= 0x2000u;
                queue_edit(st, EDIT_SLOT, 1);
                st->hits_shortcut_lut = st->hits_shortcut_lut + 1u;
            }
        }
    }

    if (st->live_hud_open != 0u) {
        if (press0 & ZF_BTN0_HUD_SWALLOW) {
            st->raw_masked_btn0 |= (press0 & ZF_BTN0_HUD_SWALLOW);
        }
        if (press0 & ZF_BTN0_OK) {
            st->live_hud_open = 0u;
        } else if (press0 & ZF_BTN0_UP) {
            uint32_t row = st->live_hud_row;
            st->live_hud_row = (row == 0u) ? 9u : (row - 1u);
            st->hud_last_frame = st->hits_lv_calls;
            __atomic_store_n(&sy->hud_dirty, 1u, __ATOMIC_RELEASE);
        } else if (press0 & ZF_BTN0_DOWN) {
            uint32_t row = st->live_hud_row;
            st->live_hud_row = (row >= 9u) ? 0u : (row + 1u);
            st->hud_last_frame = st->hits_lv_calls;
            __atomic_store_n(&sy->hud_dirty, 1u, __ATOMIC_RELEASE);
        } else if (press0 & (ZF_BTN0_LEFT | ZF_BTN0_RIGHT)) {
            int32_t step = (press0 & ZF_BTN0_RIGHT) ? 1 : -1;
            uint32_t r = st->live_hud_row;
            st->hud_last_frame = st->hits_lv_calls;
            if (r == 0u) {
                queue_edit(st, EDIT_SLOT, step);
                st->hits_shortcut_lut = st->hits_shortcut_lut + 1u;
            } else if (r == 1u) {
                queue_edit(st, EDIT_STRENGTH, step * 10);
                st->hits_shortcut_strength = st->hits_shortcut_strength + 1u;
            } else if (r <= 8u) {
                queue_edit(st, (r - 2u) * 5u, step);
            } else if (r == 9u && st->tuning.recipe_mode != 0u &&
                       (st->active_slot != 0u ||
                        (__atomic_load_n(&sy->edits, __ATOMIC_RELAXED) & EDIT_SLOT_MASK))) {
                queue_edit(st, EDIT_WBK, step);
            }
        }
    }

    if (st->raw_masked_btn0) {
        *(uint32_t *)(dst + 0x00u) = cur0 & ~st->raw_masked_btn0;
    }
    if (st->raw_masked_btn1) {
        *(uint32_t *)(dst + 0x04u) = cur1 & ~st->raw_masked_btn1;
    }
    return filtered_52b;
}

/* ---------------- Hook 1: engine151 still start ---------------- */

void zf_record_still_capture_start(void)
{
    ZfPluginState *st = zf_lut_state();
    ZfPluginSync *sy = zf_sync();
    uint64_t now = read_cntvct_el0();
    uint32_t prev_seq = __atomic_load_n(&sy->still_151_seq, __ATOMIC_ACQUIRE);
    uint64_t prev_ts  = (prev_seq > 0u)
        ? __atomic_load_n(&st->still_151_ticks[(prev_seq - 1u) & 3u], __ATOMIC_ACQUIRE)
        : 0ull;
    uint32_t new_seq = __atomic_fetch_add(&sy->still_151_seq, 1u, __ATOMIC_ACQ_REL) + 1u;
    uint32_t ep;
    __atomic_store_n(&st->still_151_ticks[(new_seq - 1u) & 3u], now, __ATOMIC_RELEASE);
    if (prev_ts == 0ull || (now >= prev_ts && (now - prev_ts) > 60000000ull)) {
        /* >2,500 ms idle gap: auto-heal any prior RAW-only or skipped shots */
        __atomic_store_n(&sy->still_lut_done,    new_seq - 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&sy->still_fx_done,     new_seq - 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&sy->still_lut_done_ep, 0u,           __ATOMIC_RELEASE);
        __atomic_store_n(&sy->still_fx_done_ep,  0u,           __ATOMIC_RELEASE);
    }
    ep = __atomic_fetch_add(&sy->capture_epoch, 1u, __ATOMIC_ACQ_REL) + 1u;
    __atomic_store_n(&st->shutter_quiet_frames, 90u, __ATOMIC_RELEASE);
    st->capture_epoch = ep;
    {
        uint32_t gate = __atomic_load_n(&sy->shutter_gate_active, __ATOMIC_ACQUIRE);
        uint32_t phys = __atomic_load_n(&sy->shutter_phys_sw2, __ATOMIC_ACQUIRE);
        if (gate == 0u && phys != 0u) {
            uint32_t pol = zf_shutter_guard_policy_ms(st);
            if (pol != 0u) {
                st->shutter_guard_last_policy = pol;
                __atomic_store_n(&sy->shutter_gate_active, 1u, __ATOMIC_RELEASE);
                gate = 1u;
            }
        }
        if (gate != 0u && phys != 0u) {
            st->shutter_last_shot_ticks = now;
            if (__atomic_load_n(&sy->shutter_inh_want, __ATOMIC_ACQUIRE) == 0u) {
                st->shutter_inh_set_ticks = now;
                zf_rel_post_inhibit(st, 1u);
                __atomic_thread_fence(__ATOMIC_SEQ_CST);
                if (__atomic_load_n(&sy->shutter_phys_sw2, __ATOMIC_ACQUIRE) == 0u) {
                    zf_rel_post_inhibit(st, 0u); /* Finger lifted during SET post: guarantee CLEAR is enqueued after SET */
                }
                st->shutter_guard_cuts = st->shutter_guard_cuts + 1u;
            }
        }
    }
}

void zf_lut_on_151_start(const void *engine)
{
    ZfPluginState *st = zf_lut_state();
    uintptr_t e = (uintptr_t)engine;
    uint64_t base;

    if (!engine || e < ZF_SYSRAM_LO || e >= ZF_SYSRAM_HI || (e & 7u)) {
        return;
    }
    base = *(const uint64_t *)((const uint8_t *)engine + 8u);
    if (base == ZF_ENGINE151_STILL_BASE) {
        st->hits_151_still = st->hits_151_still + 1u;
    } else {
        st->hits_151_other = st->hits_151_other + 1u;
    }
}

/* Self-healing real-time burst pressure & 3000ms/1000ms HW JPEG semaphore watchdog (24 MHz cntvct_el0):
 *   0 = Calm single shot: full 33^3 scalar 3D LUT + full Mist/Leak/2D-Grain (~1.1..1.4s << 3000ms)
 *   1 = Rapid shot / sub-image: L1-resident 17^3 NEON 3D LUT (8x2) + all FX (Mist/HDF + Leak + fast L1D Grain)
 *   2 = Sustained backlog (>=3 queued or hard elapsed deadline): 17^3 LUT + shed FX */
uint32_t zf_still_burst_tier(uint32_t w, uint32_t is_fx_stage)
{
    const ZfPluginState *st = zf_lut_state();
    const ZfPluginSync *sy = zf_sync();
    uint32_t part = (w >= ZF_STILL_FULL_MIN_W) ? 0u : 1u;
    uint64_t now, newest = 0ull, job_t0, elapsed = 0ull;
    uint32_t recent_2s = 0u, recent_1100ms = 0u, seq, done, queued = 0u, in_fl, i;

    now = read_cntvct_el0();
    for (i = 0u; i < 4u; ++i) {
        uint64_t ts = __atomic_load_n(&st->still_151_ticks[i], __ATOMIC_ACQUIRE);
        if (ts != 0ull && now >= ts) {
            uint64_t age = now - ts;
            if (ts > newest) newest = ts;
            if (age <= 48000000ull) { /* <= 2,000 ms */
                recent_2s++;
                if (age <= 26400000ull) recent_1100ms++; /* <= 1,100 ms */
            }
        }
    }
    seq  = __atomic_load_n(&sy->still_151_seq, __ATOMIC_ACQUIRE);
    done = __atomic_load_n(is_fx_stage ? &sy->still_fx_done : &sy->still_lut_done, __ATOMIC_ACQUIRE);
    if (newest != 0ull && now >= newest && (now - newest) <= 60000000ull && seq > done) {
        queued = seq - done;
    }
    in_fl  = __atomic_load_n(&sy->still_in_flight, __ATOMIC_ACQUIRE);
    job_t0 = __atomic_load_n(&sy->still_job_t0[part], __ATOMIC_ACQUIRE);
    if (job_t0 != 0ull && now >= job_t0 && (now - job_t0) <= 120000000ull) {
        elapsed = now - job_t0;
    }

    if (queued >= 3u) {
        return 2u;
    }
    if (is_fx_stage) {
        if (w >= ZF_STILL_FULL_MIN_W) {
            if ((queued >= 2u && elapsed > 24000000ull) || elapsed > 33600000ull) { /* 1000ms / 1400ms */
                return 2u;
            }
        } else {
            if (elapsed > 9600000ull) { /* 400ms: protects 1000ms sub-image semaphore at 0x407d9274! */
                return 2u;
            }
        }
    }
    if (w < ZF_STILL_FULL_MIN_W) {
        return 1u;
    }
    if (recent_2s >= 2u || recent_1100ms >= 2u || queued >= 2u || in_fl >= 2u) {
        return 1u;
    }
    return 0u;
}

/* Mid-shot inter-stage preemption check called right before Stage 3 (Grain) on 24MP Still:
 *   0 = calm single shot -> run full 2D isotropic grain
 *   1 = rapid shot / mild elapsed -> switch to fast L1D tile grain (~90 ms)
 *   2 = >=3 queued or hard elapsed deadline -> skip grain immediately & flush cache */
uint32_t zf_still_grain_preempt_mode(uint32_t w)
{
    const ZfPluginState *st = zf_lut_state();
    ZfPluginSync *sy = zf_sync();
    uint64_t now, newest = 0ull, job_t0, elapsed = 0ull;
    uint32_t recent_2s = 0u, seq, done, queued = 0u, i;

    now = read_cntvct_el0();
    if (w < ZF_STILL_FULL_MIN_W) {
        job_t0 = __atomic_load_n(&sy->still_job_t0[1], __ATOMIC_ACQUIRE);
        if (job_t0 != 0ull && now >= job_t0 && (now - job_t0) <= 120000000ull) {
            elapsed = now - job_t0;
        }
        if (elapsed > 10800000ull) { /* 450ms: protect 1000ms jpeg_sem[1]! */
            (void)__atomic_fetch_add(&sy->burst_fx_shed_hits, 1u, __ATOMIC_RELAXED);
            return 2u;
        }
        if (elapsed > 7200000ull) { /* 300ms */
            (void)__atomic_fetch_add(&sy->burst_fast_grain_hits, 1u, __ATOMIC_RELAXED);
            return 1u;
        }
        return 0u;
    }
    for (i = 0u; i < 4u; ++i) {
        uint64_t ts = __atomic_load_n(&st->still_151_ticks[i], __ATOMIC_ACQUIRE);
        if (ts != 0ull && now >= ts) {
            if (ts > newest) newest = ts;
            if ((now - ts) <= 48000000ull) recent_2s++;
        }
    }
    seq  = __atomic_load_n(&sy->still_151_seq, __ATOMIC_ACQUIRE);
    done = __atomic_load_n(&sy->still_fx_done, __ATOMIC_ACQUIRE);
    if (newest != 0ull && now >= newest && (now - newest) <= 60000000ull && seq > done) {
        queued = seq - done;
    }
    job_t0 = __atomic_load_n(&sy->still_job_t0[0], __ATOMIC_ACQUIRE);
    if (job_t0 != 0ull && now >= job_t0 && (now - job_t0) <= 120000000ull) {
        elapsed = now - job_t0;
    }
    if (queued >= 3u || elapsed > 36000000ull ||
        (queued >= 2u && elapsed > 21600000ull)) { /* 1500ms / 900ms */
        (void)__atomic_fetch_add(&sy->burst_fx_shed_hits, 1u, __ATOMIC_RELAXED);
        return 2u;
    }
    if (recent_2s >= 2u || queued >= 2u || elapsed > 26400000ull) { /* 1100ms */
        (void)__atomic_fetch_add(&sy->burst_fast_grain_hits, 1u, __ATOMIC_RELAXED);
        return 1u;
    }
    return 0u;
}

/* ---------------- Hook 2: Still JPEG NV16 (4:2:2) — NEVER draws LiveView OSD! ---------------- */

static int is_valid_dram_plane(uint64_t addr, uint64_t bytes)
{
    int ok = 0;
    if ((addr & 15u) != 0u || bytes == 0u) return 0;
    if (addr >= ZF_SYSRAM_LO && addr < ZF_SYSRAM_HI && bytes <= (ZF_SYSRAM_HI - addr)) ok = 1;
    else if (addr >= ZF_IMGRAM_LO && addr < ZF_IMGRAM_HI && bytes <= (ZF_IMGRAM_HI - addr)) ok = 1;
    if (!ok) return 0;
    return ((at_s1e1r_raw(addr) | at_s1e1r_raw(addr + bytes - 1u)) & 1ull) == 0ull;
}

/* Disassembly-verified 0x40c9ca94 stack-frame probe (local_desc == sp + 0xb8 at 0x40c9cd5c):
 *   sp + 0x18 (local_desc - 0xa0): engine_id (0 = JPEG0 3000ms sem, 1 = JPEG1 1000ms sem)
 *   sp + 0x28 (local_desc - 0x90): caller req struct ptr, req[+160] = sem timeout_ms (3000 vs 1000). */
static int detect_jpeg_fast_sem(const void *local_desc, uint64_t inner, uint32_t w)
{
    uintptr_t ld = (uintptr_t)local_desc;
    if (w < ZF_STILL_FULL_MIN_W) return 1;
    if (ld >= (ZF_SYSRAM_LO + 0xb8u) && ld < ZF_SYSRAM_HI && (ld & 7u) == 0u &&
        ((at_s1e1r_raw(ld - 0xa0u) | at_s1e1r_raw(ld - 0x90u)) & 1ull) == 0ull) {
        uint32_t eng = *(const uint32_t *)(ld - 0xa0u);
        uint64_t req = *(const uint64_t *)(ld - 0x90u);
        if (eng <= 1u && req + 8ull == inner &&
            req >= ZF_SYSRAM_LO && req + 168ull < ZF_SYSRAM_HI && (req & 7ull) == 0ull &&
            (at_s1e1r_raw(req + 160ull) & 1ull) == 0ull) {
            uint32_t tmo = *(const uint32_t *)(uintptr_t)(req + 160ull);
            if (eng == 1u || (tmo > 0u && tmo <= 1500u)) return 1;
            if (eng == 0u && tmo >= 2000u) return 0;
        }
    }
    return 1; /* conservative 1000ms protection if layout unknown */
}

/* Partitioned 16-slot lock-free post-grade content-fingerprint Still dedup:
 *   - [0..7] Full-Res (w >= 2000), [8..15] Sub-Res (w < 2000) so JPEG1 sub-image bursts
 *     NEVER evict JPEG0's 24MP Fine* bitrate-retry entry!
 *   - Independently checks BOTH lut_dedup_post_fp AND fx_dedup_post_fp across the partition. */
static int dedup_try_claim(ZfPluginState *st, uint32_t epoch, uint64_t y_pa, uint64_t uv_pa,
                           uint32_t w, uint32_t h, uint32_t lut_cfg, uint32_t live_fp,
                           int is_fast_sem, uint32_t *out_slot)
{
    ZfPluginSync *sy = zf_sync();
    uint32_t wh = (w << 16) | (h & 0xffffu);
    uint32_t part = (w >= ZF_STILL_FULL_MIN_W) ? 0u : 1u;
    uint32_t base = part * ZFLUT_DEDUP_PART_SLOTS;
    uint64_t w_cap = (is_fast_sem || w < ZF_STILL_FULL_MIN_W) ? 12480000ull : 14400000ull; /* 520ms JPEG1 / 600ms JPEG0 (prevents DMA-vs-dc-zva race!) */
    unsigned i;
    uint32_t idx;

    for (i = base; i < base + ZFLUT_DEDUP_PART_SLOTS; ++i) {
        if (__atomic_load_n(&st->dedup_v845[i].y_addr, __ATOMIC_ACQUIRE) == y_pa &&
            __atomic_load_n(&st->dedup_v845[i].width,  __ATOMIC_ACQUIRE) == wh &&
            __atomic_load_n(&sy->lut_dedup_cfg[i],     __ATOMIC_ACQUIRE) == lut_cfg) {
            uint32_t l_post = __atomic_load_n(&sy->lut_dedup_post_fp[i],     __ATOMIC_ACQUIRE);
            uint32_t l_pre  = __atomic_load_n(&st->dedup_v845[i].height,     __ATOMIC_ACQUIRE);
            uint32_t l_ep   = __atomic_load_n(&st->dedup_v845[i].epoch,      __ATOMIC_ACQUIRE);
            if (l_post == 0xffffffffu) {
                uint64_t w_t0 = read_cntvct_el0();
                (void)__atomic_fetch_add(&sy->dedup_wait_hits, 1u, __ATOMIC_RELAXED);
                while (__atomic_load_n(&sy->lut_dedup_post_fp[i], __ATOMIC_ACQUIRE) == 0xffffffffu &&
                       (read_cntvct_el0() - w_t0) < w_cap) {
                    __asm__ volatile("yield" ::: "memory");
                }
                st->hits_dedup_skip = st->hits_dedup_skip + 1u;
                return 0;
            }
            if (l_post == live_fp || (l_ep == epoch && l_pre == live_fp)) {
                st->hits_dedup_skip = st->hits_dedup_skip + 1u;
                return 0;
            }
        }
    }
    for (i = base; i < base + ZFLUT_DEDUP_PART_SLOTS; ++i) {
        if (__atomic_load_n(&st->fx_dedup_pa_v845[i],      __ATOMIC_ACQUIRE) == y_pa &&
            __atomic_load_n(&st->fx_dedup_wh_v845[i],      __ATOMIC_ACQUIRE) == wh &&
            __atomic_load_n(&st->fx_dedup_lut_cfg_v845[i], __ATOMIC_ACQUIRE) == lut_cfg) {
            uint32_t f_post = __atomic_load_n(&zf_fx_dedup()->fx_dedup_post_fp[i], __ATOMIC_ACQUIRE);
            if (f_post == 0xffffffffu) {
                uint64_t w_t0 = read_cntvct_el0();
                (void)__atomic_fetch_add(&sy->dedup_wait_hits, 1u, __ATOMIC_RELAXED);
                while (__atomic_load_n(&zf_fx_dedup()->fx_dedup_post_fp[i], __ATOMIC_ACQUIRE) == 0xffffffffu &&
                       (read_cntvct_el0() - w_t0) < w_cap) {
                    __asm__ volatile("yield" ::: "memory");
                }
                st->hits_dedup_skip = st->hits_dedup_skip + 1u;
                return 0;
            }
            if (f_post == live_fp) {
                st->hits_dedup_skip = st->hits_dedup_skip + 1u;
                return 0;
            }
        }
    }

    idx = base + (__atomic_fetch_add(&sy->lut_dedup_seq[part], 1u, __ATOMIC_ACQ_REL) &
                  (ZFLUT_DEDUP_PART_SLOTS - 1u));
    __atomic_store_n(&sy->lut_dedup_post_fp[idx],    0xffffffffu, __ATOMIC_RELAXED);
    __atomic_store_n(&sy->lut_dedup_cfg[idx],        lut_cfg,     __ATOMIC_RELAXED);
    __atomic_store_n(&st->dedup_v845[idx].width,     wh,          __ATOMIC_RELAXED);
    __atomic_store_n(&st->dedup_v845[idx].height,    live_fp,     __ATOMIC_RELAXED);
    __atomic_store_n(&st->dedup_v845[idx].epoch,     epoch,       __ATOMIC_RELAXED);
    st->dedup_v845[idx].uv_addr = uv_pa;
    st->dedup_v845[idx].pad     = live_fp;
    __atomic_store_n(&st->dedup_v845[idx].y_addr,    y_pa,        __ATOMIC_RELEASE);
    st->dedup_next = idx + 1u;
    if (out_slot) *out_slot = idx;
    return 1;
}

static int __attribute__((noinline)) is_black_letterbox_row(const uint8_t *yr, const uint8_t *uvr, uint32_t w)
{
    uint32_t x;
    for (x = 0; x < w; ++x) {
        if (yr[x] != 0u || uvr[x] != 128u) return 0;
    }
    return 1;
}

void zf_lut_on_jpeg_encode(const void *local_desc)
{
    ZfPluginState *st = zf_lut_state();
    const Z8Cube *cube = (const Z8Cube *)0;
    uint32_t gen = 0u;
    uint64_t inner = 0u, y_addr = 0u, uv_addr = 0u, plane_bytes;
    const uint8_t *desc;
    uint32_t fmt = 0u, lay = 0u, y_stride = 0u, uv_stride = 0u, w = 0u, h = 0u, epoch, strength, row;
    uint32_t desc_state = 0u;
    uint8_t *y_ptr, *uv_ptr;
    uint64_t t0, dt;

    zf_lut_ensure_defaults();
    st->hits_jpeg_total = st->hits_jpeg_total + 1u;
    if (__atomic_load_n(&st->lv_mode, __ATOMIC_ACQUIRE) == ZFLUT_MODE_DUAL_HW) {
        /* Mode 0 (Dual-HW): EXPEED 7 MIPU Main already graded Still JPEG at 0 ms overhead! */
        st->hits_bypass = st->hits_bypass + 1u;
        return;
    }
    if (*(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA != 0u ||
        *(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA != 0u ||
        *(const volatile uint32_t *)(uintptr_t)ZF_STILL_IMB_LAYOUT_SEL_VA != 0u) {
        /* Photo Color non-HSFC mode only: never run software Still 3D LUT in Video, B&W, or C15/C30 */
        st->hits_bypass = st->hits_bypass + 1u;
        return;
    }

    if (local_desc) {
        inner = *(const uint64_t *)local_desc;
        if (inner >= ZF_SYSRAM_LO && inner < ZF_SYSRAM_HI && (inner & 7u) == 0u) {
            desc = (const uint8_t *)(uintptr_t)inner;
            fmt = *(const uint32_t *)(desc + 0x00u);
            lay = *(const uint32_t *)(desc + 0x04u);
            y_stride  = *(const uint16_t *)(desc + 0x08u);
            uv_stride = *(const uint16_t *)(desc + 0x0au);
            w = *(const uint16_t *)(desc + 0x10u);
            h = *(const uint16_t *)(desc + 0x12u);
            y_addr  = *(const uint64_t *)(desc + 0x18u);
            uv_addr = *(const uint64_t *)(desc + 0x20u);
            desc_state = 2u;
            if (w >= st->jpeg_last_w) {
                st->jpeg_last_fmt = fmt;
                st->jpeg_last_lay = lay;
                st->jpeg_last_w = w;
                st->jpeg_last_h = h;
                st->jpeg_last_ys = y_stride;
                st->jpeg_last_us = uv_stride;
                st->jpeg_last_y = y_addr;
                st->jpeg_last_uv = uv_addr;
            }
        } else {
            desc_state = 1u;
        }
    }

    if (!z8_ctl_read_begin(&zf_sync()->ctl, &cube, &gen)) {
        st->hits_bypass = st->hits_bypass + 1u;
        return;
    }
    strength = __atomic_load_n(&st->strength_pct, __ATOMIC_ACQUIRE);
    if (strength == 0u) {
        st->hits_bypass = st->hits_bypass + 1u;
        goto out;
    }

    if (desc_state == 0u) { st->last_invalid_rc = 1u; st->hits_invalid = st->hits_invalid + 1u; goto out; }
    if (desc_state == 1u) { st->last_invalid_rc = 2u; st->hits_invalid = st->hits_invalid + 1u; goto out; }

    if (fmt != 1u || lay != 0u) { st->last_invalid_rc = 3u; st->hits_invalid = st->hits_invalid + 1u; goto out; }
    if (w < 2u || w > 6144u || h < 2u || h > 4096u || y_stride != uv_stride || y_stride < w || y_stride > 8192u) {
        st->last_invalid_rc = 4u; st->hits_invalid = st->hits_invalid + 1u; goto out;
    }
    plane_bytes = (uint64_t)y_stride * (uint64_t)h;
    if (!is_valid_dram_plane(y_addr, plane_bytes) || !is_valid_dram_plane(uv_addr, plane_bytes)) {
        st->last_invalid_rc = 5u; st->hits_invalid = st->hits_invalid + 1u; goto out;
    }
    if ((y_addr < uv_addr + plane_bytes) && (uv_addr < y_addr + plane_bytes)) {
        st->last_invalid_rc = 6u; st->hits_invalid = st->hits_invalid + 1u; goto out;
    }

    {
        uint64_t y_pa   = zf_mem_to_pa(y_addr, plane_bytes);
        uint64_t uv_pa  = zf_mem_to_pa(uv_addr, plane_bytes);
        uint64_t cy_va  = (y_pa != 0ull)  ? zf_mem_to_cacheable(y_pa, plane_bytes)  : 0ull;
        uint64_t cuv_va = (uv_pa != 0ull) ? zf_mem_to_cacheable(uv_pa, plane_bytes) : 0ull;
        uint32_t lut_cfg, live_fp, post_fp, dedup_slot = 0u;
        uint32_t r_start = 0u, r_end = h;

        if (!y_pa || !uv_pa || !cy_va || !cuv_va) {
            st->last_invalid_rc = 5u;
            st->hits_invalid = st->hits_invalid + 1u;
            goto out;
        }

        int is_fast_sem = detect_jpeg_fast_sem(local_desc, inner, w);
        epoch = __atomic_load_n(&zf_sync()->capture_epoch, __ATOMIC_ACQUIRE);
        if (epoch == 0u) epoch = 1u;
        lut_cfg = zf_pack_lut_cfg(gen, strength,
                                  __atomic_load_n(&st->post_gamma_idx, __ATOMIC_ACQUIRE));
        live_fp = zf_still_sample_fp(cy_va, cuv_va, w, h, y_stride, uv_stride, 0, 1);
        if (!dedup_try_claim(st, epoch, y_pa, uv_pa, w, h, lut_cfg, live_fp, is_fast_sem, &dedup_slot)) {
            goto out;
        }

        st->jpeg_alias_par = at_s1e1r_raw(cy_va);
        t0 = read_cntvct_el0();
        __atomic_store_n(&st->lut_job_t0_v851[dedup_slot], t0, __ATOMIC_RELEASE);
        {
            ZfPluginSync *sy = zf_sync();
            uint32_t part = (w >= ZF_STILL_FULL_MIN_W) ? 0u : 1u;
            uint32_t part_fl_before = __atomic_load_n(&sy->still_part_in_flight[part], __ATOMIC_ACQUIRE);
            uint64_t prev_t0 = __atomic_load_n(&sy->still_job_t0[part], __ATOMIC_ACQUIRE);
            const ZfStill33Lut *s33 = (const ZfStill33Lut *)(const void *)((uintptr_t)cube + ZFLUT_CACHE_OFFSET);
            int did_work = 0;

            if (part_fl_before == 0u || prev_t0 == 0ull || t0 < prev_t0 || (t0 - prev_t0) > 60000000ull) {
                __atomic_store_n(&sy->still_job_t0[part], t0, __ATOMIC_RELEASE);
            }
            if (s33->magic != ZF_STILL33_MAGIC || s33->lut_cfg != lut_cfg) {
                s33 = (const ZfStill33Lut *)0;
            }
            y_ptr = (uint8_t *)(uintptr_t)cy_va;
            uv_ptr = (uint8_t *)(uintptr_t)cuv_va;
            (void)__atomic_fetch_add(&sy->still_in_flight, 1u, __ATOMIC_ACQ_REL);
            (void)__atomic_fetch_add(&sy->still_part_in_flight[part], 1u, __ATOMIC_ACQ_REL);

            if (w <= 320u && h <= 240u) {
                for (row = 0u; row < h; ++row) {
                    dcache_inv_nodsb_range(y_ptr + (size_t)row * y_stride, (size_t)w);
                    dcache_inv_nodsb_range(uv_ptr + (size_t)row * uv_stride, (size_t)w);
                }
                __asm__ volatile("dsb sy" ::: "memory");
                while (r_start < r_end &&
                       is_black_letterbox_row(y_ptr + (size_t)r_start * y_stride,
                                              uv_ptr + (size_t)r_start * uv_stride, w)) r_start++;
                while (r_end > r_start &&
                       is_black_letterbox_row(y_ptr + (size_t)(r_end - 1u) * y_stride,
                                              uv_ptr + (size_t)(r_end - 1u) * uv_stride, w)) r_end--;
            }

            /* V8.6.5: Unified single-pass fused 33^3/17^3 LUT + Mist/HDF + Leak + Aperiodic Grain2D + Sem1 Guard */
            did_work = zf_still_try_grade_fused(y_ptr, uv_ptr, y_pa, w, h, y_stride, uv_stride,
                                                r_start, r_end, epoch, lut_cfg, s33,
                                                1u | (is_fast_sem ? 2u : 0u), t0, live_fp, &post_fp);
            if (did_work && w >= ZF_STILL_FULL_MIN_W) {
                uint32_t cur_seq  = __atomic_load_n(&sy->still_151_seq, __ATOMIC_ACQUIRE);
                uint32_t cur_done = __atomic_load_n(&sy->still_lut_done, __ATOMIC_ACQUIRE);
                (void)__atomic_fetch_add(&sy->burst_fast_lut_hits, 1u, __ATOMIC_RELAXED);
                __atomic_store_n(&sy->still_lut_done_ep, epoch, __ATOMIC_RELEASE);
                while (cur_done < cur_seq) {
                    if (__atomic_compare_exchange_n(&sy->still_lut_done, &cur_done, cur_done + 1u,
                                                    0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                        break;
                    }
                }
            }
            if (__atomic_fetch_sub(&sy->still_part_in_flight[part], 1u, __ATOMIC_ACQ_REL) == 1u) {
                __atomic_store_n(&sy->still_job_t0[part], 0ull, __ATOMIC_RELEASE);
            }
            (void)__atomic_fetch_sub(&sy->still_in_flight, 1u, __ATOMIC_ACQ_REL);

            /* P2-2 fix: unclaim dedup slot and do NOT record success when no grading occurred! */
            if (!did_work) {
                __atomic_store_n(&st->dedup_v845[dedup_slot].y_addr, 0ull, __ATOMIC_RELEASE);
                __atomic_store_n(&sy->lut_dedup_post_fp[dedup_slot], 0u,   __ATOMIC_RELEASE);
                st->hits_bypass = st->hits_bypass + 1u;
                goto out;
            }
        }

        __atomic_store_n(&zf_sync()->lut_dedup_post_fp[dedup_slot], post_fp, __ATOMIC_RELEASE);

        dt = read_cntvct_el0() - t0;
        st->jpeg_last_cycles = dt;
        if (dt > st->jpeg_max_cycles) st->jpeg_max_cycles = dt;
        if (w >= ZF_STILL_FULL_MIN_W) {
            st->jpeg_full_last_cycles = dt;
            if (dt > st->jpeg_full_max_cycles) st->jpeg_full_max_cycles = dt;
        }

        st->hits_graded = st->hits_graded + 1u;
        st->total_pixels += (uint64_t)w * (uint64_t)h;
    }

out:
    z8_ctl_read_end(&zf_sync()->ctl);
}

/* ---------------- Hook 3: Lightweight 60 Hz MIPU_LV Tick (Fn+Dial / A/B / CFG Flush / Z52 Photo FX Badge) ---------------- */
/* Old flickering 512x58 OSD banner (zf_lut_hud_tick) removed in V8.0.0 in favor of:
 *   - Z52 Style-1 '[PC] LUT' PNG icon replacement (zf_png_service.c, Slots 9 & 10)
 *   - Z52 Style-2 68x30 left-column MIST/GRN/M+G OSD badge (zf_osd_badge.c via zf_photo_fx_tick()) */

void zf_lut_lv_tick(void)
{
    ZfPluginState *st = zf_lut_state();
    zf_lut_ensure_defaults();
    st->hits_lv_calls = st->hits_lv_calls + 1u;

    schedule_controls(st);

    /* V8.8.7: Live-View Tuning HUD idle auto-close (~15 s) & live text formatting */
    if (st->live_hud_open != 0u) {
        if (st->hits_lv_calls - st->hud_last_frame >= 900u) {
            st->live_hud_open = 0u;
        } else {
            format_live_hud_text(st);
        }
    }

    /* Debounced SD config & MIPU cache flush: paused during shutter quiet window & blocked in READONLY mode */
    {
        uint32_t qf = __atomic_load_n(&st->shutter_quiet_frames, __ATOMIC_RELAXED);
        if (qf > 0u) {
            __atomic_store_n(&st->shutter_quiet_frames, qf - 1u, __ATOMIC_RELAXED);
            if (__atomic_load_n(&st->cfg_dirty, __ATOMIC_RELAXED)) {
                st->cfg_shutter_defer_count = st->cfg_shutter_defer_count + 1u;
            }
        } else if (__atomic_load_n(&st->cfg_dirty, __ATOMIC_ACQUIRE)) {
            uint32_t d = __atomic_load_n(&st->cfg_save_delay, __ATOMIC_RELAXED);
            if (d > 0u) {
                __atomic_store_n(&st->cfg_save_delay, d - 1u, __ATOMIC_RELAXED);
            }
        } else if (__atomic_load_n(&st->cache_dirty, __ATOMIC_ACQUIRE)) {
            uint32_t cd = __atomic_load_n(&st->cache_save_delay, __ATOMIC_RELAXED);
            if (cd > 0u) {
                __atomic_store_n(&st->cache_save_delay, cd - 1u, __ATOMIC_RELAXED);
            }
        }
    }

    /* Hold-Fn A/B Original Comparison detector (>= 12 LV frames steady hold without dial) */
    if (__atomic_load_n(&st->fn_held_lv, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&st->fn_used_dial, __ATOMIC_ACQUIRE)) {
        uint32_t hf = st->fn_hold_frames + 1u;
        st->fn_hold_frames = hf;
        if (hf >= 12u && st->active_slot > 0u && st->strength_pct > 0u &&
            !__atomic_load_n(&zf_sync()->ab_compare_held, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&zf_sync()->ab_compare_held, 1u, __ATOMIC_RELEASE);
            st->ab_compare_held = 1u;
            st->hits_ab_compare = st->hits_ab_compare + 1u;
            __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
        }
    } else if (!__atomic_load_n(&st->fn_held_lv, __ATOMIC_ACQUIRE)) {
        st->fn_hold_frames = 0u;
    }

    {
        uint16_t mkey = (uint16_t)(0x100u |
            ((*(const volatile uint32_t *)(uintptr_t)ZF_SHOOT_MODE_VA != 0u) ? 2u : 0u) |
            ((*(const volatile uint32_t *)(uintptr_t)ZF_BW_MODE_VA    != 0u) ? 1u : 0u));
        if (st->prev_mode_key != 0u && st->prev_mode_key != mkey &&
            mkey == 0x100u && st->active_slot > 0u) {
            __atomic_store_n(&zf_sync()->pc_sync_pending, 1u, __ATOMIC_RELEASE);
        }
        st->prev_mode_key = mkey;
    }

    if (__atomic_load_n(&zf_sync()->pc_sync_pending, __ATOMIC_ACQUIRE) != 0u ||
        st->pc_override_active != 0u) {
        zf_lut_sync_pc_exclusivity();
    } else if (st->pc_hud_followup_ticks > 0u) {
        uint16_t rem = (uint16_t)(st->pc_hud_followup_ticks - 1u);
        st->pc_hud_followup_ticks = rem;
        if (rem == 4u || rem == 0u) {
            poke_pc_hud_prev_byte();
        }
    }

    zf_shutter_guard_lv_tick(st);
    zf_photo_fx_tick();
}

/* ============================================================================
 * Card-Loaded Plugin Entry Point (invoked once by permanent EG stub!)
 * ============================================================================ */
#ifdef ZFLUT_INIT_TRACE
static void __attribute__((noinline)) trace_step(const char *msg)
{
    __attribute__((aligned(64))) char sbuf[64];
    uint32_t n = 0u;
    while (msg[n] && n < 63u) {
        sbuf[n] = msg[n];
        ++n;
    }
    sbuf[n] = '\0';
    (void)zf_write_file("A:\\LUT\\ZFSTEP.LOG", sbuf, n, (uint32_t *)0, -99);
}
#endif

static void __attribute__((noinline)) upgrade_plugin_text_cacheable(const ZfStubState *stub, ZfPluginState *st)
{
    uint64_t ttbr0 = stub->mapped_ttbr0;
    uint64_t va = (uint64_t)(uintptr_t)stub->plugin_base;
    uint64_t end = va + (uint64_t)stub->exec_bytes;
    int changed = 0;

    if (ttbr0 && va && stub->exec_bytes) {
        for (; va < end; va += 4096ull) {
            uint64_t *l1 = (uint64_t *)(uintptr_t)(ttbr0 & 0x0000fffffffff000ull);
            uint64_t e1 = l1[(va >> 30) & 0x1ffu];
            uint64_t *l2, *l3;
            uint64_t e2, e3;
            if ((e1 & 3u) != 3u) continue;
            l2 = (uint64_t *)(uintptr_t)(e1 & 0x0000fffffffff000ull);
            e2 = l2[(va >> 21) & 0x1ffu];
            if ((e2 & 3u) != 3u) continue;
            l3 = (uint64_t *)(uintptr_t)to_cacheable_alias(e2 & 0x0000fffffffff000ull);
            e3 = l3[(va >> 12) & 0x1ffu];
            if ((e3 & 3u) == 3u && ((e3 >> 2) & 7u) == 4u) {
                uint64_t *ep = &l3[(va >> 12) & 0x1ffu];
                *ep = (e3 & ~(7ull << 2)) | (3ull << 2);
                __asm__ volatile("dc civac, %0" :: "r"(ep) : "memory");
                changed = 1;
            }
        }
        if (changed) {
            __asm__ volatile(
                "dsb sy\n\t"
                "tlbi vmalle1is\n\t"
                "ic ialluis\n\t"
                "dsb ish\n\t"
                "isb"
                ::: "memory");
        }
    }
    st->text_par = at_s1e1r_raw((uint64_t)(uintptr_t)stub->plugin_base);
}

__attribute__((section(".text.entry"), visibility("default")))
int zf_plugin_init(ZfStubState *stub)
{
    ZfPluginState *st = zf_lut_state();
    if (!stub || stub->magic != ZF_STUB_MAGIC || stub->abi_version != ZF_STUB_ABI_VERSION) {
        return -1;
    }
    zero_u32((uint32_t *)zf_sync(), (uint32_t)(sizeof(ZfPluginSync) / 4u));
    zero_u32((uint32_t *)zf_fx_dedup(), (uint32_t)(sizeof(ZfFxDedup) / 4u));
    upgrade_plugin_text_cacheable(stub, st);

#ifdef ZFLUT_INIT_TRACE
    trace_step("STEP=0_ENTER\n");

    st->magic = ZFLUT_MAGIC;
    st->version = ZFLUT_VERSION;
    st->flags = stub->flags;
    st->plugin_version = stub->plugin_version;
    st->cntfrq_hz = read_cntfrq_el0();
    zf_lut_ensure_defaults();
    trace_step("STEP=1_DEFAULTS\n");

    if (!try_lock_loader(st)) return -1;
    load_config_on_boot_locked(st);
    unlock_loader(st);
    trace_step("STEP=2_CFG\n");

    if (st->flags & ZFLUT_FLAG_MENU_ENABLED) {
        zf_lut_attach_native_menu();
    }
    trace_step("STEP=3_MENU_COPY\n");

    /* Keep all 4 runtime callbacks referenced so --gc-sections preserves exact V6.4.4 layout */
    if (stub->flags == 0xdeadbeefu) {
        stub->plugin_state       = (void *)st;
        stub->ops.on_151_start   = &zf_lut_on_151_start;
        stub->ops.on_jpeg_encode = &zf_lut_on_jpeg_encode;
        stub->ops.on_lv_set_plane = (uint32_t (*)(void *, uint32_t, uint64_t *))0;
        stub->ops.on_raw_mcu     = &zf_lut_on_raw_mcu;
        stub->ops.on_str_lookup  = &zf_lut_str_lookup_c;
        __sync_synchronize();
    }
    return 1;
#else
    st->magic = ZFLUT_MAGIC;
    st->version = ZFLUT_VERSION;
    st->flags = stub->flags;
    st->plugin_version = stub->plugin_version;
    st->cntfrq_hz = read_cntfrq_el0();
    {
        uint64_t dczid;
        __asm__ volatile("mrs %0, dczid_el0" : "=r"(dczid));
        st->dczid_el0 = (uint32_t)dczid;
    }
    zf_lut_ensure_defaults();
    if (!st->still_sc0_obj) {
        uint8_t *raw_sc0 = (uint8_t *)0;
        uint32_t sc_type = 0u;
        void *sc_obj = alloc_zf_buf((uint32_t)sizeof(ZfStillFusedScratch) + 64u, &raw_sc0, &sc_type);
        if (sc_obj && raw_sc0) {
            uint64_t aligned = ((uint64_t)(uintptr_t)raw_sc0 + 63ull) & ~63ull;
            uint64_t cached  = zf_mem_to_cacheable(aligned, (uint64_t)sizeof(ZfStillFusedScratch));
            if (cached != 0ull) {
                zero_u32((uint32_t *)(uintptr_t)cached, (uint32_t)(sizeof(ZfStillFusedScratch) / 4u));
                dcache_civac_range((void *)(uintptr_t)cached, sizeof(ZfStillFusedScratch));
                st->still_sc0_obj = sc_obj;
                st->still_sc0_ptr = (uint8_t *)(uintptr_t)cached;
            } else {
                ZF_BUF_FREE(sc_obj);
            }
        }
    }
    if (!st->still_sc1_obj) {
        uint8_t *raw_sc1 = (uint8_t *)0;
        uint32_t sc_type = 0u;
        void *sc_obj = alloc_zf_buf((uint32_t)sizeof(ZfStillFusedScratch) + 64u, &raw_sc1, &sc_type);
        if (sc_obj && raw_sc1) {
            uint64_t aligned = ((uint64_t)(uintptr_t)raw_sc1 + 63ull) & ~63ull;
            uint64_t cached  = zf_mem_to_cacheable(aligned, (uint64_t)sizeof(ZfStillFusedScratch));
            if (cached != 0ull) {
                zero_u32((uint32_t *)(uintptr_t)cached, (uint32_t)(sizeof(ZfStillFusedScratch) / 4u));
                dcache_civac_range((void *)(uintptr_t)cached, sizeof(ZfStillFusedScratch));
                st->still_sc1_obj = sc_obj;
                st->still_sc1_ptr = (uint8_t *)(uintptr_t)cached;
            } else {
                ZF_BUF_FREE(sc_obj);
            }
        }
    }
    if (!st->lv_buf_obj) {
        static const struct { uint32_t cnt; uint32_t slot_sz; } k_lv_pools[2] = {
            { 4u, 0x00280000u }, /* 4 x 2.5 MiB = 10.0 MiB (EVF 1280x960 NV16 = 2.344 MiB) */
            { 3u, 0x00280000u }, /* 3 x 2.5 MiB =  7.5 MiB fallback */
        };
        uint32_t pi;
        for (pi = 0u; pi < 2u; ++pi) {
            uint8_t *raw_lv = (uint8_t *)0;
            uint32_t lv_type = 0u;
            uint32_t total_sz = k_lv_pools[pi].cnt * k_lv_pools[pi].slot_sz;
            void *lv_obj = alloc_zf_buf(total_sz + 64u, &raw_lv, &lv_type);
            if (lv_obj && raw_lv) {
                uint64_t aligned = ((uint64_t)(uintptr_t)raw_lv + 63ull) & ~63ull;
                uint64_t cached  = zf_mem_to_cacheable(aligned, (uint64_t)total_sz);
                if (cached != 0ull && zf_mem_to_pa(aligned, (uint64_t)total_sz) != 0ull) {
                    dcache_civac_range((void *)(uintptr_t)cached, (size_t)total_sz);
                    st->lv_buf_obj           = lv_obj;
                    st->lv_buf_ptr           = (uint8_t *)(uintptr_t)cached;
                    st->lv_shadow_nc_base    = aligned;
                    st->lv_shadow_wbwa_base  = cached;
                    st->lv_shadow_slot_bytes = k_lv_pools[pi].slot_sz;
                    st->lv_shadow_slot_count = k_lv_pools[pi].cnt;
                    break;
                }
                ZF_BUF_FREE(lv_obj);
            }
        }
    }

    zf_isp_mipu_init();
    zf_isp_mipu_attach_lv_upload_hooks();
    zf_png_service_init();
    zf_photo_fx_init();
    zf_photo_fx_attach_gfx_hook();

    /* Attach native Zf 50-row Photo Shooting Menu & 0x061c Picker dynamically in RW RAM */
    if (st->flags & ZFLUT_FLAG_MENU_ENABLED) {
        zf_lut_attach_native_menu();
    }

    /* Defer ZFLUT.CFG / .cube SD card load to the first queued job so
     * zf_stub_on_lv_set_plane(plane_id == 1) never stalls between Y and UV commits. */

    /* Export plugin diagnostic state & register all V7.0 runtime callbacks into stub */
    stub->plugin_state        = (void *)st;
    stub->ops.on_151_start    = &zf_lut_on_151_start;
    stub->ops.on_jpeg_encode  = &zf_lut_on_jpeg_encode;
    stub->ops.on_lv_set_plane = &zf_photo_fx_on_lv_set_plane;
    stub->ops.on_raw_mcu      = &zf_lut_on_raw_mcu;
    stub->ops.on_str_lookup   = &zf_lut_str_lookup_c;
    stub->ops.on_mipu_before  = &zf_mipu_on_before;
    stub->ops.on_mipu_after   = &zf_mipu_on_after;
    __sync_synchronize();
    zf_isp_mipu_arm_hooks();
    return 0;
#endif
}
