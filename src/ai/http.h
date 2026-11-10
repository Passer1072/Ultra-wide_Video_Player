/* Blocking HTTPS client (WinHTTP) with streaming body callback, cancellation and a bundled-CA fallback. */
#ifndef UW_HTTP_H
#define UW_HTTP_H

#include "../base/base.h"

typedef struct HttpCancel { volatile long flag; void *handle; void *lock; } HttpCancel;

typedef struct HttpReq {
    const char *url;           /* https://host[:port]/path */
    const char *method;        /* "GET" / "POST" */
    const char *headers;       /* extra headers, each ending with \r\n */
    const char *body;
    size_t      body_len;
    const char *proxy;         /* "host:port" or "http://host:port"; NULL/empty = system / environment */
    int         timeout_ms;    /* receive timeout per read */
    void (*on_data)(void *user, const char *data, size_t n);
    void       *user;
    HttpCancel *cancel;        /* optional */
} HttpReq;

typedef struct HttpResult {
    int  status;               /* HTTP status, 0 if no response */
    char err[256];             /* transport error (Chinese, user-facing) */
    bool used_ca_fallback;
} HttpResult;

void http_init(const char *ca_bundle_path);
bool http_request(const HttpReq *r, HttpResult *res);
void http_cancel(HttpCancel *c);

#endif
