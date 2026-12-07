/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* ui.c — see ui.h
 *
 * Layout (800×480, adapts to the display's size):
 *
 *   ┌ header 56 ─ "Radio"   [Favourites] [All] [Recent]        ● moode ┐
 *   │ grid: tiles 152×150, absolutely placed (no flex: 260 tiles relayout │
 *   │ is too slow on a Pi 3), logos loaded only for the visible rows      │
 *   └ bar 88 ─ [logo] station / title          [−] 61 [+]  (▶/■)        ┘
 *
 * Tapping the bar opens Now Playing (the 250 px logo, title, volume).
 */
#include "ui.h"
#include "logos.h"
#include "moode.h"
#include "theme.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HEADER_H   56
#define BAR_H      88
#define TILE_W     152
#define TILE_H     150
#define GAP        8
#define LOGO_SM    80
#define LOGO_LG    250
#define VOL_STEP   5

enum { TAB_FAV, TAB_ALL, TAB_RECENT, TAB_COUNT };

typedef struct {
    const station_t *st;     /* NULL for a Recent entry without a station */
    const recent_t *rc;      /* Recent tab only */
    char *logo_url;
    lv_obj_t *tile, *img;
    bool logo_set;
} tile_t;

static int g_w, g_h, g_cols;
static int g_tab = -1;

static lv_obj_t *g_tabs[TAB_COUNT];
static lv_obj_t *g_conn;
static lv_obj_t *g_grid, *g_empty;
static tile_t *g_tiles;
static int g_ntiles;

static lv_obj_t *g_bar_ph, *g_bar_ph_lbl, *g_bar_img, *g_bar_name, *g_bar_title;
static lv_obj_t *g_bar_play, *g_bar_vol;
static char *g_bar_logo_url;

static lv_obj_t *g_np, *g_np_ph, *g_np_ph_lbl, *g_np_img, *g_np_name, *g_np_title, *g_np_meta;
static lv_obj_t *g_np_play, *g_np_slider, *g_np_vol;
static char *g_np_logo_url;
static bool g_dragging_volume;

/* Renderer overlay (AirPlay, Spotify, …: they own the output) */
static lv_obj_t *g_rd, *g_rd_kicker, *g_rd_ph, *g_rd_ph_lbl, *g_rd_img, *g_rd_title, *g_rd_artist;
static lv_obj_t *g_rd_album, *g_rd_format, *g_rd_btn, *g_rd_note;
static char *g_rd_cover_url;

/* Tapped, not confirmed by a status yet: shows as playing meanwhile */
static const station_t *g_pending;
static uint32_t g_pending_at;

/* ------------------------------------------------------------------ helpers */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_add_style(o, &st_plain, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text ? text : "");
    return l;
}

static lv_obj_t *icon_button(lv_obj_t *parent, int size, const char *icon, bool accent,
                             lv_event_cb_t cb)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, accent ? &st_accent_btn : &st_icon_btn, 0);
    lv_obj_add_style(b, accent ? &st_accent_btn_pr : &st_icon_btn_pr, LV_STATE_PRESSED);
    lv_obj_set_size(b, size, size);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b, 6);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, icon);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

/* Text wrapped to at most max_lines, "…" after that; hidden when empty.
 * (LV_LABEL_LONG_DOT only wraps within a fixed height, so size it here.) */
static void set_lines(lv_obj_t *l, const char *text, int max_lines)
{
    if (!text || !*text) {
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(l, "");
        return;
    }
    lv_obj_remove_flag(l, LV_OBJ_FLAG_HIDDEN);
    const lv_font_t *f = lv_obj_get_style_text_font(l, 0);
    int32_t ls = lv_obj_get_style_text_line_space(l, 0);
    int32_t ltr = lv_obj_get_style_text_letter_space(l, 0);
    lv_point_t sz;
    lv_text_get_size(&sz, text, f, ltr, ls, lv_obj_get_width(l), LV_TEXT_FLAG_NONE);
    int32_t line_h = lv_font_get_line_height(f) + ls;
    int lines = (sz.y + ls) / line_h;
    if (lines < 1) lines = 1;
    if (lines > max_lines) lines = max_lines;
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_height(l, lines * line_h - ls);
    lv_label_set_text(l, text);
}

static void set_button_icon(lv_obj_t *b, const char *icon)
{
    lv_obj_t *l = lv_obj_get_child(b, 0);
    if (strcmp(lv_label_get_text(l), icon) != 0) lv_label_set_text(l, icon);
}

/* A rounded colour square with initials, the logo image above it. The
 * placeholder stays visible if the image never loads or won't decode. */
static lv_obj_t *logo_box(lv_obj_t *parent, int size, const lv_font_t *font,
                          lv_obj_t **ph_out, lv_obj_t **ph_lbl_out)
{
    lv_obj_t *ph = lv_obj_create(parent);
    lv_obj_remove_style_all(ph);
    lv_obj_set_size(ph, size, size);
    lv_obj_set_style_bg_opa(ph, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ph, size / 8, 0);
    lv_obj_remove_flag(ph, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(ph, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_t *pl = label(ph, font, C_TEXT, "");
    lv_obj_center(pl);
    lv_obj_t *img = lv_image_create(ph);
    lv_obj_set_size(img, size, size);
    lv_obj_add_flag(img, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE);
    if (ph_out) *ph_out = ph;
    if (ph_lbl_out) *ph_lbl_out = pl;
    return img;
}

static void set_placeholder(lv_obj_t *ph, lv_obj_t *pl, const char *name)
{
    char ini[16];
    theme_initials(name, ini, sizeof ini);
    lv_obj_set_style_bg_color(ph, theme_name_color(name), 0);
    lv_label_set_text(pl, ini);
}

/* Point an image at a logo URL: the file when cached (else on a later
 * ui_on_logo_ready), nothing for no URL. *cur remembers what's shown. */
static void show_logo(lv_obj_t *img, char **cur, char *url /* takes it */, int size)
{
    if (url && *cur && !strcmp(url, *cur) && lv_image_get_src(img)) { free(url); return; }
    free(*cur);
    *cur = url;
    const char *path = url ? logos_get(url, size) : NULL;
    if (path || lv_image_get_src(img)) lv_image_set_src(img, path);
}

/* -------------------------------------------------------------------- grid */

static bool is_playing(const station_t *st, const recent_t *rc)
{
    const moode_status_t *s = moode_status();
    if (g_pending) return st && st == g_pending;
    if (!s->valid || strcmp(s->state, "play") != 0) return false;
    const station_t *cur = moode_current_station();
    if (st) return st == cur;
    return rc && !strcmp(rc->file, s->file);
}

static void mark_playing_tiles(void)
{
    for (int i = 0; i < g_ntiles; i++) {
        tile_t *t = &g_tiles[i];
        if (is_playing(t->st, t->rc)) lv_obj_add_state(t->tile, LV_STATE_CHECKED);
        else lv_obj_remove_state(t->tile, LV_STATE_CHECKED);
    }
}

static void load_visible_logos(void)
{
    if (!g_ntiles) return;
    int row_h = TILE_H + GAP;
    int top = lv_obj_get_scroll_y(g_grid);
    int h = lv_obj_get_height(g_grid);
    int first = top / row_h - 1;
    int last = (top + h) / row_h + 1;
    if (first < 0) first = 0;
    for (int row = last; row >= first; row--) {      /* top rows asked last = first served */
        for (int c = 0; c < g_cols; c++) {
            int i = row * g_cols + c;
            if (i >= g_ntiles) continue;
            tile_t *t = &g_tiles[i];
            if (t->logo_set || !t->logo_url) continue;
            const char *path = logos_get(t->logo_url, LOGO_SM);
            if (path) {
                lv_image_set_src(t->img, path);
                t->logo_set = true;
            }
        }
    }
}

static void on_grid_scroll(lv_event_t *e)
{
    load_visible_logos();
}

static void on_tile_click(lv_event_t *e)
{
    tile_t *t = lv_event_get_user_data(e);
    if (t->st) {
        g_pending = t->st;
        g_pending_at = lv_tick_get();
        moode_play_station(t->st);
    } else if (t->rc) {
        moode_play_recent(t->rc);
    }
    mark_playing_tiles();
}

static void clear_grid(void)
{
    for (int i = 0; i < g_ntiles; i++) free(g_tiles[i].logo_url);
    free(g_tiles);
    g_tiles = NULL;
    g_ntiles = 0;
    lv_obj_clean(g_grid);
    g_empty = NULL;
}

static void add_tile(int i, const station_t *st, const recent_t *rc)
{
    tile_t *t = &g_tiles[i];
    t->st = st;
    t->rc = rc;
    t->logo_url = st ? moode_logo_url(st, true) : NULL;
    const char *name = st ? st->name : rc->name;

    int pad = (g_w - g_cols * TILE_W - (g_cols - 1) * GAP) / 2;
    lv_obj_t *tile = lv_obj_create(g_grid);
    lv_obj_remove_style_all(tile);
    lv_obj_add_style(tile, &st_tile, 0);
    lv_obj_add_style(tile, &st_tile_pr, LV_STATE_PRESSED);
    lv_obj_add_style(tile, &st_tile_on, LV_STATE_CHECKED);
    lv_obj_set_pos(tile, pad + (i % g_cols) * (TILE_W + GAP), GAP + (i / g_cols) * (TILE_H + GAP));
    lv_obj_set_size(tile, TILE_W, TILE_H);
    lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile, on_tile_click, LV_EVENT_CLICKED, t);
    t->tile = tile;

    lv_obj_t *ph, *pl;
    t->img = logo_box(tile, LOGO_SM, &font_title_22, &ph, &pl);
    lv_obj_align(ph, LV_ALIGN_TOP_MID, 0, 12);
    set_placeholder(ph, pl, name);

    lv_obj_t *l = lv_label_create(tile);
    lv_obj_set_style_text_font(l, &font_body_16, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(l, -2, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, TILE_W - 16, 38);
    lv_label_set_text(l, name);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -8);
}

static void show_empty(const char *text)
{
    g_empty = label(g_grid, &font_body_22, C_MUTED, text);
    lv_obj_set_width(g_empty, g_w - 80);
    lv_obj_set_style_text_align(g_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(g_empty, LV_ALIGN_CENTER, 0, 0);
}

static void build_grid(void)
{
    clear_grid();
    int n = g_tab == TAB_FAV ? moode_favorite_count()
          : g_tab == TAB_ALL ? moode_station_count()
          : moode_recent_count();
    if (n == 0) {
        bool loaded = moode_station_count() > 0;
        show_empty(!loaded ? (moode_online() ? "Loading stations…" : moode_last_error())
                   : g_tab == TAB_FAV ? "No favourite stations yet.\nMark some in moOde's Radio view."
                   : g_tab == TAB_RECENT ? "Nothing played yet."
                   : "No stations.");
        return;
    }
    g_tiles = calloc(n, sizeof *g_tiles);
    g_ntiles = n;
    for (int i = 0; i < n; i++) {
        if (g_tab == TAB_FAV) add_tile(i, moode_favorite(i), NULL);
        else if (g_tab == TAB_ALL) add_tile(i, moode_station(i), NULL);
        else { const recent_t *r = moode_recent(i); add_tile(i, r->station, r); }
    }
    /* room below the last row */
    lv_obj_t *spacer = plain(g_grid);
    lv_obj_set_size(spacer, 1, GAP);
    lv_obj_set_pos(spacer, 0, GAP + ((n + g_cols - 1) / g_cols) * (TILE_H + GAP));
    mark_playing_tiles();
    lv_obj_update_layout(g_grid);
    load_visible_logos();
}

static void select_tab(int tab)
{
    if (tab == g_tab) return;
    g_tab = tab;
    for (int i = 0; i < TAB_COUNT; i++) {
        if (i == tab) lv_obj_add_state(g_tabs[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(g_tabs[i], LV_STATE_CHECKED);
    }
    build_grid();
    lv_obj_scroll_to_y(g_grid, 0, LV_ANIM_OFF);
}

static void on_tab(lv_event_t *e)
{
    select_tab((int)(intptr_t)lv_event_get_user_data(e));
}

static void update_tab_labels(void)
{
    static const char *names[TAB_COUNT] = { ICON_STAR "  Favourites", ICON_LIST "  All", ICON_HISTORY "  Recent" };
    int counts[TAB_COUNT] = { moode_favorite_count(), moode_station_count(), moode_recent_count() };
    for (int i = 0; i < TAB_COUNT; i++) {
        char buf[64];
        if (counts[i]) snprintf(buf, sizeof buf, "%s  %d", names[i], counts[i]);
        else snprintf(buf, sizeof buf, "%s", names[i]);
        lv_label_set_text(lv_obj_get_child(g_tabs[i], 0), buf);
    }
}

/* ------------------------------------------------------------ now playing */

static void on_play(lv_event_t *e)
{
    g_pending = NULL;
    moode_toggle_play();
}

static void volume_step(int d)
{
    const moode_status_t *s = moode_status();
    if (s->volume < 0) return;
    moode_set_volume(s->volume + d);
    ui_on_moode(MOODE_EV_STATUS);
}

static void on_vol_down(lv_event_t *e) { volume_step(-VOL_STEP); }
static void on_vol_up(lv_event_t *e) { volume_step(VOL_STEP); }

static void on_slider(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    int v = lv_slider_get_value(g_np_slider);
    if (code == LV_EVENT_PRESSED) {
        g_dragging_volume = true;
    } else if (code == LV_EVENT_VALUE_CHANGED) {
        lv_label_set_text_fmt(g_np_vol, "%d", v);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        g_dragging_volume = false;
        moode_set_volume(v);
        ui_on_moode(MOODE_EV_STATUS);
    }
}

static void open_np(lv_event_t *e)
{
    lv_obj_remove_flag(g_np, LV_OBJ_FLAG_HIDDEN);
    ui_on_moode(MOODE_EV_STATUS);
}

static void close_np(lv_event_t *e)
{
    lv_obj_add_flag(g_np, LV_OBJ_FLAG_HIDDEN);
}

static void build_np(lv_obj_t *scr)
{
    g_np = lv_obj_create(scr);
    lv_obj_remove_style_all(g_np);
    lv_obj_set_size(g_np, g_w, g_h);
    lv_obj_set_style_bg_opa(g_np, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(g_np, lv_color_hex(C_BG), 0);
    lv_obj_remove_flag(g_np, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_np, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *close = icon_button(g_np, 56, ICON_DOWN, false, close_np);
    lv_obj_align(close, LV_ALIGN_TOP_LEFT, 16, 12);

    int logo_x = 48;
    g_np_img = logo_box(g_np, LOGO_LG, &font_title_34, &g_np_ph, &g_np_ph_lbl);
    lv_obj_align(g_np_ph, LV_ALIGN_LEFT_MID, logo_x, 10);

    int col_x = logo_x + LOGO_LG + 40;
    int col_w = g_w - col_x - 32;
    lv_obj_t *col = plain(g_np);
    lv_obj_set_pos(col, col_x, 0);
    lv_obj_set_size(col, col_w, g_h);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(col, 10, 0);

    lv_obj_t *kicker = label(col, &font_body_16, C_ACCENT, ICON_TOWER "  NOW PLAYING");
    lv_obj_set_style_text_letter_space(kicker, 2, 0);

    g_np_name = label(col, &font_title_34, C_TEXT, "");
    lv_obj_set_width(g_np_name, col_w);
    lv_label_set_long_mode(g_np_name, LV_LABEL_LONG_DOT);

    g_np_title = label(col, &font_body_22, C_TEXT, "");
    lv_obj_set_width(g_np_title, col_w);
    lv_label_set_long_mode(g_np_title, LV_LABEL_LONG_DOT);

    g_np_meta = label(col, &font_body_16, C_MUTED, "");
    lv_obj_set_width(g_np_meta, col_w);
    lv_label_set_long_mode(g_np_meta, LV_LABEL_LONG_DOT);

    lv_obj_t *ctl = plain(col);
    lv_obj_set_size(ctl, col_w, 96);
    lv_obj_set_style_margin_top(ctl, 12, 0);
    lv_obj_set_flex_flow(ctl, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ctl, 14, 0);

    g_np_play = icon_button(ctl, 88, ICON_PLAY, true, on_play);
    lv_obj_set_style_text_font(g_np_play, &font_icon_40, 0);
    lv_obj_set_style_margin_right(g_np_play, 12, 0);

    lv_obj_t *vd = icon_button(ctl, 48, ICON_VOL_DOWN, false, on_vol_down);
    (void)vd;
    g_np_slider = lv_slider_create(ctl);
    lv_obj_set_flex_grow(g_np_slider, 1);
    lv_obj_set_height(g_np_slider, 10);
    lv_slider_set_range(g_np_slider, 0, 100);
    lv_obj_set_ext_click_area(g_np_slider, 24);
    lv_obj_set_style_bg_color(g_np_slider, lv_color_hex(C_SURFACE_HI), LV_PART_MAIN);
    lv_obj_add_event_cb(g_np_slider, on_slider, LV_EVENT_ALL, NULL);
    lv_obj_t *vu = icon_button(ctl, 48, ICON_VOL_UP, false, on_vol_up);
    (void)vu;
    g_np_vol = label(ctl, &font_body_22, C_MUTED, "");
    lv_obj_set_width(g_np_vol, 40);
}

/* --------------------------------------------------------------- renderer */

static void on_disconnect(lv_event_t *e)
{
    if (!moode_renderer()->disconnecting) moode_disconnect_renderer();
}

static void build_renderer(lv_obj_t *scr)
{
    g_rd = lv_obj_create(scr);
    lv_obj_remove_style_all(g_rd);
    lv_obj_set_size(g_rd, g_w, g_h);
    lv_obj_set_style_bg_opa(g_rd, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(g_rd, lv_color_hex(C_BG), 0);
    lv_obj_remove_flag(g_rd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_rd, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_CLICKABLE);   /* swallow taps */

    int logo_x = 48;
    g_rd_img = logo_box(g_rd, LOGO_LG, &font_title_34, &g_rd_ph, &g_rd_ph_lbl);
    lv_obj_align(g_rd_ph, LV_ALIGN_LEFT_MID, logo_x, 0);

    int col_x = logo_x + LOGO_LG + 40, col_w = g_w - col_x - 32;
    lv_obj_t *col = plain(g_rd);
    lv_obj_set_pos(col, col_x, 0);
    lv_obj_set_size(col, col_w, g_h);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(col, 8, 0);

    g_rd_kicker = label(col, &font_body_16, C_ACCENT, "");
    lv_obj_set_style_text_letter_space(g_rd_kicker, 2, 0);

    g_rd_title = label(col, &font_title_34, C_TEXT, "");
    lv_obj_set_width(g_rd_title, col_w);
    lv_label_set_long_mode(g_rd_title, LV_LABEL_LONG_DOT);

    g_rd_artist = label(col, &font_body_22, C_TEXT, "");
    lv_obj_set_width(g_rd_artist, col_w);
    lv_label_set_long_mode(g_rd_artist, LV_LABEL_LONG_DOT);

    g_rd_album = label(col, &font_body_18, C_MUTED, "");
    lv_obj_set_width(g_rd_album, col_w);
    lv_label_set_long_mode(g_rd_album, LV_LABEL_LONG_DOT);

    g_rd_format = label(col, &font_body_16, C_MUTED, "");

    g_rd_btn = lv_obj_create(col);
    lv_obj_remove_style_all(g_rd_btn);
    lv_obj_add_style(g_rd_btn, &st_accent_btn, 0);
    lv_obj_add_style(g_rd_btn, &st_accent_btn_pr, LV_STATE_PRESSED);
    lv_obj_set_style_text_font(g_rd_btn, &font_body_22, 0);
    lv_obj_set_style_pad_hor(g_rd_btn, 28, 0);
    lv_obj_set_style_pad_ver(g_rd_btn, 16, 0);
    lv_obj_set_style_bg_color(g_rd_btn, lv_color_hex(C_SURFACE_HI), LV_STATE_DISABLED);
    lv_obj_set_style_text_color(g_rd_btn, lv_color_hex(C_MUTED), LV_STATE_DISABLED);
    lv_obj_set_style_margin_top(g_rd_btn, 18, 0);
    lv_obj_set_size(g_rd_btn, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_remove_flag(g_rd_btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_rd_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_rd_btn, 8);
    lv_label_create(g_rd_btn);
    lv_obj_add_event_cb(g_rd_btn, on_disconnect, LV_EVENT_CLICKED, NULL);

    g_rd_note = label(col, &font_body_18, C_MUTED, "");
    lv_obj_set_width(g_rd_note, col_w);
    lv_label_set_long_mode(g_rd_note, LV_LABEL_LONG_WRAP);
}

static void update_renderer(void)
{
    const renderer_t *r = moode_renderer();
    if (r->kind == R_NONE) {
        lv_obj_add_flag(g_rd, LV_OBJ_FLAG_HIDDEN);
        show_logo(g_rd_img, &g_rd_cover_url, NULL, LOGO_LG);
        return;
    }
    lv_obj_remove_flag(g_rd, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_rd);

    char kicker[96], upper[64];
    snprintf(upper, sizeof upper, "%s", r->name);
    for (char *p = upper; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
    snprintf(kicker, sizeof kicker, ICON_TOWER "  %s ACTIVE", upper);
    lv_label_set_text(g_rd_kicker, kicker);

    bool meta = r->title[0] != '\0';
    char fallback[96];
    snprintf(fallback, sizeof fallback, "%s is playing", r->name);
    set_lines(g_rd_title, meta ? r->title : fallback, 2);
    set_lines(g_rd_artist, r->artist, 2);
    set_lines(g_rd_album, r->album, 1);
    set_lines(g_rd_format, r->format, 1);

    set_placeholder(g_rd_ph, g_rd_ph_lbl, r->name);
    show_logo(g_rd_img, &g_rd_cover_url, r->cover[0] ? strdup(r->cover) : NULL, LOGO_LG);

    if (r->action) {
        lv_obj_remove_flag(g_rd_btn, LV_OBJ_FLAG_HIDDEN);
        char txt[64];
        if (r->disconnecting)
            snprintf(txt, sizeof txt, "%s", !strcmp(r->action, "Turn off") ? "Turning off…" : "Disconnecting…");
        else
            snprintf(txt, sizeof txt, ICON_CLOSE "  %s", r->action);
        lv_label_set_text(lv_obj_get_child(g_rd_btn, 0), txt);
        if (r->disconnecting) lv_obj_add_state(g_rd_btn, LV_STATE_DISABLED);
        else lv_obj_remove_state(g_rd_btn, LV_STATE_DISABLED);
        lv_label_set_text(g_rd_note, "");
    } else {
        lv_obj_add_flag(g_rd_btn, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(g_rd_note, r->kind == R_BLUETOOTH
                          ? "Disconnect on the phone, or in moOde's Bluetooth Control."
                          : "Switch the input back in moOde's Audio settings.");
    }
}

/* ------------------------------------------------------------------ build */

static void build_header(lv_obj_t *scr)
{
    lv_obj_t *hdr = plain(scr);
    lv_obj_set_size(hdr, g_w, HEADER_H);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(hdr, 16, 0);
    lv_obj_set_style_pad_column(hdr, 8, 0);

    lv_obj_t *logo = label(hdr, &font_title_22, C_ACCENT, "radio");
    lv_obj_set_style_margin_right(logo, 12, 0);

    for (int i = 0; i < TAB_COUNT; i++) {
        lv_obj_t *p = lv_obj_create(hdr);
        lv_obj_remove_style_all(p);
        lv_obj_add_style(p, &st_pill, 0);
        lv_obj_add_style(p, &st_pill_on, LV_STATE_CHECKED);
        lv_obj_set_size(p, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(p, 8);
        lv_label_create(p);
        lv_obj_add_event_cb(p, on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        g_tabs[i] = p;
    }
    update_tab_labels();

    g_conn = label(hdr, &font_body_16, C_MUTED, "");
    lv_obj_set_flex_grow(g_conn, 1);
    lv_obj_set_style_text_align(g_conn, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(g_conn, LV_LABEL_LONG_DOT);
}

static void build_bar(lv_obj_t *scr)
{
    lv_obj_t *bar = plain(scr);
    lv_obj_set_size(bar, g_w, BAR_H);
    lv_obj_set_pos(bar, 0, g_h - BAR_H);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(C_SURFACE), 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_border_color(bar, lv_color_hex(C_LINE), 0);

    /* the left part opens Now Playing */
    int right_w = 300;
    lv_obj_t *np = plain(bar);
    lv_obj_set_size(np, g_w - right_w, BAR_H);
    lv_obj_add_flag(np, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(np, open_np, LV_EVENT_CLICKED, NULL);

    g_bar_img = logo_box(np, LOGO_SM, &font_title_22, &g_bar_ph, &g_bar_ph_lbl);
    lv_obj_set_pos(g_bar_ph, 8, (BAR_H - LOGO_SM) / 2);
    lv_obj_set_style_bg_color(g_bar_ph, lv_color_hex(C_SURFACE_HI), 0);

    int tx = 8 + LOGO_SM + 14, tw = g_w - right_w - tx - 8;
    g_bar_name = label(np, &font_title_22, C_TEXT, "");
    lv_obj_set_width(g_bar_name, tw);
    lv_label_set_long_mode(g_bar_name, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(g_bar_name, tx, 14);
    g_bar_title = label(np, &font_body_18, C_MUTED, "");
    lv_obj_set_width(g_bar_title, tw);
    lv_label_set_long_mode(g_bar_title, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(g_bar_title, tx, 48);

    lv_obj_t *ctl = plain(bar);
    lv_obj_set_size(ctl, right_w, BAR_H);
    lv_obj_align(ctl, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_flex_flow(ctl, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_right(ctl, 16, 0);
    lv_obj_set_style_pad_column(ctl, 10, 0);

    icon_button(ctl, 52, ICON_VOL_DOWN, false, on_vol_down);
    g_bar_vol = label(ctl, &font_body_22, C_TEXT, "–");
    lv_obj_set_width(g_bar_vol, 44);
    lv_obj_set_style_text_align(g_bar_vol, LV_TEXT_ALIGN_CENTER, 0);
    icon_button(ctl, 52, ICON_VOL_UP, false, on_vol_up);
    g_bar_play = icon_button(ctl, 64, ICON_PLAY, true, on_play);
    lv_obj_set_style_margin_left(g_bar_play, 10, 0);
}

void ui_create(void)
{
    lv_display_t *d = lv_display_get_default();
    g_w = lv_display_get_horizontal_resolution(d);
    g_h = lv_display_get_vertical_resolution(d);
    g_cols = (g_w + GAP) / (TILE_W + GAP);
    if (g_cols < 1) g_cols = 1;

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    build_header(scr);

    g_grid = lv_obj_create(scr);
    lv_obj_remove_style_all(g_grid);
    lv_obj_set_pos(g_grid, 0, HEADER_H);
    lv_obj_set_size(g_grid, g_w, g_h - HEADER_H - BAR_H);
    lv_obj_set_scroll_dir(g_grid, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_grid, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_bg_color(g_grid, lv_color_hex(C_MUTED), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(g_grid, LV_OPA_50, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(g_grid, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(g_grid, 2, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(g_grid, 2, LV_PART_SCROLLBAR);
    lv_obj_add_event_cb(g_grid, on_grid_scroll, LV_EVENT_SCROLL, NULL);
    lv_obj_add_event_cb(g_grid, on_grid_scroll, LV_EVENT_SCROLL_END, NULL);

    build_bar(scr);
    build_np(scr);
    build_renderer(scr);

    select_tab(TAB_FAV);
    ui_on_moode(MOODE_EV_CONN | MOODE_EV_STATUS | MOODE_EV_RENDERER);
}

/* --------------------------------------------------------------- updates */

static void update_status(void)
{
    const moode_status_t *s = moode_status();
    const station_t *cur = moode_current_station();
    bool playing = s->valid && !strcmp(s->state, "play");

    /* A tap shows as playing until the status follows (or 8 s pass) */
    if (g_pending && ((playing && cur == g_pending) || lv_tick_elaps(g_pending_at) > 8000))
        g_pending = NULL;
    const station_t *show = g_pending ? g_pending : cur;

    const char *name = show ? show->name : (s->album[0] ? s->album : (s->valid ? "Nothing playing" : ""));
    const char *title = g_pending ? "Tuning in…" : (!s->valid ? "" : !playing ? "Stopped" : s->title);
    /* moode's title when a stream sends no metadata: show the genre instead */
    if (!strcmp(title, "Radio station"))   /* DEFAULT_RADIO_TITLE */
        title = show && show->genre[0] ? show->genre : "";
    if (!strcmp(title, name)) title = "";

    lv_label_set_text(g_bar_name, name);
    lv_label_set_text(g_bar_title, title);
    set_lines(g_np_name, name, 2);
    set_lines(g_np_title, title, 3);

    char meta[160] = "";
    if (show) {
        int n = 0;
        if (show->format[0]) n += snprintf(meta + n, sizeof meta - n, "%s", show->format);
        if (show->bitrate) n += snprintf(meta + n, sizeof meta - n, "%s%d kbps", n ? "  ·  " : "", show->bitrate);
        if (show->genre[0] && n < (int)sizeof meta) n += snprintf(meta + n, sizeof meta - n, "%s%s", n ? "  ·  " : "", show->genre);
        if (show->country[0] && n < (int)sizeof meta) snprintf(meta + n, sizeof meta - n, "%s%s", n ? "  ·  " : "", show->country);
    }
    set_lines(g_np_meta, meta, 1);

    set_placeholder(g_bar_ph, g_bar_ph_lbl, name);
    set_placeholder(g_np_ph, g_np_ph_lbl, name);
    show_logo(g_bar_img, &g_bar_logo_url, show ? moode_logo_url(show, true) : NULL, LOGO_SM);
    show_logo(g_np_img, &g_np_logo_url, show ? moode_logo_url(show, false) : NULL, LOGO_LG);

    /* radio: stop rather than pause (what moode's toggle does too) */
    const char *icon = (playing || g_pending) ? ICON_STOP : ICON_PLAY;
    set_button_icon(g_bar_play, icon);
    set_button_icon(g_np_play, icon);

    if (s->volume >= 0) {
        lv_label_set_text_fmt(g_bar_vol, "%d", s->volume);
        if (!g_dragging_volume) {
            lv_slider_set_value(g_np_slider, s->volume, LV_ANIM_OFF);
            lv_label_set_text_fmt(g_np_vol, "%d", s->volume);
        }
    } else {
        lv_label_set_text(g_bar_vol, "–");
        lv_label_set_text(g_np_vol, "");
    }

    mark_playing_tiles();
}

static void update_conn(void)
{
    if (moode_online()) {
        const char *host = moode_base_url();
        const char *p = strstr(host, "://");
        char buf[160];
        snprintf(buf, sizeof buf, "%s", p ? p + 3 : host);
        size_t n = strlen(buf);
        if (n && buf[n - 1] == '/') buf[n - 1] = '\0';
        lv_label_set_text_fmt(g_conn, ICON_WIFI "  %s", buf);
        lv_obj_set_style_text_color(g_conn, lv_color_hex(C_MUTED), 0);
    } else {
        lv_label_set_text_fmt(g_conn, ICON_WARNING "  %s", moode_last_error());
        lv_obj_set_style_text_color(g_conn, lv_color_hex(C_ERROR), 0);
    }
}

void ui_on_moode(unsigned ev)
{
    if (!g_grid) return;
    if (ev & MOODE_EV_CONN) {
        update_conn();
        if (!g_ntiles) build_grid();    /* refresh the empty-state text */
    }
    if (ev & MOODE_EV_STATIONS) {
        update_tab_labels();
        /* first load: land on All when there are no favourites */
        if (g_tab == TAB_FAV && moode_favorite_count() == 0 && moode_station_count() > 0)
            select_tab(TAB_ALL);
        else if (g_tab != TAB_RECENT)
            build_grid();
    }
    if (ev & MOODE_EV_RECENT) {
        update_tab_labels();
        if (g_tab == TAB_RECENT) {
            int y = lv_obj_get_scroll_y(g_grid);
            build_grid();
            lv_obj_scroll_to_y(g_grid, y, LV_ANIM_OFF);
        }
    }
    if (ev & (MOODE_EV_STATUS | MOODE_EV_STATIONS | MOODE_EV_RECENT)) update_status();
    if (ev & MOODE_EV_RENDERER) update_renderer();
}

void ui_on_logo_ready(void)
{
    load_visible_logos();
    /* the bar / Now Playing logos */
    const char *p;
    if (g_bar_logo_url && !lv_image_get_src(g_bar_img) && (p = logos_get(g_bar_logo_url, LOGO_SM)))
        lv_image_set_src(g_bar_img, p);
    if (g_np_logo_url && !lv_image_get_src(g_np_img) && (p = logos_get(g_np_logo_url, LOGO_LG)))
        lv_image_set_src(g_np_img, p);
    if (g_rd_cover_url && !lv_image_get_src(g_rd_img) && (p = logos_get(g_rd_cover_url, LOGO_LG)))
        lv_image_set_src(g_rd_img, p);
}
