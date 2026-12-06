/* moode-lvgl — a native LVGL front end for moOde audio player.
 *
 * Talks to moode's own web API (see moode.h), so moode's server keeps
 * running for phones and laptops, and this replaces only the kiosk browser.
 *
 *   moode-lvgl [--url http://localhost] [--cache DIR]
 *              [--size 800x480]                  (SDL2)
 *              [--fb /dev/fb0] [--touch auto|/dev/input/eventN]   (FB)
 *
 * The URL also comes from $MOODE_URL. */
#include "http.h"
#include "logos.h"
#include "moode.h"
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
            "  --script test driver: \"wait MS; click X Y; drag X1 Y1 X2 Y2; shot F.ppm; quit\"\n",
            argv0);
}

#ifdef MOODE_USE_FB
/* The first /dev/input/eventN whose name looks like a touchscreen
 * (the official 7" panel is "generic ft5x06"). */
static const char *find_touch(char *out, size_t n)
{
    DIR *d = opendir("/sys/class/input");
    if (!d) return NULL;
    struct dirent *e;
    const char *found = NULL;
    while (!found && (e = readdir(d))) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        char p[256], name[128] = "";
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

int main(int argc, char **argv)
{
    const char *url = getenv("MOODE_URL");
    const char *cache = NULL;
    int w = 800, h = 480;
    const char *fbdev = "/dev/fb0";
    const char *touch = "auto";
    const char *script = NULL;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--url") && v) { url = v; i++; }
        else if (!strcmp(a, "--cache") && v) { cache = v; i++; }
        else if (!strcmp(a, "--size") && v) { sscanf(v, "%dx%d", &w, &h); i++; }
        else if (!strcmp(a, "--fb") && v) { fbdev = v; i++; }
        else if (!strcmp(a, "--touch") && v) { touch = v; i++; }
        else if (!strcmp(a, "--script") && v) { script = v; i++; }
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
    lv_sdl_mouse_create();
    lv_timer_set_repeat_count(lv_timer_create(log_pixels, 300, disp), 1);
    (void)fbdev; (void)touch;
#else
    (void)w; (void)h;
    disp = lv_linux_fbdev_create();
    lv_linux_fbdev_set_file(disp, fbdev);
    char touch_buf[64];
    const char *tdev = strcmp(touch, "auto") ? touch : find_touch(touch_buf, sizeof touch_buf);
    if (tdev) {
        lv_indev_t *ti = lv_evdev_create(LV_INDEV_TYPE_POINTER, tdev);
        if (!ti) fprintf(stderr, "moode-lvgl: can't open %s\n", tdev);
        else fprintf(stderr, "moode-lvgl: touch %s\n", tdev);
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
    lv_timer_create(io_timer_cb, 16, NULL);
    if (script) script_start(script, &g_script_quit);

    while (!g_quit && !g_script_quit) {
        uint32_t ms = lv_timer_handler();
        if (ms > 16) ms = 16;
        usleep(ms * 1000);
    }

    http_cleanup();
    return 0;
}
