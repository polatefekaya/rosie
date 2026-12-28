/* Pure C17 Cross-Platform Sockets + mbedTLS 3.x TLS 1.3 Layer (Linux POSIX + Win32 Winsock2).
 *
 * Security model:
 *  - Auto-generates & persists an ECDSA P-256 self-signed X.509 certificate per Rosie server
 *    (~/.local/share/rosie/server/{cert.pem,key.pem} or %LOCALAPPDATA%\Rosie\server\).
 *  - Negotiates TLS 1.3 (with TLS 1.2 fallback only if peer lacks TLS 1.3; native clients enforce TLS 1.3).
 *  - Clients verify the server's exact SHA-256 DER certificate fingerprint in constant time
 *    (strict cert pinning — zero CA required, immune to LAN/WAN MITM!).
 *  - All sockets run with TCP_NODELAY = 1 + SO_KEEPALIVE = 1 for sub-millisecond voice streaming.
 */
#ifndef ROSIE_CORE_TLS_H
#define ROSIE_CORE_TLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
typedef uintptr_t RosieSocket;
#define ROSIE_INVALID_SOCKET ((RosieSocket)(~(uintptr_t)0))
#else
typedef int RosieSocket;
#define ROSIE_INVALID_SOCKET (-1)
#endif

#define ROSIE_TLS_OK          0
#define ROSIE_TLS_ERR        -1
#define ROSIE_TLS_WANT_READ  -2
#define ROSIE_TLS_WANT_WRITE -3
#define ROSIE_TLS_PIN_FAIL   -4

typedef struct RosieTlsServerCtx RosieTlsServerCtx;
typedef struct RosieTlsClientCtx RosieTlsClientCtx;
typedef struct RosieTlsConn      RosieTlsConn;

/* Initialize OS networking (WSAStartup / SIGPIPE) + mbedTLS PSA crypto subsystem (idempotent). */
bool rosie_net_init(void);

/* Returns true when compiled with mbedTLS (ROSIE_HAS_TLS=1). */
bool rosie_tls_available(void);

/* Cryptographically random 256-bit hex token (64 lowercase hex chars + NUL). */
bool rosie_tls_generate_token(char out_hex[65]);

/* Cryptographically random bytes (e.g. for WebSocket nonces and masks). */
bool rosie_tls_random_bytes(uint8_t *out, size_t len);

/* Constant-time string equality for tokens & SHA-256 certificate pins. */
bool rosie_tls_const_time_eq(const char *a, const char *b);

/* Cross-platform TCP socket primitives (all accepted/connected sockets have TCP_NODELAY = 1). */
RosieSocket rosie_sock_listen(const char *bind_addr, int port, int *actual_port_out);
RosieSocket rosie_sock_accept(RosieSocket listen_fd, char *peer_ip_out, size_t peer_ip_cap);
RosieSocket rosie_sock_connect(const char *host, int port, int timeout_ms);
bool        rosie_sock_set_nonblocking(RosieSocket fd, bool nonblocking);
bool        rosie_sock_wait_io(RosieSocket fd, bool want_read, bool want_write, int timeout_ms);
void        rosie_sock_close(RosieSocket fd);
/* Half/full shutdown without closing the descriptor (unblocks peers' in-flight send/recv). */
void        rosie_sock_shutdown(RosieSocket fd);

/* Detect the machine's primary non-loopback LAN IPv4 address. */
bool rosie_net_local_ipv4(char *out, size_t cap);

/* Detect active Tailscale / WireGuard CGNAT IPv4 (100.64.0.0/10) if present. */
bool rosie_net_tailscale_ipv4(char *out, size_t cap);

/* Resolve best pairing host: explicit `public_host` > Tailscale 100.x > LAN IPv4. */
bool rosie_net_best_pair_host(const char *public_host, bool prefer_tailscale, char *out, size_t cap);

/* Resolve default server cert directory (~/.local/share/rosie/server). Caller frees with free(). */
char *rosie_tls_default_cert_dir(void);

/* Load existing ECDSA P-256 cert/key in `dir`, or generate & persist a new 10-year self-signed pair.
 * Outputs 64-char lowercase SHA-256 DER fingerprint in `fingerprint_hex_out` (optional).
 */
bool rosie_tls_ensure_server_cert(
    const char *dir,
    char       *cert_path_out,
    size_t      cert_path_cap,
    char       *key_path_out,
    size_t      key_path_cap,
    char        fingerprint_hex_out[65]
);

/* Server TLS context (one shared across all accepted client connections). */
RosieTlsServerCtx *rosie_tls_server_ctx_create(const char *cert_pem_path, const char *key_pem_path);
void               rosie_tls_server_ctx_destroy(RosieTlsServerCtx *ctx);
const char        *rosie_tls_server_ctx_fingerprint(const RosieTlsServerCtx *ctx);

/* Client TLS context (reusable across reconnects). */
RosieTlsClientCtx *rosie_tls_client_ctx_create(void);
void               rosie_tls_client_ctx_destroy(RosieTlsClientCtx *ctx);

/* Wrap an accepted TCP socket in a server-side TLS 1.3 connection.
 * FD OWNERSHIP: Always takes ownership of `fd` unconditionally; on ANY failure (including
 * `ctx == NULL`), `fd` is closed if valid. Callers MUST NOT close `fd` after calling this.
 */
RosieTlsConn *rosie_tls_accept_new(RosieTlsServerCtx *ctx, RosieSocket fd);

/* Wrap a connected TCP socket in a client-side TLS 1.3 connection.
 * FD OWNERSHIP: Always takes ownership of `fd` unconditionally; on ANY failure (including
 * `ctx == NULL`), `fd` is closed if valid. Callers MUST NOT close `fd` after calling this.
 * `expected_pin_hex`: 64-char SHA-256 hex cert pin (NULL/"" skips pin check ONLY for local tools).
 */
RosieTlsConn *rosie_tls_connect_new(
    RosieTlsClientCtx *ctx,
    RosieSocket        fd,
    const char        *sni_host,
    const char        *expected_pin_hex
);

/* Drive TLS handshake step (non-blocking friendly).
 * Returns ROSIE_TLS_OK when complete, ROSIE_TLS_WANT_READ/WRITE if more I/O needed,
 * ROSIE_TLS_PIN_FAIL if cert fingerprint mismatches, or ROSIE_TLS_ERR on fatal error.
 */
int rosie_tls_handshake_step(RosieTlsConn *conn);

/* Blocking handshake helper with total deadline `timeout_ms`. */
int rosie_tls_handshake_blocking(RosieTlsConn *conn, int timeout_ms);

/* Non-blocking encrypted read/write.
 * Returns >0 bytes transferred, 0 on clean EOF, ROSIE_TLS_WANT_READ/WRITE, or ROSIE_TLS_ERR.
 */
int rosie_tls_read(RosieTlsConn *conn, uint8_t *buf, size_t len);
int rosie_tls_write(RosieTlsConn *conn, const uint8_t *buf, size_t len);

/* Write all `len` bytes within `timeout_ms`. Returns true on full write. */
bool rosie_tls_write_all(RosieTlsConn *conn, const uint8_t *buf, size_t len, int timeout_ms);

/* Connection inspection & teardown. */
bool        rosie_tls_handshake_done(const RosieTlsConn *conn);
bool        rosie_tls_has_pending(const RosieTlsConn *conn);
RosieSocket rosie_tls_fd(const RosieTlsConn *conn);
const char *rosie_tls_conn_version(const RosieTlsConn *conn);
bool        rosie_tls_conn_peer_fingerprint(const RosieTlsConn *conn, char out_hex[65]);
void        rosie_tls_close(RosieTlsConn *conn);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_TLS_H */
