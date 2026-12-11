/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* http.h — async HTTP on curl_multi, driven from the LVGL main thread.
 *
 * Every request completes through its callback, on the main thread, from
 * http_tick() (an lv_timer in main.c). No threads of our own. */
#ifndef MOODE_HTTP_H
#define MOODE_HTTP_H

#include <stddef.h>

/* status: the HTTP code, or -1 for a transport error (no response).
 * body: the response, NUL-terminated (NULL for downloads and on errors).
 * The body is only valid during the call. */
typedef void (*http_cb_t)(int status, const char *body, size_t len, void *ud);

typedef struct http_req http_req_t;

int  http_init(void);
void http_cleanup(void);
void http_tick(void);

/* timeout_s 0 = none (long polls). */
http_req_t *http_get(const char *url, long timeout_s, http_cb_t cb, void *ud);
/* form: an application/x-www-form-urlencoded body (copied).
 * cookie: a Cookie header value such as "PHPSESSID=…" (copied), or NULL. */
http_req_t *http_post_form(const char *url, const char *form, const char *cookie,
                           long timeout_s, http_cb_t cb, void *ud);
/* Saves the body to path (via path.part, renamed only on a 200). */
http_req_t *http_download(const char *url, const char *path, long timeout_s,
                          http_cb_t cb, void *ud);
/* The callback is not called. */
void http_cancel(http_req_t *req);

/* URL-encodes s (RFC 3986 unreserved kept); free() the result. */
char *http_escape(const char *s);

#endif
