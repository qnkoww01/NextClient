#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

// A server that the Internet tab pings directly, regardless of whether the master server lists it
struct ExtraServerAddress
{
    uint32_t ip;    // host byte order, a.b.c.d -> (a << 24) | (b << 16) | (c << 8) | d
    uint16_t port;

    bool operator==(const ExtraServerAddress& other) const = default;
};

inline constexpr uint16_t kDefaultExtraServerPort = 27015;

// Servers that are always added to the Internet tab
const std::vector<ExtraServerAddress>& BuiltInExtraServers();

// One "a.b.c.d" or "a.b.c.d:port" per line. Blank lines and text after "//" or "#" are ignored,
// so are invalid lines and port 0. Duplicates are dropped; the order of first appearance is kept.
std::vector<ExtraServerAddress> ParseExtraServers(std::string_view text);

// Built-in servers first, then the ones from the file text, without duplicates
std::vector<ExtraServerAddress> MergeExtraServers(std::string_view file_text);
