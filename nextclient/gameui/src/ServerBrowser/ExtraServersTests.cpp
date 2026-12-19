#include <gtest/gtest.h>

#include "ServerBrowser/ExtraServers.h"

namespace
{
    constexpr uint32_t Ip(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
    {
        return (a << 24) | (b << 16) | (c << 8) | d;
    }
}

TEST(ExtraServers, ParsesAddressWithPort)
{
    auto servers = ParseExtraServers("45.148.118.61:7131\n");

    ASSERT_EQ(servers.size(), 1u);
    EXPECT_EQ(servers[0].ip, Ip(45, 148, 118, 61));
    EXPECT_EQ(servers[0].port, 7131);
}

TEST(ExtraServers, MissingPortUsesDefault)
{
    auto servers = ParseExtraServers("37.59.149.22");

    ASSERT_EQ(servers.size(), 1u);
    EXPECT_EQ(servers[0].port, kDefaultExtraServerPort);
}

TEST(ExtraServers, IgnoresCommentsBlankLinesAndWindowsLineEndings)
{
    auto servers = ParseExtraServers("// my servers\r\n\r\n  1.2.3.4:27016  # main\r\n# 5.6.7.8:27015\r\n");

    ASSERT_EQ(servers.size(), 1u);
    EXPECT_EQ(servers[0].ip, Ip(1, 2, 3, 4));
    EXPECT_EQ(servers[0].port, 27016);
}

TEST(ExtraServers, RejectsInvalidLines)
{
    EXPECT_TRUE(ParseExtraServers("256.1.1.1:27015").empty());
    EXPECT_TRUE(ParseExtraServers("1.2.3:27015").empty());
    EXPECT_TRUE(ParseExtraServers("1.2.3.4.5").empty());
    EXPECT_TRUE(ParseExtraServers("1.2.3.4:0").empty());
    EXPECT_TRUE(ParseExtraServers("1.2.3.4:65536").empty());
    EXPECT_TRUE(ParseExtraServers("1.2.3.4:abc").empty());
    EXPECT_TRUE(ParseExtraServers("example.com:27015").empty());
    EXPECT_TRUE(ParseExtraServers("1.2.3.4:").empty());
}

TEST(ExtraServers, DropsDuplicatesAndKeepsOrder)
{
    auto servers = ParseExtraServers("1.1.1.1:1\n2.2.2.2:2\n1.1.1.1:1\n");

    ASSERT_EQ(servers.size(), 2u);
    EXPECT_EQ(servers[0].ip, Ip(1, 1, 1, 1));
    EXPECT_EQ(servers[1].ip, Ip(2, 2, 2, 2));
}

TEST(ExtraServers, BuiltInServersComeFirstAndAreNotRepeated)
{
    auto servers = MergeExtraServers("45.144.155.14:27015\n9.9.9.9:27015\n");

    ASSERT_EQ(servers.size(), BuiltInExtraServers().size() + 1);
    EXPECT_EQ(servers[0], BuiltInExtraServers()[0]);
    EXPECT_EQ(servers.back().ip, Ip(9, 9, 9, 9));
}

TEST(ExtraServers, BuiltInListHasTheThreeServers)
{
    const auto& servers = BuiltInExtraServers();

    ASSERT_EQ(servers.size(), 3u);
    EXPECT_EQ(servers[0], (ExtraServerAddress{Ip(45, 148, 118, 61), 7131}));
    EXPECT_EQ(servers[1], (ExtraServerAddress{Ip(45, 144, 155, 14), 27015}));
    EXPECT_EQ(servers[2], (ExtraServerAddress{Ip(37, 59, 149, 22), 27015}));
}
