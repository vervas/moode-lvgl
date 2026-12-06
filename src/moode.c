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
        const char *name = jstr(it, "Name");
        if (!*name) name = jstr(it, "Title");
        snprintf(r->name, sizeof r->name, "%s", *name ? name : strip_scheme(file));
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

static void on_poll(int status, const char *body, size_t len, void *ud)
{
    g_poll_req = NULL;
    cJSON *o = (status == 200 && body && len) ? cJSON_ParseWithLength(body, len) : NULL;
    if (!cJSON_IsObject(o) || cJSON_GetObjectItem(o, "error")) {
        /* Empty body: moode's worker isn't ready yet. */
        fprintf(stderr, "moode: status poll failed (HTTP %d)\n", status);
        cJSON_Delete(o);
        set_online(false, status < 0 ? "Can't reach moOde" : "moOde is starting");
        g_poll_at = now_ms() + 2000;
        return;
    }
    moode_status_t *st = &g_status;
    st->valid = true;
    snprintf(st->state, sizeof st->state, "%s", jstr(o, "state"));
    snprintf(st->file, sizeof st->file, "%s", jstr(o, "file"));
    snprintf(st->title, sizeof st->title, "%s", jstr(o, "title"));
    snprintf(st->album, sizeof st->album, "%s", jstr(o, "album"));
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
    char *state = http_escape(g_status.valid ? g_status.state : "");
    size_t n = strlen(state) + 64;
    char *path = malloc(n);
    snprintf(path, n, "engine-mpd.php?state=%s", state);
    char *u = url_for(path);
    g_poll_started = now_ms();
    /* MPD idle can last for hours; re-arm every 10 minutes regardless. */
    g_poll_req = http_get(u, 600, on_poll, NULL);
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
    http_post_form(u, form, 20, on_command, (void *)"play_item");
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
    g_poll_at = 1;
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
}

const char *moode_base_url(void) { return g_base; }
bool moode_online(void) { return g_online; }
const char *moode_last_error(void) { return g_error; }
const moode_status_t *moode_status(void) { return &g_status; }
