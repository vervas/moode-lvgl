/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* ui.h — the radio screens: a tile grid of stations (Favourites / All /
 * Recent), a now-playing bar, and a full Now Playing view. */
#ifndef MOODE_UI_H
#define MOODE_UI_H

void ui_create(void);
void ui_on_moode(unsigned events);   /* moode_listener_t */
void ui_on_logo_ready(void);         /* logos_ready_cb_t */

#endif
