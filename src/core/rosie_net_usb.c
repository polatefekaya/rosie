/* Pure C17 Universal Wired USB-NCM / RNDIS Network Classifier & Discovery implementation. */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "core/rosie_net_usb.h"
#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#endif

static bool str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0u;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool str_starts_ci(const char *s, const char *prefix) {
    if (!s || !prefix) return false;
    while (*prefix) {
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return false;
        s++;
        prefix++;
    }
    return true;
}

static bool is_excluded_iface(const char *name) {
    if (!name || !*name) return true;
    if (str_starts_ci(name, "lo") ||
        str_starts_ci(name, "tun") ||
        str_starts_ci(name, "tap") ||
        str_starts_ci(name, "wg") ||
        str_starts_ci(name, "tailscale") ||
        str_starts_ci(name, "utun") ||
        str_starts_ci(name, "docker") ||
        str_starts_ci(name, "veth") ||
        str_starts_ci(name, "virbr") ||
        str_starts_ci(name, "br-") ||
        str_starts_ci(name, "rmnet") ||
        str_starts_ci(name, "wwan") ||
        str_starts_ci(name, "wlan") ||
        str_starts_ci(name, "wlp")) {
        return true;
    }
    return false;
}

bool rosie_net_iface_is_usb(const char *iface_name, const char *desc_opt) {
    if (iface_name && *iface_name) {
        if (is_excluded_iface(iface_name)) return false;
        /* Direct Linux / Android / BSD USB gadget names */
        if (str_starts_ci(iface_name, "usb") ||
            str_starts_ci(iface_name, "rndis") ||
            str_starts_ci(iface_name, "ncm") ||
            str_starts_ci(iface_name, "cdc_")) {
            return true;
        }
        /* systemd predictable USB ethernet: enp<bus>s<slot>f<fn>u<port> (e.g. enp0s20f0u2, enp5s0u1c2) */
        if (str_starts_ci(iface_name, "enp")) {
            for (const char *p = iface_name + 3; *p; p++) {
                if ((*p == 'u' || *p == 'U') && isdigit((unsigned char)p[1])) {
                    return true;
                }
            }
        }
    }
    if (desc_opt && *desc_opt) {
        if (str_contains_ci(desc_opt, "virtualbox") ||
            str_contains_ci(desc_opt, "vmware") ||
            str_contains_ci(desc_opt, "hyper-v") ||
            str_contains_ci(desc_opt, "tailscale") ||
            str_contains_ci(desc_opt, "wireguard") ||
            str_contains_ci(desc_opt, "wi-fi") ||
            str_contains_ci(desc_opt, "wireless")) {
            return false;
        }
        if (str_contains_ci(desc_opt, "rndis") ||
            str_contains_ci(desc_opt, "remote ndis") ||
            str_contains_ci(desc_opt, "usb ncm") ||
            str_contains_ci(desc_opt, "usb ethernet") ||
            str_contains_ci(desc_opt, "android usb") ||
            str_contains_ci(desc_opt, "apple mobile device ethernet") ||
            str_contains_ci(desc_opt, "iphone usb") ||
            str_contains_ci(desc_opt, "ipad usb")) {
            return true;
        }
    }
    return false;
}

bool rosie_net_ipv4_is_usb_subnet(const char *ipv4) {
    if (!ipv4 || !*ipv4) return false;
    unsigned a = 0, b = 0, c = 0, d = 0;
    char extra = 0;
    if (sscanf(ipv4, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4) return false;
    if (a > 255u || b > 255u || c > 255u || d > 255u) return false;
    if (a == 192u && b == 168u && (c == 42u || c == 137u)) return true;
    if (a == 172u && b == 20u  && c == 10u)                return true;
    if (a == 10u  && b == 42u)                             return true;
    return false;
}

bool rosie_net_should_switch_path(RosieUdpPathTier cur,
                                  RosieUdpPathTier cand,
                                  int64_t          now_us,
                                  int64_t          last_cur_us,
                                  int64_t          sticky_hold_us) {
    if (cand > cur) return true;
    if (cand == cur) return true;
    int64_t hold = (sticky_hold_us > 0LL) ? sticky_hold_us : 3000000LL;
    if (last_cur_us <= 0LL || now_us < last_cur_us) return false;
    return (now_us - last_cur_us) >= hold;
}

const char *rosie_net_path_tier_label(RosieUdpPathTier tier) {
    switch (tier) {
    case ROSIE_UDP_PATH_USB: return "USB-UDP";
    case ROSIE_UDP_PATH_LAN: return "LAN-UDP";
    case ROSIE_UDP_PATH_WAN:
    default:                 return "TS-UDP";
    }
}

bool rosie_net_host_usb_ipv4(char *out, size_t cap) {
    if (!out || cap < 8u) return false;
    out[0] = '\0';

#ifdef _WIN32
    typedef ULONG (WINAPI *FnGetAdaptersAddresses)(ULONG, ULONG, PVOID, PIP_ADAPTER_ADDRESSES, PULONG);
    HMODULE mod = LoadLibraryA("iphlpapi.dll");
    if (!mod) return false;
    FnGetAdaptersAddresses pGet = NULL;
    FARPROC fp = GetProcAddress(mod, "GetAdaptersAddresses");
    memcpy(&pGet, &fp, sizeof(pGet));
    if (!pGet) { FreeLibrary(mod); return false; }

    ULONG sz = 16384u;
    IP_ADAPTER_ADDRESSES *buf = (IP_ADAPTER_ADDRESSES *)malloc(sz);
    if (!buf) { FreeLibrary(mod); return false; }
    if (pGet(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
             NULL, buf, &sz) == ERROR_BUFFER_OVERFLOW) {
        free(buf);
        buf = (IP_ADAPTER_ADDRESSES *)malloc(sz);
        if (!buf) { FreeLibrary(mod); return false; }
    }
    bool found = false;
    if (pGet(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
             NULL, buf, &sz) == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *ad = buf; ad && !found; ad = ad->Next) {
            if (ad->OperStatus != IfOperStatusUp) continue;
            char desc[256] = "";
            if (ad->Description) {
                WideCharToMultiByte(CP_UTF8, 0, ad->Description, -1, desc, (int)sizeof(desc), NULL, NULL);
            }
            char fname[128] = "";
            if (ad->FriendlyName) {
                WideCharToMultiByte(CP_UTF8, 0, ad->FriendlyName, -1, fname, (int)sizeof(fname), NULL, NULL);
            }
            bool usb_match = rosie_net_iface_is_usb(fname, desc);
            for (IP_ADAPTER_UNICAST_ADDRESS *ua = ad->FirstUnicastAddress; ua; ua = ua->Next) {
                if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
                struct sockaddr_in *sin = (struct sockaddr_in *)ua->Address.lpSockaddr;
                char ip[64] = "";
                if (!inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip))) continue;
                if (strcmp(ip, "127.0.0.1") == 0) continue;
                if (usb_match) {
                    rosie_strlcpy(out, ip, cap);
                    found = true;
                    break;
                }
            }
        }
    }
    free(buf);
    FreeLibrary(mod);
    return found;
#else
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0 || !ifap) return false;
    bool found = false;
    for (struct ifaddrs *ifa = ifap; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
        if (!rosie_net_iface_is_usb(ifa->ifa_name, NULL)) continue;
        struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
        char ip[64] = "";
        if (!inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip))) continue;
        if (strcmp(ip, "127.0.0.1") == 0) continue;
        rosie_strlcpy(out, ip, cap);
        found = true;
        break;
    }
    freeifaddrs(ifap);
    return found;
#endif
}
