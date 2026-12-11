#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "net/ip_filter.hpp"

namespace harbour {
namespace {

TEST(IpFilterTest, ParsesP2pDatCidrAndSingleIps) {
    const std::string data = "# Comment line\n"
                             "// Another comment\n"
                             "; Semicolon comment\n"
                             "\n"
                             "Bad:Range:192.168.1.10-192.168.1.20\n"
                             "010.000.000.001 - 010.000.000.005 , 000 , eMule Private\n"
                             "172.16.0.0/24\n"
                             "203.0.113.42\n"
                             "not_an_ip_line\n";

    auto res = IpFilter::Parse(data);
    ASSERT_TRUE(res.has_value());
    const IpFilter& f = *res;
    EXPECT_EQ(f.RuleCount(), 4U);

    EXPECT_FALSE(f.IsBlocked(*IpAddress::Parse("192.168.1.9")));
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("192.168.1.10")));
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("192.168.1.15")));
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("192.168.1.20")));
    EXPECT_FALSE(f.IsBlocked(*IpAddress::Parse("192.168.1.21")));

    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("10.0.0.1")));
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("10.0.0.5")));
    EXPECT_FALSE(f.IsBlocked(*IpAddress::Parse("10.0.0.6")));

    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("172.16.0.0")));
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("172.16.0.255")));
    EXPECT_FALSE(f.IsBlocked(*IpAddress::Parse("172.16.1.0")));

    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("203.0.113.42")));
    EXPECT_FALSE(f.IsBlocked(*IpAddress::Parse("203.0.113.43")));
}

TEST(IpFilterTest, MergesOverlappingAndAdjacentRanges) {
    const std::string data = "1.2.3.0-1.2.3.5\n"
                             "1.2.3.6-1.2.3.10\n"
                             "1.2.3.3-1.2.3.8\n"
                             "5.5.5.0/24\n"
                             "5.5.5.128/25\n";

    auto res = IpFilter::Parse(data);
    ASSERT_TRUE(res.has_value());
    EXPECT_EQ(res->RuleCount(), 2U);
    EXPECT_TRUE(res->IsBlocked(*IpAddress::Parse("1.2.3.0")));
    EXPECT_TRUE(res->IsBlocked(*IpAddress::Parse("1.2.3.10")));
    EXPECT_FALSE(res->IsBlocked(*IpAddress::Parse("1.2.3.11")));
    EXPECT_TRUE(res->IsBlocked(*IpAddress::Parse("5.5.5.200")));
}

TEST(IpFilterTest, LoadsFromFileAndReportsMissingFile) {
    const auto missing = std::filesystem::temp_directory_path() / "harbour_missing_filter_999.p2p";
    std::error_code ec;
    std::filesystem::remove(missing, ec);
    EXPECT_FALSE(IpFilter::LoadFromFile(missing).has_value());

    const auto tmp = std::filesystem::temp_directory_path() / "harbour_test_filter.p2p";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << "Blocked:127.0.0.1-127.0.0.1\n";
    }
    auto loaded = IpFilter::LoadFromFile(tmp);
    std::filesystem::remove(tmp, ec);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_TRUE(loaded->IsBlocked(IpAddress::LoopbackV4()));
    EXPECT_FALSE(loaded->IsBlocked(*IpAddress::Parse("8.8.8.8")));
}

TEST(IpFilterTest, ParsesIpv6CidrRangesAndMappedIpv4) {
    const std::string data = "2001:db8::/32\n"
                             "fd00::10 - fd00::20\n"
                             "BadV6Peer:fe80::1-fe80::2\n"
                             "192.0.2.0/24\n"
                             "fc00::1\n"
                             "fc00::2\n";
    auto res = IpFilter::Parse(data);
    ASSERT_TRUE(res.has_value());
    const IpFilter& f = *res;

    // 192.0.2.0/24 -> 1 v4 rule; 2001:db8::/32, fd00::10-20, fe80::1-2, fc00::1-2 merged -> 4 v6
    EXPECT_EQ(f.RuleCount(), 5U);
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("2001:db8:abcd::1")));
    EXPECT_FALSE(f.IsBlocked(*IpAddress::Parse("2001:db9::1")));
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("fd00::15")));
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("fe80::1")));
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("fc00::2")));
    // IPv4-mapped IPv6 (::ffff:192.0.2.5) must be blocked by IPv4 rule
    EXPECT_TRUE(f.IsBlocked(*IpAddress::Parse("::ffff:192.0.2.5")));
    EXPECT_FALSE(f.IsBlocked(*IpAddress::Parse("::ffff:198.51.100.5")));
}

} // namespace
} // namespace harbour
