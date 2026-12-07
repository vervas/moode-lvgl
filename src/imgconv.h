/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* imgconv.h — any JPEG (baseline or progressive) / PNG → an LVGL .bin of
 * size×size in the display's native colour format (RGB565 on the Pi,
 * XRGB8888 on the desktop), fitted whole and centred on a background
 * taken from the image's corners. Done once per logo, at download time. */
#ifndef MOODE_IMGCONV_H
#define MOODE_IMGCONV_H

/* 0 on success. Writes dst atomically (dst.part + rename). */
int imgconv_to_bin(const char *src, const char *dst, int size);

#endif
