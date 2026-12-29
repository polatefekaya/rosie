/* Pure C17 Portable Streaming HTTP/HTTPS Transport (`src/core/rosie_http.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Win32 GUI headers in public API.
 * Designed around Dependency Inversion (`RosieHttpTransport` vtable):
 *   - Linux / macOS: libcurl easy-handle pool with HTTP/1.1+2 keep-alive, TLS 1.3
 *     session reuse, <20 ms atomic cancellation, and zero-redirect SSRF protection.
 *   - Windows (`_WIN32`): native WinHTTP (zero external DLLs, system proxy + TLS 1.3).
 *   - Minimal / unit-test builds: loopback HTTP/1.1 fallback + full mock injection.
 */
#ifndef ROSIE_CORE_HTTP_H
#define ROSIE_CORE_HTTP_H

#include "core/rosie_base.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    const char *value;
} RosieHttpHeader;

/* Streaming body chunk callback; return false to abort the request cleanly. */
typedef bool (*RosieHttpChunkCb)(const char *data, size_t len, void *userdata);

typedef struct {
    const char            *method;             /* "GET" | "POST" (default "POST") */
    const char            *url;
    const RosieHttpHeader *headers;
    size_t                 header_count;
    const char            *body;
    size_t                 body_len;
    int                    connect_timeout_ms; /* 0 -> default 5000 ms */
    int                    timeout_ms;         /* 0 -> default 45000 ms */
    const atomic_bool     *cancel;             /* optional live cancellation flag */
    RosieHttpChunkCb       on_chunk;           /* NULL -> accumulate into response->body */
    void                  *chunk_ud;
} RosieHttpRequest;

typedef struct {
    int      status_code;    /* HTTP status (200, 400, 401, 429, 503...) or 0 on transport error */
    int      retry_after_ms; /* parsed Retry-After header in ms (0 if absent) */
    bool     cancelled;
    int64_t  ttft_ms;        /* time to first response byte in ms */
    int64_t  total_ms;       /* total wall duration in ms */
    RosieStr body;           /* populated when on_chunk == NULL, or for error bodies on HTTP >= 400 */
    char     error[256];
} RosieHttpResponse;

typedef struct RosieHttpTransport RosieHttpTransport;

struct RosieHttpTransport {
    const char *name;
    bool (*send)(RosieHttpTransport      *self,
                 const RosieHttpRequest  *req,
                 RosieHttpResponse       *res);
    void (*destroy)(RosieHttpTransport *self);
    void *ctx;
};

void rosie_http_response_init(RosieHttpResponse *res);
void rosie_http_response_clear(RosieHttpResponse *res);

/* Create the native platform HTTP/HTTPS transport (libcurl pool / WinHTTP / loopback). */
RosieHttpTransport *rosie_http_transport_native_new(void);
void                rosie_http_transport_free(RosieHttpTransport *t);

/* Convenience wrapper invoking `t->send(t, req, res)` safely. */
bool rosie_http_send(RosieHttpTransport     *t,
                     const RosieHttpRequest *req,
                     RosieHttpResponse      *res);

/* Parse an HTTP `Retry-After` header value (seconds) into clamped milliseconds [0..60000]. */
int rosie_http_parse_retry_after_ms(const char *val);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_HTTP_H */
