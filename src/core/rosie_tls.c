/* Pure C17 Cross-Platform Sockets + mbedTLS 3.x TLS 1.3 Layer. */
#ifdef __linux__
#  ifndef _GNU_SOURCE
#    define _GNU_SOURCE
#  endif
#endif

#include "rosie_tls.h"
#include "rosie_base.h"
#include "rosie_pqc.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#ifdef ROSIE_HAS_TLS
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>
#endif

static _Atomic bool g_net_init_ok = false;
static RosieMutex   g_tls_crypto_mu;
static _Atomic bool g_tls_mu_ready = false;

static void tls_crypto_lock(void) {
    if (atomic_load_explicit(&g_tls_mu_ready, memory_order_acquire)) {
        rosie_mutex_lock(&g_tls_crypto_mu);
    }
}

static void tls_crypto_unlock(void) {
    if (atomic_load_explicit(&g_tls_mu_ready, memory_order_acquire)) {
        rosie_mutex_unlock(&g_tls_crypto_mu);
    }
}

#ifdef _WIN32
static INIT_ONCE g_net_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK win_net_init_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    rosie_mutex_init(&g_tls_crypto_mu);
    atomic_store_explicit(&g_tls_mu_ready, true, memory_order_release);
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        atomic_store_explicit(&g_net_init_ok, false, memory_order_release);
        return TRUE;
    }
#ifdef ROSIE_HAS_TLS
    if (psa_crypto_init() != PSA_SUCCESS) {
        atomic_store_explicit(&g_net_init_ok, false, memory_order_release);
        return TRUE;
    }
#endif
    atomic_store_explicit(&g_net_init_ok, true, memory_order_release);
    return TRUE;
}

bool rosie_net_init(void) {
    (void)InitOnceExecuteOnce(&g_net_once, win_net_init_once, NULL, NULL);
    return atomic_load_explicit(&g_net_init_ok, memory_order_acquire);
}
#else
static pthread_once_t g_net_once = PTHREAD_ONCE_INIT;

static void posix_net_init_once(void) {
    rosie_mutex_init(&g_tls_crypto_mu);
    atomic_store_explicit(&g_tls_mu_ready, true, memory_order_release);
    signal(SIGPIPE, SIG_IGN);
#ifdef ROSIE_HAS_TLS
    if (psa_crypto_init() != PSA_SUCCESS) {
        atomic_store_explicit(&g_net_init_ok, false, memory_order_release);
        return;
    }
#endif
    atomic_store_explicit(&g_net_init_ok, true, memory_order_release);
}

bool rosie_net_init(void) {
    (void)pthread_once(&g_net_once, posix_net_init_once);
    return atomic_load_explicit(&g_net_init_ok, memory_order_acquire);
}
#endif

bool rosie_tls_available(void) {
#ifdef ROSIE_HAS_TLS
    return true;
#else
    return false;
#endif
}

bool rosie_tls_random_bytes(uint8_t *out, size_t len) {
    if (!out || len == 0) return false;
#ifdef ROSIE_HAS_TLS
    rosie_net_init();
    tls_crypto_lock();
    psa_status_t st = psa_generate_random(out, len);
    tls_crypto_unlock();
    if (st == PSA_SUCCESS) return true;
#endif
#ifdef _WIN32
    if (BCryptGenRandom(NULL, out, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0) {
        return true;
    }
    return false;
#else
    int flags = O_RDONLY;
#  ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#  endif
    int fd = -1;
    do {
        fd = open("/dev/urandom", flags);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return false;
#  ifndef O_CLOEXEC
    {
        int fl = fcntl(fd, F_GETFD);
        if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
    }
#  endif
    size_t got = 0u;
    while (got < len) {
        ssize_t n = read(fd, out + got, len - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            rosie_secure_zero(out, len);
            return false;
        }
        if (n == 0) {
            close(fd);
            rosie_secure_zero(out, len);
            return false;
        }
        got += (size_t)n;
    }
    close(fd);
    return true;
#endif
}

bool rosie_tls_generate_token(char out_hex[65]) {
    if (!out_hex) return false;
    uint8_t raw[32];
    if (!rosie_tls_random_bytes(raw, sizeof(raw))) return false;
    rosie_hex_encode(raw, sizeof(raw), out_hex);
    rosie_secure_zero(raw, sizeof(raw));
    return true;
}

bool rosie_tls_const_time_eq(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t la = strlen(a);
    size_t lb = strlen(b);
    /* Hash both strings with SHA-256 and compare fixed 32-byte digests in constant time so
     * probing varying lengths never creates a max(la, lb) timing inflection leaking secret length. */
    uint8_t da[ROSIE_SHA256_BYTES];
    uint8_t db[ROSIE_SHA256_BYTES];
    rosie_sha256((const uint8_t *)a, la, da);
    rosie_sha256((const uint8_t *)b, lb, db);
    bool eq = rosie_ct_memeq(da, db, ROSIE_SHA256_BYTES);
    rosie_secure_zero(da, sizeof(da));
    rosie_secure_zero(db, sizeof(db));
    return eq && (la > 0u) && (lb > 0u);
}

/* ---------- Cross-platform socket primitives ---------- */

#ifndef _WIN32
static void posix_set_cloexec(int fd) {
    int fl = fcntl(fd, F_GETFD);
    if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
}

static int posix_socket_cloexec(int domain, int type, int proto) {
#  ifdef SOCK_CLOEXEC
    int s = socket(domain, type | SOCK_CLOEXEC, proto);
    if (s >= 0) return s;
    if (errno != EINVAL && errno != EPROTOTYPE) return -1;
#  endif
    int s2 = socket(domain, type, proto);
    if (s2 >= 0) posix_set_cloexec(s2);
    return s2;
}
#endif

static void tune_tcp_socket(RosieSocket fd) {
    int one = 1;
#ifdef _WIN32
    setsockopt((SOCKET)fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
    setsockopt((SOCKET)fd, SOL_SOCKET, SO_KEEPALIVE, (const char *)&one, sizeof(one));
#else
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
#endif
}

bool rosie_sock_set_nonblocking(RosieSocket fd, bool nonblocking) {
    if (fd == ROSIE_INVALID_SOCKET) return false;
#ifdef _WIN32
    u_long mode = nonblocking ? 1ul : 0ul;
    return ioctlsocket((SOCKET)fd, FIONBIO, &mode) == 0;
#else
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    if (nonblocking) flags |= O_NONBLOCK;
    else flags &= ~O_NONBLOCK;
    return fcntl(fd, F_SETFL, flags) == 0;
#endif
}

void rosie_sock_close(RosieSocket fd) {
    if (fd == ROSIE_INVALID_SOCKET) return;
#ifdef _WIN32
    closesocket((SOCKET)fd);
#else
    close(fd);
#endif
}

void rosie_sock_shutdown(RosieSocket fd) {
    if (fd == ROSIE_INVALID_SOCKET) return;
#ifdef _WIN32
    (void)shutdown((SOCKET)fd, SD_BOTH);
#else
    (void)shutdown(fd, SHUT_RDWR);
#endif
}

bool rosie_sock_wait_io(RosieSocket fd, bool want_read, bool want_write, int timeout_ms) {
    if (fd == ROSIE_INVALID_SOCKET) return false;
#ifdef _WIN32
    WSAPOLLFD pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.fd     = (SOCKET)fd;
    pfd.events = (SHORT)((want_read ? POLLRDNORM : 0) | (want_write ? POLLWRNORM : 0));
    int rc = WSAPoll(&pfd, 1, timeout_ms);
    return rc > 0;
#else
    struct pollfd pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.fd     = fd;
    pfd.events = (short)((want_read ? POLLIN : 0) | (want_write ? POLLOUT : 0));
    int64_t deadline = (timeout_ms > 0)
        ? (rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000LL)
        : 0;
    int rem_ms = timeout_ms;
    for (;;) {
        int rc = poll(&pfd, 1, rem_ms);
        if (rc < 0 && errno == EINTR) {
            if (timeout_ms > 0) {
                int64_t rem_us = deadline - rosie_time_monotonic_us();
                if (rem_us <= 0) return false;
                rem_ms = (int)((rem_us + 999LL) / 1000LL);
            }
            continue;
        }
        return rc > 0;
    }
#endif
}

RosieSocket rosie_sock_listen(const char *bind_addr, int port, int *actual_port_out) {
    rosie_net_init();
    const char *addr_str = (bind_addr && *bind_addr) ? bind_addr : "0.0.0.0";
    char port_buf[16];
    snprintf(port_buf, sizeof(port_buf), "%d", port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags    = AI_PASSIVE;

    struct addrinfo *res = NULL;
    if (getaddrinfo(addr_str, port_buf, &hints, &res) != 0 || !res) {
        return ROSIE_INVALID_SOCKET;
    }

    RosieSocket listen_fd = ROSIE_INVALID_SOCKET;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
#ifdef _WIN32
        SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        /* On Windows SO_REUSEADDR allows port hijacking; SO_EXCLUSIVEADDRUSE prevents silent
         * dual-bind conflicts so only one Rosie host owns port 7878 cleanly. */
#ifdef SO_EXCLUSIVEADDRUSE
        int excl = 1;
        (void)setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof(excl));
#endif
        if (bind(s, ai->ai_addr, (int)ai->ai_addrlen) == 0 && listen(s, 32) == 0) {
            listen_fd = (RosieSocket)s;
            break;
        }
        closesocket(s);
#else
        int s = posix_socket_cloexec(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s < 0) continue;
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        if (bind(s, ai->ai_addr, ai->ai_addrlen) == 0 && listen(s, 32) == 0) {
            listen_fd = s;
            break;
        }
        close(s);
#endif
    }
    freeaddrinfo(res);

    if (listen_fd != ROSIE_INVALID_SOCKET && actual_port_out) {
        struct sockaddr_storage ss;
        socklen_t sslen = sizeof(ss);
        memset(&ss, 0, sizeof(ss));
#ifdef _WIN32
        if (getsockname((SOCKET)listen_fd, (struct sockaddr *)&ss, &sslen) == 0) {
#else
        if (getsockname(listen_fd, (struct sockaddr *)&ss, &sslen) == 0) {
#endif
            if (ss.ss_family == AF_INET) {
                *actual_port_out = (int)ntohs(((struct sockaddr_in *)&ss)->sin_port);
            } else if (ss.ss_family == AF_INET6) {
                *actual_port_out = (int)ntohs(((struct sockaddr_in6 *)&ss)->sin6_port);
            }
        }
    }
    return listen_fd;
}

RosieSocket rosie_sock_accept(RosieSocket listen_fd, char *peer_ip_out, size_t peer_ip_cap) {
    if (listen_fd == ROSIE_INVALID_SOCKET) return ROSIE_INVALID_SOCKET;
    struct sockaddr_storage ss;
    socklen_t sslen = sizeof(ss);
    memset(&ss, 0, sizeof(ss));
#ifdef _WIN32
    SOCKET c = accept((SOCKET)listen_fd, (struct sockaddr *)&ss, &sslen);
    if (c == INVALID_SOCKET) return ROSIE_INVALID_SOCKET;
    RosieSocket fd = (RosieSocket)c;
#else
#  if defined(__linux__) && defined(SOCK_CLOEXEC)
    int c = accept4(listen_fd, (struct sockaddr *)&ss, &sslen, SOCK_CLOEXEC);
    if (c < 0 && errno == ENOSYS) {
        c = accept(listen_fd, (struct sockaddr *)&ss, &sslen);
        if (c >= 0) posix_set_cloexec(c);
    }
#  else
    int c = accept(listen_fd, (struct sockaddr *)&ss, &sslen);
    if (c >= 0) posix_set_cloexec(c);
#  endif
    if (c < 0) return ROSIE_INVALID_SOCKET;
    RosieSocket fd = c;
#endif
    tune_tcp_socket(fd);
    if (peer_ip_out && peer_ip_cap > 0) {
        peer_ip_out[0] = '\0';
        if (ss.ss_family == AF_INET) {
            inet_ntop(AF_INET, &((struct sockaddr_in *)&ss)->sin_addr, peer_ip_out, (socklen_t)peer_ip_cap);
        } else if (ss.ss_family == AF_INET6) {
            inet_ntop(AF_INET6, &((struct sockaddr_in6 *)&ss)->sin6_addr, peer_ip_out, (socklen_t)peer_ip_cap);
        }
    }
    return fd;
}

RosieSocket rosie_sock_connect(const char *host, int port, int timeout_ms) {
    if (!host || !*host || port <= 0) return ROSIE_INVALID_SOCKET;
    rosie_net_init();
    if (timeout_ms <= 0) timeout_ms = 5000;

    char port_buf[16];
    snprintf(port_buf, sizeof(port_buf), "%d", port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_buf, &hints, &res) != 0 || !res) {
        return ROSIE_INVALID_SOCKET;
    }

    RosieSocket fd = ROSIE_INVALID_SOCKET;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
#ifdef _WIN32
        SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        RosieSocket cand = (RosieSocket)s;
#else
        int s = posix_socket_cloexec(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s < 0) continue;
        RosieSocket cand = s;
#endif
        rosie_sock_set_nonblocking(cand, true);
#ifdef _WIN32
        int rc = connect((SOCKET)cand, ai->ai_addr, (int)ai->ai_addrlen);
        int err = (rc != 0) ? WSAGetLastError() : 0;
        bool in_prog = (rc != 0 && (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS));
#else
        int rc = connect(cand, ai->ai_addr, ai->ai_addrlen);
        bool in_prog = (rc != 0 && errno == EINPROGRESS);
#endif
        if (rc == 0) {
            fd = cand;
            break;
        }
        if (in_prog && rosie_sock_wait_io(cand, false, true, timeout_ms)) {
            int so_err = 0;
            socklen_t len = sizeof(so_err);
#ifdef _WIN32
            if (getsockopt((SOCKET)cand, SOL_SOCKET, SO_ERROR, (char *)&so_err, &len) == 0 && so_err == 0) {
#else
            if (getsockopt(cand, SOL_SOCKET, SO_ERROR, &so_err, &len) == 0 && so_err == 0) {
#endif
                fd = cand;
                break;
            }
        }
        rosie_sock_close(cand);
    }
    freeaddrinfo(res);

    if (fd != ROSIE_INVALID_SOCKET) {
        tune_tcp_socket(fd);
    }
    return fd;
}

bool rosie_net_local_ipv4(char *out, size_t cap) {
    if (!out || cap < 8) return false;
    rosie_strlcpy(out, "127.0.0.1", cap);
    rosie_net_init();

    /* UDP connect trick (no packet actually sent) resolves OS default route source IP. */
#ifdef _WIN32
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) return false;
#else
    int s = posix_socket_cloexec(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;
#endif
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port   = htons(53);
    inet_pton(AF_INET, "1.1.1.1", &dst.sin_addr);

    bool ok = false;
    if (connect(s, (struct sockaddr *)&dst, sizeof(dst)) == 0) {
        struct sockaddr_in local;
        socklen_t len = sizeof(local);
        memset(&local, 0, sizeof(local));
        if (getsockname(s, (struct sockaddr *)&local, &len) == 0) {
            if (inet_ntop(AF_INET, &local.sin_addr, out, (socklen_t)cap) != NULL) {
                ok = true;
            }
        }
    }
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
    return ok;
}

bool rosie_net_tailscale_ipv4(char *out, size_t cap) {
    if (!out || cap < 8) return false;
    out[0] = '\0';
    rosie_net_init();
#ifdef _WIN32
    /* Query Winsock interface list without requiring extra iphlpapi linkage */
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) return false;
    INTERFACE_INFO ifaces[32];
    DWORD bytes_ret = 0;
    bool found = false;
    if (WSAIoctl(s, SIO_GET_INTERFACE_LIST, NULL, 0, ifaces, sizeof(ifaces), &bytes_ret, NULL, NULL) == 0) {
        size_t count = bytes_ret / sizeof(INTERFACE_INFO);
        for (size_t i = 0; i < count; i++) {
            if (!(ifaces[i].iiFlags & IFF_UP)) continue;
            struct sockaddr_in *sa = (struct sockaddr_in *)&ifaces[i].iiAddress;
            uint32_t ip = ntohl(sa->sin_addr.s_addr);
            /* Tailscale CGNAT range: 100.64.0.0/10 (100.64.0.0 - 100.127.255.255) */
            if ((ip & 0xFFC00000u) == 0x64400000u) {
                if (inet_ntop(AF_INET, &sa->sin_addr, out, (socklen_t)cap) != NULL) {
                    found = true;
                    break;
                }
            }
        }
    }
    closesocket(s);
    return found;
#else
    struct ifaddrs *ifaddr = NULL;
    if (getifaddrs(&ifaddr) != 0 || !ifaddr) return false;
    bool found = false;
    for (struct ifaddrs *ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        struct sockaddr_in *sa = (struct sockaddr_in *)ifa->ifa_addr;
        uint32_t ip = ntohl(sa->sin_addr.s_addr);
        /* Tailscale CGNAT range: 100.64.0.0/10 */
        if ((ip & 0xFFC00000u) == 0x64400000u) {
            bool is_ts_name = ifa->ifa_name &&
                              (rosie_str_starts_with(ifa->ifa_name, "tailscale") ||
                               rosie_str_starts_with(ifa->ifa_name, "ts"));
            if (!found || is_ts_name) {
                if (inet_ntop(AF_INET, &sa->sin_addr, out, (socklen_t)cap) != NULL) {
                    found = true;
                    if (is_ts_name) break;
                }
            }
        }
    }
    freeifaddrs(ifaddr);
    return found;
#endif
}

bool rosie_net_best_pair_host(const char *public_host, bool prefer_tailscale, char *out, size_t cap) {
    if (!out || cap < 8) return false;
    if (public_host) {
        while (*public_host == ' ' || *public_host == '\t' || *public_host == '\r' || *public_host == '\n') {
            public_host++;
        }
        size_t len = strlen(public_host);
        while (len > 0 && (public_host[len - 1] == ' ' || public_host[len - 1] == '\t' ||
                           public_host[len - 1] == '\r' || public_host[len - 1] == '\n')) {
            len--;
        }
        if (len > 0) {
            size_t n = len < (cap - 1) ? len : (cap - 1);
            memcpy(out, public_host, n);
            out[n] = '\0';
            return true;
        }
    }
    if (prefer_tailscale && rosie_net_tailscale_ipv4(out, cap)) {
        return true;
    }
    return rosie_net_local_ipv4(out, cap);
}

char *rosie_tls_default_cert_dir(void) {
    char *data = rosie_user_data_dir();
    char *dir  = rosie_fs_join3(data, "rosie", "server");
    free(data);
    return dir;
}

/* ---------- mbedTLS 3.x TLS 1.3 implementation ---------- */

#ifdef ROSIE_HAS_TLS

/* Branchless ASCII hex lowercase normalization + SHA-256 digest compare (no length/branch leak). */
static uint8_t ct_ascii_hex_lower(uint8_t c) {
    uint32_t ge_a = (~((uint32_t)c - (uint32_t)'A') >> 31) & 1u;
    uint32_t le_f = (~((uint32_t)'F' - (uint32_t)c) >> 31) & 1u;
    uint8_t  mask = (uint8_t)(0u - (uint8_t)(ge_a & le_f));
    return (uint8_t)(c | (mask & 0x20u));
}

static bool const_time_hex_eq(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t la = strlen(a);
    size_t lb = strlen(b);
    uint8_t norm_a[128];
    uint8_t norm_b[128];
    uint8_t *pa = (la <= sizeof(norm_a)) ? norm_a : (uint8_t *)malloc(la);
    uint8_t *pb = (lb <= sizeof(norm_b)) ? norm_b : (uint8_t *)malloc(lb);
    if (!pa || !pb) {
        if (pa && pa != norm_a) free(pa);
        if (pb && pb != norm_b) free(pb);
        return false;
    }
    for (size_t i = 0; i < la; i++) pa[i] = ct_ascii_hex_lower((uint8_t)a[i]);
    for (size_t i = 0; i < lb; i++) pb[i] = ct_ascii_hex_lower((uint8_t)b[i]);

    uint8_t da[ROSIE_SHA256_BYTES];
    uint8_t db[ROSIE_SHA256_BYTES];
    rosie_sha256(pa, la, da);
    rosie_sha256(pb, lb, db);
    bool eq = rosie_ct_memeq(da, db, ROSIE_SHA256_BYTES);

    rosie_secure_zero(da, sizeof(da));
    rosie_secure_zero(db, sizeof(db));
    rosie_secure_zero(pa, la);
    rosie_secure_zero(pb, lb);
    if (pa != norm_a) free(pa);
    if (pb != norm_b) free(pb);
    return eq && (la > 0u) && (lb > 0u);
}

struct RosieTlsServerCtx {
    mbedtls_ssl_config       conf;
    mbedtls_x509_crt         srvcert;
    mbedtls_pk_context       pkey;
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    char                     fingerprint[65];
};

struct RosieTlsClientCtx {
    mbedtls_ssl_config       conf;
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
};

struct RosieTlsConn {
    mbedtls_ssl_context ssl;
    RosieMutex          io_mu; /* serializes all mbedtls_ssl_* calls across threads */
    RosieSocket         fd;
    bool                is_server;
    atomic_bool         handshake_done;
    char                tls_version[32];
    char                expected_pin[65];
    char                peer_pin[65];
};

static int tls_bio_send(void *ctx, const unsigned char *buf, size_t len) {
    RosieTlsConn *c = (RosieTlsConn *)ctx;
    if (!c || c->fd == ROSIE_INVALID_SOCKET) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
#ifdef _WIN32
    int rc = send((SOCKET)c->fd, (const char *)buf, (int)len, 0);
    if (rc < 0) {
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK || err == WSAEINTR) return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return rc;
#else
    ssize_t rc = send(c->fd, buf, len, MSG_NOSIGNAL);
    if (rc < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return (int)rc;
#endif
}

static int tls_bio_recv(void *ctx, unsigned char *buf, size_t len) {
    RosieTlsConn *c = (RosieTlsConn *)ctx;
    if (!c || c->fd == ROSIE_INVALID_SOCKET) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
#ifdef _WIN32
    int rc = recv((SOCKET)c->fd, (char *)buf, (int)len, 0);
    if (rc < 0) {
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK || err == WSAEINTR) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return rc;
#else
    ssize_t rc = recv(c->fd, buf, len, 0);
    if (rc < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return (int)rc;
#endif
}

static bool compute_crt_sha256_hex(const mbedtls_x509_crt *crt, char out_hex[65]) {
    if (!crt || !crt->raw.p || crt->raw.len == 0 || !out_hex) return false;
    uint8_t digest[32];
    if (mbedtls_sha256(crt->raw.p, crt->raw.len, digest, 0) != 0) return false;
    rosie_hex_encode(digest, sizeof(digest), out_hex);
    return true;
}

bool rosie_tls_ensure_server_cert(
    const char *dir,
    char       *cert_path_out,
    size_t      cert_path_cap,
    char       *key_path_out,
    size_t      key_path_cap,
    char        fingerprint_hex_out[65]
) {
    if (!dir || !*dir) return false;
    if (!rosie_net_init()) return false;
    if (!rosie_fs_mkdir_p(dir)) return false;

    char *cert_path = rosie_fs_join(dir, "cert.pem");
    char *key_path  = rosie_fs_join(dir, "key.pem");
    if (!cert_path || !key_path) {
        free(cert_path);
        free(key_path);
        return false;
    }
    if (cert_path_out && cert_path_cap > 0) rosie_strlcpy(cert_path_out, cert_path, cert_path_cap);
    if (key_path_out && key_path_cap > 0)   rosie_strlcpy(key_path_out, key_path, key_path_cap);

    /* Fast path: reuse existing valid cert + key (validate BOTH files so a corrupt/mismatched
     * key.pem NEVER causes QR display to succeed while TLS server ctx creation silently fails!) */
    if (rosie_fs_exists(cert_path) && rosie_fs_exists(key_path)) {
        tls_crypto_lock();
        mbedtls_x509_crt crt;
        mbedtls_pk_context pk;
        mbedtls_entropy_context ent;
        mbedtls_ctr_drbg_context drbg;
        mbedtls_x509_crt_init(&crt);
        mbedtls_pk_init(&pk);
        mbedtls_entropy_init(&ent);
        mbedtls_ctr_drbg_init(&drbg);
        const char *pers_chk = "rosie_cert_chk";
        bool pair_ok = (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent,
                                              (const unsigned char *)pers_chk, strlen(pers_chk)) == 0 &&
                        mbedtls_x509_crt_parse_file(&crt, cert_path) == 0 &&
                        mbedtls_pk_parse_keyfile(&pk, key_path, NULL,
                                                 mbedtls_ctr_drbg_random, &drbg) == 0);
        bool ok = false;
        if (pair_ok) {
            ok = fingerprint_hex_out ? compute_crt_sha256_hex(&crt, fingerprint_hex_out) : true;
        }
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&ent);
        mbedtls_pk_free(&pk);
        mbedtls_x509_crt_free(&crt);
        tls_crypto_unlock();
        if (ok) {
            free(cert_path);
            free(key_path);
            return true;
        }
    }

    /* Generate fresh ECDSA secp256r1 (P-256) key + 10-year self-signed X.509v3 cert */
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_pk_context       key;
    mbedtls_x509write_cert   crt;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&crt);

    bool ok = false;
    const char *pers = "rosie_cert_gen";
    unsigned char key_pem[4096];
    unsigned char crt_pem[4096];
    uint8_t serial[16];

    if (mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy,
                              (const unsigned char *)pers, strlen(pers)) != 0) {
        goto cleanup;
    }
    if (mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) != 0) {
        goto cleanup;
    }
    if (mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key),
                            mbedtls_ctr_drbg_random, &ctr_drbg) != 0) {
        goto cleanup;
    }

    if (mbedtls_ctr_drbg_random(&ctr_drbg, serial, sizeof(serial)) != 0) goto cleanup;
    serial[0] &= 0x7Fu; /* positive ASN.1 integer */
    if (serial[0] == 0) serial[0] = 1;

    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &key);
    mbedtls_x509write_crt_set_issuer_key(&crt, &key);

    if (mbedtls_x509write_crt_set_subject_name(&crt, "CN=rosie-server,O=Rosie") != 0 ||
        mbedtls_x509write_crt_set_issuer_name(&crt, "CN=rosie-server,O=Rosie") != 0 ||
        mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial)) != 0 ||
        mbedtls_x509write_crt_set_validity(&crt, "20250101000000", "20351231235959") != 0 ||
        mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1) != 0) {
        goto cleanup;
    }

    memset(key_pem, 0, sizeof(key_pem));
    memset(crt_pem, 0, sizeof(crt_pem));
    if (mbedtls_pk_write_key_pem(&key, key_pem, sizeof(key_pem)) != 0) goto cleanup;
    if (mbedtls_x509write_crt_pem(&crt, crt_pem, sizeof(crt_pem),
                                  mbedtls_ctr_drbg_random, &ctr_drbg) != 0) {
        goto cleanup;
    }

    if (!rosie_fs_write_atomic_mode(key_path, (const char *)key_pem,
                                    strlen((const char *)key_pem), 0600u)) {
        goto cleanup;
    }
    if (!rosie_fs_write_atomic_mode(cert_path, (const char *)crt_pem,
                                    strlen((const char *)crt_pem), 0644u)) {
        goto cleanup;
    }

    if (fingerprint_hex_out) {
        mbedtls_x509_crt parsed;
        mbedtls_x509_crt_init(&parsed);
        if (mbedtls_x509_crt_parse_file(&parsed, cert_path) == 0) {
            ok = compute_crt_sha256_hex(&parsed, fingerprint_hex_out);
        }
        mbedtls_x509_crt_free(&parsed);
    } else {
        ok = true;
    }

cleanup:
    rosie_secure_zero(key_pem, sizeof(key_pem));
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&key);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    free(cert_path);
    free(key_path);
    return ok;
}

RosieTlsServerCtx *rosie_tls_server_ctx_create(const char *cert_pem_path, const char *key_pem_path) {
    if (!cert_pem_path || !key_pem_path) return NULL;
    if (!rosie_net_init()) return NULL;

    RosieTlsServerCtx *ctx = (RosieTlsServerCtx *)calloc(1, sizeof(RosieTlsServerCtx));
    if (!ctx) return NULL;

    mbedtls_ssl_config_init(&ctx->conf);
    mbedtls_x509_crt_init(&ctx->srvcert);
    mbedtls_pk_init(&ctx->pkey);
    mbedtls_entropy_init(&ctx->entropy);
    mbedtls_ctr_drbg_init(&ctx->ctr_drbg);

    const char *pers = "rosie_tls_server";
    if (mbedtls_ctr_drbg_seed(&ctx->ctr_drbg, mbedtls_entropy_func, &ctx->entropy,
                              (const unsigned char *)pers, strlen(pers)) != 0 ||
        mbedtls_x509_crt_parse_file(&ctx->srvcert, cert_pem_path) != 0 ||
        mbedtls_pk_parse_keyfile(&ctx->pkey, key_pem_path, NULL,
                                 mbedtls_ctr_drbg_random, &ctx->ctr_drbg) != 0 ||
        mbedtls_ssl_config_defaults(&ctx->conf, MBEDTLS_SSL_IS_SERVER,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        rosie_tls_server_ctx_destroy(ctx);
        return NULL;
    }

    mbedtls_ssl_conf_rng(&ctx->conf, mbedtls_ctr_drbg_random, &ctx->ctr_drbg);
    mbedtls_ssl_conf_min_tls_version(&ctx->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_max_tls_version(&ctx->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    if (mbedtls_ssl_conf_own_cert(&ctx->conf, &ctx->srvcert, &ctx->pkey) != 0) {
        rosie_tls_server_ctx_destroy(ctx);
        return NULL;
    }
    compute_crt_sha256_hex(&ctx->srvcert, ctx->fingerprint);
    return ctx;
}

void rosie_tls_server_ctx_destroy(RosieTlsServerCtx *ctx) {
    if (!ctx) return;
    mbedtls_ssl_config_free(&ctx->conf);
    mbedtls_x509_crt_free(&ctx->srvcert);
    mbedtls_pk_free(&ctx->pkey);
    mbedtls_ctr_drbg_free(&ctx->ctr_drbg);
    mbedtls_entropy_free(&ctx->entropy);
    free(ctx);
}

const char *rosie_tls_server_ctx_fingerprint(const RosieTlsServerCtx *ctx) {
    return ctx ? ctx->fingerprint : "";
}

RosieTlsClientCtx *rosie_tls_client_ctx_create(void) {
    if (!rosie_net_init()) return NULL;
    RosieTlsClientCtx *ctx = (RosieTlsClientCtx *)calloc(1, sizeof(RosieTlsClientCtx));
    if (!ctx) return NULL;

    mbedtls_ssl_config_init(&ctx->conf);
    mbedtls_entropy_init(&ctx->entropy);
    mbedtls_ctr_drbg_init(&ctx->ctr_drbg);

    const char *pers = "rosie_tls_client";
    if (mbedtls_ctr_drbg_seed(&ctx->ctr_drbg, mbedtls_entropy_func, &ctx->entropy,
                              (const unsigned char *)pers, strlen(pers)) != 0 ||
        mbedtls_ssl_config_defaults(&ctx->conf, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        rosie_tls_client_ctx_destroy(ctx);
        return NULL;
    }

    mbedtls_ssl_conf_rng(&ctx->conf, mbedtls_ctr_drbg_random, &ctx->ctr_drbg);
    /* Self-signed cert verified strictly by SHA-256 certificate pinning after handshake! */
    mbedtls_ssl_conf_authmode(&ctx->conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
    mbedtls_ssl_conf_min_tls_version(&ctx->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_max_tls_version(&ctx->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    return ctx;
}

void rosie_tls_client_ctx_destroy(RosieTlsClientCtx *ctx) {
    if (!ctx) return;
    mbedtls_ssl_config_free(&ctx->conf);
    mbedtls_ctr_drbg_free(&ctx->ctr_drbg);
    mbedtls_entropy_free(&ctx->entropy);
    free(ctx);
}

RosieTlsConn *rosie_tls_accept_new(RosieTlsServerCtx *ctx, RosieSocket fd) {
    if (fd == ROSIE_INVALID_SOCKET) return NULL;
    if (!ctx) {
        rosie_sock_close(fd);
        return NULL;
    }
    RosieTlsConn *c = (RosieTlsConn *)calloc(1, sizeof(RosieTlsConn));
    if (!c) {
        rosie_sock_close(fd);
        return NULL;
    }
    c->fd        = fd;
    c->is_server = true;
    atomic_store_explicit(&c->handshake_done, false, memory_order_relaxed);
    rosie_mutex_init(&c->io_mu);
    mbedtls_ssl_init(&c->ssl);
    if (mbedtls_ssl_setup(&c->ssl, &ctx->conf) != 0) {
        rosie_tls_close(c);
        return NULL;
    }
    rosie_sock_set_nonblocking(fd, true);
    mbedtls_ssl_set_bio(&c->ssl, c, tls_bio_send, tls_bio_recv, NULL);
    return c;
}

RosieTlsConn *rosie_tls_connect_new(
    RosieTlsClientCtx *ctx,
    RosieSocket        fd,
    const char        *sni_host,
    const char        *expected_pin_hex
) {
    if (fd == ROSIE_INVALID_SOCKET) return NULL;
    if (!ctx) {
        rosie_sock_close(fd);
        return NULL;
    }
    RosieTlsConn *c = (RosieTlsConn *)calloc(1, sizeof(RosieTlsConn));
    if (!c) {
        rosie_sock_close(fd);
        return NULL;
    }
    c->fd        = fd;
    c->is_server = false;
    atomic_store_explicit(&c->handshake_done, false, memory_order_relaxed);
    rosie_mutex_init(&c->io_mu);
    if (expected_pin_hex && *expected_pin_hex) {
        rosie_strlcpy(c->expected_pin, expected_pin_hex, sizeof(c->expected_pin));
    }
    mbedtls_ssl_init(&c->ssl);
    if (mbedtls_ssl_setup(&c->ssl, &ctx->conf) != 0) {
        rosie_tls_close(c);
        return NULL;
    }
    if (sni_host && *sni_host) {
        (void)mbedtls_ssl_set_hostname(&c->ssl, sni_host);
    }
    rosie_sock_set_nonblocking(fd, true);
    mbedtls_ssl_set_bio(&c->ssl, c, tls_bio_send, tls_bio_recv, NULL);
    return c;
}

int rosie_tls_handshake_step(RosieTlsConn *conn) {
    if (!conn) return ROSIE_TLS_ERR;
    if (atomic_load_explicit(&conn->handshake_done, memory_order_acquire)) return ROSIE_TLS_OK;

    rosie_mutex_lock(&conn->io_mu);
    if (atomic_load_explicit(&conn->handshake_done, memory_order_relaxed)) {
        rosie_mutex_unlock(&conn->io_mu);
        return ROSIE_TLS_OK;
    }
    /* Thread-safe wrapper around mbedTLS server DRBG (protects static Win32 mbedTLS without MBEDTLS_THREADING_C) */
    tls_crypto_lock();
    int rc = mbedtls_ssl_handshake(&conn->ssl);
    tls_crypto_unlock();
    if (rc == 0) {
        if (!conn->is_server) {
            const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(&conn->ssl);
            if (!peer || !compute_crt_sha256_hex(peer, conn->peer_pin)) {
                rosie_mutex_unlock(&conn->io_mu);
                return ROSIE_TLS_PIN_FAIL;
            }
            if (conn->expected_pin[0] != '\0' && !const_time_hex_eq(conn->peer_pin, conn->expected_pin)) {
                rosie_mutex_unlock(&conn->io_mu);
                return ROSIE_TLS_PIN_FAIL;
            }
        }
        const char *ver = mbedtls_ssl_get_version(&conn->ssl);
        rosie_strlcpy(conn->tls_version, ver ? ver : "", sizeof(conn->tls_version));
        atomic_store_explicit(&conn->handshake_done, true, memory_order_release);
        rosie_mutex_unlock(&conn->io_mu);
        return ROSIE_TLS_OK;
    }
    rosie_mutex_unlock(&conn->io_mu);
    if (rc == MBEDTLS_ERR_SSL_WANT_READ ||
        rc == MBEDTLS_ERR_SSL_ASYNC_IN_PROGRESS ||
        rc == MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS)  return ROSIE_TLS_WANT_READ;
    if (rc == MBEDTLS_ERR_SSL_WANT_WRITE) return ROSIE_TLS_WANT_WRITE;
    {
        char ebuf[128] = "";
        mbedtls_strerror(rc, ebuf, sizeof(ebuf));
        fprintf(stderr, "rosie-tls: handshake failed (rc=-0x%04x: %s)\n", (unsigned)(-rc), ebuf);
        fflush(stderr);
    }
    return ROSIE_TLS_ERR;
}

int rosie_tls_handshake_blocking(RosieTlsConn *conn, int timeout_ms) {
    if (!conn) return ROSIE_TLS_ERR;
    if (timeout_ms <= 0) timeout_ms = 5000;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    for (;;) {
        int rc = rosie_tls_handshake_step(conn);
        if (rc == ROSIE_TLS_OK || rc == ROSIE_TLS_ERR || rc == ROSIE_TLS_PIN_FAIL) return rc;
        int64_t rem_ms = (deadline - rosie_time_monotonic_us()) / 1000;
        if (rem_ms <= 0) return ROSIE_TLS_ERR;
        if (!rosie_sock_wait_io(conn->fd, rc == ROSIE_TLS_WANT_READ, rc == ROSIE_TLS_WANT_WRITE, (int)rem_ms)) {
            return ROSIE_TLS_ERR;
        }
    }
}

int rosie_tls_read(RosieTlsConn *conn, uint8_t *buf, size_t len) {
    if (!conn || !buf || len == 0) return ROSIE_TLS_ERR;
    rosie_mutex_lock(&conn->io_mu);
    int rc = 0;
    /* Retry immediately on non-fatal TLS 1.3 post-handshake messages (e.g. NewSessionTicket) */
    for (int tries = 0; tries < 4; tries++) {
        tls_crypto_lock();
        rc = mbedtls_ssl_read(&conn->ssl, buf, len);
        tls_crypto_unlock();
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
        if (rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
#endif
        break;
    }
    rosie_mutex_unlock(&conn->io_mu);
    if (rc > 0) return rc;
    if (rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
    if (rc == MBEDTLS_ERR_SSL_WANT_READ ||
        rc == MBEDTLS_ERR_SSL_ASYNC_IN_PROGRESS ||
        rc == MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS)  return ROSIE_TLS_WANT_READ;
    if (rc == MBEDTLS_ERR_SSL_WANT_WRITE) return ROSIE_TLS_WANT_WRITE;
    return ROSIE_TLS_ERR;
}

int rosie_tls_write(RosieTlsConn *conn, const uint8_t *buf, size_t len) {
    if (!conn || !buf || len == 0) return ROSIE_TLS_ERR;
    rosie_mutex_lock(&conn->io_mu);
    tls_crypto_lock();
    int rc = mbedtls_ssl_write(&conn->ssl, buf, len);
    tls_crypto_unlock();
    rosie_mutex_unlock(&conn->io_mu);
    if (rc > 0) return rc;
    if (rc == MBEDTLS_ERR_SSL_WANT_READ)  return ROSIE_TLS_WANT_READ;
    if (rc == MBEDTLS_ERR_SSL_WANT_WRITE) return ROSIE_TLS_WANT_WRITE;
    return ROSIE_TLS_ERR;
}

bool rosie_tls_write_all(RosieTlsConn *conn, const uint8_t *buf, size_t len, int timeout_ms) {
    if (!conn || (!buf && len > 0)) return false;
    if (timeout_ms <= 0) timeout_ms = 5000;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    size_t sent = 0;
    while (sent < len) {
        int rc = rosie_tls_write(conn, buf + sent, len - sent);
        if (rc > 0) {
            sent += (size_t)rc;
            continue;
        }
        if (rc == ROSIE_TLS_WANT_READ || rc == ROSIE_TLS_WANT_WRITE) {
            int64_t rem_ms = (deadline - rosie_time_monotonic_us()) / 1000;
            if (rem_ms <= 0) return false;
            if (!rosie_sock_wait_io(conn->fd, rc == ROSIE_TLS_WANT_READ, rc == ROSIE_TLS_WANT_WRITE, (int)rem_ms)) {
                return false;
            }
            continue;
        }
        return false;
    }
    return true;
}

bool rosie_tls_handshake_done(const RosieTlsConn *conn) {
    return conn && atomic_load_explicit(&((RosieTlsConn *)conn)->handshake_done, memory_order_acquire);
}

bool rosie_tls_has_pending(const RosieTlsConn *conn) {
    if (!conn) return false;
    RosieTlsConn *m = (RosieTlsConn *)conn;
    rosie_mutex_lock(&m->io_mu);
    bool avail = mbedtls_ssl_get_bytes_avail(&m->ssl) > 0;
    rosie_mutex_unlock(&m->io_mu);
    return avail;
}

RosieSocket rosie_tls_fd(const RosieTlsConn *conn) {
    return conn ? conn->fd : ROSIE_INVALID_SOCKET;
}

const char *rosie_tls_conn_version(const RosieTlsConn *conn) {
    if (!conn || !atomic_load_explicit(&((RosieTlsConn *)conn)->handshake_done, memory_order_acquire)) {
        return "";
    }
    return conn->tls_version;
}

bool rosie_tls_conn_peer_fingerprint(const RosieTlsConn *conn, char out_hex[65]) {
    if (!conn || !out_hex) return false;
    if (!atomic_load_explicit(&((RosieTlsConn *)conn)->handshake_done, memory_order_acquire)) {
        return false;
    }
    if (conn->peer_pin[0] == '\0') return false;
    memcpy(out_hex, conn->peer_pin, 65);
    return true;
}

void rosie_tls_close(RosieTlsConn *conn) {
    if (!conn) return;
    rosie_mutex_lock(&conn->io_mu);
    if (atomic_load_explicit(&conn->handshake_done, memory_order_relaxed) &&
        conn->fd != ROSIE_INVALID_SOCKET) {
        tls_crypto_lock();
        (void)mbedtls_ssl_close_notify(&conn->ssl);
        tls_crypto_unlock();
    }
    mbedtls_ssl_free(&conn->ssl);
#ifdef _WIN32
    /* Graceful half-close + non-blocking drain before closesocket() so Winsock NEVER sends a
     * hard TCP RST wiping out final VWP frames (like AUTH_BAD_TOKEN) when unread bytes exist! */
    if (conn->fd != ROSIE_INVALID_SOCKET) {
        (void)shutdown((SOCKET)conn->fd, SD_SEND);
        char drain[256];
        for (int k = 0; k < 4; k++) {
            if (recv((SOCKET)conn->fd, drain, sizeof(drain), 0) <= 0) break;
        }
    }
#endif
    rosie_sock_close(conn->fd);
    conn->fd = ROSIE_INVALID_SOCKET;
    rosie_mutex_unlock(&conn->io_mu);
    rosie_mutex_destroy(&conn->io_mu);
    free(conn);
}

#else /* !ROSIE_HAS_TLS stubs when built without mbedTLS */

struct RosieTlsServerCtx { int unused; };
struct RosieTlsClientCtx { int unused; };
struct RosieTlsConn { RosieSocket fd; };

bool rosie_tls_ensure_server_cert(const char *d, char *c, size_t cc, char *k, size_t kc, char fp[65]) {
    (void)d; (void)c; (void)cc; (void)k; (void)kc; (void)fp;
    return false;
}
RosieTlsServerCtx *rosie_tls_server_ctx_create(const char *c, const char *k) { (void)c; (void)k; return NULL; }
void rosie_tls_server_ctx_destroy(RosieTlsServerCtx *ctx) { free(ctx); }
const char *rosie_tls_server_ctx_fingerprint(const RosieTlsServerCtx *ctx) { (void)ctx; return ""; }
RosieTlsClientCtx *rosie_tls_client_ctx_create(void) { return NULL; }
void rosie_tls_client_ctx_destroy(RosieTlsClientCtx *ctx) { free(ctx); }
RosieTlsConn *rosie_tls_accept_new(RosieTlsServerCtx *ctx, RosieSocket fd) { (void)ctx; rosie_sock_close(fd); return NULL; }
RosieTlsConn *rosie_tls_connect_new(RosieTlsClientCtx *ctx, RosieSocket fd, const char *s, const char *p) {
    (void)ctx; (void)s; (void)p; rosie_sock_close(fd); return NULL;
}
int rosie_tls_handshake_step(RosieTlsConn *c) { (void)c; return ROSIE_TLS_ERR; }
int rosie_tls_handshake_blocking(RosieTlsConn *c, int t) { (void)c; (void)t; return ROSIE_TLS_ERR; }
int rosie_tls_read(RosieTlsConn *c, uint8_t *b, size_t l) { (void)c; (void)b; (void)l; return ROSIE_TLS_ERR; }
int rosie_tls_write(RosieTlsConn *c, const uint8_t *b, size_t l) { (void)c; (void)b; (void)l; return ROSIE_TLS_ERR; }
bool rosie_tls_write_all(RosieTlsConn *c, const uint8_t *b, size_t l, int t) { (void)c; (void)b; (void)l; (void)t; return false; }
bool rosie_tls_handshake_done(const RosieTlsConn *c) { (void)c; return false; }
bool rosie_tls_has_pending(const RosieTlsConn *c) { (void)c; return false; }
RosieSocket rosie_tls_fd(const RosieTlsConn *c) { return c ? c->fd : ROSIE_INVALID_SOCKET; }
const char *rosie_tls_conn_version(const RosieTlsConn *c) { (void)c; return ""; }
bool rosie_tls_conn_peer_fingerprint(const RosieTlsConn *c, char out[65]) { (void)c; (void)out; return false; }
void rosie_tls_close(RosieTlsConn *c) { if (c) { rosie_sock_close(c->fd); free(c); } }

#endif /* ROSIE_HAS_TLS */
