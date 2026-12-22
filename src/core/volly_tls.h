/* Pure C17 Cross-Platform Sockets + mbedTLS 3.x TLS 1.3 Layer (Linux POSIX + Win32 Winsock2).
 *
 * Security model:
 *  - Auto-generates & persists an ECDSA P-256 self-signed X.509 certificate per Volly server
 *    (~/.local/share/volly/server/{cert.pem,key.pem} or %LOCALAPPDATA%\Volly\server\).
 *  - Negotiates TLS 1.3 (with TLS 1.2 fallback only if peer lacks TLS 1.3; native clients enforce TLS 1.3).
 *  - Clients verify the server's exact SHA-256 DER certificate fingerprint in constant time
 *    (strict cert pinning — zero CA required, immune to LAN/WAN MITM!).
 *  - All sockets run with TCP_NODELAY = 1 + SO_KEEPALIVE = 1 for sub-millisecond voice streaming.
 */
#ifndef VOLLY_CORE_TLS_H
#define VOLLY_CORE_TLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
typedef uintptr_t VollySocket;
#define VOLLY_INVALID_SOCKET ((VollySocket)(~(uintptr_t)0))
#else
typedef int VollySocket;
#define VOLLY_INVALID_SOCKET (-1)
#endif

#define VOLLY_TLS_OK          0
#define VOLLY_TLS_ERR        -1
#define VOLLY_TLS_WANT_READ  -2
#define VOLLY_TLS_WANT_WRITE -3
#define VOLLY_TLS_PIN_FAIL   -4

typedef struct VollyTlsServerCtx VollyTlsServerCtx;
typedef struct VollyTlsClientCtx VollyTlsClientCtx;
typedef struct VollyTlsConn      VollyTlsConn;

/* Initialize OS networking (WSAStartup / SIGPIPE) + mbedTLS PSA crypto subsystem (idempotent). */
bool volly_net_init(void);

/* Returns true when compiled with mbedTLS (VOLLY_HAS_TLS=1). */
bool volly_tls_available(void);

/* Cryptographically random 256-bit hex token (64 lowercase hex chars + NUL). */
bool volly_tls_generate_token(char out_hex[65]);

/* Cryptographically random bytes (e.g. for WebSocket nonces and masks). */
bool volly_tls_random_bytes(uint8_t *out, size_t len);

/* Constant-time string equality for tokens & SHA-256 certificate pins. */
bool volly_tls_const_time_eq(const char *a, const char *b);

/* Cross-platform TCP socket primitives (all accepted/connected sockets have TCP_NODELAY = 1). */
VollySocket volly_sock_listen(const char *bind_addr, int port, int *actual_port_out);
VollySocket volly_sock_accept(VollySocket listen_fd, char *peer_ip_out, size_t peer_ip_cap);
VollySocket volly_sock_connect(const char *host, int port, int timeout_ms);
bool        volly_sock_set_nonblocking(VollySocket fd, bool nonblocking);
bool        volly_sock_wait_io(VollySocket fd, bool want_read, bool want_write, int timeout_ms);
void        volly_sock_close(VollySocket fd);

/* Detect the machine's primary non-loopback LAN IPv4 address. */
bool volly_net_local_ipv4(char *out, size_t cap);

/* Detect active Tailscale / WireGuard CGNAT IPv4 (100.64.0.0/10) if present. */
bool volly_net_tailscale_ipv4(char *out, size_t cap);

/* Resolve best pairing host: explicit `public_host` > Tailscale 100.x > LAN IPv4. */
bool volly_net_best_pair_host(const char *public_host, bool prefer_tailscale, char *out, size_t cap);

/* Resolve default server cert directory (~/.local/share/volly/server). Caller frees with free(). */
char *volly_tls_default_cert_dir(void);

/* Load existing ECDSA P-256 cert/key in `dir`, or generate & persist a new 10-year self-signed pair.
 * Outputs 64-char lowercase SHA-256 DER fingerprint in `fingerprint_hex_out` (optional).
 */
bool volly_tls_ensure_server_cert(
    const char *dir,
    char       *cert_path_out,
    size_t      cert_path_cap,
    char       *key_path_out,
    size_t      key_path_cap,
    char        fingerprint_hex_out[65]
);

/* Server TLS context (one shared across all accepted client connections). */
VollyTlsServerCtx *volly_tls_server_ctx_create(const char *cert_pem_path, const char *key_pem_path);
void               volly_tls_server_ctx_destroy(VollyTlsServerCtx *ctx);
const char        *volly_tls_server_ctx_fingerprint(const VollyTlsServerCtx *ctx);

/* Client TLS context (reusable across reconnects). */
VollyTlsClientCtx *volly_tls_client_ctx_create(void);
void               volly_tls_client_ctx_destroy(VollyTlsClientCtx *ctx);

/* Wrap an accepted TCP socket in a server-side TLS 1.3 connection (takes ownership of `fd`). */
VollyTlsConn *volly_tls_accept_new(VollyTlsServerCtx *ctx, VollySocket fd);

/* Wrap a connected TCP socket in a client-side TLS 1.3 connection (takes ownership of `fd`).
 * `expected_pin_hex`: 64-char SHA-256 hex cert pin (NULL/"" skips pin check ONLY for local tools).
 */
VollyTlsConn *volly_tls_connect_new(
    VollyTlsClientCtx *ctx,
    VollySocket        fd,
    const char        *sni_host,
    const char        *expected_pin_hex
);

/* Drive TLS handshake step (non-blocking friendly).
 * Returns VOLLY_TLS_OK when complete, VOLLY_TLS_WANT_READ/WRITE if more I/O needed,
 * VOLLY_TLS_PIN_FAIL if cert fingerprint mismatches, or VOLLY_TLS_ERR on fatal error.
 */
int volly_tls_handshake_step(VollyTlsConn *conn);

/* Blocking handshake helper with total deadline `timeout_ms`. */
int volly_tls_handshake_blocking(VollyTlsConn *conn, int timeout_ms);

/* Non-blocking encrypted read/write.
 * Returns >0 bytes transferred, 0 on clean EOF, VOLLY_TLS_WANT_READ/WRITE, or VOLLY_TLS_ERR.
 */
int volly_tls_read(VollyTlsConn *conn, uint8_t *buf, size_t len);
int volly_tls_write(VollyTlsConn *conn, const uint8_t *buf, size_t len);

/* Write all `len` bytes within `timeout_ms`. Returns true on full write. */
bool volly_tls_write_all(VollyTlsConn *conn, const uint8_t *buf, size_t len, int timeout_ms);

/* Connection inspection & teardown. */
bool        volly_tls_handshake_done(const VollyTlsConn *conn);
bool        volly_tls_has_pending(const VollyTlsConn *conn);
VollySocket volly_tls_fd(const VollyTlsConn *conn);
const char *volly_tls_conn_version(const VollyTlsConn *conn);
bool        volly_tls_conn_peer_fingerprint(const VollyTlsConn *conn, char out_hex[65]);
void        volly_tls_close(VollyTlsConn *conn);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_TLS_H */
