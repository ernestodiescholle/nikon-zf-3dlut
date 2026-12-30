/* SPDX-License-Identifier: GPL-3.0-only */
/* Native host reference runner: applies a .z8c file via z8_lut_host.c to raw NV16 Y/UV planes. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "z8_lut_host.h"

static uint8_t *read_all(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return NULL; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); return NULL; }
    fclose(f);
    *out_len = (size_t)n;
    return buf;
}

static int write_all(const char *path, const uint8_t *buf, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return -1; }
    int ok = (fwrite(buf, 1, len, f) == len);
    fclose(f);
    return ok ? 0 : -1;
}

int main(int argc, char **argv)
{
    if (argc != 9) {
        fprintf(stderr, "Usage: %s <lut.z8c> <in_y> <in_uv> <out_y> <out_uv> <w> <h> <stride>\n", argv[0]);
        return 2;
    }
    size_t lut_len = 0, y_len = 0, uv_len = 0;
    uint8_t *lut_raw = read_all(argv[1], &lut_len);
    uint8_t *y_buf = read_all(argv[2], &y_len);
    uint8_t *uv_buf = read_all(argv[3], &uv_len);
    uint32_t w = (uint32_t)strtoul(argv[6], NULL, 0);
    uint32_t h = (uint32_t)strtoul(argv[7], NULL, 0);
    uint32_t stride = (uint32_t)strtoul(argv[8], NULL, 0);

    if (!lut_raw || !y_buf || !uv_buf || lut_len != 64u + sizeof(Z8Cube)) {
        fprintf(stderr, "Input load error (lut_len=%zu exp=%zu)\n", lut_len, 64u + sizeof(Z8Cube));
        return 1;
    }
    Z8Cube cube;
    memcpy(&cube, lut_raw + 64u, sizeof(Z8Cube));
    if (!z8_cube_finish(&cube)) {
        fprintf(stderr, "z8_cube_finish failed\n");
        return 1;
    }
    uint32_t *cache = (uint32_t *)calloc(Z8_CACHE_WORDS, sizeof(uint32_t));
    uint64_t misses = 0;
    for (uint32_t row = 0; row < h; ++row) {
        uint8_t *yr = y_buf + (size_t)row * stride;
        uint8_t *uvr = uv_buf + (size_t)row * stride;
        misses += z8_cache_row(&cube, cache, yr, uvr, yr, uvr, w);
    }
    if (write_all(argv[4], y_buf, y_len) != 0 || write_all(argv[5], uv_buf, uv_len) != 0) {
        return 1;
    }
    printf("REF_OK grid=%u w=%u h=%u stride=%u misses=%llu\n",
           cube.grid, w, h, stride, (unsigned long long)misses);
    free(cache); free(lut_raw); free(y_buf); free(uv_buf);
    return 0;
}
