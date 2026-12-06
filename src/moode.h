/* moode.h — the slice of moOde's web API this UI uses (radio + transport).
 *
 * Everything goes through moode's own PHP endpoints, the same ones its web
 * app calls, so the web UI and this one can drive the player side by side:
 *
 *   GET  command/radio.php?cmd=get_stations        station list (cfg_radio)
 *   GET  engine-mpd.php?state=<last state>          status long-poll (MPD idle)
 *   GET  command/queue.php?cmd=get_playqueue        the queue = recent stations
 *   POST command/queue.php?cmd=play_item  path=RADIO/<name>.pls
 *        (play it if queued, else append + play: the web UI's one-touch Play)
 *   GET  command/index.php?cmd=toggle_play_pause    stop/play (radio = stop)
 *   GET  command/index.php?cmd=set_volume N         {volume, muted}
 *   GET  command/index.php?cmd=play N               raw MPD: play queue pos N
 *   GET  imagesw/radio-logos/thumbs/<name>[_sm].jpg 250 px / 80 px logos
 */
#ifndef MOODE_API_H
#define MOODE_API_H

#include <stdbool.h>

typedef struct {
    int  id;
    char *name;
    char *url;        /* stream URL (matches MPD's "file") */
    char *genre;
    char *country;
    char *format;
    char *logo;       /* "local" or an absolute URL */
    int  bitrate;
    bool favorite;    /* type 'f' */
    bool hidden;      /* type 'h' */
} station_t;

typedef struct {
    bool  valid;
    char  state[8];       /* play | stop | pause */
    char  file[512];
    char  title[256];
    char  album[256];     /* radio: the station's name */
    char  coverurl[512];
    char  encoded[32];
    char  bitrate[32];
    int   volume;         /* -1: no mixer */
    bool  muted;
    int   playlist;       /* queue version */
    int   song;           /* queue position, -1 */
} moode_status_t;

typedef struct {
    const station_t *station;  /* NULL when the stream isn't in the list */
    char name[128];
    char file[512];
    int  pos;                  /* queue position */
} recent_t;

enum {
    MOODE_EV_STATIONS = 1 << 0,
    MOODE_EV_STATUS   = 1 << 1,
    MOODE_EV_RECENT   = 1 << 2,
    MOODE_EV_CONN     = 1 << 3,
};
typedef void (*moode_listener_t)(unsigned events);

void moode_init(const char *base_url, moode_listener_t listener);
void moode_tick(void);   /* retries / scheduling, from an lv_timer */

const char *moode_base_url(void);
bool moode_online(void);
const char *moode_last_error(void);

/* Every station by name (moode's article-less order, hidden left out),
 * and the favourites (type 'f') by name. */
int moode_station_count(void);
const station_t *moode_station(int i);
int moode_favorite_count(void);
const station_t *moode_favorite(int i);
const station_t *moode_station_by_url(const char *url);

const moode_status_t *moode_status(void);
/* The station playing now (by stream URL, then by name), or NULL. */
const station_t *moode_current_station(void);

/* Newest first, one per stream. */
int moode_recent_count(void);
const recent_t *moode_recent(int i);

void moode_play_station(const station_t *s);
void moode_play_recent(const recent_t *r);
void moode_toggle_play(void);
void moode_set_volume(int vol);

/* Full logo URL (malloc'd): small = the 80 px thumb, else 250 px. */
char *moode_logo_url(const station_t *s, bool small);

#endif
