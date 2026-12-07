/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* script.c — see script.h */
#include "script.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *g_script, *g_pos;
static uint32_t g_wait_until;
static lv_point_t g_pt;
static bool g_pressed;
static int g_hold;         /* ticks of press left */
static int g_drag_steps;   /* drag: remaining steps */
static lv_point_t g_drag_to;
static int g_drag_dy, g_drag_dx;
static bool *g_quit;

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    data->point = g_pt;
    data->state = g_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* RGB PPM from the display's draw buffer (SDL direct mode: the whole
 * frame; partial-mode backends only hold the last rendered area). */
static void shot(const char *path)
{
    lv_display_t *d = lv_display_get_default();
    lv_draw_buf_t *b = lv_display_get_buf_active(d);
    if (!b) { fprintf(stderr, "script: no buffer\n"); return; }
    int w = lv_display_get_horizontal_resolution(d), h = lv_display_get_vertical_resolution(d);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++) {
        const uint8_t *row = b->data + y * b->header.stride;
        for (int x = 0; x < w; x++) {
            uint8_t rgb[3];
            if (b->header.cf == LV_COLOR_FORMAT_RGB565) {
                uint16_t v = ((const uint16_t *)row)[x];
                rgb[0] = (v >> 8) & 0xF8; rgb[1] = (v >> 3) & 0xFC; rgb[2] = (v << 3) & 0xF8;
            } else {
                const uint8_t *p = row + x * 4;
                rgb[0] = p[2]; rgb[1] = p[1]; rgb[2] = p[0];
            }
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
    fprintf(stderr, "script: wrote %s\n", path);
}

static void step(lv_timer_t *t)
{
    if (g_drag_steps > 0) {
        g_pt.x += g_drag_dx;
        g_pt.y += g_drag_dy;
        if (--g_drag_steps == 0) { g_pt = g_drag_to; g_hold = 2; }
        return;
    }
    if (g_hold > 0) { if (--g_hold == 0) g_pressed = false; return; }
    if (lv_tick_get() < g_wait_until) return;

    while (g_pos && *g_pos) {
        char *end = strchr(g_pos, ';');
        if (end) *end = '\0';
        char *cmd = g_pos;
        g_pos = end ? end + 1 : NULL;
        while (isspace((unsigned char)*cmd)) cmd++;
        char arg[256];
        int a, b, c, dd;
        if (sscanf(cmd, "wait %d", &a) == 1) {
            g_wait_until = lv_tick_get() + a;
            return;
        } else if (sscanf(cmd, "shot %255s", arg) == 1) {
            lv_refr_now(NULL);
            shot(arg);
        } else if (sscanf(cmd, "click %d %d", &a, &b) == 2) {
            g_pt.x = a; g_pt.y = b;
            g_pressed = true;
            g_hold = 3;
            return;
        } else if (sscanf(cmd, "drag %d %d %d %d", &a, &b, &c, &dd) == 4) {
            g_pt.x = a; g_pt.y = b;
            g_pressed = true;
            g_drag_to.x = c; g_drag_to.y = dd;
            g_drag_steps = 12;
            g_drag_dx = (c - a) / 12;
            g_drag_dy = (dd - b) / 12;
            return;
        } else if (!strncmp(cmd, "quit", 4)) {
            *g_quit = true;
            return;
        } else if (*cmd) {
            fprintf(stderr, "script: ? %s\n", cmd);
        }
    }
}

void script_start(const char *script, bool *quit)
{
    g_script = strdup(script);
    g_pos = g_script;
    g_quit = quit;
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, read_cb);
    lv_timer_create(step, 20, NULL);
}
