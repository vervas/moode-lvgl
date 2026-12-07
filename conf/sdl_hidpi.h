/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* sdl_hidpi.h — SDL.h for LVGL's SDL driver (LV_SDL_INCLUDE_PATH), with
 * every window created high-DPI.
 *
 * LVGL creates its window without SDL_WINDOW_ALLOW_HIGHDPI, so on a Retina
 * Mac the 800×480 frame is a 1x window that macOS magnifies and smooths:
 * blurry. With the flag the renderer's output is the real pixel size and
 * SDL_RenderCopy scales the frame up nearest-neighbour (SDL's default
 * scale quality): sharp 2×2 pixels, what the Pi panel shows 1:1. Mouse
 * coordinates stay in window points, so input needs nothing. */
#ifndef MOODE_SDL_HIDPI_H
#define MOODE_SDL_HIDPI_H

#include <SDL2/SDL.h>

static inline SDL_Window *moode_sdl_create_window(const char *title, int x, int y, int w, int h,
                                                  Uint32 flags)
{
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    return SDL_CreateWindow(title, x, y, w, h, flags | SDL_WINDOW_ALLOW_HIGHDPI);
}
#define SDL_CreateWindow moode_sdl_create_window

#endif
