/**
 * @file tests/unit/test_lan_peer.cpp
 * @brief Tests for the LAN peer rule of `video_pacing_lan_exempt` (src/streaming/lan_peer.h).
 */
#include "src/streaming/lan_peer.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>

namespace {
  constexpr std::uint32_t
  v4(unsigned a, unsigned b, unsigned c, unsigned d) {
    return (std::uint32_t { a } << 24) | (std::uint32_t { b } << 16) | (std::uint32_t { c } << 8) | std::uint32_t { d };
  }

  streaming::ipv6_bytes_t
  v6(std::initializer_list<unsigned> groups) {
    streaming::ipv6_bytes_t bytes {};
    int i = 0;
    for (auto group : groups) {
      bytes[i++] = static_cast<unsigned char>(group >> 8);
      bytes[i++] = static_cast<unsigned char>(group & 0xFF);
    }
    return bytes;
  }
}  // namespace

TEST(LanPeer, PrivateAndLoopbackIpv4) {
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(192, 168, 31, 20), 0));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(10, 1, 2, 3), 0));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(172, 16, 0, 1), 0));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(172, 31, 255, 255), 0));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(127, 0, 0, 1), 0));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(169, 254, 3, 4), 0));
}

TEST(LanPeer, PublicAndCgnatIpv4AreNotLan) {
  EXPECT_FALSE(streaming::is_lan_ipv4_peer(v4(172, 32, 0, 1), 0));
  EXPECT_FALSE(streaming::is_lan_ipv4_peer(v4(8, 8, 8, 8), 0));
  EXPECT_FALSE(streaming::is_lan_ipv4_peer(v4(100, 64, 0, 1), 0));  // Tailscale / CGNAT
  EXPECT_FALSE(streaming::is_lan_ipv4_peer(v4(100, 101, 2, 3), v4(100, 100, 2, 4)));
}

TEST(LanPeer, SameSubnetPublicIpv4) {
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(203, 0, 113, 7), v4(203, 0, 113, 200)));
  EXPECT_FALSE(streaming::is_lan_ipv4_peer(v4(203, 0, 114, 7), v4(203, 0, 113, 200)));
}

TEST(LanPeer, Ipv6Ranges) {
  EXPECT_TRUE(streaming::is_lan_ipv6_peer(v6({ 0, 0, 0, 0, 0, 0, 0, 1 }), nullptr));
  EXPECT_TRUE(streaming::is_lan_ipv6_peer(v6({ 0xfd12, 0x3456, 0, 0, 0, 0, 0, 1 }), nullptr));
  EXPECT_TRUE(streaming::is_lan_ipv6_peer(v6({ 0xfe80, 0, 0, 0, 0x1, 0x2, 0x3, 0x4 }), nullptr));
  EXPECT_FALSE(streaming::is_lan_ipv6_peer(v6({ 0x2001, 0xdb8, 0, 1, 0, 0, 0, 1 }), nullptr));
  EXPECT_FALSE(streaming::is_lan_ipv6_peer(v6({ 0, 0, 0, 0, 0, 0, 0, 0 }), nullptr));
}

TEST(LanPeer, SameSlash64Ipv6) {
  const auto local = v6({ 0x2001, 0xdb8, 0, 1, 0xaaaa, 0, 0, 9 });
  EXPECT_TRUE(streaming::is_lan_ipv6_peer(v6({ 0x2001, 0xdb8, 0, 1, 0xbbbb, 0, 0, 1 }), &local));
  EXPECT_FALSE(streaming::is_lan_ipv6_peer(v6({ 0x2001, 0xdb8, 0, 2, 0xbbbb, 0, 0, 1 }), &local));
}
