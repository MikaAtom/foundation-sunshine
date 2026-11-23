/**
 * @file src/streaming/lan_peer.h
 * @brief Whether a video peer is on the local network, for `video_pacing_lan_exempt`.
 *
 * Header only and free of host dependencies (addresses as plain integers and bytes), so the rule has its own unit test.
 *
 * Frame pacing protects small router and Wi-Fi queues on the path from line-rate bursts. A peer on the host's own LAN
 * may not need it, and pacing a large frame there only adds latency. LAN means:
 * - loopback (127.0.0.0/8, ::1);
 * - RFC 1918 private IPv4 (10/8, 172.16/12, 192.168/16) and IPv6 unique local (fc00::/7);
 * - link-local (169.254/16, fe80::/10);
 * - a public address in the host's own subnet, approximated as the same /24 (IPv4) or /64 (IPv6) as the address the
 *   session is bound to.
 * Carrier-grade NAT space (100.64.0.0/10, used by Tailscale and other overlays) is not LAN: those paths usually cross
 * the internet and keep pacing.
 */
#pragma once

#include <array>
#include <cstdint>

namespace streaming {

  using ipv6_bytes_t = std::array<unsigned char, 16>;

  /**
   * @brief Whether an IPv4 peer is a LAN peer.
   * @param peer The client address (host byte order, e.g. 192.168.1.2 = 0xC0A80102).
   * @param local The host address of the session (host byte order); 0 when unknown.
   */
  constexpr bool
  is_lan_ipv4_peer(std::uint32_t peer, std::uint32_t local) noexcept {
    const auto in = [peer](std::uint32_t network, int prefix) {
      const std::uint32_t mask = prefix == 0 ? 0u : ~std::uint32_t { 0 } << (32 - prefix);
      return (peer & mask) == (network & mask);
    };
    if (in(0x7F000000u, 8) ||  // 127.0.0.0/8 loopback
        in(0x0A000000u, 8) ||  // 10.0.0.0/8
        in(0xAC100000u, 12) ||  // 172.16.0.0/12
        in(0xC0A80000u, 16) ||  // 192.168.0.0/16
        in(0xA9FE0000u, 16)) {  // 169.254.0.0/16 link-local
      return true;
    }
    return local != 0 && (peer & 0xFFFFFF00u) == (local & 0xFFFFFF00u);  // same /24
  }

  /**
   * @brief Whether an IPv6 peer (not v4-mapped; unmap those first) is a LAN peer.
   * @param peer The client address.
   * @param local The host address of the session, or nullptr when unknown or unspecified.
   */
  constexpr bool
  is_lan_ipv6_peer(const ipv6_bytes_t &peer, const ipv6_bytes_t *local) noexcept {
    bool loopback = peer[15] == 1;
    for (int i = 0; i < 15 && loopback; ++i) loopback = peer[i] == 0;
    if (loopback) return true;  // ::1
    if ((peer[0] & 0xFE) == 0xFC) return true;  // fc00::/7 unique local
    if (peer[0] == 0xFE && (peer[1] & 0xC0) == 0x80) return true;  // fe80::/10 link-local
    if (!local) return false;
    for (int i = 0; i < 8; ++i) {  // same /64
      if (peer[i] != (*local)[i]) return false;
    }
    return true;
  }

}  // namespace streaming
