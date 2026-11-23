/**
 * @file src/streaming/lan_peer.h
 * @brief Whether a video peer is on the local network, for `video_pacing_lan_exempt`.
 *
 * Header only and free of host dependencies (addresses as plain integers and bytes), so the rule has its own unit test.
 *
 * Frame pacing protects small router and Wi-Fi queues on the path from line-rate bursts. A peer on the host's own LAN
 * may not need it, and pacing a large frame there only adds latency. Loopback (127.0.0.0/8, ::1) is always LAN. Beyond
 * that:
 * - with `video_pacing_lan_cidrs` set (comma-separated IPv4/IPv6 CIDRs such as `192.168.31.0/24`), only peers inside
 *   one of those networks are LAN. This is the precise rule: VPN peers that use private space too (a WireGuard peer at
 *   10.10.2.1, a Tailscale peer at fd7a:115c:a1e0::/48) stay paced;
 * - without it, the private ranges are: RFC 1918 IPv4 (10/8, 172.16/12, 192.168/16), IPv6 unique local (fc00::/7)
 *   except Tailscale's fd7a:115c:a1e0::/48, and link-local (169.254/16, fe80::/10). Carrier-grade NAT space
 *   (100.64.0.0/10, used by Tailscale and other overlays) is not LAN: those paths usually cross the internet.
 * An IPv4-mapped IPv6 peer (::ffff:a.b.c.d) is judged by its IPv4 address.
 *
 * The rule looks at the peer address only, which is fixed when the session starts: no host-side address is needed.
 */
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace streaming {

  using ipv6_bytes_t = std::array<unsigned char, 16>;

  /// An IPv4 or IPv6 network (address and prefix length). IPv4 networks use the first 4 bytes of `address`.
  struct ip_cidr_t {
    bool v6 = false;
    ipv6_bytes_t address {};
    int prefix = 0;

    friend constexpr bool
    operator==(const ip_cidr_t &, const ip_cidr_t &) = default;
  };

  namespace lan_peer_detail {
    constexpr std::string_view
    trim(std::string_view text) noexcept {
      while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
      while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
      return text;
    }

    /// A decimal number of at most `max_digits` digits, no sign.
    constexpr std::optional<std::uint32_t>
    parse_decimal(std::string_view text, std::size_t max_digits) noexcept {
      if (text.empty() || text.size() > max_digits) return std::nullopt;
      std::uint32_t value = 0;
      for (const char c : text) {
        if (c < '0' || c > '9') return std::nullopt;
        value = value * 10 + static_cast<std::uint32_t>(c - '0');
      }
      return value;
    }

    constexpr int
    hex_digit(char c) noexcept {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return -1;
    }

    /// Whether the first `prefix` bits of `a` and `b` are equal.
    constexpr bool
    prefix_equal(const unsigned char *a, const unsigned char *b, int prefix) noexcept {
      int i = 0;
      for (; prefix >= 8; prefix -= 8, ++i) {
        if (a[i] != b[i]) return false;
      }
      if (prefix == 0) return true;
      const auto mask = static_cast<unsigned char>(0xFF << (8 - prefix));
      return (a[i] & mask) == (b[i] & mask);
    }
  }  // namespace lan_peer_detail

  /// Parse a dotted-quad IPv4 address into host byte order (192.168.1.2 = 0xC0A80102).
  constexpr std::optional<std::uint32_t>
  parse_ipv4(std::string_view text) noexcept {
    std::uint32_t result = 0;
    for (int part = 0; part < 4; ++part) {
      const auto dot = part < 3 ? text.find('.') : text.size();
      if (dot == std::string_view::npos) return std::nullopt;
      const auto value = lan_peer_detail::parse_decimal(text.substr(0, dot), 3);
      if (!value || *value > 255) return std::nullopt;
      result = (result << 8) | *value;
      text.remove_prefix(part < 3 ? dot + 1 : dot);
    }
    return text.empty() ? std::optional<std::uint32_t> { result } : std::nullopt;
  }

  /// Parse an IPv6 address (with `::` compression and an optional dotted IPv4 tail; no zone index).
  constexpr std::optional<ipv6_bytes_t>
  parse_ipv6(std::string_view text) noexcept {
    std::array<std::uint16_t, 8> head {};
    std::array<std::uint16_t, 8> tail {};
    int head_count = 0;
    int tail_count = 0;
    bool compressed = false;

    if (text.size() >= 2 && text.substr(0, 2) == "::") {
      compressed = true;
      text.remove_prefix(2);
    }
    else if (!text.empty() && text.front() == ':') {
      return std::nullopt;
    }

    while (!text.empty()) {
      auto &groups = compressed ? tail : head;
      auto &count = compressed ? tail_count : head_count;
      const auto colon = text.find(':');
      const auto group = text.substr(0, colon);
      if (group.find('.') != std::string_view::npos) {
        // An IPv4 tail ends the address and fills two groups.
        if (colon != std::string_view::npos || head_count + tail_count > 6) return std::nullopt;
        const auto v4 = parse_ipv4(group);
        if (!v4) return std::nullopt;
        groups[count++] = static_cast<std::uint16_t>(*v4 >> 16);
        groups[count++] = static_cast<std::uint16_t>(*v4 & 0xFFFF);
        text = {};
        break;
      }
      if (group.empty() || group.size() > 4 || head_count + tail_count >= 8) return std::nullopt;
      std::uint16_t value = 0;
      for (const char c : group) {
        const int digit = lan_peer_detail::hex_digit(c);
        if (digit < 0) return std::nullopt;
        value = static_cast<std::uint16_t>((value << 4) | digit);
      }
      groups[count++] = value;
      if (colon == std::string_view::npos) {
        text = {};
        break;
      }
      text.remove_prefix(colon + 1);
      if (!text.empty() && text.front() == ':') {
        if (compressed) return std::nullopt;  // a second "::"
        compressed = true;
        text.remove_prefix(1);
      }
      else if (text.empty()) {
        return std::nullopt;  // a trailing single ':'
      }
    }

    if (compressed ? head_count + tail_count > 7 : head_count != 8) return std::nullopt;
    ipv6_bytes_t bytes {};
    for (int i = 0; i < head_count; ++i) {
      bytes[2 * i] = static_cast<unsigned char>(head[i] >> 8);
      bytes[2 * i + 1] = static_cast<unsigned char>(head[i] & 0xFF);
    }
    for (int i = 0; i < tail_count; ++i) {
      const int group = 8 - tail_count + i;
      bytes[2 * group] = static_cast<unsigned char>(tail[i] >> 8);
      bytes[2 * group + 1] = static_cast<unsigned char>(tail[i] & 0xFF);
    }
    return bytes;
  }

  /// Parse `address/prefix` (IPv4 or IPv6). A bare address is a single host (/32 or /128).
  constexpr std::optional<ip_cidr_t>
  parse_cidr(std::string_view text) noexcept {
    text = lan_peer_detail::trim(text);
    const auto slash = text.find('/');
    const auto address = text.substr(0, slash);
    ip_cidr_t cidr;
    if (address.find(':') != std::string_view::npos) {
      const auto v6 = parse_ipv6(address);
      if (!v6) return std::nullopt;
      cidr.v6 = true;
      cidr.address = *v6;
      cidr.prefix = 128;
    }
    else {
      const auto v4 = parse_ipv4(address);
      if (!v4) return std::nullopt;
      cidr.address[0] = static_cast<unsigned char>(*v4 >> 24);
      cidr.address[1] = static_cast<unsigned char>(*v4 >> 16);
      cidr.address[2] = static_cast<unsigned char>(*v4 >> 8);
      cidr.address[3] = static_cast<unsigned char>(*v4);
      cidr.prefix = 32;
    }
    if (slash != std::string_view::npos) {
      const auto prefix = lan_peer_detail::parse_decimal(text.substr(slash + 1), 3);
      if (!prefix || static_cast<int>(*prefix) > cidr.prefix) return std::nullopt;
      cidr.prefix = static_cast<int>(*prefix);
    }
    return cidr;
  }

  /**
   * @brief Parse a comma-separated CIDR list (`video_pacing_lan_cidrs`). Empty entries are skipped.
   * @param errors Receives each entry that is not a valid CIDR; those entries are left out.
   */
  inline std::vector<ip_cidr_t>
  parse_cidr_list(std::string_view text, std::vector<std::string> *errors = nullptr) {
    std::vector<ip_cidr_t> result;
    while (true) {
      const auto comma = text.find(',');
      const auto entry = lan_peer_detail::trim(text.substr(0, comma));
      if (!entry.empty()) {
        if (const auto cidr = parse_cidr(entry)) {
          result.push_back(*cidr);
        }
        else if (errors) {
          errors->emplace_back(entry);
        }
      }
      if (comma == std::string_view::npos) break;
      text.remove_prefix(comma + 1);
    }
    return result;
  }

  constexpr bool
  cidr_contains_ipv4(const ip_cidr_t &cidr, std::uint32_t address) noexcept {
    if (cidr.v6) return false;
    const unsigned char bytes[4] = {
      static_cast<unsigned char>(address >> 24),
      static_cast<unsigned char>(address >> 16),
      static_cast<unsigned char>(address >> 8),
      static_cast<unsigned char>(address),
    };
    return lan_peer_detail::prefix_equal(bytes, cidr.address.data(), cidr.prefix);
  }

  constexpr bool
  cidr_contains_ipv6(const ip_cidr_t &cidr, const ipv6_bytes_t &address) noexcept {
    return cidr.v6 && lan_peer_detail::prefix_equal(address.data(), cidr.address.data(), cidr.prefix);
  }

  /// The IPv4 address of an IPv4-mapped IPv6 address (::ffff:a.b.c.d), if it is one.
  constexpr std::optional<std::uint32_t>
  unmap_ipv4(const ipv6_bytes_t &address) noexcept {
    for (int i = 0; i < 10; ++i) {
      if (address[i] != 0) return std::nullopt;
    }
    if (address[10] != 0xFF || address[11] != 0xFF) return std::nullopt;
    return (std::uint32_t { address[12] } << 24) | (std::uint32_t { address[13] } << 16) |
           (std::uint32_t { address[14] } << 8) | std::uint32_t { address[15] };
  }

  constexpr bool
  is_loopback_ipv4(std::uint32_t peer) noexcept {
    return (peer & 0xFF000000u) == 0x7F000000u;
  }

  constexpr bool
  is_loopback_ipv6(const ipv6_bytes_t &peer) noexcept {
    for (int i = 0; i < 15; ++i) {
      if (peer[i] != 0) return false;
    }
    return peer[15] == 1;
  }

  /// Tailscale's IPv6 range (fd7a:115c:a1e0::/48): unique local, but an overlay that usually crosses the internet.
  constexpr bool
  is_tailscale_ipv6(const ipv6_bytes_t &peer) noexcept {
    return peer[0] == 0xFD && peer[1] == 0x7A && peer[2] == 0x11 && peer[3] == 0x5C && peer[4] == 0xA1 && peer[5] == 0xE0;
  }

  /**
   * @brief The default (no `video_pacing_lan_cidrs`) rule for an IPv4 peer: loopback, RFC 1918 or link-local.
   * @param peer The client address (host byte order, e.g. 192.168.1.2 = 0xC0A80102).
   */
  constexpr bool
  is_lan_ipv4_peer(std::uint32_t peer) noexcept {
    const auto in = [peer](std::uint32_t network, int prefix) {
      const std::uint32_t mask = prefix == 0 ? 0u : ~std::uint32_t { 0 } << (32 - prefix);
      return (peer & mask) == (network & mask);
    };
    return is_loopback_ipv4(peer) ||
           in(0x0A000000u, 8) ||  // 10.0.0.0/8
           in(0xAC100000u, 12) ||  // 172.16.0.0/12
           in(0xC0A80000u, 16) ||  // 192.168.0.0/16
           in(0xA9FE0000u, 16);  // 169.254.0.0/16 link-local
  }

  /**
   * @brief The default (no `video_pacing_lan_cidrs`) rule for an IPv6 peer: loopback, unique local except Tailscale,
   *        or link-local. An IPv4-mapped peer follows the IPv4 rule.
   */
  constexpr bool
  is_lan_ipv6_peer(const ipv6_bytes_t &peer) noexcept {
    if (const auto v4 = unmap_ipv4(peer)) return is_lan_ipv4_peer(*v4);
    if (is_loopback_ipv6(peer)) return true;  // ::1
    if ((peer[0] & 0xFE) == 0xFC) return !is_tailscale_ipv6(peer);  // fc00::/7 unique local
    return peer[0] == 0xFE && (peer[1] & 0xC0) == 0x80;  // fe80::/10 link-local
  }

  /**
   * @brief Whether an IPv4 peer is exempt from frame pacing under `video_pacing_lan_exempt`.
   * @param lan_cidrs `video_pacing_lan_cidrs`; when not empty, only loopback and these networks are LAN.
   */
  inline bool
  is_pacing_exempt_ipv4_peer(std::uint32_t peer, const std::vector<ip_cidr_t> &lan_cidrs) noexcept {
    if (lan_cidrs.empty()) return is_lan_ipv4_peer(peer);
    if (is_loopback_ipv4(peer)) return true;
    for (const auto &cidr : lan_cidrs) {
      if (cidr_contains_ipv4(cidr, peer)) return true;
    }
    return false;
  }

  /// Whether an IPv6 peer is exempt from frame pacing; an IPv4-mapped peer is judged by its IPv4 address.
  inline bool
  is_pacing_exempt_ipv6_peer(const ipv6_bytes_t &peer, const std::vector<ip_cidr_t> &lan_cidrs) noexcept {
    if (const auto v4 = unmap_ipv4(peer)) return is_pacing_exempt_ipv4_peer(*v4, lan_cidrs);
    if (lan_cidrs.empty()) return is_lan_ipv6_peer(peer);
    if (is_loopback_ipv6(peer)) return true;
    for (const auto &cidr : lan_cidrs) {
      if (cidr_contains_ipv6(cidr, peer)) return true;
    }
    return false;
  }

  /// The canonical text of a CIDR, for logs (IPv6 groups in full hex, no compression).
  inline std::string
  format_cidr(const ip_cidr_t &cidr) {
    std::string text;
    if (cidr.v6) {
      constexpr char digits[] = "0123456789abcdef";
      for (int group = 0; group < 8; ++group) {
        if (group) text += ':';
        const unsigned value = (unsigned { cidr.address[2 * group] } << 8) | cidr.address[2 * group + 1];
        bool started = false;
        for (int shift = 12; shift >= 0; shift -= 4) {
          const unsigned digit = (value >> shift) & 0xF;
          if (digit || started || shift == 0) {
            text += digits[digit];
            started = true;
          }
        }
      }
    }
    else {
      for (int i = 0; i < 4; ++i) {
        if (i) text += '.';
        text += std::to_string(cidr.address[i]);
      }
    }
    return text + '/' + std::to_string(cidr.prefix);
  }

}  // namespace streaming
