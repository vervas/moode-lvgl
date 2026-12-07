/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* moode-lvgl — a native LVGL front end for moOde audio player.
 *
 * Talks to moode's own web API (see moode.h), so moode's server keeps
 * running for phones and laptops, and this replaces only the kiosk browser.
 *
 *   moode-lvgl [--url http://localhost] [--cache DIR]
 *              [--size 800x480]                  (SDL2)
 *              [--fb /dev/fb0] [--touch auto|/dev/input/eventN]   (FB)
 *              [--dim 30] [--sleep 120]
 *
 * The URL also comes from $MOODE_URL. */
#define _GNU_SOURCE   /* strcasestr */
#include "http.h"
#include "logos.h"
#include "moode.h"
#include "screen.h"
#include "script.h"
#include "theme.h"
#include "ui.h"

#include "lvgl.h"

#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef MOODE_USE_SDL
#  include "src/drivers/sdl/lv_sdl_window.h"
#  include "src/drivers/sdl/lv_sdl_mouse.h"
#  include <SDL2/SDL.h>
#endif
#ifdef MOODE_USE_FB
#  include "src/drivers/display/fb/lv_linux_fbdev.h"
#  include "src/drivers/evdev/lv_evdev.h"
#  include <fcntl.h>
#  include <linux/input.h>
#  include <linux/kd.h>
#  include <sys/ioctl.h>
#endif

static volatile sig_atomic_t g_quit;
static bool g_script_quit;

static void on_signal(int sig) { g_quit = 1; }

static uint32_t tick_cb(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void io_timer_cb(lv_timer_t *t)
{
    http_tick();
    moode_tick();
    logos_tick();
}

#ifdef MOODE_USE_SDL
/* High-DPI check (conf/sdl_hidpi.h): 2x the window on a Retina screen */
static void log_pixels(lv_timer_t *t)
{
    SDL_Renderer *r = lv_sdl_window_get_renderer(lv_timer_get_user_data(t));
    int ww = 0, wh = 0, pw = 0, ph = 0;
    SDL_Window *win = r ? SDL_RenderGetWindow(r) : NULL;
    if (win) {
        SDL_GetWindowSize(win, &ww, &wh);
        SDL_GetRendererOutputSize(r, &pw, &ph);
    }
    fprintf(stderr, "moode-lvgl: window %dx%d points, %dx%d pixels %s\n", ww, wh, pw, ph,
            win ? "" : SDL_GetError());
}
#endif

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--url URL] [--cache DIR] [--size WxH] [--fb DEV] [--touch DEV|auto]\n"
            "  --url    moode's web server (default $MOODE_URL or http://localhost)\n"
            "  --cache  logo cache (default $XDG_CACHE_HOME/moode-lvgl or ~/.cache/moode-lvgl)\n"
            "  --size   window size, SDL2 only (default 800x480)\n"
            "  --fb     framebuffer, FB only (default /dev/fb0)\n"
            "  --touch  touch input, FB only (default: the first touchscreen found)\n"
            "  --rotate 0|90|180|270, FB only: turn the UI on top of what the kernel does (default 0)\n"
            "  --touch-raw  FB: touch reports panel coordinates (default: already rotated by its driver)\n"
            "  --dim S, --sleep S  dim / turn off the screen after S seconds untouched,\n"
            "               0 = never (default: FB 30 and 120, SDL never)\n"
            "  --vt TTY  FB: the console to put in graphics mode (default /dev/tty1)\n"
            "  --console-text TTY  FB: put TTY back in text mode and exit\n"
            "  --script test driver: \"wait MS; click X Y; drag X1 Y1 X2 Y2; shot F.ppm; quit\"\n",
            argv0);
}

#ifdef MOODE_USE_FB
/* The first /dev/input/eventN whose name looks like a touchscreen
 * (the official 7" panel is "generic ft5x06"). */
static const char *find_touch(char *out, size_t n)  /* out: >= 280 bytes */
{
    DIR *d = opendir("/sys/class/input");
    if (!d) return NULL;
    struct dirent *e;
    const char *found = NULL;
    while (!found && (e = readdir(d))) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        char p[320], name[128] = "";
        snprintf(p, sizeof p, "/sys/class/input/%s/device/name", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (fgets(name, sizeof name, f)) {
            if (strstr(name, "ft5x06") || strcasestr(name, "touch") || strstr(name, "FT5406") ||
                strstr(name, "Goodix") || strstr(name, "ADS7846")) {
                snprintf(out, n, "/dev/input/%s", e->d_name);
                found = out;
            }
        }
        fclose(f);
    }
    closedir(d);
    return found;
}
#endif

#ifdef MOODE_USE_FB
/* vt: e.g. /dev/tty1 (the unit gives group tty and CAP_SYS_TTY_CONFIG;
 * write access is enough for the ioctl). */
static int g_kd_fd = -1;
static void console_graphics(const char *vt, bool on)
{
    if (on) {
        g_kd_fd = open(vt, O_WRONLY | O_NOCTTY | O_CLOEXEC);
        if (g_kd_fd < 0 || ioctl(g_kd_fd, KDSETMODE, KD_GRAPHICS) != 0) {
            fprintf(stderr, "moode-lvgl: %s: can't set graphics mode (%m), console may draw over the UI\n", vt);
            if (g_kd_fd >= 0) close(g_kd_fd);
            g_kd_fd = -1;
        }
    } else if (g_kd_fd >= 0) {
        ioctl(g_kd_fd, KDSETMODE, KD_TEXT);
        close(g_kd_fd);
        g_kd_fd = -1;
    }
}

/* LVGL turns pointer input along with a rotated display, and in 9.2 its
 * evdev driver also adds lv_display_get_offset_x(), which for 180 is the
 * whole width: points come out a screen off. Wrap the driver's read: take
 * its point back to panel coordinates, then
 *  - touch already rotated by its driver (moode's 7" setup: the
 *    vc4-kms-dsi-7inch overlay with invx,invy): pre-flip it, so LVGL's
 *    turn lands back on it;
 *  - --touch-raw (panel coordinates): leave it to LVGL's turn.
 * Only 180 (moode's DSI choice for the 7" panel). */
static lv_indev_read_cb_t g_evdev_read;
static bool g_touch_prerotated;

static void touch_read(lv_indev_t *in, lv_indev_data_t *d)
{
    g_evdev_read(in, d);
    lv_display_t *disp = lv_indev_get_display(in);
    int32_t w = lv_display_get_horizontal_resolution(disp);
    int32_t h = lv_display_get_vertical_resolution(disp);
    int32_t x = d->point.x - lv_display_get_offset_x(disp);
    int32_t y = d->point.y - lv_display_get_offset_y(disp);
    d->point.x = g_touch_prerotated ? w - 1 - x : x;
    d->point.y = g_touch_prerotated ? h - 1 - y : y;
}

static void touch_fix_rotation(lv_indev_t *ti, bool prerotated)
{
    g_evdev_read = lv_indev_get_read_cb(ti);
    g_touch_prerotated = prerotated;
    lv_indev_set_read_cb(ti, touch_read);
    fprintf(stderr, "moode-lvgl: touch %s\n", prerotated
            ? "already rotated by its driver (--touch-raw if not)" : "in panel coordinates (--touch-raw)");
}
#endif

int main(int argc, char **argv)
{
    const char *url = getenv("MOODE_URL");
    const char *cache = NULL;
    int w = 800, h = 480;
    const char *fbdev = "/dev/fb0";
    const char *touch = "auto";
    const char *script = NULL;
    const char *vt = "/dev/tty1";
    /* 0: the kernel's framebuffer already applies moode's video=…,rotate=N
     * (checked on the 7" panel), and the touch driver its invx,invy. */
    int rotate = 0;
    bool touch_raw = false;
    lv_indev_t *pointer = NULL;
#ifdef MOODE_USE_FB
    int dim_s = 30, sleep_s = 120;
#else
    int dim_s = 0, sleep_s = 0;   /* a desktop window: off unless asked */
#endif

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--url") && v) { url = v; i++; }
        else if (!strcmp(a, "--cache") && v) { cache = v; i++; }
        else if (!strcmp(a, "--size") && v) { sscanf(v, "%dx%d", &w, &h); i++; }
        else if (!strcmp(a, "--fb") && v) { fbdev = v; i++; }
        else if (!strcmp(a, "--touch") && v) { touch = v; i++; }
        else if (!strcmp(a, "--script") && v) { script = v; i++; }
        else if (!strcmp(a, "--rotate") && v) { rotate = atoi(v); i++; }
        else if (!strcmp(a, "--touch-raw")) { touch_raw = true; }
        else if (!strcmp(a, "--dim") && v) { dim_s = atoi(v); i++; }
        else if (!strcmp(a, "--sleep") && v) { sleep_s = atoi(v); i++; }
        else if (!strcmp(a, "--vt") && v) { vt = v; i++; }
#ifdef MOODE_USE_FB
        else if (!strcmp(a, "--console-text") && v) {
            /* Put a VT back in text mode (the unit's ExecStopPost, in case
             * we were killed before doing it ourselves). */
            int fd = open(v, O_WRONLY | O_NOCTTY | O_CLOEXEC);
            int rc = fd >= 0 ? ioctl(fd, KDSETMODE, KD_TEXT) : -1;
            if (rc != 0) perror(v);
            return rc == 0 ? 0 : 1;
        }
#endif
        else { usage(argv[0]); return a[2] == 'h' ? 0 : 2; }
    }
    if (!url || !*url) url = "http://localhost";

    char cache_buf[512];
    if (!cache) {
        const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
        if (xdg && *xdg) snprintf(cache_buf, sizeof cache_buf, "%s/moode-lvgl", xdg);
        else if (home && *home) snprintf(cache_buf, sizeof cache_buf, "%s/.cache/moode-lvgl", home);
        else snprintf(cache_buf, sizeof cache_buf, "/var/cache/moode-lvgl");
        cache = cache_buf;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    lv_init();
    lv_tick_set_cb(tick_cb);

    lv_display_t *disp;
#ifdef MOODE_USE_SDL
    disp = lv_sdl_window_create(w, h);
    lv_sdl_window_set_title(disp, "moode-lvgl");
    pointer = lv_sdl_mouse_create();
    lv_timer_set_repeat_count(lv_timer_create(log_pixels, 300, disp), 1);
    (void)fbdev; (void)touch; (void)rotate; (void)touch_raw; (void)vt;
#else
    (void)w; (void)h;
    console_graphics(vt, true);
    disp = lv_linux_fbdev_create();
    lv_linux_fbdev_set_file(disp, fbdev);
    if (rotate == 180) lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_180);
    else if (rotate == 90) lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_90);
    else if (rotate == 270) lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_270);
    fprintf(stderr, "moode-lvgl: %s, rotation %d\n", fbdev, rotate);
    char touch_buf[300];
    const char *tdev = strcmp(touch, "auto") ? touch : find_touch(touch_buf, sizeof touch_buf);
    if (tdev) {
        lv_indev_t *ti = lv_evdev_create(LV_INDEV_TYPE_POINTER, tdev);
        if (!ti) fprintf(stderr, "moode-lvgl: can't open %s\n", tdev);
        else {
            fprintf(stderr, "moode-lvgl: touch %s\n", tdev);
            pointer = ti;
            if (rotate == 180) touch_fix_rotation(ti, !touch_raw);
        }
    } else {
        fprintf(stderr, "moode-lvgl: no touchscreen found (--touch)\n");
    }
#endif
    if (!disp) {
        fprintf(stderr, "moode-lvgl: no display\n");
        return 1;
    }

    if (http_init() != 0) {
        fprintf(stderr, "moode-lvgl: curl init failed\n");
        return 1;
    }
    fprintf(stderr, "moode-lvgl: %s, logo cache %s\n", url, cache);

    theme_init(disp);
    logos_init(cache, ui_on_logo_ready);
    moode_init(url, ui_on_moode);
    ui_create();
    screen_init(disp, pointer, dim_s, sleep_s);
    lv_timer_create(io_timer_cb, 16, NULL);
    if (script) script_start(script, &g_script_quit);

    while (!g_quit && !g_script_quit) {
        uint32_t ms = lv_timer_handler();
        if (ms > 16) ms = 16;
        usleep(ms * 1000);
    }

    http_cleanup();
#ifdef MOODE_USE_FB
    console_graphics(vt, false);
#endif
    return 0;
}
