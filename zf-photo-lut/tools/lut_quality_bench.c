/* SPDX-License-Identifier: GPL-3.0-only */
/* Host C benchmark comparing:
 *   1) Desktop Float64 tetrahedral 3D LUT reference (DaVinci Resolve / Photoshop math)
 *   2) Exact In-Camera Nikon Zf integer BT.601 YCbCr NV16 (4:2:2) pipeline via z8_lut_host.c
 *   3) Direct In-Camera Zf integer RGB tetrahedral interpolation (isolating 4:2:2 subsampling)
 *   4) Optional real ZF-QEMU camera-exported JPEG RGB comparison
 *
 * Outputs exact PSNR, RGB diff percentiles, CIE76 Delta-E (O(N) fine histogram),
 * tonal luma biases, cache hit rate, and 10x amplified false-color error maps.
 */
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "z8_lut_host.h"

#define DE_HIST_BINS 10000 /* 0.00 .. 100.00 in 0.01 steps */

typedef struct {
    int grid;
    double dmin[3];
    double dmax[3];
    double *rgb; /* grid^3 * 3 */
} FloatCube;

typedef struct {
    double psnr_db, psnr_r_db, psnr_g_db, psnr_b_db;
    double diff_mean, diff_p95, diff_p99, diff_max;
    double de_mean, de_median, de_p95, de_p99, de_max;
    double pct_de_lt_1, pct_de_lt_2, pct_de_lt_3;
    double bias_shadows, bias_midtones, bias_highlights;
} QualityMetrics;

static inline uint8_t clamp_u8_i(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static inline double clamp01_d(double v) {
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

static uint8_t *read_raw_exact(const char *path, size_t expected) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return NULL; }
    uint8_t *buf = (uint8_t *)malloc(expected);
    if (!buf || fread(buf, 1, expected, f) != expected) {
        fprintf(stderr, "Failed reading %zu bytes from %s\n", expected, path);
        fclose(f); free(buf); return NULL;
    }
    fclose(f);
    return buf;
}

static int write_raw_exact(const char *path, const uint8_t *buf, size_t bytes) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return -1; }
    int ok = (fwrite(buf, 1, bytes, f) == bytes);
    fclose(f);
    return ok ? 0 : -1;
}

static int load_cubes(const char *path, FloatCube *fc, Z8Cube *zc) {
    FILE *f = fopen(path, "r");
    if (!f) { perror(path); return 0; }
    memset(fc, 0, sizeof(*fc));
    for (int i = 0; i < 3; ++i) { fc->dmin[i] = 0.0; fc->dmax[i] = 1.0; }
    z8_cube_init(zc);

    char line[512];
    size_t idx = 0, cap = 0;
    while (fgets(line, sizeof(line), f)) {
        char zline[512];
        strncpy(zline, line, sizeof(zline) - 1);
        zline[sizeof(zline) - 1] = '\0';
        size_t zl = strlen(zline);
        while (zl > 0 && (zline[zl - 1] == '\n' || zline[zl - 1] == '\r')) zline[--zl] = '\0';
        if (zl >= 3 && (unsigned char)zline[0] == 0xEF && (unsigned char)zline[1] == 0xBB && (unsigned char)zline[2] == 0xBF) {
            memmove(zline, zline + 3, zl - 2);
        }
        if (!z8_cube_line(zc, zline)) {
            fprintf(stderr, "z8_cube_line rejected line: %s\n", zline);
            fclose(f); free(fc->rgb); return 0;
        }

        char *p = line;
        if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '\n' || *p == '\r' || *p == '#') continue;
        if (strncmp(p, "TITLE", 5) == 0 || strncmp(p, "LUT_1D_SIZE", 11) == 0) continue;
        if (strncmp(p, "LUT_3D_SIZE", 11) == 0) {
            fc->grid = atoi(p + 11);
            if (fc->grid < 2 || fc->grid > (int)Z8_GRID_MAX) {
                fprintf(stderr, "Unsupported LUT_3D_SIZE %d\n", fc->grid);
                fclose(f); free(fc->rgb); return 0;
            }
            cap = (size_t)fc->grid * (size_t)fc->grid * (size_t)fc->grid;
            fc->rgb = (double *)malloc(cap * 3 * sizeof(double));
            if (!fc->rgb) { fclose(f); return 0; }
            continue;
        }
        if (strncmp(p, "DOMAIN_MIN", 10) == 0) {
            sscanf(p + 10, "%lf %lf %lf", &fc->dmin[0], &fc->dmin[1], &fc->dmin[2]);
            continue;
        }
        if (strncmp(p, "DOMAIN_MAX", 10) == 0) {
            sscanf(p + 10, "%lf %lf %lf", &fc->dmax[0], &fc->dmax[1], &fc->dmax[2]);
            continue;
        }
        double r, g, b;
        if (sscanf(p, "%lf %lf %lf", &r, &g, &b) == 3 && fc->rgb && idx < cap) {
            fc->rgb[idx * 3 + 0] = r;
            fc->rgb[idx * 3 + 1] = g;
            fc->rgb[idx * 3 + 2] = b;
            idx++;
        }
    }
    fclose(f);
    if (!fc->rgb || idx != cap || !z8_cube_finish(zc)) {
        fprintf(stderr, "Cube finish failed (idx=%zu cap=%zu zgrid=%u zcnt=%u)\n", idx, cap, zc->grid, zc->count);
        free(fc->rgb);
        return 0;
    }
    return 1;
}

static void eval_float64_tetra(const FloatCube *fc, double r, double g, double b, double out[3]) {
    int n = fc->grid;
    double top = (double)(n - 1);
    double in[3] = { r, g, b };
    double pos[3], frac[3];
    int lo[3];
    for (int c = 0; c < 3; ++c) {
        double t = (in[c] - fc->dmin[c]) / (fc->dmax[c] - fc->dmin[c]);
        t = clamp01_d(t) * top;
        int l = (int)floor(t);
        if (l >= n - 1) { l = n - 2; frac[c] = 1.0; }
        else { frac[c] = t - (double)l; }
        lo[c] = l;
        pos[c] = t;
        (void)pos[c];
    }
    int stride[3] = { 1, n, n * n };
    size_t base = (size_t)(lo[0] * stride[0] + lo[1] * stride[1] + lo[2] * stride[2]);
    int a = 0, d = 1, e = 2;
    if (frac[a] < frac[d]) { int t = a; a = d; d = t; }
    if (frac[d] < frac[e]) { int t = d; d = e; e = t; }
    if (frac[a] < frac[d]) { int t = a; a = d; d = t; }
    double w0 = 1.0 - frac[a];
    double w1 = frac[a] - frac[d];
    double w2 = frac[d] - frac[e];
    double w3 = frac[e];
    size_t p1 = base + (size_t)stride[a];
    size_t p2 = p1 + (size_t)stride[d];
    size_t p3 = p2 + (size_t)stride[e];
    for (int c = 0; c < 3; ++c) {
        double v = w0 * fc->rgb[base * 3 + c] + w1 * fc->rgb[p1 * 3 + c] +
                   w2 * fc->rgb[p2 * 3 + c] + w3 * fc->rgb[p3 * 3 + c];
        out[c] = clamp01_d(v);
    }
}

static void init_srgb_lut(double lut[256]) {
    for (int i = 0; i < 256; ++i) {
        double v = (double)i / 255.0;
        lut[i] = (v <= 0.04045) ? (v / 12.92) : pow((v + 0.055) / 1.055, 2.4);
    }
}

static inline double lab_f(double t) {
    return (t > 0.008856451679035631) ? cbrt(t) : (7.787037037037037 * t + 16.0 / 116.0);
}

static void rgb_to_lab(uint8_t r, uint8_t g, uint8_t b, const double srgb_lin[256],
                       double *L, double *a, double *bb) {
    double rl = srgb_lin[r], gl = srgb_lin[g], bl = srgb_lin[b];
    double X = (0.4124564 * rl + 0.3575761 * gl + 0.1804375 * bl) / 0.95047;
    double Y = (0.2126729 * rl + 0.7151522 * gl + 0.0721750 * bl);
    double Z = (0.0193339 * rl + 0.1191920 * gl + 0.9503041 * bl) / 1.08883;
    double fx = lab_f(X), fy = lab_f(Y), fz = lab_f(Z);
    *L = 116.0 * fy - 16.0;
    *a = 500.0 * (fx - fy);
    *bb = 200.0 * (fy - fz);
}

static void err_palette(int err_scaled, uint8_t out[3]) {
    /* Smooth perceptual dark -> blue -> cyan -> yellow -> red palette */
    double t = (double)(err_scaled > 255 ? 255 : (err_scaled < 0 ? 0 : err_scaled)) / 255.0;
    double r, g, b;
    if (t < 0.25) {
        double u = t / 0.25;
        r = 0.0; g = 0.0; b = 0.15 + 0.85 * u;
    } else if (t < 0.50) {
        double u = (t - 0.25) / 0.25;
        r = 0.0; g = u; b = 1.0;
    } else if (t < 0.75) {
        double u = (t - 0.50) / 0.25;
        r = u; g = 1.0; b = 1.0 - u;
    } else {
        double u = (t - 0.75) / 0.25;
        r = 1.0; g = 1.0 - u; b = 0.0;
    }
    out[0] = (uint8_t)lround(clamp01_d(r) * 255.0);
    out[1] = (uint8_t)lround(clamp01_d(g) * 255.0);
    out[2] = (uint8_t)lround(clamp01_d(b) * 255.0);
}

static double hist_percentile(const uint64_t *hist, int nbins, uint64_t total, double pct, double scale) {
    uint64_t target = (uint64_t)ceil((pct / 100.0) * (double)total);
    uint64_t acc = 0;
    for (int i = 0; i < nbins; ++i) {
        acc += hist[i];
        if (acc >= target) return (double)i * scale;
    }
    return (double)(nbins - 1) * scale;
}

static double mse_to_psnr(double mse) {
    if (mse <= 1e-12) return 99.99;
    return 10.0 * log10((255.0 * 255.0) / mse);
}

static void compute_metrics(const uint8_t *ref, const uint8_t *tst, size_t npx,
                            const double srgb_lin[256], uint8_t *err10x_out,
                            QualityMetrics *m) {
    uint64_t diff_hist[256] = {0};
    uint64_t *de_hist = (uint64_t *)calloc(DE_HIST_BINS, sizeof(uint64_t));
    double sse_r = 0, sse_g = 0, sse_b = 0;
    double sum_diff = 0, sum_de = 0;
    int max_diff = 0;
    double max_de = 0;
    uint64_t lt1 = 0, lt2 = 0, lt3 = 0;
    double b_sh = 0, b_mid = 0, b_hi = 0;
    uint64_t n_sh = 0, n_mid = 0, n_hi = 0;

    for (size_t i = 0; i < npx; ++i) {
        int r0 = ref[i * 3 + 0], g0 = ref[i * 3 + 1], b0 = ref[i * 3 + 2];
        int r1 = tst[i * 3 + 0], g1 = tst[i * 3 + 1], b1 = tst[i * 3 + 2];
        int dr = abs(r1 - r0), dg = abs(g1 - g0), db = abs(b1 - b0);
        sse_r += (double)dr * dr;
        sse_g += (double)dg * dg;
        sse_b += (double)db * db;
        int dmax = dr > dg ? dr : dg;
        if (db > dmax) dmax = db;
        diff_hist[dmax]++;
        sum_diff += (double)(dr + dg + db) / 3.0;
        if (dmax > max_diff) max_diff = dmax;
        if (err10x_out) err_palette(dmax * 10, &err10x_out[i * 3]);

        double L0, a0, bb0, L1, a1, bb1;
        rgb_to_lab((uint8_t)r0, (uint8_t)g0, (uint8_t)b0, srgb_lin, &L0, &a0, &bb0);
        rgb_to_lab((uint8_t)r1, (uint8_t)g1, (uint8_t)b1, srgb_lin, &L1, &a1, &bb1);
        double dL = L1 - L0, da = a1 - a0, dbb = bb1 - bb0;
        double de = sqrt(dL * dL + da * da + dbb * dbb);
        sum_de += de;
        if (de > max_de) max_de = de;
        if (de < 1.0) lt1++;
        if (de < 2.0) lt2++;
        if (de < 3.0) lt3++;
        int bin = (int)lround(de * 100.0);
        if (bin >= DE_HIST_BINS) bin = DE_HIST_BINS - 1;
        de_hist[bin]++;

        double y0 = 0.299 * r0 + 0.587 * g0 + 0.114 * b0;
        double y1 = 0.299 * r1 + 0.587 * g1 + 0.114 * b1;
        if (y0 < 64.0) { b_sh += (y1 - y0); n_sh++; }
        else if (y0 < 192.0) { b_mid += (y1 - y0); n_mid++; }
        else { b_hi += (y1 - y0); n_hi++; }
    }

    double dnpx = (double)npx;
    m->psnr_r_db = mse_to_psnr(sse_r / dnpx);
    m->psnr_g_db = mse_to_psnr(sse_g / dnpx);
    m->psnr_b_db = mse_to_psnr(sse_b / dnpx);
    m->psnr_db = mse_to_psnr((sse_r + sse_g + sse_b) / (3.0 * dnpx));
    m->diff_mean = sum_diff / dnpx;
    m->diff_p95 = hist_percentile(diff_hist, 256, npx, 95.0, 1.0);
    m->diff_p99 = hist_percentile(diff_hist, 256, npx, 99.0, 1.0);
    m->diff_max = (double)max_diff;
    m->de_mean = sum_de / dnpx;
    m->de_median = hist_percentile(de_hist, DE_HIST_BINS, npx, 50.0, 0.01);
    m->de_p95 = hist_percentile(de_hist, DE_HIST_BINS, npx, 95.0, 0.01);
    m->de_p99 = hist_percentile(de_hist, DE_HIST_BINS, npx, 99.0, 0.01);
    m->de_max = max_de;
    m->pct_de_lt_1 = 100.0 * (double)lt1 / dnpx;
    m->pct_de_lt_2 = 100.0 * (double)lt2 / dnpx;
    m->pct_de_lt_3 = 100.0 * (double)lt3 / dnpx;
    m->bias_shadows = n_sh ? b_sh / (double)n_sh : 0.0;
    m->bias_midtones = n_mid ? b_mid / (double)n_mid : 0.0;
    m->bias_highlights = n_hi ? b_hi / (double)n_hi : 0.0;
    free(de_hist);
}

static void print_metrics_json(const char *name, const QualityMetrics *m, int comma) {
    printf("  \"%s\": {\n", name);
    printf("    \"psnr_db\": %.2f, \"psnr_r_db\": %.2f, \"psnr_g_db\": %.2f, \"psnr_b_db\": %.2f,\n",
           m->psnr_db, m->psnr_r_db, m->psnr_g_db, m->psnr_b_db);
    printf("    \"rgb_diff_mean\": %.3f, \"rgb_diff_p95\": %.0f, \"rgb_diff_p99\": %.0f, \"rgb_diff_max\": %.0f,\n",
           m->diff_mean, m->diff_p95, m->diff_p99, m->diff_max);
    printf("    \"delta_e_mean\": %.3f, \"delta_e_median\": %.2f, \"delta_e_p95\": %.2f, \"delta_e_p99\": %.2f, \"delta_e_max\": %.2f,\n",
           m->de_mean, m->de_median, m->de_p95, m->de_p99, m->de_max);
    printf("    \"pct_de_lt_1\": %.2f, \"pct_de_lt_2\": %.2f, \"pct_de_lt_3\": %.2f,\n",
           m->pct_de_lt_1, m->pct_de_lt_2, m->pct_de_lt_3);
    printf("    \"luma_bias_shadows\": %.3f, \"luma_bias_midtones\": %.3f, \"luma_bias_highlights\": %.3f\n",
           m->bias_shadows, m->bias_midtones, m->bias_highlights);
    printf("  }%s\n", comma ? "," : "");
}

int main(int argc, char **argv) {
    if (argc != 10 && argc != 12) {
        fprintf(stderr, "Usage: %s <in.rgb> <w> <h> <lut.cube> <strength_pct> <out_f64.rgb> <out_zf_nv16.rgb> <out_zf_rgb.rgb> <out_err10x.rgb> [<cam.rgb> <out_cam_err10x.rgb>]\n", argv[0]);
        return 2;
    }
    uint32_t w = (uint32_t)strtoul(argv[2], NULL, 10);
    uint32_t h = (uint32_t)strtoul(argv[3], NULL, 10);
    uint32_t strength = (uint32_t)strtoul(argv[5], NULL, 10);
    if (strength > 100u) strength = 100u;
    size_t npx = (size_t)w * (size_t)h;
    size_t rgb_bytes = npx * 3;

    uint8_t *in_rgb = read_raw_exact(argv[1], rgb_bytes);
    if (!in_rgb) return 1;

    FloatCube fc;
    Z8Cube zc;
    if (!load_cubes(argv[4], &fc, &zc)) { free(in_rgb); return 1; }

    uint8_t *f64_rgb = (uint8_t *)malloc(rgb_bytes);
    uint8_t *zf_nv16_rgb = (uint8_t *)malloc(rgb_bytes);
    uint8_t *zf_dir_rgb = (uint8_t *)malloc(rgb_bytes);
    uint8_t *err10x = (uint8_t *)malloc(rgb_bytes);
    uint8_t *y_plane = (uint8_t *)malloc(npx);
    uint8_t *uv_plane = (uint8_t *)malloc(npx);
    uint32_t *cache = (uint32_t *)calloc(Z8_CACHE_WORDS, sizeof(uint32_t));
    if (!f64_rgb || !zf_nv16_rgb || !zf_dir_rgb || !err10x || !y_plane || !uv_plane || !cache) {
        fprintf(stderr, "OOM\n"); return 1;
    }

    /* 1) Desktop Float64 tetrahedral reference */
    double s_frac = (double)strength / 100.0;
    for (size_t i = 0; i < npx; ++i) {
        double r = (double)in_rgb[i * 3 + 0] / 255.0;
        double g = (double)in_rgb[i * 3 + 1] / 255.0;
        double b = (double)in_rgb[i * 3 + 2] / 255.0;
        double lut_out[3];
        eval_float64_tetra(&fc, r, g, b, lut_out);
        f64_rgb[i * 3 + 0] = (uint8_t)lround(clamp01_d(r * (1.0 - s_frac) + lut_out[0] * s_frac) * 255.0);
        f64_rgb[i * 3 + 1] = (uint8_t)lround(clamp01_d(g * (1.0 - s_frac) + lut_out[1] * s_frac) * 255.0);
        f64_rgb[i * 3 + 2] = (uint8_t)lround(clamp01_d(b * (1.0 - s_frac) + lut_out[2] * s_frac) * 255.0);
    }

    /* 2) Direct Zf integer RGB pipeline (no 4:2:2 subsampling) */
    uint32_t inv_s = 100u - strength;
    for (size_t i = 0; i < npx; ++i) {
        uint8_t r = in_rgb[i * 3 + 0], g = in_rgb[i * 3 + 1], b = in_rgb[i * 3 + 2];
        uint8_t out3[3];
        z8_cube_rgb(&zc, r, g, b, out3);
        zf_dir_rgb[i * 3 + 0] = (uint8_t)((r * inv_s + out3[0] * strength + 50u) / 100u);
        zf_dir_rgb[i * 3 + 1] = (uint8_t)((g * inv_s + out3[1] * strength + 50u) / 100u);
        zf_dir_rgb[i * 3 + 2] = (uint8_t)((b * inv_s + out3[2] * strength + 50u) / 100u);
    }

    /* 3) Exact In-Camera Zf integer BT.601 Full-Range NV16 (4:2:2) pipeline */
    for (uint32_t row = 0; row < h; ++row) {
        const uint8_t *sr = in_rgb + (size_t)row * w * 3;
        uint8_t *yr = y_plane + (size_t)row * w;
        uint8_t *uvr = uv_plane + (size_t)row * w;
        for (uint32_t x = 0; x < w; x += 2) {
            int r0 = sr[x * 3 + 0], g0 = sr[x * 3 + 1], b0 = sr[x * 3 + 2];
            int r1 = (x + 1 < w) ? sr[(x + 1) * 3 + 0] : r0;
            int g1 = (x + 1 < w) ? sr[(x + 1) * 3 + 1] : g0;
            int b1 = (x + 1 < w) ? sr[(x + 1) * 3 + 2] : b0;
            yr[x] = clamp_u8_i((19595 * r0 + 38470 * g0 + 7471 * b0 + 32768) >> 16);
            if (x + 1 < w) {
                yr[x + 1] = clamp_u8_i((19595 * r1 + 38470 * g1 + 7471 * b1 + 32768) >> 16);
            }
            int ra = (r0 + r1 + 1) >> 1, ga = (g0 + g1 + 1) >> 1, ba = (b0 + b1 + 1) >> 1;
            uvr[x] = clamp_u8_i(128 + ((-11059 * ra - 21709 * ga + 32768 * ba + 32768) >> 16));
            uvr[x + 1] = clamp_u8_i(128 + ((32768 * ra - 27439 * ga - 5329 * ba + 32768) >> 16));
        }
    }
    uint64_t misses = 0;
    for (uint32_t row = 0; row < h; ++row) {
        uint8_t *yr = y_plane + (size_t)row * w;
        uint8_t *uvr = uv_plane + (size_t)row * w;
        misses += z8_cache_row_strength(&zc, cache, yr, uvr, yr, uvr, w, strength);
    }
    for (uint32_t row = 0; row < h; ++row) {
        const uint8_t *yr = y_plane + (size_t)row * w;
        const uint8_t *uvr = uv_plane + (size_t)row * w;
        uint8_t *dr = zf_nv16_rgb + (size_t)row * w * 3;
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t px = x & ~1u;
            int yv = (int)yr[x];
            Z8Chroma ch = z8_cube_chroma(uvr[px], uvr[px + 1]);
            dr[x * 3 + 0] = clamp_u8_i(yv + ch.r);
            dr[x * 3 + 1] = clamp_u8_i(yv + ch.g);
            dr[x * 3 + 2] = clamp_u8_i(yv + ch.b);
        }
    }

    double srgb_lin[256];
    init_srgb_lut(srgb_lin);

    QualityMetrics m_nv16, m_dir, m_cam;
    compute_metrics(f64_rgb, zf_nv16_rgb, npx, srgb_lin, err10x, &m_nv16);
    compute_metrics(f64_rgb, zf_dir_rgb, npx, srgb_lin, NULL, &m_dir);

    int has_cam = (argc == 12);
    if (has_cam) {
        uint8_t *cam_rgb = read_raw_exact(argv[10], rgb_bytes);
        uint8_t *cam_err = (uint8_t *)malloc(rgb_bytes);
        if (!cam_rgb || !cam_err) return 1;
        compute_metrics(f64_rgb, cam_rgb, npx, srgb_lin, cam_err, &m_cam);
        if (write_raw_exact(argv[11], cam_err, rgb_bytes) != 0) return 1;
        free(cam_rgb); free(cam_err);
    }

    if (write_raw_exact(argv[6], f64_rgb, rgb_bytes) != 0 ||
        write_raw_exact(argv[7], zf_nv16_rgb, rgb_bytes) != 0 ||
        write_raw_exact(argv[8], zf_dir_rgb, rgb_bytes) != 0 ||
        write_raw_exact(argv[9], err10x, rgb_bytes) != 0) {
        return 1;
    }

    double hit_rate = npx ? (100.0 * (1.0 - (double)misses / (double)npx)) : 0.0;
    printf("{\n");
    printf("  \"width\": %u, \"height\": %u, \"pixels\": %zu, \"lut_grid\": %d, \"strength_pct\": %u,\n",
           w, h, npx, fc.grid, strength);
    printf("  \"cache_misses\": %llu, \"cache_hit_rate_pct\": %.2f,\n",
           (unsigned long long)misses, hit_rate);
    print_metrics_json("zf_nv16_vs_float64", &m_nv16, 1);
    print_metrics_json("zf_direct_rgb_vs_float64", &m_dir, has_cam);
    if (has_cam) {
        print_metrics_json("camera_jpeg_vs_float64", &m_cam, 0);
    }
    printf("}\n");

    free(cache); free(uv_plane); free(y_plane); free(err10x);
    free(zf_dir_rgb); free(zf_nv16_rgb); free(f64_rgb); free(fc.rgb); free(in_rgb);
    return 0;
}
