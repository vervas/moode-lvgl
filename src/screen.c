/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* screen.c — see screen.h */
#include "screen.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ON, DIM, OFF };

static lv_display_t *g_disp;
static lv_indev_read_cb_t g_read;     /* the pointer's own read */
static int g_dim_ms, g_sleep_ms;
static int g_state = ON;
static bool g_swallow;                /* the waking touch, until released */

/* Backlight: brightness file, the level for "on", the last one written. */
static char g_bl[300];
static int g_bl_on = -1, g_bl_max, g_bl_cur = -1;
static lv_obj_t *g_shade;             /* no backlight: a layer on top */

static int read_int(const char *path)
{
    FILE *f = fopen(path, "r");
    int v = -1;
    if (f) { if (fscanf(f, "%d", &v) != 1) v = -1; fclose(f); }
    return v;
}

static void bl_write(int v)
{
    if (v == g_bl_cur) return;
    FILE *f = fopen(g_bl, "w");
    if (!f) { perror(g_bl); return; }
    fprintf(f, "%d\n", v);
    fclose(f);
    g_bl_cur = v;
}

static bool bl_find(void)
{
    DIR *d = opendir("/sys/class/backlight");
    struct dirent *e;
    char dir[280] = "";
    while (d && (e = readdir(d)))
        if (e->d_name[0] != '.') { snprintf(dir, sizeof dir, "/sys/class/backlight/%s", e->d_name); break; }
    if (d) closedir(d);
    if (!*dir) return false;
    char p[300];
    snprintf(p, sizeof p, "%s/max_brightness", dir);
    g_bl_max = read_int(p);
    snprintf(g_bl, sizeof g_bl, "%s/brightness", dir);
    g_bl_cur = read_int(g_bl);
    if (g_bl_max <= 0 || g_bl_cur < 0) return false;
    /* Started while off (a restart during sleep): full brightness. */
    g_bl_on = g_bl_cur > 0 ? g_bl_cur : g_bl_max;
    return true;
}

static void apply(int state)
{
    if (g_bl_on >= 0) {
        /* moode's own brightness setting may have changed it meanwhile, in any
         * state: at boot it comes after the first dim, and until then the level
         * is the 5% systemd-backlight restores when shut down asleep */
        int now = read_int(g_bl);
        if (now > 0 && now != g_bl_cur) g_bl_on = now;
        g_bl_cur = now;
        int dim = g_bl_on / 4 > 0 ? g_bl_on / 4 : 1;
        bl_write(state == ON ? g_bl_on : state == DIM ? dim : 0);
    } else if (g_shade) {
        lv_obj_set_style_bg_opa(g_shade, state == ON ? LV_OPA_TRANSP
                                : state == DIM ? LV_OPA_60 : LV_OPA_COVER, 0);
    }
    if (state != g_state)
        fprintf(stderr, "screen: %s\n", state == ON ? "on" : state == DIM ? "dimmed" : "off");
    g_state = state;
}

static void tick(lv_timer_t *t)
{
    uint32_t idle = lv_display_get_inactive_time(g_disp);
    int want = g_sleep_ms && idle >= (uint32_t)g_sleep_ms ? OFF
             : g_dim_ms && idle >= (uint32_t)g_dim_ms ? DIM : ON;
    if (want != g_state) apply(want);
}

static void read_cb(lv_indev_t *in, lv_indev_data_t *d)
{
    g_read(in, d);
    if (d->state == LV_INDEV_STATE_PRESSED && g_state == OFF && !g_swallow) {
        g_swallow = true;
        lv_display_trigger_activity(g_disp);
        apply(ON);
    }
    if (g_swallow) {
        if (d->state == LV_INDEV_STATE_PRESSED) d->state = LV_INDEV_STATE_RELEASED;
        else g_swallow = false;
    }
}

void screen_init(lv_display_t *disp, lv_indev_t *pointer, int dim_s, int sleep_s)
{
    g_disp = disp;
    g_dim_ms = dim_s * 1000;
    g_sleep_ms = sleep_s * 1000;
    if (!g_dim_ms && !g_sleep_ms) return;
    if (bl_find()) {
        fprintf(stderr, "screen: backlight %s (%d of %d), dim after %ds, off after %ds\n",
                g_bl, g_bl_on, g_bl_max, dim_s, sleep_s);
        bl_write(g_bl_on);   /* it may be off: a restart during sleep */
    } else {
        g_shade = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(g_shade);
        lv_obj_set_size(g_shade, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_color(g_shade, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(g_shade, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(g_shade, LV_OBJ_FLAG_CLICKABLE);
        fprintf(stderr, "screen: no backlight, shading; dim after %ds, off after %ds\n", dim_s, sleep_s);
    }
    if (pointer) {
        g_read = lv_indev_get_read_cb(pointer);
        lv_indev_set_read_cb(pointer, read_cb);
    }
    lv_timer_create(tick, 100, NULL);
}
