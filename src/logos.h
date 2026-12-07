/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* logos.h — station logos, downloaded once into a disk cache.
 *
 * logos_get() answers from memory; a miss queues a download (a few at a
 * time, newest requests first so the visible tiles win while scrolling).
 * moode's logos come in every shape (80 px baseline JPEGs, 600 px
 * progressive ones, PNGs named .jpg), so each is decoded once (imgconv.c)
 * into a size×size LVGL .bin in the display's colour format; drawing then
 * never decodes a JPEG. The ready callback fires when one lands. */
#ifndef MOODE_LOGOS_H
#define MOODE_LOGOS_H

#include <stdbool.h>

typedef void (*logos_ready_cb_t)(void);

void logos_init(const char *cache_dir, logos_ready_cb_t ready);
void logos_tick(void);

/* "A:/…/<hash>.bin" (size×size) when ready; NULL while missing (download
 * queued unless it failed before). The string lives as long as the cache. */
const char *logos_get(const char *url, int size);

#endif
