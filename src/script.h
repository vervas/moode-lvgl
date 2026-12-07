/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* script.h — scripted input + screenshots, for testing without hands.
 *
 *   --script "wait 3000; shot /tmp/a.ppm; click 400 300; drag 400 300 400 100; quit"
 *
 * A virtual pointer next to the real one; "shot" dumps the frame as a PPM
 * (SDL2 backend: the draw buffer is the whole XRGB8888 frame). */
#ifndef MOODE_SCRIPT_H
#define MOODE_SCRIPT_H

#include "lvgl.h"
#include <stdbool.h>

void script_start(const char *script, bool *quit);

#endif
