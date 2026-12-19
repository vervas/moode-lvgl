/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* moode.c — see moode.h */
#include "moode.h"
#include "http.h"

#include <cJSON.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define MAX_RECENT 64

static char *g_base;               /* ends with '/' */
static moode_listener_t g_listener;

static station_t *g_stations;      /* every non-hidden station, by name */
static int g_nstations;
static const station_t **g_favs;   /* favourites, by name */
static int g_nfavs;

static moode_status_t g_status;
static recent_t g_recent[MAX_RECENT];
static int g_nrecent;

static bool g_online;
static char g_error[160];

/* Scheduling (monotonic ms; 0 = not scheduled) */
static http_req_t *g_poll_req, *g_stations_req, *g_queue_req;
static long long g_poll_at, g_stations_at;
static long long g_poll_started;
static bool g_poll_now;      /* next poll: answer at once, don't idle */
static int g_fast_polls;
static int g_queue_version = -1;
static bool g_queue_dirty;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void emit(unsigned ev)
{
    if (g_listener && ev) g_listener(ev);
}

static void set_online(bool on, const char *err)
{
    bool changed = on != g_online;
    g_online = on;
    if (!on && err) snprintf(g_error, sizeof g_error, "%s", err);
    if (on) g_error[0] = '\0';
    if (changed) emit(MOODE_EV_CONN);
}

static char *url_for(const char *path)
{
    size_t n = strlen(g_base) + strlen(path) + 1;
    char *u = malloc(n);
    snprintf(u, n, "%s%s", g_base, path);
    return u;
}

static const char *jstr(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

/* moode 10 sends song text (engine-mpd.php metadata, the queue's Name/Title)
 * through PHP's htmlspecialchars(ENT_QUOTES): undo it. In place. */
static void html_unescape(char *s)
{
    static const struct { const char *ent; char c; } E[] = {
        { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' },
        { "&#039;", '\'' }, { "&#39;", '\'' }, { "&apos;", '\'' },
    };
    char *w = s;
    for (const char *r = s; *r; ) {
        size_t i = 0, n = 0;
        if (*r == '&')
            for (; i < sizeof E / sizeof E[0]; i++)
                if (!strncmp(r, E[i].ent, n = strlen(E[i].ent))) break;
        if (*r == '&' && i < sizeof E / sizeof E[0]) { *w++ = E[i].c; r += n; }
        else *w++ = *r++;
    }
    *w = '\0';
}

/* jstr() into buf, HTML entities decoded */
static void jtext(char *buf, size_t size, const cJSON *o, const char *key)
{
    snprintf(buf, size, "%s", jstr(o, key));
    html_unescape(buf);
}

static int jint(const cJSON *o, const char *key, int dflt)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsNumber(v)) return v->valueint;
    if (cJSON_IsString(v) && v->valuestring && *v->valuestring)
        return atoi(v->valuestring);
    return dflt;
}

/* ---------------------------------------------------------------- stations */

/* moode's removeArticles(): sort "The Jazz Station" under J */
static const char *sort_key(const char *s)
{
    if (!strncasecmp(s, "the ", 4)) return s + 4;
    if (!strncasecmp(s, "a ", 2)) return s + 2;
    if (!strncasecmp(s, "an ", 3)) return s + 3;
    return s;
}

static int by_name(const void *a, const void *b)
{
    const station_t *x = a, *y = b;
    return strcasecmp(sort_key(x->name), sort_key(y->name));
}

static int by_name_ptr(const void *a, const void *b)
{
    return by_name(*(const station_t *const *)a, *(const station_t *const *)b);
}

static void free_stations(void)
{
    for (int i = 0; i < g_nstations; i++) {
        station_t *s = &g_stations[i];
        free(s->name); free(s->url); free(s->genre); free(s->country);
        free(s->format); free(s->logo);
    }
    free(g_stations);
    free(g_favs);
    g_stations = NULL;
    g_favs = NULL;
    g_nstations = g_nfavs = 0;
}

static void remap_recent(void);

static void on_stations(int status, const char *body, size_t len, void *ud)
{
    g_stations_req = NULL;
    cJSON *arr = (status == 200 && body) ? cJSON_ParseWithLength(body, len) : NULL;
    if (!cJSON_IsArray(arr)) {
        fprintf(stderr, "moode: get_stations failed (HTTP %d)\n", status);
        cJSON_Delete(arr);
        set_online(false, status < 0 ? "Can't reach moOde" : "Station list unavailable");
        g_stations_at = now_ms() + 5000;
        return;
    }
    free_stations();
    int n = cJSON_GetArraySize(arr);
    g_stations = calloc(n ? n : 1, sizeof *g_stations);
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        const char *type = jstr(it, "type");
        if (type[0] == 'h') continue;
        station_t *s = &g_stations[g_nstations++];
        s->id = jint(it, "id", 0);
        s->name = strdup(jstr(it, "name"));
        s->url = strdup(jstr(it, "station"));
        s->genre = strdup(jstr(it, "genre"));
        s->country = strdup(jstr(it, "country"));
        s->format = strdup(jstr(it, "format"));
        s->logo = strdup(jstr(it, "logo"));
        s->bitrate = jint(it, "bitrate", 0);
        s->favorite = type[0] == 'f';
    }
    cJSON_Delete(arr);
    qsort(g_stations, g_nstations, sizeof *g_stations, by_name);
    g_favs = calloc(g_nstations ? g_nstations : 1, sizeof *g_favs);
    for (int i = 0; i < g_nstations; i++)
        if (g_stations[i].favorite) g_favs[g_nfavs++] = &g_stations[i];
    qsort(g_favs, g_nfavs, sizeof *g_favs, by_name_ptr);
    fprintf(stderr, "moode: %d stations, %d favourites\n", g_nstations, g_nfavs);
    remap_recent();
    set_online(true, NULL);
    emit(MOODE_EV_STATIONS | MOODE_EV_RECENT | MOODE_EV_STATUS);
}

static void load_stations(void)
{
    if (g_stations_req) return;
    char *u = url_for("command/radio.php?cmd=get_stations");
    g_stations_req = http_get(u, 20, on_stations, NULL);
    free(u);
}

int moode_station_count(void) { return g_nstations; }
const station_t *moode_station(int i) { return i >= 0 && i < g_nstations ? &g_stations[i] : NULL; }
int moode_favorite_count(void) { return g_nfavs; }
const station_t *moode_favorite(int i) { return i >= 0 && i < g_nfavs ? g_favs[i] : NULL; }

/* MPD sometimes reports http where the .pls says https (and back) */
static const char *strip_scheme(const char *u)
{
    const char *p = strstr(u, "://");
    return p ? p + 3 : u;
}

const station_t *moode_station_by_url(const char *url)
{
    if (!url || !*url) return NULL;
    for (int i = 0; i < g_nstations; i++)
        if (!strcmp(g_stations[i].url, url)) return &g_stations[i];
    const char *bare = strip_scheme(url);
    for (int i = 0; i < g_nstations; i++)
        if (!strcmp(strip_scheme(g_stations[i].url), bare)) return &g_stations[i];
    return NULL;
}

static const station_t *station_by_name(const char *name)
{
    if (!name || !*name) return NULL;
    for (int i = 0; i < g_nstations; i++)
        if (!strcmp(g_stations[i].name, name)) return &g_stations[i];
    return NULL;
}

const station_t *moode_current_station(void)
{
    if (!g_status.valid) return NULL;
    const station_t *s = moode_station_by_url(g_status.file);
    return s ? s : station_by_name(g_status.album);
}

char *moode_logo_url(const station_t *s, bool small)
{
    if (!s) return NULL;
    if (s->logo && strncmp(s->logo, "http", 4) == 0) return strdup(s->logo);
    char *name = http_escape(s->name);
    if (!name) return NULL;
    size_t n = strlen(g_base) + strlen(name) + 64;
    char *u = malloc(n);
    snprintf(u, n, "%simagesw/radio-logos/thumbs/%s%s.jpg", g_base, name, small ? "_sm" : "");
    free(name);
    return u;
}

/* ------------------------------------------------------------ queue/recent */

static void remap_recent(void)
{
    for (int i = 0; i < g_nrecent; i++) {
        recent_t *r = &g_recent[i];
        r->station = moode_station_by_url(r->file);
        if (r->station) snprintf(r->name, sizeof r->name, "%s", r->station->name);
    }
}

static void on_queue(int status, const char *body, size_t len, void *ud)
{
    g_queue_req = NULL;
    cJSON *arr = (status == 200 && body) ? cJSON_ParseWithLength(body, len) : NULL;
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(arr);
        g_queue_dirty = true;    /* try again on the next tick */
        return;
    }
    g_nrecent = 0;
    for (int i = cJSON_GetArraySize(arr) - 1; i >= 0 && g_nrecent < MAX_RECENT; i--) {
        const cJSON *it = cJSON_GetArrayItem(arr, i);
        const char *file = jstr(it, "file");
        if (strncmp(file, "http", 4) != 0) continue;     /* radio only */
        bool dup = false;
        for (int j = 0; j < g_nrecent && !dup; j++)
            dup = !strcmp(strip_scheme(g_recent[j].file), strip_scheme(file));
        if (dup) continue;
        recent_t *r = &g_recent[g_nrecent++];
        memset(r, 0, sizeof *r);
        snprintf(r->file, sizeof r->file, "%s", file);
        r->pos = jint(it, "Pos", -1);
        jtext(r->name, sizeof r->name, it, "Name");
        if (!r->name[0]) jtext(r->name, sizeof r->name, it, "Title");
        if (!r->name[0]) snprintf(r->name, sizeof r->name, "%s", strip_scheme(file));
    }
    cJSON_Delete(arr);
    remap_recent();
    emit(MOODE_EV_RECENT);
}

static void load_queue(void)
{
    if (g_queue_req) { g_queue_dirty = true; return; }
    g_queue_dirty = false;
    char *u = url_for("command/queue.php?cmd=get_playqueue");
    g_queue_req = http_get(u, 20, on_queue, NULL);
    free(u);
}

int moode_recent_count(void) { return g_nrecent; }
const recent_t *moode_recent(int i) { return i >= 0 && i < g_nrecent ? &g_recent[i] : NULL; }

/* ------------------------------------------------------------- status poll */

static void start_poll(void);
/* No client timeout on the poll: moode's engine-mpd.php blocks in MPD idle
 * and doesn't notice a client that gives up, so every abandoned poll kept a
 * php-fpm worker stuck until MPD next changed. With a 10-minute re-arm and an
 * idle player that used up all 64 workers and took the web UI down. A dead
 * connection is caught by TCP keepalive instead (see http.c). */
#define POLL_TIMEOUT_S 0

static void on_poll(int status, const char *body, size_t len, void *ud)
{
    g_poll_req = NULL;
    cJSON *o = (status == 200 && body && len) ? cJSON_ParseWithLength(body, len) : NULL;
    /* moode 10: {"error":{"code":"1002"}} when its MPD socket times out
     * (empd_socket_timeout, 7 days by default): nothing wrong, idle again. */
    const cJSON *err = cJSON_IsObject(o) ? cJSON_GetObjectItem(o, "error") : NULL;
    if (err && !strcmp(jstr(err, "code"), "1002")) {
        cJSON_Delete(o);
        set_online(true, NULL);    /* php and MPD answered */
        g_poll_at = now_ms();
        return;
    }
    if (!cJSON_IsObject(o) || err) {
        /* Empty body: moode's worker isn't ready yet. */
        fprintf(stderr, "moode: status poll failed (HTTP %d)\n", status);
        cJSON_Delete(o);
        set_online(false, status < 0 ? "Can't reach moOde" : "moOde is starting");
        /* Retry without idling, or we'd stay "offline" until MPD changes */
        g_poll_now = true;
        g_poll_at = now_ms() + 2000;
        return;
    }
    moode_status_t *st = &g_status;
    st->valid = true;
    snprintf(st->state, sizeof st->state, "%s", jstr(o, "state"));
    snprintf(st->file, sizeof st->file, "%s", jstr(o, "file"));
    jtext(st->title, sizeof st->title, o, "title");
    jtext(st->album, sizeof st->album, o, "album");
    snprintf(st->coverurl, sizeof st->coverurl, "%s", jstr(o, "coverurl"));
    snprintf(st->encoded, sizeof st->encoded, "%s", jstr(o, "encoded"));
    snprintf(st->bitrate, sizeof st->bitrate, "%s", jstr(o, "bitrate"));
    st->volume = jint(o, "volume", -1);
    st->playlist = jint(o, "playlist", -1);
    st->song = jint(o, "song", -1);
    cJSON_Delete(o);

    bool was_offline = !g_online;
    set_online(true, NULL);
    if (was_offline && !g_nstations) load_stations();
    if (st->playlist != g_queue_version) {
        g_queue_version = st->playlist;
        load_queue();
    }
    emit(MOODE_EV_STATUS);

    /* The next poll blocks in MPD idle until something changes. If it keeps
     * coming straight back (state churn), slow down instead of spinning. */
    long long took = now_ms() - g_poll_started;
    g_fast_polls = took < 250 ? g_fast_polls + 1 : 0;
    g_poll_at = now_ms() + (g_fast_polls > 3 ? 1000 : 0);
}

static void start_poll(void)
{
    /* moode answers at once when the state differs from ours, else idles */
    char *state = http_escape(g_status.valid && !g_poll_now ? g_status.state : "");
    g_poll_now = false;
    size_t n = strlen(state) + 64;
    char *path = malloc(n);
    snprintf(path, n, "engine-mpd.php?state=%s", state);
    char *u = url_for(path);
    g_poll_started = now_ms();
    g_poll_req = http_get(u, POLL_TIMEOUT_S, on_poll, NULL);
    free(u); free(path); free(state);
}

/* ---------------------------------------------------------------- commands */

static void on_command(int status, const char *body, size_t len, void *ud)
{
    if (status != 200) {
        fprintf(stderr, "moode: %s failed (HTTP %d)\n", (const char *)ud, status);
        if (status < 0) set_online(false, "Can't reach moOde");
    }
}

static void index_cmd(const char *cmd, http_cb_t cb)
{
    char *e = http_escape(cmd);
    size_t n = strlen(e) + 32;
    char *path = malloc(n);
    snprintf(path, n, "command/index.php?cmd=%s", e);
    char *u = url_for(path);
    http_get(u, 15, cb ? cb : on_command, (void *)"index.php");
    free(u); free(path); free(e);
}

void moode_play_station(const station_t *s)
{
    if (!s) return;
    char pls[512];
    snprintf(pls, sizeof pls, "RADIO/%s.pls", s->name);
    char *e = http_escape(pls);
    size_t n = strlen(e) + 8;
    char *form = malloc(n);
    snprintf(form, n, "path=%s", e);
    char *u = url_for("command/queue.php?cmd=play_item");
    http_post_form(u, form, NULL, 20, on_command, (void *)"play_item");
    free(u); free(form); free(e);
}

void moode_play_recent(const recent_t *r)
{
    if (!r) return;
    if (r->station) { moode_play_station(r->station); return; }
    if (r->pos < 0) return;
    char cmd[32];
    snprintf(cmd, sizeof cmd, "play %d", r->pos);
    index_cmd(cmd, NULL);
}

void moode_toggle_play(void)
{
    index_cmd("toggle_play_pause", NULL);
}

static void on_volume(int status, const char *body, size_t len, void *ud)
{
    cJSON *o = (status == 200 && body) ? cJSON_ParseWithLength(body, len) : NULL;
    if (cJSON_IsObject(o) && cJSON_GetObjectItem(o, "volume")) {
        g_status.volume = jint(o, "volume", g_status.volume);
        g_status.muted = !strcmp(jstr(o, "muted"), "yes");
        emit(MOODE_EV_STATUS);
    } else {
        on_command(status, body, len, (void *)"set_volume");
    }
    cJSON_Delete(o);
}

void moode_set_volume(int vol)
{
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    char cmd[32];
    snprintf(cmd, sizeof cmd, "set_volume %d", vol);
    g_status.volume = vol;   /* optimistic; the reply corrects it */
    index_cmd(cmd, on_volume);
}

/* --------------------------------------------------------------- renderers */

/* moode's names: <prefix>active in cfg_system and in the front-end commands
 * (<prefix>active1 / 0), the disconnect job, and the metadata command. */
static const struct {
    const char *prefix;
    renderer_kind_t kind;
    const char *name;
    const char *job;       /* NULL: can't be stopped from here (input) */
    const char *action;
    const char *meta;      /* renderer.php command, or NULL */
} RENDERERS[] = {
    { "apl",  R_AIRPLAY,     "AirPlay",            "airplaysvc",   "Disconnect", "get_aplmeta" },
    { "sol",  R_SOLOIST,     "Spotify",            "soloistsvc",   "Disconnect", "get_solmeta" },
    { "spot", R_SPOTIFY,     "Spotify Connect",    "spotifysvc",   "Disconnect", "get_spotmeta" },
    { "qbz",  R_QOBUZ,       "Qobuz Connect",      "qobuzsvc",     "Disconnect", "get_qbzmeta" },
    { "bt",   R_BLUETOOTH,   "Bluetooth",          "bt_disconnect","Disconnect", "get_btmeta" },
    { "sl",   R_SQUEEZELITE, "Squeezelite",        "slsvc",        "Turn off",   NULL },
    { "pa",   R_PLEXAMP,     "Plexamp",            "pasvc",        "Turn off",   NULL },
    { "rb",   R_ROON,        "RoonBridge",         "rbrestart",    "Disconnect", NULL },
    { "rx",   R_MULTIROOM,   "Multiroom receiver", "multiroom_rx", "Turn off",   NULL },
    { "inp",  R_INPUT,       "Input",              NULL,           NULL,         NULL },
};
#define NRENDERERS (int)(sizeof RENDERERS / sizeof RENDERERS[0])

static bool g_ractive[NRENDERERS];
static renderer_t g_renderer;
static int g_rcur = -1;                 /* RENDERERS index shown, -1 none */
static http_req_t *g_cmd_req, *g_cfg_req, *g_meta_req;
static long long g_cmd_at, g_cfg_at, g_disconnect_at;
static char g_input_name[64] = "Input";
/* moode's PHP session id (cfg_system "sessionid"). renderer.php queues the
 * disconnect job in the caller's session, and moode's worker only reads this
 * one: without the cookie PHP makes a fresh session, the job lands there and
 * nothing happens, though moode answers "job submitted". */
static char g_sessionid[64];

static void load_meta(void);

/* The first active renderer (moode only lets one have the output). */
static void pick_renderer(void)
{
    int cur = -1;
    for (int i = 0; i < NRENDERERS && cur < 0; i++)
        if (g_ractive[i]) cur = i;
    if (cur == g_rcur) return;
    g_rcur = cur;
    memset(&g_renderer, 0, sizeof g_renderer);
    if (cur >= 0) {
        g_renderer.kind = RENDERERS[cur].kind;
        g_renderer.name = RENDERERS[cur].kind == R_INPUT ? g_input_name : RENDERERS[cur].name;
        g_renderer.action = RENDERERS[cur].job ? RENDERERS[cur].action : NULL;
        fprintf(stderr, "moode: %s active\n", g_renderer.name);
        load_meta();
    } else {
        fprintf(stderr, "moode: no renderer active\n");
    }
    g_disconnect_at = 0;
    emit(MOODE_EV_RENDERER);
}

static void set_active(const char *prefix, bool on)
{
    for (int i = 0; i < NRENDERERS; i++)
        if (!strcmp(RENDERERS[i].prefix, prefix)) g_ractive[i] = on;
}

static void set_cover(renderer_t *r, const char *c)
{
    r->cover[0] = '\0';
    if (!c || !*c) return;
    if (!strncmp(c, "http", 4)) snprintf(r->cover, sizeof r->cover, "%s", c);
    else snprintf(r->cover, sizeof r->cover, "%s%s", g_base, *c == '/' ? c + 1 : c);
}

/* moode 10: {"fecmd":"update_solmeta","title":…,"artist":…,"album":…,
 * "duration":…,"cover_url":…,"sformat":…,"oformat":…,"playstate":…},
 * the same keys for every renderer. Empty body: no track (yet). */
static void meta_from_json(const cJSON *o)
{
    renderer_t *r = &g_renderer;
    snprintf(r->title, sizeof r->title, "%s", jstr(o, "title"));
    snprintf(r->artist, sizeof r->artist, "%s", jstr(o, "artist"));
    snprintf(r->album, sizeof r->album, "%s", jstr(o, "album"));
    /* sformat: what the source sends ("FLAC 24/44.1 kHz"), else what's played */
    const char *fmt = jstr(o, "sformat");
    snprintf(r->format, sizeof r->format, "%s", *fmt ? fmt : jstr(o, "oformat"));
    set_cover(r, jstr(o, "cover_url"));
    emit(MOODE_EV_RENDERER);
}

/* JSON metadata (moode 10), or moode 9's "title~~~artist~~~album~~~duration~~~cover(s)~~~format" */
static void on_meta(int status, const char *body, size_t len, void *ud)
{
    g_meta_req = NULL;
    if (status != 200 || !body || g_rcur < 0) return;
    size_t k = 0;
    while (k < len && isspace((unsigned char)body[k])) k++;
    if (k == len) {
        /* moode 10 empties the file between tracks (Bluetooth: then pushes
         * btactive1 again): the track is gone, the renderer stays. */
        renderer_t *r = &g_renderer;
        r->title[0] = r->artist[0] = r->album[0] = r->format[0] = r->cover[0] = '\0';
        emit(MOODE_EV_RENDERER);
        return;
    }
    cJSON *j = cJSON_ParseWithLength(body, len);
    if (cJSON_IsObject(j)) { meta_from_json(j); cJSON_Delete(j); return; }
    const char *txt = cJSON_IsString(j) ? j->valuestring : NULL;
    if (!txt) { cJSON_Delete(j); return; }
    char *copy = strdup(txt);
    char *f[7] = { 0 };
    int n = 0;
    for (char *p = copy; p && n < 7; n++) {
        f[n] = p;
        char *sep = strstr(p, "~~~");
        if (sep) { *sep = '\0'; p = sep + 3; } else p = NULL;
    }
    renderer_t *r = &g_renderer;
    snprintf(r->title, sizeof r->title, "%s", f[0] ? f[0] : "");
    snprintf(r->artist, sizeof r->artist, "%s", f[1] ? f[1] : "");
    snprintf(r->album, sizeof r->album, "%s", f[2] ? f[2] : "");
    snprintf(r->format, sizeof r->format, "%s", f[5] ? f[5] : "");
    char *nl = strchr(r->format, '\n');
    if (nl) *nl = '\0';
    /* Covers: Spotify lists 640/300/64 px URLs one per line; take the 300
     * one (closest to the 250 shown). AirPlay's is a path under moode. */
    r->cover[0] = '\0';
    if (f[4] && *f[4]) {
        char *pick = f[4], *line = f[4];
        while (line && *line) {
            char *end = strchr(line, '\n');
            if (end) *end = '\0';
            if (strstr(line, "1e02")) pick = line;
            line = end ? end + 1 : NULL;
        }
        set_cover(r, pick);
    }
    free(copy);
    cJSON_Delete(j);
    emit(MOODE_EV_RENDERER);
}

static void load_meta(void)
{
    if (g_rcur < 0 || !RENDERERS[g_rcur].meta) return;
    if (g_meta_req) http_cancel(g_meta_req);
    char path[96];
    snprintf(path, sizeof path, "command/renderer.php?cmd=%s", RENDERERS[g_rcur].meta);
    char *u = url_for(path);
    g_meta_req = http_get(u, 15, on_meta, NULL);
    free(u);
}

static void on_cfg(int status, const char *body, size_t len, void *ud)
{
    g_cfg_req = NULL;
    g_cfg_at = now_ms() + 60000;   /* safety net beside engine-cmd */
    cJSON *o = (status == 200 && body) ? cJSON_ParseWithLength(body, len) : NULL;
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return; }
    for (int i = 0; i < NRENDERERS; i++) {
        char key[32];
        snprintf(key, sizeof key, "%sactive", RENDERERS[i].prefix);
        g_ractive[i] = !strcmp(jstr(o, key), "1");
    }
    /* MOODE_FAKE_RENDERER=sol|apl|bt|…: show that renderer as active (with
     * moode's real last metadata) for testing; Disconnect then only logs. */
    const char *fake = getenv("MOODE_FAKE_RENDERER");
    if (fake && *fake) set_active(fake, true);
    /* The input source's name (e.g. "Analog"), for R_INPUT */
    snprintf(g_input_name, sizeof g_input_name, "%s input", jstr(o, "audioin"));
    snprintf(g_sessionid, sizeof g_sessionid, "%s", jstr(o, "sessionid"));
    cJSON_Delete(o);
    pick_renderer();
}

static void load_cfg(void)
{
    if (g_cfg_req) return;
    char *u = url_for("command/cfg-table.php?cmd=get_cfg_system");
    g_cfg_req = http_get(u, 20, on_cfg, NULL);
    free(u);
}

/* engine-cmd.php: moode's push channel. Each request opens a listening
 * socket on the Pi (registered in /tmp/moode_portfile) and answers with
 * the next front-end command, as a JSON string. */
static void on_cmd(int status, const char *body, size_t len, void *ud)
{
    g_cmd_req = NULL;
    cJSON *j = (status == 200 && body) ? cJSON_ParseWithLength(body, len) : NULL;
    if (!cJSON_IsString(j)) {
        cJSON_Delete(j);
        g_cmd_at = now_ms() + 3000;
        load_cfg();    /* we may have missed something meanwhile */
        return;
    }
    const char *cmd = j->valuestring;
    size_t n = strcspn(cmd, ",");
    cJSON *obj = cmd[0] == '{' ? cJSON_Parse(cmd) : NULL;
    if (obj) {
        /* moode 10: '{"fecmd":"update_solmeta", …}', the metadata itself.
         * Taken only from the renderer shown (a late one from another is old). */
        const char *fe = jstr(obj, "fecmd");
        if (g_rcur >= 0 && RENDERERS[g_rcur].meta && !strncmp(fe, "update_", 7) &&
            !strcmp(fe + 7, RENDERERS[g_rcur].meta + 4))
            meta_from_json(obj);
        cJSON_Delete(obj);
    } else if (n > 7 && !strncmp(cmd + n - 7, "active", 6) && (cmd[n - 1] == '0' || cmd[n - 1] == '1')) {
        char prefix[16];
        snprintf(prefix, sizeof prefix, "%.*s", (int)(n - 7), cmd);
        if (strcmp(prefix, "scn") != 0) {      /* scnactive = screen saver */
            int was = g_rcur;
            set_active(prefix, cmd[n - 1] == '1');
            pick_renderer();
            /* Again for the renderer shown: its track changed (Bluetooth
             * sends btactive1 when one ends) */
            if (g_rcur >= 0 && g_rcur == was && !strcmp(RENDERERS[g_rcur].prefix, prefix))
                load_meta();
            if (!strcmp(prefix, "inp")) load_cfg();   /* for the input's name */
        }
    } else if (!strncmp(cmd, "update_", 7) && n > 11 && !strncmp(cmd + n - 4, "meta", 4)) {
        load_meta();
    }
    cJSON_Delete(j);
    g_cmd_at = now_ms();
}

static void start_cmd_poll(void)
{
    char *u = url_for("engine-cmd.php");
    /* Waits for the next command, however long; re-armed hourly. */
    g_cmd_req = http_get(u, 3600, on_cmd, NULL);
    free(u);
}

const renderer_t *moode_renderer(void) { return &g_renderer; }

static void on_disconnect(int status, const char *body, size_t len, void *ud)
{
    if (status == 200 && body && len && strstr(body, "job submitted")) return;
    /* "worker busy" (or worse): moode didn't take the job. Stop pretending. */
    fprintf(stderr, "moode: disconnect_renderer not taken (HTTP %d): %.*s\n",
            status, (int)(len > 80 ? 80 : len), body ? body : "");
    if (status < 0) set_online(false, "Can't reach moOde");
    g_disconnect_at = now_ms();
}

void moode_disconnect_renderer(void)
{
    if (g_rcur < 0 || !RENDERERS[g_rcur].job) return;
    char form[64];
    snprintf(form, sizeof form, "job=%s", RENDERERS[g_rcur].job);
    const char *fake = getenv("MOODE_FAKE_RENDERER");
    if (fake && *fake) {
        fprintf(stderr, "moode: (fake) would POST renderer.php?cmd=disconnect_renderer %s\n", form);
    } else {
        char *u = url_for("command/renderer.php?cmd=disconnect_renderer");
        char cookie[96];
        snprintf(cookie, sizeof cookie, "PHPSESSID=%s", g_sessionid);
        if (!g_sessionid[0]) fprintf(stderr, "moode: no session id yet, disconnect will be ignored\n");
        http_post_form(u, form, g_sessionid[0] ? cookie : NULL, 20, on_disconnect, NULL);
        free(u);
    }
    g_renderer.disconnecting = true;
    g_disconnect_at = now_ms() + 15000;   /* then believe moode again */
    g_cfg_at = now_ms() + 3000;           /* and double-check soon */
    emit(MOODE_EV_RENDERER);
}

/* ----------------------------------------------------------------- general */

void moode_init(const char *base_url, moode_listener_t listener)
{
    size_t n = strlen(base_url);
    g_base = malloc(n + 2);
    snprintf(g_base, n + 2, "%s%s", base_url, (n && base_url[n - 1] == '/') ? "" : "/");
    g_listener = listener;
    g_status.volume = -1;
    g_status.song = -1;
    snprintf(g_error, sizeof g_error, "Connecting…");
    load_stations();
    load_cfg();
    g_poll_at = 1;
    g_cmd_at = 1;
}

void moode_tick(void)
{
    long long t = now_ms();
    if (!g_poll_req && g_poll_at && t >= g_poll_at) {
        g_poll_at = 0;
        start_poll();
    }
    if (!g_stations_req && g_stations_at && t >= g_stations_at) {
        g_stations_at = 0;
        load_stations();
    }
    if (g_queue_dirty && !g_queue_req) load_queue();
    if (!g_cmd_req && g_cmd_at && t >= g_cmd_at) {
        g_cmd_at = 0;
        start_cmd_poll();
    }
    if (!g_cfg_req && g_cfg_at && t >= g_cfg_at) {
        g_cfg_at = 0;
        load_cfg();
    }
    if (g_disconnect_at && t >= g_disconnect_at) {
        g_disconnect_at = 0;
        g_renderer.disconnecting = false;
        emit(MOODE_EV_RENDERER);
    }
}

const char *moode_base_url(void) { return g_base; }
bool moode_online(void) { return g_online; }
const char *moode_last_error(void) { return g_error; }
const moode_status_t *moode_status(void) { return &g_status; }
