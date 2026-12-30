/* SPDX-License-Identifier: GPL-3.0-only */
/* OKLab Perceptual Fitter: Z8Cube (17^3 or 33^3) -> EXPEED 7 MIPU 2A Grade (800 B).
 * Ported from Wayne-u/z52-fxcore z52_cube_fit_photo.c (zero libm, zero libc, zero heap).
 * Compiled with hardware scalar FP (WITHOUT -mgeneral-regs-only), invoked strictly via
 * callee-saved zf_mipu_fit_tramp() which preserves q0..q31, fpcr, fpsr, x19..x30. */
#include "zf_isp_mipu.h"

/* Exact IEC 61966-2-1 33-node sRGB EOTF: round(eotf(i/32) * 8192) for i=0..32 */
static const uint16_t k_srgb_eotf33[33] = {
       0,   20,   42,   74,  118,  173,  240,  322,
     417,  527,  652,  793,  950, 1125, 1316, 1526,
    1753, 2000, 2265, 2550, 2855, 3180, 3526, 3892,
    4280, 4690, 5122, 5576, 6053, 6552, 7075, 7622,
    8192
};

static inline float cf_clamp01(float x) { return (x < 0.0f) ? 0.0f : ((x > 1.0f) ? 1.0f : x); }
static inline float cf_fabs(float x)    { return (x < 0.0f) ? -x : x; }
static inline int32_t cf_iround(float x){ return (x >= 0.0f) ? (int32_t)(x + 0.5f) : (int32_t)(x - 0.5f); }

static inline float cf_sqrtf(float x)
{
    if (x <= 0.0f) return 0.0f;
#if defined(__aarch64__)
    float res;
    __asm__("fsqrt %s0, %s1" : "=w"(res) : "w"(x));
    return res;
#else
    union { float f; uint32_t u; } v = { .f = x };
    v.u = (v.u >> 1u) + 0x1fc00000u;
    float y = v.f;
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    return 0.5f * (y + x / y);
#endif
}

static inline float cf_cbrtf(float x)
{
    if (x <= 1e-12f) return 0.0f;
    union { float f; uint32_t u; } v = { .f = x };
    v.u = v.u / 3u + 0x2a517d3cu;
    float y = v.f;
    y = (2.0f * y + x / (y * y)) * (1.0f / 3.0f);
    y = (2.0f * y + x / (y * y)) * (1.0f / 3.0f);
    return (2.0f * y + x / (y * y)) * (1.0f / 3.0f);
}

static float cf_atan2f(float y, float x)
{
    const float k_pi = 3.14159265f, k_pi2 = 1.57079633f;
    float ax = cf_fabs(x), ay = cf_fabs(y);
    if (ax < 1e-9f && ay < 1e-9f) return 0.0f;
    float a = (ax > ay) ? (ay / ax) : (ax / ay);
    float s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = k_pi2 - r;
    if (x < 0.0f) r = k_pi - r;
    if (y < 0.0f) r = -r;
    return r;
}

static inline float cf_srgb_eotf(float v)
{
    float p = cf_clamp01(v) * 32.0f;
    uint32_t i = (uint32_t)p;
    float f, lo, hi;
    if (i >= 32u) return 1.0f;
    f = p - (float)i;
    lo = (float)k_srgb_eotf33[i];
    hi = (float)k_srgb_eotf33[i + 1u];
    return (lo + (hi - lo) * f) * (1.0f / 8192.0f);
}

static inline float cf_srgb_oetf(float lin)
{
    float y = cf_clamp01(lin) * 8192.0f;
    uint32_t lo = 0u, hi = 32u;
    while (hi - lo > 1u) {
        uint32_t mid = (lo + hi) >> 1u;
        if (y < (float)k_srgb_eotf33[mid]) hi = mid;
        else lo = mid;
    }
    float y0 = (float)k_srgb_eotf33[lo];
    float dy = (float)k_srgb_eotf33[hi] - y0;
    float t = (dy > 1e-5f) ? ((y - y0) / dy) : 0.0f;
    return ((float)lo + t) * (1.0f / 32.0f);
}

typedef struct { float L, a, b; } CfOklab;

static inline CfOklab cf_srgb_to_oklab(float r, float g, float b)
{
    float lr = cf_srgb_eotf(r), lg = cf_srgb_eotf(g), lb = cf_srgb_eotf(b);
    float l = 0.41222147f * lr + 0.53633254f * lg + 0.05144599f * lb;
    float m = 0.21190350f * lr + 0.68069955f * lg + 0.10739696f * lb;
    float s = 0.08830246f * lr + 0.28171884f * lg + 0.62997870f * lb;
    float l_ = cf_cbrtf(l), m_ = cf_cbrtf(m), s_ = cf_cbrtf(s);
    CfOklab o;
    o.L = 0.21045426f * l_ + 0.79361779f * m_ - 0.00407205f * s_;
    o.a = 1.97799850f * l_ - 2.42859221f * m_ + 0.45059371f * s_;
    o.b = 0.02590404f * l_ + 0.78277177f * m_ - 0.80867577f * s_;
    return o;
}

static inline float cf_oklab_dist(CfOklab x, CfOklab y)
{
    float dL = x.L - y.L, da = x.a - y.a, db = x.b - y.b;
    return cf_sqrtf(dL * dL + da * da + db * db);
}

static inline void cf_rgb_to_ycbcr(float r, float g, float b, float *y, float *cb, float *cr)
{
    *y  = (0.299f * r + 0.587f * g + 0.114f * b) * 255.0f;
    *cb = 128.0f + (-0.168736f * r - 0.331264f * g + 0.5f * b) * 255.0f;
    *cr = 128.0f + (0.5f * r - 0.418688f * g - 0.081312f * b) * 255.0f;
}

static inline void cf_ycbcr_to_rgb(float y, float cb, float cr, float *r, float *g, float *b)
{
    float u = cb - 128.0f, v = cr - 128.0f;
    *r = cf_clamp01((y + 1.402f * v) * (1.0f / 255.0f));
    *g = cf_clamp01((y - 0.344136f * u - 0.714136f * v) * (1.0f / 255.0f));
    *b = cf_clamp01((y + 1.772f * u) * (1.0f / 255.0f));
}

static int cf_solve3x3(const float A[3][3], const float b[3], float out[3])
{
    float m[3][4];
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) m[i][j] = A[i][j];
        m[i][3] = b[i];
    }
    for (int col = 0; col < 3; ++col) {
        int piv = col;
        float best = cf_fabs(m[col][col]);
        for (int r = col + 1; r < 3; ++r) {
            float v = cf_fabs(m[r][col]);
            if (v > best) { best = v; piv = r; }
        }
        if (best < 1e-8f) return 0;
        if (piv != col) {
            for (int j = col; j < 4; ++j) {
                float tmp = m[col][j]; m[col][j] = m[piv][j]; m[piv][j] = tmp;
            }
        }
        float inv = 1.0f / m[col][col];
        for (int r = col + 1; r < 3; ++r) {
            float f = m[r][col] * inv;
            for (int j = col; j < 4; ++j) m[r][j] -= f * m[col][j];
        }
    }
    for (int r = 2; r >= 0; --r) {
        float s = m[r][3];
        for (int j = r + 1; j < 3; ++j) s -= m[r][j] * out[j];
        out[r] = s / m[r][r];
    }
    return 1;
}

static const float k_skin_anchors[8][3] = {
    { 0.451f, 0.322f, 0.267f }, { 0.761f, 0.588f, 0.510f },
    { 0.839f, 0.659f, 0.525f }, { 0.910f, 0.776f, 0.698f },
    { 0.655f, 0.467f, 0.369f }, { 0.569f, 0.396f, 0.329f },
    { 0.820f, 0.686f, 0.592f }, { 0.365f, 0.251f, 0.204f },
};

/* Verified Nikon Zf EXPEED 7 CPXS centered 8-9-7-8 quadrant bijection (CCW -> HW sector). */
static const uint8_t k_cpxs_ccw_to_hw[32] = {
     8u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, /* m= 0.. 7: theta =   0.00.. 78.75 deg (+Cb, +Cr) */
    24u, 23u, 22u, 21u, 20u, 19u, 18u, 17u, /* m= 8..15: theta =  90.00..168.75 deg (-Cb, +Cr) */
     0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u, /* m=16..23: theta = 180.00..258.75 deg (-Cb, -Cr) */
    16u, 15u, 14u, 13u, 12u, 11u, 10u,  9u, /* m=24..31: theta = 270.00..348.75 deg (+Cb, -Cr) */
};

/* Centered boundary rays at (m - 0.5) * pi/16 for m = 0..31. */
static const float k_ray_cos[32] = {
     0.9951847f,  0.9951847f,  0.9569403f,  0.8819213f,
     0.7730105f,  0.6343933f,  0.4713967f,  0.2902847f,
     0.0980171f, -0.0980171f, -0.2902847f, -0.4713967f,
    -0.6343933f, -0.7730105f, -0.8819213f, -0.9569403f,
    -0.9951847f, -0.9951847f, -0.9569403f, -0.8819213f,
    -0.7730105f, -0.6343933f, -0.4713967f, -0.2902847f,
    -0.0980171f,  0.0980171f,  0.2902847f,  0.4713967f,
     0.6343933f,  0.7730105f,  0.8819213f,  0.9569403f,
};
static const float k_ray_sin[32] = {
    -0.0980171f,  0.0980171f,  0.2902847f,  0.4713967f,
     0.6343933f,  0.7730105f,  0.8819213f,  0.9569403f,
     0.9951847f,  0.9951847f,  0.9569403f,  0.8819213f,
     0.7730105f,  0.6343933f,  0.4713967f,  0.2902847f,
     0.0980171f, -0.0980171f, -0.2902847f, -0.4713967f,
    -0.6343933f, -0.7730105f, -0.8819213f, -0.9569403f,
    -0.9951847f, -0.9951847f, -0.9569403f, -0.8819213f,
    -0.7730105f, -0.6343933f, -0.4713967f, -0.2902847f,
};
#define CF_RAY_DET 0.19509032f

static inline float mipu_eval_rgb65(const uint16_t tbl[65], float x)
{
    float pos = cf_clamp01(x) * 64.0f;
    uint32_t i = (uint32_t)pos;
    float f;
    if (i >= 64u) return (float)tbl[64] * (1.0f / 4095.0f);
    f = pos - (float)i;
    return ((float)tbl[i] + ((float)tbl[i + 1u] - (float)tbl[i]) * f) * (1.0f / 4095.0f);
}

static float mipu_inv_rgb65(const uint16_t tbl[65], float y)
{
    float target = cf_clamp01(y) * 4095.0f;
    if (target <= (float)tbl[0]) return 0.0f;
    if (target >= (float)tbl[64]) return 1.0f;
    for (uint32_t i = 0u; i < 64u; ++i) {
        if (target <= (float)tbl[i + 1u] || i == 63u) {
            float dy = (float)tbl[i + 1u] - (float)tbl[i];
            float t = (dy > 0.5f) ? cf_clamp01((target - (float)tbl[i]) / dy) : 0.0f;
            return ((float)i + t) * (1.0f / 64.0f);
        }
    }
    return 1.0f;
}

static void mipu_forward_rgb(
    float r, float g, float b,
    const int16_t cmat[9], const uint16_t rgb65[3][65], const int16_t cpxs[6][32],
    float *or_, float *og, float *ob)
{
    float lr = cf_srgb_eotf(r), lg = cf_srgb_eotf(g), lb = cf_srgb_eotf(b);
    float mr = cf_clamp01(((float)cmat[0]*lr + (float)cmat[1]*lg + (float)cmat[2]*lb) * (1.0f / 1024.0f));
    float mg = cf_clamp01(((float)cmat[3]*lr + (float)cmat[4]*lg + (float)cmat[5]*lb) * (1.0f / 1024.0f));
    float mb = cf_clamp01(((float)cmat[6]*lr + (float)cmat[7]*lg + (float)cmat[8]*lb) * (1.0f / 1024.0f));
    float gr = mipu_eval_rgb65(rgb65[0], cf_srgb_oetf(mr));
    float gg = mipu_eval_rgb65(rgb65[1], cf_srgb_oetf(mg));
    float gb = mipu_eval_rgb65(rgb65[2], cf_srgb_oetf(mb));
    float y, cb, cr;
    cf_rgb_to_ycbcr(gr, gg, gb, &y, &cb, &cr);
    float u = cb - 128.0f, v = cr - 128.0f;
    float ang = cf_atan2f(v, u);
    if (ang < 0.0f) ang += 6.2831853f;
    uint32_t sec = ((uint32_t)((ang + 0.09817477f) * (16.0f / 3.14159265f))) & 31u;
    float nu = ((float)cpxs[0][sec] * u + (float)cpxs[1][sec] * v) * (1.0f / 256.0f);
    float nv = ((float)cpxs[2][sec] * u + (float)cpxs[3][sec] * v) * (1.0f / 256.0f);
    float dy = ((float)cpxs[4][sec] * u + (float)cpxs[5][sec] * v) * (1.0f / 256.0f);
    cf_ycbcr_to_rgb(y + dy, 128.0f + nu, 128.0f + nv, or_, og, ob);
}

typedef struct { float r, g, b, w, yt, ut, vt; } MipuSample;
typedef struct { float r, g, b, w; CfOklab ref_ok; } MipuEvalPt;
typedef struct {
    float      neut[65][3];
    MipuSample interior[224];
    MipuEvalPt epts[136];
    float      cpxs_diag[32];
    float      cpxs_edge[32];
    float      cpxs_rhs[3][32];
    float      cpxs_nodes[32];
    uint16_t   rgb65[3][65];
    uint16_t   best_rgb65[3][65];
    uint16_t   cand_rgb65[3][65];
    uint16_t   avg_curve[65];
    int16_t    cpxs[6][32];
    int16_t    best_cpxs[6][32];
    int16_t    cand_cx[6][32];
} MipuFitWork;

_Static_assert(sizeof(MipuFitWork) <= ZF_MIPU_FIT_WORK_BYTES, "MipuFitWork exceeds 16 KiB");

static void cf_eval_cube_mixed(const Z8Cube *cube, float s_mix, float r, float g, float b,
                               float *or_, float *og, float *ob)
{
    uint32_t n = cube->grid;
    if (n < 2u || n > Z8_GRID_MAX) {
        *or_ = cf_clamp01(r);
        *og  = cf_clamp01(g);
        *ob  = cf_clamp01(b);
        return;
    }

    float in[3] = { r, g, b };
    uint32_t stride[3] = { 1u, n, n * n };
    float frac[3];
    uint32_t base = 0u;

    for (uint32_t c = 0u; c < 3u; ++c) {
        float lo_d = (float)cube->low[c] * 1e-6f;
        float span = (float)(cube->high[c] - cube->low[c]) * 1e-6f;
        float t = (span > 1e-6f) ? cf_clamp01((in[c] - lo_d) / span) : cf_clamp01(in[c]);
        float pos = t * (float)(n - 1u);
        uint32_t idx0 = (uint32_t)pos;
        if (idx0 >= n - 1u) {
            idx0 = n - 2u;
            frac[c] = 1.0f;
        } else {
            frac[c] = pos - (float)idx0;
        }
        base += idx0 * stride[c];
    }

    /* Full-precision 16-bit tetrahedral interpolation (zero 8-bit quantization) */
    uint32_t a = 0u, d = 1u, e = 2u;
    if (frac[a] < frac[d]) { a = 1u; d = 0u; }
    if (frac[d] < frac[e]) { uint32_t old = d; d = e; e = old; }
    if (frac[a] < frac[d]) { uint32_t old = a; a = d; d = old; }

    float w0 = 1.0f - frac[a];
    float w1 = frac[a] - frac[d];
    float w2 = frac[d] - frac[e];
    float w3 = frac[e];
    uint32_t p1 = base + stride[a];
    uint32_t p2 = p1 + stride[d];
    uint32_t p3 = p2 + stride[e];

    const float inv65535 = 1.0f / 65535.0f;
    float tr = (w0 * (float)cube->rgb[base][0] + w1 * (float)cube->rgb[p1][0] +
                w2 * (float)cube->rgb[p2][0] + w3 * (float)cube->rgb[p3][0]) * inv65535;
    float tg = (w0 * (float)cube->rgb[base][1] + w1 * (float)cube->rgb[p1][1] +
                w2 * (float)cube->rgb[p2][1] + w3 * (float)cube->rgb[p3][1]) * inv65535;
    float tb = (w0 * (float)cube->rgb[base][2] + w1 * (float)cube->rgb[p1][2] +
                w2 * (float)cube->rgb[p2][2] + w3 * (float)cube->rgb[p3][2]) * inv65535;

    tr = cf_clamp01(tr);
    tg = cf_clamp01(tg);
    tb = cf_clamp01(tb);
    if (s_mix >= 0.999f) {
        *or_ = tr; *og = tg; *ob = tb;
        return;
    }
    *or_ = cf_clamp01(r + s_mix * (tr - r));
    *og  = cf_clamp01(g + s_mix * (tg - g));
    *ob  = cf_clamp01(b + s_mix * (tb - b));
}

static void mipu_fit_continuous_cpxs(
    MipuFitWork *wk,
    const int16_t cm[9], const uint16_t curves[3][65],
    const MipuSample *samps, uint32_t ns,
    int16_t out_cpxs[6][32])
{
    float *diag = wk->cpxs_diag;
    float *edge = wk->cpxs_edge;
    float (*rhs)[32] = wk->cpxs_rhs;
    for (uint32_t i = 0u; i < 32u; ++i) {
        diag[i] = 100.0f; edge[i] = 0.0f;
        rhs[0][i] = 0.0f; rhs[1][i] = 0.0f; rhs[2][i] = 0.0f;
    }
    for (uint32_t k = 0u; k < ns; ++k) {
        const MipuSample *s = &samps[k];
        float lr = cf_srgb_eotf(s->r), lg = cf_srgb_eotf(s->g), lb = cf_srgb_eotf(s->b);
        float mr = cf_clamp01(((float)cm[0]*lr + (float)cm[1]*lg + (float)cm[2]*lb) * (1.0f / 1024.0f));
        float mg = cf_clamp01(((float)cm[3]*lr + (float)cm[4]*lg + (float)cm[5]*lb) * (1.0f / 1024.0f));
        float mb = cf_clamp01(((float)cm[6]*lr + (float)cm[7]*lg + (float)cm[8]*lb) * (1.0f / 1024.0f));
        float gr = mipu_eval_rgb65(curves[0], cf_srgb_oetf(mr));
        float gg = mipu_eval_rgb65(curves[1], cf_srgb_oetf(mg));
        float gb = mipu_eval_rgb65(curves[2], cf_srgb_oetf(mb));
        float y, cb, cr;
        cf_rgb_to_ycbcr(gr, gg, gb, &y, &cb, &cr);
        float u = cb - 128.0f, v = cr - 128.0f;
        float ang = cf_atan2f(v, u);
        if (ang < 0.0f) ang += 6.2831853f;
        uint32_t i = ((uint32_t)((ang + 0.09817477f) * (16.0f / 3.14159265f))) & 31u;
        uint32_t j = (i + 1u) & 31u;
        float x = k_ray_cos[i], z = k_ray_sin[i], xx = k_ray_cos[j], zz = k_ray_sin[j];
        float a = (u * zz - v * xx) * (1.0f / CF_RAY_DET);
        float b = (v * x - u * z) * (1.0f / CF_RAY_DET);
        float weight = s->w * 64.0f / (24.0f + cf_sqrtf(u * u + v * v));
        float err[3] = { s->ut - u, s->vt - v, s->yt - y };
        diag[i] += weight * a * a;
        diag[j] += weight * b * b;
        edge[i] += weight * a * b;
        for (int ch = 0; ch < 3; ++ch) {
            rhs[ch][i] += weight * a * err[ch];
            rhs[ch][j] += weight * b * err[ch];
        }
    }
    for (int ch = 0; ch < 3; ++ch) {
        float *nodes = wk->cpxs_nodes;
        float lim_d = (ch < 2) ? 380.0f : 280.0f;
        float id0 = (ch == 0) ? 256.0f : 0.0f;
        float id1 = (ch == 1) ? 256.0f : 0.0f;
        float max_over = 1.0f;
        int32_t lim = 511;
        for (uint32_t i = 0u; i < 32u; ++i) nodes[i] = 0.0f;
        for (int sw = 0; sw < 16; ++sw) {
            for (uint32_t i = 0u; i < 32u; ++i) {
                uint32_t j = (i + 1u) & 31u, im1 = (i - 1u) & 31u;
                uint32_t im2 = (i - 2u) & 31u, ip2 = (i + 2u) & 31u;
                float smooth = 4.0f * (nodes[im1] + nodes[j]) - nodes[im2] - nodes[ip2];
                nodes[i] = (rhs[ch][i] - edge[im1] * nodes[im1] - edge[i] * nodes[j] + 320.0f * smooth)
                           / (diag[i] + 1920.0f);
            }
        }
        /* C0-preserving uniform damping so extreme LUTs stay inside hardware headroom. */
        for (uint32_t i = 0u; i < 32u; ++i) {
            uint32_t j = (i + 1u) & 31u;
            float du = (nodes[i] * k_ray_sin[j] - nodes[j] * k_ray_sin[i]) * (1.0f / CF_RAY_DET);
            float dv = (nodes[j] * k_ray_cos[i] - nodes[i] * k_ray_cos[j]) * (1.0f / CF_RAY_DET);
            float q0_f = 256.0f * du + id0;
            float q1_f = 256.0f * dv + id1;
            if (cf_fabs(q0_f) > lim_d) {
                float ratio = cf_fabs(q0_f - id0) / (lim_d - id0);
                if (ratio > max_over) max_over = ratio;
            }
            if (cf_fabs(q1_f) > lim_d) {
                float ratio = cf_fabs(q1_f - id1) / (lim_d - id1);
                if (ratio > max_over) max_over = ratio;
            }
        }
        if (max_over > 1.0f) {
            float inv = 1.0f / max_over;
            for (uint32_t i = 0u; i < 32u; ++i) nodes[i] *= inv;
        }
        for (uint32_t i = 0u; i < 32u; ++i) {
            uint32_t j = (i + 1u) & 31u;
            float du = (nodes[i] * k_ray_sin[j] - nodes[j] * k_ray_sin[i]) * (1.0f / CF_RAY_DET);
            float dv = (nodes[j] * k_ray_cos[i] - nodes[i] * k_ray_cos[j]) * (1.0f / CF_RAY_DET);
            int32_t q0 = cf_iround(256.0f * du + id0);
            int32_t q1 = cf_iround(256.0f * dv + id1);
            if (q0 < -lim) q0 = -lim;
            if (q0 > lim) q0 = lim;
            if (q1 < -lim) q1 = -lim;
            if (q1 > lim) q1 = lim;
            out_cpxs[ch * 2][i]     = (int16_t)q0;
            out_cpxs[ch * 2 + 1][i] = (int16_t)q1;
        }
    }
}

static void mipu_precomp_neutral(
    const int16_t cm[9], uint16_t rgb65[3][65], const int16_t cpxs[6][32],
    const float neut[65][3])
{
    for (int it = 0; it < 6; ++it) {
        for (uint32_t k = 0u; k < 65u; ++k) {
            float t = (float)k * (1.0f / 64.0f), hr, hg, hb;
            mipu_forward_rgb(t, t, t, cm, rgb65, cpxs, &hr, &hg, &hb);
            float tr[3] = { neut[k][0] - hr, neut[k][1] - hg, neut[k][2] - hb };
            for (int ch = 0; ch < 3; ++ch) {
                int32_t v = (int32_t)rgb65[ch][k] + cf_iround(0.65f * tr[ch] * 4095.0f);
                if (v < 0) v = 0;
                if (v > 4095) v = 4095;
                rgb65[ch][k] = (uint16_t)v;
            }
        }
    }
}

static uint32_t mipu_build_eval_pts(const Z8Cube *cube, float s_mix, MipuEvalPt *epts)
{
    uint32_t ne = 0u, rng = 0x26011337u;
    for (uint32_t i = 0u; i < 128u; ++i) {
        rng = rng * 1664525u + 1013904223u; float r = (float)(rng >> 16u) * (1.0f / 65535.0f);
        rng = rng * 1664525u + 1013904223u; float g = (float)(rng >> 16u) * (1.0f / 65535.0f);
        rng = rng * 1664525u + 1013904223u; float b = (float)(rng >> 16u) * (1.0f / 65535.0f);
        float tr, tg, tb;
        cf_eval_cube_mixed(cube, s_mix, r, g, b, &tr, &tg, &tb);
        epts[ne].r = r; epts[ne].g = g; epts[ne].b = b; epts[ne].w = 1.0f;
        epts[ne].ref_ok = cf_srgb_to_oklab(tr, tg, tb);
        ne++;
    }
    for (uint32_t sk = 0u; sk < 8u; ++sk) {
        float r = k_skin_anchors[sk][0], g = k_skin_anchors[sk][1], b = k_skin_anchors[sk][2];
        float tr, tg, tb;
        cf_eval_cube_mixed(cube, s_mix, r, g, b, &tr, &tg, &tb);
        epts[ne].r = r; epts[ne].g = g; epts[ne].b = b; epts[ne].w = 4.0f;
        epts[ne].ref_ok = cf_srgb_to_oklab(tr, tg, tb);
        ne++;
    }
    return ne;
}

static float mipu_score_oklab(
    const MipuEvalPt *pts, uint32_t npts,
    const int16_t cm[9], const uint16_t curves[3][65], const int16_t cpxs[6][32])
{
    float tot = 0.0f;
    for (uint32_t i = 0u; i < npts; ++i) {
        float gr, gg, gb;
        mipu_forward_rgb(pts[i].r, pts[i].g, pts[i].b, cm, curves, cpxs, &gr, &gg, &gb);
        tot += pts[i].w * cf_oklab_dist(pts[i].ref_ok, cf_srgb_to_oklab(gr, gg, gb));
    }
    return tot;
}

__attribute__((visibility("hidden")))
void zf_mipu_fit_from_cube_fp(const Z8Cube *cube, uint32_t strength_pct, ZfMipuGrade *out_grade, void *work_buf)
{
    MipuFitWork *wk = (MipuFitWork *)work_buf;
    uint32_t pct = strength_pct;
    float s_mix = (pct >= 100u) ? 1.0f : ((float)pct * 0.01f);
    float (*neut)[3] = wk->neut;
    uint16_t (*rgb65)[65] = wk->rgb65;
    uint16_t *avg_curve = wk->avg_curve;
    int16_t cmat[9] = { 1024, 0, 0, 0, 1024, 0, 0, 0, 1024 };
    int16_t (*cpxs)[32] = wk->cpxs;
    int is_mono;

    if (!cube || !out_grade || !work_buf || pct == 0u) return;

    for (uint32_t k = 0u; k < 65u; ++k) {
        float t = (float)k * (1.0f / 64.0f);
        cf_eval_cube_mixed(cube, s_mix, t, t, t, &neut[k][0], &neut[k][1], &neut[k][2]);
        for (int ch = 0; ch < 3; ++ch) {
            int32_t v = cf_iround(neut[k][ch] * 4095.0f);
            rgb65[ch][k] = (uint16_t)((v < 0) ? 0 : ((v > 4095) ? 4095 : v));
        }
        avg_curve[k] = (uint16_t)((rgb65[0][k] + rgb65[1][k] + rgb65[2][k] + 1u) / 3u);
    }

    {
        static const float k_sat_probes[6][3] = {
            {0.85f,0.15f,0.15f}, {0.15f,0.85f,0.15f}, {0.15f,0.15f,0.85f},
            {0.85f,0.85f,0.15f}, {0.15f,0.85f,0.85f}, {0.85f,0.15f,0.85f},
        };
        float max_chr = 0.0f;
        for (int i = 0; i < 6; ++i) {
            float or_, og, ob, oy, ocb, ocr, ny, ncb, ncr;
            cf_eval_cube_mixed(cube, s_mix, k_sat_probes[i][0], k_sat_probes[i][1], k_sat_probes[i][2], &or_, &og, &ob);
            cf_rgb_to_ycbcr(or_, og, ob, &oy, &ocb, &ocr);
            float nt = cf_clamp01(oy * (1.0f / 255.0f));
            cf_rgb_to_ycbcr(mipu_eval_rgb65(rgb65[0], nt), mipu_eval_rgb65(rgb65[1], nt), mipu_eval_rgb65(rgb65[2], nt),
                            &ny, &ncb, &ncr);
            float dc = cf_fabs(ocb - ncb); if (dc > max_chr) max_chr = dc;
            dc = cf_fabs(ocr - ncr);       if (dc > max_chr) max_chr = dc;
        }
        is_mono = (max_chr <= 5.0f);
    }

    for (uint32_t i = 0u; i < 32u; ++i) {
        cpxs[0][i] = 256; cpxs[1][i] = 0;
        cpxs[2][i] = 0;   cpxs[3][i] = 256;
        cpxs[4][i] = 0;   cpxs[5][i] = 0;
    }

    if (is_mono) {
        MipuEvalPt *epts = wk->epts;
        uint32_t ne = mipu_build_eval_pts(cube, s_mix, epts);
        static const int16_t k_msteps[6] = { 128, 64, 32, 16, 8, 4 };
        static const uint8_t k_pairs[3][2] = { {0u, 1u}, {1u, 2u}, {0u, 2u} };
        cmat[0] = 306; cmat[1] = 601; cmat[2] = 117;
        cmat[3] = 306; cmat[4] = 601; cmat[5] = 117;
        cmat[6] = 306; cmat[7] = 601; cmat[8] = 117;
        float best_loss = mipu_score_oklab(epts, ne, cmat, rgb65, cpxs);
        for (int si = 0; si < 6; ++si) {
            int16_t step = k_msteps[si];
            for (int rep = 0; rep < 2; ++rep) {
                int moved = 0;
                for (int pi = 0; pi < 3; ++pi) {
                    uint8_t a = k_pairs[pi][0], b = k_pairs[pi][1];
                    for (int sg = 1; sg >= -1; sg -= 2) {
                        int32_t wa = (int32_t)cmat[a] + sg * (int32_t)step;
                        int32_t wb = (int32_t)cmat[b] - sg * (int32_t)step;
                        int16_t cand[9];
                        if (wa < 0 || wb < 0) continue;
                        for (int r = 0; r < 3; ++r) {
                            cand[r*3+0] = cmat[0]; cand[r*3+1] = cmat[1]; cand[r*3+2] = cmat[2];
                            cand[r*3+a] = (int16_t)wa; cand[r*3+b] = (int16_t)wb;
                        }
                        float loss = mipu_score_oklab(epts, ne, cand, rgb65, cpxs);
                        if (loss + 1e-5f < best_loss) {
                            best_loss = loss;
                            for (int i = 0; i < 9; ++i) cmat[i] = cand[i];
                            moved = 1;
                            break;
                        }
                    }
                }
                if (!moved) break;
            }
        }
    } else {
        float AtA[3][3] = { {0.20f, 0, 0}, {0, 0.20f, 0}, {0, 0, 0.20f} };
        float Atb[3][3] = { {0.20f, 0, 0}, {0, 0.20f, 0}, {0, 0, 0.20f} };
        for (uint32_t idx = 0u; idx < 133u; ++idx) {
            float r, g, b, w;
            if (idx < 125u) {
                r = (float)(idx / 25u) * 0.25f;
                g = (float)((idx / 5u) % 5u) * 0.25f;
                b = (float)(idx % 5u) * 0.25f;
                w = 1.0f;
            } else {
                uint32_t sk = idx - 125u;
                r = k_skin_anchors[sk][0]; g = k_skin_anchors[sk][1]; b = k_skin_anchors[sk][2];
                w = 2.5f;
            }
            float tr, tg, tb;
            cf_eval_cube_mixed(cube, s_mix, r, g, b, &tr, &tg, &tb);
            float ty = 0.299f * tr + 0.587f * tg + 0.114f * tb;
            if (ty <= 0.03f || ty >= 0.97f) continue;
            float nt = mipu_inv_rgb65(avg_curve, ty);
            float nr = mipu_eval_rgb65(rgb65[0], nt);
            float ng = mipu_eval_rgb65(rgb65[1], nt);
            float nb = mipu_eval_rgb65(rgb65[2], nt);
            float na = (nr + ng + nb) * (1.0f / 3.0f);
            float xr[3] = { cf_srgb_eotf(r), cf_srgb_eotf(g), cf_srgb_eotf(b) };
            float yr[3] = {
                cf_srgb_eotf(mipu_inv_rgb65(avg_curve, cf_clamp01(tr - (nr - na)))),
                cf_srgb_eotf(mipu_inv_rgb65(avg_curve, cf_clamp01(tg - (ng - na)))),
                cf_srgb_eotf(mipu_inv_rgb65(avg_curve, cf_clamp01(tb - (nb - na)))),
            };
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) {
                    AtA[i][j] += w * xr[i] * xr[j];
                    Atb[j][i] += w * xr[i] * yr[j];
                }
        }
        for (int row = 0; row < 3; ++row) {
            float sol[3];
            int32_t q[3];
            if (!cf_solve3x3(AtA, Atb[row], sol)) continue;
            for (int j = 0; j < 3; ++j) {
                q[j] = cf_iround(sol[j] * 1024.0f);
                if (q[j] < -4096) q[j] = -4096;
                if (q[j] >  4096) q[j] =  4096;
            }
            q[row] += 1024 - (q[0] + q[1] + q[2]);
            if (q[row] < -4096) q[row] = -4096;
            if (q[row] >  4096) q[row] =  4096;
            cmat[row*3+0] = (int16_t)q[0]; cmat[row*3+1] = (int16_t)q[1]; cmat[row*3+2] = (int16_t)q[2];
        }

        MipuSample *interior = wk->interior;
        uint32_t ni = 0u;
        for (uint32_t ir = 0u; ir < 6u; ++ir)
            for (uint32_t ig = 0u; ig < 6u; ++ig)
                for (uint32_t ib = 0u; ib < 6u; ++ib) {
                    float r = ((float)ir + 0.48f) * (1.0f / 6.0f);
                    float g = ((float)ig + 0.48f) * (1.0f / 6.0f);
                    float b = ((float)ib + 0.48f) * (1.0f / 6.0f);
                    float tr, tg, tb, yt, cb, cr;
                    cf_eval_cube_mixed(cube, s_mix, r, g, b, &tr, &tg, &tb);
                    cf_rgb_to_ycbcr(tr, tg, tb, &yt, &cb, &cr);
                    MipuSample *s = &interior[ni++];
                    s->r = r; s->g = g; s->b = b; s->w = 1.0f;
                    s->yt = yt; s->ut = cb - 128.0f; s->vt = cr - 128.0f;
                }
        for (uint32_t sk = 0u; sk < 8u; ++sk) {
            float r = k_skin_anchors[sk][0], g = k_skin_anchors[sk][1], b = k_skin_anchors[sk][2];
            float tr, tg, tb, yt, cb, cr;
            cf_eval_cube_mixed(cube, s_mix, r, g, b, &tr, &tg, &tb);
            cf_rgb_to_ycbcr(tr, tg, tb, &yt, &cb, &cr);
            MipuSample *s = &interior[ni++];
            s->r = r; s->g = g; s->b = b; s->w = 3.5f;
            s->yt = yt; s->ut = cb - 128.0f; s->vt = cr - 128.0f;
        }

        MipuEvalPt *epts = wk->epts;
        uint32_t ne = mipu_build_eval_pts(cube, s_mix, epts);
        uint16_t (*best_rgb65)[65] = wk->best_rgb65;
        uint16_t (*cand_rgb65)[65] = wk->cand_rgb65;
        int16_t (*best_cpxs)[32] = wk->best_cpxs;
        int16_t (*cand_cx)[32] = wk->cand_cx;
        int16_t best_cmat[9], cand_cm[9];
        for (int i = 0; i < 9; ++i) best_cmat[i] = cmat[i];
        for (int ch = 0; ch < 3; ++ch)
            for (int k = 0; k < 65; ++k) best_rgb65[ch][k] = rgb65[ch][k];
        mipu_fit_continuous_cpxs(wk, best_cmat, best_rgb65, interior, ni, best_cpxs);
        mipu_precomp_neutral(best_cmat, best_rgb65, best_cpxs, neut);
        float best_loss = mipu_score_oklab(epts, ne, best_cmat, best_rgb65, best_cpxs);

        static const float k_factors[2] = { 0.0f, 0.5f };
        for (int fi = 0; fi < 2; ++fi) {
            float fac = k_factors[fi];
            for (int i = 0; i < 9; ++i) cand_cm[i] = (int16_t)cf_iround((float)cmat[i] * fac);
            for (int row = 0; row < 3; ++row) {
                int32_t s = cand_cm[row*3] + cand_cm[row*3+1] + cand_cm[row*3+2];
                cand_cm[row*4] = (int16_t)(cand_cm[row*4] + (1024 - s));
            }
            for (int ch = 0; ch < 3; ++ch)
                for (int k = 0; k < 65; ++k) cand_rgb65[ch][k] = rgb65[ch][k];
            mipu_fit_continuous_cpxs(wk, cand_cm, cand_rgb65, interior, ni, cand_cx);
            mipu_precomp_neutral(cand_cm, cand_rgb65, cand_cx, neut);
            float loss = mipu_score_oklab(epts, ne, cand_cm, cand_rgb65, cand_cx);
            if (loss < best_loss) {
                best_loss = loss;
                for (int i = 0; i < 9; ++i) best_cmat[i] = cand_cm[i];
                for (int ch = 0; ch < 3; ++ch)
                    for (int k = 0; k < 65; ++k) best_rgb65[ch][k] = cand_rgb65[ch][k];
                for (int r = 0; r < 6; ++r)
                    for (int k = 0; k < 32; ++k) best_cpxs[r][k] = cand_cx[r][k];
            }
        }

        static const int16_t k_steps[3] = { 32, 12, 4 };
        static const uint8_t k_off_idx[6] = { 1u, 2u, 3u, 5u, 6u, 7u };
        for (int si = 0; si < 3; ++si) {
            int16_t step = k_steps[si];
            for (int oi = 0; oi < 6; ++oi) {
                uint8_t idx = k_off_idx[oi], diag = (uint8_t)((idx / 3u) * 4u);
                for (int sg = 1; sg >= -1; sg -= 2) {
                    int32_t noff = (int32_t)best_cmat[idx] + sg * (int32_t)step;
                    int32_t ndia = (int32_t)best_cmat[diag] - sg * (int32_t)step;
                    if (noff < -2048 || noff > 2048 || ndia < -3072 || ndia > 3072) continue;
                    for (int i = 0; i < 9; ++i) cand_cm[i] = best_cmat[i];
                    cand_cm[idx] = (int16_t)noff; cand_cm[diag] = (int16_t)ndia;
                    for (int ch = 0; ch < 3; ++ch)
                        for (int k = 0; k < 65; ++k) cand_rgb65[ch][k] = rgb65[ch][k];
                    mipu_fit_continuous_cpxs(wk, cand_cm, cand_rgb65, interior, ni, cand_cx);
                    mipu_precomp_neutral(cand_cm, cand_rgb65, cand_cx, neut);
                    float loss = mipu_score_oklab(epts, ne, cand_cm, cand_rgb65, cand_cx);
                    if (loss + 1e-5f < best_loss) {
                        best_loss = loss;
                        for (int i = 0; i < 9; ++i) best_cmat[i] = cand_cm[i];
                        for (int ch = 0; ch < 3; ++ch)
                            for (int k = 0; k < 65; ++k) best_rgb65[ch][k] = cand_rgb65[ch][k];
                        for (int r = 0; r < 6; ++r)
                            for (int k = 0; k < 32; ++k) best_cpxs[r][k] = cand_cx[r][k];
                        break;
                    }
                }
            }
        }
        for (int i = 0; i < 9; ++i) cmat[i] = best_cmat[i];
        for (int ch = 0; ch < 3; ++ch)
            for (int k = 0; k < 65; ++k) rgb65[ch][k] = best_rgb65[ch][k];
        for (int r = 0; r < 6; ++r)
            for (int k = 0; k < 32; ++k) cpxs[r][k] = best_cpxs[r][k];
    }

    for (int i = 0; i < 9; ++i) out_grade->cmat[i] = cmat[i];
    out_grade->_pad0 = 0u;
    /* EXPEED 7 Nikon Zf silicon RGB65 (MMIO 0x4000..0x4188) inverse compensation
     * calibrated from ZKL_8154..8162 (ADL=OFF & AUTO, 4 probe curves):
     *   - Input sRGB [0..1] maps onto u = 0.75 * v (knots k=0..48; k=49..64 headroom).
     *   - Hardware delta gain ramps smoothly from 2.15x (blacks) to 3.00x (highlights).
     * Inverse: v = min(1.0, u / 0.75), rgb65_hw[k] = id_k + ((eval(rgb65[ch], v) - v) / (2.15 + 0.85*v)) * 4095. */
    for (int ch = 0; ch < 3; ++ch) {
        for (uint32_t k = 0u; k < 65u; ++k) {
            float u = (float)k * (1.0f / 64.0f);
            float v = u * (4.0f / 3.0f);
            if (v > 1.0f) v = 1.0f;
            float id = (k == 64u) ? 4095.0f : (float)(k * 64u);
            float delta = mipu_eval_rgb65(rgb65[ch], v) - v;
            float gain = 2.15f + 0.85f * v;
            if (v < 0.12f) {
                float t = 1.0f - v * (1.0f / 0.12f);
                gain -= 0.65f * t * t;
            }
            int32_t hw_v = cf_iround(id + (delta / gain) * 4095.0f);
            if (hw_v < 0) hw_v = 0;
            if (hw_v > 4095) hw_v = 4095;
            out_grade->rgb65[ch][k] = (uint16_t)hw_v;
        }
    }
    out_grade->_pad1 = 0u;
    for (int r = 0; r < 6; ++r)
        for (int m = 0; m < 32; ++m)
            out_grade->cpxs[r][k_cpxs_ccw_to_hw[m]] = cpxs[r][m];
    out_grade->flags = ZF_MIPU_GRADE_VALID | (is_mono ? ZF_MIPU_GRADE_MONO : 0u);
}
