/**
 * @file tests/unit/test_lan_peer.cpp
 * @brief Tests for the LAN peer rule of `video_pacing_lan_exempt` and `video_pacing_lan_cidrs`
 *        (src/streaming/lan_peer.h).
 */
#include "src/streaming/lan_peer.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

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

  std::vector<streaming::ip_cidr_t>
  cidrs(const char *text) {
    std::vector<std::string> errors;
    auto result = streaming::parse_cidr_list(text, &errors);
    EXPECT_TRUE(errors.empty()) << text;
    return result;
  }
}  // namespace

// Default rule (no video_pacing_lan_cidrs).

TEST(LanPeer, PrivateAndLoopbackIpv4) {
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(192, 168, 31, 20)));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(10, 1, 2, 3)));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(172, 16, 0, 1)));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(172, 31, 255, 255)));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(127, 0, 0, 1)));
  EXPECT_TRUE(streaming::is_lan_ipv4_peer(v4(169, 254, 3, 4)));
}

TEST(LanPeer, PublicAndCgnatIpv4AreNotLan) {
  EXPECT_FALSE(streaming::is_lan_ipv4_peer(v4(172, 32, 0, 1)));
  EXPECT_FALSE(streaming::is_lan_ipv4_peer(v4(8, 8, 8, 8)));
  EXPECT_FALSE(streaming::is_lan_ipv4_peer(v4(100, 64, 0, 1)));  // Tailscale / CGNAT
  EXPECT_FALSE(streaming::is_lan_ipv4_peer(v4(100, 101, 2, 3)));
}

TEST(LanPeer, Ipv6Ranges) {
  EXPECT_TRUE(streaming::is_lan_ipv6_peer(v6({ 0, 0, 0, 0, 0, 0, 0, 1 })));
  EXPECT_TRUE(streaming::is_lan_ipv6_peer(v6({ 0xfd12, 0x3456, 0, 0, 0, 0, 0, 1 })));
  EXPECT_TRUE(streaming::is_lan_ipv6_peer(v6({ 0xfe80, 0, 0, 0, 0x1, 0x2, 0x3, 0x4 })));
  EXPECT_FALSE(streaming::is_lan_ipv6_peer(v6({ 0x2001, 0xdb8, 0, 1, 0, 0, 0, 1 })));
  EXPECT_FALSE(streaming::is_lan_ipv6_peer(v6({ 0, 0, 0, 0, 0, 0, 0, 0 })));
}

TEST(LanPeer, TailscaleIpv6IsNotLan) {
  EXPECT_FALSE(streaming::is_lan_ipv6_peer(v6({ 0xfd7a, 0x115c, 0xa1e0, 0, 0, 0, 0, 1 })));
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv6_peer(*streaming::parse_ipv6("fd7a:115c:a1e0::1"), {}));
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv6_peer(*streaming::parse_ipv6("fd7a:115c:a1e0:ab12:4843:cd96:6258:b240"), {}));
  // Other unique local space next to it is still LAN.
  EXPECT_TRUE(streaming::is_lan_ipv6_peer(v6({ 0xfd7a, 0x115c, 0xa1e1, 0, 0, 0, 0, 1 })));
}

TEST(LanPeer, Ipv4MappedIpv6FollowsTheIpv4Rule) {
  EXPECT_TRUE(streaming::is_lan_ipv6_peer(*streaming::parse_ipv6("::ffff:192.168.31.42")));
  EXPECT_FALSE(streaming::is_lan_ipv6_peer(*streaming::parse_ipv6("::ffff:8.8.8.8")));
  EXPECT_FALSE(streaming::is_lan_ipv6_peer(*streaming::parse_ipv6("::ffff:100.64.0.1")));
}

// Parsing.

TEST(LanPeer, ParseIpv4) {
  EXPECT_EQ(streaming::parse_ipv4("192.168.31.42"), v4(192, 168, 31, 42));
  EXPECT_EQ(streaming::parse_ipv4("0.0.0.0"), 0u);
  EXPECT_FALSE(streaming::parse_ipv4("256.1.1.1"));
  EXPECT_FALSE(streaming::parse_ipv4("1.2.3"));
  EXPECT_FALSE(streaming::parse_ipv4("1.2.3.4.5"));
  EXPECT_FALSE(streaming::parse_ipv4("1.2.3."));
  EXPECT_FALSE(streaming::parse_ipv4("a.b.c.d"));
  EXPECT_FALSE(streaming::parse_ipv4(""));
}

TEST(LanPeer, ParseIpv6) {
  EXPECT_EQ(streaming::parse_ipv6("::1"), v6({ 0, 0, 0, 0, 0, 0, 0, 1 }));
  EXPECT_EQ(streaming::parse_ipv6("::"), v6({ 0, 0, 0, 0, 0, 0, 0, 0 }));
  EXPECT_EQ(streaming::parse_ipv6("fd7a:115c:a1e0::"), v6({ 0xfd7a, 0x115c, 0xa1e0, 0, 0, 0, 0, 0 }));
  EXPECT_EQ(streaming::parse_ipv6("2001:DB8:0:1:0:0:0:1"), v6({ 0x2001, 0xdb8, 0, 1, 0, 0, 0, 1 }));
  EXPECT_EQ(streaming::parse_ipv6("fe80::1:2"), v6({ 0xfe80, 0, 0, 0, 0, 0, 1, 2 }));
  EXPECT_EQ(streaming::parse_ipv6("::ffff:10.10.2.1"), v6({ 0, 0, 0, 0, 0, 0xffff, 0x0a0a, 0x0201 }));
  EXPECT_FALSE(streaming::parse_ipv6("1::2::3"));
  EXPECT_FALSE(streaming::parse_ipv6(":1:2:3:4:5:6:7"));
  EXPECT_FALSE(streaming::parse_ipv6("1:2:3:4:5:6:7"));
  EXPECT_FALSE(streaming::parse_ipv6("1:2:3:4:5:6:7:8:9"));
  EXPECT_FALSE(streaming::parse_ipv6("1:2:3:4::5:6:7:8"));
  EXPECT_FALSE(streaming::parse_ipv6("12345::"));
  EXPECT_FALSE(streaming::parse_ipv6("1:2:3:4:5:6:7:"));
  EXPECT_FALSE(streaming::parse_ipv6("g::1"));
}

TEST(LanPeer, ParseCidr) {
  const auto net = streaming::parse_cidr(" 192.168.31.0/24 ");
  ASSERT_TRUE(net);
  EXPECT_FALSE(net->v6);
  EXPECT_EQ(net->prefix, 24);
  EXPECT_EQ(streaming::format_cidr(*net), "192.168.31.0/24");

  const auto host = streaming::parse_cidr("10.0.0.5");
  ASSERT_TRUE(host);
  EXPECT_EQ(host->prefix, 32);

  const auto v6net = streaming::parse_cidr("fd00:1234::/32");
  ASSERT_TRUE(v6net);
  EXPECT_TRUE(v6net->v6);
  EXPECT_EQ(v6net->prefix, 32);
  EXPECT_EQ(streaming::format_cidr(*v6net), "fd00:1234:0:0:0:0:0:0/32");

  EXPECT_FALSE(streaming::parse_cidr("192.168.31.0/33"));
  EXPECT_FALSE(streaming::parse_cidr("::/129"));
  EXPECT_FALSE(streaming::parse_cidr("192.168.31.0/"));
  EXPECT_FALSE(streaming::parse_cidr("192.168.31.0/-1"));
  EXPECT_FALSE(streaming::parse_cidr("lan"));
}

TEST(LanPeer, ParseCidrListReportsBadEntries) {
  std::vector<std::string> errors;
  const auto list = streaming::parse_cidr_list("192.168.31.0/24, ,bogus, fd00::/8,10.0.0.0/40", &errors);
  ASSERT_EQ(list.size(), 2u);
  EXPECT_FALSE(list[0].v6);
  EXPECT_TRUE(list[1].v6);
  ASSERT_EQ(errors.size(), 2u);
  EXPECT_EQ(errors[0], "bogus");
  EXPECT_EQ(errors[1], "10.0.0.0/40");
  EXPECT_TRUE(streaming::parse_cidr_list("").empty());
}

// video_pacing_lan_cidrs.

TEST(LanPeer, CidrListLimitsTheExemptionToTheHomeLan) {
  const auto lan = cidrs("192.168.31.0/24");
  EXPECT_TRUE(streaming::is_pacing_exempt_ipv4_peer(v4(192, 168, 31, 42), lan));
  EXPECT_TRUE(streaming::is_pacing_exempt_ipv4_peer(v4(192, 168, 31, 255), lan));
  // A friend on a VPN in private space stays paced.
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv4_peer(v4(10, 10, 2, 1), lan));
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv4_peer(v4(192, 168, 32, 1), lan));
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv4_peer(v4(100, 64, 0, 1), lan));
  // Loopback is always exempt.
  EXPECT_TRUE(streaming::is_pacing_exempt_ipv4_peer(v4(127, 0, 0, 1), lan));
  // Without the list, the VPN peer is private space and exempt.
  EXPECT_TRUE(streaming::is_pacing_exempt_ipv4_peer(v4(10, 10, 2, 1), {}));
}

TEST(LanPeer, CidrListAppliesToIpv4MappedPeers) {
  const auto lan = cidrs("192.168.31.0/24");
  EXPECT_TRUE(streaming::is_pacing_exempt_ipv6_peer(*streaming::parse_ipv6("::ffff:192.168.31.42"), lan));
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv6_peer(*streaming::parse_ipv6("::ffff:10.10.2.1"), lan));
}

TEST(LanPeer, CidrListForIpv6) {
  const auto lan = cidrs("192.168.31.0/24, 2001:db8:0:1::/64");
  EXPECT_TRUE(streaming::is_pacing_exempt_ipv6_peer(v6({ 0x2001, 0xdb8, 0, 1, 0xbbbb, 0, 0, 1 }), lan));
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv6_peer(v6({ 0x2001, 0xdb8, 0, 2, 0xbbbb, 0, 0, 1 }), lan));
  // Unique local space outside the list (and Tailscale) is paced; ::1 is not.
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv6_peer(v6({ 0xfd12, 0x3456, 0, 0, 0, 0, 0, 1 }), lan));
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv6_peer(*streaming::parse_ipv6("fd7a:115c:a1e0::1"), lan));
  EXPECT_TRUE(streaming::is_pacing_exempt_ipv6_peer(v6({ 0, 0, 0, 0, 0, 0, 0, 1 }), lan));
  // An IPv4 network never matches an IPv6 peer, and the other way round.
  EXPECT_FALSE(streaming::is_pacing_exempt_ipv4_peer(v4(32, 1, 13, 184), cidrs("2001:db8::/16")));
}

TEST(LanPeer, OddPrefixLengths) {
  const auto net = *streaming::parse_cidr("172.16.0.0/12");
  EXPECT_TRUE(streaming::cidr_contains_ipv4(net, v4(172, 31, 255, 255)));
  EXPECT_FALSE(streaming::cidr_contains_ipv4(net, v4(172, 32, 0, 0)));
  const auto all = *streaming::parse_cidr("0.0.0.0/0");
  EXPECT_TRUE(streaming::cidr_contains_ipv4(all, v4(8, 8, 8, 8)));
  const auto v6net = *streaming::parse_cidr("fe80::/10");
  EXPECT_TRUE(streaming::cidr_contains_ipv6(v6net, v6({ 0xfebf, 0, 0, 0, 0, 0, 0, 1 })));
  EXPECT_FALSE(streaming::cidr_contains_ipv6(v6net, v6({ 0xfec0, 0, 0, 0, 0, 0, 0, 1 })));
}
