/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* screen.h — dim the screen after a while untouched, then turn it off.
 *
 * On the Pi: the panel's backlight (/sys/class/backlight/<first>), which
 * needs group video. Without one (SDL), a dark layer on top stands in.
 * The touch that wakes a sleeping screen only wakes it; on a dimmed one it
 * goes through as usual. */
#ifndef MOODE_SCREEN_H
#define MOODE_SCREEN_H

#include "lvgl.h"

/* dim_s / sleep_s: seconds without a touch; 0 = never. */
void screen_init(lv_display_t *disp, lv_indev_t *pointer, int dim_s, int sleep_s);

#endif
