/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* theme.c — see theme.h */
#include "theme.h"

#include <ctype.h>
#include <string.h>

lv_style_t st_plain, st_tile, st_tile_pr, st_tile_on, st_pill, st_pill_on;
lv_style_t st_icon_btn, st_icon_btn_pr, st_accent_btn, st_accent_btn_pr;

void theme_init(lv_display_t *disp)
{
    lv_theme_t *th = lv_theme_default_init(disp, lv_color_hex(C_ACCENT), lv_color_hex(C_ERROR),
                                           true, &font_body_18);
    lv_display_set_theme(disp, th);

    lv_style_init(&st_plain);
    lv_style_set_bg_opa(&st_plain, LV_OPA_TRANSP);
    lv_style_set_border_width(&st_plain, 0);
    lv_style_set_pad_all(&st_plain, 0);
    lv_style_set_radius(&st_plain, 0);
    lv_style_set_text_color(&st_plain, lv_color_hex(C_TEXT));

    lv_style_init(&st_tile);
    lv_style_set_bg_opa(&st_tile, LV_OPA_COVER);
    lv_style_set_bg_color(&st_tile, lv_color_hex(C_SURFACE));
    lv_style_set_radius(&st_tile, 14);
    lv_style_set_border_width(&st_tile, 2);
    lv_style_set_border_color(&st_tile, lv_color_hex(C_SURFACE));
    lv_style_set_text_color(&st_tile, lv_color_hex(C_TEXT));

    lv_style_init(&st_tile_pr);
    lv_style_set_bg_color(&st_tile_pr, lv_color_hex(C_SURFACE_HI));
    lv_style_set_border_color(&st_tile_pr, lv_color_hex(C_SURFACE_HI));

    lv_style_init(&st_tile_on);
    lv_style_set_border_color(&st_tile_on, lv_color_hex(C_ACCENT));
    lv_style_set_text_color(&st_tile_on, lv_color_hex(C_ACCENT));

    lv_style_init(&st_pill);
    lv_style_set_bg_opa(&st_pill, LV_OPA_COVER);
    lv_style_set_bg_color(&st_pill, lv_color_hex(C_SURFACE));
    lv_style_set_radius(&st_pill, LV_RADIUS_CIRCLE);
    lv_style_set_border_width(&st_pill, 0);
    lv_style_set_pad_hor(&st_pill, 18);
    lv_style_set_pad_ver(&st_pill, 8);
    lv_style_set_text_color(&st_pill, lv_color_hex(C_MUTED));
    lv_style_set_text_font(&st_pill, &font_body_18);

    lv_style_init(&st_pill_on);
    lv_style_set_bg_color(&st_pill_on, lv_color_hex(C_ACCENT));
    lv_style_set_text_color(&st_pill_on, lv_color_hex(C_ACCENT_INK));

    lv_style_init(&st_icon_btn);
    lv_style_set_bg_opa(&st_icon_btn, LV_OPA_COVER);
    lv_style_set_bg_color(&st_icon_btn, lv_color_hex(C_SURFACE));
    lv_style_set_radius(&st_icon_btn, LV_RADIUS_CIRCLE);
    lv_style_set_border_width(&st_icon_btn, 0);
    lv_style_set_text_color(&st_icon_btn, lv_color_hex(C_TEXT));
    lv_style_set_text_font(&st_icon_btn, &font_body_22);

    lv_style_init(&st_icon_btn_pr);
    lv_style_set_bg_color(&st_icon_btn_pr, lv_color_hex(C_SURFACE_HI));

    lv_style_init(&st_accent_btn);
    lv_style_set_bg_opa(&st_accent_btn, LV_OPA_COVER);
    lv_style_set_bg_color(&st_accent_btn, lv_color_hex(C_ACCENT));
    lv_style_set_radius(&st_accent_btn, LV_RADIUS_CIRCLE);
    lv_style_set_border_width(&st_accent_btn, 0);
    lv_style_set_text_color(&st_accent_btn, lv_color_hex(C_ACCENT_INK));
    lv_style_set_text_font(&st_accent_btn, &font_body_28);

    lv_style_init(&st_accent_btn_pr);
    lv_style_set_bg_color(&st_accent_btn_pr, lv_color_hex(0xd98f2f));
}

lv_color_t theme_name_color(const char *name)
{
    static const uint32_t pal[] = {
        0x4a3550, 0x2f4d48, 0x55402c, 0x2f3f57, 0x57303c, 0x3f5130, 0x53472a, 0x353a5c,
    };
    unsigned h = 5381;
    for (const char *p = name; p && *p; p++) h = h * 33 + (unsigned char)*p;
    return lv_color_hex(pal[h % (sizeof pal / sizeof pal[0])]);
}

/* First character (whole UTF-8 sequence) of the first two words */
void theme_initials(const char *name, char *out, size_t n)
{
    size_t o = 0;
    int words = 0;
    bool at_start = true;
    for (const char *p = name; p && *p && words < 2; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == ' ' || c == '-' || c == '.' || c == '(' || c == '/') { at_start = true; continue; }
        if (!at_start || (c < 0x80 && !isalnum(c))) continue;
        size_t len = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        if (o + len + 1 > n) break;
        for (size_t i = 0; i < len && p[i]; i++)
            out[o++] = (char)(len == 1 ? toupper((unsigned char)p[i]) : p[i]);
        p += len - 1;
        at_start = false;
        words++;
    }
    out[o] = '\0';
}
