/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* http.c — see http.h */
#include "http.h"

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct http_req {
    CURL *easy;
    http_cb_t cb;
    void *ud;
    char *buf;          /* response body (not for downloads) */
    size_t len, cap;
    FILE *fp;           /* downloads */
    char *path;         /* downloads: final path; fp writes path.part */
    char *form;         /* POST body, kept alive for the transfer */
    struct http_req *next;
};

static CURLM *g_multi;
static struct http_req *g_reqs;   /* in flight, for cancel/cleanup */

int http_init(void)
{
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return -1;
    g_multi = curl_multi_init();
    if (!g_multi) return -1;
    /* moode is one host; curl queues anything beyond this internally. */
    curl_multi_setopt(g_multi, CURLMOPT_MAX_HOST_CONNECTIONS, 6L);
    return 0;
}

static size_t on_body(char *ptr, size_t sz, size_t n, void *ud)
{
    struct http_req *r = ud;
    size_t add = sz * n;
    if (r->fp) return fwrite(ptr, 1, add, r->fp);
    if (r->len + add + 1 > r->cap) {
        size_t cap = r->cap ? r->cap : 4096;
        while (cap < r->len + add + 1) cap *= 2;
        char *nb = realloc(r->buf, cap);
        if (!nb) return 0;
        r->buf = nb;
        r->cap = cap;
    }
    memcpy(r->buf + r->len, ptr, add);
    r->len += add;
    r->buf[r->len] = '\0';
    return add;
}

static void unlink_req(struct http_req *r)
{
    for (struct http_req **p = &g_reqs; *p; p = &(*p)->next) {
        if (*p == r) { *p = r->next; return; }
    }
}

static void free_req(struct http_req *r)
{
    if (r->easy) {
        curl_multi_remove_handle(g_multi, r->easy);
        curl_easy_cleanup(r->easy);
    }
    if (r->fp) fclose(r->fp);
    if (r->path) {
        char part[1024];
        snprintf(part, sizeof part, "%s.part", r->path);
        remove(part);   /* no-op after a successful rename */
    }
    free(r->path);
    free(r->buf);
    free(r->form);
    free(r);
}

static struct http_req *start(const char *url, long timeout_s, http_cb_t cb, void *ud)
{
    struct http_req *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->easy = curl_easy_init();
    if (!r->easy) { free(r); return NULL; }
    r->cb = cb;
    r->ud = ud;
    curl_easy_setopt(r->easy, CURLOPT_URL, url);
    curl_easy_setopt(r->easy, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(r->easy, CURLOPT_WRITEDATA, r);
    curl_easy_setopt(r->easy, CURLOPT_PRIVATE, r);
    curl_easy_setopt(r->easy, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(r->easy, CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(r->easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(r->easy, CURLOPT_FOLLOWLOCATION, 1L);
    /* Probe after 30 s idle, then every 10 s: finds a dead peer under a
     * long-poll with no timeout in ~2 min (kernel default 9 probes). */
    curl_easy_setopt(r->easy, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(r->easy, CURLOPT_TCP_KEEPIDLE, 30L);
    curl_easy_setopt(r->easy, CURLOPT_TCP_KEEPINTVL, 10L);
    curl_easy_setopt(r->easy, CURLOPT_USERAGENT, "moode-lvgl/0.1");
    return r;
}

static http_req_t *submit(struct http_req *r)
{
    if (curl_multi_add_handle(g_multi, r->easy) != CURLM_OK) {
        free_req(r);
        return NULL;
    }
    r->next = g_reqs;
    g_reqs = r;
    return r;
}

http_req_t *http_get(const char *url, long timeout_s, http_cb_t cb, void *ud)
{
    struct http_req *r = start(url, timeout_s, cb, ud);
    return r ? submit(r) : NULL;
}

http_req_t *http_post_form(const char *url, const char *form, const char *cookie,
                           long timeout_s, http_cb_t cb, void *ud)
{
    struct http_req *r = start(url, timeout_s, cb, ud);
    if (!r) return NULL;
    r->form = strdup(form ? form : "");
    curl_easy_setopt(r->easy, CURLOPT_POSTFIELDS, r->form);
    if (cookie) curl_easy_setopt(r->easy, CURLOPT_COOKIE, cookie);
    return submit(r);
}

http_req_t *http_download(const char *url, const char *path, long timeout_s,
                          http_cb_t cb, void *ud)
{
    struct http_req *r = start(url, timeout_s, cb, ud);
    if (!r) return NULL;
    char part[1024];
    snprintf(part, sizeof part, "%s.part", path);
    r->path = strdup(path);
    r->fp = fopen(part, "wb");
    if (!r->fp) { free_req(r); return NULL; }
    return submit(r);
}

void http_cancel(http_req_t *req)
{
    if (!req) return;
    unlink_req(req);
    free_req(req);
}

void http_tick(void)
{
    int running = 0;
    curl_multi_perform(g_multi, &running);

    CURLMsg *msg;
    int left;
    while ((msg = curl_multi_info_read(g_multi, &left))) {
        if (msg->msg != CURLMSG_DONE) continue;
        struct http_req *r = NULL;
        curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, (char **)&r);
        if (!r) continue;
        long code = -1;
        if (msg->data.result == CURLE_OK)
            curl_easy_getinfo(r->easy, CURLINFO_RESPONSE_CODE, &code);
        else
            fprintf(stderr, "http: %s\n", curl_easy_strerror(msg->data.result));
        if (r->fp) {
            fclose(r->fp);
            r->fp = NULL;
            if (code == 200) {
                char part[1024];
                snprintf(part, sizeof part, "%s.part", r->path);
                if (rename(part, r->path) != 0) code = -1;
            }
        }
        unlink_req(r);
        http_cb_t cb = r->cb;
        void *ud = r->ud;
        const char *body = r->buf ? r->buf : (r->path ? NULL : "");
        size_t len = r->len;
        /* Detach the easy handle first: a callback may start new requests. */
        curl_multi_remove_handle(g_multi, r->easy);
        if (cb) cb((int)code, code < 0 ? NULL : body, code < 0 ? 0 : len, ud);
        free_req(r);
    }
}

void http_cleanup(void)
{
    while (g_reqs) {
        struct http_req *r = g_reqs;
        g_reqs = r->next;
        free_req(r);
    }
    curl_multi_cleanup(g_multi);
    curl_global_cleanup();
}

char *http_escape(const char *s)
{
    char *e = curl_easy_escape(NULL, s, 0);
    char *out = e ? strdup(e) : NULL;
    curl_free(e);
    return out;
}
