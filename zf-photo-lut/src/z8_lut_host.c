/* SPDX-License-Identifier: GPL-3.0-only */
/* Scalar, integer-only Zf AArch64 port of YCX81/z8-extended V71.7.
 * Includes pure-integer .cube text parser (z8_cube_line), tetrahedral RGB
 * interpolation, 4 MiB tagged NV16 (4:2:2) row kernel, and NV12 (4:2:0)
 * 2-row LiveView kernel sharing the exact same 4 MiB tagged cache.
 * Derived from commit 80f3a63bf7f56cbee4738c138c46f388f0c49529.
 */
#include "z8_lut_host.h"

enum {
    Z8_UNIT    = 1000000,
    Z8_MINIMUM = 1,
    Z8_MAXIMUM = 2,
    Z8_RANGE   = 4,
    Z8_STYLE   = 8
};

static inline uint32_t cache_load(const uint32_t *p)
{
#if defined(__GNUC__) && !defined(__TINYC__)
    return __atomic_load_n(p, __ATOMIC_RELAXED);
#else
    return *(const volatile uint32_t *)p;
#endif
}

static inline void cache_store(uint32_t *p, uint32_t value)
{
#if defined(__GNUC__) && !defined(__TINYC__)
    __atomic_store_n(p, value, __ATOMIC_RELAXED);
#else
    *(volatile uint32_t *)p = value;
#endif
}

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static char *skip_ws(char *p) { while (is_space(*p)) ++p; return p; }
static int at_end(const char *p) { return !*p || *p == '#'; }

static int match_token(char **cursor, const char *word)
{
    char *p = *cursor;
    while (*word && *p == *word) {
        ++word;
        ++p;
    }
    if (*word || (*p && !is_space(*p) && *p != '#')) {
        return 0;
    }
    *cursor = skip_ws(p);
    return 1;
}

/* Pure-integer decimal/scientific-notation parser -> micro-units (1e-6). */
static int parse_number(char **cursor, int32_t *result)
{
    char *p = skip_ws(*cursor);
    int negative = (*p == '-');
    uint64_t mantissa = 0u;
    int fraction = 0;
    int digits = 0;
    int power;

    if (*p == '+' || *p == '-') {
        ++p;
    }
    while (is_digit(*p)) {
        if (++digits > 12) {
            return 0;
        }
        mantissa = mantissa * 10u + (unsigned)(*p++ - '0');
    }
    if (*p == '.') {
        ++p;
        while (is_digit(*p)) {
            if (digits < 12) {
                mantissa = mantissa * 10u + (unsigned)(*p - '0');
                ++digits;
                ++fraction;
            }
            ++p;
        }
    }
    if (!digits) {
        return 0;
    }
    power = 6 - fraction;
    if (*p == 'e' || *p == 'E') {
        int minus;
        int exponent = 0;
        ++p;
        minus = (*p == '-');
        if (*p == '+' || *p == '-') {
            ++p;
        }
        if (!is_digit(*p)) {
            return 0;
        }
        while (is_digit(*p)) {
            exponent = exponent * 10 + (*p++ - '0');
            if (exponent > 20) {
                return 0;
            }
        }
        power += minus ? -exponent : exponent;
    }
    if (*p && !is_space(*p) && *p != '#') {
        return 0;
    }
    while (power < 0) {
        if (power == -1) {
            mantissa = (mantissa + 5u) / 10u;
        } else {
            mantissa /= 10u;
        }
        ++power;
    }
    while (power > 0) {
        if (mantissa > 10000000u) {
            return 0;
        }
        mantissa *= 10u;
        --power;
    }
    if (mantissa > 100000000u) {
        return 0;
    }
    *result = negative ? -(int32_t)mantissa : (int32_t)mantissa;
    *cursor = skip_ws(p);
    return 1;
}

static int parse_numbers(char *p, int32_t *values, unsigned count)
{
    unsigned i;
    for (i = 0u; i < count; ++i) {
        if (!parse_number(&p, &values[i])) {
            return 0;
        }
    }
    return at_end(p);
}

void z8_cube_init(Z8Cube *cube)
{
    unsigned c;
    if (!cube) {
        return;
    }
    cube->grid = 0;
    cube->count = 0;
    cube->flags = 0;
    for (c = 0; c < 3; c++) {
        cube->low[c] = 0;
        cube->high[c] = Z8_UNIT;
    }
}

int z8_cube_line(Z8Cube *cube, char *line)
{
    char *p;
    uint32_t n;
    int32_t rgb[3];
    unsigned c;

    if (!cube || !line) {
        return 0;
    }
    p = skip_ws(line);
    if (match_token(&p, "#LUMIXPHOTOSTYLE")) {
        if ((cube->flags & Z8_STYLE) || !match_token(&p, "STD") || !at_end(p)) {
            return 0;
        }
        cube->flags |= Z8_STYLE;
        return 1;
    }
    if (at_end(p)) {
        return 1;
    }
    if (!cube->count && match_token(&p, "TITLE")) {
        return 1;
    }
    if (!cube->count && match_token(&p, "LUT_3D_SIZE")) {
        unsigned grid = 0u;
        if (cube->grid || !is_digit(*p)) {
            return 0;
        }
        while (is_digit(*p)) {
            grid = grid * 10u + (unsigned)(*p++ - '0');
            if (grid > Z8_GRID_MAX) {
                return 0;
            }
        }
        if (grid < 2u || !at_end(skip_ws(p))) {
            return 0;
        }
        cube->grid = grid;
        return 1;
    }
    if (!cube->count && match_token(&p, "DOMAIN_MIN")) {
        if ((cube->flags & (Z8_MINIMUM | Z8_RANGE)) || !parse_numbers(p, cube->low, 3u)) {
            return 0;
        }
        cube->flags |= Z8_MINIMUM;
        return 1;
    }
    if (!cube->count && match_token(&p, "DOMAIN_MAX")) {
        if ((cube->flags & (Z8_MAXIMUM | Z8_RANGE)) || !parse_numbers(p, cube->high, 3u)) {
            return 0;
        }
        cube->flags |= Z8_MAXIMUM;
        return 1;
    }
    if (!cube->count && match_token(&p, "LUT_3D_INPUT_RANGE")) {
        int32_t range[2];
        if ((cube->flags & (Z8_MINIMUM | Z8_MAXIMUM | Z8_RANGE)) || !parse_numbers(p, range, 2u)) {
            return 0;
        }
        for (c = 0u; c < 3u; ++c) {
            cube->low[c] = range[0];
            cube->high[c] = range[1];
        }
        cube->flags |= Z8_RANGE;
        return 1;
    }
    n = cube->grid;
    if (!n || cube->count >= n * n * n || !parse_numbers(p, rgb, 3u)) {
        return 0;
    }
    for (c = 0u; c < 3u; ++c) {
        int32_t value = rgb[c] < 0 ? 0 : (rgb[c] > Z8_UNIT ? Z8_UNIT : rgb[c]);
        cube->rgb[cube->count][c] = (uint16_t)(((uint64_t)value * 65535u + (uint64_t)Z8_UNIT / 2u) / (uint64_t)Z8_UNIT);
    }
    ++cube->count;
    return 1;
}

static unsigned coordinate(const Z8Cube *cube, unsigned c, unsigned v)
{
    int64_t offset = (int64_t)v * Z8_UNIT - (int64_t)cube->low[c] * 255;
    int64_t span = ((int64_t)cube->high[c] - cube->low[c]) * 255;
    unsigned top = (cube->grid - 1u) * 256u;
    if (offset <= 0) {
        return 0;
    }
    if (offset >= span) {
        return top;
    }
    return (unsigned)((offset * (int64_t)top + span / 2) / span);
}

int z8_cube_finish(Z8Cube *cube)
{
    unsigned c, v;
    uint32_t n;
    if (!cube) {
        return 0;
    }
    n = cube->grid;
    if (n < 2u || n > Z8_GRID_MAX || cube->count != n * n * n) {
        return 0;
    }
    for (c = 0; c < 3; c++) {
        if (cube->high[c] <= cube->low[c]) {
            return 0;
        }
        for (v = 0; v < 256; v++) {
            cube->axis[c][v] = (uint16_t)coordinate(cube, c, v);
        }
    }
    return 1;
}

static inline unsigned reduce16_8(unsigned t)
{
    return (t - (t >> 8)) >> 8;
}

static inline uint8_t clamp_u8(int value)
{
    return (uint8_t)(value < 0 ? 0 : (value > 255 ? 255 : value));
}

#if defined(__GNUC__) && !defined(__TINYC__)
#define Z8_ALWAYS_INLINE static inline __attribute__((always_inline))
#else
#define Z8_ALWAYS_INLINE static inline
#endif

/* Register-unrolled bit-identical tetrahedral RGB lookup (eliminates stack arrays & loop overhead). */
Z8_ALWAYS_INLINE void z8_cube_rgb_regs(const Z8Cube *cube, unsigned n, unsigned n_m1,
                                       unsigned s1, unsigned s2,
                                       uint8_t rr, uint8_t gg, uint8_t bb,
                                       unsigned *or_p, unsigned *og_p, unsigned *ob_p)
{
    const unsigned p_r = cube->axis[0][rr];
    const unsigned p_g = cube->axis[1][gg];
    const unsigned p_b = cube->axis[2][bb];
    unsigned lo_r = p_r >> 8, fr = p_r & 255u;
    unsigned lo_g = p_g >> 8, fg = p_g & 255u;
    unsigned lo_b = p_b >> 8, fb = p_b & 255u;
    unsigned base, fa, fd, fe, sa, sd, se, w0, w1, w2, w3;
    const uint16_t *v0, *v1, *v2, *v3;
    (void)n;

    if (lo_r == n_m1) { lo_r--; fr = 256u; }
    if (lo_g == n_m1) { lo_g--; fg = 256u; }
    if (lo_b == n_m1) { lo_b--; fb = 256u; }
    base = lo_r + lo_g * s1 + lo_b * s2;

    fa = fr; sa = 1u;
    fd = fg; sd = s1;
    fe = fb; se = s2;
    if (fa < fd) {
        unsigned tf = fa, ts = sa;
        fa = fd; sa = sd;
        fd = tf; sd = ts;
    }
    if (fd < fe) {
        unsigned tf = fd, ts = sd;
        fd = fe; sd = se;
        fe = tf; se = ts;
    }
    if (fa < fd) {
        unsigned tf = fa, ts = sa;
        fa = fd; sa = sd;
        fd = tf; sd = ts;
    }

    w0 = 256u - fa;
    w1 = fa - fd;
    w2 = fd - fe;
    w3 = fe;
    v0 = cube->rgb[base];
    v1 = v0 + sa * 3u;
    v2 = v1 + sd * 3u;
    v3 = v2 + se * 3u;

    *or_p = reduce16_8(((w0 * v0[0] + w1 * v1[0] + w2 * v2[0] + w3 * v3[0]) + 32896u) >> 8);
    *og_p = reduce16_8(((w0 * v0[1] + w1 * v1[1] + w2 * v2[1] + w3 * v3[1]) + 32896u) >> 8);
    *ob_p = reduce16_8(((w0 * v0[2] + w1 * v1[2] + w2 * v2[2] + w3 * v3[2]) + 32896u) >> 8);
}

Z8_ALWAYS_INLINE void z8_cube_rgb_fast(const Z8Cube *cube, uint8_t rr, uint8_t gg, uint8_t bb, uint8_t out[3])
{
    const unsigned n = cube->grid;
    unsigned r, g, b;
    z8_cube_rgb_regs(cube, n, n - 1u, n, n * n, rr, gg, bb, &r, &g, &b);
    out[0] = (uint8_t)r;
    out[1] = (uint8_t)g;
    out[2] = (uint8_t)b;
}

void z8_cube_rgb(const Z8Cube *cube, uint8_t rr, uint8_t gg, uint8_t bb, uint8_t out[3])
{
    z8_cube_rgb_fast(cube, rr, gg, bb, out);
}

Z8_ALWAYS_INLINE Z8Chroma z8_cube_chroma_fast(unsigned cb, unsigned cr)
{
    int u = (int)cb - 128;
    int v = (int)cr - 128;
    Z8Chroma out;
    out.r = (91881 * v + 32768) >> 16;
    out.g = (-22554 * u - 46802 * v + 32768) >> 16;
    out.b = (116130 * u + 32768) >> 16;
    return out;
}

Z8Chroma z8_cube_chroma(unsigned cb, unsigned cr)
{
    return z8_cube_chroma_fast(cb, cr);
}

Z8_ALWAYS_INLINE uint32_t z8_cube_sample_hoisted(const Z8Cube *cube, unsigned n, unsigned n_m1,
                                                 unsigned s1, unsigned s2,
                                                 unsigned luma, Z8Chroma offset)
{
    unsigned r_u, g_u, b_u;
    int r, g, b;
    uint32_t y, cb, cr;
    z8_cube_rgb_regs(cube, n, n_m1, s1, s2,
                     clamp_u8((int)luma + offset.r),
                     clamp_u8((int)luma + offset.g),
                     clamp_u8((int)luma + offset.b),
                     &r_u, &g_u, &b_u);
    r = (int)r_u;
    g = (int)g_u;
    b = (int)b_u;
    y  = clamp_u8((19595 * r + 38470 * g + 7471 * b + 32768) >> 16);
    cb = clamp_u8(128 + ((-11059 * r - 21709 * g + 32768 * b + 32768) >> 16));
    cr = clamp_u8(128 + ((32768 * r - 27439 * g - 5329 * b + 32768) >> 16));
    return y | (cb << 8) | (cr << 16);
}

#if defined(__GNUC__) && !defined(__TINYC__)
__attribute__((noinline))
#endif
static uint32_t z8_cube_sample_fast(const Z8Cube *cube, unsigned luma, Z8Chroma offset)
{
    const unsigned n = cube->grid;
    return z8_cube_sample_hoisted(cube, n, n - 1u, n, n * n, luma, offset);
}

uint32_t z8_cube_sample(const Z8Cube *cube, unsigned luma, Z8Chroma offset)
{
    return z8_cube_sample_fast(cube, luma, offset);
}

Z8_ALWAYS_INLINE uint32_t z8_blend_sample(uint32_t graded, unsigned luma, unsigned cb, unsigned cr,
                                          uint32_t strength_pct, uint32_t inv)
{
    uint32_t gy  = graded & 0xffu;
    uint32_t gcb = (graded >> 8) & 0xffu;
    uint32_t gcr = (graded >> 16) & 0xffu;
    uint32_t by  = (luma * inv + gy  * strength_pct + 50u) / 100u;
    uint32_t bcb = (cb   * inv + gcb * strength_pct + 50u) / 100u;
    uint32_t bcr = (cr   * inv + gcr * strength_pct + 50u) / 100u;
    return by | (bcb << 8) | (bcr << 16);
}

uint32_t z8_cube_sample_strength(const Z8Cube *cube, unsigned luma, unsigned cb, unsigned cr,
                                 uint32_t strength_pct)
{
    uint32_t graded;
    if (strength_pct == 0u) {
        return luma | (cb << 8) | (cr << 16);
    }
    graded = z8_cube_sample_fast(cube, luma, z8_cube_chroma_fast(cb, cr));
    if (strength_pct >= 100u) {
        return graded;
    }
    return z8_blend_sample(graded, luma, cb, cr, strength_pct, 100u - strength_pct);
}

static inline uint32_t tag_for(unsigned cb, unsigned cr)
{
    return 1u + (cb >> 6) + ((cr >> 6) << 2);
}

void z8_cache_warm(const Z8Cube *cube, uint32_t *cache, uint32_t first, uint32_t end)
{
    if (!cube || !cache) {
        return;
    }
    if (end > Z8_CACHE_WORDS) {
        end = Z8_CACHE_WORDS;
    }
    while (first < end) {
        uint32_t group = first >> 8;
        uint32_t next = (group + 1u) << 8;
        uint32_t y;
        if (next > end) {
            next = end;
        }
        unsigned cb = 96u + ((group + 32u) & 63u);
        unsigned cr = 96u + (((group >> 6) + 32u) & 63u);
        uint32_t tag = tag_for(cb, cr) << 24;
        Z8Chroma offset = z8_cube_chroma_fast(cb, cr);
        uint32_t *page = cache + (group << 8);
        for (y = first & 255u; y < next - (group << 8); ++y) {
            cache_store(page + y, tag | z8_cube_sample_fast(cube, y, offset));
        }
        first = next;
    }
}

static inline uint32_t cache_fetch(const Z8Cube *cube, uint32_t *page,
                                   uint32_t tag, unsigned cb, unsigned cr,
                                   unsigned luma, uint32_t strength_pct, uint32_t *misses)
{
    uint32_t v = cache_load(page + luma);
    if ((v >> 24) != tag) {
        v = (tag << 24) | z8_cube_sample_strength(cube, luma, cb, cr, strength_pct);
        cache_store(page + luma, v);
        (*misses)++;
    }
    return v;
}

static uint32_t render_row_100(const Z8Cube *cube, uint32_t *cache,
                               const uint8_t *sy, const uint8_t *sc,
                               uint8_t *dy, uint8_t *dc, uint32_t width)
{
    uint32_t x, misses = 0u;
    const uint32_t n_px = width & ~1u;
    const unsigned n = cube->grid;
    const unsigned n_m1 = n - 1u;
    const unsigned s1 = n;
    const unsigned s2 = n * n;
    uint32_t prev_uv = 0xffffffffu;
    uint32_t prev_y = 0xffffffffu;
    uint32_t prev_val = 0u;
    uint32_t *page = cache;
    uint32_t tag = 0u, tag_hi = 0u;

    for (x = 0u; x < n_px; x += 2u) {
        unsigned cb = sc[x];
        unsigned cr = sc[x + 1u];
        uint32_t uv = cb | (cr << 8);
        unsigned y0 = sy[x];
        unsigned y1 = sy[x + 1u];
        uint32_t a, b;

        if (uv != prev_uv) {
            prev_uv = uv;
            prev_y = 0xffffffffu;
            page = cache + (((cr & 63u) << 14) | ((cb & 63u) << 8));
            tag = tag_for(cb, cr);
            tag_hi = tag << 24;
            a = cache_load(page + y0);
        } else if (y0 == prev_y) {
            a = prev_val;
        } else {
            a = cache_load(page + y0);
        }

        if ((a >> 24) != tag) {
            Z8Chroma off = z8_cube_chroma_fast(cb, cr);
            a = tag_hi | z8_cube_sample_hoisted(cube, n, n_m1, s1, s2, y0, off);
            cache_store(page + y0, a);
            misses++;
            if (y1 == y0) {
                b = a;
            } else {
                b = cache_load(page + y1);
                if ((b >> 24) != tag) {
                    b = tag_hi | z8_cube_sample_hoisted(cube, n, n_m1, s1, s2, y1, off);
                    cache_store(page + y1, b);
                    misses++;
                }
            }
        } else if (y1 == y0) {
            b = a;
        } else if (y1 == prev_y) {
            b = prev_val;
        } else {
            b = cache_load(page + y1);
            if ((b >> 24) != tag) {
                Z8Chroma off = z8_cube_chroma_fast(cb, cr);
                b = tag_hi | z8_cube_sample_hoisted(cube, n, n_m1, s1, s2, y1, off);
                cache_store(page + y1, b);
                misses++;
            }
        }

        prev_y = y1;
        prev_val = b;
        dy[x] = (uint8_t)a;
        dy[x + 1u] = (uint8_t)b;
        {
            uint32_t chroma = (a | b) - (((a ^ b) >> 1) & 0x007f7f00u);
            dc[x] = (uint8_t)(chroma >> 8);
            dc[x + 1u] = (uint8_t)(chroma >> 16);
        }
    }
    return misses;
}

static uint32_t render_row_blend(const Z8Cube *cube, uint32_t *cache,
                                 const uint8_t *sy, const uint8_t *sc,
                                 uint8_t *dy, uint8_t *dc, uint32_t width,
                                 uint32_t strength_pct)
{
    uint32_t x, misses = 0u;
    const uint32_t n_px = width & ~1u;
    const uint32_t inv = 100u - strength_pct;
    const unsigned n = cube->grid;
    const unsigned n_m1 = n - 1u;
    const unsigned s1 = n;
    const unsigned s2 = n * n;
    uint32_t prev_uv = 0xffffffffu;
    uint32_t prev_y = 0xffffffffu;
    uint32_t prev_val = 0u;
    uint32_t *page = cache;
    uint32_t tag = 0u, tag_hi = 0u;

    if (strength_pct == 0u) {
        if (sy != dy) {
            for (x = 0u; x < n_px; ++x) dy[x] = sy[x];
        }
        if (sc != dc) {
            for (x = 0u; x < n_px; ++x) dc[x] = sc[x];
        }
        return 0u;
    }

    for (x = 0u; x < n_px; x += 2u) {
        unsigned cb = sc[x];
        unsigned cr = sc[x + 1u];
        uint32_t uv = cb | (cr << 8);
        unsigned y0 = sy[x];
        unsigned y1 = sy[x + 1u];
        uint32_t a, b;

        if (uv != prev_uv) {
            prev_uv = uv;
            prev_y = 0xffffffffu;
            page = cache + (((cr & 63u) << 14) | ((cb & 63u) << 8));
            tag = tag_for(cb, cr);
            tag_hi = tag << 24;
            a = cache_load(page + y0);
        } else if (y0 == prev_y) {
            a = prev_val;
        } else {
            a = cache_load(page + y0);
        }

        if ((a >> 24) != tag) {
            Z8Chroma off = z8_cube_chroma_fast(cb, cr);
            uint32_t g0 = z8_cube_sample_hoisted(cube, n, n_m1, s1, s2, y0, off);
            a = tag_hi | z8_blend_sample(g0, y0, cb, cr, strength_pct, inv);
            cache_store(page + y0, a);
            misses++;
            if (y1 == y0) {
                b = a;
            } else {
                b = cache_load(page + y1);
                if ((b >> 24) != tag) {
                    uint32_t g1 = z8_cube_sample_hoisted(cube, n, n_m1, s1, s2, y1, off);
                    b = tag_hi | z8_blend_sample(g1, y1, cb, cr, strength_pct, inv);
                    cache_store(page + y1, b);
                    misses++;
                }
            }
        } else if (y1 == y0) {
            b = a;
        } else if (y1 == prev_y) {
            b = prev_val;
        } else {
            b = cache_load(page + y1);
            if ((b >> 24) != tag) {
                Z8Chroma off = z8_cube_chroma_fast(cb, cr);
                uint32_t g1 = z8_cube_sample_hoisted(cube, n, n_m1, s1, s2, y1, off);
                b = tag_hi | z8_blend_sample(g1, y1, cb, cr, strength_pct, inv);
                cache_store(page + y1, b);
                misses++;
            }
        }

        prev_y = y1;
        prev_val = b;
        dy[x] = (uint8_t)a;
        dy[x + 1u] = (uint8_t)b;
        {
            uint32_t chroma = (a | b) - (((a ^ b) >> 1) & 0x007f7f00u);
            dc[x] = (uint8_t)(chroma >> 8);
            dc[x + 1u] = (uint8_t)(chroma >> 16);
        }
    }
    return misses;
}

uint32_t z8_cache_row_strength(const Z8Cube *cube, uint32_t *cache,
                               const uint8_t *sy, const uint8_t *sc,
                               uint8_t *dy, uint8_t *dc, uint32_t width,
                               uint32_t strength_pct)
{
    if (!cube || !cache || !sy || !sc || !dy || !dc || width < 2u) {
        return 0;
    }
    if (strength_pct >= 100u) {
        return render_row_100(cube, cache, sy, sc, dy, dc, width);
    }
    return render_row_blend(cube, cache, sy, sc, dy, dc, width, strength_pct);
}

uint32_t z8_cache_row(const Z8Cube *cube, uint32_t *cache,
                      const uint8_t *sy, const uint8_t *sc,
                      uint8_t *dy, uint8_t *dc, uint32_t width)
{
    return z8_cache_row_strength(cube, cache, sy, sc, dy, dc, width, 100u);
}

uint32_t z8_cache_row_nv12_strength(const Z8Cube *cube, uint32_t *cache,
                                    const uint8_t *sy0, const uint8_t *sy1, const uint8_t *sc,
                                    uint8_t *dy0, uint8_t *dy1, uint8_t *dc, uint32_t width,
                                    uint32_t strength_pct)
{
    uint32_t x, misses = 0;
    const uint32_t n = width & ~1u;
    if (!cube || !cache || !sy0 || !sy1 || !sc || !dy0 || !dy1 || !dc || width < 2u) {
        return 0;
    }
    for (x = 0; x < n; x += 2u) {
        unsigned cb = sc[x];
        unsigned cr = sc[x + 1u];
        uint32_t *page = cache + (((cr & 63u) << 14) | ((cb & 63u) << 8));
        uint32_t tag = tag_for(cb, cr);
        unsigned yl[4] = { sy0[x], sy0[x + 1u], sy1[x], sy1[x + 1u] };
        uint32_t g[4];
        uint32_t cb_sum = 2u, cr_sum = 2u;
        unsigned k;
        for (k = 0u; k < 4u; ++k) {
            g[k] = cache_fetch(cube, page, tag, cb, cr, yl[k], strength_pct, &misses);
            cb_sum += (g[k] >> 8) & 0xffu;
            cr_sum += (g[k] >> 16) & 0xffu;
        }
        dy0[x] = (uint8_t)g[0];
        dy0[x + 1u] = (uint8_t)g[1];
        dy1[x] = (uint8_t)g[2];
        dy1[x + 1u] = (uint8_t)g[3];
        dc[x] = (uint8_t)(cb_sum >> 2);
        dc[x + 1u] = (uint8_t)(cr_sum >> 2);
    }
    return misses;
}

uint32_t z8_cache_row_nv12(const Z8Cube *cube, uint32_t *cache,
                           const uint8_t *sy0, const uint8_t *sy1, const uint8_t *sc,
                           uint8_t *dy0, uint8_t *dy1, uint8_t *dc, uint32_t width)
{
    return z8_cache_row_nv12_strength(cube, cache, sy0, sy1, sc, dy0, dy1, dc, width, 100u);
}
