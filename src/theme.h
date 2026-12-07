/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* theme.h — the look: a dark, warm "radio dial" palette, fonts, styles.
 * Kept cheap for a Pi 3: flat fills, no shadows, gradients or opacity. */
#ifndef MOODE_THEME_H
#define MOODE_THEME_H

#include "lvgl.h"

#define C_BG          0x111214
#define C_SURFACE     0x1c1e22
#define C_SURFACE_HI  0x2a2d33
#define C_LINE        0x2c2f35
#define C_TEXT        0xf3eee4
#define C_MUTED       0x948f86
#define C_ACCENT      0xffb347   /* dial amber */
#define C_ACCENT_INK  0x1a1206
#define C_ERROR       0xff6b5b

/* Icons in the font_body_* and font_icon_40 fonts (FontAwesome) */
#define ICON_PLAY      "\xEF\x81\x8B"   /* F04B */
#define ICON_PAUSE     "\xEF\x81\x8C"   /* F04C */
#define ICON_STOP      "\xEF\x81\x8D"   /* F04D */
#define ICON_VOL_OFF   "\xEF\x80\xA6"   /* F026 */
#define ICON_VOL_DOWN  "\xEF\x80\xA7"   /* F027 */
#define ICON_VOL_UP    "\xEF\x80\xA8"   /* F028 */
#define ICON_STAR      "\xEF\x80\x85"   /* F005 */
#define ICON_LIST      "\xEF\x80\x8B"   /* F00B */
#define ICON_HISTORY   "\xEF\x87\x9A"   /* F1DA */
#define ICON_REFRESH   "\xEF\x80\xA1"   /* F021 */
#define ICON_CLOSE     "\xEF\x80\x8D"   /* F00D */
#define ICON_DOWN      "\xEF\x81\xB8"   /* F078 */
#define ICON_TOWER     "\xEF\x94\x99"   /* F519 */
#define ICON_WIFI      "\xEF\x87\xAB"   /* F1EB */
#define ICON_WARNING   "\xEF\x81\xB1"   /* F071 */

extern const lv_font_t font_body_16, font_body_18, font_body_22, font_body_28;
extern const lv_font_t font_title_22, font_title_34, font_icon_40;

extern lv_style_t st_plain;        /* no bg, no border, no padding */
extern lv_style_t st_tile;         /* station tile */
extern lv_style_t st_tile_pr;      /* pressed */
extern lv_style_t st_tile_on;      /* checked = playing */
extern lv_style_t st_pill;         /* header tab */
extern lv_style_t st_pill_on;
extern lv_style_t st_icon_btn;     /* round transparent icon button */
extern lv_style_t st_icon_btn_pr;
extern lv_style_t st_accent_btn;   /* round amber play/stop */
extern lv_style_t st_accent_btn_pr;

void theme_init(lv_display_t *disp);

/* A placeholder colour per name, and up to two initials (UTF-8). */
lv_color_t theme_name_color(const char *name);
void theme_initials(const char *name, char *out, size_t n);

#endif
