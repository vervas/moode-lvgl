/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* imgconv.c — see imgconv.h */
#include "imgconv.h"

#include "lvgl.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 4096
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_FAILURE_USERMSG
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#include "stb_image.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* Box-filter (area average) downscale, bilinear-ish nearest for upscale:
 * sample the source rectangle [sx0,sx1)×[sy0,sy1) covering one target pixel. */
static void sample(const uint8_t *px, int w, int h, float sx0, float sy0, float sx1, float sy1,
                   uint8_t out[3])
{
    int x0 = (int)sx0, y0 = (int)sy0;
    int x1 = (int)(sx1 + 0.999f), y1 = (int)(sy1 + 0.999f);
    if (x1 <= x0) x1 = x0 + 1;
    if (y1 <= y0) y1 = y0 + 1;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    if (x0 >= w) x0 = w - 1;
    if (y0 >= h) y0 = h - 1;
    unsigned r = 0, g = 0, b = 0, n = 0;
    for (int y = y0; y < y1; y++) {
        const uint8_t *p = px + ((size_t)y * w + x0) * 3;
        for (int x = x0; x < x1; x++, p += 3) { r += p[0]; g += p[1]; b += p[2]; n++; }
    }
    out[0] = r / n; out[1] = g / n; out[2] = b / n;
}

int imgconv_to_bin(const char *src, const char *dst, int size)
{
    int w, h, n;
    uint8_t *px = stbi_load(src, &w, &h, &n, 3);
    if (!px) {
        fprintf(stderr, "imgconv: %s: %s\n", src, stbi_failure_reason());
        return -1;
    }

    /* Background: the corners' average (most logos sit on a flat colour) */
    const uint8_t *c[4] = { px, px + (w - 1) * 3, px + ((size_t)(h - 1) * w) * 3,
                            px + ((size_t)(h - 1) * w + w - 1) * 3 };
    uint8_t bg[3];
    for (int k = 0; k < 3; k++) bg[k] = (c[0][k] + c[1][k] + c[2][k] + c[3][k]) / 4;

    float scale = (float)size / (w > h ? w : h);
    int dw = (int)(w * scale + 0.5f), dh = (int)(h * scale + 0.5f);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int ox = (size - dw) / 2, oy = (size - dh) / 2;

#if LV_COLOR_DEPTH == 16
    const int bpp = 2;
    const lv_color_format_t cf = LV_COLOR_FORMAT_RGB565;
#else
    const int bpp = 4;
    const lv_color_format_t cf = LV_COLOR_FORMAT_XRGB8888;
#endif
    size_t stride = (size_t)size * bpp;
    uint8_t *out = malloc(stride * size);
    if (!out) { stbi_image_free(px); return -1; }

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            uint8_t rgb[3];
            int tx = x - ox, ty = y - oy;
            if (tx < 0 || ty < 0 || tx >= dw || ty >= dh) {
                memcpy(rgb, bg, 3);
            } else {
                float fx = (float)w / dw, fy = (float)h / dh;
                sample(px, w, h, tx * fx, ty * fy, (tx + 1) * fx, (ty + 1) * fy, rgb);
            }
            uint8_t *o = out + y * stride + x * bpp;
#if LV_COLOR_DEPTH == 16
            uint16_t v = (uint16_t)(((rgb[0] & 0xF8) << 8) | ((rgb[1] & 0xFC) << 3) | (rgb[2] >> 3));
            o[0] = v & 0xFF; o[1] = v >> 8;
#else
            o[0] = rgb[2]; o[1] = rgb[1]; o[2] = rgb[0]; o[3] = 0xFF;
#endif
        }
    }
    stbi_image_free(px);

    lv_image_header_t hdr;
    memset(&hdr, 0, sizeof hdr);
    hdr.magic = LV_IMAGE_HEADER_MAGIC;
    hdr.cf = cf;
    hdr.w = size;
    hdr.h = size;
    hdr.stride = stride;

    char part[1024];
    snprintf(part, sizeof part, "%s.part", dst);
    FILE *f = fopen(part, "wb");
    int rc = -1;
    if (f) {
        if (fwrite(&hdr, sizeof hdr, 1, f) == 1 && fwrite(out, stride, size, f) == (size_t)size)
            rc = 0;
        if (fclose(f) != 0) rc = -1;
        if (rc == 0 && rename(part, dst) != 0) rc = -1;
        if (rc != 0) remove(part);
    }
    free(out);
    return rc;
}
