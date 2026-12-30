/* SPDX-License-Identifier: GPL-3.0-only */
/* Nikon Zf C3.01 in-camera 3D LUT runtime (V4):
 *  - Automatic VFS directory enumeration (0x402e4120): scans A:\LUT, B:\LUT, A:\, B:\
 *    for up to 32 arbitrary-filename *.cube / *.cub / *.z8c files (supports UTF-16LE CJK LFN!)
 *  - Legacy LUT1..LUT6 / ZFLUT fallback if directory enumeration finds 0 files
 *  - Pure-integer streaming .cube parser + CRC-32 .z8c binary loader
 *  - Still JPEG NV16 (4:2:2) deduplicated in-place 3D LUT (RAW untouched)
 *  - LiveView LCD/EVF NV12 (4:2:0) tear-free ping-pong shadow 3D LUT preview
 *
 * Strictly freestanding AArch64 scalar (-mgeneral-regs-only -ffixed-x18).
 */
#include "zf_lut_state.h"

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
#define ZF_DIR_ENUM        ((zf_dir_enum_fn)0x402e4120ull)
#define ZF_BUF_ALLOC       ((zf_alloc_fn)0x410173b8ull)
#define ZF_BUF_FREE        ((zf_free_fn)0x410176a0ull)
#define ZF_DISP_SET_PLANE  ((zf_disp_set_plane_fn)0x402b37e0ull)
#define ZF_GET_UI_PAGE     ((zf_get_ui_page_fn)0x403e49d4ull)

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

/* Verified Zf C3.01 EL1 memory bounds */
#define ZF_SYSRAM_LO   0x0000000a00000000ull
#define ZF_SYSRAM_HI   0x0000000a40000000ull
#define ZF_IMGRAM_LO   0x0000000840000000ull
#define ZF_IMGRAM_HI   0x0000000900000000ull

#define ZF_ENGINE151_STILL_BASE 0x15100000ull

/* Single contiguous allocation for Z8Cube (217,196 B) + 4 MiB cache */
#define ZFLUT_CACHE_OFFSET 0x00036000u /* 221,184 B (> sizeof(Z8Cube), 4 KiB aligned) */
#define ZFLUT_ALLOC_BYTES  (ZFLUT_CACHE_OFFSET + Z8_CACHE_BYTES) /* 4,415,488 B (~4.21 MiB) */

/* Persistent ping-pong LiveView NV12 shadow allocation (2 x 1280x960 NV12) */
#define ZFLUT_LV_Y_BYTES    0x0012c000u /* 1280 * 960 = 1,228,800 B */
#define ZFLUT_LV_UV_BYTES   0x00096000u /* 1280 * 480 = 614,400 B */
#define ZFLUT_LV_SLOT_BYTES (ZFLUT_LV_Y_BYTES + ZFLUT_LV_UV_BYTES) /* 0x1c2000 = 1,843,200 B */
#define ZFLUT_LV_ALLOC_BYTES (ZFLUT_LV_SLOT_BYTES * 2u)            /* 0x384000 = 3,686,400 B */

#define ZFLUT_BOUNCE_BYTES 1024u       /* Low-DRAM stack bounce for A:\ NoC group12 DMA */
#define CACHE_LINE_BYTES   64u

static const uint8_t k_file_magic[8] = { 'Z', 'F', 'L', 'U', 'T', '8', 'C', '1' };

static inline void dcache_civac_range(const void *addr, size_t size)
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
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
}

static inline void dcache_cvac_range(void *addr, size_t size)
{
    uintptr_t p, end;
    if (!addr || !size) {
        return;
    }
    p = ((uintptr_t)addr) & ~(uintptr_t)(CACHE_LINE_BYTES - 1u);
    end = (uintptr_t)addr + size;
    while (p < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        p += CACHE_LINE_BYTES;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t crc32_ieee(const uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xffffffffu;
    uint32_t i, bit;
    for (i = 0; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (bit = 0; bit < 8u; ++bit) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

static void zero_u32(uint32_t *dst, uint32_t words)
{
    uint32_t i;
    for (i = 0; i < words; ++i) {
        dst[i] = 0u;
    }
}

static uint32_t ascii_upper(uint32_t c)
{
    if (c >= 'a' && c <= 'z') {
        return c - ('a' - 'A');
    }
    return c;
}

static void copy_str(char *dst, uint32_t cap, const char *src)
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

static uint32_t append_u32_ascii(char *dst, uint32_t pos, uint32_t val)
{
    if (val >= 100u) {
        dst[pos++] = (char)('0' + (val / 100u));
        dst[pos++] = (char)('0' + ((val / 10u) % 10u));
        dst[pos++] = (char)('0' + (val % 10u));
    } else if (val >= 10u) {
        dst[pos++] = (char)('0' + (val / 10u));
        dst[pos++] = (char)('0' + (val % 10u));
    } else {
        dst[pos++] = (char)('0' + val);
    }
    return pos;
}

static void format_strength_strings(ZfLutState *st)
{
    static const uint16_t k_zh_pfx[] = u"LUT \u5f3a\u5ea6: "; /* LUT 强度:  */
    static const uint16_t k_en_pfx[] = u"LUT Strength: ";
    char pct_buf[8];
    uint32_t pct = st->strength_pct;
    uint32_t n = 0u, i = 0u, j = 0u;
    if (pct > 100u) pct = 100u;
    n = append_u32_ascii(pct_buf, 0u, pct);
    pct_buf[n++] = '%';
    pct_buf[n] = '\0';

    while (k_zh_pfx[i] != 0u && i < 16u) {
        st->strength_utf16_zh[i] = k_zh_pfx[i];
        ++i;
    }
    for (j = 0u; j < n && i + 1u < 24u; ++j) {
        st->strength_utf16_zh[i++] = (uint16_t)(uint8_t)pct_buf[j];
    }
    st->strength_utf16_zh[i] = 0u;

    i = 0u;
    while (k_en_pfx[i] != 0u && i < 16u) {
        st->strength_utf16_en[i] = k_en_pfx[i];
        ++i;
    }
    for (j = 0u; j < n && i + 1u < 24u; ++j) {
        st->strength_utf16_en[i++] = (uint16_t)(uint8_t)pct_buf[j];
    }
    st->strength_utf16_en[i] = 0u;
}

void zf_lut_ensure_defaults(void)
{
    ZfLutState *st = zf_lut_state();
    if (__atomic_load_n(&st->v5_inited, __ATOMIC_ACQUIRE) == 0u) {
        if (__atomic_exchange_n(&st->v5_inited, 1u, __ATOMIC_ACQ_REL) == 0u) {
            st->strength_pct = 100u;
            st->shortcut_mode = ZFLUT_SHORTCUT_FN_DIAL;
            format_strength_strings(st);
        }
    }
}

/* Extract the raw display name (skipping leading "<n>: ") from slot->utf16 and compute visual width units
 * (ASCII = 1 unit, CJK/wide > 0x7f = 2 units) so the Photo Shooting Menu badge never overlaps '>'. */
static void update_summary_label(ZfLutState *st)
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

    if (st->lv_mode != 0u) {
        /* Photo-only badge: "L3-P" (100%) or "L3-50P" (<100%, <=6 chars, zero clip) */
        buf[p++] = 'L';
        p = append_u32_ascii(buf, p, slot);
        buf[p++] = '-';
        if (pct < 100u) {
            p = append_u32_ascii(buf, p, pct);
        }
        buf[p++] = 'P';
        buf[p] = '\0';
        st->summary_utf16_bytes = ascii_to_utf16(st->summary_utf16, 32u, buf);
        return;
    }

    if (pct < 100u) {
        /* Compact strength badge: "L9 50%" / "L9 0%" (<=6 chars, zero clip) */
        buf[p++] = 'L';
        p = append_u32_ascii(buf, p, slot);
        buf[p++] = ' ';
        p = append_u32_ascii(buf, p, pct);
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
    p = append_u32_ascii(buf, p, slot);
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
    if (!obj || u < ZF_SYSRAM_LO || u >= ZF_SYSRAM_HI) {
        return (uint8_t *)0;
    }
    slot = *(uint8_t ***)((uint8_t *)obj + 8u);
    if (!slot) {
        return (uint8_t *)0;
    }
    return *slot;
}

static void *alloc_zf_buf(uint32_t bytes, uint8_t **out_ptr, uint32_t *out_type)
{
    void *obj = ZF_BUF_ALLOC(0u, 0x6fu, bytes);
    uint8_t *buf = buffer_from_alloc_obj(obj);
    if (obj && buf) {
        *out_ptr = buf;
        if (out_type) *out_type = 0x6fu;
        return obj;
    }
    if (obj) {
        ZF_BUF_FREE(obj);
    }
    obj = ZF_BUF_ALLOC(0u, 0x68u, bytes);
    buf = buffer_from_alloc_obj(obj);
    if (obj && buf) {
        *out_ptr = buf;
        if (out_type) *out_type = 0x68u;
        return obj;
    }
    if (obj) {
        ZF_BUF_FREE(obj);
    }
    *out_ptr = (uint8_t *)0;
    return (void *)0;
}

/* Bounce-buffered exact read through 64B-aligned low-DRAM stack buffer so
 * primary SDHCI (A:\) NoC group12 DMA works into any target DRAM region. */
static int read_exact(int fd, uint8_t *dst, uint32_t total)
{
    __attribute__((aligned(64))) uint8_t bounce[ZFLUT_BOUNCE_BYTES];
    uint32_t done = 0;
    while (done < total) {
        uint32_t want = total - done;
        uint32_t got = 0;
        uint32_t i;
        if (want > ZFLUT_BOUNCE_BYTES) {
            want = ZFLUT_BOUNCE_BYTES;
        }
        if (ZF_FILE_READ(fd, bounce, want, &got) < 0 || got == 0u) {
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
    uint32_t len = utf16_len(name);
    uint32_t dot = len;
    uint32_t i;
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
        if (elen == 4u &&
            ascii_upper(e[0]) == 'C' && ascii_upper(e[1]) == 'U' &&
            ascii_upper(e[2]) == 'B' && ascii_upper(e[3]) == 'E') {
            *out_stem_len = dot;
            return 1;
        }
        if (elen == 3u &&
            ascii_upper(e[0]) == 'C' && ascii_upper(e[1]) == 'U' &&
            ascii_upper(e[2]) == 'B') {
            *out_stem_len = dot;
            return 1;
        }
        if (elen == 3u &&
            ascii_upper(e[0]) == 'Z' && ascii_upper(e[1]) == '8' &&
            ascii_upper(e[2]) == 'C') {
            *out_stem_len = dot;
            return 2;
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
            if (g >= 2u && g <= Z8_GRID_MAX) {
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
    ZfLutState *st = zf_lut_state();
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
    __atomic_fetch_add(&st->dir_entries_seen, 1u, __ATOMIC_RELAXED);

    if (st->scan_raw_count >= ZFLUT_MAX_SLOTS) {
        return 0;
    }
    /* Skip directories (0x10) and volume labels (0x08) */
    if (ent->attr & (0x10u | 0x08u)) {
        return 0;
    }
    /* Skip empty, dot, or macOS resource-fork entries (._*) */
    if (ent->short_name[0] == '\0' || ent->short_name[0] == '.') {
        return 0;
    }
    if (ent->lfn[0] == (uint16_t)'.' && ent->lfn[1] == (uint16_t)'_') {
        return 0;
    }
    /* Reject > 4 MiB files immediately */
    if (ent->size_hi != 0u || ent->size_lo > 4u * 1024u * 1024u) {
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

    /* Deduplicate against already queued paths */
    for (i = 0u; i < st->scan_raw_count; ++i) {
        if (str_eq_ci(st->slots[i].path, full_path)) {
            return 0;
        }
    }

    /* Stage raw candidate into slots[scan_raw_count]; Phase B will open & validate.
     * Temporarily stash has_lfn inside slot->grid (overwritten in Phase B). */
    slot = &st->slots[st->scan_raw_count++];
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

static int enum_one_dir(ZfLutState *st, char drive, const char *enum_path, const char *open_prefix)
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

/* Legacy fallback probe when directory enumeration finds 0 files */
static int probe_legacy_path(ZfLutState *st, uint32_t idx, char drive,
                             const char *rel_path, const char *fallback_name)
{
    char full_path[48];
    int fd;
    __attribute__((aligned(64))) uint8_t head[256];
    uint32_t got = 0;
    ZfLutSlot *slot;
    uint16_t name_u16[32];

    full_path[0] = drive;
    full_path[1] = ':';
    full_path[2] = '\\';
    copy_str(full_path + 3, sizeof(full_path) - 3u, rel_path);

    fd = ZF_FILE_OPEN(full_path, 0u, 0x20u);
    if (drive == 'A') {
        if (st->open_a_fd < 0) st->open_a_fd = fd;
    } else {
        if (st->open_b_fd < 0) st->open_b_fd = fd;
    }
    if (fd < 0) {
        return 0;
    }
    if (ZF_FILE_READ(fd, head, (uint32_t)sizeof(head), &got) < 0 || got < 16u) {
        ZF_FILE_CLOSE(fd);
        return 0;
    }
    ZF_FILE_CLOSE(fd);

    slot = &st->slots[idx];
    slot->valid = 1u;
    slot->drive = (uint8_t)drive;
    copy_str(slot->path, sizeof(slot->path), full_path);

    if (got >= sizeof(ZfLutFileHeader) && is_z8c_magic(head)) {
        const ZfLutFileHeader *hdr = (const ZfLutFileHeader *)head;
        if (!check_z8c_header(hdr)) {
            slot->valid = 0u;
            return 0;
        }
        slot->is_cube_text = 0u;
        slot->grid = 0u;
        copy_str(slot->label, sizeof(slot->label),
                 (hdr->name[0] >= 0x20u && hdr->name[0] < 0x7fu) ? (const char *)hdr->name : fallback_name);
        (void)utf8_to_utf16_chars(name_u16, 32u, slot->label);
    } else {
        char title[40];
        slot->is_cube_text = 1u;
        (void)parse_cube_header(head, got, title, sizeof(title), &slot->grid);
        copy_str(slot->label, sizeof(slot->label), title[0] ? title : fallback_name);
        (void)utf8_to_utf16_chars(name_u16, 32u, slot->label);
    }
    format_slot_menu_utf16(slot, idx + 1u, name_u16);
    return 1;
}

static void lock_loader(ZfLutState *st)
{
    while (__atomic_exchange_n(&st->loader_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
        __asm__ volatile("yield" ::: "memory");
    }
}

static void unlock_loader(ZfLutState *st)
{
    __atomic_store_n(&st->loader_lock, 0u, __ATOMIC_RELEASE);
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

/* Scan A:\LUT, B:\LUT, A:\, B:\ via ZF_DIR_ENUM (up to 32 LUTs), validate headers,
 * build UTF-16LE labels, and rebuild dynamic picker menu rows (zero empty rows). */
static uint32_t scan_cards_locked(ZfLutState *st)
{
    char prev_active_path[48];
    char drives[2];
    uint32_t raw_n, valid_n = 0u, i, j;

    prev_active_path[0] = '\0';
    if (st->active_slot > 0u && st->active_slot <= st->slot_count &&
        st->slots[st->active_slot - 1u].valid) {
        copy_str(prev_active_path, sizeof(prev_active_path), st->slots[st->active_slot - 1u].path);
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
     * and choose best display name (LFN stem preferred; meaningful TITLE for generic names). */
    raw_n = st->scan_raw_count;
    for (i = 0u; i < raw_n; ++i) {
        ZfLutSlot tmp;
        __attribute__((aligned(64))) uint8_t head[256];
        uint32_t got = 0u;
        int fd;
        uint16_t final_name[32];
        uint32_t stem_chars;
        int from_lfn;
        int use_title;

        copy_slot(&tmp, &st->slots[i]);
        from_lfn = (tmp.grid != 0u);
        tmp.grid = 0u;
        fd = ZF_FILE_OPEN(tmp.path, 0u, 0x20u);
        stem_chars = utf16_len(tmp.utf16);
        /* On FAT32 (no LFN), prefer meaningful UTF-8 TITLE over 8.3 short alias;
         * on exFAT (true LFN), keep LFN unless filename is generic (LUT1..LUT6/ZFLUT). */
        use_title = (!from_lfn) || is_generic_stem_u16(tmp.utf16, stem_chars);

        if (tmp.drive == 'A') {
            if (st->open_a_fd < 0) st->open_a_fd = fd;
        } else {
            if (st->open_b_fd < 0) st->open_b_fd = fd;
        }
        if (fd < 0) {
            continue;
        }
        if (ZF_FILE_READ(fd, head, (uint32_t)sizeof(head), &got) < 0 || got < 16u) {
            ZF_FILE_CLOSE(fd);
            continue;
        }
        ZF_FILE_CLOSE(fd);

        for (j = 0u; j <= stem_chars && j < 31u; ++j) {
            final_name[j] = tmp.utf16[j];
        }
        final_name[31] = 0u;

        if (got >= sizeof(ZfLutFileHeader) && is_z8c_magic(head)) {
            const ZfLutFileHeader *hdr = (const ZfLutFileHeader *)head;
            if (!check_z8c_header(hdr)) {
                continue;
            }
            tmp.is_cube_text = 0u;
            tmp.grid = 0u;
            if (use_title && hdr->name[0] >= 0x20u && hdr->name[0] < 0x7fu) {
                copy_str(tmp.label, sizeof(tmp.label), (const char *)hdr->name);
                (void)utf8_to_utf16_chars(final_name, 28u, (const char *)hdr->name);
            }
        } else {
            char title[48];
            if (!tmp.is_cube_text) {
                continue; /* .z8c file without valid ZFLUT8C1 header */
            }
            if (!parse_cube_header(head, got, title, sizeof(title), &tmp.grid)) {
                continue; /* Reject binary/corrupt/macOS AppleDouble ._* files */
            }
            if (use_title && title[0] != '\0') {
                copy_str(tmp.label, sizeof(tmp.label), title);
                (void)utf8_to_utf16_chars(final_name, 28u, title);
            }
        }

        /* Keep clean stem in tmp.utf16 for sorting before prefixing "<idx>: " */
        for (j = 0u; j < 32u; ++j) {
            tmp.utf16[j] = final_name[j];
        }
        tmp.valid = 1u;
        copy_slot(&st->slots[valid_n++], &tmp);
    }

    /* Deterministic sort by display name (case-insensitive ASCII, codepoint order for Unicode) */
    for (i = 1u; i < valid_n; ++i) {
        ZfLutSlot key;
        copy_slot(&key, &st->slots[i]);
        j = i;
        while (j > 0u && cmp_u16_ci(key.utf16, st->slots[j - 1u].utf16) < 0) {
            copy_slot(&st->slots[j], &st->slots[j - 1u]);
            --j;
        }
        copy_slot(&st->slots[j], &key);
    }

    /* Format final "<1..32>: <name>" UTF-16LE menu strings */
    for (i = 0u; i < valid_n; ++i) {
        uint16_t raw_name[32];
        for (j = 0u; j < 32u; ++j) {
            raw_name[j] = st->slots[i].utf16[j];
        }
        format_slot_menu_utf16(&st->slots[i], i + 1u, raw_name);
    }

    /* Legacy fixed-slot fallback if directory enumeration found 0 files */
    if (valid_n == 0u) {
        static const char *const k_legacy[6][4] = {
            { "LUT1.CUBE", "LUT1~1.CUB", "LUT1.CUB", "LUT1.Z8C" },
            { "LUT2.CUBE", "LUT2~1.CUB", "LUT2.CUB", "LUT2.Z8C" },
            { "LUT3.CUBE", "LUT3~1.CUB", "LUT3.CUB", "LUT3.Z8C" },
            { "LUT4.CUBE", "LUT4~1.CUB", "LUT4.CUB", "LUT4.Z8C" },
            { "LUT5.CUBE", "LUT5~1.CUB", "LUT5.CUB", "LUT5.Z8C" },
            { "LUT6.CUBE", "LUT6~1.CUB", "LUT6.CUB", "LUT6.Z8C" },
        };
        static const char *const k_fb[6] = {
            "LUT 1", "LUT 2", "LUT 3", "LUT 4", "LUT 5", "LUT 6"
        };
        uint32_t s, d, c;
        for (s = 0u; s < 6u && valid_n < ZFLUT_MAX_SLOTS; ++s) {
            int matched = 0;
            for (d = 0u; d < 2u && !matched; ++d) {
                for (c = 0u; c < 4u && !matched; ++c) {
                    if (probe_legacy_path(st, valid_n, drives[d], k_legacy[s][c], k_fb[s])) {
                        valid_n++;
                        matched = 1;
                    }
                }
            }
        }
        if (valid_n == 0u) {
            for (d = 0u; d < 2u && valid_n == 0u; ++d) {
                if (probe_legacy_path(st, 0u, drives[d], "ZFLUT.Z8C", "ZFLUT") ||
                    probe_legacy_path(st, 0u, drives[d], "ZFLUT.CUB", "ZFLUT") ||
                    probe_legacy_path(st, 0u, drives[d], "ZFLUT~1.CUB", "ZFLUT") ||
                    probe_legacy_path(st, 0u, drives[d], "ZFLUT.CUBE", "ZFLUT")) {
                    valid_n = 1u;
                }
            }
        }
    }

    for (i = valid_n; i < ZFLUT_MAX_SLOTS; ++i) {
        st->slots[i].valid = 0u;
    }
    st->slot_count = valid_n;

    /* Preserve active slot index if the previously active LUT path is still present after rescan */
    if (prev_active_path[0] != '\0' && st->active_slot != 0u) {
        uint32_t matched_slot = 0u;
        for (i = 0u; i < valid_n; ++i) {
            if (str_eq_ci(st->slots[i].path, prev_active_path)) {
                matched_slot = i + 1u;
                break;
            }
        }
        st->active_slot = matched_slot;
    }

    zf_lut_rebuild_picker_rows();
    __atomic_store_n(&st->scan_attempted, 1u, __ATOMIC_RELEASE);
    update_summary_label(st);
    return valid_n;
}

uint32_t zf_lut_scan_cards(void)
{
    ZfLutState *st = zf_lut_state();
    uint32_t n;
    lock_loader(st);
    n = scan_cards_locked(st);
    unlock_loader(st);
    return n;
}

/* Stream-parse a raw Adobe .cube text file through 1 KiB low-DRAM stack bounce buffer. */
static int load_cube_text_stream(int fd, Z8Cube *cube, uint32_t *out_bytes, uint32_t *out_lines)
{
    __attribute__((aligned(64))) uint8_t bounce[ZFLUT_BOUNCE_BYTES];
    char line[128];
    uint32_t line_len = 0;
    uint32_t total_bytes = 0;
    uint32_t total_lines = 0;
    int first_byte = 1;
    uint8_t bom_skip = 0;

    z8_cube_init(cube);
    for (;;) {
        uint32_t got = 0;
        uint32_t i;
        if (ZF_FILE_READ(fd, bounce, ZFLUT_BOUNCE_BYTES, &got) < 0) {
            return -21;
        }
        if (got == 0u) {
            break;
        }
        total_bytes += got;
        if (total_bytes > 4u * 1024u * 1024u) {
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
                if (!z8_cube_line(cube, line)) {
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
        if (!z8_cube_line(cube, line)) {
            *out_bytes = total_bytes;
            *out_lines = total_lines;
            return -23;
        }
    }
    *out_bytes = total_bytes;
    *out_lines = total_lines;
    if (!z8_cube_finish(cube)) {
        return -25;
    }
    return 0;
}

/* Atomically switch active LUT: 0 = OFF (SAFE bypass), 1..slot_count = load & publish. */
static int32_t select_slot_locked(ZfLutState *st, uint32_t slot_1based)
{
    int fd = -1;
    void *new_obj = (void *)0;
    uint8_t *new_buf = (uint8_t *)0;
    void *old_obj = (void *)0;
    const Z8Cube *old_cube = (const Z8Cube *)0;
    Z8Cube *cube;
    uint32_t *cache;
    uint32_t alloc_type = 0;
    const ZfLutSlot *slot;

    if (slot_1based == 0u) {
        z8_ctl_disable(&st->ctl);
        old_obj = st->owned_buf_obj;
        st->owned_buf_obj = (void *)0;
        st->owned_buf_ptr = (uint8_t *)0;
        st->cache = (uint32_t *)0;
        st->active_slot = 0u;
        st->loaded_grid = 0u;
        st->load_rc = 0;
        __atomic_fetch_add(&st->swap_count, 1u, __ATOMIC_RELAXED);
        if (old_obj) {
            ZF_BUF_FREE(old_obj);
        }
        update_summary_label(st);
        return 0;
    }

    if (slot_1based > st->slot_count || !st->slots[slot_1based - 1u].valid) {
        st->load_rc = -10;
        return -10;
    }
    slot = &st->slots[slot_1based - 1u];

    fd = ZF_FILE_OPEN(slot->path, 0u, 0x20u);
    if (fd < 0) {
        st->load_rc = -10;
        return -10;
    }

    new_obj = alloc_zf_buf(ZFLUT_ALLOC_BYTES, &new_buf, &alloc_type);
    if (!new_obj || !new_buf) {
        st->load_rc = -13;
        goto fail;
    }
    st->alloc_type_used = alloc_type;
    cube = (Z8Cube *)new_buf;

    if (slot->is_cube_text) {
        uint32_t nbytes = 0, nlines = 0;
        int prc = load_cube_text_stream(fd, cube, &nbytes, &nlines);
        st->bytes_read = nbytes;
        st->parse_lines = nlines;
        st->crc_expected = 0u;
        st->crc_actual = 0u;
        if (prc != 0) {
            st->load_rc = prc;
            goto fail;
        }
    } else {
        ZfLutFileHeader hdr;
        int n = read_exact(fd, (uint8_t *)&hdr, (uint32_t)sizeof(hdr));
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
        n = read_exact(fd, (uint8_t *)cube, (uint32_t)sizeof(Z8Cube));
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

    ZF_FILE_CLOSE(fd);
    fd = -1;

    cache = (uint32_t *)(new_buf + ZFLUT_CACHE_OFFSET);
    zero_u32(cache, Z8_CACHE_WORDS);

    if ((st->flags & ZFLUT_FLAG_LIVEVIEW) && !st->lv_buf_ptr) {
        uint8_t *lv_ptr = (uint8_t *)0;
        void *lv_obj = alloc_zf_buf(ZFLUT_LV_ALLOC_BYTES, &lv_ptr, (uint32_t *)0);
        if (lv_obj && lv_ptr) {
            st->lv_buf_obj = lv_obj;
            __atomic_store_n(&st->lv_buf_ptr, lv_ptr, __ATOMIC_RELEASE);
        }
    }

    old_obj = st->owned_buf_obj;
    if (!z8_ctl_publish(&st->ctl, cube, &old_cube)) {
        st->load_rc = -17;
        goto fail;
    }
    st->owned_buf_obj = new_obj;
    st->owned_buf_ptr = new_buf;
    __atomic_store_n(&st->cache, cache, __ATOMIC_RELEASE);
    st->active_slot = slot_1based;
    st->loaded_grid = cube->grid;
    st->load_rc = 0;
    __atomic_fetch_add(&st->swap_count, 1u, __ATOMIC_RELAXED);
    update_summary_label(st);

    if (old_obj && old_obj != new_obj) {
        ZF_BUF_FREE(old_obj);
    }
    return 0;

fail:
    if (fd >= 0) {
        ZF_FILE_CLOSE(fd);
    }
    if (new_obj) {
        ZF_BUF_FREE(new_obj);
    }
    return st->load_rc;
}

int32_t zf_lut_select_slot(uint32_t slot_1based)
{
    ZfLutState *st = zf_lut_state();
    int32_t rc;
    zf_lut_ensure_defaults();
    lock_loader(st);
    if (!st->scan_attempted) {
        (void)scan_cards_locked(st);
    }
    rc = select_slot_locked(st, slot_1based);
    unlock_loader(st);
    return rc;
}

/* Atomically change LUT strength (0..100%) and invalidate the 4 MiB cache with zero SD I/O. */
static void set_strength_locked(ZfLutState *st, uint32_t pct)
{
    uint32_t *cache;
    if (pct > 100u) {
        pct = 100u;
    }
    if (st->strength_pct == pct) {
        format_strength_strings(st);
        update_summary_label(st);
        return;
    }
    z8_ctl_reconfigure_begin(&st->ctl);
    __atomic_store_n(&st->strength_pct, pct, __ATOMIC_RELEASE);
    cache = __atomic_load_n(&st->cache, __ATOMIC_ACQUIRE);
    if (cache) {
        zero_u32(cache, Z8_CACHE_WORDS);
    }
    z8_ctl_reconfigure_end(&st->ctl);
    format_strength_strings(st);
    update_summary_label(st);
}

void zf_lut_set_strength(uint32_t pct)
{
    ZfLutState *st = zf_lut_state();
    zf_lut_ensure_defaults();
    lock_loader(st);
    set_strength_locked(st, pct);
    unlock_loader(st);
}

/* Menu row click: clean 20% steps 100 -> 80 -> 60 -> 40 -> 20 -> 0 -> 100 */
void zf_lut_cycle_strength_menu(void)
{
    ZfLutState *st = zf_lut_state();
    uint32_t cur, next;
    zf_lut_ensure_defaults();
    cur = st->strength_pct;
    if (cur == 0u) {
        next = 100u;
    } else if (cur <= 20u) {
        next = 0u;
    } else {
        next = ((cur - 1u) / 20u) * 20u;
    }
    zf_lut_set_strength(next);
}

void zf_lut_cycle_shortcut_mode(void)
{
    ZfLutState *st = zf_lut_state();
    zf_lut_ensure_defaults();
    st->shortcut_mode = (st->shortcut_mode + 1u) % ZFLUT_SHORTCUT_COUNT;
    st->fn_held_lv = 0u;
    st->fn_used_dial = 0u;
}

/* Drain lock-free pending shortcut/dial requests safely from LiveView / JPEG task context. */
static void apply_pending_controls(ZfLutState *st)
{
    int32_t sd = __atomic_load_n(&st->pending_slot_delta, __ATOMIC_RELAXED);
    int32_t td = __atomic_load_n(&st->pending_strength_delta, __ATOMIC_RELAXED);
    if (sd == 0 && td == 0) {
        return;
    }
    lock_loader(st);
    sd = __atomic_exchange_n(&st->pending_slot_delta, 0, __ATOMIC_ACQ_REL);
    td = __atomic_exchange_n(&st->pending_strength_delta, 0, __ATOMIC_ACQ_REL);

    if (sd != 0) {
        if (!st->scan_attempted) {
            (void)scan_cards_locked(st);
        }
        if (st->slot_count > 0u) {
            int32_t total = (int32_t)st->slot_count + 1; /* 0 (Off) .. slot_count */
            int32_t next = ((int32_t)st->active_slot + sd) % total;
            if (next < 0) {
                next += total;
            }
            (void)select_slot_locked(st, (uint32_t)next);
        }
    }
    if (td != 0) {
        int32_t next_pct = (int32_t)st->strength_pct + td;
        if (next_pct < 0) next_pct = 0;
        if (next_pct > 100) next_pct = 100;
        set_strength_locked(st, (uint32_t)next_pct);
    }
    unlock_loader(st);
}

/* Hook 4: 0x40d2a7dc root 52-byte raw MCU hardware input ingestion (lock-free, <1 us).
 * Copies raw_52b -> filtered_52b and masks intercepted LiveView LUT shortcut buttons/dials
 * BEFORE stock broadcasts to Shooting/WB/Histogram/Video AND UI tasks.
 * Raw 52B layout (verified at 0x40d2a200..0x40d2a278):
 *   +0x00: uint32_t btn0 (bit 14=0x4000 Fn, bit 13=0x2000 AE-L)
 *   +0x04: uint32_t btn1 (bit 13=0x2000 REC/Movie, bit 15=0x8000 MENU)
 *   +0x10: int32_t  main_dial (signed detent delta)
 *   +0x14: int32_t  sub_dial  (signed detent delta)
 */
void *zf_lut_on_raw_mcu(const void *raw_52b, void *filtered_52b)
{
    ZfLutState *st = zf_lut_state();
    const uint8_t *src = (const uint8_t *)raw_52b;
    uint8_t *dst = (uint8_t *)filtered_52b;
    const uint16_t *ui_page;
    uint32_t i, mode, cur0, cur1, prev0, prev1, press0, rel0, press1, rel1;
    int32_t main_dial, sub_dial;
    int in_lv;

    for (i = 0u; i < 52u; ++i) {
        dst[i] = src[i];
    }

    st->magic = ZFLUT_MAGIC;
    st->version = ZFLUT_VERSION;
    zf_lut_ensure_defaults();
    __atomic_fetch_add(&st->hits_input_total, 1u, __ATOMIC_RELAXED);

    cur0      = *(const uint32_t *)(dst + 0x00u);
    cur1      = *(const uint32_t *)(dst + 0x04u);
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

    /* Strictly limit interception to LiveView shooting screen (ui_page->type == 5, pid=0x061d).
     * Inside Photo/Setup Menus (type==2), Pickers, and Playback, pass 100% through to stock. */
    ui_page = (const uint16_t *)ZF_GET_UI_PAGE();
    in_lv = (ui_page && ui_page[0] == 5u) ? 1 : 0;
    mode = st->shortcut_mode;

    /* Handle physical releases of any buttons we previously masked so stock never sees phantom edges */
    if (rel0 & 0x4000u) {
        if (st->fn_held_lv) {
            if (!st->fn_used_dial && in_lv && mode == ZFLUT_SHORTCUT_FN_DIAL) {
                __atomic_fetch_add(&st->pending_slot_delta, 1, __ATOMIC_ACQ_REL);
                __atomic_fetch_add(&st->hits_shortcut_lut, 1u, __ATOMIC_RELAXED);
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

    if (in_lv && mode != ZFLUT_SHORTCUT_OFF) {
        if (mode == ZFLUT_SHORTCUT_FN_DIAL) {
            if (press0 & 0x4000u) {
                st->fn_held_lv = 1u;
                st->fn_used_dial = 0u;
                st->raw_masked_btn0 |= 0x4000u;
            }
            if ((cur0 & 0x4000u) && st->fn_held_lv) {
                if (main_dial != 0) {
                    int32_t step = (main_dial > 0) ? 1 : -1;
                    st->fn_used_dial = 1u;
                    __atomic_fetch_add(&st->pending_slot_delta, step, __ATOMIC_ACQ_REL);
                    __atomic_fetch_add(&st->hits_shortcut_lut, 1u, __ATOMIC_RELAXED);
                    *(int32_t *)(dst + 0x10u) = 0;
                }
                if (sub_dial != 0) {
                    int32_t step = (sub_dial > 0) ? 10 : -10;
                    st->fn_used_dial = 1u;
                    __atomic_fetch_add(&st->pending_strength_delta, step, __ATOMIC_ACQ_REL);
                    __atomic_fetch_add(&st->hits_shortcut_strength, 1u, __ATOMIC_RELAXED);
                    *(int32_t *)(dst + 0x14u) = 0;
                }
            }
        } else if (mode == ZFLUT_SHORTCUT_REC) {
            if (press1 & 0x2000u) {
                st->raw_masked_btn1 |= 0x2000u;
                __atomic_fetch_add(&st->pending_slot_delta, 1, __ATOMIC_ACQ_REL);
                __atomic_fetch_add(&st->hits_shortcut_lut, 1u, __ATOMIC_RELAXED);
            }
        } else if (mode == ZFLUT_SHORTCUT_AEL) {
            if (press0 & 0x2000u) {
                st->raw_masked_btn0 |= 0x2000u;
                __atomic_fetch_add(&st->pending_slot_delta, 1, __ATOMIC_ACQ_REL);
                __atomic_fetch_add(&st->hits_shortcut_lut, 1u, __ATOMIC_RELAXED);
            }
        }
    }

    /* Apply active button masks to filtered 52-byte packet before stock sees it */
    if (st->raw_masked_btn0) {
        *(uint32_t *)(dst + 0x00u) = cur0 & ~st->raw_masked_btn0;
    }
    if (st->raw_masked_btn1) {
        *(uint32_t *)(dst + 0x04u) = cur1 & ~st->raw_masked_btn1;
    }

    return filtered_52b;
}

static void maybe_autoload_slot1(ZfLutState *st)
{
    if (!(st->flags & ZFLUT_FLAG_AUTOLOAD_CARD)) {
        return;
    }
    if (__atomic_load_n(&st->scan_attempted, __ATOMIC_ACQUIRE)) {
        return;
    }
    lock_loader(st);
    if (!st->scan_attempted) {
        uint32_t n = scan_cards_locked(st);
        if (n > 0u) {
            (void)select_slot_locked(st, 1u);
        } else {
            st->load_rc = -10;
        }
    }
    unlock_loader(st);
}

/* ---------------- Hook 1: engine151 start (still capture epoch) ---------------- */

void zf_lut_on_151_start(const void *engine)
{
    ZfLutState *st = zf_lut_state();
    uintptr_t e = (uintptr_t)engine;
    uint64_t base;

    st->magic = ZFLUT_MAGIC;
    st->version = ZFLUT_VERSION;

    if (!engine || e < ZF_SYSRAM_LO || e >= ZF_SYSRAM_HI || (e & 7u)) {
        return;
    }
    base = *(const uint64_t *)((const uint8_t *)engine + 8u);
    if (base == ZF_ENGINE151_STILL_BASE) {
        __atomic_fetch_add(&st->capture_epoch, 1u, __ATOMIC_ACQ_REL);
        __atomic_fetch_add(&st->hits_151_still, 1u, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&st->hits_151_other, 1u, __ATOMIC_RELAXED);
    }
}

/* ---------------- Hook 2: Still JPEG NV16 (4:2:2) in-place grading ---------------- */

static int is_valid_img_plane(uint64_t addr, uint64_t bytes)
{
    if (addr < ZF_IMGRAM_LO || addr >= ZF_IMGRAM_HI) {
        return 0;
    }
    if ((addr & 15u) != 0u) {
        return 0;
    }
    if (bytes == 0u || bytes > (ZF_IMGRAM_HI - addr)) {
        return 0;
    }
    return 1;
}

static int dedup_contains(const ZfLutState *st, uint32_t epoch, uint64_t y_addr, uint64_t uv_addr)
{
    unsigned i;
    for (i = 0; i < ZFLUT_DEDUP_SLOTS; ++i) {
        const ZfDedupEntry *e = &st->dedup[i];
        if (e->y_addr == y_addr && e->uv_addr == uv_addr && e->epoch == epoch && epoch != 0u) {
            return 1;
        }
    }
    return 0;
}

static int is_black_letterbox_row(const uint8_t *yr, const uint8_t *uvr, uint32_t w)
{
    uint32_t x;
    for (x = 0; x < w; ++x) {
        if (yr[x] != 0u || uvr[x] != 128u) {
            return 0;
        }
    }
    return 1;
}

static void dedup_record(ZfLutState *st, uint32_t epoch, uint64_t y_addr, uint64_t uv_addr,
                         uint32_t w, uint32_t h)
{
    uint32_t idx = st->dedup_next & (ZFLUT_DEDUP_SLOTS - 1u);
    st->dedup[idx].y_addr = y_addr;
    st->dedup[idx].uv_addr = uv_addr;
    st->dedup[idx].epoch = epoch;
    st->dedup[idx].width = w;
    st->dedup[idx].height = h;
    st->dedup[idx].pad = 0u;
    st->dedup_next = idx + 1u;
}

void zf_lut_on_jpeg_encode(const void *local_desc)
{
    ZfLutState *st = zf_lut_state();
    const Z8Cube *cube = (const Z8Cube *)0;
    uint32_t *cache;
    uint32_t gen = 0u;
    uint64_t inner, y_addr, uv_addr;
    const uint8_t *desc;
    uint32_t fmt, lay, y_stride, uv_stride, w, h, epoch, strength;
    uint64_t plane_bytes;
    uint8_t *y_ptr, *uv_ptr;
    uint32_t row;
    uint64_t misses = 0u;

    st->magic = ZFLUT_MAGIC;
    st->version = ZFLUT_VERSION;
    zf_lut_ensure_defaults();
    __atomic_fetch_add(&st->hits_jpeg_total, 1u, __ATOMIC_RELAXED);

    maybe_autoload_slot1(st);
    apply_pending_controls(st);

    if (!z8_ctl_read_begin(&st->ctl, &cube, &gen)) {
        __atomic_fetch_add(&st->hits_bypass, 1u, __ATOMIC_RELAXED);
        return;
    }
    strength = __atomic_load_n(&st->strength_pct, __ATOMIC_ACQUIRE);
    if (strength == 0u) {
        __atomic_fetch_add(&st->hits_bypass, 1u, __ATOMIC_RELAXED);
        goto out;
    }

    cache = (uint32_t *)((uintptr_t)cube + ZFLUT_CACHE_OFFSET);

    if (!local_desc) {
        st->last_invalid_rc = 1u;
        __atomic_fetch_add(&st->hits_invalid, 1u, __ATOMIC_RELAXED);
        goto out;
    }
    inner = *(const uint64_t *)local_desc;
    if (inner < ZF_SYSRAM_LO || inner >= ZF_SYSRAM_HI || (inner & 7u) != 0u) {
        st->last_invalid_rc = 2u;
        __atomic_fetch_add(&st->hits_invalid, 1u, __ATOMIC_RELAXED);
        goto out;
    }
    desc = (const uint8_t *)(uintptr_t)inner;
    fmt = *(const uint32_t *)(desc + 0x00u);
    lay = *(const uint32_t *)(desc + 0x04u);
    y_stride  = *(const uint16_t *)(desc + 0x08u);
    uv_stride = *(const uint16_t *)(desc + 0x0au);
    w = *(const uint16_t *)(desc + 0x10u);
    h = *(const uint16_t *)(desc + 0x12u);
    y_addr  = *(const uint64_t *)(desc + 0x18u);
    uv_addr = *(const uint64_t *)(desc + 0x20u);

    if (fmt != 1u || lay != 0u) {
        st->last_invalid_rc = 3u;
        __atomic_fetch_add(&st->hits_invalid, 1u, __ATOMIC_RELAXED);
        goto out;
    }
    if (w < 2u || w > 6144u || h < 2u || h > 4096u ||
        y_stride != uv_stride || y_stride < w || y_stride > 8192u) {
        st->last_invalid_rc = 4u;
        __atomic_fetch_add(&st->hits_invalid, 1u, __ATOMIC_RELAXED);
        goto out;
    }
    plane_bytes = (uint64_t)y_stride * (uint64_t)h;
    if (!is_valid_img_plane(y_addr, plane_bytes) ||
        !is_valid_img_plane(uv_addr, plane_bytes)) {
        st->last_invalid_rc = 5u;
        __atomic_fetch_add(&st->hits_invalid, 1u, __ATOMIC_RELAXED);
        goto out;
    }
    if ((y_addr < uv_addr + plane_bytes) && (uv_addr < y_addr + plane_bytes)) {
        st->last_invalid_rc = 6u;
        __atomic_fetch_add(&st->hits_invalid, 1u, __ATOMIC_RELAXED);
        goto out;
    }

    epoch = __atomic_load_n(&st->capture_epoch, __ATOMIC_ACQUIRE);
    if (epoch == 0u) {
        epoch = 1u;
    }
    if (dedup_contains(st, epoch, y_addr, uv_addr)) {
        __atomic_fetch_add(&st->hits_dedup_skip, 1u, __ATOMIC_RELAXED);
        goto out;
    }

    y_ptr = (uint8_t *)(uintptr_t)y_addr;
    uv_ptr = (uint8_t *)(uintptr_t)uv_addr;

    dcache_civac_range(y_ptr, (size_t)plane_bytes);
    dcache_civac_range(uv_ptr, (size_t)plane_bytes);

    {
        uint32_t r_start = 0u;
        uint32_t r_end = h;
        if (w <= 320u && h <= 240u) {
            while (r_start < r_end &&
                   is_black_letterbox_row(y_ptr + (size_t)r_start * y_stride,
                                          uv_ptr + (size_t)r_start * uv_stride, w)) {
                r_start++;
            }
            while (r_end > r_start &&
                   is_black_letterbox_row(y_ptr + (size_t)(r_end - 1u) * y_stride,
                                          uv_ptr + (size_t)(r_end - 1u) * uv_stride, w)) {
                r_end--;
            }
        }
        for (row = r_start; row < r_end; ++row) {
            uint8_t *yr = y_ptr + (size_t)row * y_stride;
            uint8_t *uvr = uv_ptr + (size_t)row * uv_stride;
            misses += z8_cache_row_strength(cube, cache, yr, uvr, yr, uvr, w, strength);
        }
    }

    dcache_cvac_range(y_ptr, (size_t)plane_bytes);
    dcache_cvac_range(uv_ptr, (size_t)plane_bytes);

    dedup_record(st, epoch, y_addr, uv_addr, w, h);
    __atomic_fetch_add(&st->hits_graded, 1u, __ATOMIC_RELAXED);
    __atomic_fetch_add(&st->total_misses, misses, __ATOMIC_RELAXED);
    __atomic_fetch_add(&st->total_pixels, (uint64_t)w * (uint64_t)h, __ATOMIC_RELAXED);

out:
    z8_ctl_read_end(&st->ctl);
}

/* ---------------- Hook 3: LiveView LCD/EVF NV12 WYSIWYG Preview ---------------- */

static int is_valid_dram_plane(uint64_t addr, uint64_t bytes)
{
    if ((addr & 15u) != 0u || bytes == 0u) {
        return 0;
    }
    if (addr >= ZF_SYSRAM_LO && addr < ZF_SYSRAM_HI && bytes <= (ZF_SYSRAM_HI - addr)) {
        return 1;
    }
    if (addr >= ZF_IMGRAM_LO && addr < ZF_IMGRAM_HI && bytes <= (ZF_IMGRAM_HI - addr)) {
        return 1;
    }
    return 0;
}

uint32_t zf_lut_on_lv_set_plane(void *unit, uint32_t plane_id, uint64_t *addr_box)
{
    ZfLutState *st = zf_lut_state();
    uint32_t unit_idx;
    const Z8Cube *cube = (const Z8Cube *)0;
    uint32_t gen = 0u;
    uint32_t *cache;
    uint8_t *lv_buf;
    const volatile uint32_t *regs;
    uint32_t fmt, sz, vw, vh, ys, cs, slot, strength;
    uint64_t y_src, uv_src, y_bytes, uv_bytes;
    uint8_t *y_dst, *uv_dst;
    uint64_t y_dst_box, uv_dst_box;
    uint32_t r0, r1, row;

    st->magic = ZFLUT_MAGIC;
    st->version = ZFLUT_VERSION;
    zf_lut_ensure_defaults();

    if (!unit || !addr_box || plane_id > 1u) {
        return ZF_DISP_SET_PLANE(unit, plane_id, addr_box);
    }

    unit_idx = (*(const uint32_t *)unit == 0x1c8u) ? 1u : 0u;

    if (plane_id == 0u) {
        st->lv_pending_y[unit_idx] = *addr_box;
        if ((st->flags & ZFLUT_FLAG_LIVEVIEW) && st->lv_mode == 0u &&
            __atomic_load_n(&st->strength_pct, __ATOMIC_ACQUIRE) > 0u &&
            __atomic_load_n(&st->ctl.active, __ATOMIC_ACQUIRE) != 0u) {
            return 0u;
        }
        return ZF_DISP_SET_PLANE(unit, 0u, addr_box);
    }

    __atomic_fetch_add(&st->hits_lv_calls, 1u, __ATOMIC_RELAXED);

    if ((st->flags & (ZFLUT_FLAG_AUTOLOAD_CARD | ZFLUT_FLAG_LIVEVIEW)) ==
        (ZFLUT_FLAG_AUTOLOAD_CARD | ZFLUT_FLAG_LIVEVIEW) &&
        st->hits_lv_calls >= 45u &&
        !__atomic_load_n(&st->scan_attempted, __ATOMIC_ACQUIRE)) {
        maybe_autoload_slot1(st);
    }
    apply_pending_controls(st);

    y_src = st->lv_pending_y[unit_idx];
    uv_src = *addr_box;

    if (!(st->flags & ZFLUT_FLAG_LIVEVIEW) || st->lv_mode != 0u ||
        __atomic_load_n(&st->strength_pct, __ATOMIC_ACQUIRE) == 0u) {
        __atomic_fetch_add(&st->hits_lv_bypass, 1u, __ATOMIC_RELAXED);
        if (y_src != 0u) {
            (void)ZF_DISP_SET_PLANE(unit, 0u, &y_src);
        }
        return ZF_DISP_SET_PLANE(unit, 1u, addr_box);
    }

    if (!z8_ctl_read_begin(&st->ctl, &cube, &gen)) {
        __atomic_fetch_add(&st->hits_lv_bypass, 1u, __ATOMIC_RELAXED);
        if (y_src != 0u) {
            (void)ZF_DISP_SET_PLANE(unit, 0u, &y_src);
        }
        return ZF_DISP_SET_PLANE(unit, 1u, addr_box);
    }
    strength = __atomic_load_n(&st->strength_pct, __ATOMIC_ACQUIRE);
    if (strength == 0u) {
        z8_ctl_read_end(&st->ctl);
        __atomic_fetch_add(&st->hits_lv_bypass, 1u, __ATOMIC_RELAXED);
        if (y_src != 0u) {
            (void)ZF_DISP_SET_PLANE(unit, 0u, &y_src);
        }
        return ZF_DISP_SET_PLANE(unit, 1u, addr_box);
    }

    lv_buf = __atomic_load_n(&st->lv_buf_ptr, __ATOMIC_ACQUIRE);
    if (!lv_buf || __atomic_exchange_n(&st->lv_busy, 1u, __ATOMIC_ACQUIRE) != 0u) {
        z8_ctl_read_end(&st->ctl);
        __atomic_fetch_add(&st->hits_lv_bypass, 1u, __ATOMIC_RELAXED);
        if (y_src != 0u) {
            (void)ZF_DISP_SET_PLANE(unit, 0u, &y_src);
        }
        return ZF_DISP_SET_PLANE(unit, 1u, addr_box);
    }

    regs = *(const volatile uint32_t * const *)((const uint8_t *)unit + 8u);
    if (!regs) {
        st->last_lv_invalid_rc = 1u;
        goto fallback_passthrough;
    }
    fmt = regs[0x200u / 4u] & 31u;
    sz  = regs[0x208u / 4u];
    vw  = sz & 0xffffu;
    vh  = (sz >> 16) & 0x3fffu;
    ys  = regs[0x250u / 4u] & 0xffffu;
    cs  = regs[0x254u / 4u] & 0xffffu;
    st->lv_last_fmt = fmt;
    st->lv_last_w = vw;
    st->lv_last_h = vh;
    st->lv_last_y = y_src;
    st->lv_last_uv = uv_src;

    if (fmt != 4u || vw < 16u || vw > 1280u || vh < 16u || vh > 960u || (vh & 1u) != 0u ||
        ys < vw || ys > 1280u || cs < vw || cs > 1280u) {
        st->last_lv_invalid_rc = 2u;
        goto fallback_passthrough;
    }
    y_bytes = (uint64_t)ys * (uint64_t)vh;
    uv_bytes = (uint64_t)cs * (uint64_t)(vh >> 1);
    if (y_bytes > ZFLUT_LV_Y_BYTES || uv_bytes > ZFLUT_LV_UV_BYTES ||
        !is_valid_dram_plane(y_src, y_bytes) || !is_valid_dram_plane(uv_src, uv_bytes)) {
        st->last_lv_invalid_rc = 3u;
        goto fallback_passthrough;
    }

    slot = st->lv_pingpong ^ 1u;
    y_dst = lv_buf + (size_t)slot * ZFLUT_LV_SLOT_BYTES;
    uv_dst = y_dst + ZFLUT_LV_Y_BYTES;
    cache = (uint32_t *)((uintptr_t)cube + ZFLUT_CACHE_OFFSET);

    dcache_civac_range((const void *)(uintptr_t)y_src, (size_t)y_bytes);
    dcache_civac_range((const void *)(uintptr_t)uv_src, (size_t)uv_bytes);

    for (row = 0u; row < vh; row += 2u) {
        const uint8_t *sy0 = (const uint8_t *)(uintptr_t)y_src + (size_t)row * ys;
        const uint8_t *sy1 = sy0 + ys;
        const uint8_t *sc  = (const uint8_t *)(uintptr_t)uv_src + (size_t)(row >> 1) * cs;
        uint8_t *dy0 = y_dst + (size_t)row * ys;
        uint8_t *dy1 = dy0 + ys;
        uint8_t *dc  = uv_dst + (size_t)(row >> 1) * cs;
        (void)z8_cache_row_nv12_strength(cube, cache, sy0, sy1, sc, dy0, dy1, dc, vw, strength);
    }

    dcache_cvac_range(y_dst, (size_t)y_bytes);
    dcache_cvac_range(uv_dst, (size_t)uv_bytes);

    y_dst_box = (uint64_t)(uintptr_t)y_dst;
    uv_dst_box = (uint64_t)(uintptr_t)uv_dst;
    r0 = ZF_DISP_SET_PLANE(unit, 0u, &y_dst_box);
    r1 = ZF_DISP_SET_PLANE(unit, 1u, &uv_dst_box);
    st->lv_pingpong = slot;
    __atomic_fetch_add(&st->hits_lv_graded, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&st->lv_busy, 0u, __ATOMIC_RELEASE);
    z8_ctl_read_end(&st->ctl);
    return r0 ? r0 : r1;

fallback_passthrough:
    __atomic_fetch_add(&st->hits_lv_invalid, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&st->lv_busy, 0u, __ATOMIC_RELEASE);
    z8_ctl_read_end(&st->ctl);
    (void)ZF_DISP_SET_PLANE(unit, 0u, &y_src);
    return ZF_DISP_SET_PLANE(unit, 1u, addr_box);
}
