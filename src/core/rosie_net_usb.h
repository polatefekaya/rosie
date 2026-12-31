/* Pure C17 Universal Wired USB-NCM / RNDIS Network Classifier & Discovery (`src/core/rosie_net_usb.{h,c}`).
 *
 * Works identically across Linux (`usb0`, `rndis0`, `enp*u*`), Windows (`USB NCM`, `RNDIS`, `Apple Mobile Device Ethernet`),
 * macOS (`iPhone USB`, `iPad USB`), and Android (`rndis0`, `ncm0`, `usb0`) with ZERO ADB or root requirements!
 *
 * Enforces the 3-tier transport hierarchy:
 *   USB-UDP (2) > LAN-UDP (1) > WAN/Tailscale-UDP (0)
 */
#ifndef ROSIE_CORE_NET_USB_H
#define ROSIE_CORE_NET_USB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_UDP_PATH_WAN = 0, /* Tailscale / Internet / CGNAT relay */
    ROSIE_UDP_PATH_LAN = 1, /* Direct RFC 1918 Wi-Fi / Ethernet LAN */
    ROSIE_UDP_PATH_USB = 2, /* Direct Wired USB-NCM / RNDIS cable (<0.3 ms!) */
} RosieUdpPathTier;

/* Returns true if an OS interface name or human adapter description represents a USB tethered NIC
 * (e.g. Linux "usb0"/"rndis0"/"enp0s20f0u2", Android "ncm0"/"rndis0", Windows "Remote NDIS"/"USB NCM",
 * macOS "iPad USB"/"iPhone USB"). Rejects VPNs (tun/wg/tailscale), Docker/VM bridges, and loopback. */
bool rosie_net_iface_is_usb(const char *iface_name, const char *desc_opt);

/* Returns true if `ipv4` belongs to a known standard USB tethering subnet
 * (Android 192.168.42.x, Windows ICS 192.168.137.x, iOS/iPadOS 172.20.10.x, Linux NM 10.42.x.x). */
bool rosie_net_ipv4_is_usb_subnet(const char *ipv4);

/* Strict 3-tier promotion/sticky-hold policy:
 *  - Upgrades immediately whenever `cand > cur` (e.g. WAN -> LAN -> USB).
 *  - Refuses downgrade while higher tier was active within `sticky_hold_us` (default 3,000,000 us). */
bool rosie_net_should_switch_path(RosieUdpPathTier cur,
                                  RosieUdpPathTier cand,
                                  int64_t          now_us,
                                  int64_t          last_cur_us,
                                  int64_t          sticky_hold_us);

/* Human-readable transport tier badge ("USB-UDP", "LAN-UDP", "TS-UDP"). */
const char *rosie_net_path_tier_label(RosieUdpPathTier tier);

/* Discover an active host USB-tethered IPv4 address (Linux/macOS `getifaddrs`, Windows `iphlpapi.dll`).
 * Writes NUL-terminated IPv4 into `out` and returns true if found; sets `out[0] = '\0'` and returns false otherwise. */
bool rosie_net_host_usb_ipv4(char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_NET_USB_H */
