/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* logos.c — see logos.h */
#include "logos.h"
#include "http.h"
#include "imgconv.h"

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define SLOTS        2048     /* open addressing, power of two */
#define MAX_INFLIGHT 3
#define RETRY_MS     30000    /* after a transport error */

enum { L_UNKNOWN, L_QUEUED, L_LOADING, L_CONVERT, L_READY, L_FAILED };

typedef struct {
    char *url;
    int size;
    char *path;       /* "A:" + the .bin's path */
    char *raw;        /* the download, until converted */
    int state;
    long long queued_at, retry_at;
} logo_t;

static logo_t g_tab[SLOTS];
static int g_used;
static char g_dir[512];
static logos_ready_cb_t g_ready;
static int g_inflight;
static bool g_dirty;     /* something landed since the last tick */

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint64_t fnv1a(const char *s)
{
    uint64_t h = 1469598103934665603ULL;
    for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211ULL; }
    return h;
}

static int mkdir_p(const char *dir)
{
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", dir);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
        *p = '/';
    }
    return (mkdir(tmp, 0755) != 0 && errno != EEXIST) ? -1 : 0;
}

/* Renderer covers change with every track, so the cache would only grow:
 * drop anything older than PRUNE_DAYS (station logos then come back on
 * their next showing), and leftovers of interrupted downloads. */
#define PRUNE_DAYS 30
static void prune(void)
{
    DIR *d = opendir(g_dir);
    if (!d) return;
    time_t cutoff = time(NULL) - PRUNE_DAYS * 86400;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t len = strlen(e->d_name);
        bool ours = len > 4 && (!strcmp(e->d_name + len - 4, ".bin") || !strcmp(e->d_name + len - 4, ".src") ||
                                !strcmp(e->d_name + len - 5, ".part"));
        if (!ours) continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", g_dir, e->d_name);
        struct stat sb;
        if (stat(path, &sb) != 0) continue;
        bool stale = strcmp(e->d_name + len - 4, ".bin") != 0 || sb.st_mtime < cutoff;
        if (stale && remove(path) == 0) n++;
    }
    closedir(d);
    if (n) fprintf(stderr, "logos: pruned %d old files\n", n);
}

void logos_init(const char *cache_dir, logos_ready_cb_t ready)
{
    snprintf(g_dir, sizeof g_dir, "%s", cache_dir);
    if (mkdir_p(g_dir) != 0) fprintf(stderr, "logos: can't create %s\n", g_dir);
    g_ready = ready;
    prune();
}

static logo_t *lookup(const char *url, int size)
{
    uint64_t h = fnv1a(url) ^ ((uint64_t)size * 0x9E3779B97F4A7C15ULL);
    for (unsigned i = 0; i < SLOTS; i++) {
        logo_t *l = &g_tab[(h + i) & (SLOTS - 1)];
        if (!l->url) {
            if (g_used >= SLOTS * 3 / 4) return NULL;   /* full: no cache */
            l->url = strdup(url);
            l->size = size;
            char path[700];
            snprintf(path, sizeof path, "A:%s/%016llx-%d.bin", g_dir, (unsigned long long)h, size);
            l->path = strdup(path);
            snprintf(path, sizeof path, "%s/%016llx-%d.src", g_dir, (unsigned long long)h, size);
            l->raw = strdup(path);
            g_used++;
            struct stat sb;
            l->state = (stat(l->path + 2, &sb) == 0 && sb.st_size > 0) ? L_READY : L_UNKNOWN;
            return l;
        }
        if (l->size == size && !strcmp(l->url, url)) return l;
    }
    return NULL;
}

const char *logos_get(const char *url, int size)
{
    if (!url) return NULL;
    logo_t *l = lookup(url, size);
    if (!l) return NULL;
    long long t = now_ms();
    switch (l->state) {
    case L_READY:
        return l->path;
    case L_UNKNOWN:
        l->state = L_QUEUED;
        /* fall through */
    case L_QUEUED:
        l->queued_at = t;        /* re-asked: move to the front */
        break;
    case L_FAILED:
        if (l->retry_at && t >= l->retry_at) {
            l->state = L_QUEUED;
            l->queued_at = t;
        }
        break;
    }
    return NULL;
}

static void on_done(int status, const char *body, size_t len, void *ud)
{
    logo_t *l = ud;
    g_inflight--;
    if (status == 200) {
        l->state = L_CONVERT;
    } else {
        l->state = L_FAILED;
        /* 404 etc: the station has no logo, keep the placeholder.
         * No answer at all: try again later. */
        l->retry_at = status < 0 ? now_ms() + RETRY_MS : 0;
        if (status != 404) fprintf(stderr, "logos: %s -> %d\n", l->url, status);
    }
}

void logos_tick(void)
{
    while (g_inflight < MAX_INFLIGHT) {
        logo_t *best = NULL;
        for (int i = 0; i < SLOTS; i++) {
            logo_t *l = &g_tab[i];
            if (l->url && l->state == L_QUEUED && (!best || l->queued_at > best->queued_at))
                best = l;
        }
        if (!best) break;
        best->state = L_LOADING;
        if (!http_download(best->url, best->raw, 20, on_done, best)) {
            best->state = L_FAILED;
            best->retry_at = now_ms() + RETRY_MS;
            continue;
        }
        g_inflight++;
    }
    /* One conversion per tick: a 600 px progressive JPEG takes a while on
     * a Pi 3, and this runs on the UI thread. */
    for (int i = 0; i < SLOTS; i++) {
        logo_t *l = &g_tab[i];
        if (!l->url || l->state != L_CONVERT) continue;
        if (imgconv_to_bin(l->raw, l->path + 2, l->size) == 0) {
            l->state = L_READY;
            g_dirty = true;
        } else {
            l->state = L_FAILED;   /* not an image we can read: keep the placeholder */
            l->retry_at = 0;
        }
        remove(l->raw);
        break;
    }
    if (g_dirty) {
        g_dirty = false;
        if (g_ready) g_ready();
    }
}
